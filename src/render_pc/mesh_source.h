#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "engine/gfx/smoothing_groups.h"

// NOT ORIGINAL - what a scene mesh was in its file, kept beside it when the load's passes made vertices or a strip of
// their own (render_pc/mesh_normals.h repeats a vertex at a hard edge, texture_placing.h copies one whose texture is
// placed anew, water_geometry.h splits the water into a grid) - before its buffers are made, so whatever draws it or
// traces it sees the same mesh. The file's own vertices always stay first. By the mesh's first level of detail's index
// buffer: shared by the copies that share its buffers, copied with those that copy them, forgotten when it is destroyed.
namespace scene_format {
struct MeshBody;
} // namespace scene_format

namespace render {

struct IndexBufferData;

namespace mesh_source {

// The vertex layout a format and the body's offsets describe (a position, an optional normal and colour, texture
// coordinate pairs - in that order, nothing else), or false.
[[nodiscard]] bool layout_of(uint32_t fvf, const scene_format::MeshBody& body, smoothing::VertexLayout* out);

// The mesh's strip as the file has it, when it was made again: what the baked sun's samples read (rt_record), so the
// level's sun and the bake's agreement are found on the original surfaces. Empty: the mesh draws the file's.
void remember_original(const IndexBufferData* drawn, std::vector<uint16_t> original);
[[nodiscard]] std::span<const uint16_t> original_strip(const IndexBufferData* drawn);
void copy_original(const IndexBufferData* from, const IndexBufferData* to);
void forget_original(const IndexBufferData* drawn);

// The sources of the vertices texture_placing copied (the last `sources.size()` of the mesh's `vertex_count`), kept with
// its original strip: what the relit light's analysis takes their light from (rt_light_world.cpp, rt_relit.h
// RelitMesh::sources). Empty: none.
void remember_sources(const IndexBufferData* drawn, uint32_t vertex_count, std::vector<smoothing::VertexSource> sources);
[[nodiscard]] std::span<const smoothing::VertexSource> sources_of(const IndexBufferData* drawn);

// (round LV - the relit data whatever the geometry settings) How many of a mesh's vertices are the file's own (the
// first) and, for each vertex after them, the earlier vertices it was made from - every made vertex, or none. What lets a
// level's relit data made with other settings be used: the file's vertices are the same, the made ones take their
// sources' (rt_light_world.cpp).
struct MadeVertices {
    uint32_t original = 0; // the file's own vertices (0: the mesh is the file's)
    std::span<const smoothing::VertexSource> made;
};
void remember_made(const IndexBufferData* drawn, uint32_t original, std::vector<smoothing::VertexSource> made);
[[nodiscard]] MadeVertices made_of(const IndexBufferData* drawn);

} // namespace mesh_source
} // namespace render
