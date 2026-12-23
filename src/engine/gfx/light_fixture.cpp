// NOT ORIGINAL - a placed light fitting's geometry (round REMASTER2): see light_fixture.h.
#include "engine/gfx/light_fixture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "base/core/checked_index.h"

namespace render::rt {

namespace {

using V3 = std::array<float, 3>;
constexpr double kMetresPerUnit = 0.0254; // (the world's units are inches)
constexpr float kHalf = 0.5F;

V3 add(const V3& a, const V3& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
V3 sub(const V3& a, const V3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
V3 scaled(const V3& a, float s) { return {a[0] * s, a[1] * s, a[2] * s}; }
float dot(const V3& a, const V3& b) { return (a[0] * b[0]) + (a[1] * b[1]) + (a[2] * b[2]); }
V3 cross(const V3& a, const V3& b)
{
    return {(a[1] * b[2]) - (a[2] * b[1]), (a[2] * b[0]) - (a[0] * b[2]), (a[0] * b[1]) - (a[1] * b[0])};
}
float length(const V3& a) { return std::sqrt(dot(a, a)); }
bool normalise(V3* a)
{
    const float l = length(*a);
    if (!(l > 0.0F)) {
        return false;
    }
    *a = scaled(*a, 1.0F / l);
    return true;
}

// The fitting's frame: a point of it (u along, v across, w down) in the world.
struct Frame {
    V3 at{};
    V3 u{};
    V3 v{};
    V3 w{};
    [[nodiscard]] V3 point(float pu, float pv, float pw) const
    {
        return add(at, add(scaled(u, pu), add(scaled(v, pv), scaled(w, pw))));
    }
};

// A section's point: across and down.
struct Section {
    float v = 0.0F;
    float w = 0.0F;
};

// A flat face of `corners` added to `part`, its corners its own (a flat normal), wound so it faces `out`.
void add_face(FixturePart* part, std::span<const V3> corners, const V3& out)
{
    if (corners.size() < 3) {
        return;
    }
    V3 normal = cross(sub(corners[1], corners[0]), sub(corners[2], corners[0]));
    if (!normalise(&normal)) {
        return;
    }
    const bool turned = dot(normal, out) < 0.0F;
    if (turned) {
        normal = scaled(normal, -1.0F);
    }
    const auto first = static_cast<uint16_t>(part->vertices.size());
    std::vector<uint16_t> face;
    face.reserve(corners.size());
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const std::size_t from = turned ? corners.size() - 1 - i : i;
        part->vertices.push_back({.position = corners[from], .normal = normal});
        face.push_back(static_cast<uint16_t>(first + i));
    }
    part->faces.push_back(std::move(face));
}

// A section drawn out from u0 to u1: a quad a side of it, each facing away from the section's middle.
void add_sides(FixturePart* part, const Frame& frame, std::span<const Section> section, float u0, float u1)
{
    Section middle;
    for (const Section& s : section) {
        middle.v += s.v / static_cast<float>(section.size());
        middle.w += s.w / static_cast<float>(section.size());
    }
    for (std::size_t i = 0; i + 1 < section.size(); ++i) {
        const Section& a = core::at(section, i);
        const Section& b = core::at(section, i + 1);
        const std::array<V3, 4> corners{frame.point(u0, a.v, a.w), frame.point(u1, a.v, a.w), frame.point(u1, b.v, b.w),
                                        frame.point(u0, b.v, b.w)};
        const V3 out = sub(frame.point(0.0F, (a.v + b.v) * kHalf, (a.w + b.w) * kHalf),
                           frame.point(0.0F, middle.v, middle.w));
        add_face(part, corners, out);
    }
}

// A section's own face at u, facing along `toward` x u.
void add_end(FixturePart* part, const Frame& frame, std::span<const Section> section, float u, float toward)
{
    std::vector<V3> corners;
    corners.reserve(section.size());
    for (const Section& s : section) {
        corners.push_back(frame.point(u, s.v, s.w));
    }
    add_face(part, corners, scaled(frame.u, toward));
}

bool frame_of(const LightFixture& fixture, Frame* out)
{
    Frame frame;
    frame.at = fixture.at;
    frame.u = fixture.along;
    if (!normalise(&frame.u)) {
        return false;
    }
    frame.w = sub(fixture.down, scaled(frame.u, dot(fixture.down, frame.u)));
    if (!normalise(&frame.w)) {
        return false;
    }
    frame.v = cross(frame.w, frame.u);
    *out = frame;
    return fixture.length > 0.0F && fixture.width > 0.0F && fixture.depth > 0.0F;
}

float cap_length(const LightFixture& fixture)
{
    return std::min(fixture.length * kBattenCap, fixture.width * kBattenCapMost);
}

// The batten's lens section (light_fixture.h's drawing), from its one upper edge round under to the other.
std::array<Section, 6> lens_section(const LightFixture& fixture)
{
    const float half = fixture.width * kHalf;
    const float floor = fixture.width * kBattenLensFloor * kHalf;
    const float top = fixture.depth * kBattenLensTop;
    const float knee = fixture.depth * kBattenLensKnee;
    return {{{-half, top}, {-half, knee}, {-floor, fixture.depth}, {floor, fixture.depth}, {half, knee}, {half, top}}};
}

} // namespace

bool fixture_mesh(const LightFixture& fixture, FixtureMesh* out)
{
    Frame frame;
    if (!frame_of(fixture, &frame)) {
        return false;
    }
    FixtureMesh mesh;
    const float end = fixture.length * kHalf;
    const float cap = cap_length(fixture);
    const std::array<Section, 6> lens = lens_section(fixture);
    // the lens between the caps
    add_sides(&mesh.lens, frame, lens, -end + cap, end - cap);
    // the channel's two sides over the lens's edges
    const float channel = fixture.width * kBattenChannelWidth * kHalf;
    const float channel_depth = fixture.depth * kBattenChannelDepth;
    for (const float side : {-1.0F, 1.0F}) {
        const std::array<Section, 2> wall{{{side * channel, 0.0F}, {side * channel, channel_depth}}};
        const std::array<V3, 4> corners{frame.point(-end + cap, wall[0].v, wall[0].w), frame.point(end - cap, wall[0].v, wall[0].w),
                                        frame.point(end - cap, wall[1].v, wall[1].w), frame.point(-end + cap, wall[1].v, wall[1].w)};
        add_face(&mesh.body, corners, scaled(frame.v, side));
    }
    // the lens's shoulders: the strip from each upper edge in to the channel (the lens is closed toward the ceiling)
    for (const float side : {-1.0F, 1.0F}) {
        const float top = fixture.depth * kBattenLensTop;
        const std::array<V3, 4> corners{frame.point(-end + cap, side * channel, top), frame.point(end - cap, side * channel, top),
                                        frame.point(end - cap, side * fixture.width * kHalf, top),
                                        frame.point(-end + cap, side * fixture.width * kHalf, top)};
        add_face(&mesh.body, corners, scaled(frame.w, -1.0F));
    }
    // the end caps - the diffuser's own, lit as it is: the lens's section grown, up to the ceiling, closed at both ends
    std::array<Section, 6> grown = lens;
    for (Section& s : grown) {
        s.v *= kBattenCapGrow;
        s.w *= kBattenCapGrow;
    }
    grown.front().w = 0.0F;
    grown.back().w = 0.0F;
    for (const float side : {-1.0F, 1.0F}) {
        const float outer = side * end;
        const float inner = side * (end - cap);
        add_sides(&mesh.lens, frame, grown, std::min(outer, inner), std::max(outer, inner));
        add_end(&mesh.lens, frame, grown, outer, side);
        add_end(&mesh.body, frame, grown, inner, -side); // (its back, round the lens: the cap's rim)
    }
    *out = std::move(mesh);
    return true;
}

std::vector<LightTriangle> fixture_triangles(const FixturePart& part)
{
    std::vector<LightTriangle> out;
    for (const std::vector<uint16_t>& face : part.faces) {
        for (std::size_t i = 2; i < face.size(); ++i) {
            out.push_back({core::at(part.vertices, face.front()).position, core::at(part.vertices, core::at(face, i - 1)).position,
                           core::at(part.vertices, core::at(face, i)).position});
        }
    }
    return out;
}

std::vector<uint16_t> fixture_strip(const FixturePart& part)
{
    std::vector<uint16_t> strip;
    for (const std::vector<uint16_t>& face : part.faces) {
        if (face.size() < 3) {
            continue;
        }
        // (0, 1, n-1, 2, n-2 ...: every triangle of the zigzag wound as the face, the odd ones turned by the strip)
        std::vector<uint16_t> run{face.front()};
        std::size_t low = 1;
        std::size_t high = face.size() - 1;
        while (low <= high) {
            run.push_back(core::at(face, low++));
            if (low <= high) {
                run.push_back(core::at(face, high--));
            }
        }
        if (!strip.empty()) {
            // (the join: the last corner and this face's first again - and once more where that leaves an odd index)
            strip.push_back(strip.back());
            strip.push_back(run.front());
            if ((strip.size() % 2) != 0) {
                strip.push_back(run.front());
            }
        }
        strip.insert(strip.end(), run.begin(), run.end());
    }
    return strip;
}

double fixture_lens_m2(const LightFixture& fixture)
{
    FixtureMesh mesh;
    if (!fixture_mesh(fixture, &mesh)) {
        return 0.0;
    }
    double area = 0.0;
    for (const LightTriangle& t : fixture_triangles(mesh.lens)) {
        area += static_cast<double>(length(cross(sub(t[1], t[0]), sub(t[2], t[0])))) * 0.5;
    }
    return area * kMetresPerUnit * kMetresPerUnit;
}

} // namespace render::rt
