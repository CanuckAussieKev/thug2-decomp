#pragma once

#include <array>
#include <cstdint>
#include <volk.h>

#include "engine/gfx/gpu.h"
#include "engine/gfx/rt_scene.h"
#include "gpu_vulkan/ff_key.h"

// NOT ORIGINAL - round V: the world lit once per surface (docs/design/vulkan.md "Round V: a prepass and the light per
// surface"). Before, the world was drawn by the original's forward renderer with its light worked out in its shading,
// and the ray-traced shadows, the lamps and the occlusion were full-screen passes multiplying and adding onto finished
// colours: what was drawn after them (a road drawn with a blended first pass, in a scene's later group) lost them, and
// glass, water and glows drawn before them took them. Now, while a view of a relit level is drawn with ray tracing:
//   1. The prepass: the view's world and objects (render_pc's world passes - rt::world_surfaces_drawing; not the sky,
//      not the particles or the weather after them) are kept, in the game's order, each prepared once as its shading
//      will draw it (vulkan_prepared_draw.h), and each that writes depth is emitted at once from that preparation into
//      the depth alone (its pipeline's fragment half FragmentKey::light kLightDepthOnly: its alpha test, nothing else; a
//      blended one keeps only its pixels at least half opaque - kLightDepthHalf - so its translucent edges hide nothing
//      drawn behind; its vertex half the shaded draw's own, so both put every vertex at the same depth).
//      Water render_pc marks is left to rt_water (kept back until the opaque world is drawn, as before).
//   2. At opaque_drawn (ViewOrder::kSurfaceInputs, before the shadows) the view's light inputs are begun from that depth -
//      images of the target's size: the depth (R32F), the visibility (RGBA16F: the sun's visibility - -1 not
//      traced -, the direct light's share, the indirect light's visibility, 1 where made), the lamps' light and the
//      lamps' light on the traced albedo (RGBA16F), the decals' material layers (two RGBA16F: round DB) - and the passes
//      write into them instead
//      of over the colour: the sun shadows (vulkan_rt_shadows.h) the visibility and the share, the occlusion
//      (vulkan_rt_effects.h) the indirect light's visibility, the lamps (vulkan_rt_lights.h) their light, the decals
//      (vulkan_scatter.h) their marks - material layers (the deferred decal's DBuffer): the surface's albedo, roughness
//      and F0 edited before it is lit.
//   3. At ViewOrder::kSurfaceShading the kept draws are drawn, in their order, with the inputs bound
//      (FragmentKey::light kLightInputs; ff_shaders.cpp kLightInputsGlsl): a fragment that is the surface the inputs were
//      made for (its depth the prepass's, or - round DB - a layer lying on it: within kLayerLift of it along its own
//      normal - a crosswalk's paint over its asphalt) is lit by the light model with them - the sun's visibility in place of its
//      vertex's, the occlusion on its indirect light alone, the lamps' light on its albedo -; a colour lit already (an
//      unlit prop, an animated vertex: kLightShare - only on a draw that doesn't add or multiply) takes them as shares
//      of its light. Every other fragment - glass, a glow, a particle in front - keeps its own light: no pass multiplies
//      it. The relit world and lit objects are lit per pixel there whether or not rt_pbr is on (the inputs need the
//      light model's terms apart). The prepared draws are emitted as prepared - none is translated twice.
//      (Round DECAL - UE's DBuffer decals for the game's own overlays.) First, the see-through draws lit per pixel
//      (blended by their alpha, writing no depth: painted shadows, grime and stain cards over a wall) are laid where they
//      lie on the surface the inputs were made for (the layer test, ff_key.h kLayerLift): each writes its material over
//      the decals' inputs (FragmentKey::light kLightLayerWrite - albedo, roughness and F0 by its alpha, DBuffer's blend,
//      PipelineKey::dbuffer) as the decals' pass lays its marks; then that surface is shaded with the composite material
//      and writes Ray Reconstruction's guides from it, and the overlay's own shaded draw is discarded there
//      (kLightLayer) - neither a second surface lit apart nor a transparency over the denoised picture. Before, such an
//      overlay was a transparency: lit apart (its own light - the front layer's or the wall's raw inputs) and drawn into
//      Ray Reconstruction's transparency layer, which it doesn't denoise - Boston's walls kept their painted shadows'
//      bounce-light noise as specks while every other wall was clean.
// Without ray tracing, relit data, on a multisampled target, with cel shading, or outside a view, nothing changes: the
// draws are made as they come and the passes draw over the colour as before (the original's look keeps its path).
namespace render::vulkan {

struct Backend;
struct DrawCall;
struct Image;

// What a draw is prepared as now (prepare_draw asks): as it comes, or a kept draw shaded with the inputs (its depth
// emitted from the same preparation with a depth-only pipeline - vulkan_prepared_draw.h), or (round FL) rt_water's water
// prepared for the front layer's depth alone (as plain water: no water key - its copy behind is made at its shading).
enum class SurfaceDrawRole : uint8_t { kAsItComes, kShaded, kFrontDepth };

// The view's light inputs while its passes make them (from ViewOrder::kSurfaceInputs to kSurfaceShading): the images
// a pass draws into in place of the colour (RGBA16F, the colour target's size; each COLOR_ATTACHMENT-usable), and the
// prepass's depth copied (R32F).
struct SurfaceInputs {
    Image* visibility = nullptr;
    Image* lamps = nullptr;
    Image* lamps_on = nullptr;
    Image* depth = nullptr;
    // (round DB) The decals as material layers - the deferred decal's DBuffer (UE's DBuffer decals): the surface's material
    // before its light is albedo x decals.a + decals.rgb, roughness x layer.a + layer.r, F0 x layer.a + layer.g (RGBA16F
    // each, (0, 0, 0, 1) where none: the decals' pass lays each mark over the last - vulkan_scatter.h)
    Image* decals = nullptr;
    Image* layer = nullptr;
    Image* guides = nullptr; // (RGBA32UI storage, 0 where none: Ray Reconstruction's guides, written by the surfaces)
    // (path tracing, stage 5 - vulkan_restir_gi.h) the environment's specular light over the surface's specular albedo
    // (RGBA16F, pre-exposed; a 1 where made, 0 where none): the shading takes E x it in place of its own estimate
    Image* specular = nullptr;
};

// The descriptors of a draw that reads the inputs: (round FL) the view's descriptor set - set 1 (ff_uniforms.h
// kLightInputsSet: every input, the front layer's too), bound once for the view's draws, not pushed with each.
struct SurfaceInputDescriptors {
    bool on = false;
    VkDescriptorSet set = VK_NULL_HANDLE;
};

// The listeners (vulkan_gpu.cpp: added while ray tracing is enabled).
void install_surface_light();
void uninstall_surface_light();
// Its images and pipeline destroyed (release_ray_tracing: the device idle). The caller holds the lock.
void release_surface_light(Backend& state);

// record_draw's: whether the draw was kept for the view's shading (its prepass drawn first when it writes depth) - the
// caller then draws nothing. The caller holds the lock.
[[nodiscard]] bool surface_light_keep(Backend& state, const GpuStateBlock& block, const DrawCall& call);
// (round EQUAL) record_clear's: the device's depth surface cleared to `z` (the view's: its laid depth may no longer be
// the kept draws' alone - LaidDepthMode). The caller holds the lock.
void surface_light_depth_cleared(Backend& state, float z);
// The role of the draw record_draw is making now.
[[nodiscard]] SurfaceDrawRole surface_draw_role();
// A kept draw's key, its prepass's and its shaded draw's alike (one vertex shader for both): the relit world's and the
// lit objects' draws lit per pixel. `relit`: the draw has a light store (vulkan_cel_draw.h relit_colour_stream). Called
// before record_draw adds the store's bits (kSurfaceRelit to a draw lit per pixel).
void surface_light_force(const GpuStateBlock& block, bool relit, ShaderKey* shaders);
// (round VEIL) The forward pass's local lights for a draw whose see-through fragments trace their own light
// (kSurfaceSunTraced - SurfaceUniforms::local_lights): the block's device address (lo, hi, 1) - ff_uniforms.h
// kForwardLightsWords words, written as each view's draws are shaded (ReSTIR DI's picks of the frame, the frame's count,
// its pre-exposure). Zero where it can't be made. The caller holds the lock.
[[nodiscard]] std::array<uint32_t, 4> surface_light_forward_lights(Backend& state);
// Then: a shaded draw's light bits and the inputs to push (`out`).
void surface_light_finish(Backend& state, const GpuStateBlock& block, ShaderKey* shaders, SurfaceInputDescriptors* out);
// (round CACHED) Everything surface_light_force and surface_light_finish read beyond the block, the key and the role, as
// bits: a draw of the same block, key and role with the same bits is given the same key and light inputs (prepare_draw's
// cached translations). Keep it to what those two read.
[[nodiscard]] uint32_t surface_light_translation_bits(Backend& state);
// (round CACHED) The view's light inputs' descriptor set as surface_light_finish gives it (SurfaceInputDescriptors::set).
[[nodiscard]] VkDescriptorSet surface_light_view_set();
// The view's inputs while its passes make them; null: none - a pass draws over the colour as before.
[[nodiscard]] const SurfaceInputs* surface_inputs(Backend& state);
// (round NOBIAS3 - `pt frames ... inputs`) The inputs' images as the last view left them, whatever its phase now (a
// measurement's read-back after the frame's work; null members where not made).
[[nodiscard]] SurfaceInputs surface_input_images(Backend& state);
// (round U0b LIGHT COLOUR - the camera's white balance) The inputs of the view drawn at `rect` when it was shaded with
// them in this frame (its light: the sun's visibility, the lamps input, the depth); false: it wasn't.
[[nodiscard]] bool surface_inputs_shaded(Backend& state, const std::array<uint32_t, 4>& rect, SurfaceInputs* out);
// Whether this view is lit per surface (from its first kept draw to its shading) - Ray Reconstruction's albedo is then
// taken after the shading (vulkan_upscale.h).
[[nodiscard]] bool surface_light_view(const Backend& state);
// A vertex or index buffer's memory about to be written again while draws kept for the view's shading read it (the
// game's skinned meshes are written into the same buffer part after part): its content kept for them first - copied on
// the device into a buffer of the view's (`commands`: the stream, where the write's copy follows; null: the write is
// the processor's into mapped memory `mapped`, copied now) and the kept draws pointed at the copy.
void surface_light_buffer_rewritten(Backend& state, VkBuffer buffer, VkDeviceSize bytes, VkCommandBuffer commands,
                                    const void* mapped);
// The view's Ray Reconstruction guides as its surfaces wrote them (RGBA32UI: x the albedo, y the specular albedo -
// RGBA8 each, display-encoded, their alpha the roughness and 1 -, z, w the camera-space normal as halves; 0 where none
// wrote) - for the upscaler's preparation (vulkan_upscale.h); null when this frame's view wrote none.
[[nodiscard]] Image* surface_light_guides(Backend& state);
// (the checks) The guides written without Ray Reconstruction denoising. The caller holds the lock.
void set_surface_light_guides_forced(bool forced);
// (round RG) The view's transparency layer for Ray Reconstruction (vulkan_upscale.h; NVIDIA's DLSS-RR Integration Guide
// 3.4.10): what its kept draws that are transparencies (blended without writing depth: haze cards, light shafts; or
// adding light: glows, light cones, flares) laid over its surfaces, drawn into it instead of the colour while Ray
// Reconstruction denoises the view - the colour target's format and size, premultiplied light x the frame's
// pre-exposure (as the colour) and in alpha how much of what is behind they hide; null when this frame's view drew
// none. (Round RRLAYER) Not the see-through surfaces the front layer lights - glass, nets, grilles: those are drawn in
// the colour, their material over the guides (surface_light_guide_over); the layer keeps particles and added light. The
// caller holds the lock.
[[nodiscard]] Image* surface_light_layer(Backend& state);
// (the checks) The layer drawn without Ray Reconstruction denoising. The caller holds the lock.
void set_surface_light_layer_forced(bool forced);
// (round DECAL, the checks) A lit object's see-through overlays laid into their surfaces as the relit world's are (the
// checks draw their floors as lit objects). The caller holds the lock.
void set_surface_light_lay_lit_forced(bool forced);
// (round RG) Whether the draws being recorded are the layer's (the pipeline key's alpha blend - PipelineKey::layer).
[[nodiscard]] bool surface_light_in_layer();
// (round RRLAYER) PipelineKey::layer for a blended draw recorded now (vulkan_pipelines.h kLayerOver, kLayerBehind; 0:
// not into a layer).
[[nodiscard]] uint8_t surface_light_layer_key();
// (round RRLAYER) The view's see-through surfaces drawn in the colour under Ray Reconstruction (the front layer's -
// glass, a net, a grille; not particles nor added light, which stay in its transparency layer): their material over the
// guides, premultiplied - its rgb the albedo they lay over what is behind them, its alpha their coverage (the colour
// target's size, RGBA16F) - null when the view drew none. The upscaler's guides are the composite there: albedo x
// (1 - a) + rgb, the specular albedo x (1 - a) (vulkan_upscale.cpp prepare).
[[nodiscard]] Image* surface_light_guide_over(Backend& state);
// (round FL - the front layer, vulkan_front_layer.h; UE5 Lumen's Front Layer Translucency) The view's images for it: the
// see-through draws' depth (`drawn`: the view's depth format, resting as a depth attachment), the prepass's (`opaque`:
// SurfaceInputs::depth), and the layer's depth (R32F, 1: none), light and the disc's light (RGBA16F) - [0] this view's
// (what its draws read: the view's descriptor set), [1] the last view's (`history`: it was lit).
struct FrontLayerImages {
    Image* drawn = nullptr;
    Image* opaque = nullptr;
    std::array<Image*, 2> depth{};
    // (round U1 LAYERS) layer 1's lamps input - ReSTIR's light, denoised: what the draws read (a white diffuser's
    // radiance, pre-exposed)
    Image* light = nullptr;
    Image* specular = nullptr; // (round U2) layer 1's specular input - its reflection over E, denoised
    std::array<Image*, 2> sun{};
    bool history = false;
    uint32_t draws = 0; // (the see-through draws drawn into its depth this view)
};
// At ViewOrder::kFrontLayer (the inputs made, the shading next): the kept draws that read the front layer (kLightFront -
// see-through draws lit by the light model, and rt_water's water) drawn into its depth alone, the nearest kept. False
// (nothing drawn): the view has none, or its layer isn't lit (no ReSTIR GI) - its layer stays empty (the inputs' begin
// cleared it), its draws keep their own light. The caller holds the lock.
[[nodiscard]] bool surface_light_front_prepass(Backend& state, FrontLayerImages* out);
// The front layer's pass lit this view's layer: its images are the next view's history.
void surface_light_front_lit();
// (the checks) The last view's front layer images (false: none made yet) and its lamps input (null: none), as its passes
// left them. The caller holds the lock.
[[nodiscard]] bool surface_light_front_images(FrontLayerImages* out);
// (round U1 LAYERS) Layer 1's light inputs while the view's are made (its depth this view's front layer depth; lamps,
// lamps_on, specular, visibility) - false outside them or where the view has no front layer.
bool surface_light_layer_one_inputs(SurfaceInputs* out);
[[nodiscard]] Image* surface_light_lamps_input();

// A buffer destroyed: kept draws that name it forget it (vulkan_cel_draw.h cel_forget_buffer_locked's twin).
void surface_light_forget_buffer(const void* buffer);
// A texture's image destroyed: prepared draws that sample it no longer look after its layout (its view lives to the
// frame's end, retired).
void surface_light_forget_image(const Image* image);

// The counts (the log, the checks): the views lit per surface, the draws kept, their prepasses, the draws shaded.
struct SurfaceLightStats {
    uint64_t views = 0;
    uint64_t kept = 0;
    uint64_t prepassed = 0;
    uint64_t shaded = 0;
    uint64_t recorded = 0;  // of them recorded again from their state blocks (rt_water's; a preparation that no longer held)
    uint64_t elsewhere = 0; // world draws in a view lit per surface into another target (drawn as they came)
    uint64_t rewritten = 0; // kept draws' buffers kept before they were written again
    uint64_t layered = 0;   // (round RG) of the shaded, drawn into Ray Reconstruction's transparency layer
    uint64_t front = 0;     // (round FL) see-through draws drawn into the front layer's depth
    uint64_t laid = 0;      // (round DECAL) see-through draws laid into the surfaces' material layers
    uint64_t guided = 0;    // (round RRLAYER) see-through surfaces drawn again over the guides (surface_light_guide_over)
    // (round RR2 - engine/gfx/rt_coverage.h) of the shaded, the alpha-blended draws that write depth (kept above a half),
    // and their second emissions (their part a half or under, over the shaded surface behind)
    uint64_t covering = 0;
    uint64_t under = 0;
    // (round RR5) the runs of second emissions in the views' draw order: one a view that has any
    uint64_t under_groups = 0;
};
[[nodiscard]] SurfaceLightStats surface_light_stats();

// (round EQUAL - the full depth prepass and an EQUAL-tested base pass: UE's DDM_AllOpaque prepass with masked
// materials, its base pass's "masked early-Z") How the shading draws over the depth. kOn (the default): the prepass's
// depth kept - each prepassed draw emitted with depth compare EQUAL, no depth write and its depth test declared before
// the shader (FragmentKey::depth kDepthLaid), so a hidden fragment never runs the light model. Only the draws before
// the first kept draw that writes depth but isn't prepassed (rt_water's water among the world's blended draws, an added
// or multiplied draw writing depth): their laid depth is a copy of the view's depth taken just before it, and the draws
// from it on are drawn as over the cleared depth. The view falls back to the cleared depth (every draw with its own
// test and write, as before) when it can't be exact - a laid draw tested other than LESS_EQUAL, a prepassed one
// recorded again, a draw or clear into the view's depth that wasn't kept, the copy not made. kOff: always the cleared
// depth. kCheck (the checks', a check build): each view that can lay it is drawn both ways - over the laid depth, then
// (its colour, motion and guides put back) over the cleared depth, which is kept - and the two read back and compared
// once the device is done. The caller holds the lock.
enum class LaidDepthMode : uint8_t { kOff, kOn, kCheck };
void set_laid_depth(LaidDepthMode mode);
// (round EQUAL) The usage a depth surface needs for it (vulkan_gpu.cpp create_depth_surface): copied from and into -
// the laid depth of the draws before the first kept draw that writes depth but isn't prepassed (rt_water's water drawn
// among the world's blended draws) is a copy of the view's depth taken then. While ray tracing is on and the format
// allows it.
[[nodiscard]] VkImageUsageFlags surface_light_depth_usage(const Backend& state, VkFormat format);
struct LaidDepthStats {
    uint64_t laid = 0;             // views shaded over the laid depth
    uint64_t cleared = 0;          // views lit per surface shaded over the cleared depth (kOff, or a fallback)
    uint64_t fallback = 0;         // of them, fallen back by the rule
    uint64_t checked = 0;          // (kCheck) views drawn both ways and compared
    uint64_t colour_differing = 0; // (kCheck) pixels whose colour or motion differs between the two
    uint64_t guides_differing = 0; // (kCheck) pixels whose Ray Reconstruction guides differ
    uint64_t laid_draws = 0;       // of the views shaded over the laid depth, their draws before the first not laid
    uint64_t kept_draws = 0;       // ... and all their kept draws
};
// The counts so far - a kCheck comparison the device has finished made first. The caller holds the lock.
[[nodiscard]] LaidDepthStats laid_depth_stats(Backend& state);

} // namespace render::vulkan
