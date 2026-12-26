#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <volk.h>

#include "gpu_vulkan/ff_key.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_paint.h"
#include "gpu_vulkan/vulkan_pipelines.h"
#include "gpu_vulkan/vulkan_rain.h"
#include "gpu_vulkan/vulkan_snow.h"
#include "gpu_vulkan/vulkan_surface_light.h"
#include "gpu_vulkan/vulkan_water.h"

// NOT ORIGINAL - a draw translated once into what its commands need (vulkan_draws.cpp). record_draw is prepare_draw
// (the game's state block read: the shaders' keys, the pipeline, the uniform blocks copied into the ring, the textures
// made ready to be sampled, the dynamic states) then emit_draw (the commands: the pipeline bound, the dynamic states
// set, the descriptors pushed, the vertex streams bound, the draw) - the translation is most of a draw's processor time.
// A draw kept for a view's shading (vulkan_surface_light.h, round V) is prepared once as it comes and emitted twice:
// its depth at once with a depth-only pipeline made from its own key (the same vertex shader, so the same depth), and
// shaded later - as a modern renderer submits one prepared draw list to its depth prepass and its base pass.
namespace render::vulkan {

// (NOT ORIGINAL - rt_pbr) A draw lit per pixel's own descriptors: its block and its surface map (vulkan_surface.h).
struct SurfaceDescriptors {
    bool on = false;
    bool has_map = false;
    VkDescriptorBufferInfo block{};
    VkDescriptorImageInfo map{};
    // (added by cel shading, vulkan_cel_draw.h) its block, and the scene its ray queries trace (VK_NULL_HANDLE: none)
    bool cel = false;
    VkDescriptorBufferInfo cel_block{};
    VkAccelerationStructureKHR scene = VK_NULL_HANDLE;
    // (added by the detail materials - rt_detail / rt_delight, vulkan_detail.h) its block, and the kind's texture
    bool detail = false;
    bool has_detail_map = false;
    VkDescriptorBufferInfo detail_block{};
    VkDescriptorImageInfo detail_map{};
    // (round SUBPIX) a relit draw's emission map (kEmissionMapBinding: the mesh's - rt_emission_map.h -, or blank)
    bool has_emission = false;
    VkDescriptorImageInfo emission{};
};

// A draw's dynamic states (set when they differ from the stream's).
struct DrawDynamics {
    VkViewport viewport{};
    VkRect2D scissor{};
    VkCullModeFlags cull = VK_CULL_MODE_NONE;
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    bool depth_test = false;
    bool depth_write = false;
    VkCompareOp depth_compare = VK_COMPARE_OP_ALWAYS;
    std::array<float, 2> depth_bias{};
    Float4 blend_constants{};
};

// The images a prepared draw samples that a later emission must find in the layout its descriptors name (the stages'
// textures, the surface map, the detail texture; null: none, or a texture destroyed since - surface_light_forget_image).
inline constexpr std::size_t kPreparedImages = kStageCount + 3; // (round SUBPIX: + the emission map)

struct PreparedDraw {
    PipelineKey key{};
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipeline hull = VK_NULL_HANDLE; // (added by cel shading: a lit object's outline drawn after it; none: no outline)
    DrawDynamics dynamics;
    std::array<VkDescriptorImageInfo, kStageCount> images{};
    VkDescriptorBufferInfo vertex_block{};
    VkDescriptorBufferInfo fragment_block{};
    SurfaceDescriptors surface;
    WaterDescriptors water;
    SnowDescriptors snow;
    PaintDescriptors paint;
    WetDescriptors wet;
    SurfaceInputDescriptors light;
    DrawCall call;
    bool motion = false; // (the upscaler's motion: the frame before's vertices at binding 1)
    VkBuffer previous_buffer = VK_NULL_HANDLE;
    VkDeviceSize previous_offset = 0;
    VkBuffer stream = VK_NULL_HANDLE; // (the relit light store's / cel shading's stream at binding 2; none: not bound)
    VkBuffer normals = VK_NULL_HANDLE; // (round RAMP1: the mesh's shading normals at binding 3; none: not bound)
    std::array<Image*, kPreparedImages> sampled{};
    uint64_t serial = 0; // the submission it was prepared in: its ring blocks and transitions hold only in that one
};

// The draw prepared (kNone: nothing to draw - skipped, or kept back by rt_water to be drawn later; kRingFull: its uniform
// blocks found no room). The caller holds the lock; the pass on the device's targets is open after it.
enum class Prepared : uint8_t { kDraw, kNone, kRingFull };
[[nodiscard]] Prepared prepare_draw(Backend& state, const GpuStateBlock& block, const DrawCall& call, PreparedDraw* out);
// What emit_draw draws a prepared draw as: as prepared, or its depth alone (the pipeline given, the light inputs not
// pushed).
struct Emission {
    VkPipeline pipeline = VK_NULL_HANDLE; // VK_NULL_HANDLE: the draw's own
    bool light_inputs = true;
    // (round DECAL) into a pass the caller opened on other attachments (the decals' inputs - vulkan_surface_light.cpp):
    // the device's targets' pass not opened for it
    bool caller_pass = false;
    // (round EQUAL - vulkan_surface_light.h LaidDepthMode) over its own prepass's depth: depth compare EQUAL, no depth
    // write (the pipeline given: its key with FragmentKey::depth kDepthLaid - the test declared before the shader)
    bool depth_laid = false;
    // (round RR2 - engine/gfx/rt_coverage.h) a blended depth-writing draw's part a half or under, drawn over what was
    // shaded behind it: its own depth test, no depth write (the pipeline given: FragmentKey::depth kDepthUnder)
    bool depth_kept = false;
};
// Its commands recorded in the stream (the pass on the device's targets opened when it isn't). The caller holds the lock.
void emit_draw(Backend& state, const PreparedDraw& draw, const Emission& how = {});

// (round CPU2) A list of prepared draws for the device's targets as they are now (not into a caller's pass) emitted in
// its order, as emit_draw would one by one - but recorded in parallel: the list cut into runs, each run's commands
// recorded on a thread of its own (core::parallel_for) into a secondary command buffer from a fresh bound state, the
// buffers executed in the runs' order inside one pass of secondary command buffers (the same attachments, loaded and
// stored), the pass then ended. Multithreaded command recording as 2026 Vulkan / D3D12 renderers do it for their
// depth prepass and base pass (UE's parallel mesh draw command translation, Frostbite's / id Tech's per-thread command
// lists): the GPU draws the same commands in the same order - only redundant state is set again at each run's start.
// A short list, or a pass with a query counting its draws open, is emitted one by one instead.
struct DrawEmission {
    const PreparedDraw* draw = nullptr;
    Emission how;
};
void emit_draws(Backend& state, std::span<const DrawEmission> draws);
// (the checks') false: every list emitted one by one in the stream (on by default)
void set_parallel_recording(bool on);
// (the checks') The draws recorded in parallel so far.
[[nodiscard]] uint64_t parallel_recorded_draws();
// (round CPU2) The pass on the device's targets open (as a draw opens it); false when they can't be drawn into.
bool ensure_draw_pass(Backend& state);

// (round CACHED) prepare_draw's cached translations (vulkan_draws.cpp): kOn (the default) reuses a draw's translation for
// the draws after it that translate alike; kOff translates every draw afresh; kCheck (the checks') translates every draw
// afresh too, and where a kept translation would have been reused prepares the draw both ways and counts the draws that
// differ. The caller holds the lock.
enum class DrawCacheMode : uint8_t { kOff, kOn, kCheck };
void set_draw_cache(DrawCacheMode mode);
struct DrawCacheStats {
    uint64_t reused = 0;    // draws prepared from a kept translation
    uint64_t made = 0;      // translations kept
    uint64_t checked = 0;   // (kCheck) draws prepared both ways
    uint64_t differing = 0; // (kCheck) of them, prepared differently
};
[[nodiscard]] DrawCacheStats draw_cache_stats();
// The kept translations forgotten: what they name may be gone or mean another thing (a pixel shader made or released,
// the pipelines or samplers destroyed). The caller holds the lock.
void forget_draw_translations();
// (round CACHED) The depth prepass's pipeline for the draw prepare_draw prepared last, kept with its translation - whole
// or by its coverage (vulkan_surface_light.cpp depth_pipeline: a pure function of the prepared key and that): the slot
// (VK_NULL_HANDLE: not made yet - the caller makes it and puts it there), or null where the draw's translation isn't
// kept. Valid until the next prepare_draw. The caller holds the lock.
[[nodiscard]] VkPipeline* translation_depth_pipeline(bool coverage);
// (round EQUAL) Likewise the pipeline of its shading over the laid depth (its key with FragmentKey::depth kDepthLaid).
[[nodiscard]] VkPipeline* translation_laid_pipeline();
// (round RR2) Likewise the pipeline of its part a half or under (vulkan_surface_light.cpp under_pipeline).
[[nodiscard]] VkPipeline* translation_under_pipeline();

} // namespace render::vulkan
