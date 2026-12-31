// NOT ORIGINAL - thug2_mesh_shape_check.exe: what the load makes of a scene mesh, on shapes whose answer is known.
// The water's grid (engine/gfx/water_tess.h - rt_water_geometry): flat water quads split - every drawn triangle's
// edges at most 1.5 x the spacing, wound as the original, covering it exactly (the same area, every inside edge shared by two
// triangles wound opposite ways), texture coordinates and colours blended as the rasteriser would; two meshes side by
// side with different shapes meeting at the same points to the bit; a waterfall, a small quad and a strip index past
// the vertices left alone; a huge quad within 16 bits. (Round TRAIN) Texture coordinates that place nothing made
// world-aligned (engine/gfx/texture_mapping.h). (Round RAMP1) The shading normals of meshes without normals
// (mesh_shape_check_normals.h; `--normals <a level's folder>...`: their audit over levels' scenes, offline). Exit code 0
// when every check passes.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <map>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "engine/gfx/smoothing_groups.h"
#include "engine/gfx/texture_mapping.h"
#include "engine/gfx/water_tess.h"
#include "tests/no_error_dialogs.h"
#include "tests/mesh_shape_check_normals.h"

namespace {

namespace smoothing = render::smoothing;

constexpr float kPi = std::numbers::pi_v<float>;
constexpr uint32_t kStride = 36; // position, normal, colour, one pair of texture coordinates
constexpr int kNormalAt = 12;
constexpr int kColourAt = 24;
constexpr int kUvAt = 28;
constexpr std::size_t kFloat3 = 12;
constexpr std::size_t kFloat2 = 8;
constexpr float kTinyArea = 1.0e-6F;
constexpr float kSlack = 1.0e-4F;
constexpr uint8_t kGrey = 0x80;

int& failures()
{
    static int count = 0;
    return count;
}

void expect(bool ok, const char* what)
{
    if (!ok) {
        ++failures();
        std::printf("FAIL: %s\n", what);
    }
}

struct P3 {
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
};
P3 sub(P3 a, P3 b) { return {.x = a.x - b.x, .y = a.y - b.y, .z = a.z - b.z}; }
P3 cross(P3 a, P3 b)
{
    return {.x = (a.y * b.z) - (a.z * b.y), .y = (a.z * b.x) - (a.x * b.z), .z = (a.x * b.y) - (a.y * b.x)};
}
float dot(P3 a, P3 b) { return (a.x * b.x) + (a.y * b.y) + (a.z * b.z); }

using Corners = std::array<uint16_t, 3>;

// A mesh being made: vertices (position, normal, colour, uv) and triangles, then a strip of them.
struct Mesh {
    std::vector<uint8_t> bytes;
    uint32_t count = 0;
    std::vector<Corners> triangles;

    uint16_t add(P3 point, P3 normal, std::array<float, 2> uv)
    {
        const std::size_t at = bytes.size();
        bytes.resize(at + kStride);
        const std::span<uint8_t> vertex = std::span(bytes).subspan(at, kStride);
        const std::array<float, 3> position{point.x, point.y, point.z};
        const std::array<float, 3> facing{normal.x, normal.y, normal.z};
        const std::array<uint8_t, 4> colour{kGrey, kGrey / 2, kGrey / 4, kGrey};
        std::memcpy(vertex.data(), position.data(), kFloat3);
        std::memcpy(vertex.subspan(kNormalAt).data(), facing.data(), kFloat3);
        std::memcpy(vertex.subspan(kColourAt).data(), colour.data(), colour.size());
        std::memcpy(vertex.subspan(kUvAt).data(), uv.data(), kFloat2);
        return static_cast<uint16_t>(count++);
    }
    void quad(uint16_t first, uint16_t second, uint16_t third, uint16_t fourth) // (counter-clockwise from outside)
    {
        triangles.push_back({first, second, third});
        triangles.push_back({first, third, fourth});
    }
    // The triangles as one strip: each its own run, joined by degenerate triangles, at an even position.
    [[nodiscard]] std::vector<uint16_t> strip() const
    {
        std::vector<uint16_t> out;
        for (const Corners& triangle : triangles) {
            if (!out.empty()) {
                out.push_back(out.back());
                out.push_back(core::at(triangle, 0));
                if ((out.size() & 1U) != 0U) {
                    out.push_back(core::at(triangle, 0));
                }
            }
            out.insert(out.end(), triangle.begin(), triangle.end());
        }
        return out;
    }
};

smoothing::VertexLayout layout()
{
    return {.stride = kStride, .normal_offset = kNormalAt, .colour_offset = kColourAt, .uv_offset = kUvAt, .uv_sets = 1};
}

std::span<const uint8_t> vertex_of(std::span<const uint8_t> bytes, uint32_t index)
{
    return bytes.subspan(std::size_t{kStride} * index, kStride);
}
P3 position(std::span<const uint8_t> bytes, uint32_t index)
{
    std::array<float, 3> floats{};
    std::memcpy(floats.data(), vertex_of(bytes, index).data(), kFloat3);
    return {.x = core::at(floats, 0), .y = core::at(floats, 1), .z = core::at(floats, 2)};
}
std::array<float, 2> uv_of(std::span<const uint8_t> bytes, uint32_t index)
{
    std::array<float, 2> floats{};
    std::memcpy(floats.data(), vertex_of(bytes, index).subspan(kUvAt).data(), kFloat2);
    return floats;
}
bool finite_vertex(std::span<const uint8_t> bytes, uint32_t index)
{
    constexpr std::size_t kPositionAndNormal = 6;
    std::array<float, kPositionAndNormal> floats{};
    std::memcpy(floats.data(), vertex_of(bytes, index).data(), sizeof(floats));
    const std::array<float, 2> uv = uv_of(bytes, index);
    return std::ranges::all_of(floats, [](float value) { return std::isfinite(value); }) && std::isfinite(core::at(uv, 0)) &&
           std::isfinite(core::at(uv, 1));
}

using Bits = std::tuple<uint32_t, uint32_t, uint32_t>;
Bits bits_of(P3 point)
{
    std::array<uint32_t, 3> bits{};
    const std::array<float, 3> floats{point.x, point.y, point.z};
    std::memcpy(bits.data(), floats.data(), sizeof(bits));
    return {core::at(bits, 0), core::at(bits, 1), core::at(bits, 2)};
}
P3 point_of(const Bits& bits)
{
    const std::array<uint32_t, 3> words{std::get<0>(bits), std::get<1>(bits), std::get<2>(bits)};
    std::array<float, 3> floats{};
    std::memcpy(floats.data(), words.data(), sizeof(floats));
    return {.x = core::at(floats, 0), .y = core::at(floats, 1), .z = core::at(floats, 2)};
}

// The result's drawn triangles (not degenerate by position), each edge counted by welded position and direction:
// every edge not on `boundary` must be used once each way. The number of edges that aren't.
template <typename Result>
int open_edges(const Result& result, bool (*boundary)(P3, P3))
{
    std::map<Bits, int> weld;
    std::map<std::pair<int, int>, int> directed;
    for (const Corners& triangle : smoothing::strip_triangles(result.strip)) {
        std::array<int, 3> welded{};
        for (std::size_t k = 0; k < 3; ++k) {
            const Bits bits = bits_of(position(result.vertices, core::at(triangle, k)));
            core::at(welded, k) = weld.try_emplace(bits, static_cast<int>(weld.size())).first->second;
        }
        if (std::get<0>(welded) == std::get<1>(welded) || std::get<1>(welded) == std::get<2>(welded) ||
            std::get<0>(welded) == std::get<2>(welded)) {
            continue; // (a sliver along a straight edge)
        }
        for (std::size_t k = 0; k < 3; ++k) {
            ++directed[{core::at(welded, k), core::at(welded, (k + 1) % 3)}];
        }
    }
    std::map<int, P3> where;
    for (const auto& [bits, id] : weld) {
        where.emplace(id, point_of(bits));
    }
    int open = 0;
    for (const auto& [edge, uses] : directed) {
        const auto back = directed.find({edge.second, edge.first});
        const int other = back == directed.end() ? 0 : back->second;
        if ((uses != 1 || other != 1) && !boundary(where.at(edge.first), where.at(edge.second))) {
            ++open;
        }
    }
    return open;
}

// strip_triangles: odd triangles turned round, degenerate ones left out.
void check_strip()
{
    constexpr uint16_t kLast = 5;
    constexpr std::array<uint16_t, 7> kStrip{0, 1, 2, 3, 3, 4, kLast};
    const auto triangles = smoothing::strip_triangles(kStrip);
    expect(triangles.size() == 3 && core::at(triangles, 0) == Corners{0, 1, 2} && core::at(triangles, 1) == Corners{2, 1, 3} &&
               core::at(triangles, 2) == Corners{3, 4, kLast},
           "strip_triangles: order and winding");
}

// --- the water's grid (water_tess.h) ---

namespace water_tess = render::water_tess;

constexpr float kWaterTile = 64.0F; // (the quads' texture coordinates: the position / this)

// A flat quad at y = 0 from x0 to x1, z0 to z1 (two triangles facing up; texture coordinates the position / 64).
Mesh water_quad(float x0, float x1, float z0, float z1, bool flip = false)
{
    constexpr P3 kUp{.x = 0.0F, .y = 1.0F, .z = 0.0F};
    Mesh mesh;
    const auto at = [&](float x, float z) { return mesh.add({.x = x, .y = 0.0F, .z = z}, kUp, {x / kWaterTile, z / kWaterTile}); };
    const uint16_t a = at(x0, z0);
    const uint16_t b = at(x1, z0);
    const uint16_t c = at(x1, z1);
    const uint16_t d = at(x0, z1);
    if (flip) {
        mesh.quad(a, d, c, b);
    } else {
        mesh.quad(a, b, c, d);
    }
    return mesh;
}

float signed_area_y(P3 a, P3 b, P3 c) { return 0.5F * cross(sub(b, a), sub(c, a)).y; }

// The drawn triangles' area (the y of their normals), the longest edge of those with an area, and how many of those are
// wound against `sign`.
struct Cover {
    double area = 0.0;
    float longest = 0.0F;
    int backwards = 0;
};
Cover cover_of(std::span<const uint8_t> vertices, std::span<const uint16_t> strip, float sign)
{
    Cover cover;
    for (const Corners& triangle : smoothing::strip_triangles(strip)) {
        const P3 a = position(vertices, core::at(triangle, 0));
        const P3 b = position(vertices, core::at(triangle, 1));
        const P3 c = position(vertices, core::at(triangle, 2));
        const float area = signed_area_y(a, b, c);
        cover.area += area;
        if (std::fabs(area) <= kTinyArea) {
            continue; // (a sliver along an edge with fewer pieces)
        }
        cover.backwards += area * sign < 0.0F ? 1 : 0;
        for (const auto& [from, to] : {std::pair{a, b}, std::pair{b, c}, std::pair{c, a}}) {
            const P3 edge = sub(to, from);
            cover.longest = std::max(cover.longest, std::sqrt(dot(edge, edge)));
        }
    }
    return cover;
}

constexpr float kQuadX = 600.0F;
constexpr float kQuadNear = 20.0F;
constexpr float kQuadFar = 900.0F;
bool on_sea_rim(P3 a, P3 b)
{
    const auto both = [](float p, float q, float r) { return p == r && q == r; };
    return both(a.x, b.x, -kQuadX) || both(a.x, b.x, kQuadX) || both(a.z, b.z, kQuadNear) || both(a.z, b.z, kQuadFar);
}

// The points of a split mesh's drawn triangles on the line x = kQuadX, sorted, each once (as bits).
std::vector<Bits> on_shared_x(const water_tess::Result& result)
{
    std::vector<Bits> points;
    for (const Corners& triangle : smoothing::strip_triangles(result.strip)) {
        for (const uint16_t index : triangle) {
            const P3 point = position(result.vertices, index);
            if (point.x == kQuadX) {
                points.push_back(bits_of(point));
            }
        }
    }
    std::ranges::sort(points);
    const auto [first, last] = std::ranges::unique(points);
    points.erase(first, last);
    return points;
}

void check_water_grid()
{
    const water_tess::Options options;
    constexpr uint32_t kMost16 = 0xFFFF;
    // the sea: 1200 x 880 in two triangles
    const Mesh sea = water_quad(-kQuadX, kQuadX, kQuadNear, kQuadFar);
    const std::vector<uint16_t> strip = sea.strip();
    const water_tess::Result split = water_tess::subdivide(sea.bytes, sea.count, layout(), strip, options);
    expect(split.changed && split.spacing == options.spacing, "water grid: the sea split at the spacing asked for");
    expect(split.vertex_count > sea.count && split.vertex_count <= kMost16 && split.strip.size() <= kMost16,
           "water grid: more vertices, within 16 bits");
    expect(split.vertices.size() >= sea.bytes.size() && std::memcmp(split.vertices.data(), sea.bytes.data(), sea.bytes.size()) == 0,
           "water grid: the original vertices first and unchanged");
    const Cover before = cover_of(sea.bytes, strip, 1.0F);
    const float sign = before.area > 0.0 ? 1.0F : -1.0F;
    const Cover after = cover_of(split.vertices, split.strip, sign);
    constexpr double kAreaSlack = 1.0e-5;
    expect(std::fabs(after.area - before.area) <= std::fabs(before.area) * kAreaSlack, "water grid: the same area covered");
    expect(after.backwards == 0, "water grid: every triangle wound as the original");
    // (a cell's edges at most the spacing; one beside an edge with fewer pieces has its border point moved by up to half
    // of that edge's piece)
    constexpr float kBorderStretch = 1.5F;
    expect(after.longest <= options.spacing * kBorderStretch, "water grid: every drawn edge at most 1.5 x the spacing");
    expect(open_edges(split, on_sea_rim) == 0, "water grid: every inside edge shared by two triangles wound opposite ways");
    bool blended = true;
    bool finite = true;
    constexpr float kUvSlack = 1.0e-3F;
    constexpr std::size_t kColourBytes = 4;
    for (uint32_t index = 0; index < split.vertex_count; ++index) {
        const P3 point = position(split.vertices, index);
        const std::array<float, 2> uv = uv_of(split.vertices, index);
        blended = blended && std::fabs(core::at(uv, 0) - (point.x / kWaterTile)) <= kUvSlack &&
                  std::fabs(core::at(uv, 1) - (point.z / kWaterTile)) <= kUvSlack && point.y == 0.0F &&
                  std::memcmp(vertex_of(split.vertices, index).subspan(kColourAt).data(),
                              vertex_of(sea.bytes, 0).subspan(kColourAt).data(), kColourBytes) == 0;
        finite = finite && finite_vertex(split.vertices, index);
    }
    expect(blended, "water grid: texture coordinates, colours and height blended from the corners");
    expect(finite, "water grid: nothing NaN");

    // a canal beside it, narrower and wound the other way: the shared side x = 600 split at the same points
    constexpr float kCanal = 760.0F;
    const Mesh canal = water_quad(kQuadX, kCanal, kQuadNear, kQuadFar, true);
    const water_tess::Result beside = water_tess::subdivide(canal.bytes, canal.count, layout(), canal.strip(), options);
    const std::vector<Bits> left = on_shared_x(split);
    const std::vector<Bits> right = on_shared_x(beside);
    expect(beside.changed && left.size() > 2 && left == right, "water grid: two meshes side by side meet at the same points to the bit");

    // left alone: a waterfall (a vertical quad), a quad smaller than the spacing, an index past the vertices
    Mesh fall;
    constexpr P3 kOut{.x = 0.0F, .y = 0.0F, .z = -1.0F};
    constexpr float kFallSize = 400.0F;
    const uint16_t f0 = fall.add({.x = 0.0F, .y = 0.0F, .z = 0.0F}, kOut, {0.0F, 0.0F});
    const uint16_t f1 = fall.add({.x = kFallSize, .y = 0.0F, .z = 0.0F}, kOut, {1.0F, 0.0F});
    const uint16_t f2 = fall.add({.x = kFallSize, .y = kFallSize, .z = 0.0F}, kOut, {1.0F, 1.0F});
    const uint16_t f3 = fall.add({.x = 0.0F, .y = kFallSize, .z = 0.0F}, kOut, {0.0F, 1.0F});
    fall.quad(f0, f1, f2, f3);
    const water_tess::Result falls = water_tess::subdivide(fall.bytes, fall.count, layout(), fall.strip(), options);
    expect(!falls.changed && std::string_view(falls.why) == "not flat", "water grid: a waterfall left alone");
    constexpr float kSmall = 20.0F;
    const Mesh puddle = water_quad(0.0F, kSmall, 0.0F, kSmall);
    expect(!water_tess::subdivide(puddle.bytes, puddle.count, layout(), puddle.strip(), options).changed,
           "water grid: a quad smaller than the spacing left alone");
    std::vector<uint16_t> broken = strip;
    broken.back() = static_cast<uint16_t>(sea.count);
    expect(!water_tess::subdivide(sea.bytes, sea.count, layout(), broken, options).changed, "water grid: an index past the vertices left alone");

    // a huge quad: split coarser (the edges' cap, then a wider spacing) within 16 bits
    constexpr float kHugeSide = 40000.0F;
    const Mesh ocean = water_quad(-kHugeSide, kHugeSide, -kHugeSide, kHugeSide);
    const water_tess::Result huge = water_tess::subdivide(ocean.bytes, ocean.count, layout(), ocean.strip(), options);
    expect(huge.changed && huge.vertex_count <= kMost16 && huge.strip.size() <= kMost16 &&
               cover_of(huge.vertices, huge.strip, sign).backwards == 0,
           "water grid: a huge quad split within 16 bits");
    std::printf("water grid: the sea %u -> %u triangles (%u vertices, %zu indices); the canal %u -> %u; a huge quad %u -> %u at "
                "spacing %.0f\n",
                split.triangles, split.made, split.vertex_count, split.strip.size(), beside.triangles, beside.made, huge.triangles,
                huge.made, static_cast<double>(huge.spacing));
}

} // namespace

// (round TRAIN - engine/gfx/texture_mapping.h) Texture coordinates that place nothing: a ceiling's two triangles mapped
// along x alone (v the same at every corner - Training's ceiling), a sound triangle sharing a corner with them and a thin
// trim strip mapped lengthwise. The ceiling's triangles get world-aligned coordinates at the density their u had (the
// texture's size kept, its stretch 1:1), the shared corner copied for them (the sound triangle keeps its own), the strip
// made again with the same triangles wound the same way; the sound triangle and the thin strip untouched.
void check_texture_placing()
{
    namespace mapping = render::texture_mapping;
    constexpr float kDensity = 0.002F; // u per world unit along x
    constexpr uint32_t kTexels = 256;
    struct V {
        P3 p;
        float u = 0.0F;
        float v = 0.0F;
    };
    const std::vector<V> corners = {
        // the ceiling (y 984, 1000 x 1000), u along x, v 0.5 everywhere
        {{0.0F, 984.0F, 0.0F}, 0.0F, 0.5F},
        {{1000.0F, 984.0F, 0.0F}, 1000.0F * kDensity, 0.5F},
        {{0.0F, 984.0F, 1000.0F}, 0.0F, 0.5F},
        {{1000.0F, 984.0F, 1000.0F}, 1000.0F * kDensity, 0.5F},
        // a sound triangle beside it, sharing corner 3
        {{1500.0F, 984.0F, 1000.0F}, 3.0F, 2.5F},
        {{1500.0F, 984.0F, 0.0F}, 3.0F, 0.5F},
        // a trim strip 1000 long and 0.5 wide, mapped along its length (v the same)
        {{0.0F, 0.0F, 3000.0F}, 0.0F, 0.25F},
        {{1000.0F, 0.0F, 3000.0F}, 2.0F, 0.25F},
        {{0.0F, 0.5F, 3000.0F}, 0.0F, 0.25F},
        {{1000.0F, 0.5F, 3000.0F}, 2.0F, 0.25F},
    };
    std::vector<uint8_t> bytes(corners.size() * kStride, 0);
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const V& c = core::at(corners, i);
        const std::array<float, 3> p = {c.p.x, c.p.y, c.p.z};
        const std::array<float, 3> n = {0.0F, -1.0F, 0.0F};
        const std::array<float, 2> uv = {c.u, c.v};
        std::memcpy(&core::at(bytes, i * kStride), p.data(), kFloat3);
        std::memcpy(&core::at(bytes, (i * kStride) + kNormalAt), n.data(), kFloat3);
        std::memcpy(&core::at(bytes, (i * kStride) + kUvAt), uv.data(), kFloat2);
    }
    const std::vector<uint16_t> strip = {0, 1, 2, 3, 3, 3, 4, 5, 5, 6, 6, 7, 8, 9};
    const smoothing::VertexLayout layout = {.stride = kStride, .normal_offset = kNormalAt, .colour_offset = kColourAt,
                                       .uv_offset = kUvAt, .uv_sets = 1};
    const auto count = static_cast<uint32_t>(corners.size());
    const mapping::Result result = mapping::world_aligned(bytes, count, layout, strip, kTexels);
    expect(result.changed, "texture placing: the ceiling changed");
    expect(result.placing_nothing == 2, "texture placing: the ceiling's two triangles found (not the sound one, not the trim)");
    expect(result.sources.size() == 1 && result.sources.front() == 3,
           "texture placing: the corner the sound triangle shares copied, once");
    expect(result.vertex_count == count + 1 && result.vertex_bytes.size() == std::size_t{result.vertex_count} * kStride,
           "texture placing: the copy follows the vertices");
    expect(std::abs(result.density - kDensity) < 1.0e-6F, "texture placing: the density the u had");
    const auto position = [&](uint16_t v) {
        std::array<float, 3> p{};
        std::memcpy(p.data(), &core::at(result.vertex_bytes, std::size_t{v} * kStride), kFloat3);
        return p;
    };
    const auto uv_of = [&](uint16_t v) {
        std::array<float, 2> uv{};
        std::memcpy(uv.data(), &core::at(result.vertex_bytes, (std::size_t{v} * kStride) + kUvAt), kFloat2);
        return uv;
    };
    const std::vector<std::array<uint16_t, 3>> before = smoothing::strip_triangles(strip);
    const std::vector<std::array<uint16_t, 3>> after = smoothing::strip_triangles(result.strip);
    expect(before.size() == after.size(), "texture placing: the same triangles drawn");
    for (std::size_t t = 0; t < std::min(before.size(), after.size()); ++t) {
        bool same = true;
        for (std::size_t c = 0; c < 3; ++c) {
            const auto a = core::at(corners, core::at(core::at(before, t), c)).p;
            const auto b = position(core::at(core::at(after, t), c));
            same = same && a.x == std::get<0>(b) && a.y == std::get<1>(b) && a.z == std::get<2>(b);
        }
        expect(same, "texture placing: each triangle's corners where they were, in the same order (wound the same)");
        std::array<std::array<float, 3>, 3> at{};
        std::array<std::array<float, 2>, 3> uv{};
        for (std::size_t c = 0; c < 3; ++c) {
            core::at(at, c) = position(core::at(core::at(after, t), c));
            core::at(uv, c) = uv_of(core::at(core::at(after, t), c));
        }
        const mapping::Stretch stretch = mapping::stretch_of(at, uv);
        if (t < 2) {
            expect(std::abs(stretch.most - kDensity) < 1.0e-6F && std::abs(stretch.least - kDensity) < 1.0e-6F,
                   "texture placing: the ceiling's texture laid 1:1 at its density");
        }
    }
    for (const uint16_t v : {4, 5, 6, 7, 8, 9}) {
        const std::array<float, 2> uv = uv_of(v);
        expect(std::get<0>(uv) == core::at(corners, v).u && std::get<1>(uv) == core::at(corners, v).v,
               "texture placing: the sound triangle's and the trim's coordinates kept");
    }
    expect(std::get<0>(uv_of(3)) == core::at(corners, 3).u && std::get<1>(uv_of(3)) == core::at(corners, 3).v,
           "texture placing: the shared corner kept for the sound triangle");
    expect(result.largest <= (1000.0F * kDensity) + 1.0F, "texture placing: the coordinates near 0");
    // the same ceiling lit by the art (its corners' colour grey, not black): the artists' own mapping - kept
    std::vector<uint8_t> lit = bytes;
    constexpr uint32_t kGreyWord = 0x80808080U;
    for (std::size_t i = 0; i < 4; ++i) {
        std::memcpy(&core::at(lit, (i * kStride) + kColourAt), &kGreyWord, sizeof(kGreyWord));
    }
    const mapping::Result kept = mapping::world_aligned(lit, count, layout, strip, kTexels);
    expect(!kept.changed && kept.placing_nothing == 2 && kept.shown == 2,
           "texture placing: a rank-one map the art lit is kept");
    // the rule alone: a sound map, a rank-one map on a narrow triangle
    expect(!mapping::places_nothing({{{0, 0, 0}, {10, 0, 0}, {0, 0, 10}}}, {{{0, 0}, {1, 0}, {0, 1}}}, kTexels),
           "texture placing: a sound map places");
    expect(!mapping::places_nothing({{{0, 0, 0}, {1000, 0, 0}, {0, 0, 0.5F}}}, {{{0, 0}, {2, 0}, {0, 0}}}, kTexels),
           "texture placing: a thin trim mapped lengthwise left alone");
    expect(mapping::places_nothing({{{0, 0, 0}, {1000, 0, 0}, {0, 0, 1000}}}, {{{0, 0.5F}, {2, 0.5F}, {0, 0.5F}}}, kTexels),
           "texture placing: a wide triangle mapped along one direction found");
}

int main(int argc, char** argv)
{
    tests::no_error_dialogs();
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
    // (round RAMP1) `--normals <a level's folder>...`: the shading normals' audit over the levels' scenes
    if (args.size() > 2 && std::string_view(core::at(args, 1)) == "--normals") {
        // (`--gap <units>` first: the curves' bound tried)
        std::vector<std::filesystem::path> folders;
        float gap = 0.0F;
        for (std::size_t i = 2; i < args.size(); ++i) {
            if (std::string_view(core::at(args, i)) == "--gap" && i + 1 < args.size()) {
                gap = std::strtof(core::at(args, ++i), nullptr);
            } else {
                folders.emplace_back(core::at(args, i));
            }
        }
        return tests::audit_shade_normals(folders, gap) ? 0 : 1;
    }
    check_strip();
    check_water_grid();
    check_texture_placing();
    failures() += tests::check_shade_normals(); // (round RAMP1: mesh_shape_check_normals.h)
    if (failures() != 0) {
        std::printf("%d check(s) failed\n", failures());
        return 1;
    }
    std::printf("mesh_shape_check: all checks passed\n");
    return 0;
}
