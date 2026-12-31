// NOT ORIGINAL - a mesh's smoothing groups (smoothing_groups.h).
#include "engine/gfx/smoothing_groups.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"

namespace render::smoothing {

namespace {

constexpr std::size_t kPositionBytes = 12;
constexpr float kPrismDegrees = 75.0F; // a prism's sides are joined up to this between them
constexpr float kPrismWidth = 16.0F;   // ... when they are at most this wide (units)
constexpr float kDegenerateArea = 1.0e-6F; // a triangle's doubled area under this: degenerate
constexpr float kDegreesPerHalfTurn = 180.0F;
constexpr int kEdges = 3;
constexpr unsigned kHighBits = 32U;

struct V3 {
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
};
V3 operator+(V3 a, V3 b) { return {.x = a.x + b.x, .y = a.y + b.y, .z = a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {.x = a.x - b.x, .y = a.y - b.y, .z = a.z - b.z}; }
V3 operator*(V3 a, float scale) { return {.x = a.x * scale, .y = a.y * scale, .z = a.z * scale}; }
float dot(V3 a, V3 b) { return (a.x * b.x) + (a.y * b.y) + (a.z * b.z); }
V3 cross(V3 a, V3 b)
{
    return {.x = (a.y * b.z) - (a.z * b.y), .y = (a.z * b.x) - (a.x * b.z), .z = (a.x * b.y) - (a.y * b.x)};
}
float length(V3 a) { return std::sqrt(dot(a, a)); }
V3 normalised(V3 a, V3 fallback)
{
    const float len = length(a);
    return len > 0.0F && std::isfinite(len) ? a * (1.0F / len) : fallback;
}

V3 read3(std::span<const uint8_t> bytes, std::size_t offset)
{
    std::array<float, 3> floats{};
    std::memcpy(floats.data(), bytes.subspan(offset, kPositionBytes).data(), kPositionBytes);
    return {.x = core::at(floats, 0), .y = core::at(floats, 1), .z = core::at(floats, 2)};
}
// A position's bits as a key (texture seams repeat a position exactly).
struct PositionKey {
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t z = 0;
    bool operator==(const PositionKey&) const = default;
};
struct PositionHash {
    std::size_t operator()(const PositionKey& key) const noexcept
    {
        constexpr uint64_t kMix1 = 0x9E3779B97F4A7C15ULL;
        constexpr uint64_t kMix2 = 0xC2B2AE3D27D4EB4FULL;
        uint64_t hash = (uint64_t{key.x} * kMix1) ^ (uint64_t{key.y} * kMix2) ^ (uint64_t{key.z} + (uint64_t{key.x} << kHighBits));
        hash ^= hash >> kHighBits;
        return static_cast<std::size_t>(hash);
    }
};
uint32_t float_bits(float value)
{
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    constexpr uint32_t kNegativeZero = 0x80000000U;
    return bits == kNegativeZero ? 0U : bits; // (+0 and -0 the same point)
}
PositionKey key_of(V3 point) { return {.x = float_bits(point.x), .y = float_bits(point.y), .z = float_bits(point.z)}; }

uint64_t pair_key(uint32_t a, uint32_t b)
{
    return a < b ? (uint64_t{a} << kHighBits) | b : (uint64_t{b} << kHighBits) | a;
}

// A triangle of the strip: its corners as drawn and where in the strip it starts.
struct Triangle {
    std::array<uint16_t, 3> corner{};
    uint32_t at = 0;
};

std::vector<Triangle> decode(std::span<const uint16_t> strip)
{
    std::vector<Triangle> out;
    for (std::size_t k = 0; k + 2 < strip.size(); ++k) {
        const uint16_t first = core::at(strip, k);
        const uint16_t second = core::at(strip, k + 1);
        const uint16_t third = core::at(strip, k + 2);
        if (first == second || second == third || first == third) {
            continue;
        }
        // (odd triangles of a strip are wound the other way)
        out.push_back({.corner = (k & 1U) != 0U ? std::array<uint16_t, 3>{second, first, third}
                                                : std::array<uint16_t, 3>{first, second, third},
                       .at = static_cast<uint32_t>(k)});
    }
    return out;
}

// Corners joined into smoothing groups.
class Groups {
public:
    explicit Groups(std::size_t count) : parent_(count)
    {
        for (std::size_t i = 0; i < count; ++i) {
            core::at(parent_, i) = static_cast<uint32_t>(i);
        }
    }
    uint32_t find(uint32_t slot)
    {
        while (core::at(parent_, slot) != slot) {
            core::at(parent_, slot) = core::at(parent_, core::at(parent_, slot));
            slot = core::at(parent_, slot);
        }
        return slot;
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

// An edge's uses: the triangles on it (the first two), how many, and what was decided.
struct EdgeUse {
    int count = 0;
    std::array<uint32_t, 2> triangle{};
    std::array<uint8_t, 2> edge{};
    bool smooth = false;
    bool prism = false; // a prism's side edge (find_prisms)
};

uint32_t slot_of(uint32_t triangle, int corner) { return (triangle * 3U) + static_cast<uint32_t>(corner); }

class Finder {
public:
    struct Input {
        std::span<const uint8_t> vertices;
        uint32_t count = 0;
        uint32_t stride = 0;
        std::span<const uint16_t> strip;
        float crease_degrees = kDefaultCreaseDegrees;
    };
    explicit Finder(const Input& input) : in_(input) {}

    Grouping grouping();

private:
    [[nodiscard]] bool readable() const;
    void weld_and_face();
    void find_edges();
    void find_prisms();
    void make_groups();
    [[nodiscard]] V3 position(uint32_t vertex) const { return core::at(position_, vertex); }
    [[nodiscard]] uint32_t weld(uint32_t vertex) const { return core::at(weld_, vertex); }
    [[nodiscard]] const std::array<uint16_t, 3>& corners(uint32_t triangle) const
    {
        return core::at(tris_, triangle).corner;
    }

    Input in_;
    std::vector<V3> position_;
    std::vector<uint32_t> weld_;
    std::vector<V3> welded_; // each welded position
    std::vector<Triangle> tris_;
    std::vector<V3> face_;
    std::vector<bool> degenerate_;
    std::unordered_map<uint64_t, EdgeUse> edges_;
    std::vector<uint32_t> group_of_; // each corner's group: the lowest corner slot joined with it
};

bool Finder::readable() const
{
    const auto stride = static_cast<std::size_t>(in_.stride);
    if (stride < kPositionBytes || in_.count < 3 || in_.strip.size() < 3 || in_.vertices.size() < stride * in_.count) {
        return false;
    }
    return std::ranges::all_of(in_.strip, [&](uint16_t index) { return index < in_.count; });
}

void Finder::weld_and_face()
{
    const auto stride = static_cast<std::size_t>(in_.stride);
    position_.resize(in_.count);
    weld_.resize(in_.count);
    std::unordered_map<PositionKey, uint32_t, PositionHash> welded;
    for (uint32_t i = 0; i < in_.count; ++i) {
        core::at(position_, i) = read3(in_.vertices, stride * i);
        const auto [where, added] = welded.try_emplace(key_of(position(i)), static_cast<uint32_t>(welded.size()));
        core::at(weld_, i) = where->second;
        if (added) {
            welded_.push_back(position(i));
        }
    }
    tris_ = decode(in_.strip);
    face_.resize(tris_.size());
    degenerate_.assign(tris_.size(), false);
    for (uint32_t tri = 0; tri < tris_.size(); ++tri) {
        const auto& corner = corners(tri);
        const std::array<V3, 3> points{position(core::at(corner, 0)), position(core::at(corner, 1)), position(core::at(corner, 2))};
        const V3 normal = cross(core::at(points, 1) - core::at(points, 0), core::at(points, 2) - core::at(points, 0));
        const float area = length(normal);
        const bool same = weld(core::at(corner, 0)) == weld(core::at(corner, 1)) || weld(core::at(corner, 1)) == weld(core::at(corner, 2)) ||
                          weld(core::at(corner, 0)) == weld(core::at(corner, 2));
        const bool degenerate = same || !(area > kDegenerateArea) || !std::isfinite(area);
        core::at(degenerate_, tri) = degenerate;
        core::at(face_, tri) = degenerate ? V3{} : normal * (1.0F / area);
    }
}

void Finder::find_edges()
{
    for (uint32_t tri = 0; tri < tris_.size(); ++tri) {
        if (core::at(degenerate_, tri)) {
            continue;
        }
        const auto& corner = corners(tri);
        for (int side = 0; side < kEdges; ++side) {
            EdgeUse& use = edges_[pair_key(weld(core::at(corner, side)), weld(core::at(corner, (side + 1) % 3)))];
            if (use.count < 2) {
                core::at(use.triangle, use.count) = tri;
                core::at(use.edge, use.count) = static_cast<uint8_t>(side);
            }
            ++use.count;
        }
    }
}

float cosine_of(float degrees) { return std::cos(degrees * std::numbers::pi_v<float> / kDegreesPerHalfTurn); }
float degrees_of(float cosine) { return std::acos(std::clamp(cosine, -1.0F, 1.0F)) * kDegreesPerHalfTurn / std::numbers::pi_v<float>; }

// The edges of long thin prisms (rails, pipes, poles of a few sides) - over the crease angle, under the
// prism's most; both faces running along the edge, alike and narrow, the edge at least twice their width; and across
// each face the next edge parallel to it such an edge at about the same angle (a ring of equal sides).
void Finder::find_prisms()
{
    constexpr float kAlongEdge = 0.03F;      // |a face's normal . the edge| under this: the face runs along it
    constexpr float kParallelEdges = 0.995F; // two edges' directions this close: parallel
    constexpr float kLongest = 2.0F;         // the edge at least this times the faces' width
    constexpr float kAlike = 0.25F;          // the faces' widths within this share of the wider
    constexpr float kAngleAgree = 10.0F;     // degrees between the angles of a ring's edges
    const float crease = cosine_of(in_.crease_degrees);
    const float most = cosine_of(kPrismDegrees);
    struct Candidate {
        V3 along;
        float degrees = 0.0F;
        std::array<uint32_t, 2> across{}; // each face's third corner (welded)
    };
    std::unordered_map<uint64_t, Candidate> candidates;
    std::unordered_map<uint32_t, std::vector<uint64_t>> at_vertex;
    for (const auto& [key, use] : edges_) {
        if (use.count != 2) {
            continue;
        }
        const uint32_t t1 = core::at(use.triangle, 0);
        const uint32_t t2 = core::at(use.triangle, 1);
        const float cosine = dot(core::at(face_, t1), core::at(face_, t2));
        if (cosine >= crease || cosine < most) {
            continue;
        }
        const int e1 = core::at(use.edge, 0);
        const uint32_t start = weld(core::at(corners(t1), e1));
        const uint32_t end = weld(core::at(corners(t1), (e1 + 1) % 3));
        const V3 from = core::at(welded_, start);
        const V3 edge = core::at(welded_, end) - from;
        const float span = length(edge);
        const V3 along = normalised(edge, {});
        if (!(span > 0.0F) || std::fabs(dot(core::at(face_, t1), along)) > kAlongEdge ||
            std::fabs(dot(core::at(face_, t2), along)) > kAlongEdge) {
            continue;
        }
        Candidate made{.along = along, .degrees = degrees_of(cosine)};
        std::array<float, 2> width{};
        for (std::size_t side = 0; side < 2; ++side) {
            const uint32_t tri = core::at(use.triangle, side);
            const uint16_t third = core::at(corners(tri), (core::at(use.edge, side) + 2) % 3);
            core::at(made.across, side) = weld(third);
            const V3 offset = position(third) - from;
            core::at(width, side) = length(offset - (along * dot(offset, along)));
        }
        const float wide = std::max(core::at(width, 0), core::at(width, 1));
        if (!(wide > 0.0F) || wide > kPrismWidth || span < kLongest * wide ||
            std::fabs(core::at(width, 0) - core::at(width, 1)) > kAlike * wide) {
            continue;
        }
        candidates.emplace(key, made);
        at_vertex[start].push_back(key);
        at_vertex[end].push_back(key);
    }
    for (const auto& [key, made] : candidates) {
        bool ring = true;
        for (const uint32_t across : made.across) {
            bool found = false;
            const auto list = at_vertex.find(across);
            if (list != at_vertex.end()) {
                for (const uint64_t other : list->second) {
                    const Candidate& next = candidates.at(other);
                    found = found || (other != key && std::fabs(dot(next.along, made.along)) >= kParallelEdges &&
                                      std::fabs(next.degrees - made.degrees) <= kAngleAgree);
                }
            }
            ring = ring && found;
        }
        if (ring) {
            edges_.at(key).prism = true;
        }
    }
}

// The corners joined across every edge two faces share that meet at under the crease angle, or are sides of a prism.
void Finder::make_groups()
{
    const float crease = cosine_of(in_.crease_degrees);
    find_prisms();
    Groups groups(tris_.size() * 3);
    for (auto& [key, use] : edges_) {
        if (use.count != 2) {
            continue; // (a boundary, or more than two faces on it: hard)
        }
        const uint32_t t1 = core::at(use.triangle, 0);
        const uint32_t t2 = core::at(use.triangle, 1);
        const int e1 = core::at(use.edge, 0);
        const int e2 = core::at(use.edge, 1);
        const auto& c1 = corners(t1);
        const auto& c2 = corners(t2);
        const uint16_t a1 = core::at(c1, e1);
        const uint16_t b1 = core::at(c1, (e1 + 1) % 3);
        const uint16_t a2 = core::at(c2, (e2 + 1) % 3); // (wound the same way: the second walks the edge backwards)
        const uint16_t b2 = core::at(c2, e2);
        const bool opposite = weld(a1) == weld(a2) && weld(b1) == weld(b2);
        if (!opposite || (!use.prism && dot(core::at(face_, t1), core::at(face_, t2)) < crease)) {
            continue;
        }
        use.smooth = true;
        groups.join(slot_of(t1, e1), slot_of(t2, (e2 + 1) % 3));
        groups.join(slot_of(t1, (e1 + 1) % 3), slot_of(t2, e2));
    }
    group_of_.resize(tris_.size() * 3);
    for (uint32_t slot = 0; slot < group_of_.size(); ++slot) {
        core::at(group_of_, slot) = groups.find(slot);
    }
}

// The triangles in the strip's order, each corner's group, and across each side the triangle joined to it or how many faces lie on it.
Grouping Finder::grouping()
{
    Grouping out;
    if (!readable()) {
        return out;
    }
    weld_and_face();
    find_edges();
    make_groups();
    out.readable = true;
    out.triangles.resize(tris_.size());
    for (uint32_t tri = 0; tri < tris_.size(); ++tri) {
        Grouping::Triangle& made = core::at(out.triangles, tri);
        made.corner = corners(tri);
        made.at = core::at(tris_, tri).at;
        made.degenerate = core::at(degenerate_, tri);
        for (int k = 0; k < kEdges; ++k) {
            core::at(made.group, static_cast<std::size_t>(k)) = core::at(group_of_, slot_of(tri, k));
            if (made.degenerate) {
                continue;
            }
            const auto side = static_cast<std::size_t>(k);
            const auto use = edges_.find(pair_key(weld(core::at(made.corner, side)), weld(core::at(made.corner, (side + 1) % 3))));
            if (use == edges_.end()) {
                continue;
            }
            core::at(made.faces, side) = static_cast<uint8_t>(std::min(use->second.count, 3));
            if (use->second.smooth) {
                const uint32_t first = core::at(use->second.triangle, 0);
                core::at(made.across, side) = first == tri ? core::at(use->second.triangle, 1) : first;
                core::at(made.prism, side) = use->second.prism;
            }
        }
    }
    return out;
}

} // namespace

Grouping groups(std::span<const uint8_t> vertices, uint32_t vertex_count, uint32_t stride,
                std::span<const uint16_t> strip, float crease_degrees)
{
    Finder finder({.vertices = vertices, .count = vertex_count, .stride = stride, .strip = strip, .crease_degrees = crease_degrees});
    return finder.grouping();
}

std::vector<std::array<uint16_t, 3>> strip_triangles(std::span<const uint16_t> strip)
{
    std::vector<std::array<uint16_t, 3>> out;
    for (const Triangle& triangle : decode(strip)) {
        out.push_back(triangle.corner);
    }
    return out;
}

} // namespace render::smoothing
