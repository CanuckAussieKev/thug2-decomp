#pragma once

#include <array>
#include <cstdint>
#include <vector>
#include <volk.h>

#include "engine/gfx/gpu.h"
#include "engine/gfx/rt_cel.h"
#include "engine/gfx/rt_scene.h"
#include "gpu_vulkan/ff_key.h"
#include "gpu_vulkan/ff_uniforms.h"
#include "gpu_vulkan/vulkan_formats.h"

// NOT ORIGINAL - cel shading's side in the Vulkan Gpu (engine/gfx/rt_cel.h; docs/design/vulkan.md "Cel shading"):
//   - which draws are banded and how (cel_draw: the surface bits of ff_key.h - kSurfaceCel and its stream, shadow and
//     hull) and what their shaders read (fill_cel_uniforms: CelUniforms; the frame's scene for the ray queries);
//   - the world's draws' second vertex stream (render_pc names it per mesh: Gpu::CelSource);
//   - the world's outlines: a pass over each viewport after the upscaler (rt::ViewOrder::kCel, world_drawn): lines
//     where the linear depth bends or steps (the toon filter's measure - vulkan_style.h - one depth pixel apart x
//     rt_cel_outline_width, faded out with the distance), the ink the pixel's own colour darkened (rt::cel_ink);
//   - which of the other effects step aside: the ambient occlusion and the bounce while the mode is on, the ray-traced
//     shadows' pass while the draws trace their own.
// The caller holds the backend's lock throughout.
namespace render::vulkan {

struct Backend;
struct Buffer;
struct DrawCall;

// A draw's cel shading: its surface bits (0: none - the mode off, or a draw it leaves).
struct CelDraw {
    uint8_t flags = 0;
    bool hull = false;        // an outline hull drawn after it (kSurfaceLit draws that don't blend)
};
[[nodiscard]] CelDraw cel_draw(Backend& state, const GpuStateBlock& block, const ShaderKey& key, const DrawCall& call);
// The draw's CelUniforms (its view's camera; the scene's sun).
void fill_cel_uniforms(const Backend& state, const GpuStateBlock& block, CelUniforms* uniforms);
// The draw's camera space to the world (its view's inverse: rows, w the offset - CelUniforms::eye_to_world; round SKIN2:
// SurfaceUniforms::eye_to_world too). Zero where the view can't be inverted.
void fill_eye_to_world(const GpuStateBlock& block, std::array<Float4, 3>* rows);
// The stream's buffer and offset to bind (the current version's).
[[nodiscard]] VkBuffer cel_stream_buffer(Backend& state, Buffer* stream);
// The frame's top-level acceleration structure (the scene's builder sets it each frame; VK_NULL_HANDLE: none).
void cel_set_scene_locked(VkAccelerationStructureKHR tlas);
[[nodiscard]] VkAccelerationStructureKHR cel_scene();
// render_pc's Gpu::CelSource (vulkan_gpu.cpp): the stream for the draws from `vertices` at `offset`.
void set_cel_source_locked(Backend& state, const Gpu::CelSource& source);
// A buffer being destroyed (vulkan_gpu.cpp destroy_buffer - its last reference released - and every buffer at the
// device's end: null): the source no longer names it. The source is the next draws' state, named by pointer: it must
// never outlive a buffer it names (a level's meshes freed at its unload while the source still named one, the next
// level's first draw read the freed buffer's versions - Barcelona's crash, 2026-11-17).
void cel_forget_buffer_locked(const Buffer* buffer);
// (round SUBPIX) A texture being destroyed (vulkan_gpu.cpp destroy_texture): the source no longer names it as its emission
// map.
void cel_forget_texture_locked(const Texture* texture);
// Whether the source names a buffer now (the check's).
[[nodiscard]] bool cel_source_named();
// (round V - vulkan_surface_light.h) The source named now, kept with a draw kept for the view's shading and named again
// while it is drawn.
struct CelSourceNamed {
    Buffer* vertices = nullptr;
    VkDeviceSize offset = 0;
    Buffer* stream = nullptr;
    Texture* emission = nullptr; // (round SUBPIX)
    Buffer* normals = nullptr;   // (round RAMP1)
};
[[nodiscard]] CelSourceNamed cel_source_now();
void cel_source_put(const CelSourceNamed& source);
// (added by the snow - vulkan_snow.h: the snow replaces the surface's colour, the relit tint in it too) The relit world's
// stream for this draw: the named source's when the draw's vertices are its buffer at its offset and the frame's world is
// relit; null otherwise (render_pc names the source while cel shading or the snow is on).
[[nodiscard]] Buffer* relit_stream_of(Backend& state, const DrawCall& call);
// (round RAMP1) The shading normals named for this draw's vertices (Gpu::CelSource::normals - a mesh without normals in
// its vertex format: render_pc/mesh_normals.h), relit or not; null: none.
[[nodiscard]] Buffer* normal_stream_of(const DrawCall& call);
// (round SUBPIX) The emission map named with that stream (Gpu::CelSource::emission - rt_emission_map.h); null: none.
[[nodiscard]] Texture* relit_emission_of(Backend& state, const DrawCall& call);
// (lighting round A) The relit light store a draw reads its colour from (rt_cel.h kCelColourWord - VertexKey::surface's
// kVertexRelitColour): the relit world's stream for its vertices, for an unlit 3D draw with vertex colours on a device
// with the attribute's location; null: the draw keeps its vertex colour.
[[nodiscard]] Buffer* relit_colour_stream(Backend& state, const DrawCall& call, const VertexKey& vertex);

// Whether the mode is on (the effects that step aside ask).
[[nodiscard]] bool cel_on();
// Whether the draws trace the sun's shadows themselves now (the relit world's stream, ray tracing, a scene, a sun): the
// ray-traced shadows' pass then skips.
[[nodiscard]] bool cel_owns_shadows(const Backend& state);

// The world's outlines' pass for a view (the listener's work; also the check's). False: nothing recorded.
bool record_cel_outline_pass(Backend& state, const rt::ViewDrawn& view);

// What the draws were given since the device was made (the log; the check).
struct CelCounts {
    uint64_t world_stream = 0; // the relit world's draws with the stream
    uint64_t world_bake = 0;   // the world's draws banding their vertex colour
    uint64_t lit = 0;          // draws lit by lights
    uint64_t shadowed = 0;     // ... of all of them, those that trace the sun's visibility
    uint64_t hulls = 0;
    uint64_t outline_passes = 0;
    double outline_milliseconds = 0.0; // the outlines' pass on the device, the last measured
};
[[nodiscard]] CelCounts cel_counts();
void count_cel_draw(uint8_t flags, bool hull);

// The pass's objects released (the device's shutdown).
void release_cel(Backend& state);

} // namespace render::vulkan
