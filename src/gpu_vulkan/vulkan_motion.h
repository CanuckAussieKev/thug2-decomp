#pragma once

#include <array>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <volk.h>

#include "engine/gfx/gpu.h"
#include "engine/gfx/rt_scene.h"
#include "gpu_vulkan/ff_uniforms.h"
#include "gpu_vulkan/vulkan_memory.h"
#include "gpu_vulkan/vulkan_objects.h"

// NOT ORIGINAL - motion vectors for the upscaler (vulkan_upscale.h; docs/design/vulkan.md "Upscaling"). While a view is
// drawn for upscaling (rt::view_begins - the upscaler's listener - until its world_drawn), every pass on the view's
// colour target gets a second colour attachment (kMotionFormat, the target's size), and every draw of a 3D position
// (not pre-transformed) gets the fixed-function emulation's motion bit (ff_key.h VertexKey::motion): its vertex shader
// hands on where the point is this frame (the jitter taken out) and where it was the frame before, its fragment shader
// writes the difference in 0 - 1 of the viewport. The frame before's position of a vertex is
//   previous position x previous world x previous view x previous projection (unjittered),
// with each part found so:
//   - the position: the vertices the draw's key was drawn with the frame before (round BODYMOTION: kept as its world is
//     - a mesh skinned into the same buffer each frame, its memory a new version at each discard, moves as any other;
//     before, only a mesh with several buffers taking turns did, and the game's skinned meshes have one: every body's
//     bending was no motion), else this frame's (they didn't change);
//   - the world: the transform the draw's key (Gpu::MotionSource::key: the mesh and the instance) had the frame before;
//     key 0 or a key not drawn then: this frame's (the level's meshes don't move);
//   - the view: the view's camera the frame before when the draw's view is this frame's camera; its rotation alone when
//     the draw's view is the camera's rotation (the sky, drawn from the origin); else the draw's own (no motion);
//   - the projection: the camera's the frame before for the camera's own; else the draw's (the sky's), unjittered.
// The attachment's channels: x, y the move to where the pixel was (0 - 1 of the viewport: x right, y down), z how much
// the pixel is a blended draw's (particles, glows: the largest alpha a blended draw left there - the upscaler's
// reactive mask; round RG: a blended draw that writes depth is the surface - its motion, no share), w unused. It is
// cleared to x = kNoMotion: a pixel no opaque draw covered gets the camera's motion from its depth afterwards (the
// upscaler's preparation pass).
namespace render::vulkan {

struct Backend;
struct DrawCall;

inline constexpr float kNoMotion = 1000.0F; // (the attachment's clear: no draw wrote the pixel's motion)

// The draws' source of vertices and identity (Gpu::set_motion_source).
struct MotionSourceState {
    uint64_t key = 0;
};

// (round BODYMOTION) The vertices a key was drawn with: the buffer (named, never read through after its release) and its
// version's memory then.
struct MotionVertices {
    const Buffer* owner = nullptr;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    uint32_t stride = 0;
};

// A camera: its view and its projection without the jitter (Direct3D's row-vector matrices).
struct MotionCamera {
    bool known = false;
    Float4x4 view{};
    Float4x4 projection{};
};

struct MotionVectors {
    bool active = false;        // a view is being drawn with motion (for upscaling, the motion blur, our denoiser)
    // (round DENOISE2) a temporal resolve - the upscaler - draws the view: what jitters a frame's samples (a blended
    // surface's stochastic coverage, since round RR2 the comparison switch's rule alone - rt_coverage.h) only then; the
    // motion alone (the denoiser's, the blur's) is no resolve
    bool resolve = false;
    Surface* target = nullptr;  // its colour and depth targets
    Surface* depth = nullptr;
    Image image;                // the attachment (the target's size)
    bool fresh = false;         // cleared when the view's first pass opens
    Float4 jitter{};            // this frame's jitter in Direct3D's clip space (x, y)
    std::array<float, 2> output_scale{1.0F, 1.0F}; // pre-transformed positions: the output's size over the drawn's
    MotionCamera now;           // the view's camera this frame and the frame before
    MotionCamera before;
    uint64_t frame = 0;         // the backend frame `now` is from
    std::unordered_map<uint64_t, Float4x4> worlds_now; // the keys' world transforms this frame / the frame before
    std::unordered_map<uint64_t, Float4x4> worlds_before;
    std::unordered_map<uint64_t, MotionVertices> vertices_now; // ... and the vertices (round BODYMOTION)
    std::unordered_map<uint64_t, MotionVertices> vertices_before;
    MotionSourceState source;
    uint64_t draws = 0;         // draws given motion (the log's)
};

// Whether a pass opened on `colour` now takes the motion attachment (a view drawn for upscaling, its target, one sample).
[[nodiscard]] bool motion_wanted(const Backend& state, const Surface* colour, const Image* colour_image);
// The motion uniforms of a draw (VertexUniforms::previous_clip, motion_jitter), its world noted under its key.
void fill_motion_uniforms(Backend& state, const GpuStateBlock& block, VertexUniforms* uniforms);
// A pre-transformed draw's pixel uniform while a scaled view is drawn: its positions are the output's pixels, put into
// the drawn part.
void scale_pre_transformed(const Backend& state, VertexUniforms* uniforms);
// The buffer and offset the draw's previous positions come from (binding 1): what its key was drawn with the frame before,
// else the draw's own. The draw's own are noted under its key for the next frame, their memory held until that is over.
[[nodiscard]] std::pair<VkBuffer, VkDeviceSize> previous_vertices(Backend& state, const DrawCall& call);
// A buffer's release: no draw reads its vertices as the frame before's any more.
void motion_forget_buffer(MotionVectors* motion, const Buffer* buffer);

// (added by the camera effects) The view's motion begun - by the upscaler's view_begins, and by the motion blur's when
// no upscaler took the view: the attachment made the colour target's size (`colour`), the frame before's cameras and
// worlds kept (once a frame), this frame's camera noted (its jitter, ViewDrawn::jitter, taken out), the draws given motion
// from here to the view's world_drawn. `output`: the view's output size (pre-transformed draws scaled into the drawn
// part). False (motion not active): the attachment couldn't be made.
bool begin_motion(Backend& state, const rt::ViewDrawn& view, const Image& colour, Extent output);

// D3D row-vector matrices: a x b, and the inverse (false: singular).
[[nodiscard]] Float4x4 motion_multiply(const Float4x4& a, const Float4x4& b);
bool motion_inverse(const Float4x4& matrix, Float4x4* inverse);

} // namespace render::vulkan
