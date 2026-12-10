// Texture splats on PC and the projection's geometry helpers: see texture_splats.h. The maths follows the original's
// x87 code: double precision where it keeps values in registers, floats where it stores them.

#include "render_pc/texture_splats.h"
#include "base/maths/view_transforms.h"
#include "engine/gfx/mesh_formats.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/engine_splats.h"
#include "base/core/cursor.h"
#include "render_pc/geom.h"

#include <bit>
#include <cmath>
#include <cstddef>
#include <span>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <array>
#include <vector>

#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "engine/gfx/engine_effects.h"
#include "engine/gfx/projected_vertex.h"
#include "engine/gfx/surface_material.h"
#include "render_pc/sub_mesh.h"
#include "render_pc/pc_scene.h"
#include "engine/gfx/scene_lights.h"
#include "render_pc/render_state.h"
#include "base/lists/object_set.h"
#include "engine/gfx/vertex_view.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "render_pc/shader_slots.h"
#include "platform/crt.h"
#include "base/core/checked_index.h"
#include "render_pc/pc_texture.h"
#include "base/core/no_destroy.h"
#include "engine/gfx/effects_state.h"
#include "base/maths/vec2.h"
#include "base/maths/trig.h"
#include "platform/run_log.h"

namespace render {

constexpr std::size_t kSplatVertexBufferBytes = 128;
constexpr int kByte1Shift = 8;
constexpr int kByte2Shift = 16;
constexpr int kByte3Shift = 24;
constexpr double kHalf = 0.5;
constexpr float kHalfF = 0.5F;
constexpr int kSplatCount = 0x100;
constexpr float kMillisecondsPerSecond = 1000.0F;
constexpr int kRgbMask = 0xFFFFFF;
constexpr uint32_t kSplatAlphaBits = 0x80000000;
constexpr int kSplatDepthBias = 0x14;
constexpr int kBorderBothWays = 0x20002; // an address mode: border (2) in U and in V
constexpr uint32_t kNeutralColour = 0x80808080;
constexpr float kSplatNearDepth = 0.1F;
constexpr float kVerticalDirectionThreshold = 0.5F;
constexpr uint32_t kTwoPiBits = 0x40C90FDBU;
constexpr uint32_t kPerRandBits = 0x38000100U; // 1 / 32767
constexpr int kIntMax = 0x7FFFFFFF;
constexpr double kGreyScale = 128.0;
constexpr std::size_t kSplitPieceVertices = 12; // a split triangle's four pieces pushed back

namespace {
// NOT ORIGINAL grouping - texture_splats.cpp's state (the original's globals). Made on first use, never destroyed
// (texture_splats_state()).
struct TextureSplatsState {
    std::array<uint8_t, kSplatVertexBufferBytes> splat_middle20_{};
    std::array<uint8_t, kSplatVertexBufferBytes> splat_middle12_{};
    std::array<uint8_t, kSplatVertexBufferBytes> splat_middle01_{};
    std::array<uint8_t, kSplatVertexBufferBytes> splat_vertex0_{};
    std::array<uint8_t, kSplatVertexBufferBytes> splat_vertex1_{};
    std::array<uint8_t, kSplatVertexBufferBytes> splat_vertex2_{};
};

TextureSplatsState& texture_splats_state()
{
    static core::NoDestroy<TextureSplatsState> state;
    return state.get();
}

} // namespace

namespace {

// RGBA bytes as ARGB.
uint32_t to_argb(uint32_t rgba)
{
    const uint8_t red = rgba & 0xFF;
    const uint8_t green = (rgba >> 8) & 0xFF;
    const uint8_t blue = (rgba >> 16) & 0xFF;
    const uint8_t alpha = rgba >> 24;
    return (static_cast<uint32_t>(alpha) << kByte3Shift) | (static_cast<uint32_t>(red) << kByte2Shift) |
           (static_cast<uint32_t>(green) << kByte1Shift) | blue;
}

// The vertex stack (0x006FC4A0: +0 what's on it, +4 a vertex's size; not rewritten yet): popped into / pushed from.
uint32_t get_vertex_size() { return effects_state().vertex_stack().vertex_size(); }
void pop_vertex(uint8_t* out) { effects_state().vertex_stack().stack_off(out); }
void push_vertex(const uint8_t* vertex) { effects_state().vertex_stack().stack_on(vertex); }
void push_vertex(const ProjectedVertex& vertex)
{
    const auto bytes = std::bit_cast<std::array<uint8_t, sizeof(ProjectedVertex)>>(vertex);
    effects_state().vertex_stack().stack_on(bytes.data());
}

// A byte channel's midpoint as the original computes it: a + (b - a) / 2, the division rounding towards 0.
uint8_t byte_midpoint(uint8_t a, uint8_t b) { return static_cast<uint8_t>(a + ((static_cast<int>(b) - a) / 2)); }
float midpoint(float a, float b) { return static_cast<float>(((static_cast<double>(b) - a) * kHalf) + a); }

} // namespace

ProjectedVertex& splat_vertex(TextureSplats& splats, int index)
{
    return core::at(core::at(splats.vertices, index / 3), index % 3);
}

// 0x00490CD0
int oldest_slot(const TextureSplats& splats, uint32_t count)
{
    int oldest = 0;
    int most = core::at(splats.correction_steps_, 0) - static_cast<int>(core::at(splats.alive, 0));
    for (uint32_t i = 0; i < count; ++i) {
        if (core::at(splats.alive, i) == 0U) {
            return static_cast<int>(i);
        }
        const int age = core::at(splats.correction_steps_, i) - static_cast<int>(core::at(splats.alive, i));
        if (age > most) {
            most = age;
            oldest = static_cast<int>(i);
        }
    }
    return oldest;
}

// 0x004B87B0
void light_texture_splats(TextureSplats* splats)
{
    for (int i = 0; i <= splats->last; ++i) {
        auto& triangle = core::at(splats->vertices, i);
        const std::array<uint32_t, 3>& base = core::at(splats->base_colors_, i);
        // (the lit colours come back over `colors`, which first holds the base colours)
        std::array<uint32_t, 3> colors{};
        colors = base;
        const auto& at = core::at(triangle, 0).position;
        std::array<maths::Vec4, 3> points{};
        for (auto& point : points) {
            point = {.x = core::at(at, 0), .y = core::at(at, 1), .z = core::at(at, 2), .w = 0.0F};
        }
        light_vertex_colours(base, colors, points, nullptr, 3);
        for (int k = 0; k < 3; ++k) {
            core::at(triangle, k).argb = to_argb(core::at(colors, k));
        }
    }
}

// 0x004B9200
void kill_all_texture_splats()
{
    effects_state().splat_sets().for_each([](TextureSplats* splats) {
        if (MaterialRef* material = splats->material) {
            material->~MaterialRef(); // (the destructor's body)
            memory::Hub::dealloc(material);
        }
        effects_state().splat_sets().erase(splats);
        memory::Hub::dealloc(splats);
    });
}

// 0x004B92A0
void kill_texture_splats_in_box(const maths::BBox* box)
{
    effects_state().splat_sets().for_each([box](TextureSplats* splats) {
        for (int i = 0; i < kSplatCount; ++i) {
            const auto& position = core::at(core::at(splats->vertices, i), 0).position;
            if (core::at(position, 0) >= box->min.x && core::at(position, 1) >= box->min.y &&
                core::at(position, 2) >= box->min.z && core::at(position, 0) <= box->max.x &&
                core::at(position, 1) <= box->max.y && core::at(position, 2) <= box->max.z) {
                core::at(splats->alive, i) = 0;
            }
        }
    });
}

// 0x004B9380
void draw_texture_splats()
{
    set_vertex_format(kFvfXyz | kFvfDiffuse | kFvfTex1);
    gpu().set_sampler_state(0, GpuSamplerState::kBorderColour, 0);
    uint32_t min_filter = 0;
    gpu().get_sampler_state(0, GpuSamplerState::kMinFilter, &min_filter);
    gpu().set_sampler_state(0, GpuSamplerState::kMinFilter, gpu_value::kFilterLinear);
    effects_state().splat_sets().for_each([](TextureSplats* splats) {
        if (splats->last < 0) {
            return;
        }
        for (int j = 0; j <= splats->last; ++j) {
            double factor = 1.0;
            if (!(0.0F == core::at(splats->correction_a_, j) - core::at(splats->correction_b_, j))) {
                const double ratio =
                    static_cast<double>(core::at(splats->correction_a_, j)) / core::at(splats->correction_b_, j);
                const double steps = core::at(splats->correction_steps_, j);
                const double fraction = (steps - static_cast<int>(core::at(splats->alive, j))) / steps;
                factor = 1.0 / ((fraction * (1.0 - ratio)) + ratio);
            }
            auto& uv = splat_vertex(*splats, j).uv; // (vertex j: the coordinates follow the vertices, not the triangles)
            core::at(uv, 0) = static_cast<float>(
                ((static_cast<double>(core::at(core::at(splats->uvs, j), 0)) - kHalfF) * factor) + kHalfF);
            core::at(uv, 1) = static_cast<float>(
                ((static_cast<double>(core::at(core::at(splats->uvs, j), 1)) - kHalfF) * factor) + kHalfF);
        }
        splats->material->hand_in(); // (the material's set-up)
        set_pixel_shader(core::at(pixel_shaders(), kPixelShader964), splats->material);
        gpu().draw_from_memory(GpuPrimitive::kTriangleList, splats->last + 1, splats->vertices.data(),
                               sizeof(ProjectedVertex));
    });
    gpu().set_sampler_state(0, GpuSamplerState::kMinFilter, min_filter);
}

// 0x004B7FA0
bool segments_intersect(const Segment2& a, const Segment2& b)
{
    const float ax = a.from.x;
    const float ay = a.from.y;
    const float bx = a.to.x;
    const float by = a.to.y;
    const float cx = b.from.x;
    const float cy = b.from.y;
    const float dx = b.to.x;
    const float dy = b.to.y;
    // (the stored differences are floats; the rest stays in registers)
    auto abx = static_cast<float>(static_cast<double>(bx) - ax);
    auto aby = static_cast<float>(static_cast<double>(by) - ay);
    const double dcx = static_cast<double>(cx) - dx;
    const double dcy = static_cast<double>(cy) - dy;
    auto cax = static_cast<float>(static_cast<double>(ax) - cx);
    auto cay = static_cast<float>(static_cast<double>(ay) - cy);
    auto along = static_cast<float>((cax * dcy) - (cay * dcx));
    auto denominator = static_cast<float>((aby * dcx) - (dcy * abx));
    const double other = (static_cast<double>(cay) * abx) - (static_cast<double>(cax) * aby);
    if (denominator > 0.0F) {
        if (along < 0.0F || along > denominator) {
            return false;
        }
        return !(other < 0.0 || other > denominator);
    }
    if (along > 0.0F || along < denominator) {
        return false;
    }
    return !(other > 0.0 || other < denominator);
}

// 0x004B88D0
bool triangle_overlaps_screen(float x0, float y0, float x1, float y1, float x2, float y2)
{
    if ((x0 < -1.0F && x1 < -1.0F && x2 < -1.0F) || (x0 > 1.0F && x1 > 1.0F && x2 > 1.0F) ||
        (y0 < -1.0F && y1 < -1.0F && y2 < -1.0F) || (y0 > 1.0F && y1 > 1.0F && y2 > 1.0F)) {
        return false;
    }
    // the square's edges against the triangle's
    const std::array<std::array<float, 2>, 4> corners = {{{-1.0F, -1.0F}, {1.0F, -1.0F}, {1.0F, 1.0F}, {-1.0F, 1.0F}}};
    for (int i = 0; i < 4; ++i) {
        const auto& corner_a = core::at(corners, i);
        const auto& corner_b = core::at(corners, (i + 1) % 4);
        const Segment2 edge{.from = {.x = core::at(corner_a, 0), .y = core::at(corner_a, 1)},
                            .to = {.x = core::at(corner_b, 0), .y = core::at(corner_b, 1)}};
        if (segments_intersect({.from = {.x = x0, .y = y0}, .to = {.x = x1, .y = y1}}, edge) ||
            segments_intersect({.from = {.x = x1, .y = y1}, .to = {.x = x2, .y = y2}}, edge) ||
            segments_intersect({.from = {.x = x2, .y = y2}, .to = {.x = x0, .y = y0}}, edge)) {
            return true;
        }
    }
    // a vertex inside the square
    const std::array<std::array<float, 2>, 3> vertices = {{{x0, y0}, {x1, y1}, {x2, y2}}};
    for (const auto& v : vertices) {
        if (core::at(v, 0) >= -1.0F && core::at(v, 0) <= 1.0F && core::at(v, 1) >= -1.0F && core::at(v, 1) <= 1.0F) {
            return true;
        }
    }
    // a corner inside the triangle: on the inner side of each edge (as the original rounds)
    const double e0 = static_cast<double>(x2) - x1;
    const double f0 = static_cast<double>(y2) - y1;
    auto side0 = static_cast<float>(((static_cast<double>(y0) - y1) * e0) - (f0 * (static_cast<double>(x0) - x1)));
    auto e0f = static_cast<float>(e0);
    auto f0f = static_cast<float>(f0);
    for (const auto& corner : corners) {
        double px = static_cast<double>(core::at(corner, 0)) - x1;
        double py = static_cast<double>(core::at(corner, 1)) - y1;
        if (!(((py * e0f) - (f0f * px)) * side0 >= 0.0)) {
            continue;
        }
        px = static_cast<double>(core::at(corner, 0)) - x2;
        py = static_cast<double>(core::at(corner, 1)) - y2;
        const double e1 = static_cast<double>(x0) - x2;
        const double f1 = static_cast<double>(y0) - y2;
        auto e1f = static_cast<float>(e1);
        auto f1f = static_cast<float>(f1);
        auto g1 = static_cast<float>(static_cast<double>(x1) - x2);
        auto h1 = static_cast<float>(static_cast<double>(y1) - y2);
        if (!(((py * e1) - (f1f * px)) * ((static_cast<double>(h1) * e1f) - (f1 * g1)) >= 0.0)) {
            continue;
        }
        px = static_cast<double>(core::at(corner, 0)) - x0;
        py = static_cast<double>(core::at(corner, 1)) - y0;
        const double e2 = static_cast<double>(x1) - x0;
        const double f2 = static_cast<double>(y1) - y0;
        auto e2f = static_cast<float>(e2);
        auto f2f = static_cast<float>(f2);
        auto g2 = static_cast<float>(static_cast<double>(x2) - x0);
        auto h2 = static_cast<float>(static_cast<double>(y2) - y0);
        if (((py * e2) - (f2f * px)) * ((static_cast<double>(h2) * e2f) - (f2 * g2)) >= 0.0) {
            return true;
        }
    }
    return false;
}

// 0x004B8220
bool split_next_triangle(std::vector<uint8_t>& out, const MeshRef* format)
{
    VertexStack& stack = effects_state().vertex_stack();
    if (stack.used() == 0U) {
        return false;
    }
    const std::span<uint8_t> v2 = texture_splats_state().splat_vertex2_; // (the three popped, last pushed first)
    const std::span<uint8_t> v1 = texture_splats_state().splat_vertex1_;
    const std::span<uint8_t> v0 = texture_splats_state().splat_vertex0_;
    pop_vertex(v2.data());
    pop_vertex(v1.data());
    pop_vertex(v0.data());
    const uint32_t size = get_vertex_size();
    const auto p0 = gpu::VertexView(v0.data(), size, 1).float3(0);
    const auto p1 = gpu::VertexView(v1.data(), size, 1).float3(0);
    const auto p2 = gpu::VertexView(v2.data(), size, 1).float3(0);
    // the edges from v0 and their cross product (as the original: some parts rounded to floats on the way)
    const double ax = static_cast<double>(core::at(p1, 0)) - core::at(p0, 0);
    const double ay = static_cast<double>(core::at(p1, 1)) - core::at(p0, 1);
    const double az = static_cast<double>(core::at(p1, 2)) - core::at(p0, 2);
    auto ayf = static_cast<float>(ay);
    auto azf = static_cast<float>(az);
    auto bxf = static_cast<float>(static_cast<double>(core::at(p2, 0)) - core::at(p0, 0));
    auto byf = static_cast<float>(static_cast<double>(core::at(p2, 1)) - core::at(p0, 1));
    const double bz = static_cast<double>(core::at(p2, 2)) - core::at(p0, 2);
    auto cross_x = static_cast<float>((bz * ay) - (byf * az));
    auto cross_y = static_cast<float>((az * bxf) - (bz * ax));
    const double cross_z = (ax * byf) - (ay * bxf);
    const double length_squared =
        (cross_z * cross_z) + (static_cast<double>(cross_y) * cross_y) + (static_cast<double>(cross_x) * cross_x);
    // NOT ORIGINAL: a triangle the stack has no room to split (its four pieces, twelve vertices) is kept as it is
    const bool room = stack.used() + (kSplitPieceVertices * static_cast<std::size_t>(size)) <= stack.data().size();
    const bool split = length_squared > effects_state().split_area_limit();
    if (split && !room) {
        static bool noted = false;
        if (!noted) {
            noted = true;
            get_log(
                "split triangles: the vertex stack is full (%u bytes, %u a vertex) - a triangle (%g %g %g) (%g %g %g) "
                "(%g %g %g) kept unsplit (its cross product squared %g, the limit %g); noted once",
                stack.used(), size, core::at(p0, 0), core::at(p0, 1), core::at(p0, 2), core::at(p1, 0), core::at(p1, 1),
                core::at(p1, 2), core::at(p2, 0), core::at(p2, 1), core::at(p2, 2), length_squared,
                static_cast<double>(effects_state().split_area_limit()));
        }
    }
    if (!split || !room) {
        for (const std::span<uint8_t> v : {v0, v1, v2}) {
            out.insert(out.end(), v.begin(), v.begin() + size);
        }
        return true;
    }
    // the midpoints of the edges: v0-v1, v1-v2, v2-v0
    const std::span<uint8_t> m01 = texture_splats_state().splat_middle01_;
    const std::span<uint8_t> m12 = texture_splats_state().splat_middle12_;
    const std::span<uint8_t> m20 = texture_splats_state().splat_middle20_;
    std::memcpy(m01.data(), v0.data(), size);
    std::memcpy(m12.data(), v1.data(), size);
    std::memcpy(m20.data(), v2.data(), size);
    gpu::VertexWriter(m01.data(), size, 1)
        .set_float3(0, 0, static_cast<float>((ax * kHalf) + core::at(p0, 0)),
                    static_cast<float>((static_cast<double>(ayf) * kHalf) + core::at(p0, 1)),
                    static_cast<float>((static_cast<double>(azf) * kHalf) + core::at(p0, 2)));
    std::array<float, 3> q12{};
    std::array<float, 3> q20{};
    for (int k = 0; k < 3; ++k) {
        core::at(q12, k) = midpoint(core::at(p1, k), core::at(p2, k));
    }
    for (int k = 0; k < 3; ++k) {
        core::at(q20, k) = midpoint(core::at(p2, k), core::at(p0, k));
    }
    gpu::VertexWriter(m12.data(), size, 1).set_floats(0, 0, q12);
    gpu::VertexWriter(m20.data(), size, 1).set_floats(0, 0, q20);
    if (const uint8_t colour_offset = format->color_offset()) {
        for (int k = 0; k < 4; ++k) {
            core::at(m01, colour_offset + k) =
                byte_midpoint(core::at(v0, colour_offset + k), core::at(v1, colour_offset + k));
            core::at(m12, colour_offset + k) =
                byte_midpoint(core::at(v1, colour_offset + k), core::at(v2, colour_offset + k));
            core::at(m20, colour_offset + k) =
                byte_midpoint(core::at(v2, colour_offset + k), core::at(v0, colour_offset + k));
        }
    }
    if (const uint8_t uv_offset = format->uv_offset()) {
        const auto uv0 = gpu::VertexView(v0.data(), size, 1).float2(0, uv_offset);
        const auto uv1 = gpu::VertexView(v1.data(), size, 1).float2(0, uv_offset);
        const auto uv2 = gpu::VertexView(v2.data(), size, 1).float2(0, uv_offset);
        std::array<float, 2> uv01{};
        std::array<float, 2> uv12{};
        std::array<float, 2> uv20{};
        for (int k = 0; k < 2; ++k) {
            core::at(uv01, k) = midpoint(core::at(uv0, k), core::at(uv1, k));
            core::at(uv12, k) = midpoint(core::at(uv1, k), core::at(uv2, k));
            core::at(uv20, k) = midpoint(core::at(uv2, k), core::at(uv0, k));
        }
        gpu::VertexWriter(m01.data(), size, 1).set_floats(0, uv_offset, uv01);
        gpu::VertexWriter(m12.data(), size, 1).set_floats(0, uv_offset, uv12);
        gpu::VertexWriter(m20.data(), size, 1).set_floats(0, uv_offset, uv20);
    }
    for (const std::span<uint8_t> v : {v0, m01, m20, m01, v1, m12, m01, m12, m20, m20, m12, v2}) {
        push_vertex(v.data());
    }
    return true;
}

std::size_t split_pushed_triangle(std::vector<uint8_t>& out, const MeshRef* format, std::size_t most_pieces)
{
    VertexStack& stack = effects_state().vertex_stack();
    const uint32_t size = stack.vertex_size();
    const std::size_t triangle_bytes = 3 * static_cast<std::size_t>(size);
    if (stack.used() < triangle_bytes) {
        return 0;
    }
    const uint32_t base = stack.used() - static_cast<uint32_t>(triangle_bytes); // (what was on the stack below it)
    const std::span<const uint8_t> on_stack = std::span(stack.data()).subspan(base, triangle_bytes);
    const std::vector<uint8_t> whole(on_stack.begin(), on_stack.end()); // (its pieces are pushed over it)
    const std::size_t first = out.size();
    while (stack.used() > base && split_next_triangle(out, format)) {
        if ((out.size() - first) / triangle_bytes <= most_pieces) {
            continue;
        }
        // too many: the pieces taken back, the stack back to below the triangle, the triangle kept whole
        out.resize(first);
        static bool noted = false;
        if (!noted) {
            noted = true;
            const gpu::VertexView corners(whole.data(), size, 3);
            const auto p0 = corners.float3(0);
            const auto p1 = corners.float3(1);
            const auto p2 = corners.float3(2);
            get_log("split triangles: a triangle (%.9g %.9g %.9g) (%.9g %.9g %.9g) (%.9g %.9g %.9g) would split into "
                    "more than %zu pieces "
                    "at the limit %g (next to no area: its corners all but in a line) - kept whole; noted once",
                    core::at(p0, 0), core::at(p0, 1), core::at(p0, 2), core::at(p1, 0), core::at(p1, 1),
                    core::at(p1, 2), core::at(p2, 0), core::at(p2, 1), core::at(p2, 2), most_pieces,
                    static_cast<double>(effects_state().split_area_limit()));
        }
        out.insert(out.end(), whole.begin(), whole.end());
        stack.set_used(base);
        return 1;
    }
    return (out.size() - first) / triangle_bytes;
}

namespace {

int get_rand() { return crt::get_rand(); } // (the game's C runtime's)

// D3DX (linked library code).
void transform_coord(float* out, const float* v, const maths::Mat4* matrix)
{
    maths::transform_coord(out, v, matrix->data());
}
void normalize3(float* v) { maths::normalize3(v, v); }
void get_look_at(maths::Mat4* out, const float* eye, const float* at, const float* up)
{
    maths::matrix_look_at_rh(out->data(), eye, at, up);
}
void ortho(maths::Mat4* out, float width, float height, float near_z, float far_z)
{
    maths::matrix_ortho_rh(out->floats(), width, height, near_z, far_z);
}
void get_multiply(maths::Mat4* out, const maths::Mat4* a, const maths::Mat4* b) { maths::matrix_multiply(out, a, b); }

// A set's oldest triangle (a free one first: 0x00490CD0, the engine's).
int oldest_triangle(const TextureSplats* splats) { return oldest_slot(*splats, kSplatCount); }
// The lifetime in milliseconds (the C runtime's _ftol: truncated).
int get_milliseconds(float seconds) { return static_cast<int>(static_cast<double>(seconds) * kMillisecondsPerSecond); }
// A vertex colour as the splats keep it: opaque-ish (alpha 0x80).
uint32_t splat_color(uint32_t color) { return (color & kRgbMask) | kSplatAlphaBits; }

// The pieces the splitter makes are splat vertices (the stack's vertex size is one's) - read as bytes.
ProjectedVertex piece_at(const gpu::VertexView& pieces, size_t index)
{
    return pieces.value<ProjectedVertex>(index, 0);
}

} // namespace

// 0x004B9A60
TextureSplats* get_texture_splats(TextureImage* texture)
{
    if (TextureSplats* splats = effects_state().splat_sets().find_if(
            [texture](const TextureSplats* set) { return core::at(set->material->textures(), 0) == texture; })) {
        return splats;
    }
    void* memory = memory::alloc(sizeof(MaterialRef));
    MaterialRef* material = memory ? memory::construct_in<MaterialRef>(memory) : nullptr;
    // (no check: a failed allocation writes through null, as the original)
    core::at(material->pass_flags(), 0) = texture ? 4 : 0; // (the pass's flags)
    const int random_a = get_rand();
    const int random_b = get_rand();
    material->set_checksum(random_a * random_b); // a random checksum
    core::at(material->textures(), 0) = texture;
    material->set_pass_count(1);                                   // one pass
    material->set_two_sided(1);
    material->set_depth_bias(kSplatDepthBias);
    core::at(material->blend_modes(), 0) = kBlendModeAlpha; // its blend mode
    for (int k = 0; k < 3; ++k) {
        core::at(core::at(material->pass_color(), 0), k) = kHalfF; // its colour
    }
    core::at(material->address_modes(), 0) = kBorderBothWays;
    core::at(material->mip_lod_bias(), 0) = 0;
    material->set_alpha_ref(1);
    auto* splats = static_cast<TextureSplats*>(memory::alloc(sizeof(TextureSplats)));
    splats->last = 0;
    splats->material = material;
    std::memset(splats->alive.data(), 0, sizeof(splats->alive));
    for (int vertex_index = 0; vertex_index < kSplatVertices; ++vertex_index) {
        ProjectedVertex& vertex = splat_vertex(*splats, vertex_index);
        vertex.position = {};
        vertex.argb = kNeutralColour;
    }
    effects_state().splat_sets().insert(splats);
    return splats;
}

namespace {

// What a splat's triangles share: the parameters, the projection, the ray's direction and the cone's cosine, the
// splat set (made with the first triangle kept).
struct SplatCast {
    SplatParams* params{};
    const maths::Mat4* combined{};
    std::array<float, 3> direction{};
    float cone{};
    TextureSplats* splats{};
};

// The ray's direction (normalised when it has a length; the parts stored are floats); its length.
float ray_direction(SplatParams* params, std::array<float, 3>& direction)
{
    auto& start = params->start();
    auto& end = params->end();
    const double dz = static_cast<double>(core::at(end, 2)) - core::at(start, 2);
    auto dyf = static_cast<float>(static_cast<double>(core::at(end, 1)) - core::at(start, 1));
    auto dxf = static_cast<float>(static_cast<double>(core::at(end, 0)) - core::at(start, 0));
    direction = {{dxf, dyf, static_cast<float>(dz)}};
    const double length_squared = (static_cast<double>(dxf) * dxf) + (static_cast<double>(dyf) * dyf) + (dz * dz);
    auto length = static_cast<float>(std::sqrt(length_squared));
    const double norm = std::sqrt(length_squared);
    if (norm > 0.0) {
        const double inverse = 1.0 / norm;
        core::at(direction, 0) = static_cast<float>(dxf * inverse);
        core::at(direction, 1) = static_cast<float>(dyf * inverse);
        core::at(direction, 2) = static_cast<float>(dz * inverse);
    }
    return length;
}

// The projection: looking along the ray, the texture's up from `up` (the ray moved by it, and the height its
// distance), else about y (turned by the angle - or a random one - when the ray is steep).
void splat_projection(SplatParams* params, const std::array<float, 3>& direction, float length, maths::Mat4& combined)
{
    auto& start = params->start();
    auto& end = params->end();
    maths::Vec4 up{};
    maths::Mat4 view{};
    maths::Mat4 projection{};
    if (params->up()) {
        const std::span<const float, 3> from(params->up(), 3);
        const double az = static_cast<double>(core::at(start, 2)) - core::at(from, 2);
        const double ay = static_cast<double>(core::at(start, 1)) - core::at(from, 1);
        up[0] = static_cast<float>(static_cast<double>(core::at(start, 0)) - core::at(from, 0));
        up[1] = static_cast<float>(ay);
        up[2] = static_cast<float>(az);
        up[3] = 1.0F;
        auto height = static_cast<float>(std::sqrt((static_cast<double>(up[0]) * up[0]) + (ay * ay) + (az * az)));
        core::at(start, 0) = static_cast<float>(static_cast<double>(core::at(start, 0)) - up[0]);
        core::at(start, 1) = static_cast<float>(static_cast<double>(core::at(start, 1)) - ay);
        core::at(start, 2) = static_cast<float>(static_cast<double>(core::at(start, 2)) - az);
        core::at(start, 3) = static_cast<float>(static_cast<double>(core::at(start, 3)) - 1.0F);
        core::at(end, 0) = static_cast<float>(static_cast<double>(core::at(end, 0)) - up[0]);
        core::at(end, 1) = static_cast<float>(static_cast<double>(core::at(end, 1)) - ay);
        core::at(end, 2) = static_cast<float>(static_cast<double>(core::at(end, 2)) - az);
        core::at(end, 3) = static_cast<float>(static_cast<double>(core::at(end, 3)) - 1.0F);
        up.make_unit();
        get_look_at(&view, start.data(), end.data(), up.data());
        ortho(&projection, params->size(), height, kSplatNearDepth, length);
    } else {
        if (std::fabs(core::at(direction, 1)) > kVerticalDirectionThreshold) {
            double angle = params->angle();
            if (0.0F == params->angle()) {
                angle = get_rand() * static_cast<double>(std::bit_cast<float>(kTwoPiBits)) *
                        std::bit_cast<float>(kPerRandBits); // (2 pi, 1 / 32767)
            }
            up[0] = static_cast<float>(std::sin(angle));
            up[1] = 0.0F;
            up[2] = static_cast<float>(std::cos(angle));
        } else {
            up[0] = 0.0F;
            up[1] = 1.0F;
            up[2] = 0.0F;
        }
        up[3] = 1.0F;
        get_look_at(&view, start.data(), end.data(), up.data());
        ortho(&projection, params->size(), params->size(), kSplatNearDepth, length);
    }
    get_multiply(&combined, &view, &projection);
}

// Whether the face's normal is outside the cone about the ray (as the original rounds it).
bool faces_ray(const SplatCast& cast, const std::array<ProjectedVertex, 3>& triangle)
{
    const auto& p0 = core::at(triangle, 0).position;
    const auto& p1 = core::at(triangle, 1).position;
    const auto& p2 = core::at(triangle, 2).position;
    const std::array<float, 3>& direction = cast.direction;
    const double ez2 = static_cast<double>(core::at(p2, 2)) - core::at(p0, 2);
    const double ey2 = static_cast<double>(core::at(p2, 1)) - core::at(p0, 1);
    const double ex2 = static_cast<double>(core::at(p2, 0)) - core::at(p0, 0);
    const double ez1 = static_cast<double>(core::at(p1, 2)) - core::at(p0, 2);
    auto ey1f = static_cast<float>(static_cast<double>(core::at(p1, 1)) - core::at(p0, 1));
    auto ex1f = static_cast<float>(static_cast<double>(core::at(p1, 0)) - core::at(p0, 0));
    std::array<float, 3> normal = {{static_cast<float>((ez1 * ey2) - (ey1f * ez2)),
                                    static_cast<float>((ex1f * ez2) - (ez1 * ex2)),
                                    static_cast<float>((ey1f * ex2) - (ex1f * ey2))}};
    normalize3(normal.data());
    const double facing = (static_cast<double>(core::at(normal, 2)) * core::at(direction, 2)) +
                          (static_cast<double>(core::at(normal, 1)) * core::at(direction, 1)) +
                          (static_cast<double>(core::at(normal, 0)) * core::at(direction, 0));
    const double absolute = std::fabs(facing);
    return !(absolute < cast.cone || absolute == cast.cone);
}

// How fine to split the triangle: a 128th of its cross product's square.
void set_split_area(const std::array<ProjectedVertex, 3>& triangle)
{
    const auto& p0 = core::at(triangle, 0).position;
    const auto& p1 = core::at(triangle, 1).position;
    const auto& p2 = core::at(triangle, 2).position;
    const double ez1 = static_cast<double>(core::at(p1, 2)) - core::at(p0, 2);
    const double ey1 = static_cast<double>(core::at(p1, 1)) - core::at(p0, 1);
    const double ex1 = static_cast<double>(core::at(p1, 0)) - core::at(p0, 0);
    auto ez2f = static_cast<float>(static_cast<double>(core::at(p2, 2)) - core::at(p0, 2));
    auto ey2f = static_cast<float>(static_cast<double>(core::at(p2, 1)) - core::at(p0, 1));
    const double ex2 = static_cast<double>(core::at(p2, 0)) - core::at(p0, 0);
    auto cz = static_cast<float>((ey2f * ex1) - (ex2 * ey1));
    auto cy = static_cast<float>((ex2 * ez1) - (ez2f * ex1));
    const double cx = (ez2f * ey1) - (ey2f * ez1);
    effects_state().set_split_area_limit(static_cast<float>(
        ((cx * cx) + (static_cast<double>(cy) * cy) + (static_cast<double>(cz) * cz)) * (1.0 / kGreyScale)));
}

// A split piece kept in the set's triangle `slot`: its places, texture coordinates, colours, base greys, the depth
// and size corrections.
void keep_piece(const SplatCast& cast, const std::array<ProjectedVertex, 3>& piece, int slot)
{
    TextureSplats* splats = cast.splats;
    const SplatParams* params = cast.params;
    core::at(splats->alive, slot) = get_milliseconds(params->lifetime());
    core::at(splats->correction_steps_, slot) = get_milliseconds(params->lifetime());
    auto& into = core::at(splats->vertices, slot);
    for (int k = 0; k < 3; ++k) {
        core::at(into, k).position = core::at(piece, k).position;
        core::at(into, k).uv = core::at(piece, k).uv;
    }
    for (int k = 0; k < 3; ++k) {
        core::at(core::at(splats->uvs, (3 * slot) + k), 0) = core::at(core::at(into, k).uv, 0);
        core::at(core::at(splats->uvs, (3 * slot) + k), 1) = core::at(core::at(into, k).uv, 1);
    }
    for (int k = 0; k < 3; ++k) {
        core::at(into, k).argb = splat_color(core::at(piece, k).argb);
    }
    // the base colours: grey from each vertex colour's first byte (its blue)
    for (int k = 0; k < 3; ++k) {
        const auto grey = static_cast<uint8_t>(core::at(into, k).argb & 0xFF);
        core::at(core::at(splats->base_colors_, slot), k) =
            kSplatAlphaBits | (grey << kByte2Shift) | (grey << kByte1Shift) | grey;
    }
    core::at(splats->correction_a_, slot) = params->depth();
    core::at(splats->correction_b_, slot) = params->size();
}

// The triangle split (into `pieces`) and the pieces inside the projection kept, each into a triangle of the set;
// none kept: the triangle given back.
void split_and_keep(const SplatCast& cast, const std::array<ProjectedVertex, 3>& triangle, int slot)
{
    TextureSplats* splats = cast.splats;
    effects_state().vertex_stack() = VertexStack{}; // (emptied)
    effects_state().vertex_stack().set_vertex_size(sizeof(ProjectedVertex));
    push_vertex(core::at(triangle, 0));
    push_vertex(core::at(triangle, 1));
    push_vertex(core::at(triangle, 2));
    // (the original: a 0x2000-byte buffer - NOT ORIGINAL: split_pushed_triangle keeps within it)
    std::vector<uint8_t> pieces;
    pieces.reserve(kSplitBufferBytes);
    void* memory = memory::alloc(sizeof(MeshRef));
    MeshRef* format = memory ? memory::construct_in<MeshRef>(memory) : nullptr;
    format->set_color_offset(offsetof(ProjectedVertex, argb)); // (no check: as the original)
    format->set_uv_offset(offsetof(ProjectedVertex, uv));
    split_pushed_triangle(pieces, format, kMostProjectedPieces);
    // the pieces inside the projection, each into a triangle of the set
    bool kept = false;
    const auto piece_count = pieces.size() / sizeof(ProjectedVertex);
    const gpu::VertexView piece_vertices(pieces.data(), sizeof(ProjectedVertex), piece_count);
    for (size_t first = 0; first != piece_count; first += 3) {
        const std::array<ProjectedVertex, 3> piece = {{piece_at(piece_vertices, first),
                                                       piece_at(piece_vertices, first + 1),
                                                       piece_at(piece_vertices, first + 2)}};
        auto twice = [&](int piece_index, int axis) {
            const double value = core::at(core::at(piece, piece_index).uv, axis);
            return static_cast<float>(value + value - 1.0F);
        };
        if (!triangle_overlaps_screen(twice(0, 0), twice(0, 1), twice(1, 0), twice(1, 1), twice(2, 0), twice(2, 1))) {
            continue;
        }
        kept = true;
        keep_piece(cast, piece, slot);
        slot = oldest_triangle(splats);
    }
    if (!kept) {
        core::at(splats->alive, slot) = 0;
        collapse_splat_triangle(splats, slot);
    }
    format->~MeshRef(); // (the format mesh's destructor body)
    memory::Hub::dealloc(format);
}

// A mesh's triangle of indices `index` (its corners `corners`, projected `projected`) splatted: unless wholly in
// front or behind, off the square or facing away; into the set's oldest triangle, its texture coordinates from the
// projection, then split and kept.
void splat_triangle(SplatCast& cast, const MeshRef* mesh, const gpu::VertexView& mesh_vertices,
                    const std::array<uint32_t, 3>& index)
{
    const uint32_t ia = core::at(index, 0);
    const uint32_t ib = core::at(index, 1);
    const uint32_t ic = core::at(index, 2);
    const std::array<float, 3> a0 = mesh_vertices.float3(ia);
    const std::array<float, 3> a1 = mesh_vertices.float3(ib);
    const std::array<float, 3> a2 = mesh_vertices.float3(ic);
    std::array<float, 3> t0{};
    std::array<float, 3> t1{};
    std::array<float, 3> t2{};
    transform_coord(t0.data(), a0.data(), cast.combined);
    transform_coord(t1.data(), a1.data(), cast.combined);
    transform_coord(t2.data(), a2.data(), cast.combined);
    if ((core::at(t0, 2) < -1.0F && core::at(t1, 2) < -1.0F && core::at(t2, 2) < -1.0F) ||
        (core::at(t0, 2) > 1.0F && core::at(t1, 2) > 1.0F && core::at(t2, 2) > 1.0F)) {
        return;
    }
    if (!triangle_overlaps_screen(core::at(t0, 0), core::at(t0, 1), core::at(t1, 0), core::at(t1, 1), core::at(t2, 0),
                                  core::at(t2, 1))) {
        return;
    }
    if (!cast.splats) {
        cast.splats = get_texture_splats(image_of(cast.params->texture()));
    }
    TextureSplats* splats = cast.splats;
    const int slot = oldest_triangle(splats);
    auto& triangle = core::at(splats->vertices, slot);
    core::at(triangle, 0).position = a0;
    core::at(triangle, 1).position = a1;
    core::at(triangle, 2).position = a2;
    if (!faces_ray(cast, triangle)) {
        return;
    }
    core::at(splats->alive, slot) = cast.params->lifetime() < 0.0F || std::isnan(cast.params->lifetime())
                                        ? kIntMax
                                        : get_milliseconds(cast.params->lifetime());
    // texture coordinates from the projection (0-1 over the square)
    const std::array<const std::array<float, 3>*, 3> texcoords = {{&t0, &t1, &t2}};
    for (int k = 0; k < 3; ++k) {
        auto& uv = core::at(triangle, k).uv;
        core::at(uv, 0) =
            static_cast<float>((static_cast<double>(core::at((*core::at(texcoords, k)), 0)) + 1.0F) * kHalfF);
        core::at(uv, 1) =
            static_cast<float>((static_cast<double>(core::at((*core::at(texcoords, k)), 1)) + 1.0F) * kHalfF);
    }
    for (int k = 0; k < 3; ++k) {
        core::at(core::at(splats->uvs, (3 * slot) + k), 0) = core::at(core::at(triangle, k).uv, 0);
        core::at(core::at(splats->uvs, (3 * slot) + k), 1) = core::at(core::at(triangle, k).uv, 1);
    }
    for (int k = 0; k < 3; ++k) {
        core::at(triangle, k).argb = splat_color(mesh_vertices.word(core::at(index, k), mesh->color_offset()));
    }
    set_split_area(triangle);
    split_and_keep(cast, triangle, slot);
}

// A mesh's strip of triangles (its degenerate ones skipped) splatted.
void splat_mesh(SplatCast& cast, MeshRef* mesh)
{
    uint8_t* vertices = nullptr;
    mesh->vertex_store(0)->get_lock(0, 0, &vertices, kLockReadOnly);
    const gpu::VertexView mesh_vertices(vertices, mesh->stride(), mesh->vertex_count());
    uint16_t* locked_indices = nullptr;
    mesh->index_store(0)->get_lock(0, 0, &locked_indices, kLockReadOnly);
    const std::span<const uint16_t> indices(locked_indices, core::at(mesh->index_counts(), 0));
    // (a strip of fewer than two indices has no triangle: the first two are only read, as the original did)
    uint32_t index_a = !indices.empty() ? core::at(indices, 0) : 0U;
    uint32_t second = indices.size() > 1 ? core::at(indices, 1) : 0U;
    for (uint32_t strip = 2; strip < core::at(mesh->index_counts(), 0); ++strip) {
        const uint32_t third = core::at(indices, strip);
        const uint32_t ia = index_a;
        const uint32_t ib = second;
        const uint32_t ic = third;
        index_a = second;
        second = third;
        if (ia == ib || ia == ic || ib == ic) {
            continue;
        }
        splat_triangle(cast, mesh, mesh_vertices, {{ia, ib, ic}});
    }
}

} // namespace

// 0x004B9C30
TextureSplats* create_texture_splat(void** sectors, HitMesh* const* /*objects*/, SplatParams* params)
{
    SplatCast cast{.params = params};
    const float length = ray_direction(params, cast.direction);
    cast.cone = maths::runtime32::cos(params->cone_angle());
    maths::Mat4 combined{};
    splat_projection(params, cast.direction, length, combined);
    cast.combined = &combined;

    for (void* const sector : core::null_terminated(sectors)) {
        auto* geom = static_cast<PcGeom*>(static_cast<PcSector*>(sector)->geom_handle()); // (the sector's geom)
        if (!geom) {
            continue;
        }
        for (MeshRef* const mesh : geom->mesh_run()) {
            if ((mesh->flags() & 2) != 0U) {
                continue;
            }
            splat_mesh(cast, mesh);
        }
    }
    return cast.splats;
}

} // namespace render
