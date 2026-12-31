// NOT ORIGINAL - (round RAMP1) thug2_mesh_shape_check: the shading normals of meshes without normals (mesh_shape_check_normals.h).
#include "tests/mesh_shape_check_normals.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <iterator>
#include <numbers>
#include <ratio>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "engine/gfx/rt_brdf.h"
#include "engine/gfx/shade_normals.h"
#include "engine/gfx/smoothing_groups.h"
#include "formats/scene_format.h"

namespace tests {

namespace {

namespace shade = render::shade_normals;
using shade::Vec3;

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kDegrees = 180.0F / kPi;
constexpr uint32_t kStride = 24; // position, colour, one pair of texture coordinates: no normal
constexpr std::size_t kFloat3 = 12;
constexpr float kExact = 0.01F; // degrees: the same direction
constexpr float kApartDegrees = 8.0F; // two normals at one point further apart than this: an edge seen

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
Vec3 sub(const Vec3& a, const Vec3& b)
{
    return {core::at(a, 0) - core::at(b, 0), core::at(a, 1) - core::at(b, 1), core::at(a, 2) - core::at(b, 2)};
}
Vec3 unit(const Vec3& a)
{
    const float length = std::sqrt(dot(a, a));
    return length > 0.0F ? Vec3{core::at(a, 0) / length, core::at(a, 1) / length, core::at(a, 2) / length} : Vec3{};
}
// (by the cross product: acos loses a hundredth of a degree near 0)
float degrees_between(const Vec3& a, const Vec3& b)
{
    const Vec3 across = cross(a, b);
    return std::atan2(std::sqrt(dot(across, across)), dot(a, b)) * kDegrees;
}

// A mesh without normals being made: vertices and one strip (each quad a run of its own).
struct Mesh {
    std::vector<uint8_t> bytes;
    uint32_t count = 0;
    std::vector<uint16_t> strip;
    std::vector<uint16_t> second; // a further level of detail (empty: none)
    std::vector<std::array<uint16_t, 4>> quads;

    uint16_t add(const Vec3& point)
    {
        const std::size_t at = bytes.size();
        bytes.resize(at + kStride);
        std::memcpy(std::span(bytes).subspan(at, kFloat3).data(), point.data(), kFloat3);
        // (a colour and texture coordinates of its own, so a copy can be told to be whole)
        const auto mark = static_cast<uint8_t>(count);
        for (std::size_t k = kFloat3; k < kStride; ++k) {
            core::at(bytes, at + k) = static_cast<uint8_t>(mark + k);
        }
        return static_cast<uint16_t>(count++);
    }
    static void quad_into(std::vector<uint16_t>* out, const std::array<uint16_t, 4>& corners) // (counter-clockwise)
    {
        // (the strip a, b, d, c draws a-b-d and b-c-d turned back round: both counter-clockwise)
        const std::array<uint16_t, 4> run{core::at(corners, 0), core::at(corners, 1), core::at(corners, 3), core::at(corners, 2)};
        if (!out->empty()) {
            out->push_back(out->back());
            out->push_back(core::at(run, 0));
            if ((out->size() & 1U) != 0U) {
                out->push_back(core::at(run, 0));
            }
        }
        out->insert(out->end(), run.begin(), run.end());
    }
    void quad(uint16_t a, uint16_t b, uint16_t c, uint16_t d)
    {
        quads.push_back({a, b, c, d});
        quad_into(&strip, {a, b, c, d});
    }
};

// A profile in the (z, y) plane pulled along x from x0 to x1: its points shared by the quads on both sides of each,
// facing the side `cross(next - point, +x)` points to.
struct Profile {
    std::vector<std::array<float, 2>> points; // z, y
};
Mesh extrude(const Profile& profile, float x0, float x1, std::size_t first = 0, std::size_t last = ~std::size_t{0})
{
    Mesh mesh;
    last = std::min(last, profile.points.size() - 1);
    std::vector<std::array<uint16_t, 2>> at;
    for (std::size_t i = first; i <= last; ++i) {
        const auto& [z, y] = core::at(profile.points, i);
        at.push_back({mesh.add({x0, y, z}), mesh.add({x1, y, z})});
    }
    for (std::size_t i = 0; i + 1 < at.size(); ++i) {
        const auto& lower = core::at(at, i);
        const auto& upper = core::at(at, i + 1);
        mesh.quad(core::at(lower, 0), core::at(upper, 0), core::at(upper, 1), core::at(lower, 1));
    }
    return mesh;
}
// A profile segment's facing as extrude winds it.
Vec3 segment_normal(const Profile& profile, std::size_t segment)
{
    const auto& [z0, y0] = core::at(profile.points, segment);
    const auto& [z1, y1] = core::at(profile.points, segment + 1);
    return unit(cross(Vec3{0.0F, y1 - y0, z1 - z0}, Vec3{1.0F, 0.0F, 0.0F}));
}

// The scene of some meshes: each analysed (its vertices repeated where it must), then the scene's pass.
struct Made {
    std::vector<shade::MeshShape> shapes;
    std::vector<shade::Split> splits;
    std::vector<std::vector<Vec3>> normals;
    shade::Audit audit;
};
Made make(std::span<const Mesh> meshes, shade::Weight weight = shade::Weight::kFace)
{
    Made out;
    shade::Options options;
    options.weight = weight;
    for (const Mesh& mesh : meshes) {
        std::vector<std::span<const uint16_t>> strips{std::span<const uint16_t>(mesh.strip)};
        if (!mesh.second.empty()) {
            strips.emplace_back(mesh.second);
        }
        shade::MeshShape shape;
        out.splits.push_back(shade::analyse(mesh.bytes, mesh.count, kStride, strips, true, options, &shape));
        out.shapes.push_back(std::move(shape));
    }
    out.normals = shade::scene_normals(out.shapes, options, &out.audit);
    return out;
}

// The normal the scene gave the vertex of `mesh` at `point` that a face facing `face` uses (the copy nearest it).
Vec3 normal_at(const Made& made, std::size_t mesh, const Vec3& point, const Vec3& face)
{
    const shade::MeshShape& shape = core::at(made.shapes, mesh);
    Vec3 best{};
    float facing = -2.0F;
    for (std::size_t vertex = 0; vertex < shape.positions.size(); ++vertex) {
        if (core::at(shape.positions, vertex) == point && dot(core::at(core::at(made.normals, mesh), vertex), face) > facing) {
            best = core::at(core::at(made.normals, mesh), vertex);
            facing = dot(best, face);
        }
    }
    return best;
}

// --- the weights compared: five profiles, three weights (shade_normals.h Weight) ---

constexpr float kRadius = 120.0F;
constexpr float kWide = 60.0F;

// A quarter circle's points from the floor's level up, at the angles given (degrees, rising), its centre at (z 0, y R).
void add_arc(Profile* profile, std::span<const float> angles)
{
    for (const float angle : angles) {
        const float turn = angle / kDegrees;
        profile->points.push_back({kRadius * std::sin(turn), kRadius - (kRadius * std::cos(turn))});
    }
}
Vec3 arc_normal(float angle) { return {0.0F, std::cos(angle / kDegrees), -std::sin(angle / kDegrees)}; }

struct Compared {
    float flat_tilt = 0.0F; // the big flat face's corner normals off its own facing, degrees, at most
    float arc_error = 0.0F; // the curve's vertices' normals off the circle's, degrees, at most (inner vertices)
};

// A floor of `floor` units, then the arc at `angles` (0 first), then - `deck` above 0 - a deck behind the top.
Compared compare_pipe(shade::Weight weight, float floor, std::span<const float> angles, float deck)
{
    Profile profile;
    if (floor > 0.0F) {
        profile.points.push_back({-floor, 0.0F});
    }
    add_arc(&profile, angles);
    if (deck > 0.0F) {
        const auto top = profile.points.back();
        profile.points.push_back({core::at(top, 0) + deck, core::at(top, 1)});
    }
    const std::array<Mesh, 1> meshes{extrude(profile, 0.0F, kWide)};
    const Made made = make(meshes, weight);
    Compared out;
    const std::size_t first_arc = floor > 0.0F ? 1 : 0;
    const Vec3 up{0.0F, 1.0F, 0.0F};
    for (const float x : {0.0F, kWide}) {
        if (floor > 0.0F) {
            out.flat_tilt = std::max(out.flat_tilt, degrees_between(normal_at(made, 0, {x, 0.0F, -floor}, up), up));
            out.flat_tilt = std::max(out.flat_tilt, degrees_between(normal_at(made, 0, {x, 0.0F, 0.0F}, up), up));
        }
        if (deck > 0.0F) {
            const auto& [z, y] = profile.points.back();
            out.flat_tilt = std::max(out.flat_tilt, degrees_between(normal_at(made, 0, {x, y, z}, up), up));
            const auto& [z1, y1] = core::at(profile.points, profile.points.size() - 2);
            out.flat_tilt = std::max(out.flat_tilt, degrees_between(normal_at(made, 0, {x, y1, z1}, up), up));
        }
        // (the arc's inner vertices: its two ends have one strip each - half a step off whatever the weight)
        for (std::size_t i = 1; i + 1 < angles.size(); ++i) {
            const auto& [z, y] = core::at(profile.points, first_arc + i);
            const Vec3 truth = arc_normal(core::at(angles, i));
            out.arc_error = std::max(out.arc_error, degrees_between(normal_at(made, 0, {x, y, z}, truth), truth));
        }
    }
    return out;
}

// Two walls of `wall` units with a bevel of `bevel` units at 45 degrees between them.
Compared compare_bevel(shade::Weight weight, float wall, float bevel)
{
    Profile profile;
    const float step = bevel * std::sqrt(0.5F);
    profile.points = {{0.0F, 0.0F}, {0.0F, wall}, {step, wall + step}, {step + wall, wall + step}};
    const std::array<Mesh, 1> meshes{extrude(profile, 0.0F, kWide)};
    const Made made = make(meshes, weight);
    Compared out;
    for (const std::size_t segment : {std::size_t{0}, std::size_t{2}}) {
        const Vec3 face = segment_normal(profile, segment);
        for (const std::size_t end : {segment, segment + 1}) {
            const auto& [z, y] = core::at(profile.points, end);
            out.flat_tilt = std::max(out.flat_tilt, degrees_between(normal_at(made, 0, {0.0F, y, z}, face), face));
        }
    }
    return out;
}

void check_weights()
{
    constexpr std::array<float, 9> kEven{0.0F, 11.25F, 22.5F, 33.75F, 45.0F, 56.25F, 67.5F, 78.75F, 90.0F};
    constexpr std::array<float, 8> kUneven{0.0F, 5.0F, 25.0F, 35.0F, 40.0F, 60.0F, 70.0F, 90.0F};
    constexpr float kFloorWide = 300.0F;
    constexpr float kDeckWide = 80.0F;
    constexpr float kWall = 200.0F;
    constexpr float kBevel = 10.0F;
    constexpr std::array<std::pair<shade::Weight, const char*>, 3> kWeights{
        {{shade::Weight::kFace, "face"}, {shade::Weight::kAngle, "angle"}, {shade::Weight::kArc, "arc"}}};
    std::printf("the weights compared (degrees: a flat face's normal moved / the curve's normals off the circle's)\n");
    std::printf("  %-6s %-22s %-22s %-14s %-12s %-12s\n", "weight", "floor to quarter pipe", "deck to coping",
                "wall-bevel-wall", "even pipe", "uneven pipe");
    for (const auto& [weight, name] : kWeights) {
        const Compared floor = compare_pipe(weight, kFloorWide, kEven, 0.0F);
        const Compared deck = compare_pipe(weight, 0.0F, kEven, kDeckWide);
        const Compared bevel = compare_bevel(weight, kWall, kBevel);
        const Compared even = compare_pipe(weight, 0.0F, kEven, 0.0F);
        const Compared uneven = compare_pipe(weight, 0.0F, kUneven, 0.0F);
        std::printf("  %-6s %6.2f / %-13.2f %6.2f / %-13.2f %-14.2f %-12.2f %-12.2f\n", name,
                    static_cast<double>(floor.flat_tilt), static_cast<double>(floor.arc_error),
                    static_cast<double>(deck.flat_tilt), static_cast<double>(deck.arc_error),
                    static_cast<double>(bevel.flat_tilt), static_cast<double>(even.arc_error),
                    static_cast<double>(uneven.arc_error));
        if (weight != shade::Weight::kFace) {
            continue;
        }
        // the rule: the flats stay flat, an even curve is the circle's, an uneven one stays within its largest step
        constexpr float kFlatMost = 1.5F;
        constexpr float kBevelMost = 2.5F;
        constexpr float kEvenMost = 0.05F;
        constexpr float kUnevenMost = 10.0F;
        expect(floor.flat_tilt < kFlatMost, "the floor before a quarter pipe stays flat");
        expect(deck.flat_tilt < kExact, "the deck behind the coping is exactly flat (a hard edge)");
        expect(bevel.flat_tilt < kBevelMost, "the walls beside a bevel stay flat");
        expect(even.arc_error < kEvenMost, "an even pipe's normals are the circle's");
        expect(uneven.arc_error < kUnevenMost, "an uneven pipe's normals stay near the circle's");
    }
}

// --- one mesh: the vertices repeated at hard edges, the picture's triangles unchanged ---

struct Corner {
    Vec3 point;
    std::array<uint8_t, kStride - kFloat3> rest{};
    bool operator==(const Corner&) const = default;
};
// A strip's triangles as drawn (their corners' whole vertices, each triangle turned to start at its lowest corner).
std::vector<std::array<Corner, 3>> drawn(std::span<const uint8_t> bytes, std::span<const uint16_t> strip)
{
    std::vector<std::array<Corner, 3>> out;
    for (const std::array<uint16_t, 3>& triangle : render::smoothing::strip_triangles(strip)) {
        std::array<Corner, 3> corners{};
        for (std::size_t k = 0; k < 3; ++k) {
            const std::span<const uint8_t> vertex = bytes.subspan(std::size_t{core::at(triangle, k)} * kStride, kStride);
            std::memcpy(core::at(corners, k).point.data(), vertex.data(), kFloat3);
            std::memcpy(core::at(corners, k).rest.data(), vertex.subspan(kFloat3).data(), kStride - kFloat3);
        }
        const Vec3 doubled = cross(sub(core::at(corners, 1).point, core::at(corners, 0).point),
                                   sub(core::at(corners, 2).point, core::at(corners, 0).point));
        if (dot(doubled, doubled) <= 0.0F) {
            continue;
        }
        std::size_t lowest = 0;
        for (std::size_t k = 1; k < 3; ++k) {
            if (core::at(corners, k).point < core::at(corners, lowest).point) {
                lowest = k;
            }
        }
        out.push_back({core::at(corners, lowest), core::at(corners, (lowest + 1) % 3), core::at(corners, (lowest + 2) % 3)});
    }
    std::ranges::sort(out, [](const auto& a, const auto& b) {
        for (std::size_t k = 0; k < 3; ++k) {
            if (core::at(a, k).point != core::at(b, k).point) {
                return core::at(a, k).point < core::at(b, k).point;
            }
        }
        return false;
    });
    return out;
}

// Every triangle of the (changed) mesh shaded by its own face where the mesh is flat-sided: each corner's normal the
// triangle's facing.
bool faces_shaded_flat(const Made& made, std::size_t mesh, std::span<const uint8_t> bytes, std::span<const uint16_t> strip)
{
    bool flat = true;
    for (const std::array<uint16_t, 3>& triangle : render::smoothing::strip_triangles(strip)) {
        std::array<Vec3, 3> points{};
        for (std::size_t k = 0; k < 3; ++k) {
            std::memcpy(core::at(points, k).data(), bytes.subspan(std::size_t{core::at(triangle, k)} * kStride, kFloat3).data(),
                        kFloat3);
        }
        const Vec3 face = unit(cross(sub(core::at(points, 1), core::at(points, 0)), sub(core::at(points, 2), core::at(points, 0))));
        if (dot(face, face) <= 0.0F) {
            continue;
        }
        for (const uint16_t corner : triangle) {
            flat = flat && degrees_between(core::at(core::at(made.normals, mesh), corner), face) < kExact;
        }
    }
    return flat;
}

Mesh box(float size)
{
    Mesh mesh;
    std::array<uint16_t, 8> v{};
    for (std::size_t i = 0; i < v.size(); ++i) {
        core::at(v, i) = mesh.add({(i & 1U) != 0U ? size : 0.0F, (i & 2U) != 0U ? size : 0.0F, (i & 4U) != 0U ? size : 0.0F});
    }
    // (each face counter-clockwise from outside; the corners shared by three faces)
    mesh.quad(core::at(v, 0), core::at(v, 2), core::at(v, 3), core::at(v, 1)); // z = 0
    mesh.quad(core::at(v, 4), core::at(v, 5), core::at(v, 7), core::at(v, 6)); // z = size
    mesh.quad(core::at(v, 0), core::at(v, 1), core::at(v, 5), core::at(v, 4)); // y = 0
    mesh.quad(core::at(v, 2), core::at(v, 6), core::at(v, 7), core::at(v, 3)); // y = size
    mesh.quad(core::at(v, 0), core::at(v, 4), core::at(v, 6), core::at(v, 2)); // x = 0
    mesh.quad(core::at(v, 1), core::at(v, 3), core::at(v, 7), core::at(v, 5)); // x = size
    return mesh;
}

void check_hard_edges()
{
    constexpr float kBox = 50.0F;
    constexpr uint32_t kBoxCorners = 8;
    constexpr uint32_t kBoxSplit = 24;
    // a box: 8 vertices shared by three faces each -> 24, every face shaded by its own facing
    Mesh cube = box(kBox);
    // (a further level of detail - the same faces in the other order: its corners renamed too)
    for (auto quad = cube.quads.rbegin(); quad != cube.quads.rend(); ++quad) {
        Mesh::quad_into(&cube.second, *quad);
    }
    const std::array<Mesh, 1> boxes{cube};
    const Made made = make(boxes);
    const shade::Split& split = core::at(made.splits, 0);
    expect(split.changed && !split.refused && cube.count == kBoxCorners && split.vertex_count == kBoxSplit,
           "a box's corners are repeated once a face");
    expect(split.changed && drawn(split.vertices, core::at(split.strips, 0)) == drawn(cube.bytes, cube.strip),
           "the box draws the same triangles from the same vertices' bytes");
    expect(split.changed && std::equal(cube.bytes.begin(), cube.bytes.end(), split.vertices.begin()),
           "the file's vertices stay first and unchanged");
    expect(split.changed && faces_shaded_flat(made, 0, split.vertices, core::at(split.strips, 0)),
           "every face of the box is shaded by its own facing");
    expect(split.changed && split.strips.size() == 2 &&
               drawn(split.vertices, core::at(split.strips, 1)) == drawn(cube.bytes, cube.second) &&
               faces_shaded_flat(made, 0, split.vertices, core::at(split.strips, 1)),
           "a further level of detail draws the same triangles, each corner its face's copy");
    expect(made.audit.curved_edges == 0 && made.audit.still_stepping == 0, "a box has no curved edge");
    // stairs: three steps of 90 degrees in one mesh
    Profile stairs;
    stairs.points = {{0.0F, 0.0F}, {40.0F, 0.0F}, {40.0F, 20.0F}, {80.0F, 20.0F}, {80.0F, 40.0F}, {120.0F, 40.0F}};
    const std::array<Mesh, 1> steps{extrude(stairs, 0.0F, kWide)};
    const Made stepped = make(steps);
    const shade::Split& cut = core::at(stepped.splits, 0);
    expect(cut.changed && faces_shaded_flat(stepped, 0, cut.vertices, core::at(cut.strips, 0)),
           "stairs keep every tread and riser flat");
    expect(cut.changed && drawn(cut.vertices, core::at(cut.strips, 0)) == drawn(core::at(steps, 0).bytes, core::at(steps, 0).strip),
           "the stairs draw the same triangles");
    // a flat floor of four quads: nothing repeated, every normal up
    Profile floor;
    floor.points = {{0.0F, 0.0F}, {50.0F, 0.0F}, {100.0F, 0.0F}, {150.0F, 0.0F}, {200.0F, 0.0F}};
    const std::array<Mesh, 1> floors{extrude(floor, 0.0F, kWide)};
    const Made flat = make(floors);
    expect(!core::at(flat.splits, 0).changed && core::at(flat.shapes, 0).takes &&
               faces_shaded_flat(flat, 0, core::at(floors, 0).bytes, core::at(floors, 0).strip),
           "a flat floor is left as it is, its normals its facing");
}

// --- two flats that only meet are two surfaces, whatever their angle ---

void check_flats_meeting()
{
    constexpr float kBankRise = 50.0F;
    constexpr float kBankRun = 86.6F; // (30 degrees)
    constexpr float kWideFloor = 300.0F;
    constexpr float kDeckWide = 200.0F;
    // a bank between its floor and its deck: 30 degrees at both edges, under the crease angle - three flat faces
    Profile bank;
    bank.points = {{0.0F, 0.0F}, {kWideFloor, 0.0F}, {kWideFloor + kBankRun, kBankRise},
                   {kWideFloor + kBankRun + kDeckWide, kBankRise}};
    const std::array<Mesh, 1> banks{extrude(bank, 0.0F, kWide)};
    const Made made = make(banks);
    expect(core::at(made.splits, 0).changed &&
               faces_shaded_flat(made, 0, core::at(made.splits, 0).vertices, core::at(core::at(made.splits, 0).strips, 0)) &&
               made.audit.curved_edges == 0,
           "a bank between its floor and its deck stays three flat faces");
    // the same bank on a floor with a quarter pipe at its other end: the pipe is a curve, the bank still flat
    constexpr std::array<float, 9> kDown{90.0F, 78.75F, 67.5F, 56.25F, 45.0F, 33.75F, 22.5F, 11.25F, 0.0F};
    Profile both;
    for (const float angle : kDown) {
        const float turn = angle / kDegrees;
        both.points.push_back({-kRadius * std::sin(turn), kRadius - (kRadius * std::cos(turn))});
    }
    for (std::size_t i = 1; i < bank.points.size(); ++i) {
        both.points.push_back(core::at(bank.points, i));
    }
    const std::array<Mesh, 1> parks{extrude(both, 0.0F, kWide)};
    const Made park = make(parks);
    const Vec3 slope = segment_normal(both, kDown.size());
    const Vec3 up{0.0F, 1.0F, 0.0F};
    bool flat = true;
    for (const float x : {0.0F, kWide}) {
        for (const std::size_t point : {kDown.size(), kDown.size() + 1}) {
            const auto& [z, y] = core::at(both.points, point);
            flat = flat && degrees_between(normal_at(park, 0, {x, y, z}, slope), slope) < kExact;
        }
        flat = flat && degrees_between(normal_at(park, 0, {x, 0.0F, kWideFloor}, up), up) < kExact;
    }
    expect(flat && park.audit.curved_edges > 0 && park.audit.still_stepping == 0,
           "a bank on a floor that ends a quarter pipe stays flat, the pipe a curve");
    // the two sides of a roof (40 degrees between them): two flats
    Profile roof;
    roof.points = {{0.0F, 0.0F}, {200.0F, 72.8F}, {400.0F, 0.0F}};
    const std::array<Mesh, 1> roofs{extrude(roof, 0.0F, kWide)};
    const Made ridge = make(roofs);
    expect(core::at(ridge.splits, 0).changed &&
               faces_shaded_flat(ridge, 0, core::at(ridge.splits, 0).vertices, core::at(core::at(ridge.splits, 0).strips, 0)),
           "a roof's two sides stay flat");
}

// --- a mesh too big to have its vertices repeated ---

void check_too_big()
{
    // a ribbon folded at 90 degrees along every row: each row's two vertices in two groups - 40,000 vertices would be
    // 79,996
    constexpr uint32_t kRows = 20000;
    Mesh ribbon;
    for (uint32_t row = 0; row < kRows; ++row) {
        const auto z = static_cast<float>(row);
        const float y = (row & 1U) != 0U ? 1.0F : 0.0F;
        ribbon.strip.push_back(ribbon.add({0.0F, y, z}));
        ribbon.strip.push_back(ribbon.add({kWide, y, z}));
    }
    const std::array<Mesh, 1> meshes{ribbon};
    const Made made = make(meshes);
    expect(core::at(made.splits, 0).refused && !core::at(made.splits, 0).changed && !core::at(made.shapes, 0).takes &&
               core::at(made.normals, 0).empty(),
           "a mesh that would pass 65,535 vertices is left as it was, without normals");
}

// --- a curve over several meshes: side by side, and one after another ---

constexpr int kPipeSegments = 8;
constexpr float kFloor = 300.0F;
constexpr float kDeck = 80.0F;

Profile pipe_profile()
{
    Profile profile;
    profile.points.push_back({-kFloor, 0.0F});
    std::vector<float> angles;
    for (int segment = 0; segment <= kPipeSegments; ++segment) {
        angles.push_back(90.0F * static_cast<float>(segment) / static_cast<float>(kPipeSegments));
    }
    add_arc(&profile, angles);
    profile.points.push_back({kRadius + kDeck, kRadius});
    return profile;
}

// The normals of two meshes at the places both have, where both face `near` the same way: the same to the bit.
uint32_t disagreeing(const Made& made, std::size_t a, std::size_t b, uint32_t* shared)
{
    constexpr float kSameGroup = 0.5F; // (cosine: the two sides of a hard edge are further apart)
    uint32_t apart = 0;
    const shade::MeshShape& first = core::at(made.shapes, a);
    const shade::MeshShape& second = core::at(made.shapes, b);
    for (std::size_t i = 0; i < first.positions.size(); ++i) {
        for (std::size_t j = 0; j < second.positions.size(); ++j) {
            if (core::at(first.positions, i) != core::at(second.positions, j)) {
                continue;
            }
            const Vec3& mine = core::at(core::at(made.normals, a), i);
            const Vec3& theirs = core::at(core::at(made.normals, b), j);
            if (dot(mine, theirs) < kSameGroup) {
                continue;
            }
            ++*shared;
            apart += mine == theirs ? 0U : 1U;
        }
    }
    return apart;
}

void check_across_meshes()
{
    const Profile profile = pipe_profile();
    const std::array<Mesh, 1> whole{extrude(profile, 0.0F, kWide)};
    const Made one = make(whole);
    expect(core::at(one.splits, 0).changed && core::at(one.splits, 0).sources.size() == 2,
           "a quarter pipe repeats only the coping's two vertices");
    expect(one.audit.curved_edges > 0 && one.audit.still_stepping == 0, "no edge of the pipe's curve steps");
    // side by side: x 0 - 60 and 60 - 120
    const std::array<Mesh, 2> sides{extrude(profile, 0.0F, kWide), extrude(profile, kWide, kWide * 2)};
    const Made beside = make(sides);
    uint32_t shared = 0;
    expect(disagreeing(beside, 0, 1, &shared) == 0 && shared >= profile.points.size(),
           "two meshes side by side have the same normals along their shared side, to the bit");
    expect(beside.audit.still_stepping == 0, "... and no curved edge steps");
    // one after another: the floor, the arc's lower half, its upper half, the deck - four meshes
    const std::size_t half = 1 + (kPipeSegments / 2);
    const std::array<Mesh, 4> parts{extrude(profile, 0.0F, kWide, 0, 1), extrude(profile, 0.0F, kWide, 1, half),
                                    extrude(profile, 0.0F, kWide, half, profile.points.size() - 2),
                                    extrude(profile, 0.0F, kWide, profile.points.size() - 2)};
    const Made along = make(parts);
    uint32_t floor_shared = 0;
    uint32_t arc_shared = 0;
    expect(disagreeing(along, 0, 1, &floor_shared) == 0 && floor_shared == 2,
           "the floor's mesh and the curve's agree where they meet, to the bit");
    expect(disagreeing(along, 1, 2, &arc_shared) == 0 && arc_shared == 2,
           "the curve's two meshes agree where they meet, to the bit");
    expect(along.audit.curved_across_meshes == 2 && along.audit.still_stepping == 0,
           "the curve runs on over the meshes' borders: two edges joined between meshes, none stepping");
    // the same normals as the one mesh has
    bool same = true;
    for (std::size_t mesh = 0; mesh < parts.size(); ++mesh) {
        const shade::MeshShape& shape = core::at(along.shapes, mesh);
        for (std::size_t vertex = 0; vertex < shape.positions.size(); ++vertex) {
            const Vec3& mine = core::at(core::at(along.normals, mesh), vertex);
            same = same && degrees_between(normal_at(one, 0, core::at(shape.positions, vertex), mine), mine) < kExact;
        }
    }
    expect(same, "cut into four meshes the pipe has the normals it has as one");
    // the deck: exactly up behind the coping; the floor within a degree and a half
    const Vec3 up{0.0F, 1.0F, 0.0F};
    const auto& [deck_z, deck_y] = core::at(profile.points, profile.points.size() - 2);
    expect(degrees_between(normal_at(along, 3, {0.0F, deck_y, deck_z}, up), up) < kExact, "the deck is exactly flat");
    // meshes in other spaces never join
    Made apart;
    for (std::size_t mesh = 0; mesh < parts.size(); ++mesh) {
        shade::MeshShape shape;
        const std::array<std::span<const uint16_t>, 1> strips{std::span<const uint16_t>(core::at(parts, mesh).strip)};
        (void)shade::analyse(core::at(parts, mesh).bytes, core::at(parts, mesh).count, kStride, strips, true, {}, &shape);
        shape.space = static_cast<uint32_t>(mesh);
        apart.shapes.push_back(std::move(shape));
    }
    apart.normals = shade::scene_normals(apart.shapes, {}, &apart.audit);
    expect(apart.audit.curved_across_meshes == 0, "meshes in different spaces are not joined");
    // the lifted ray start stays small on the pipe seen from outside (a hump: the same profile wound the other way)
    Profile hump;
    hump.points.assign(profile.points.rbegin(), profile.points.rend());
    const std::array<Mesh, 1> humps{extrude(hump, 0.0F, kWide)};
    const Made outside = make(humps);
    constexpr float kLiftMost = 2.0F;
    std::printf("a quarter pipe from outside: the terminator's lift at most %.3f units (strips of %.1f)\n",
                static_cast<double>(outside.audit.lift),
                static_cast<double>(2.0F * kRadius * std::sin(kPi / (4.0F * static_cast<float>(kPipeSegments)))));
    expect(outside.audit.lift < kLiftMost && outside.audit.still_stepping == 0,
           "the terminator's lift on a convex curve stays within a strip's bulge");
}

// A rail of six sides (60 degrees between them: over the crease angle, joined as a prism's ring).
void check_rail()
{
    constexpr int kSides = 6;
    constexpr float kRailRadius = 3.0F;
    constexpr float kLength = 200.0F;
    Mesh rail;
    std::vector<std::array<uint16_t, 2>> ring;
    for (int side = 0; side < kSides; ++side) {
        const float turn = 2.0F * kPi * static_cast<float>(side) / static_cast<float>(kSides);
        ring.push_back({rail.add({0.0F, kRailRadius * std::cos(turn), kRailRadius * std::sin(turn)}),
                        rail.add({kLength, kRailRadius * std::cos(turn), kRailRadius * std::sin(turn)})});
    }
    for (std::size_t side = 0; side < ring.size(); ++side) {
        const auto& here = core::at(ring, side);
        const auto& next = core::at(ring, (side + 1) % ring.size());
        rail.quad(core::at(here, 0), core::at(next, 0), core::at(next, 1), core::at(here, 1));
    }
    const std::array<Mesh, 1> meshes{rail};
    const Made made = make(meshes);
    bool radial = true;
    for (std::size_t vertex = 0; vertex < core::at(made.shapes, 0).positions.size(); ++vertex) {
        const Vec3& at = core::at(core::at(made.shapes, 0).positions, vertex);
        const Vec3 out = unit({0.0F, core::at(at, 1), core::at(at, 2)});
        const Vec3& normal = core::at(core::at(made.normals, 0), vertex);
        // (outward or inward by the winding: along the radius either way)
        radial = radial && std::fabs(dot(normal, out)) > std::cos(1.0F / kDegrees);
    }
    expect(!core::at(made.splits, 0).changed && radial, "a six-sided rail is shaded round: its normals along its radius");
}

// --- the audit over levels ---

constexpr uint32_t kFvfXyz = 0x002U;
constexpr uint32_t kFvfNormal = 0x010U;
constexpr uint32_t kFvfDiffuse = 0x040U;
constexpr uint32_t kFvfPositionMask = 0x400EU;
constexpr uint32_t kFvfPlain = kFvfXyz | kFvfNormal | kFvfDiffuse | 0xF00U; // position, normal, colour, sets
constexpr uint32_t kShaderTypeLimit = 6; // (a vertex type up to this is a shader's: skinned)

// A mesh's curve as a place to look at: where its curved edges are and which way they face (the pictures' cameras).
struct Spot {
    uint32_t edges = 0;
    Vec3 centre{};
    Vec3 facing{};
    float reach = 0.0F;
};

struct LevelCounts {
    uint32_t meshes = 0;
    uint32_t own_normals = 0;  // meshes with normals in their vertices
    uint32_t skinned = 0;      // no vertex format: left out
    uint32_t animated = 0;     // per-vertex bytes or bone-scaled positions: left out
    uint32_t odd_format = 0;   // a format the split can't copy: left out
    uint32_t split = 0;
    uint32_t refused = 0;
    uint32_t repeated = 0;     // vertices added
    uint32_t file_vertices = 0; // of the meshes that take normals
    uint32_t further_levels = 0; // meshes taking normals with more than one level of detail
    // meshes with normals of their own: edges the geometry joins as curved whose two sides' file normals differ
    uint32_t own_flat_edges = 0;
    uint32_t own_curved_edges = 0;
    uint32_t own_faces = 0;
    uint32_t own_lift_over = 0; // their faces whose normals describe a height over the lift's bound
    float own_lift = 0.0F;
    // ... of those faces, a corner's normal over 15 / 30 / 45 degrees off the face (where the bound costs light: brdf_check)
    std::array<uint32_t, 3> own_lift_tilted{};
    // ... the largest of those over 45 degrees (the level's own: not summed)
    struct BoxLike {
        float area = 0.0F;
        float height = 0.0F;
        float degrees = 0.0F;
        Vec3 middle{};
        Vec3 facing{};
    };
    std::vector<BoxLike> box_like;
    double milliseconds = 0.0;
    shade::Audit audit;
    std::vector<Spot> spots; // (the level's own: not summed)
    void add(const LevelCounts& other)
    {
        meshes += other.meshes;
        own_normals += other.own_normals;
        skinned += other.skinned;
        animated += other.animated;
        odd_format += other.odd_format;
        split += other.split;
        refused += other.refused;
        repeated += other.repeated;
        file_vertices += other.file_vertices;
        further_levels += other.further_levels;
        own_flat_edges += other.own_flat_edges;
        own_curved_edges += other.own_curved_edges;
        own_faces += other.own_faces;
        own_lift_over += other.own_lift_over;
        own_lift = std::max(own_lift, other.own_lift);
        for (std::size_t k = 0; k < own_lift_tilted.size(); ++k) {
            core::at(own_lift_tilted, k) += core::at(other.own_lift_tilted, k);
        }
        milliseconds += other.milliseconds;
        audit.add(other.audit);
    }
};

// A mesh with normals of its own: its curved edges (joined by the geometry's rule, turning by over the flat angle) and
// those of them its own normals shade apart (more than the normals' agreement, 8 degrees, at an end).
void count_own_normals(const scene_format::MeshBody& body, const shade::MeshShape& shape, LevelCounts* counts)
{
    const std::size_t at = kFloat3; // (a plain format: the normal follows the position)
    if (at + kFloat3 > body.stride) {
        return;
    }
    const auto normal_of = [&](uint32_t vertex) {
        Vec3 out{};
        std::memcpy(out.data(), std::span(body.vertices).subspan((std::size_t{body.stride} * vertex) + at, kFloat3).data(),
                    kFloat3);
        return unit(out);
    };
    const auto face_of = [&](const shade::MeshShape::Triangle& triangle) {
        return unit(cross(sub(core::at(shape.positions, core::at(triangle.corner, 1)), core::at(shape.positions, core::at(triangle.corner, 0))),
                          sub(core::at(shape.positions, core::at(triangle.corner, 2)), core::at(shape.positions, core::at(triangle.corner, 0)))));
    };
    for (std::size_t tri = 0; tri < shape.triangles.size(); ++tri) {
        const shade::MeshShape::Triangle& mine = core::at(shape.triangles, tri);
        // the height its normals describe over the face (the terminator's lift before its bound)
        {
            const Vec3 own = face_of(mine);
            std::array<render::rt::brdf::Vec3, 3> corners{};
            std::array<render::rt::brdf::Vec3, 3> normals{};
            for (std::size_t k = 0; k < 3; ++k) {
                const Vec3& at_corner = core::at(shape.positions, core::at(mine.corner, k));
                const Vec3 normal = normal_of(core::at(mine.corner, k));
                core::at(corners, k) = {.x = core::at(at_corner, 0), .y = core::at(at_corner, 1), .z = core::at(at_corner, 2)};
                core::at(normals, k) = {.x = core::at(normal, 0), .y = core::at(normal, 1), .z = core::at(normal, 2)};
            }
            constexpr float kThird = 1.0F / 3.0F;
            constexpr std::array<std::array<float, 3>, 4> kPoints{
                {{0.5F, 0.5F, 0.0F}, {0.0F, 0.5F, 0.5F}, {0.5F, 0.0F, 0.5F}, {kThird, kThird, kThird}}};
            float height = 0.0F;
            for (const std::array<float, 3>& weights : kPoints) {
                render::rt::brdf::Vec3 point{};
                for (std::size_t k = 0; k < 3; ++k) {
                    point.x += core::at(corners, k).x * core::at(weights, k);
                    point.y += core::at(corners, k).y * core::at(weights, k);
                    point.z += core::at(corners, k).z * core::at(weights, k);
                }
                height = std::max(height, render::rt::brdf::smooth_height(
                                              point, {.x = core::at(own, 0), .y = core::at(own, 1), .z = core::at(own, 2)},
                                              corners, normals, weights));
            }
            ++counts->own_faces;
            counts->own_lift = std::max(counts->own_lift, height);
            if (height > render::rt::brdf::kMostLift) {
                ++counts->own_lift_over;
                float least = 1.0F;
                for (const render::rt::brdf::Vec3& normal : normals) {
                    least = std::min(least, std::fabs(render::rt::brdf::dot(render::rt::brdf::normalise(normal),
                                                                            {.x = core::at(own, 0), .y = core::at(own, 1), .z = core::at(own, 2)})));
                }
                constexpr std::array<float, 3> kCosines{0.9659258F, 0.8660254F, 0.7071068F}; // 15, 30, 45 degrees
                for (std::size_t k = 0; k < kCosines.size(); ++k) {
                    core::at(counts->own_lift_tilted, k) += least < core::at(kCosines, k) ? 1U : 0U;
                }
                if (least < kCosines.back()) {
                    constexpr std::size_t kKept = 12;
                    constexpr float kHalf = 0.5F;
                    const Vec3& first = core::at(shape.positions, core::at(mine.corner, 0));
                    const Vec3& second = core::at(shape.positions, core::at(mine.corner, 1));
                    const Vec3& third = core::at(shape.positions, core::at(mine.corner, 2));
                    const Vec3 across = cross(sub(second, first), sub(third, first));
                    LevelCounts::BoxLike found{.area = kHalf * std::sqrt(dot(across, across)),
                                               .height = height,
                                               .degrees = std::acos(least) * 180.0F / std::numbers::pi_v<float>,
                                               .middle = {},
                                               .facing = own};
                    for (std::size_t axis = 0; axis < 3; ++axis) {
                        core::at(found.middle, axis) = (core::at(first, axis) + core::at(second, axis) + core::at(third, axis)) / 3.0F;
                    }
                    auto& list = counts->box_like;
                    list.insert(std::ranges::upper_bound(list, found.area, std::ranges::greater{}, &LevelCounts::BoxLike::area), found);
                    if (list.size() > kKept) {
                        list.pop_back();
                    }
                }
            }
        }
        for (std::size_t side = 0; side < 3; ++side) {
            const uint32_t across = core::at(mine.across, side);
            if (across == shade::kNone || across <= tri) {
                continue;
            }
            const shade::MeshShape::Triangle& other = core::at(shape.triangles, across);
            if (degrees_between(face_of(mine), face_of(other)) <= shade::kFlatDegrees) {
                continue;
            }
            ++counts->own_curved_edges;
            bool apart = false;
            for (const std::size_t end : {side, (side + 1) % 3}) {
                const Vec3& here = core::at(shape.positions, core::at(mine.corner, end));
                for (std::size_t k = 0; k < 3; ++k) {
                    if (core::at(shape.positions, core::at(other.corner, k)) == here) {
                        apart = apart || degrees_between(normal_of(core::at(mine.corner, end)), normal_of(core::at(other.corner, k))) >
                                             kApartDegrees;
                    }
                }
            }
            counts->own_flat_edges += apart ? 1U : 0U;
        }
    }
}

// The mesh's joined edges that turn like a ramp's (3 - 50 degrees, 40 units long or more, both faces seen from above).
Spot spot_of(const shade::MeshShape& shape)
{
    constexpr float kLeast = 3.0F;
    constexpr float kMost = 50.0F;
    constexpr float kLong = 40.0F;
    constexpr float kFromAbove = 0.05F;
    Spot spot;
    std::vector<Vec3> middles;
    const auto face_of = [&](const shade::MeshShape::Triangle& triangle) {
        return unit(cross(sub(core::at(shape.positions, core::at(triangle.corner, 1)), core::at(shape.positions, core::at(triangle.corner, 0))),
                          sub(core::at(shape.positions, core::at(triangle.corner, 2)), core::at(shape.positions, core::at(triangle.corner, 0)))));
    };
    for (std::size_t tri = 0; tri < shape.triangles.size(); ++tri) {
        const shade::MeshShape::Triangle& mine = core::at(shape.triangles, tri);
        for (std::size_t side = 0; side < 3; ++side) {
            const uint32_t across = core::at(mine.across, side);
            if (across == shade::kNone || across <= tri) {
                continue;
            }
            const Vec3 first = face_of(mine);
            const Vec3 second = face_of(core::at(shape.triangles, across));
            const float turn = degrees_between(first, second);
            const Vec3& from = core::at(shape.positions, core::at(mine.corner, side));
            const Vec3& to = core::at(shape.positions, core::at(mine.corner, (side + 1) % 3));
            const Vec3 along = sub(to, from);
            if (turn < kLeast || turn > kMost || dot(along, along) < kLong * kLong || core::at(first, 1) < kFromAbove ||
                core::at(second, 1) < kFromAbove) {
                continue;
            }
            ++spot.edges;
            middles.push_back({(core::at(from, 0) + core::at(to, 0)) / 2, (core::at(from, 1) + core::at(to, 1)) / 2,
                               (core::at(from, 2) + core::at(to, 2)) / 2});
            for (std::size_t axis = 0; axis < 3; ++axis) {
                core::at(spot.centre, axis) += core::at(middles.back(), axis);
                core::at(spot.facing, axis) += core::at(first, axis) + core::at(second, axis);
            }
        }
    }
    if (spot.edges == 0) {
        return spot;
    }
    for (float& axis : spot.centre) {
        axis /= static_cast<float>(spot.edges);
    }
    spot.facing = unit(spot.facing);
    for (const Vec3& middle : middles) {
        const Vec3 off = sub(middle, spot.centre);
        spot.reach = std::max(spot.reach, std::sqrt(dot(off, off)));
    }
    return spot;
}

void print_spots(const char* name, std::vector<Spot>* spots)
{
    constexpr std::size_t kShown = 6;
    constexpr float kBack = 1.2F;
    constexpr float kLeastBack = 200.0F;
    constexpr float kMostBack = 700.0F;
    constexpr float kUp = 90.0F;
    std::ranges::sort(*spots, [](const Spot& a, const Spot& b) { return a.edges > b.edges; });
    for (std::size_t i = 0; i < spots->size() && i < kShown; ++i) {
        const Spot& spot = core::at(*spots, i);
        // (the camera out along the curve's facing, level with the ground's plane, a little above the curve's middle)
        const Vec3 out = unit({core::at(spot.facing, 0), 0.0F, core::at(spot.facing, 2)});
        const float back = std::clamp(spot.reach * kBack, kLeastBack, kMostBack);
        const Vec3 eye{core::at(spot.centre, 0) + (core::at(out, 0) * back), core::at(spot.centre, 1) + kUp,
                       core::at(spot.centre, 2) + (core::at(out, 2) * back)};
        const Vec3 look = unit(sub(spot.centre, eye));
        std::printf("  spot %s %u edges, reach %.0f: camera %.1f %.1f %.1f %.3f %.3f %.3f\n", name, spot.edges,
                    static_cast<double>(spot.reach), static_cast<double>(core::at(eye, 0)),
                    static_cast<double>(core::at(eye, 1)), static_cast<double>(core::at(eye, 2)),
                    static_cast<double>(core::at(look, 0)), static_cast<double>(core::at(look, 1)),
                    static_cast<double>(core::at(look, 2)));
    }
}

shade::Options& audit_options()
{
    static shade::Options options;
    return options;
}

bool audit_level(const std::filesystem::path& folder, LevelCounts* counts)
{
    const std::string name = folder.filename().string();
    std::ifstream file(folder / (name + ".scn.xbx"), std::ios::binary);
    const std::vector<uint8_t> scene{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    if (scene.empty()) {
        std::printf("%s: no scene there\n", name.c_str());
        return false;
    }
    scene_format::MemoryStream in(scene.data(), scene.size());
    in.skip(scene_format::kHeaderSize);
    const auto materials = scene_format::take<uint32_t>(in);
    for (uint32_t i = 0; i < materials; ++i) {
        scene_format::Material material;
        if (!scene_format::read_material(in, &material)) {
            std::printf("%s: material %u unreadable\n", name.c_str(), i);
            return false;
        }
    }
    const auto started = std::chrono::steady_clock::now();
    std::vector<shade::MeshShape> shapes;
    std::vector<Spot> spots;
    const auto sectors = scene_format::take<uint32_t>(in);
    scene_format::Sector sector;
    scene_format::SectorMesh mesh;
    scene_format::MeshBody body;
    for (uint32_t i = 0; i < sectors; ++i) {
        if (!scene_format::read_sector(in, &sector)) {
            std::printf("%s: sector %u unreadable\n", name.c_str(), i);
            return false;
        }
        for (uint32_t j = 0; j < sector.mesh_count; ++j) {
            if (!scene_format::read_sector_mesh(in, &mesh) || !scene_format::read_mesh_body(in, &body)) {
                std::printf("%s: sector %u mesh %u unreadable\n", name.c_str(), i, j);
                return false;
            }
            ++counts->meshes;
            const uint32_t fvf = core::at(body.vertex_types, 0);
            if (fvf <= kShaderTypeLimit) {
                ++counts->skinned;
                continue;
            }
            if (!body.scaled.empty() || (fvf & kFvfPositionMask) != kFvfXyz || body.stride < kFloat3 ||
                core::at(body.index_counts, 0) < 3 || !scene_format::vertices_fit(body, body.stride)) {
                ++counts->animated;
                continue;
            }
            const bool own = (fvf & kFvfNormal) != 0U;
            const bool plain = (fvf & ~kFvfPlain) == 0U;
            const bool takes = !own && plain && !body.has_vertex_bytes;
            counts->own_normals += own ? 1U : 0U;
            counts->animated += !own && body.has_vertex_bytes ? 1U : 0U;
            counts->odd_format += !own && !plain && !body.has_vertex_bytes ? 1U : 0U;
            std::vector<std::span<const uint16_t>> strips;
            for (std::size_t level = 0; level < body.indices.size(); ++level) {
                if (core::at(body.index_counts, level) != 0) {
                    strips.emplace_back(core::at(body.indices, level).data(), core::at(body.index_counts, level));
                }
            }
            shade::MeshShape shape;
            const shade::Split split =
                shade::analyse(body.vertices, body.vertex_count, body.stride, strips, takes, audit_options(), &shape);
            counts->refused += split.refused ? 1U : 0U;
            counts->split += split.changed ? 1U : 0U;
            counts->repeated += split.changed ? split.vertex_count - body.vertex_count : 0U;
            if (shape.takes) {
                counts->file_vertices += body.vertex_count;
                counts->further_levels += strips.size() > 1 ? 1U : 0U;
                if (const Spot spot = spot_of(shape); spot.edges != 0) {
                    spots.push_back(spot);
                }
            }
            if (own && plain) {
                count_own_normals(body, shape, counts);
            }
            if (!shape.triangles.empty()) {
                shapes.push_back(std::move(shape));
            }
        }
    }
    (void)shade::scene_normals(shapes, audit_options(), &counts->audit);
    counts->milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    counts->spots = std::move(spots);
    return true;
}

void print_counts(const char* name, const LevelCounts& c)
{
    const shade::Audit& a = c.audit;
    std::printf("%s: %u meshes - %u given normals (%u with normals of their own, %u skinned, %u animated or scaled, %u "
                "other formats, %u past 16 bits); %u had vertices repeated (+%u on %u: %.1f%%), %u with further levels "
                "of detail; %.0f ms\n",
                name, c.meshes, a.taking, c.own_normals, c.skinned, c.animated, c.odd_format, c.refused, c.split,
                c.repeated, c.file_vertices,
                c.file_vertices != 0 ? 100.0 * static_cast<double>(c.repeated) / static_cast<double>(c.file_vertices) : 0.0,
                c.further_levels, c.milliseconds);
    std::printf("  curved edges (joined, turning): %u stepped before, %u step after (%u beside a mesh with its own "
                "normals); %u of them run between two meshes\n",
                a.curved_edges, a.still_stepping, a.beside_own_normals, a.curved_across_meshes);
    std::printf("  meshes with their own normals: %u curved edges, %u of them shaded apart by those normals (left); the "
                "height their normals describe over a face at most %.2f units, over the lift's bound (%.1f) on %u of %u "
                "faces (a corner's normal over 15 / 30 / 45 degrees off the face on %u / %u / %u of those)\n",
                c.own_curved_edges, c.own_flat_edges, static_cast<double>(c.own_lift),
                static_cast<double>(render::rt::brdf::kMostLift), c.own_lift_over, c.own_faces,
                core::at(c.own_lift_tilted, 0), core::at(c.own_lift_tilted, 1), core::at(c.own_lift_tilted, 2));
    for (const LevelCounts::BoxLike& face : c.box_like) {
        std::printf("    box-like, its own normals: %.0f square units, normals %.0f degrees off the face, height %.1f, at (%.0f, %.0f, "
                    "%.0f) facing (%.2f, %.2f, %.2f)\n",
                    static_cast<double>(face.area), static_cast<double>(face.degrees), static_cast<double>(face.height),
                    static_cast<double>(core::at(face.middle, 0)), static_cast<double>(core::at(face.middle, 1)),
                    static_cast<double>(core::at(face.middle, 2)), static_cast<double>(core::at(face.facing, 0)),
                    static_cast<double>(core::at(face.facing, 1)), static_cast<double>(core::at(face.facing, 2)));
    }
    std::printf("  flat pieces of %.0f square units and more: %u faces, a corner's normal moved by at most %.2f degrees; "
                "over 1 / 3 / 5 / 10 / 20 degrees: %u / %u / %u / %u / %u\n",
                static_cast<double>(shade::kBigArea), a.big_faces, static_cast<double>(a.big_tilt_degrees),
                core::at(a.big_tilted, 0), core::at(a.big_tilted, 1), core::at(a.big_tilted, 2), core::at(a.big_tilted, 3),
                core::at(a.big_tilted, 4));
    std::printf("  the terminator's lift: at most %.2f units; over 1 unit on %u faces, over 4 on %u (of %u)\n",
                static_cast<double>(a.lift), a.lift_over_1, a.lift_over_4, a.triangles);
    std::printf("  normals: %u vertices, %.2f MB\n", a.vertices,
                static_cast<double>(a.vertices) * static_cast<double>(sizeof(Vec3)) / (1024.0 * 1024.0));
}

void print_worst(const char* what, const std::vector<shade::Audit::Face>& faces)
{
    for (const shade::Audit::Face& face : faces) {
        std::printf("  %s: tilt %.1f, lift %.1f, piece %.0f, at %.0f %.0f %.0f facing %.2f %.2f %.2f\n", what,
                    static_cast<double>(face.tilt_degrees), static_cast<double>(face.lift),
                    static_cast<double>(face.piece_area), static_cast<double>(core::at(face.centre, 0)),
                    static_cast<double>(core::at(face.centre, 1)), static_cast<double>(core::at(face.centre, 2)),
                    static_cast<double>(core::at(face.facing, 0)), static_cast<double>(core::at(face.facing, 1)),
                    static_cast<double>(core::at(face.facing, 2)));
    }
}

void print_gaps(const shade::Audit& a)
{
    constexpr std::array<const char*, shade::Audit::kGapKinds> kKinds{"hollow, facing up", "humped, facing up", "upright",
                                                                      "facing down"};
    std::printf("  strips' edges by their curve's median gap (units, up to):");
    for (const float step : shade::Audit::kGapSteps) {
        std::printf(" %7.2f", static_cast<double>(step));
    }
    std::printf("    more\n");
    for (std::size_t kind = 0; kind < kKinds.size(); ++kind) {
        std::printf("  %-57s", core::at(kKinds, kind));
        for (const uint32_t count : core::at(a.gaps, kind)) {
            std::printf(" %7u", count);
        }
        std::printf("\n");
    }
}

void print_angles(const shade::Audit& a)
{
    constexpr int kBinDegrees = 5;
    std::printf("  edges of two faces by angle (joined / two flats meeting / a faceted shape's / hard), by the smaller flat "
                "piece's area over the larger's\n");
    std::printf("  %-9s %-41s %-41s %-41s\n", "degrees", "under 0.1", "0.1 - 0.5", "0.5 and more");
    for (std::size_t bin = 0; bin < shade::Audit::kAngleBins; ++bin) {
        std::printf("  %2d - %-4d", static_cast<int>(bin) * kBinDegrees, (static_cast<int>(bin) + 1) * kBinDegrees);
        for (std::size_t ratio = 0; ratio < shade::Audit::kRatioBins; ++ratio) {
            std::printf(" %9u / %7u / %7u / %-8u", core::at(core::at(a.joined, bin), ratio),
                        core::at(core::at(a.ended, bin), ratio), core::at(core::at(a.faceted, bin), ratio),
                        core::at(core::at(a.hard, bin), ratio));
        }
        std::printf("\n");
    }
}

} // namespace

int check_shade_normals()
{
    check_weights();
    check_hard_edges();
    check_flats_meeting();
    check_too_big();
    check_across_meshes();
    check_rail();
    return failures();
}

bool audit_shade_normals(std::span<const std::filesystem::path> folders, float most_gap)
{
    audit_options().most_gap = most_gap > 0.0F ? most_gap : shade::kMostGap;
    bool read = true;
    LevelCounts total;
    uint32_t levels = 0;
    for (const std::filesystem::path& folder : folders) {
        LevelCounts counts;
        if (!audit_level(folder, &counts)) {
            read = false;
            continue;
        }
        print_counts(folder.filename().string().c_str(), counts);
        print_spots(folder.filename().string().c_str(), &counts.spots);
        print_gaps(counts.audit);
        print_worst("most tilted", counts.audit.most_tilted);
        print_worst("most lifted", counts.audit.most_lifted);
        print_worst("a hollow left faceted (tilt: its turn, lift: its curve's gap)", counts.audit.faceted_hollows);
        total.add(counts);
        ++levels;
    }
    std::printf("\n");
    print_counts((std::to_string(levels) + " levels").c_str(), total);
    print_gaps(total.audit);
    print_angles(total.audit);
    return read;
}

} // namespace tests
