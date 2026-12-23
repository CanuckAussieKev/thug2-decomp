// Texture projections on PC: see pc_texture_projection.h. The maths follows the original's x87 code: double precision
// where it keeps values in registers, floats where it stores them.

#include "render_pc/pc_texture_projection.h"
#include "engine/sys/frame_blend.h"
#include "base/maths/view_transforms.h"
#include "base/core/cursor.h"
#include "render_pc/geom.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <array>
#include <vector>

#include "base/core/dbg.h"
#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "engine/gfx/engine_effects.h"
#include "engine/gfx/projected_vertex.h"
#include "engine/gfx/surface_material.h"
#include "render_pc/sub_mesh.h"
#include "render_pc/pc_scene.h"
#include "render_pc/pixel_shaders.h"
#include "render_pc/render_state.h"
#include "render_pc/simple_material.h"
#include "render_pc/texture_splats.h"
#include "base/maths/mat4.h"
#include "platform/crt.h"
#include "engine/sys/startup_init.h"
#include "engine/gfx/vertex_view.h"
#include "base/core/checked_index.h"
#include "render_pc/pc_texture.h"
#include "engine/gfx/renderer.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/mesh_formats.h"
#include "engine/gfx/effects_state.h"
#include <bit>

namespace render {

constexpr std::size_t kProjectionBatchLimit = 10;
constexpr uint32_t kRgbMask = 0xFFFFFF;
constexpr uint32_t kOpaqueAlpha = 0x80000000;
constexpr float kHalf = 0.5F;
constexpr int kProjectionPassFlags = 0x44;
constexpr float kNeutralPassColour = 128.0F;
constexpr int kProjectionAddressModes = 0x20002; // border addressing both ways
constexpr float kFinenessScale = 16.0F;

namespace {
auto& projection_batches()
{
    static std::array<ProjectionBatch, kProjectionBatchLimit> value; // (kBatchLimit)
    return value;
}

constexpr uint32_t kBatchLimit = 10;
constexpr uint32_t kBatchVertices = 0x600;

uint32_t& batch_count()
{
    static uint32_t projection_batch_count{};
    return projection_batch_count;
}
std::span<ProjectionBatch> get_batches() { return projection_batches(); }
// NOT ORIGINAL - [Graphics] max_fps (engine/sys/frame_blend.h): while frames are blended, the batches a tick filled are
// kept after its frame drew them (drawn again by the render-only frames) and emptied when the next tick fills them or
// draws - when the original emptied them after its draw, so the batches made (and their random sort keys) are the same.
bool& batches_drawn()
{
    static bool drawn = false;
    return drawn;
}
int get_rand() { return crt::get_rand(); } // (the game's C runtime's)

void transform_coord(float* out, const float* v, const maths::Mat4* matrix)
{
    maths::transform_coord(out, v, matrix->data()); // (the original's D3DX)
}

// The vertex stack (0x006FC4A0) the splitter works on.
void push_vertex(const ProjectedVertex& vertex)
{
    const auto bytes = std::bit_cast<std::array<uint8_t, sizeof(ProjectedVertex)>>(vertex);
    effects_state().vertex_stack().stack_on(bytes.data());
}

uint32_t opaque(uint32_t colour) { return (colour & kRgbMask) | kOpaqueAlpha; }
float to_uv(float coordinate) { return static_cast<float>((static_cast<double>(coordinate) + 1.0F) * kHalf); }
float from_uv(float uv)
{
    const double value = uv;
    return static_cast<float>(value + value - 1.0F);
}

using Triangle = std::array<ProjectedVertex, 3>;

// A triangle copied: positions, texture coordinates, then the colours made opaque.
void copy_triangle(std::span<ProjectedVertex> into, const Triangle& from)
{
    for (int k = 0; k < 3; ++k) {
        core::at(into, k).position = core::at(from, k).position;
    }
    for (int k = 0; k < 3; ++k) {
        core::at(into, k).uv = core::at(from, k).uv;
    }
    for (int k = 0; k < 3; ++k) {
        core::at(into, k).argb = opaque(core::at(from, k).argb);
    }
}

} // namespace

// 0x004C7610
ProjectionBatch* ProjectionBatch::make_new()
{
    new (&material_) MaterialRef;
    return this;
}

// 0x004C73D0
void ProjectionBatch::teardown() { material_.~MaterialRef(); }

// 0x004C73E0
ProjectionBatch* get_projection_batch(TextureImage* texture, uint32_t blend_name)
{
    if (batches_drawn()) { // (not original: the batches a blended frame kept, emptied now as the original's draw did)
        batches_drawn() = false;
        batch_count() = 0;
    }
    const uint32_t count = batch_count();
    for (uint32_t i = 0; i < count; ++i) {
        if (core::at(get_batches(), i).texture() == texture) {
            return &core::at(get_batches(), i);
        }
    }
    if (count >= kBatchLimit) {
        debug::printf("hmmm\n");
        return nullptr;
    }
    ProjectionBatch* batch = &core::at(get_batches(), count);
    MaterialRef* material = &batch->material();
    core::at(material->pass_flags(), 0) = kProjectionPassFlags; // (the pass's flags)
    const int random_a = get_rand();
    const int random_b = get_rand();
    material->set_checksum(random_a * random_b);                   // a random checksum
    material->set_pass_count(1);                                   // one pass
    core::at(material->textures(), 0) = texture;
    material->set_two_sided(1);
    material->set_depth_bias(4);
    core::at(material->blend_modes(), 0) = blend_mode_from_name(blend_name);
    for (int k = 0; k < 3; ++k) {
        core::at(core::at(material->pass_color(), 0), k) = kNeutralPassColour; // its colour
    }
    core::at(material->address_modes(), 0) = kProjectionAddressModes;
    core::at(material->mip_lod_bias(), 0) = 0;
    material->set_alpha_ref(1);
    material_pixel_shader(material, &batch->pixel_shader());
    batch->set_texture(texture);
    batch->set_triangle_count(0);
    ++batch_count();
    return batch;
}

// 0x004C7520
void draw_projection_batches()
{
    // Not original - [Graphics] max_fps (batches_drawn): a tick's batches drawn by its frame's first viewport (the
    // others draw none, as the original's emptied them) and again by each render-only frame's; a tick's frame that
    // finds them drawn before - nothing filled since - empties them first, as the original's last draw had.
    const frame_blend::Frame& blend = frame_blend::frame();
    static int drawn_frame = 0; // (the frame that drew them)
    if (blend.on) {
        const int frame = renderer().frames_rendered();
        if (batches_drawn() && drawn_frame == frame) {
            return;
        }
        if (batches_drawn() && !blend.extra) {
            batch_count() = 0;
        }
        batches_drawn() = true;
        drawn_frame = frame;
    } else {
        batches_drawn() = false;
    }
    set_vertex_format(kFvfXyz | kFvfDiffuse | kFvfTex1);
    gpu().set_sampler_state(0, GpuSamplerState::kBorderColour, 0);
    uint32_t min_filter = 0;
    gpu().get_sampler_state(0, GpuSamplerState::kMinFilter, &min_filter);
    gpu().set_sampler_state(0, GpuSamplerState::kMinFilter, gpu_value::kFilterLinear);
    for (uint32_t i = 0; i < batch_count(); ++i) {
        ProjectionBatch* batch = &core::at(get_batches(), i);
        batch->material().hand_in(); // (the material's set-up)
        set_pixel_shader(batch->pixel_shader(), &batch->material());
        gpu().draw_from_memory(GpuPrimitive::kTriangleList, batch->triangle_count(), batch->vertices().data(),
                               sizeof(ProjectedVertex));
        renderer().count_draw(batch->triangle_count()); // the frame's draw calls and triangles
    }
    gpu().set_sampler_state(0, GpuSamplerState::kMinFilter, min_filter);
    if (!blend.on) {
        batch_count() = 0;
    }
}

namespace {

// A strip triangle's three vertex indices.
struct StripCorners {
    uint32_t ia;
    uint32_t ib;
    uint32_t ic;
};

// One strip triangle of a mesh projected onto: in front of the projection and inside its square, into the
// texture's batch (taken the first time) - split finer first with a fineness, the pieces inside kept. True when
// a full batch ends the projection (the buffers left locked).
bool project_triangle(PcTextureProjection* projector, ProjectionBatch*& batch, MeshRef* mesh,
                      const gpu::VertexView& mesh_vertices, StripCorners corners)
{
    const uint32_t ia = corners.ia;
    const uint32_t ib = corners.ib;
    const uint32_t ic = corners.ic;
    const std::array<float, 3> a0 = mesh_vertices.float3(ia);
    const std::array<float, 3> a1 = mesh_vertices.float3(ib);
    const std::array<float, 3> a2 = mesh_vertices.float3(ic);
    std::array<float, 3> t0{};
    std::array<float, 3> t1{};
    std::array<float, 3> t2{};
    transform_coord(t0.data(), a0.data(), &projector->projection());
    transform_coord(t1.data(), a1.data(), &projector->projection());
    transform_coord(t2.data(), a2.data(), &projector->projection());
    if (core::at(t0, 2) < -1.0F && core::at(t1, 2) < -1.0F && core::at(t2, 2) < -1.0F) { // (wholly behind)
        return false;
    }
    if (!triangle_overlaps_screen(core::at(t0, 0), core::at(t0, 1), core::at(t1, 0), core::at(t1, 1), core::at(t2, 0),
                                  core::at(t2, 1))) {
        return false;
    }
    if (!batch) { // (null when all ten are taken: the original wrote near null, and so do we)
        batch = get_projection_batch(image_of(projector->bitmap()), projector->blend_mode());
    }
    // the triangle written at the batch's next slot (the pieces' scratch: the first piece kept goes there)
    uint32_t count = batch->triangle_count();
    // (a batch left full by the last projection: the original wrote the triangle past its vertices)
    if ((3 * count) + 2 >= kBatchVertices) {
        return true; // (the buffers left locked, as for a batch filled by this one)
    }
    ProjectedVertex& v0 = core::at(batch->vertices(), 3 * count);
    ProjectedVertex& v1 = core::at(batch->vertices(), (3 * count) + 1);
    ProjectedVertex& v2 = core::at(batch->vertices(), (3 * count) + 2);
    v0.position = a0;
    v1.position = a1;
    v2.position = a2;
    v0.uv = {to_uv(core::at(t0, 0)), to_uv(core::at(t0, 1))};
    v1.uv = {to_uv(core::at(t1, 0)), to_uv(core::at(t1, 1))};
    v2.uv = {to_uv(core::at(t2, 0)), to_uv(core::at(t2, 1))};
    const uint32_t colour_offset = mesh->color_offset();
    v0.argb = opaque(mesh_vertices.word(ia, colour_offset));
    v1.argb = opaque(mesh_vertices.word(ib, colour_offset));
    v2.argb = opaque(mesh_vertices.word(ic, colour_offset));
    // (the original: a 0x2000-byte buffer - NOT ORIGINAL: split_pushed_triangle keeps within it)
    std::vector<uint8_t> pieces;
    MeshRef* format = nullptr;
    if (projector->fineness() != 0U) {
        // how fine to split it: the cross product of its edges, squared, over 16 times the fineness
        const auto& p0 = v0.position;
        const auto& p1 = v1.position;
        const auto& p2 = v2.position;
        const double e1z = static_cast<double>(core::at(p1, 2)) - core::at(p0, 2);
        const double e1y = static_cast<double>(core::at(p1, 1)) - core::at(p0, 1);
        const double e1x = static_cast<double>(core::at(p1, 0)) - core::at(p0, 0);
        auto e2z = static_cast<float>(static_cast<double>(core::at(p2, 2)) - core::at(p0, 2));
        auto e2y = static_cast<float>(static_cast<double>(core::at(p2, 1)) - core::at(p0, 1));
        const double e2x = static_cast<double>(core::at(p2, 0)) - core::at(p0, 0);
        auto cz = static_cast<float>((e2y * e1x) - (e2x * e1y));
        auto cy = static_cast<float>((e2x * e1z) - (e2z * e1x));
        const double cx = (e2z * e1y) - (e2y * e1z);
        const double total = (static_cast<double>(cy) * cy) + (static_cast<double>(cz) * cz) + (cx * cx);
        effects_state().set_split_area_limit(
            static_cast<float>(total / (static_cast<double>(projector->fineness()) * kFinenessScale)));
        effects_state().vertex_stack() = VertexStack{}; // (emptied)
        effects_state().vertex_stack().set_vertex_size(sizeof(ProjectedVertex));
        push_vertex(v0);
        push_vertex(v1);
        push_vertex(v2);
        pieces.reserve(kSplitBufferBytes);
        void* memory = memory::alloc(sizeof(MeshRef));
        format = memory ? memory::construct_in<MeshRef>(memory) : nullptr;
        format->set_color_offset(offsetof(ProjectedVertex, argb)); // (no check: as the original)
        format->set_uv_offset(offsetof(ProjectedVertex, uv));
        split_pushed_triangle(pieces, format, kMostProjectedPieces);
    }
    // the pieces inside the projection's square, each into the batch's next triangle
    bool full = false;
    auto place = [&](const Triangle& piece) {
        if (!triangle_overlaps_screen(
                from_uv(core::at(core::at(piece, 0).uv, 0)), from_uv(core::at(core::at(piece, 0).uv, 1)),
                from_uv(core::at(core::at(piece, 1).uv, 0)), from_uv(core::at(core::at(piece, 1).uv, 1)),
                from_uv(core::at(core::at(piece, 2).uv, 0)), from_uv(core::at(core::at(piece, 2).uv, 1)))) {
            return;
        }
        copy_triangle(std::span<ProjectedVertex>(batch->vertices()).subspan(3 * static_cast<size_t>(count), 3), piece);
        ++count;
        full = (3 * count) + 2 >= kBatchVertices;
    };
    if (projector->fineness() != 0U) {
        // the pieces (made by the splitter as bytes, a projected vertex each)
        const auto made_count = pieces.size() / sizeof(ProjectedVertex);
        const gpu::VertexView made(pieces.data(), sizeof(ProjectedVertex), made_count);
        for (size_t first = 0; first + 2 < made_count && !full; first += 3) {
            place({{made.value<ProjectedVertex>(first, 0), made.value<ProjectedVertex>(first + 1, 0),
                    made.value<ProjectedVertex>(first + 2, 0)}});
        }
    } else {
        place({{v0, v1, v2}});
    }
    batch->set_triangle_count(count);
    if (!full) {
        batch->set_blend_name(projector->blend_mode());
    }
    if (projector->fineness() != 0U) {
        if (format) {
            format->~MeshRef(); // (its destructor body)
            memory::Hub::dealloc(format);
        }
    }
    if (full) {
        return true; // (the buffers left locked, as the original)
    }
    return false;
}

} // namespace

// 0x004C7620
void PcTextureProjection::plat_project(void** sectors, void** /*collision*/)
{
    if (!bitmap()) {
        // NOT ORIGINAL (round SPLATGUARD) - its picture wasn't loaded (configure_from_data logged it): the original reads
        // the null picture's +8 at the first triangle kept and crashes; ours projects nothing.
        return;
    }
    ProjectionBatch* batch = nullptr;
    for (void* const sector : core::null_terminated(sectors)) {
        auto* geom = static_cast<PcGeom*>(static_cast<PcSector*>(sector)->geom_handle()); // (the sector's geom)
        if (!geom) {
            continue;
        }
        for (MeshRef* const mesh : geom->mesh_run()) {
            if ((mesh->flags() & 2) != 0U) {
                continue;
            }
            uint8_t* vertices = nullptr;
            mesh->vertex_store(0)->get_lock(0, 0, &vertices, kLockDiscard);
            const gpu::VertexView mesh_vertices(vertices, mesh->stride(), mesh->vertex_count());
            uint16_t* locked_indices = nullptr;
            mesh->index_store(0)->get_lock(0, 0, &locked_indices, kLockDiscard);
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
                if (project_triangle(this, batch, mesh, mesh_vertices, {.ia = ia, .ib = ib, .ic = ic})) {
                    return;
                }
            }
            mesh->index_store(0)->get_unlock(); // (unlocked)
            mesh->vertex_store(0)->get_unlock();
        }
    }
}

} // namespace render

namespace render {

// 0x00640D30 (a static initialiser): the ten projection batches (their materials).
void construct_projection_batches()
{
    for (ProjectionBatch& batch : projection_batches()) {
        batch.make_new();
    }
}

} // namespace render
