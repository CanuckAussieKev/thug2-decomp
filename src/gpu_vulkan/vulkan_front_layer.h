#pragma once

#include <array>
#include <cstdint>

#include "engine/gfx/rt_scene.h"
#include "gpu_vulkan/vulkan_layer_tiles.h"
#include "gpu_vulkan/vulkan_surface_light.h"

// NOT ORIGINAL - round FL: see-through surfaces lit per pixel by the light everything else is lit by - UE5 Lumen's
// "Front Layer Translucency" (docs/design/vulkan.md "Round FL: the front layer"). Glass, a soft overlay and rt_water's
// water aren't in the prepass (they write no depth: what is behind shows through them), so the view's light inputs have
// no pixel for them. Lumen's answer, here: the nearest see-through surface of each pixel - its front layer - gets a
// G-buffer of its own and is lit like an opaque surface; the layers behind it keep their own light.
// (Round U1 LAYERS - docs/design/render-unify.md section 3, "Round U1 LAYERS" in vulkan.md) Lumen's Front Layer
// Translucency as Lumen builds it: the same gather and the same denoiser on a second G-buffer - layer 1 of the layered
// G-buffer - not a parallel implementation. Before, this pass had its own ReSTIR DI, its own bounce reservoirs and their
// reuse, its own history and its own a-trous filter; now:
//   1. Layer 1's G-buffer (ViewOrder::kLayerOne - the inputs begun, before ReSTIR DI): the view's kept draws that read it
//      - the see-through draws lit by the light model, rt_water's water as its rest surface - drawn into a depth of their
//      own, the nearest kept (vulkan_surface_light.h surface_light_front_prepass); then the classification: a pixel has a
//      layer 1 where that depth is in front of the prepass's (not within 1 % of its distance - an overlay lying on its wall
//      is the wall's: the inputs' layer test, kLayerLift, lights it as the wall; closer where it is water - round POOL),
//      its depth written into layer 1's depth, and each 8 x 8 tile that holds one into layer 1's tile list
//      (vulkan_layer_tiles.h).
//   2. Its light: ReSTIR DI, ReSTIR GI with the radiance cache, and the denoiser - the same passes as layer 0's, dispatched
//      over layer 1's tiles with layer 1's images bound (front_layer_one): (round U2) the triangle at layer 1's depth with
//      its material - glass and water with their F0 and roughness, water's normal its waves' facet - (ReSTIR DI's primary;
//      a white diffuser from the neighbours' depths where none is traced), written into layer 1's light inputs (the lamps
//      input: a white diffuser's radiance; the specular input: its reflection over E, denoised with virtual motion).
//   3. Here, at ViewOrder::kFrontLayer: the disc's visibility and light on layer 1 by one ray toward a point of its cone
//      (a moving average of 16 frames - round U4 moves the disc into ReSTIR DI).
//   4. Its use (ff_shaders.cpp kLightFrontGlsl, water_shader.cpp): a fragment of a key with kLightFront at the layer's
//      depth takes layer 1's light in place of its light store's (the disc's visibility, the rest as the lamps input, its
//      reflection as the specular input). Round U2 removed the tail (round SHEETS / LW: the rest surface's mirror and the
//      view's ray traced on past it, one light sample a hit and an 8-frame average): layer 1's specular is the mirror, and
//      what is behind the water is layer 0.
// Only in a view ReSTIR GI lit; elsewhere - the fallback tier, no ray tracing, a view not lit per surface - nothing
// changes.
namespace render::vulkan {

struct Backend;

void install_front_layer();
void uninstall_front_layer();
// Its pipelines destroyed (release_ray_tracing: the device idle). The caller holds the lock.
void release_front_layer(Backend& state);
// The disc's light on layer 1 for the view being drawn (the listener's work; the checks call it too). The caller holds
// the lock. False: no layer 1 this view (no front layer drawn, no light list this frame, ray tracing off).
bool record_front_layer_pass(Backend& state, const rt::ViewDrawn& view);
// (round STILL) Its history started again at the next pass (the caller holds the lock): restart_temporal_state_locked.
void forget_front_layer_history_locked();

// (round U1 LAYERS) This view's layer 1, classified this frame (ViewOrder::kLayerOne): its light inputs (depth: layer 1's,
// 1 where none; lamps, lamps_on, specular, visibility: ReSTIR's and the denoiser's), its tile list and the view's
// rectangle it was made for. False: no layer 1 this frame. The caller holds the lock.
struct LayerOne {
    SurfaceInputs inputs;
    LayerTiles tiles;
    std::array<int32_t, 4> rect{};
};
bool front_layer_one(Backend& state, LayerOne* out);

struct FrontLayerStats {
    uint64_t passes = 0;
    double gpu_ms = 0.0; // (the disc's light on the device, the mean of the last report; 0: not measured)
    uint32_t width = 0;
    uint32_t height = 0;
};
[[nodiscard]] FrontLayerStats front_layer_stats();

} // namespace render::vulkan
