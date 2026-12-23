#pragma once

#include <cstddef>
#include <cstdint>
#include <array>
#include <span>

#include "base/core/checked_index.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/gfx/mesh_records.h"
#include "render_pc/vertex_buffers.h"
#include <gsl/pointers>

namespace scene_format {
class MemoryStream;
class FileStream;
} // namespace scene_format

// A scene mesh (Nx engine, PC): what its vertex and index buffers hold and the operations on it that live here -
// moving and turning it in place, copying it, making it a billboard. Most of its code (drawing, the buffers
// themselves) is elsewhere and not rewritten yet.
namespace render {

struct VertexArena; // (pc_scene.h)
struct Singleton;   // (geom.h)
struct SceneRef;    // (mesh_list.h)


// A scene mesh: its record (engine/gfx/mesh_records.h) and what it does.
struct MeshRef : MeshData {
    // 0x004D4BE0: construct - no buffers, one vertex buffer to come, shown (0x40) in every viewport, no bone,
    // primitive type 5.
    MeshRef();
    // 0x004D69E0: the destructor's body - off the billboards (0x10), its transform freed, and unless it shares
    // another mesh's buffers (1) its index and vertex buffers destroyed (the device's stream let go of if it is one),
    // its per-vertex data and billboard freed; its positions and triangles freed; all of it cleared.
    ~MeshRef();
    MeshRef(const MeshRef&) = delete;
    MeshRef& operator=(const MeshRef&) = delete;
    // 0x004D4CA0: each vertex's colour from the material's colour animations (its per-vertex byte: 1-based; 0 none),
    // written into the current vertex buffer, unlocked after. Unlock's result (0 without per-vertex bytes).
    long apply_vertex_colors();
    // 0x004D4D30: its position (its transform's last row; 0, 0, 0, 1 without one).
    void fetch_place(maths::Vec4* out) const;
    // 0x004D57D0: its first strip's long runs of degenerate triangles (more than 5) cut to the four or five a join
    // needs, and the strip written to the card.
    void clean_strip();
    // 0x004D5900: the bounding sphere (the two stack arguments after are unused).
    void change_bound_sphere(std::span<const float, 3> centre, float radius);
    // 0x004D5C30: its first vertex buffer made (a share of `arena`'s, whose size grows by it, 32-byte aligned) and
    // filled with `bytes` of `vertices`.
    void create_vertex_buffer(const void* vertices, uint32_t bytes, VertexArena* arena);
    // 0x004D4D70 / 0x004D4E50 / 0x004D5020: its vertices (per_vertex_data_) skinned on the CPU with one, two or three
    // bones each (the bone matrices 0x007825B0) into `out` (a stride apart): position, normal, colour, texture sets.
    void skin_one_bone(uint8_t* out);
    void skin_two_bones(uint8_t* out);
    void skin_three_bones(uint8_t* out);
    // NOT ORIGINAL - path tracing, stage 3 (engine/gfx/rt_poses.h): its vertices skinned as a draw skins them, with
    // `palette` (the drawing instance's bones), into `out` (vertex_count x stride bytes); false: nothing written (not
    // skinned on the processor, `out` too small, a vertex's bone past the palette). (round CPU) Kept for `owner` (the
    // drawing instance): render() for it this frame with the same bones copies them instead of skinning again.
    [[nodiscard]] bool skin_for_rays(const void* owner, std::span<const maths::Mat4> palette, std::span<uint8_t> out) const;
    // NOT ORIGINAL - (round CPU) the frame's skinned meshes (each for its instance, with its bones) skinned before the
    // record, spread over the worker threads (base/core/parallel_for.h): skin_for_rays and render() then copy them.
    struct SkinAhead {
        const MeshRef* mesh = nullptr;
        const void* owner = nullptr;
        std::span<const maths::Mat4> palette;
    };
    static void skin_ahead(std::span<const SkinAhead> meshes);
    // 0x004D5290: drawn - unless drawing is off (0x007D1EC0) or it is past the clip distance: distance fog, its bone's
    // matrix (+0x98), its colours, vertex format and material (shaders, or pass by pass), skinned once a frame per
    // instance, its next vertex buffer, its level of detail by distance (+0x48), counted (0x00786EBC / C0).
    void render();
    // 0x004D5CC0 / 0x004D6100: loaded from a scene in memory / read from a file (scene_format.h): its eight index
    // buffers, its vertex buffers (their positions moved by the skin scaling where flagged), vertex formats, the
    // offsets in a vertex, per-vertex colour bytes (dynamic, no arena share), levels of detail, its material from
    // `scene` and its pixel shader; the first vertex buffer made (or, without a format, unpacked for skinning).
    // `dynamic` (the file's only): its buffers dynamic. False (nothing made, the stream failed) if the record is
    // damaged.
    bool read_from_ram_block(scene_format::MemoryStream& in, uint32_t material_checksum, SceneRef* scene,
                             VertexArena* arena);
    bool ingest_from_file(scene_format::FileStream& in, uint32_t material_checksum, SceneRef* scene, VertexArena* arena,
                          bool dynamic);
    // 0x004D5940: the packed skinned vertices unpacked into per_vertex_data_ (normals and weights in 11/11/10 bits,
    // bones / 3), the bones a vertex counted, its format, stride and a vertex buffer without a copy made for them.
    void set_up_skinning(const uint8_t* packed, uint32_t bytes, VertexArena* arena);
    // 0x004D6530: its collision data made once: the positions from its first vertex buffer, the non-degenerate
    // triangles of its first strip.
    void build_collision();
    // 0x004D3FC0 / 0x004D3FD0: a vertex buffer (0-2).
    VertexBuffer* fetch_vertex_store(int index);
    void set_vertex_buffer(int index, VertexBuffer* vb);
    // 0x004D3E50: its first vertex buffer moved into the arena (a share at the next free offset, 32-byte aligned;
    // the arena's buffer gains a reference) unless it has a buffer of its own already.
    void move_into_arena(VertexArena* arena);
    // 0x004D3D10: its pixel shader set with the material's pass colours (0x00786ECC, 16 bytes a pass) times its own
    // colour (+0x80, doubled) - or the instance's (0x00786F20, /128) while one is on (0x00786F1C) - for the passes
    // without the top bit of their flags; the constants put back after.
    void set_pixel_shader_colored();
    // 0x004D6D40: `count` more vertex buffers, copies of the first (which is unlocked after).
    void add_vertex_buffers(int count);
    // 0x004D6E00: move it so its transform's position is `position` (vertices, positions and sphere moved by the
    // difference).
    void move_to(const maths::Vec4* position);
    // 0x004D6FB0 (Ghidra starts it at 0x004D6FBA): turn the vertices `turns` quarter turns about the transform's
    // position (about y; 1-3 only) - and the sphere's centre once per vertex buffer.
    void turn_y(int turns);
    // NOT ORIGINAL - (round REMASTER3: a light file's copied fittings, render_pc/light_fixtures.h) its vertices (and their
    // normals), positions and sphere turned about the up axis through `pivot` by `radians` (from +z toward +x), then
    // moved by `move` - any angle, where turn_y takes quarter turns. Its transform is left as it is.
    void place_by(const std::array<float, 3>& pivot, float radians, const std::array<float, 3>& move);
    // 0x004D71F0: a copy - sharing the buffers (flag 1) or with copies of them. Returns the copy.
    MeshRef* replicate(bool share);
    // 0x004D7580: make it a billboard of `type` (1: facing the camera; 2: about `axis`, or as 1 when the axis is
    // nearly vertical) about `pivot`: its quad's vertices turned into the billboard's own axes.
    void make_billboard(int type, const maths::Vec4* pivot, const maths::Vec4* axis);
private:
    // (Part of 0x004D5290, render: the level of detail drawn - the first whose distance the mesh is nearer than, or
    // the last one there is.)
    int lod_level();

public:
    // NOT ORIGINAL - its buffers as the backend's own (the record holds them as records, mesh_records.h; every one is a
    // VertexBuffer / IdxStore).
    [[nodiscard]] VertexBuffer* vertex_store(size_t index) const
    {
        return static_cast<VertexBuffer*>(core::at(vertex_buffers(), index));
    }
    [[nodiscard]] IdxStore* index_store(size_t level) const
    {
        return static_cast<IdxStore*>(core::at(index_buffers(), level));
    }
    [[nodiscard]] VertexBuffer* extra_store(size_t index) const
    {
        return static_cast<VertexBuffer*>(core::at(extra_buffers_, index));
    }
};

// 0x004D5760: a new vertex buffer (from the C runtime's heap; null if none).
gsl::owner<VertexBuffer*> new_vertex_buffer(uint32_t bytes, uint32_t usage, uint32_t flags);
// 0x004D67F0 / 0x004D68C0: before / after a device reset - every vertex buffer's, scene arena's and index buffer's
// card buffer let go of (the vertex buffers keep the old pointers, to find the shares by), then made again and
// filled from the copies (the shares moved to their arena's new buffer).
void release_buffers();
void recreate_buffers();

} // namespace render
