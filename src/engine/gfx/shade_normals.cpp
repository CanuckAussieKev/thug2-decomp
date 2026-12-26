// NOT ORIGINAL - (round RAMP1) the shading normals of meshes that have none (shade_normals.h).
#include "engine/gfx/shade_normals.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <numbers>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "engine/gfx/rt_brdf.h"
#include "engine/gfx/smooth_tess.h"

namespace render::shade_normals {

namespace {

constexpr std::size_t kPositionBytes = 12;
constexpr float kDegreesPerHalfTurn = 180.0F;
constexpr unsigned kHighBits = 32U;
constexpr float kHalf = 0.5F;
constexpr float kSameDegrees = 0.5F; // two shading normals further apart than this still step

Vec3 sub(const Vec3& a, const Vec3& b)
{
    return {core::at(a, 0) - core::at(b, 0), core::at(a, 1) - core::at(b, 1), core::at(a, 2) - core::at(b, 2)};
}
Vec3 scaled(const Vec3& a, float by) { return {core::at(a, 0) * by, core::at(a, 1) * by, core::at(a, 2) * by}; }
Vec3 sum_of(const Vec3& a, const Vec3& b)
{
    return {core::at(a, 0) + core::at(b, 0), core::at(a, 1) + core::at(b, 1), core::at(a, 2) + core::at(b, 2)};
}
void add_to(Vec3* sum, const Vec3& a)
{
    for (std::size_t k = 0; k < 3; ++k) {
        core::at(*sum, k) += core::at(a, k);
    }
}
float dot(const Vec3& a, const Vec3& b)
{
    return (core::at(a, 0) * core::at(b, 0)) + (core::at(a, 1) * core::at(b, 1)) + (core::at(a, 2) * core::at(b, 2));
}
Vec3 cross(const Vec3& a, const Vec3& b)
{
    return {(core::at(a, 1) * core::at(b, 2)) - (core::at(a, 2) * core::at(b, 1)),
            (core::at(a, 2) * core::at(b, 0)) - (core::at(a, 0) * core::at(b, 2)),
            (core::at(a, 0) * core::at(b, 1)) - (core::at(a, 1) * core::at(b, 0))};
}
float length(const Vec3& a) { return std::sqrt(dot(a, a)); }
Vec3 unit(const Vec3& a)
{
    const float len = length(a);
    return len > 0.0F && std::isfinite(len) ? scaled(a, 1.0F / len) : Vec3{};
}
float cosine_of(float degrees) { return std::cos(degrees * std::numbers::pi_v<float> / kDegreesPerHalfTurn); }
float degrees_between(const Vec3& a, const Vec3& b)
{
    return std::acos(std::clamp(dot(a, b), -1.0F, 1.0F)) * kDegreesPerHalfTurn / std::numbers::pi_v<float>;
}

uint32_t float_bits(float value)
{
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    constexpr uint32_t kNegativeZero = 0x80000000U;
    return bits == kNegativeZero ? 0U : bits; // (+0 and -0 the same point)
}

// A place: a position's bits within a space.
struct PlaceKey {
    uint32_t space = 0;
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t z = 0;
    bool operator==(const PlaceKey&) const = default;
};
struct PlaceHash {
    std::size_t operator()(const PlaceKey& key) const noexcept
    {
        constexpr uint64_t kMix1 = 0x9E3779B97F4A7C15ULL;
        constexpr uint64_t kMix2 = 0xC2B2AE3D27D4EB4FULL;
        uint64_t hash = (uint64_t{key.x} * kMix1) ^ (uint64_t{key.y} * kMix2) ^ (uint64_t{key.z} + (uint64_t{key.x} << kHighBits));
        hash ^= (hash >> kHighBits) + (uint64_t{key.space} * kMix2);
        return static_cast<std::size_t>(hash);
    }
};

uint64_t pair_key(uint32_t a, uint32_t b)
{
    return a < b ? (uint64_t{a} << kHighBits) | b : (uint64_t{b} << kHighBits) | a;
}

// Sets joined (the lowest member names its set).
class Sets {
public:
    explicit Sets(std::size_t count) : parent_(count)
    {
        for (std::size_t i = 0; i < count; ++i) {
            core::at(parent_, i) = static_cast<uint32_t>(i);
        }
    }
    uint32_t find(uint32_t member)
    {
        while (core::at(parent_, member) != member) {
            core::at(parent_, member) = core::at(parent_, core::at(parent_, member));
            member = core::at(parent_, member);
        }
        return member;
    }
    void join(uint32_t a, uint32_t b)
    {
        a = find(a);
        b = find(b);
        if (a != b) {
            core::at(parent_, std::max(a, b)) = std::min(a, b);
        }
    }

private:
    std::vector<uint32_t> parent_;
};

Vec3 read_position(std::span<const uint8_t> vertices, std::size_t stride, uint32_t vertex)
{
    Vec3 out{};
    std::memcpy(out.data(), vertices.subspan(stride * vertex, kPositionBytes).data(), kPositionBytes);
    return out;
}

// A triangle's doubled-area normal (its length twice the area).
Vec3 area_normal(const Vec3& first, const Vec3& second, const Vec3& third) { return cross(sub(second, first), sub(third, first)); }

// One triangle added to a strip being written: on the end of the run when it carries on from the last two indices at
// the parity it is drawn at, else as a new run joined by degenerate triangles.
void add_triangle(std::vector<uint16_t>* out, const std::array<uint16_t, 3>& in_strip_order, uint32_t parity)
{
    const std::size_t count = out->size();
    if (count >= 2 && core::at(*out, count - 2) == core::at(in_strip_order, 0) &&
        core::at(*out, count - 1) == core::at(in_strip_order, 1) && ((count - 2) & 1U) == parity) {
        out->push_back(core::at(in_strip_order, 2));
        return;
    }
    if (count > 0) {
        out->push_back(out->back());
        out->push_back(core::at(in_strip_order, 0));
    }
    if ((out->size() & 1U) != parity) {
        out->push_back(core::at(in_strip_order, 0));
    }
    out->insert(out->end(), in_strip_order.begin(), in_strip_order.end());
}

// A strip's corners in its own order from a triangle's in drawing order (odd triangles are drawn turned round).
std::array<uint16_t, 3> strip_order(const std::array<uint16_t, 3>& drawn, uint32_t parity)
{
    return parity != 0U ? std::array<uint16_t, 3>{core::at(drawn, 1), core::at(drawn, 0), core::at(drawn, 2)} : drawn;
}

// A vertex's copies: the group each stands for and its index.
struct Copy {
    uint32_t group = 0;
    uint16_t index = 0;
};

// A further level of detail's strip written again: each corner the copy of its vertex whose group faces most nearly
// as the triangle does (its own triangles are other ones than the first level's: they are in no group).
std::vector<uint16_t> rename_level(std::span<const uint16_t> strip, const std::vector<Vec3>& positions,
                                   const std::vector<std::vector<Copy>>& copies, const std::vector<Vec3>& group_normal)
{
    std::vector<uint16_t> out;
    out.reserve(strip.size());
    for (std::size_t at = 0; at + 2 < strip.size(); ++at) {
        const std::array<uint16_t, 3> in_strip{core::at(strip, at), core::at(strip, at + 1), core::at(strip, at + 2)};
        if (core::at(in_strip, 0) == core::at(in_strip, 1) || core::at(in_strip, 1) == core::at(in_strip, 2) ||
            core::at(in_strip, 0) == core::at(in_strip, 2)) {
            continue;
        }
        const auto parity = static_cast<uint32_t>(at & 1U);
        const std::array<uint16_t, 3> drawn = strip_order(in_strip, parity); // (its own inverse)
        const Vec3 face = unit(area_normal(core::at(positions, core::at(drawn, 0)), core::at(positions, core::at(drawn, 1)),
                                           core::at(positions, core::at(drawn, 2))));
        std::array<uint16_t, 3> renamed = in_strip;
        for (std::size_t k = 0; k < 3; ++k) {
            const std::vector<Copy>& choices = core::at(copies, core::at(in_strip, k));
            constexpr float kUnderAnyCosine = -2.0F;
            float best = kUnderAnyCosine;
            for (const Copy& choice : choices) {
                const float facing = dot(core::at(group_normal, choice.group), face);
                if (facing > best) {
                    best = facing;
                    core::at(renamed, k) = choice.index;
                }
            }
        }
        add_triangle(&out, renamed, parity);
    }
    return out;
}

} // namespace

void Audit::add(const Audit& other)
{
    meshes += other.meshes;
    taking += other.taking;
    vertices += other.vertices;
    triangles += other.triangles;
    curved_edges += other.curved_edges;
    curved_across_meshes += other.curved_across_meshes;
    still_stepping += other.still_stepping;
    beside_own_normals += other.beside_own_normals;
    for (std::size_t angle = 0; angle < kAngleBins; ++angle) {
        for (std::size_t ratio = 0; ratio < kRatioBins; ++ratio) {
            core::at(core::at(joined, angle), ratio) += core::at(core::at(other.joined, angle), ratio);
            core::at(core::at(hard, angle), ratio) += core::at(core::at(other.hard, angle), ratio);
            core::at(core::at(ended, angle), ratio) += core::at(core::at(other.ended, angle), ratio);
            core::at(core::at(faceted, angle), ratio) += core::at(core::at(other.faceted, angle), ratio);
        }
    }
    for (std::size_t kind = 0; kind < gaps.size(); ++kind) {
        for (std::size_t step = 0; step < core::at(gaps, kind).size(); ++step) {
            core::at(core::at(gaps, kind), step) += core::at(core::at(other.gaps, kind), step);
        }
    }
    big_tilt_degrees = std::max(big_tilt_degrees, other.big_tilt_degrees);
    for (std::size_t bin = 0; bin < kTiltBins; ++bin) {
        core::at(big_tilted, bin) += core::at(other.big_tilted, bin);
    }
    big_faces += other.big_faces;
    lift = std::max(lift, other.lift);
    lift_over_1 += other.lift_over_1;
    lift_over_4 += other.lift_over_4;
}

namespace {

// The scene's pass, its steps in order.
// Whether two of the leans point to opposite sides of the piece (more than a quarter turn apart): its neighbours bend
// away on two sides of it, as a curve's strip's do - not side by side along one edge of it.
bool leans_oppose(const std::vector<Vec3>& leans, const Vec3& normal)
{
    if (leans.size() < 2) {
        return false;
    }
    // (the piece's plane: two axes across its normal)
    const Vec3 first = unit(core::at(leans, 0));
    const Vec3 second = cross(normal, first);
    std::vector<float> angles;
    angles.reserve(leans.size());
    for (const Vec3& lean : leans) {
        angles.push_back(std::atan2(dot(lean, second), dot(lean, first)));
    }
    std::ranges::sort(angles);
    // (all within a quarter turn: the empty part of the circle is three quarters of it or more)
    constexpr float kTurn = 2.0F * std::numbers::pi_v<float>;
    constexpr float kQuarter = 0.25F * kTurn;
    float gap = kTurn - (angles.back() - angles.front());
    for (std::size_t i = 0; i + 1 < angles.size(); ++i) {
        gap = std::max(gap, core::at(angles, i + 1) - core::at(angles, i));
    }
    return kTurn - gap > kQuarter;
}

uint64_t turning_key(uint32_t piece, bool hollow) { return (uint64_t{piece} << 1U) | (hollow ? 1U : 0U); }

enum class EdgeIs : uint8_t {
    kHard,   // not one surface: over the crease angle, or not two faces wound alike
    kFlat,   // one flat piece
    kCurved, // a curve's: its two sides share their normals
    kEnded,  // under the crease angle, but neither side goes on turning: two flats meeting (a bank on its floor)
    kFaceted, // a strip's edge, but its curve's strips stand too far off the round surface: a shape of flat faces
};

class Scene {
public:
    Scene(std::span<const MeshShape> meshes, const Options& options) : meshes_(meshes), options_(options) {}

    std::vector<std::vector<Vec3>> run(Audit* audit);
    // One mesh's corners' groups by the same rule (its corners' own numbers in, their sets out).
    std::vector<uint32_t> corner_groups();

private:
    // An edge of the scene: how many faces lie on it and the first two (each its face and side).
    struct Edge {
        uint32_t count = 0;
        std::array<uint32_t, 2> face{};
        std::array<uint8_t, 2> side{};
        EdgeIs is = EdgeIs::kHard;
        float gap = 0.0F; // (a curve's or a faceted shape's edge: its curve's median gap)
    };
    // Two faces that may be one surface across an edge (joined by their mesh's rule, or between two meshes).
    struct Candidate {
        uint64_t edge = 0;
        uint32_t f1 = 0;
        uint32_t f2 = 0;
        uint8_t s1 = 0;
        uint8_t s2 = 0;
        float cosine = 1.0F;
    };
    // A flat piece's edges that turn one way (hollow or humped): the ways its neighbours' normals lean off its own,
    // and whether it is the smaller piece at one of them.
    struct Turning {
        std::vector<Vec3> leans;
        bool smaller = false;
        bool strip = false;
        uint32_t number = 0; // (among the strips)
    };
    // An edge a strip lies on: the curve it would be an edge of, and the gap between the strip and that curve there.
    struct Bend {
        std::size_t candidate = 0;
        uint32_t strip = 0; // (a strip's number: its curve is its set's)
        float gap = 0.0F;
    };
    struct FaceOf {
        uint32_t mesh = 0;
        uint32_t triangle = 0;
    };
    void number();
    void weld();
    void measure();
    void join();
    void find_candidates(Sets* pieces);
    void find_strips();
    void find_curves();
    [[nodiscard]] float width(uint32_t piece, const Vec3& across);
    [[nodiscard]] bool hollow(const Candidate& candidate) const;
    void sum();
    void count(Audit* audit) const;
    void count_edges(Audit* audit) const;
    void count_turn(uint64_t key, const Edge& edge, float degrees, Audit* audit) const;
    void count_faces(Audit* audit) const;
    [[nodiscard]] bool takes(uint32_t face) const { return core::at(meshes_, core::at(face_of_, face).mesh).takes; }
    [[nodiscard]] Vec3 shading(uint32_t face, std::size_t corner) const
    {
        return core::at(core::at(out_, core::at(face_of_, face).mesh), core::at(triangle(face).corner, corner));
    }
    [[nodiscard]] const MeshShape::Triangle& triangle(uint32_t face) const
    {
        const FaceOf& of = core::at(face_of_, face);
        return core::at(core::at(meshes_, of.mesh).triangles, of.triangle);
    }
    [[nodiscard]] uint32_t place(uint32_t face, std::size_t corner) const
    {
        return core::at(core::at(place_, core::at(face_of_, face).mesh), core::at(triangle(face).corner, corner));
    }
    [[nodiscard]] uint32_t group(uint32_t face, std::size_t corner) const
    {
        return core::at(group_base_, core::at(face_of_, face).mesh) + core::at(triangle(face).group, corner);
    }
    [[nodiscard]] const Vec3& position(uint32_t face, std::size_t corner) const
    {
        return core::at(core::at(meshes_, core::at(face_of_, face).mesh).positions, core::at(triangle(face).corner, corner));
    }
    // Whether an edge's two faces walk it opposite ways (wound alike), as joined faces must.
    [[nodiscard]] bool wound_alike(const Edge& edge) const
    {
        const uint32_t f1 = core::at(edge.face, 0);
        const uint32_t f2 = core::at(edge.face, 1);
        const std::size_t s1 = core::at(edge.side, 0);
        const std::size_t s2 = core::at(edge.side, 1);
        return place(f1, s1) == place(f2, (s2 + 1) % 3) && place(f1, (s1 + 1) % 3) == place(f2, s2);
    }

    std::span<const MeshShape> meshes_;
    Options options_;
    std::vector<uint32_t> face_base_;
    std::vector<uint32_t> group_base_;
    std::vector<FaceOf> face_of_;
    uint32_t groups_ = 0;
    std::vector<std::vector<uint32_t>> place_; // each mesh's vertices' places
    std::vector<Vec3> normal_;                 // each face's, unit
    std::vector<float> area_;
    std::unordered_map<uint64_t, Edge> edges_;
    std::vector<Candidate> candidates_;
    std::unordered_map<uint64_t, Turning> turning_; // by piece and way (turning_key)
    uint32_t strips_ = 0;
    std::vector<uint32_t> piece_first_; // each piece's faces: piece_faces_ from piece_first_[piece] to [piece + 1]
    std::vector<uint32_t> piece_faces_;
    std::unordered_map<uint64_t, float> widths_;
    std::vector<uint32_t> group_root_; // each group's set
    std::vector<uint32_t> piece_;      // each face's flat piece
    std::vector<float> piece_area_;    // (by piece)
    std::vector<Vec3> group_normal_;   // (by group set)
    std::vector<std::vector<Vec3>> out_;
};

void Scene::number()
{
    uint32_t faces = 0;
    for (std::size_t mesh = 0; mesh < meshes_.size(); ++mesh) {
        face_base_.push_back(faces);
        group_base_.push_back(groups_);
        const MeshShape& shape = core::at(meshes_, mesh);
        for (uint32_t tri = 0; tri < shape.triangles.size(); ++tri) {
            face_of_.push_back({.mesh = static_cast<uint32_t>(mesh), .triangle = tri});
        }
        faces += static_cast<uint32_t>(shape.triangles.size());
        groups_ += shape.groups;
    }
}

void Scene::weld()
{
    std::unordered_map<PlaceKey, uint32_t, PlaceHash> places;
    place_.resize(meshes_.size());
    for (std::size_t mesh = 0; mesh < meshes_.size(); ++mesh) {
        const MeshShape& shape = core::at(meshes_, mesh);
        std::vector<uint32_t>& mine = core::at(place_, mesh);
        mine.resize(shape.positions.size());
        for (std::size_t vertex = 0; vertex < shape.positions.size(); ++vertex) {
            const Vec3& at = core::at(shape.positions, vertex);
            const PlaceKey key{.space = shape.space,
                               .x = float_bits(core::at(at, 0)),
                               .y = float_bits(core::at(at, 1)),
                               .z = float_bits(core::at(at, 2))};
            core::at(mine, vertex) = places.try_emplace(key, static_cast<uint32_t>(places.size())).first->second;
        }
    }
}

void Scene::measure()
{
    normal_.resize(face_of_.size());
    area_.resize(face_of_.size());
    edges_.reserve(face_of_.size() * 2);
    for (uint32_t face = 0; face < face_of_.size(); ++face) {
        const Vec3 doubled = area_normal(position(face, 0), position(face, 1), position(face, 2));
        core::at(normal_, face) = unit(doubled);
        core::at(area_, face) = length(doubled) * kHalf;
        for (std::size_t side = 0; side < 3; ++side) {
            Edge& edge = edges_[pair_key(place(face, side), place(face, (side + 1) % 3))];
            if (edge.count < 2) {
                core::at(edge.face, edge.count) = face;
                core::at(edge.side, edge.count) = static_cast<uint8_t>(side);
            }
            ++edge.count;
        }
    }
}

// The faces that may be one surface across an edge. Inside a mesh: the ones its own rule joins (smooth_tess.h: under
// the crease angle, or a prism's ring). Between two meshes: an edge open in both, their two faces the only ones on it,
// wound alike, under the crease angle. Those that turn by under the flat angle are one flat piece.
void Scene::find_candidates(Sets* pieces)
{
    const float flat = cosine_of(options_.flat_degrees);
    const float crease = cosine_of(options_.crease_degrees);
    for (auto& [key, edge] : edges_) {
        if (edge.count != 2) {
            continue;
        }
        const uint32_t f1 = core::at(edge.face, 0);
        const uint32_t f2 = core::at(edge.face, 1);
        const std::size_t s1 = core::at(edge.side, 0);
        const std::size_t s2 = core::at(edge.side, 1);
        if (!wound_alike(edge)) {
            continue;
        }
        const float cosine = dot(core::at(normal_, f1), core::at(normal_, f2));
        if (core::at(face_of_, f1).mesh == core::at(face_of_, f2).mesh) {
            if (core::at(triangle(f1).across, s1) != core::at(face_of_, f2).triangle) {
                continue;
            }
        } else if (core::at(triangle(f1).faces, s1) != 1 || core::at(triangle(f2).faces, s2) != 1 || cosine < crease) {
            continue;
        }
        if (cosine >= flat) {
            edge.is = EdgeIs::kFlat;
            pieces->join(f1, f2);
        }
        candidates_.push_back({.edge = key,
                               .f1 = f1,
                               .f2 = f2,
                               .s1 = static_cast<uint8_t>(s1),
                               .s2 = static_cast<uint8_t>(s2),
                               .cosine = cosine});
    }
}

// Whether the surface is hollow across the edge (a pipe seen from inside), not humped: the second face's normal leans
// back over the first.
bool Scene::hollow(const Candidate& candidate) const
{
    const Vec3 along = sub(position(candidate.f1, (candidate.s1 + 1U) % 3), position(candidate.f1, candidate.s1));
    return dot(cross(core::at(normal_, candidate.f1), core::at(normal_, candidate.f2)), along) < 0.0F;
}

// The strips of curves: a flat piece whose neighbours turn the same way on two sides of it, and which is the smaller
// piece at one of those edges (the wide floor between two pipes is where they end, not a strip of either).
void Scene::find_strips()
{
    constexpr float kSameArea = 1.001F;
    for (const Candidate& candidate : candidates_) {
        if (edges_.at(candidate.edge).is == EdgeIs::kFlat) {
            continue;
        }
        const bool way = hollow(candidate);
        const Vec3& n1 = core::at(normal_, candidate.f1);
        const Vec3& n2 = core::at(normal_, candidate.f2);
        const uint32_t p1 = core::at(piece_, candidate.f1);
        const uint32_t p2 = core::at(piece_, candidate.f2);
        const float a1 = core::at(piece_area_, p1);
        const float a2 = core::at(piece_area_, p2);
        Turning& one = turning_[turning_key(p1, way)];
        one.leans.push_back(unit(sub(n2, scaled(n1, candidate.cosine))));
        one.smaller = one.smaller || a1 <= a2 * kSameArea;
        Turning& two = turning_[turning_key(p2, way)];
        two.leans.push_back(unit(sub(n1, scaled(n2, candidate.cosine))));
        two.smaller = two.smaller || a2 <= a1 * kSameArea;
    }
    for (auto& [key, turning] : turning_) {
        turning.strip = turning.smaller && leans_oppose(turning.leans, core::at(normal_, static_cast<uint32_t>(key >> 1U)));
        turning.leans = {};
        if (turning.strip) {
            turning.number = strips_++;
        }
    }
}

// A flat piece's width along a direction in its plane.
float Scene::width(uint32_t piece, const Vec3& across)
{
    constexpr float kSteps = 511.0F; // (the direction to 10 bits an axis: the same edge's direction asked again)
    constexpr unsigned kAxisBits = 10;
    uint64_t key = piece;
    for (const float axis : across) {
        key = (key << kAxisBits) | static_cast<uint64_t>(std::lround((std::clamp(axis, -1.0F, 1.0F) + 1.0F) * kSteps));
    }
    const auto [found, added] = widths_.try_emplace(key, 0.0F);
    if (!added) {
        return found->second;
    }
    float least = 0.0F;
    float most = 0.0F;
    bool any = false;
    for (uint32_t at = core::at(piece_first_, piece); at < core::at(piece_first_, std::size_t{piece} + 1); ++at) {
        for (std::size_t corner = 0; corner < 3; ++corner) {
            const float along = dot(position(core::at(piece_faces_, at), corner), across);
            least = any ? std::min(least, along) : along;
            most = any ? std::max(most, along) : along;
            any = true;
        }
    }
    found->second = most - least;
    return found->second;
}

// The curves, and which of them are curves: strips joined across the edges they share are one curve; a strip of width
// w turning by t at an edge stands w * t / 8 off the round surface it is a facet of (a chord's height over its arc).
// A curve whose strips' gaps are, at their median, over the bound is no curve but a shape of flat faces - an
// eight-sided tower, a faceted dome, a sky - and its edges stay hard; decided a curve, not an edge, so one ramp is
// shaded one way.
void Scene::find_curves()
{
    // each piece's faces
    piece_first_.assign(face_of_.size() + 1, 0);
    for (const uint32_t piece : piece_) {
        ++core::at(piece_first_, std::size_t{piece} + 1);
    }
    for (std::size_t piece = 0; piece < face_of_.size(); ++piece) {
        core::at(piece_first_, piece + 1) += core::at(piece_first_, piece);
    }
    piece_faces_.resize(face_of_.size());
    std::vector<uint32_t> next(piece_first_.begin(), piece_first_.end() - 1);
    for (uint32_t face = 0; face < face_of_.size(); ++face) {
        core::at(piece_faces_, core::at(next, core::at(piece_, face))++) = face;
    }
    constexpr float kChord = 8.0F;
    Sets curves(strips_);
    std::vector<Bend> bends;
    for (std::size_t index = 0; index < candidates_.size(); ++index) {
        const Candidate& candidate = core::at(candidates_, index);
        if (edges_.at(candidate.edge).is == EdgeIs::kFlat) {
            continue;
        }
        const bool way = hollow(candidate);
        const float turn = std::acos(std::clamp(candidate.cosine, -1.0F, 1.0F));
        const std::array<uint32_t, 2> faces{candidate.f1, candidate.f2};
        Bend bend{.candidate = index, .strip = kNone, .gap = 0.0F};
        for (std::size_t side = 0; side < faces.size(); ++side) {
            const uint32_t piece = core::at(piece_, core::at(faces, side));
            const auto found = turning_.find(turning_key(piece, way));
            if (found == turning_.end() || !found->second.strip) {
                continue;
            }
            const Vec3& mine = core::at(normal_, core::at(faces, side));
            const Vec3& other = core::at(normal_, core::at(faces, 1 - side));
            const float gap = width(piece, unit(sub(other, scaled(mine, candidate.cosine)))) * turn / kChord;
            if (bend.strip == kNone) {
                bend.strip = found->second.number;
                bend.gap = gap;
            } else {
                curves.join(bend.strip, found->second.number);
                bend.gap = std::min(bend.gap, gap); // (the narrower strip's: the curve's own step there)
            }
        }
        if (bend.strip == kNone) {
            edges_.at(candidate.edge).is = EdgeIs::kEnded;
        } else {
            bends.push_back(bend);
        }
    }
    // each curve's median gap
    std::unordered_map<uint32_t, std::vector<float>> gaps;
    for (const Bend& bend : bends) {
        gaps[curves.find(bend.strip)].push_back(bend.gap);
    }
    std::unordered_map<uint32_t, float> median;
    for (auto& [curve, list] : gaps) {
        const auto middle = list.begin() + static_cast<std::ptrdiff_t>(list.size() / 2);
        std::ranges::nth_element(list, middle);
        median[curve] = *middle;
    }
    for (const Bend& bend : bends) {
        Edge& edge = edges_.at(core::at(candidates_, bend.candidate).edge);
        edge.gap = median.at(curves.find(bend.strip));
        edge.is = edge.gap <= options_.most_gap ? EdgeIs::kCurved : EdgeIs::kFaceted;
    }
}

// The scene's surfaces: flat pieces, then the edges where a curve runs on - those with a strip of a curve turning that
// way on one side at least, the curve near enough to its round surface - whose two ends' groups are joined. Two flats
// that only meet (a bank and its floor, a roof's two sides, a kicker) stay two surfaces whatever their angle, and so do
// the faces of a shape too coarse to be a curve.
void Scene::join()
{
    Sets pieces(face_of_.size());
    find_candidates(&pieces);
    piece_.resize(face_of_.size());
    piece_area_.assign(face_of_.size(), 0.0F);
    for (uint32_t face = 0; face < face_of_.size(); ++face) {
        core::at(piece_, face) = pieces.find(face);
        core::at(piece_area_, core::at(piece_, face)) += core::at(area_, face);
    }
    find_strips();
    find_curves();
    Sets groups(groups_);
    for (const Candidate& candidate : candidates_) {
        const Edge& edge = edges_.at(candidate.edge);
        if (edge.is != EdgeIs::kFlat && edge.is != EdgeIs::kCurved) {
            continue;
        }
        groups.join(group(candidate.f1, candidate.s1), group(candidate.f2, (candidate.s2 + 1U) % 3));
        groups.join(group(candidate.f1, (candidate.s1 + 1U) % 3), group(candidate.f2, candidate.s2));
    }
    group_root_.resize(groups_);
    for (uint32_t one = 0; one < groups_; ++one) {
        core::at(group_root_, one) = groups.find(one);
    }
}

// Each group's normal: its faces' normals, each weighted (shade_normals.h Weight).
void Scene::sum()
{
    // (the face weight) how many triangles of a flat piece meet at a group: the piece's area is shared among them
    std::unordered_map<uint64_t, uint32_t> sharing;
    if (options_.weight == Weight::kFace) {
        sharing.reserve(face_of_.size() * 3);
        for (uint32_t face = 0; face < face_of_.size(); ++face) {
            for (std::size_t corner = 0; corner < 3; ++corner) {
                ++sharing[(uint64_t{core::at(group_root_, group(face, corner))} << kHighBits) | core::at(piece_, face)];
            }
        }
    }
    group_normal_.assign(groups_, Vec3{});
    for (uint32_t face = 0; face < face_of_.size(); ++face) {
        for (std::size_t corner = 0; corner < 3; ++corner) {
            const uint32_t root = core::at(group_root_, group(face, corner));
            float weight = 0.0F;
            if (options_.weight == Weight::kFace) {
                const uint32_t shared = sharing.at((uint64_t{root} << kHighBits) | core::at(piece_, face));
                weight = core::at(piece_area_, core::at(piece_, face)) / static_cast<float>(shared);
            } else {
                const Vec3 first = sub(position(face, (corner + 1) % 3), position(face, corner));
                const Vec3 second = sub(position(face, (corner + 2) % 3), position(face, corner));
                const float lengths = length(first) * length(second);
                const float cosine = lengths > 0.0F ? std::clamp(dot(first, second) / lengths, -1.0F, 1.0F) : 1.0F;
                const float angle = std::acos(cosine);
                weight = angle;
                if (options_.weight == Weight::kArc) {
                    weight = lengths > 0.0F ? std::sin(angle) / lengths : 0.0F;
                }
            }
            add_to(&core::at(group_normal_, root), scaled(core::at(normal_, face), weight));
        }
    }
    for (Vec3& normal : group_normal_) {
        normal = unit(normal);
    }
    out_.resize(meshes_.size());
    for (std::size_t mesh = 0; mesh < meshes_.size(); ++mesh) {
        const MeshShape& shape = core::at(meshes_, mesh);
        if (!shape.takes) {
            continue;
        }
        std::vector<Vec3>& mine = core::at(out_, mesh);
        mine.assign(shape.positions.size(), Vec3{});
        for (std::size_t vertex = 0; vertex < shape.vertex_group.size() && vertex < mine.size(); ++vertex) {
            const uint32_t own = core::at(shape.vertex_group, vertex);
            if (own != kNone) {
                core::at(mine, vertex) = core::at(group_normal_, core::at(group_root_, core::at(group_base_, mesh) + own));
            }
        }
    }
}

// The list kept to its kWorst largest by `measure`.
template <typename Measure> void keep_worst(std::vector<Audit::Face>* list, const Audit::Face& face, Measure measure)
{
    if (list->size() >= Audit::kWorst && measure(face) <= measure(list->back())) {
        return;
    }
    list->insert(std::ranges::upper_bound(*list, measure(face), std::ranges::greater{}, measure), face);
    if (list->size() > Audit::kWorst) {
        list->pop_back();
    }
}
// A triangle's middle along one axis.
float point_of(const std::array<rt::brdf::Vec3, 3>& corners, std::size_t axis)
{
    float sum = 0.0F;
    for (const rt::brdf::Vec3& corner : corners) {
        const std::array<float, 3> along{corner.x, corner.y, corner.z};
        sum += core::at(along, axis);
    }
    return sum / static_cast<float>(corners.size());
}

void Scene::count(Audit* audit) const
{
    audit->meshes += static_cast<uint32_t>(meshes_.size());
    for (const MeshShape& shape : meshes_) {
        audit->taking += shape.takes ? 1U : 0U;
        audit->vertices += shape.takes ? static_cast<uint32_t>(shape.positions.size()) : 0U;
        audit->triangles += shape.takes ? static_cast<uint32_t>(shape.triangles.size()) : 0U;
    }
    count_edges(audit);
    count_faces(audit);
}
// The edges between two faces wound alike, one of them at least a mesh's that takes normals: by their turn and what
// the rule made of them.
void Scene::count_edges(Audit* audit) const
{
    constexpr float kBinDegrees = 5.0F;
    constexpr std::array<float, Audit::kRatioBins - 1> kRatios{0.1F, 0.5F};
    for (const auto& [key, edge] : edges_) {
        if (edge.count != 2) {
            continue;
        }
        const uint32_t f1 = core::at(edge.face, 0);
        const uint32_t f2 = core::at(edge.face, 1);
        if ((!takes(f1) && !takes(f2)) || !wound_alike(edge)) {
            continue;
        }
        const std::size_t s1 = core::at(edge.side, 0);
        const std::size_t s2 = core::at(edge.side, 1);
        const bool between = core::at(face_of_, f1).mesh != core::at(face_of_, f2).mesh;
        const bool joined = edge.is == EdgeIs::kFlat || edge.is == EdgeIs::kCurved;
        const float degrees = degrees_between(core::at(normal_, f1), core::at(normal_, f2));
        const auto bin = static_cast<std::size_t>(degrees / kBinDegrees);
        if (bin < Audit::kAngleBins) {
            const float a1 = core::at(piece_area_, core::at(piece_, f1));
            const float a2 = core::at(piece_area_, core::at(piece_, f2));
            const float ratio = std::max(a1, a2) > 0.0F ? std::min(a1, a2) / std::max(a1, a2) : 1.0F;
            std::size_t class_of = 0;
            while (class_of < kRatios.size() && ratio >= core::at(kRatios, class_of)) {
                ++class_of;
            }
            auto* table = &audit->hard;
            if (joined) {
                table = &audit->joined;
            } else if (edge.is == EdgeIs::kEnded) {
                table = &audit->ended;
            } else if (edge.is == EdgeIs::kFaceted) {
                table = &audit->faceted;
            }
            ++core::at(core::at(*table, bin), class_of);
        }
        if (edge.is == EdgeIs::kCurved || edge.is == EdgeIs::kFaceted) {
            count_turn(key, edge, degrees, audit);
        }
        if (!joined || degrees <= options_.flat_degrees) {
            continue;
        }
        ++audit->curved_edges;
        audit->curved_across_meshes += between ? 1U : 0U;
        if (!takes(f1) || !takes(f2)) {
            ++audit->still_stepping;
            ++audit->beside_own_normals;
            continue;
        }
        const bool apart = degrees_between(shading(f1, s1), shading(f2, (s2 + 1) % 3)) > kSameDegrees ||
                           degrees_between(shading(f1, (s1 + 1) % 3), shading(f2, s2)) > kSameDegrees;
        audit->still_stepping += apart ? 1U : 0U;
    }
}
// A curve's edge, kept or left faceted: which way it faces and turns, by its curve's gap.
void Scene::count_turn(uint64_t key, const Edge& edge, float degrees, Audit* audit) const
{
    const uint32_t f1 = core::at(edge.face, 0);
    const uint32_t f2 = core::at(edge.face, 1);
    const std::size_t s1 = core::at(edge.side, 0);
    const std::size_t s2 = core::at(edge.side, 1);
    const float up = (core::at(core::at(normal_, f1), 1) + core::at(core::at(normal_, f2), 1)) * kHalf;
    constexpr float kUpward = 0.2F;
    const Candidate probe{.edge = key, .f1 = f1, .f2 = f2, .s1 = static_cast<uint8_t>(s1),
                          .s2 = static_cast<uint8_t>(s2), .cosine = 0.0F};
    std::size_t kind = Audit::kUpright;
    if (up > kUpward) {
        kind = hollow(probe) ? Audit::kHollowUp : Audit::kHumpedUp;
    } else if (up < -kUpward) {
        kind = Audit::kDown;
    }
    std::size_t step = 0;
    while (step < Audit::kGapSteps.size() && edge.gap > core::at(Audit::kGapSteps, step)) {
        ++step;
    }
    ++core::at(core::at(audit->gaps, kind), step);
    if (kind == Audit::kHollowUp && edge.is == EdgeIs::kFaceted) {
        // (the pipes and bowls left faceted, the nearest to the bound first)
        const Vec3 middle = scaled(sum_of(position(f1, s1), position(f1, (s1 + 1) % 3)), kHalf);
        keep_worst(&audit->faceted_hollows,
                   {.tilt_degrees = degrees, .lift = edge.gap, .piece_area = 0.0F, .centre = middle,
                    .facing = core::at(normal_, f1)},
                   [](const Audit::Face& a) { return -a.lift; });
    }
}
// The faces given normals: how far a big flat one's corners were turned, and the height the normals describe over it.
void Scene::count_faces(Audit* audit) const
{
    constexpr std::array<float, Audit::kTiltBins> kTilts{1.0F, 3.0F, 5.0F, 10.0F, 20.0F};
    constexpr float kLiftSmall = 1.0F;
    constexpr float kLiftLarge = 4.0F;
    for (uint32_t face = 0; face < face_of_.size(); ++face) {
        if (!takes(face)) {
            continue;
        }
        const Vec3& own = core::at(normal_, face);
        std::array<rt::brdf::Vec3, 3> corners{};
        std::array<rt::brdf::Vec3, 3> normals{};
        float tilt = 0.0F;
        for (std::size_t corner = 0; corner < 3; ++corner) {
            const Vec3 at = position(face, corner);
            const Vec3 normal = shading(face, corner);
            core::at(corners, corner) = {.x = core::at(at, 0), .y = core::at(at, 1), .z = core::at(at, 2)};
            core::at(normals, corner) = {.x = core::at(normal, 0), .y = core::at(normal, 1), .z = core::at(normal, 2)};
            tilt = std::max(tilt, dot(normal, normal) > 0.0F ? degrees_between(own, normal) : 0.0F);
        }
        if (core::at(piece_area_, core::at(piece_, face)) >= kBigArea) {
            ++audit->big_faces;
            audit->big_tilt_degrees = std::max(audit->big_tilt_degrees, tilt);
            for (std::size_t bin = 0; bin < kTilts.size(); ++bin) {
                core::at(audit->big_tilted, bin) += tilt > core::at(kTilts, bin) ? 1U : 0U;
            }
        }
        // the lifted ray start at the edges' middles and the centre
        constexpr float kThird = 1.0F / 3.0F;
        constexpr std::array<std::array<float, 3>, 4> kPoints{{{kHalf, kHalf, 0.0F},
                                                               {0.0F, kHalf, kHalf},
                                                               {kHalf, 0.0F, kHalf},
                                                               {kThird, kThird, kThird}}};
        const rt::brdf::Vec3 facing{.x = core::at(own, 0), .y = core::at(own, 1), .z = core::at(own, 2)};
        float lift = 0.0F;
        for (const std::array<float, 3>& weights : kPoints) {
            rt::brdf::Vec3 point{};
            for (std::size_t corner = 0; corner < 3; ++corner) {
                point.x += core::at(corners, corner).x * core::at(weights, corner);
                point.y += core::at(corners, corner).y * core::at(weights, corner);
                point.z += core::at(corners, corner).z * core::at(weights, corner);
            }
            if (dot(shading(face, 0), shading(face, 0)) > 0.0F && dot(shading(face, 1), shading(face, 1)) > 0.0F &&
                dot(shading(face, 2), shading(face, 2)) > 0.0F) {
                lift = std::max(lift, rt::brdf::smooth_height(point, facing, corners, normals, weights));
            }
        }
        const float piece_area = core::at(piece_area_, core::at(piece_, face));
        const Audit::Face seen{.tilt_degrees = tilt,
                               .lift = lift,
                               .piece_area = piece_area,
                               .centre = {point_of(corners, 0), point_of(corners, 1), point_of(corners, 2)},
                               .facing = own};
        if (piece_area >= kBigArea) {
            keep_worst(&audit->most_tilted, seen, [](const Audit::Face& a) { return a.tilt_degrees; });
        }
        keep_worst(&audit->most_lifted, seen, [](const Audit::Face& a) { return a.lift; });
        audit->lift = std::max(audit->lift, lift);
        audit->lift_over_1 += lift > kLiftSmall ? 1U : 0U;
        audit->lift_over_4 += lift > kLiftLarge ? 1U : 0U;
    }
}

std::vector<uint32_t> Scene::corner_groups()
{
    number();
    weld();
    measure();
    join();
    return std::move(group_root_);
}

std::vector<std::vector<Vec3>> Scene::run(Audit* audit)
{
    number();
    weld();
    measure();
    join();
    sum();
    if (audit != nullptr) {
        count(audit);
    }
    return std::move(out_);
}

// A mesh by itself: its triangles with area, each corner a group of its own.
MeshShape shape_alone(const tess::Grouping& grouping, const std::vector<uint32_t>& shape_triangle, uint32_t kept,
                      std::span<const uint8_t> vertices, uint32_t vertex_count, uint32_t stride)
{
    MeshShape alone;
    alone.positions.resize(vertex_count);
    for (uint32_t vertex = 0; vertex < vertex_count; ++vertex) {
        core::at(alone.positions, vertex) = read_position(vertices, stride, vertex);
    }
    alone.triangles.reserve(kept);
    for (const tess::Grouping::Triangle& triangle : grouping.triangles) {
        if (triangle.degenerate) {
            continue;
        }
        MeshShape::Triangle made;
        const auto at = static_cast<uint32_t>(alone.triangles.size());
        for (std::size_t k = 0; k < 3; ++k) {
            core::at(made.corner, k) = core::at(triangle.corner, k);
            core::at(made.group, k) = (at * 3) + static_cast<uint32_t>(k);
            core::at(made.faces, k) = core::at(triangle.faces, k);
            if (core::at(triangle.across, k) != tess::Grouping::kNone) {
                core::at(made.across, k) = core::at(shape_triangle, core::at(triangle.across, k));
            }
        }
        alone.triangles.push_back(made);
    }
    alone.groups = kept * 3;
    return alone;
}
// A refused mesh's triangles: the file's own corners again.
void keep_file_corners(const tess::Grouping& grouping, MeshShape* shape)
{
    for (std::size_t tri = 0, at = 0; tri < grouping.triangles.size(); ++tri) {
        if (!core::at(grouping.triangles, tri).degenerate) {
            core::at(shape->triangles, at++).corner = {core::at(core::at(grouping.triangles, tri).corner, 0),
                                                        core::at(core::at(grouping.triangles, tri).corner, 1),
                                                        core::at(core::at(grouping.triangles, tri).corner, 2)};
        }
    }
}
// The mesh with its repeated vertices: the file's vertices and the copies after them, the first level's strip as made
// and each further level's renamed (rename_level).
void write_split(std::span<const uint8_t> vertices, uint32_t vertex_count, uint32_t stride,
                 std::span<const std::span<const uint16_t>> strips, const std::vector<std::vector<Copy>>& copies,
                 uint32_t total, std::vector<uint16_t>&& first_strip, const MeshShape& shape, Split* out)
{
    out->changed = true;
    out->vertex_count = total;
    out->vertices.assign(vertices.begin(), vertices.begin() + static_cast<std::ptrdiff_t>(std::size_t{stride} * vertex_count));
    out->vertices.resize(std::size_t{stride} * total);
    out->sources.resize(total - vertex_count);
    for (uint32_t vertex = 0; vertex < vertex_count; ++vertex) {
        for (const Copy& copy : core::at(copies, vertex)) {
            if (copy.index >= vertex_count) {
                core::at(out->sources, copy.index - vertex_count) = static_cast<uint16_t>(vertex);
                std::memcpy(std::span(out->vertices).subspan(std::size_t{stride} * copy.index, stride).data(),
                            vertices.subspan(std::size_t{stride} * vertex, stride).data(), stride);
            }
        }
    }
    out->strips.resize(strips.size());
    core::at(out->strips, 0) = std::move(first_strip);
    if (strips.size() > 1) {
        // the groups' own facing, for the further levels' corners to choose by
        std::vector<Vec3> group_normal(shape.groups);
        for (const MeshShape::Triangle& triangle : shape.triangles) {
            const Vec3 doubled = area_normal(core::at(shape.positions, core::at(triangle.corner, 0)),
                                             core::at(shape.positions, core::at(triangle.corner, 1)),
                                             core::at(shape.positions, core::at(triangle.corner, 2)));
            for (const uint32_t group : triangle.group) {
                add_to(&core::at(group_normal, group), doubled);
            }
        }
        for (Vec3& normal : group_normal) {
            normal = unit(normal);
        }
        for (std::size_t level = 1; level < strips.size(); ++level) {
            const std::span<const uint16_t> strip = core::at(strips, level);
            const bool readable =
                std::ranges::all_of(strip, [vertex_count](uint16_t index) { return index < vertex_count; });
            std::vector<uint16_t> renamed =
                readable ? rename_level(strip, shape.positions, copies, group_normal) : std::vector<uint16_t>{};
            // (one that can't be read, or no longer fits: the file's - its corners the first group's vertices)
            core::at(out->strips, level) = readable && renamed.size() <= kMostIndices
                                              ? std::move(renamed)
                                              : std::vector<uint16_t>(strip.begin(), strip.end());
        }
    }
}

// Each vertex's group, and the copies put where their vertex is.
void place_copies(const std::vector<std::vector<Copy>>& copies, uint32_t vertex_count, MeshShape* shape)
{
    shape->vertex_group.assign(shape->positions.size(), kNone);
    for (uint32_t vertex = 0; vertex < vertex_count; ++vertex) {
        for (const Copy& copy : core::at(copies, vertex)) {
            core::at(shape->vertex_group, copy.index) = copy.group;
            core::at(shape->positions, copy.index) = core::at(shape->positions, vertex);
        }
    }
}

} // namespace

Split analyse(std::span<const uint8_t> vertices, uint32_t vertex_count, uint32_t stride,
              std::span<const std::span<const uint16_t>> strips, bool takes, const Options& options, MeshShape* shape)
{
    Split out;
    *shape = MeshShape{};
    if (strips.empty() || stride < kPositionBytes) {
        return out;
    }
    tess::VertexLayout layout;
    layout.stride = stride;
    tess::Options rule;
    rule.smooth = true; // (the prisms' rings too: a rail's six sides are one round)
    rule.crease_degrees = options.crease_degrees;
    const tess::Grouping grouping = tess::groups(vertices, vertex_count, layout, core::at(strips, 0), rule);
    if (!grouping.readable) {
        return out;
    }
    // the triangles with area numbered as the shape has them
    std::vector<uint32_t> shape_triangle(grouping.triangles.size(), kNone);
    uint32_t kept = 0;
    for (std::size_t tri = 0; tri < grouping.triangles.size(); ++tri) {
        if (!core::at(grouping.triangles, tri).degenerate) {
            core::at(shape_triangle, tri) = kept++;
        }
    }
    // the mesh by itself, each corner a group of its own: the corners the curves' rule joins are its groups (what the
    // scene's pass finds later can only join more: it has this mesh's evidence and its neighbours')
    MeshShape alone = shape_alone(grouping, shape_triangle, kept, vertices, vertex_count, stride);
    const std::vector<uint32_t> corner_group = Scene(std::span<const MeshShape>(&alone, 1), options).corner_groups();
    // the groups numbered from 0
    std::unordered_map<uint32_t, uint32_t> group_number;
    for (const uint32_t group : corner_group) {
        group_number.try_emplace(group, static_cast<uint32_t>(group_number.size()));
    }
    const auto group_of = [&](const tess::Grouping::Triangle& triangle, std::size_t corner) {
        const uint32_t at = core::at(shape_triangle, static_cast<std::size_t>(&triangle - grouping.triangles.data()));
        return group_number.at(core::at(corner_group, (std::size_t{at} * 3) + corner));
    };
    // each vertex's groups: the first keeps the vertex, each further one gets a copy after the file's vertices
    std::vector<std::vector<Copy>> copies(vertex_count);
    uint32_t total = vertex_count;
    for (const tess::Grouping::Triangle& triangle : grouping.triangles) {
        if (triangle.degenerate) {
            continue;
        }
        for (std::size_t k = 0; k < 3; ++k) {
            const uint32_t group = group_of(triangle, k);
            std::vector<Copy>& mine = core::at(copies, core::at(triangle.corner, k));
            if (std::ranges::none_of(mine, [group](const Copy& copy) { return copy.group == group; })) {
                // (a refused mesh's indices are never used: the count alone is)
                mine.push_back({.group = group, .index = static_cast<uint16_t>(mine.empty() ? core::at(triangle.corner, k) : total)});
                total += mine.size() > 1 ? 1U : 0U;
            }
        }
    }
    const bool repeats = total > vertex_count;
    out.refused = takes && total > kMostVertices;
    const bool split = takes && repeats && !out.refused;
    const auto copy_of = [&](uint16_t vertex, uint32_t group) {
        if (!split) {
            return vertex;
        }
        for (const Copy& copy : core::at(copies, vertex)) {
            if (copy.group == group) {
                return copy.index;
            }
        }
        return vertex;
    };
    shape->groups = static_cast<uint32_t>(group_number.size());
    shape->positions = std::move(alone.positions);
    shape->positions.resize(split ? total : vertex_count);
    shape->triangles.reserve(kept);
    std::vector<uint16_t> first_strip;
    for (const tess::Grouping::Triangle& triangle : grouping.triangles) {
        if (triangle.degenerate) {
            continue;
        }
        MeshShape::Triangle made;
        std::array<uint16_t, 3> renamed{};
        for (std::size_t k = 0; k < 3; ++k) {
            core::at(made.group, k) = group_of(triangle, k);
            core::at(renamed, k) = copy_of(core::at(triangle.corner, k), core::at(made.group, k));
            core::at(made.corner, k) = core::at(renamed, k);
            core::at(made.faces, k) = core::at(triangle.faces, k);
            if (core::at(triangle.across, k) != tess::Grouping::kNone) {
                core::at(made.across, k) = core::at(shape_triangle, core::at(triangle.across, k));
            }
        }
        shape->triangles.push_back(made);
        if (split) {
            const uint32_t parity = triangle.at & 1U;
            add_triangle(&first_strip, strip_order(renamed, parity), parity);
        }
    }
    if (split && first_strip.size() > kMostIndices) {
        // (the strip cut at its hard edges no longer fits its 16-bit count: the mesh as it was, the file's indices)
        out.refused = true;
        keep_file_corners(grouping, shape);
        shape->positions.resize(vertex_count);
        return out;
    }
    shape->takes = takes && !out.refused;
    if (!shape->takes) {
        return out;
    }
    place_copies(copies, vertex_count, shape);
    if (!split) {
        return out;
    }
    write_split(vertices, vertex_count, stride, strips, copies, total, std::move(first_strip), *shape, &out);
    return out;
}

std::vector<std::vector<Vec3>> scene_normals(std::span<const MeshShape> meshes, const Options& options, Audit* audit)
{
    Scene scene(meshes, options);
    return scene.run(audit);
}

} // namespace render::shade_normals
