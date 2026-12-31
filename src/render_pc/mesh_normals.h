#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "engine/gfx/smoothing_groups.h"
#include "engine/gfx/shade_normals.h"

// NOT ORIGINAL - (round RAMP1) the shading normals of scene meshes that have none (engine/gfx/shade_normals.h, docs/
// design/vulkan.md "Curves shaded by their curve"): made as a scene loads, kept beside each mesh as a stream of its own
// - three floats a vertex, vertex for vertex - never in its vertex format (the original's fixed-function light, the
// Direct3D 9 renderer and every reader of a vertex's layout see the mesh as the file has it, but for vertices repeated
// after its own where a hard edge's two sides shared them). Read by the draws lit per pixel (Gpu::CelSource::normals),
// by everything a ray hits (rt::Geometry::normal_stream) and by the processor's readers (normals_of).
//
// Which meshes take them: a vertex format of a position, an optional colour and texture coordinate pairs - no normal -,
// not skinned, no per-vertex colour animation, no bone-scaled positions, not dynamic, not water (its waves are its
// normals). Every other mesh with a readable position is a neighbour only: its faces count where a curve runs on into
// it, its own normals stay its shading.
// [debug] rt_smooth_normals=0 loads and shades exactly as before (the before / after switch; the level loaded again).
namespace scene_format {
struct MeshBody;
} // namespace scene_format

namespace render {

struct MaterialRef;
struct IndexBufferData;
struct GpuVertexBuffer;

namespace mesh_normals {

[[nodiscard]] bool on();

// One mesh between its body being read and its buffers being made.
struct Pending {
    bool known = false;                  // analysed (else the mesh is no part of the scene's pass)
    shade_normals::MeshShape shape;
    std::vector<uint16_t> file_strip;    // the first level of detail's strip as the file had it, when vertices were repeated
    uint32_t file_vertices = 0;
};

// read_mesh, before the other geometry passes: the body's groups found and - a mesh that takes normals - its vertices
// repeated where two groups share one (the body's vertices and every level's strip written again; `made` gets each
// copy's source). Pending::file_strip is what mesh_source::remember_original keeps.
[[nodiscard]] Pending begin(scene_format::MeshBody* body, uint32_t fvf, const MaterialRef* material, bool dynamic,
                            std::vector<smoothing::VertexSource>* made);
// read_mesh, once the mesh's buffers are made: the mesh handed to the scene's pass. `made`: every vertex after the
// file's own (the copies first) with its sources; `whole`: the list covers them all (else the mesh takes no normals -
// the later passes made vertices nobody can place).
void end(Pending pending, const IndexBufferData* drawn, uint32_t vertex_count, std::span<const smoothing::VertexSource> made,
         bool whole);

// The scene's loader: a new sector begins (the meshes of a scene with a hierarchy join only within their sector); the
// scene is read whole - the normals made for the meshes handed over since the last call (logged: one line).
void next_sector();
void finish_scene(bool hierarchy);
void log_totals(const char* scene);

// A mesh's normals by its first level of detail's index buffer: empty - it has none of ours. Shared by the copies that
// share its buffers, copied with those that copy them, forgotten when the buffer is destroyed.
[[nodiscard]] std::span<const shade_normals::Vec3> normals_of(const IndexBufferData* drawn);
// ... as a vertex buffer of the Gpu's (made the first time it is asked for; null: none, or the Gpu takes none).
[[nodiscard]] GpuVertexBuffer* stream_of(const IndexBufferData* drawn);
void copy(const IndexBufferData* from, const IndexBufferData* to);
void forget(const IndexBufferData* drawn);
// The device is being reset: the streams released (made again when next asked for).
void release_streams();

} // namespace mesh_normals
} // namespace render
