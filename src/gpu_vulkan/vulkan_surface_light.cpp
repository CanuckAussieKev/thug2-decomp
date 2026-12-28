// NOT ORIGINAL - round V: the world lit once per surface (vulkan_surface_light.h; docs/design/vulkan.md "Round V").
#include "gpu_vulkan/vulkan_surface_light.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>
#include <volk.h>

#include "base/core/checked_index.h"
#include "base/core/enum_ops.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/rt_cel.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/rt_dev.h"
#include "engine/gfx/rt_light_census.h"
#include "engine/gfx/rt_lights.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/surface_trail.h"
#include "engine/gfx/water_surfaces.h"
#include "gpu_vulkan/ff_key.h"
#include "gpu_vulkan/ff_uniforms.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_cel_draw.h"
#include "gpu_vulkan/vulkan_hdr.h"
#include "gpu_vulkan/vulkan_light_list.h"
#include "gpu_vulkan/vulkan_memory.h"
#include "gpu_vulkan/vulkan_objects.h"
#include "gpu_vulkan/vulkan_prepared_draw.h"
#include "gpu_vulkan/vulkan_restir_di.h"
#include "gpu_vulkan/vulkan_restir_gi.h"
#include "gpu_vulkan/vulkan_rt_glsl.h"
#include "gpu_vulkan/vulkan_rt_scene.h"
#include "gpu_vulkan/vulkan_upscale.h"
#include "gpu_vulkan/vulkan_water.h"
#include "platform/run_log.h"

namespace render::vulkan {

namespace {

// The once-only reports' keys (Backend::reported).
constexpr uint64_t kReportFirstView = 0x52560001U;
constexpr uint64_t kReportNotHere = 0x52560002U;
constexpr uint64_t kReportFailed = 0x52560003U;
constexpr uint64_t kReportLeftOver = 0x52560004U;
constexpr uint64_t kReportNotRelit = 0x52560005U;
constexpr uint64_t kReportLaid = 0x52560100U; // (round EQUAL: + the reason a view fell back to the cleared depth)
constexpr uint64_t kReportLaidPipeline = 0x52560200U; // (round EQUAL: a pipeline over the laid depth not made)
constexpr uint64_t kReportUnderPipeline = 0x52560201U; // (round RR2: a blended surface's part under half - not made)
constexpr uint64_t kLaidLogEvery = 600; // (round EQUAL: the views between two lines of the per-surface log)

constexpr uint32_t kBlendZero = 1;         // D3DBLEND_ZERO
constexpr uint32_t kBlendOne = 2;          // D3DBLEND_ONE
constexpr uint32_t kBlendSourceAlpha = 5;  // D3DBLEND_SRCALPHA
constexpr uint32_t kBlendInverseAlpha = 6; // D3DBLEND_INVSRCALPHA
constexpr uint32_t kBlendOpAdd = 1;        // D3DBLENDOP_ADD
constexpr uint32_t kGroupSide = 8;
constexpr uint32_t kBeginBindings = 15;
constexpr std::size_t kMostKept = 16384; // (a view's world draws: a few hundred; past this, drawn as they come)

// The inputs begun: the prepass's depth copied (read as the depth surface's), the visibility "not traced", nothing
// occluded, no lamps - over the view's rectangle (rect: x, y, width, height).
constexpr const char* kBeginSource = R"(#version 460
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2D u_depth;
layout(set = 0, binding = 1, r32f) uniform writeonly image2D o_depth;
layout(set = 0, binding = 2, rgba16f) uniform writeonly image2D o_visibility;
layout(set = 0, binding = 3, rgba16f) uniform writeonly image2D o_lamps;
layout(set = 0, binding = 4, rgba16f) uniform writeonly image2D o_lamps_on;
layout(set = 0, binding = 5, rgba16f) uniform writeonly image2D o_decals;
layout(set = 0, binding = 6, rgba32ui) uniform writeonly uimage2D o_guides;
layout(set = 0, binding = 7, rgba16f) uniform writeonly image2D o_specular;
layout(set = 0, binding = 8, rgba16f) uniform writeonly image2D o_layer;
layout(set = 0, binding = 9, r32f) uniform writeonly image2D o_front_depth;
layout(set = 0, binding = 10, rgba16f) uniform writeonly image2D o_front_lamps; // (round U1 LAYERS: layer 1's inputs)
layout(set = 0, binding = 11, rgba16f) uniform writeonly image2D o_front_sun;
layout(set = 0, binding = 12, rgba16f) uniform writeonly image2D o_front_lamps_on;
layout(set = 0, binding = 13, rgba16f) uniform writeonly image2D o_front_specular;
layout(set = 0, binding = 14, rgba16f) uniform writeonly image2D o_front_visibility;
layout(push_constant) uniform Pass { ivec4 rect; } pc;
void main()
{
    ivec2 local = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(local, pc.rect.zw))) {
        return;
    }
    ivec2 p = pc.rect.xy + local;
    imageStore(o_depth, p, vec4(texelFetch(u_depth, p, 0).r, 0.0, 0.0, 0.0));
    imageStore(o_visibility, p, vec4(-1.0, 0.0, 1.0, 0.0));
    imageStore(o_lamps, p, vec4(0.0));
    imageStore(o_lamps_on, p, vec4(0.0));
    imageStore(o_decals, p, vec4(0.0, 0.0, 0.0, 1.0)); // (round DB: no layer - the surface's own material)
    imageStore(o_layer, p, vec4(0.0, 0.0, 0.0, 1.0));
    imageStore(o_guides, p, uvec4(0u));
    imageStore(o_specular, p, vec4(0.0));
    imageStore(o_front_depth, p, vec4(1.0, 0.0, 0.0, 0.0)); // (round FL: no front layer until its pass finds one)
    imageStore(o_front_lamps, p, vec4(0.0));
    imageStore(o_front_lamps_on, p, vec4(0.0));
    imageStore(o_front_specular, p, vec4(0.0));
    imageStore(o_front_visibility, p, vec4(-1.0, 0.0, 1.0, 0.0));
    imageStore(o_front_sun, p, vec4(0.0));
}
)";

// A draw kept for the view's shading: prepared once as it came (vulkan_prepared_draw.h - its key, pipeline, uniform
// blocks, descriptors and states as the shading draws it), its depth emitted from that at once and its shading later.
// With it the game's state block and call, and what record_draw reads besides them - the per-draw state render_pc names
// before each draw (the light store's source, the trails' ground, the water's material and body, the motion's source)
// - recorded again from them at the shading when it wasn't prepared (water rt_water shades: its copy behind the water
// is made when it is drawn) or its preparation no longer holds (the frame's work was submitted since - a read-back
// mid-view: the ring's blocks and the transitions were the submission's).
struct KeptDraw {
    // (round PERF2) made from the draw's block and call in its place in the list: the block (~5 KB) copied once - not
    // zeroed first and then assigned (three thousand draws a view at NO)
    KeptDraw(const GpuStateBlock& kept_block, const DrawCall& kept_call) : block(kept_block), call(kept_call) {}
    GpuStateBlock block;
    DrawCall call;
    CelSourceNamed cel;
    bool ground = false;
    bool character = false;
    const GpuTexture* water_texture = nullptr;
    uint32_t water_material = 0;
    water::WaterBody water_body;
    bool water_waves = false;
    MotionSourceState motion;
    // (round FRONT2) drawn by the particle passes (rt::particles_drawing when it was kept): a draw recorded again at the
    // shading - Ray Reconstruction's transparency layer - is still a particle there
    bool particle = false;
    bool ready = false; // prepared
    bool water = false; // (round FL) rt_water's (recorded at the shading - its front-layer depth prepared on its own)
    // (round EQUAL) its depth in the prepass, and its shading's pipeline over that depth (FragmentKey::depth
    // kDepthLaid; VK_NULL_HANDLE: not made yet - its own pipeline then, tested EQUAL all the same, after its shader)
    bool prepassed = false;
    VkPipeline laid = VK_NULL_HANDLE;
    // (round RR2 - engine/gfx/rt_coverage.h) an alpha-blended draw that writes depth (kLightDepthHalf): the pipeline of
    // its part a half or under (FragmentKey::depth kDepthUnder; VK_NULL_HANDLE: not that kind, or not made yet - that
    // part not drawn meanwhile)
    VkPipeline under = VK_NULL_HANDLE;
    PreparedDraw prepared;
};

// (round EQUAL) A kCheck view's two shadings read back for comparison (LaidDepthMode::kCheck): one buffer the device
// writes and the processor reads - the colour, motion and guides before the shading (put back between the two), after
// it over the laid depth, and after it over the cleared depth - compared once the submission that wrote it is done.
struct LaidCheck {
    DeviceBuffer buffer;
    bool pending = false;
    uint64_t serial = 0;                 // the submission that wrote it
    std::array<VkDeviceSize, 3> bytes{}; // colour, motion, guides (0: not copied)
    VkDeviceSize part = 0;               // one copy of the three
    uint32_t texel = 0;                  // the colour's and motion's bytes a pixel (the comparisons' unit)
    std::array<uint32_t, 3> texels{};    // ... each image's
};

// (round FL) The view-wide descriptor sets (set 1, ff_uniforms.h kLightInputsSet): a pool per frame slot, reset when its
// frame comes round (its last frame's work finished), a set made in it whenever the inputs' images change.
constexpr uint32_t kSetsPerFrame = 16;
struct SetSlot {
    VkDescriptorPool pool = VK_NULL_HANDLE;
    uint64_t frame = 0;
    std::vector<std::pair<std::array<VkImageView, kLightInputCount>, VkDescriptorSet>> made; // (this frame's, by images)
};

enum class Phase : uint8_t {
    kIdle,    // no view lit per surface: draws as they come
    kKeeping, // a view begun: its world's draws kept (once decided)
    kInputs,  // its inputs begun: the passes write them
};

struct LightState {
    Phase phase = Phase::kIdle;
    SurfaceDrawRole role = SurfaceDrawRole::kAsItComes;
    bool particle_now = false; // (round FRONT2) the draw prepared now is a particle (KeptDraw::particle)
    bool decided = false;      // whether this view is lit per surface was decided (at its first world draw)
    bool on = false;           // ... and it is (its inputs' images made then)
    rt::ViewDrawn view;
    Surface* target = nullptr; // the view's colour target and depth at its beginning
    Surface* depth = nullptr;
    std::vector<KeptDraw> kept;
    // (round CPU2) a run of prepared draws handed to emit_draws (recorded in parallel) - kept for its storage
    std::vector<DrawEmission> emissions;
    // (round CPU2) the depth prepass's draws not recorded yet: each kept draw's place in `kept` and its depth pipeline,
    // recorded together (emit_draws) at the stream's next use by anything else (Frames::defer - record_prepass)
    std::vector<std::pair<std::size_t, VkPipeline>> prepass;
    std::vector<DrawEmission> prepass_list; // (its emissions as handed to emit_draws - kept for its storage)
    // (round EQUAL) the view's depth drawn into or cleared by something not kept since it began (its prepass's depth is
    // then not the kept draws' alone: the shading falls back to the cleared depth)
    bool depth_foreign = false;
    // (round EQUAL) the first kept draw that writes depth but isn't prepassed (rt_water's water, an added or multiplied
    // draw writing depth, a prepass refused: kept.size() - none yet), and the view's depth as the prepass had laid it
    // just before that draw (its prepassed draws before it alone): the shading's laid depth for the draws before it
    std::size_t unlaid_from = SIZE_MAX;
    Image prefix_depth;
    bool prefix_taken = false;
    LaidDepthMode laid_mode = LaidDepthMode::kOn;
    LaidDepthStats laid_stats;
    LaidCheck check;
    Image depth_copy;
    Image visibility;
    Image lamps;
    Image lamps_on;
    Image decals;
    Image layer_material; // (round DB: the decals' roughness and F0 layer - SurfaceInputs::layer)
    Image guides;
    Image specular; // (path tracing, stage 5: the environment's specular - ReSTIR GI's; 0, a 0 where none)
    uint64_t guides_frame = 0; // the frame whose view wrote them (0: none)
    // (round U0b - the camera's white balance reads the inputs) the frame whose view was shaded with them, its rect
    uint64_t shaded_frame = 0;
    std::array<uint32_t, 4> shaded_rect{};
    bool guides_forced = false; // (the checks': written without Ray Reconstruction)
    // (round RG) Ray Reconstruction's transparency layer: what the view's transparent kept draws (blended without writing
    // depth - glows, light cones and shafts, haze cards) laid over the surfaces, drawn apart from the colour (a render
    // target of the colour's format and size): premultiplied light, its alpha how much of what is behind they hide
    Surface layer;
    uint64_t layer_frame = 0;  // the frame whose view drew it (0: none)
    bool layer_forced = false; // (the checks': drawn without Ray Reconstruction)
    bool in_layer = false;     // its draws being recorded (vulkan_draws.cpp's pipeline key: the layer's alpha blend)
    bool layer_early = false;  // (round EQUAL) ... over the view's laid depth: those writing no depth tested early
    // (round RRLAYER) the see-through surfaces' material over the guides (front_surface: drawn in the colour Ray
    // Reconstruction resolves): premultiplied albedo, its alpha their coverage - the colour target's format and size
    Surface guide_over;
    uint64_t guide_over_frame = 0; // the frame whose view drew it (0: none)
    bool in_guides = false;        // its draws being recorded (surface_light_finish: the albedo variant)
    bool layer_behind = false;     // ... or recorded into the transparency layer as what hides it (kLayerBehind)
    bool lay_lit_forced = false; // (round DECAL, the checks': a lit object's overlays laid as the relit world's are)
    std::vector<DeviceBuffer> kept_buffers; // (kept draws' vertices and indices whose buffers were written again)
    std::unordered_set<VkBuffer> kept_reads; // the buffers the kept draws read now
    // (round PERF2) the vertex and index buffers last put in it: a view's draws come in runs from the same buffers - no
    // hash insert each (reset wherever a buffer leaves the set)
    std::array<VkBuffer, 2> last_reads{};
    // (round FL) the front layer (vulkan_front_layer.h): the see-through draws' depth (the view's depth format and size),
    // the layer's depth, light and the disc's light - two of each, this view's and the last lit one's (its history)
    Surface front;
    std::array<Image, 2> front_depth;
    // (round U1 LAYERS) layer 1's light inputs - ReSTIR DI's, ReSTIR GI's and the denoiser's, as the view's own (the
    // lamps input is what the draws read: binding kLightFrontBinding)
    Image front_lamps;
    Image front_lamps_on;
    Image front_specular;
    Image front_visibility;
    std::array<Image, 2> front_sun;
    std::size_t front_now = 0;
    bool front_on = false;      // this view's see-through draws read the front layer (ReSTIR GI lights the view)
    bool front_history = false; // the other images hold the last view's lit layer
    bool front_lit = false;     // this view's layer was lit (the front layer's pass)
    std::array<SetSlot, Context::kFramesInFlight> sets;
    VkDescriptorSet view_set = VK_NULL_HANDLE; // this view's
    SurfaceInputs inputs;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline begin = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE; // (nearest, clamped: the depth, and the inputs for the draws)
    bool failed = false;
    SurfaceLightStats stats;
    // (round VEIL) the forward pass's local lights (ff_uniforms.h kForwardLightsWords): written as each view's draws are
    // shaded - after its ReSTIR DI made this frame's picks -, read through its device address by the see-through fragments
    // without light inputs (ff_shaders.cpp kSurfaceLampsGlsl)
    DeviceBuffer forward_lights;
    // (round RR5) a view's second emissions - its blended depth-writing draws' parts a half or under - until they are drawn
    std::vector<DrawEmission> under_emissions;
};

LightState& light_state()
{
    static LightState state;
    return state;
}

// (round CPU2) The depth prepass's draws kept so far recorded now, in their order, into the view's targets (emit_draws:
// in parallel) - before whatever uses the stream next (Frames::Deferred), so the stream's order is the one they came in.
// The device's targets, and a pass found open on them, are left as they were: the use that set this off goes on as it
// would have (a draw into another target ending the view's pass, a listener's pass outside it).
void record_prepass(Backend& state)
{
    LightState& own = light_state();
    if (own.prepass.empty()) {
        return;
    }
    std::vector<DrawEmission>& list = own.prepass_list;
    list.clear();
    for (const auto& [index, pipeline] : own.prepass) {
        list.push_back({.draw = &core::at(own.kept, index).prepared, .how = {.pipeline = pipeline, .light_inputs = false}});
    }
    own.prepass.clear();
    Surface* const colour = core::at(state.targets, 0);
    Surface* const depth = state.depth;
    const bool was_open = state.pass.open;
    Surface* const open_colour = state.pass.colour;
    Surface* const open_depth = state.pass.depth;
    core::at(state.targets, 0) = own.target;
    state.depth = own.depth;
    emit_draws(state, list);
    list.clear();
    if (was_open && (!state.pass.open || state.pass.colour != open_colour || state.pass.depth != open_depth)) {
        core::at(state.targets, 0) = open_colour;
        state.depth = open_depth;
        (void)ensure_draw_pass(state);
    }
    core::at(state.targets, 0) = colour;
    state.depth = depth;
}

class PrepassWork final : public Frames::Deferred {
public:
    void waiting_recorded() override
    {
        // (the caller - Frames::stream or the submission - holds the backend's lock)
        record_prepass(backend());
    }
};

PrepassWork& prepass_work()
{
    static PrepassWork work;
    return work;
}

// The prepass recorded now, if any of it waits (a phase of the view's that needs it in the stream).
void record_prepass_now(Backend& state)
{
    if (!light_state().prepass.empty()) {
        state.frames.defer(nullptr);
        record_prepass(state);
    }
}

bool first_report(Backend& state, uint64_t what) { return state.reported.insert(what).second; }

// What a draw's blend does: nothing (off, or one x the source + zero x what is there - the game's opaque passes drawn
// with the blend on), an alpha blend (by the source's alpha), or something else (an added glow, a multiplied mark).
enum class Blend : uint8_t { kNone, kAlpha, kOther };
Blend blend_of(const GpuStateBlock& block)
{
    if (block.render_state(GpuRenderState::kAlphaBlendEnable) == 0) {
        return Blend::kNone;
    }
    const uint32_t source = block.render_state(GpuRenderState::kSrcBlend);
    const uint32_t dest = block.render_state(GpuRenderState::kDestBlend);
    if (source == kBlendOne && dest == kBlendZero) {
        return Blend::kNone;
    }
    return source == kBlendSourceAlpha && dest == kBlendInverseAlpha ? Blend::kAlpha : Blend::kOther;
}

// (round RG) Whether a draw writes depth, as the prepass takes it: the surface the light inputs are made for - every
// draw that writes depth but an added or multiplied one (an alpha-blended one by its mostly opaque part).
bool surface_draw(const GpuStateBlock& block)
{
    return block.render_state(GpuRenderState::kZEnable) != 0 && block.render_state(GpuRenderState::kZWriteEnable) != 0 &&
           blend_of(block) != Blend::kOther;
}

// (round RG) Whether a draw is a transparency laid over the surfaces: blended by its alpha without writing depth (a
// haze card, a light shaft), or adding light (a glow, a light cone, a flare: what is there kept whole, x one, its colour
// added). Not a multiplied mark (a factor on what is there, left in the colour).
bool transparency(const GpuStateBlock& block)
{
    const Blend blend = blend_of(block);
    if (blend == Blend::kAlpha) {
        return !surface_draw(block);
    }
    return blend == Blend::kOther && block.render_state(GpuRenderState::kDestBlend) == kBlendOne &&
           block.render_state(GpuRenderState::kBlendOp) == kBlendOpAdd;
}

// (NOT ORIGINAL - round LD2b) Whether a draw is a filter on what is under it: its blend takes none of its own colour
// as light - zero x its colour + what is there x its colour or its alpha (the game's modulate and multiply-colour modes,
// render_pc/render_state.cpp; rt_surface_class.cpp's kSeenThrough for the same modes: the rays' transmittance). Its
// colour is a factor on the lit surface under it: never lit itself.
bool filters(const GpuStateBlock& block)
{
    return blend_of(block) == Blend::kOther && block.render_state(GpuRenderState::kSrcBlend) == kBlendZero;
}

// (round FL) Whether a draw is a see-through surface the front layer may hold: blended by its alpha, writing no depth
// (glass, a soft overlay - its light is a surface's, unlike a glow's added light). Lit per pixel and of the light model's
// world or objects too (surface_light_finish's kLightFront).
bool see_through(const GpuStateBlock& block) { return blend_of(block) == Blend::kAlpha && !surface_draw(block); }

// (round RRLAYER) Whether a kept draw is a see-through surface the front layer lights - glass, a net, a grille, an
// overlay in the air: its preparation reads the front layer (kLightFront), not a particle, not rt_water's water. Under
// Ray Reconstruction it is drawn in the colour Ray Reconstruction resolves, its material laid over the guides
// (LightState::guide_over), not in RR's transparency layer: RR lays that layer over each output frame as it is given,
// resampled at the frame's jitter, without a history (thug2_vulkan_upscale_check --rr-net: a still layer moves the
// output 4.5 x as much as the floor alone, a layer drawn at the jitter 6 x; the same surface in the colour with its
// material in the albedo guide as little as the floor) - Barcelona's scaffold net moved with the camera held, natively
// still. The transparency layer keeps what NVIDIA's DLSS-RR transparency layer is for (Streamline's
// kBufferTypeTransparencyLayer: "particles or other similar transparent effects"): particles and added light - glows,
// light cones, haze cards, the small emitters' splat.
bool front_surface(const KeptDraw& draw)
{
    const FragmentKey& key = draw.prepared.key.shaders.fragment;
    return see_through(draw.block) && draw.ready && !draw.particle && !draw.water && (key.light & kLightFront) != 0U &&
           key.water == 0U;
}
bool in_transparency_layer(const KeptDraw& draw) { return transparency(draw.block) && !front_surface(draw); }

// (round DECAL) Whether a draw's stages read an environment map (texture coordinates from the reflection vector - the
// game's painted reflections).
bool environment_mapped(const VertexKey& vertex)
{
    return std::ranges::any_of(vertex.coords, [](const TexCoordKey& coord) { return coord.gen == TexGen::kCameraSpaceReflection; });
}

// A kept draw's prepass pipeline: its shaded pipeline's key (`shaded`) with the fragment half depth alone
// (depth_only_fragment - `half`: a blended draw's; `covered`: round FRONT's particles in the front layer, where they cover
// at all) and nothing written to or blended into the colour; the vertex half, the targets and the rest the shaded draw's.
// VK_NULL_HANDLE when it can't be made (reported once).
VkPipeline depth_pipeline(Backend& state, const PipelineKey& shaded, bool half, bool covered = false)
{
    PipelineKey key = shaded;
    key.shaders.fragment = depth_only_fragment(shaded.shaders.fragment, half);
    if (covered) {
        key.shaders.fragment.light = static_cast<uint8_t>(key.shaders.fragment.light | kLightFront);
    }
    key.blend = 0;
    key.source_blend = 0;
    key.dest_blend = 0;
    key.blend_operation = 0;
    key.write_mask = 0;
    std::string error;
    const VkPipeline pipeline = state.pipelines.pipeline(key, &error);
    if (pipeline == VK_NULL_HANDLE && first_report(state, kReportFailed + 0x20)) {
        get_log("vulkan: per-surface lighting: a prepass pipeline couldn't be made (%s) - that draw's depth left out: %s / %s",
                error.c_str(), describe(key.shaders.vertex).c_str(), describe(key.shaders.fragment).c_str());
    }
    return pipeline;
}

// (round RR2 - engine/gfx/rt_coverage.h) The pipeline of an alpha-blended depth-writing draw's part a half or under,
// drawn over the shaded surface behind it: its shaded key with FragmentKey::depth kDepthUnder (and kDepthLaid: its test
// declared before the shader - it writes no depth; its shader writes no guides - the pixel's surface does), its motion a blended
// draw's (its share in the reactive mask alone - the motion there is the surface's behind it). VK_NULL_HANDLE while it
// is being made or when it can't be (reported once).
VkPipeline under_pipeline(Backend& state, const PipelineKey& shaded)
{
    PipelineKey key = shaded;
    FragmentKey& fragment = key.shaders.fragment;
    fragment.depth = static_cast<uint8_t>(kDepthLaid | kDepthUnder);
    if (key.motion != 0U) {
        key.motion = 1;
    }
    const VkPipeline pipeline = state.pipelines.ready_or_made_ahead(key);
    if (pipeline == VK_NULL_HANDLE && state.pipelines.pending() == 0 && first_report(state, kReportUnderPipeline)) {
        get_log("vulkan: per-surface lighting: the pipeline of a blended surface's part under half isn't made yet or "
                "couldn't be - that part not drawn: %s / %s",
                describe(key.shaders.vertex).c_str(), describe(key.shaders.fragment).c_str());
    }
    return pipeline;
}

// (round EQUAL) A prepassed draw's shading pipeline over its laid depth: its shaded key with FragmentKey::depth
// kDepthLaid (the depth test declared before the shader; the compare EQUAL and no depth write are the emission's
// dynamic states). VK_NULL_HANDLE while it is being made (round HITCH's workers - the draw's own pipeline meanwhile,
// tested EQUAL after its shader: the same picture) or when it can't be (reported once).
VkPipeline laid_pipeline(Backend& state, const PipelineKey& shaded)
{
    PipelineKey key = shaded;
    key.shaders.fragment.depth = kDepthLaid;
    const VkPipeline pipeline = state.pipelines.ready_or_made_ahead(key);
    if (pipeline == VK_NULL_HANDLE && state.pipelines.pending() == 0 && first_report(state, kReportLaidPipeline)) {
        get_log(
            "vulkan: per-surface lighting: a pipeline over the laid depth isn't made yet or couldn't be - that draw "
            "tested EQUAL after its shader: %s / %s",
            describe(key.shaders.vertex).c_str(), describe(key.shaders.fragment).c_str());
    }
    return pipeline;
}

Image* image_of_surface(Surface* surface)
{
    if (surface == nullptr) {
        return nullptr;
    }
    switch (surface->kind) {
    case SurfaceKind::kTextureLevel:
        return surface->level == 0 ? &surface->texture->image : nullptr;
    case SurfaceKind::kRenderTarget:
    case SurfaceKind::kDepth:
        return &surface->image;
    case SurfaceKind::kSystemMemory:
        break;
    }
    return nullptr;
}

bool ensure_objects(Backend& state, std::string* error)
{
    LightState& own = light_state();
    if (own.begin != VK_NULL_HANDLE) {
        return true;
    }
    const VkDevice device = state.context.device();
    std::array<VkDescriptorSetLayoutBinding, kBeginBindings> bindings{};
    for (uint32_t binding = 0; binding < kBeginBindings; ++binding) {
        core::at(bindings, binding) = {.binding = binding,
                                       .descriptorType = binding == 0 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                                                      : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                       .descriptorCount = 1,
                                       .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
                                       .pImmutableSamplers = nullptr};
    }
    const VkDescriptorSetLayoutCreateInfo set_info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                   .pNext = nullptr,
                                                   .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                                   .bindingCount = kBeginBindings,
                                                   .pBindings = bindings.data()};
    const VkPushConstantRange constants{
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT, .offset = 0, .size = sizeof(std::array<int32_t, 4>)};
    VkSamplerCreateInfo sampler_info{};
    sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler_info.magFilter = VK_FILTER_NEAREST;
    sampler_info.minFilter = VK_FILTER_NEAREST;
    sampler_info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateDescriptorSetLayout(device, &set_info, nullptr, &own.set_layout) != VK_SUCCESS ||
        vkCreateSampler(device, &sampler_info, nullptr, &own.sampler) != VK_SUCCESS) {
        *error = "the descriptor layout or the sampler";
        return false;
    }
    const VkPipelineLayoutCreateInfo layout_info{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                 .pNext = nullptr,
                                                 .flags = 0,
                                                 .setLayoutCount = 1,
                                                 .pSetLayouts = &own.set_layout,
                                                 .pushConstantRangeCount = 1,
                                                 .pPushConstantRanges = &constants};
    if (vkCreatePipelineLayout(device, &layout_info, nullptr, &own.layout) != VK_SUCCESS) {
        own.layout = VK_NULL_HANDLE;
        *error = "the pipeline layout";
        return false;
    }
    const CompiledShader compiled = compile_rt_glsl(RtShaderStage::kCompute, kBeginSource);
    if (!compiled.ok) {
        *error = "the inputs' shader doesn't compile: " + compiled.log;
        return false;
    }
    const VkShaderModuleCreateInfo module_info{.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                               .pNext = nullptr,
                                               .flags = 0,
                                               .codeSize = compiled.spirv.size() * sizeof(uint32_t),
                                               .pCode = compiled.spirv.data()};
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &module_info, nullptr, &module) != VK_SUCCESS) {
        *error = "vkCreateShaderModule failed";
        return false;
    }
    const VkComputePipelineCreateInfo info{.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                           .pNext = nullptr,
                                           .flags = 0,
                                           .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                     .pNext = nullptr,
                                                     .flags = 0,
                                                     .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                                                     .module = module,
                                                     .pName = "main",
                                                     .pSpecializationInfo = nullptr},
                                           .layout = own.layout,
                                           .basePipelineHandle = VK_NULL_HANDLE,
                                           .basePipelineIndex = -1};
    const VkResult made = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &own.begin);
    vkDestroyShaderModule(device, module, nullptr);
    if (made != VK_SUCCESS) {
        own.begin = VK_NULL_HANDLE;
        *error = "vkCreateComputePipelines failed";
        return false;
    }
    return true;
}

bool ensure_image(Backend& state, Image* image, VkFormat format, Extent extent, VkImageUsageFlags usage)
{
    if (image->image != VK_NULL_HANDLE && image->format == format && image->extent.width == extent.width &&
        image->extent.height == extent.height) {
        return true;
    }
    retire_image(state, image);
    const ImageRequest request{.format = format,
                               .aspect = VK_IMAGE_ASPECT_COLOR_BIT,
                               .extent = extent,
                               .levels = 1,
                               .samples = VK_SAMPLE_COUNT_1_BIT,
                               .usage = usage,
                               .alpha_one = false};
    if (!state.memory.create_image(request, image)) {
        return false;
    }
    image->resting = VK_IMAGE_LAYOUT_GENERAL;
    prepare_image(state, image);
    return true;
}

// The images the view's descriptor set holds (its inputs; round FL: the front layer's this view's too).
std::array<Image*, kLightInputCount> input_images()
{
    LightState& own = light_state();
    const std::size_t now = own.front_now;
    return {&own.visibility, &own.lamps,   &own.lamps_on, &own.depth_copy, &own.decals, &own.guides, &own.specular,
            &own.layer_material, &core::at(own.front_depth, now), &own.front_lamps,
            &core::at(own.front_sun, now), &own.front_specular};
}

// (round FL) The front layer's depth attachment: the view's depth surface's format, size and samples (the kept draws'
// pipelines draw into it as into the view's depth), samplable.
bool ensure_front_surface(Backend& state)
{
    LightState& own = light_state();
    const Surface* const depth = own.depth;
    Image* const depth_image = image_of_surface(own.depth);
    if (depth == nullptr || depth_image == nullptr) {
        return false;
    }
    Image& image = own.front.image;
    if (image.image != VK_NULL_HANDLE && image.format == depth_image->format &&
        image.extent.width == depth_image->extent.width && image.extent.height == depth_image->extent.height) {
        return true;
    }
    retire_image(state, &image);
    const ImageRequest request{.format = depth_image->format,
                               .aspect = depth_image->aspect,
                               .extent = depth_image->extent,
                               .levels = 1,
                               .samples = VK_SAMPLE_COUNT_1_BIT,
                               .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                               .alpha_one = false};
    if (!state.memory.create_image(request, &image)) {
        return false;
    }
    image.resting = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    prepare_image(state, &image);
    own.front.kind = SurfaceKind::kDepth;
    own.front.plan = depth->plan;
    own.front.d3d_format = depth->d3d_format;
    own.front.extent = depth->extent;
    own.front.samples = depth->samples;
    own.front.quality = depth->quality;
    return true;
}

// (round FL) The view's light inputs as set 1 (ff_uniforms.h kLightInputsSet): its frame slot's set when its images are
// the same, else a new one from the slot's pool (reset as its frame comes round - the slot's last frame is finished
// then). VK_NULL_HANDLE when it can't be made.
VkDescriptorSet light_view_set(Backend& state)
{
    LightState& own = light_state();
    const VkDevice device = state.context.device();
    SetSlot& slot = core::at(own.sets, state.frames.slot_index());
    if (slot.pool == VK_NULL_HANDLE) {
        const std::array<VkDescriptorPoolSize, 2> sizes{{
            {.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = kSetsPerFrame * (kLightInputCount - 1)},
            {.type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = kSetsPerFrame},
        }};
        const VkDescriptorPoolCreateInfo info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                              .pNext = nullptr,
                                              .flags = 0,
                                              .maxSets = kSetsPerFrame,
                                              .poolSizeCount = static_cast<uint32_t>(sizes.size()),
                                              .pPoolSizes = sizes.data()};
        if (vkCreateDescriptorPool(device, &info, nullptr, &slot.pool) != VK_SUCCESS) {
            slot.pool = VK_NULL_HANDLE;
            return VK_NULL_HANDLE;
        }
    }
    if (slot.frame != state.frames.frame()) {
        vkResetDescriptorPool(device, slot.pool, 0);
        slot.frame = state.frames.frame();
        slot.made.clear();
    }
    const std::array<Image*, kLightInputCount> images = input_images();
    static_assert(kLightVisibilityBinding == 0 && kLightLampsBinding == 1 && kLightLampsOnBinding == 2 &&
                      kLightDepthBinding == 3 && kLightDecalsBinding == 4 && kLightGuidesBinding == 5 &&
                      kLightSpecularBinding == 6 && kLightLayerBinding == 7 && kLightFrontDepthBinding == 8 &&
                      kLightFrontBinding == 9 && kLightFrontSunBinding == 10 && kLightFrontSpecularBinding == 11,
                  "the images in the bindings' order");
    std::array<VkImageView, kLightInputCount> views{};
    for (std::size_t i = 0; i < images.size(); ++i) {
        core::at(views, i) = core::at(images, i)->view;
    }
    for (const auto& [made_views, made_set] : slot.made) {
        if (made_views == views) {
            return made_set;
        }
    }
    const VkDescriptorSetLayout layout = state.pipelines.light_set_layout();
    const VkDescriptorSetAllocateInfo allocate{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                               .pNext = nullptr,
                                               .descriptorPool = slot.pool,
                                               .descriptorSetCount = 1,
                                               .pSetLayouts = &layout};
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (layout == VK_NULL_HANDLE || vkAllocateDescriptorSets(device, &allocate, &set) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    std::array<VkDescriptorImageInfo, kLightInputCount> infos{};
    std::array<VkWriteDescriptorSet, kLightInputCount> writes{};
    for (uint32_t i = 0; i < kLightInputCount; ++i) {
        const bool storage = i == kLightGuidesBinding;
        core::at(infos, i) = {.sampler = storage ? VK_NULL_HANDLE : own.sampler,
                              .imageView = core::at(views, i),
                              .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet& write = core::at(writes, i);
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = set;
        write.dstBinding = i;
        write.descriptorCount = 1;
        write.descriptorType = storage ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &core::at(infos, i);
    }
    vkUpdateDescriptorSets(device, kLightInputCount, writes.data(), 0, nullptr);
    slot.made.emplace_back(views, set);
    return set;
}

/// The view's input images (the colour target's size) and the pipeline that begins them made - before its first draw is
// kept: the kept draws are prepared with the inputs' descriptors. False: they couldn't be (reported once).
bool make_inputs(Backend& state)
{
    LightState& own = light_state();
    std::string error;
    Image* const colour = image_of_surface(own.target);
    constexpr VkImageUsageFlags kUsage =
        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (colour == nullptr || !ensure_objects(state, &error)) {
        own.failed = true;
        if (first_report(state, kReportFailed)) {
            get_log("vulkan: per-surface lighting couldn't be made (%s) - the passes draw over the colour as before",
                    error.empty() ? "its targets" : error.c_str());
        }
        return false;
    }
    const Extent extent{.width = colour->extent.width, .height = colour->extent.height};
    if (!ensure_image(state, &own.depth_copy, VK_FORMAT_R32_SFLOAT, extent,
                      VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT) ||
        // (round LD2b: read back too - thug2_vulkan_rt_lights_check works its expected pictures out from the inputs)
        !ensure_image(state, &own.visibility, kHdrFormat, extent, kUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
        // (round BIAS: written by a clear too - thug2_vulkan_rt_lights_check sets the lamps input to a known light)
        !ensure_image(state, &own.lamps, kHdrFormat, extent,
                      kUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
        !ensure_image(state, &own.lamps_on, kHdrFormat, extent, kUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
        !ensure_image(state, &own.specular, kHdrFormat, extent, kUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
        !ensure_image(state, &own.decals, kHdrFormat, extent,
                      kUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
        !ensure_image(state, &own.layer_material, kHdrFormat, extent,
                      kUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
        !ensure_image(
            state, &own.guides, VK_FORMAT_R32G32B32A32_UINT, extent,
            // (round EQUAL: written by a copy too - LaidDepthMode::kCheck puts them back between its two shadings)
            VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
        own.failed = true;
        if (first_report(state, kReportFailed)) {
            get_log("vulkan: per-surface lighting: its images couldn't be made - the passes draw over the colour as before");
        }
        return false;
    }
    // (round FL) the front layer's images: a new size starts without history
    const VkImage before = own.front_depth.front().image;
    bool front_made = ensure_front_surface(state);
    for (std::size_t k = 0; k < 2 && front_made; ++k) {
        front_made = ensure_image(state, &core::at(own.front_depth, k), VK_FORMAT_R32_SFLOAT, extent,
                                  kUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT) &&
                     ensure_image(state, &core::at(own.front_sun, k), kHdrFormat, extent,
                                  kUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    }
    // (round U1 LAYERS) layer 1's light inputs (the view's own inputs' formats)
    for (Image* image : {&own.front_lamps, &own.front_lamps_on, &own.front_specular, &own.front_visibility}) {
        front_made = front_made && ensure_image(state, image, kHdrFormat, extent,
                                                kUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    }
    if (!front_made) {
        own.failed = true;
        if (first_report(state, kReportFailed)) {
            get_log("vulkan: per-surface lighting: the front layer's images couldn't be made - the passes draw over the "
                    "colour as before");
        }
        return false;
    }
    if (own.front_depth.front().image != before) {
        own.front_lit = false;
    }
    own.front_now ^= 1U; // (this view's layer into the other images: the last one's is its history)
    own.front_history = own.front_lit;
    own.front_lit = false;
    own.view_set = light_view_set(state);
    if (own.view_set == VK_NULL_HANDLE) {
        if (first_report(state, kReportFailed + 0x30)) {
            get_log("vulkan: per-surface lighting: the light inputs' descriptor set couldn't be made - this view's passes "
                    "draw over the colour as before");
        }
        return false;
    }
    return true;
}

// Whether the view now begun can be lit per surface (asked at its first world draw: by then its targets are bound and
// the frame's scene is built) - its inputs' images made when it can.
bool view_can_be_lit(Backend& state)
{
    LightState& own = light_state();
    if (own.failed || !ray_tracing_running(state) || !state.linear_phase) {
        if (!own.failed && first_report(state, kReportNotRelit + 1)) {
            get_log("vulkan: per-surface lighting: a view not lit per surface (%s) - drawn as before",
                    state.linear_phase ? "no ray tracing" : "not in the linear frame");
        }
        return false;
    }
    Image* const colour = image_of_surface(own.target);
    Image* const depth = image_of_surface(own.depth);
    if (colour == nullptr || depth == nullptr || colour->format != kHdrFormat || colour->samples != VK_SAMPLE_COUNT_1_BIT ||
        depth->samples != VK_SAMPLE_COUNT_1_BIT || (depth->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) == 0 ||
        (depth->usage & VK_IMAGE_USAGE_SAMPLED_BIT) == 0 || depth->view == VK_NULL_HANDLE ||
        depth->extent.width < colour->extent.width || depth->extent.height < colour->extent.height) {
        if (first_report(state, kReportNotHere)) {
            get_log("vulkan: per-surface lighting: a view whose targets can't take it (multisampled, not the linear "
                    "frame, or no samplable depth) - its passes draw over the colour as before");
        }
        return false;
    }
    // (cel shading bands the light itself - its own path; round SKATERLIGHT: the one rule the objects' lights follow too -
    // rt_cel.h lit_per_surface; the targets were found single-sampled above)
    const bool can = current_scene(state).tlas != VK_NULL_HANDLE &&
                     rt::lit_per_surface(rt::cel_world(), rt::cel_settings().on, false);
    if (!can && first_report(state, kReportNotRelit)) {
        get_log("vulkan: per-surface lighting: a view not lit per surface (%s) - drawn as before",
                current_scene(state).tlas == VK_NULL_HANDLE ? "no scene to trace yet"
                : !rt::cel_world().relit                    ? "the level isn't relit"
                                                            : "cel shading");
    }
    // (round FL) the front layer is lit where ReSTIR GI publishes the frame's light list and cache (vulkan_front_layer.h)
    own.front_on = can && restir_gi_chosen(state);
    return can && make_inputs(state);
}

// The view's depth (or `depth`: round FL's front layer's) cleared to the far plane (as the draws' passes, its stencil
// isn't attached) - outside a pass.
void clear_depth(Backend& state, Image* depth = nullptr)
{
    if (depth == nullptr) {
        depth = image_of_surface(light_state().depth);
    }
    if (depth == nullptr || (depth->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) == 0) {
        return;
    }
    // (a pass of its own that clears the depth as it opens - the depth surfaces are attachments, not transfer targets)
    VkCommandBuffer commands = outside_pass(state);
    Memory::transition(commands, depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, true);
    VkRenderingAttachmentInfo depth_info{};
    depth_info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    depth_info.imageView = depth->attachment_view;
    depth_info.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth_info.resolveMode = VK_RESOLVE_MODE_NONE;
    depth_info.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth_info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depth_info.clearValue.depthStencil = {.depth = 1.0F, .stencil = 0};
    VkRenderingInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    info.renderArea = {.offset = {.x = 0, .y = 0}, .extent = {.width = depth->extent.width, .height = depth->extent.height}};
    info.layerCount = 1;
    info.pDepthAttachment = &depth_info;
    vkCmdBeginRendering(commands, &info);
    vkCmdEndRendering(commands);
    depth->used = state.frames.serial();
    state.bound = BoundState{};
}

// (round EQUAL) The view's depth copied into (`back`: from) its laid prefix (LightState::prefix_depth) - outside a
// pass. False where it can't be (the depth not copyable: the view's shading then falls back to the cleared depth).
bool copy_prefix_depth(Backend& state, bool back)
{
    LightState& own = light_state();
    Image* const depth = image_of_surface(own.depth);
    constexpr VkImageUsageFlags kBoth = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (depth == nullptr || (depth->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) == 0 || (depth->usage & kBoth) != kBoth ||
        depth->samples != VK_SAMPLE_COUNT_1_BIT) {
        return false;
    }
    Image& prefix = own.prefix_depth;
    if (prefix.image == VK_NULL_HANDLE || prefix.format != depth->format ||
        prefix.extent.width != depth->extent.width || prefix.extent.height != depth->extent.height) {
        if (back) {
            return false;
        }
        retire_image(state, &prefix);
        const ImageRequest request{.format = depth->format,
                                   .aspect = depth->aspect,
                                   .extent = depth->extent,
                                   .levels = 1,
                                   .samples = VK_SAMPLE_COUNT_1_BIT,
                                   .usage = kBoth,
                                   .alpha_one = false};
        if (!state.memory.create_image(request, &prefix)) {
            prefix = Image{};
            return false;
        }
        prefix.resting = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    }
    VkCommandBuffer commands = outside_pass(state);
    Image* const from = back ? &prefix : depth;
    Image* const into = back ? depth : &prefix;
    const VkImageLayout depth_was = depth->layout;
    Memory::transition(commands, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, true);
    Memory::transition(commands, into, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, true);
    const VkImageSubresourceLayers layers{
        .aspectMask = depth->aspect, .mipLevel = 0, .baseArrayLayer = 0, .layerCount = 1};
    const VkImageCopy region{.srcSubresource = layers,
                             .srcOffset = {.x = 0, .y = 0, .z = 0},
                             .dstSubresource = layers,
                             .dstOffset = {.x = 0, .y = 0, .z = 0},
                             .extent = {.width = depth->extent.width, .height = depth->extent.height, .depth = 1}};
    vkCmdCopyImage(commands, from->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, into->image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    Memory::transition(
        commands, depth,
        depth_was == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : depth_was, true);
    Memory::transition(commands, &prefix, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, true);
    const uint64_t serial = state.frames.serial();
    depth->used = serial;
    prefix.used = serial;
    state.bound = BoundState{};
    return true;
}

// Whether a kept draw's preparation still holds: prepared in this submission (a read-back mid-view submits the frame's
// work and starts the ring again).
bool prepared_now(const Backend& state, const KeptDraw& draw)
{
    return draw.ready && draw.prepared.serial == state.frames.serial();
}

// The textures the prepared draws sample put back in the layout their descriptors name (each was there when it was
// prepared; a texture drawn into or written since has moved) - outside a pass, before the draws.
void restore_sampled_layouts(Backend& state, const std::vector<KeptDraw>& kept)
{
    VkCommandBuffer commands = VK_NULL_HANDLE;
    for (const KeptDraw& draw : kept) {
        if (!prepared_now(state, draw)) {
            continue;
        }
        for (Image* image : draw.prepared.sampled) {
            if (image == nullptr || image->image == VK_NULL_HANDLE || image->layout == image->resting) {
                continue;
            }
            if (commands == VK_NULL_HANDLE) {
                commands = outside_pass(state);
            }
            Memory::transition(commands, image, image->resting);
        }
    }
}

// (round RG) The view's transparency layer made (the colour target's format and size) and cleared; false when it
// couldn't be (the transparencies then stay in the colour, as before). (Round RRLAYER) `layer`: that one, or the
// see-through surfaces' material over the guides (LightState::guide_over) - the same kind of image.
bool begin_layer(Backend& state, Surface* layer)
{
    LightState& own = light_state();
    const Image* const colour = image_of_surface(own.target);
    if (colour == nullptr || colour->samples != VK_SAMPLE_COUNT_1_BIT) {
        return false;
    }
    Image& image = layer->image;
    const Extent extent{.width = colour->extent.width, .height = colour->extent.height};
    constexpr VkImageUsageFlags kLayerUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                              VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                              VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!ensure_image(state, &image, colour->format, extent, kLayerUsage)) {
        return false;
    }
    layer->kind = SurfaceKind::kRenderTarget;
    layer->extent = extent;
    VkCommandBuffer commands = outside_pass(state);
    Memory::transition(commands, &image, VK_IMAGE_LAYOUT_GENERAL);
    const VkClearColorValue none{};
    const VkImageSubresourceRange all{
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .baseMipLevel = 0, .levelCount = 1, .baseArrayLayer = 0, .layerCount = 1};
    vkCmdClearColorImage(commands, image.image, VK_IMAGE_LAYOUT_GENERAL, &none, 1, &all);
    Memory::transition(commands, &image, VK_IMAGE_LAYOUT_GENERAL, true);
    image.used = state.frames.serial();
    return true;
}

// (round EQUAL) Why the view's shading can't be drawn over its laid depth (kLaidRefusals; 0: it can). Over the laid
// depth go the kept draws before the first that writes depth but isn't prepassed (LightState::unlaid_from - rt_water's
// water, an added or multiplied draw writing depth, a prepass refused; all of them when there is none): their laid
// depth is the prepass's over the prepassed draws among them - the view's depth itself, or a copy taken before that
// draw - which is the cleared-depth replay's depth once they are drawn, and a fragment of theirs off it one that replay
// hides or overwrites, while each prepassed one is emitted from its preparation (its depth then exactly the prepass's -
// the same vertex shader, invariant positions, the same dynamic states), each is tested LESS_EQUAL (a draw tested
// otherwise sees another depth) and nothing else wrote or cleared the view's depth meanwhile. With the same colour and
// depth then, the draws from that first one on are drawn as the cleared-depth replay draws them, each with its own test
// and write.
constexpr std::array<const char*, 5> kLaidRefusals{
    "", "the view's depth drawn into or cleared by a draw not kept", "a kept draw tested other than LESS_EQUAL",
    "the depth before a kept draw that writes depth but isn't prepassed couldn't be copied",
    "a prepassed draw recorded again (its preparation no longer holds)"};
uint32_t laid_depth_refused(const Backend& state, const std::vector<KeptDraw>& kept)
{
    const LightState& own = light_state();
    if (own.depth_foreign) {
        return 1;
    }
    if (own.unlaid_from < kept.size() && !own.prefix_taken) {
        return 3;
    }
    for (std::size_t i = 0; i < std::min(kept.size(), own.unlaid_from); ++i) {
        const KeptDraw& draw = core::at(kept, i);
        if (draw.block.render_state(GpuRenderState::kZEnable) != 0 &&
            draw.block.render_state(GpuRenderState::kZFunc) != gpu_value::kCompareLessEqual) {
            return 2;
        }
        if (draw.prepassed && !prepared_now(state, draw)) {
            return 4;
        }
    }
    return 0;
}

// (round EQUAL, kCheck) The bytes a pixel of the images the comparison copies (0: a format it doesn't take).
uint32_t texel_bytes(VkFormat format)
{
    constexpr uint32_t kFour = 4;
    constexpr uint32_t kEight = 8;
    constexpr uint32_t kSixteen = 16;
    switch (format) {
    case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R32G32_SFLOAT:
    case VK_FORMAT_R32G32_UINT:
        return kEight;
    case VK_FORMAT_R32G32B32A32_SFLOAT:
    case VK_FORMAT_R32G32B32A32_UINT:
        return kSixteen;
    case VK_FORMAT_R16G16_SFLOAT:
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
    case VK_FORMAT_R32_SFLOAT:
        return kFour;
    default:
        return 0;
    }
}

// (kCheck) The images the two shadings write and the comparison copies: the colour, the motion, the guides (null: not
// written this view, or not copyable).
std::array<Image*, 3> check_images(Backend& state)
{
    LightState& own = light_state();
    const auto copyable = [](Image* image) {
        constexpr VkImageUsageFlags kBoth = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        return image != nullptr && image->image != VK_NULL_HANDLE && (image->usage & kBoth) == kBoth &&
                       image->samples == VK_SAMPLE_COUNT_1_BIT && texel_bytes(image->format) != 0
                   ? image
                   : nullptr;
    };
    Image* const motion =
        state.motion.image.image != VK_NULL_HANDLE && !state.motion.fresh ? &state.motion.image : nullptr;
    Image* const guides = own.guides_frame == state.frames.serial() ? &own.guides : nullptr;
    return {copyable(image_of_surface(own.target)), copyable(motion), copyable(guides)};
}

// (kCheck) Its buffer made for the images (false: it can't be, or a comparison still waits for the device).
bool check_begin(Backend& state, const std::array<Image*, 3>& images)
{
    LaidCheck& check = light_state().check;
    if (check.pending || images.front() == nullptr) {
        return false;
    }
    VkDeviceSize part = 0;
    for (std::size_t i = 0; i < images.size(); ++i) {
        const Image* const image = core::at(images, i);
        const uint32_t texel = image != nullptr ? texel_bytes(image->format) : 0U;
        core::at(check.texels, i) = texel;
        core::at(check.bytes, i) =
            image != nullptr ? VkDeviceSize{image->extent.width} * image->extent.height * texel : 0U;
        part += core::at(check.bytes, i);
    }
    if (check.buffer.buffer == VK_NULL_HANDLE || check.part != part) {
        retire_buffer(state, &check.buffer);
        check.part = 0;
        if (!state.memory.create_buffer(part * 3, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                        BufferPlace::kReadBack, &check.buffer)) {
            check.buffer = DeviceBuffer{};
            return false;
        }
        check.part = part;
    }
    return true;
}

// (kCheck) The images copied into (or, `back`, from) the buffer's copy `copy` (0: before the shading, 1: over the laid
// depth, 2: over the cleared depth) - outside a pass, each left in its layout.
void check_transfer(Backend& state, const std::array<Image*, 3>& images, uint32_t copy, bool back)
{
    LaidCheck& check = light_state().check;
    VkCommandBuffer commands = outside_pass(state);
    VkDeviceSize offset = check.part * copy;
    for (std::size_t i = 0; i < images.size(); ++i) {
        Image* const image = core::at(images, i);
        if (image == nullptr) {
            continue;
        }
        const VkImageLayout was = image->layout;
        const VkBufferImageCopy region{
            .bufferOffset = offset,
            .bufferRowLength = 0,
            .bufferImageHeight = 0,
            .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                 .mipLevel = 0,
                                 .baseArrayLayer = 0,
                                 .layerCount = 1},
            .imageOffset = {.x = 0, .y = 0, .z = 0},
            .imageExtent = {.width = image->extent.width, .height = image->extent.height, .depth = 1}};
        if (back) {
            Memory::transition(commands, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, true);
            vkCmdCopyBufferToImage(commands, check.buffer.buffer, image->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                   &region);
        } else {
            Memory::transition(commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, true);
            vkCmdCopyImageToBuffer(commands, image->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, check.buffer.buffer, 1,
                                   &region);
        }
        Memory::transition(commands, image, was == VK_IMAGE_LAYOUT_UNDEFINED ? image->resting : was, true);
        image->used = state.frames.serial();
        offset += core::at(check.bytes, i);
    }
    const VkMemoryBarrier copied{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                 .pNext = nullptr,
                                 .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                                 .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                                                  VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &copied, 0, nullptr, 0,
                         nullptr);
    state.bound = BoundState{};
}

// (kCheck) A comparison whose submission the device has finished: the two shadings' pixels compared (the colour and
// motion; the guides apart), counted and the first differences told.
void check_compare(Backend& state)
{
    LightState& own = light_state();
    LaidCheck& check = own.check;
    if (!check.pending || state.frames.completed() < check.serial) {
        return;
    }
    check.pending = false;
    vmaInvalidateAllocation(state.memory.allocator(), check.buffer.allocation, 0, VK_WHOLE_SIZE);
    const std::span<const uint8_t> all(static_cast<const uint8_t*>(check.buffer.mapped),
                                       static_cast<std::size_t>(check.buffer.bytes));
    std::array<uint64_t, 3> differing{};
    std::array<uint64_t, 3> first{};
    VkDeviceSize offset = 0;
    for (std::size_t i = 0; i < check.bytes.size(); ++i) {
        const VkDeviceSize bytes = core::at(check.bytes, i);
        const uint32_t texel = core::at(check.texels, i);
        if (bytes == 0 || texel == 0) {
            continue;
        }
        const std::span<const uint8_t> laid =
            all.subspan(static_cast<std::size_t>(check.part + offset), static_cast<std::size_t>(bytes));
        const std::span<const uint8_t> cleared =
            all.subspan(static_cast<std::size_t>((check.part * 2) + offset), static_cast<std::size_t>(bytes));
        for (std::size_t at = 0; at + texel <= laid.size(); at += texel) {
            if (std::memcmp(laid.subspan(at, texel).data(), cleared.subspan(at, texel).data(), texel) != 0) {
                if (core::at(differing, i)++ == 0) {
                    core::at(first, i) = at / texel;
                }
            }
        }
        offset += bytes;
    }
    ++own.laid_stats.checked;
    own.laid_stats.colour_differing += core::at(differing, 0) + core::at(differing, 1);
    own.laid_stats.guides_differing += core::at(differing, 2);
    if (differing != std::array<uint64_t, 3>{} || own.laid_stats.checked <= 2 ||
        own.laid_stats.checked % kLaidLogEvery == 0) {
        const auto pixels = [&check](std::size_t image) {
            return static_cast<unsigned long long>(
                core::at(check.texels, image) != 0 ? core::at(check.bytes, image) / core::at(check.texels, image) : 0);
        };
        get_log("vulkan: per-surface lighting: the laid depth checked (view %llu; %llu / %llu / %llu pixels compared): "
                "%llu colour, %llu motion, %llu guides pixels differ from the cleared depth's shading (first at %llu / "
                "%llu "
                "/ %llu); %llu views checked, %llu colour or motion and %llu guides pixels differing in all",
                static_cast<unsigned long long>(own.laid_stats.checked), pixels(0), pixels(1), pixels(2),
                static_cast<unsigned long long>(core::at(differing, 0)),
                static_cast<unsigned long long>(core::at(differing, 1)),
                static_cast<unsigned long long>(core::at(differing, 2)),
                static_cast<unsigned long long>(core::at(first, 0)),
                static_cast<unsigned long long>(core::at(first, 1)),
                static_cast<unsigned long long>(core::at(first, 2)),
                static_cast<unsigned long long>(own.laid_stats.checked),
                static_cast<unsigned long long>(own.laid_stats.colour_differing),
                static_cast<unsigned long long>(own.laid_stats.guides_differing));
    }
}

// The kept draws shaded in their order with the view's light inputs: each prepared one emitted as prepared, the others
// recorded again from their state blocks with render_pc's per-draw state named for each (and put back after).
void draw_kept(Backend& state)
{
    LightState& own = light_state();
    record_prepass_now(state); // (round CPU2: never left behind the shading)
    std::vector<KeptDraw> kept;
    kept.swap(own.kept);
    own.kept_reads.clear();
    own.last_reads = {};
    restore_sampled_layouts(state, kept);
    check_compare(state); // (round EQUAL, kCheck: a comparison the device has finished)
    // (round EQUAL - the full depth prepass and an EQUAL-tested base pass: UE's DDM_AllOpaque prepass with masked
    // materials, its base pass's "masked early-Z") The prepass's depth kept: each prepassed draw is drawn where its
    // fragment is at that depth - compare EQUAL, no depth write, its test declared before its shader (kDepthLaid) - so
    // a hidden fragment never runs the light model; the draws that write no depth keep their own test against it. Since
    // round SKIN a blended draw that writes depth is drawn wholly where its prepass kept it and nothing elsewhere, so
    // that depth is the final depth of the replay over a cleared depth below, and a fragment off it one that replay hid
    // or overwrote: the same picture (kCheck draws both and compares them). Where it can't be exact
    // (laid_depth_refused) - and with LaidDepthMode::kOff - the depth is cleared and the draws are made again as the
    // game made them, each with its own depth test and write, in its order.
    const bool may_lay =
        own.laid_mode != LaidDepthMode::kOff && !kept.empty() && image_of_surface(own.depth) != nullptr;
    uint32_t refused = may_lay ? laid_depth_refused(state, kept) : 0U;
    // (the laid depth of the draws before the first that writes depth but isn't prepassed: the copy taken before it,
    // put back into the view's depth)
    const std::size_t laid_until = std::min(kept.size(), own.unlaid_from);
    if (may_lay && refused == 0U && laid_until < kept.size() && !copy_prefix_depth(state, true)) {
        refused = 3;
    }
    const bool laid = may_lay && refused == 0U;
    if (!kept.empty()) {
        if (laid) {
            ++own.laid_stats.laid;
            own.laid_stats.laid_draws += laid_until;
            own.laid_stats.kept_draws += kept.size();
        } else {
            ++own.laid_stats.cleared;
        }
    }
    if (refused != 0U) {
        ++own.laid_stats.fallback;
        if (first_report(state, kReportLaid + refused)) {
            get_log("vulkan: per-surface lighting: a view shaded over the cleared depth, not its laid depth: %s",
                    core::at(kLaidRefusals, refused));
        }
    }
    const std::array<Image*, 3> checked =
        laid && own.laid_mode == LaidDepthMode::kCheck ? check_images(state) : std::array<Image*, 3>{};
    const bool check = laid && own.laid_mode == LaidDepthMode::kCheck && check_begin(state, checked);
    if (check) {
        check_transfer(state, checked, 0, false); // (what was there before the shading)
    }
    if (!kept.empty() && !laid) {
        clear_depth(state);
    }
    // (round RG) Under Ray Reconstruction the transparencies are drawn last, into its transparency layer (NVIDIA's DLSS-RR
    // Integration Guide 3.4.10, "Transparency Overlay": particles and other transparent effects rendered into a buffer
    // of their own instead of the input colour - upscaled, not denoised, and laid over the denoised picture). A glow's
    // or a haze card's light is no surface's lit by the guides' albedo, and denoised as one it was taken for noise
    // (Training's far hall: black blotches with burning edges round the hanging lights and their light shafts). Drawn
    // after every surface, against their whole depth, in their own order - the layer is laid over everything, as Ray
    // Reconstruction composes it. (Round RRLAYER) Not the see-through surfaces the front layer lights (front_surface:
    // glass, nets, grilles): RR lays its layer over each output frame as given, at the frame's jitter, with no history -
    // they are drawn in the colour in their place, their material over the guides (guide_over, below).
    // (round SUBPIX) and the listed emitters' splat - their directly seen share the draws leave out (vulkan_restir_di.h
    // restir_splat_into_layer): laid into the layer first, under the transparencies drawn over it
    const bool splat = ray_reconstruction_active() && restir_splat_pending(state);
    // (round RRLAYER) the see-through surfaces the front layer lights (front_surface) drawn in the colour, in their place
    const bool layered = (ray_reconstruction_active() || own.layer_forced) &&
                         (splat || std::ranges::any_of(kept, in_transparency_layer)) && begin_layer(state, &own.layer);
    if (layered && splat) {
        (void)restir_splat_into_layer(state, &own.layer.image);
    }
    const bool any_recorded = layered || ((ray_reconstruction_active() || own.guides_forced) &&
                                          std::ranges::any_of(kept, front_surface)) ||
                              std::ranges::any_of(kept, [&state](const KeptDraw& draw) {
                                  return !prepared_now(state, draw);
                              });
    const CelSourceNamed cel_before = any_recorded ? cel_source_now() : CelSourceNamed{};
    const bool ground_before = surface_trail::current_ground();
    const bool character_before = surface_trail::current_character();
    const GpuTexture* const water_before = water::current_texture();
    const uint32_t material_before = water::current_material();
    const water::WaterBody body_before = water::current_body();
    const bool waves_before = water::current_waves();
    const MotionSourceState motion_before = state.motion.source;
    own.role = SurfaceDrawRole::kShaded;
    const auto record_again = [&state, &own](const KeptDraw& draw) {
        cel_source_put(draw.cel);
        surface_trail::set_current_ground(draw.ground);
        surface_trail::set_current_character(draw.character);
        water::set_current(draw.water_texture, draw.water_material);
        water::set_current_body(draw.water_body);
        water::set_current_waves(draw.water_waves);
        state.motion.source = draw.motion;
        own.particle_now = draw.particle;
        (void)record_draw(state, draw.block, draw.call);
        own.particle_now = false;
        ++own.stats.recorded;
    };
    // (round CPU2) the prepared draws between two recorded again emitted as a run - recorded in parallel (emit_draws), in
    // the same order as one by one
    std::vector<DrawEmission>& run = own.emissions;
    run.clear();
    const auto emit_run = [&state, &run] {
        emit_draws(state, run);
        run.clear();
    };
    const auto shade = [&](bool over_laid) {
        std::size_t index = 0;
        // (round RR5) The blended depth-writing draws' parts a half or under (round RR2's second emissions) are drawn
        // together: held back until the next draw that writes no depth - a blended draw the game laid over what it
        // had drawn so far, so over them too - or the view's last draw. Each is blended over the surface behind it
        // without writing depth, so nothing that writes depth depends on when it is drawn, and a kept surface drawn
        // later behind one is now under it, as the game had it (in its place, that surface's EQUAL-tested fragments
        // overwrote the part). Drawn in place, each second emission stood between draws whose fragments trace: two
        // pipelines alternating some 500 times a view at Slam City Jam's hall (265 such draws), and the device paid
        // by the switch - 2.4 of the pass's 4.0 ms there at 1280x720 and 2.9 of the frame's 16.1 (measured in one
        // launch by rt dev coverage_under_order: in place 3.96 ms, together 1.58; all at the view's end 1.60).
        std::vector<DrawEmission>& later = own.under_emissions;
        later.clear();
        const auto emit_under = [&own, &run, &later] {
            if (!later.empty()) {
                ++own.stats.under_groups;
                run.insert(run.end(), later.begin(), later.end());
                later.clear();
            }
        };
        const uint32_t order = rt::dev::count(rt::dev::Key::kCoverageUnderOrder, 2);
        for (const KeptDraw& draw : kept) {
            const bool before_unlaid = index++ < laid_until;
            if (layered && in_transparency_layer(draw)) {
                continue;
            }
            if (order == 2 && (draw.block.render_state(GpuRenderState::kZEnable) == 0 ||
                               draw.block.render_state(GpuRenderState::kZWriteEnable) == 0)) {
                emit_under();
            }
            ++own.stats.shaded;
            if (prepared_now(state, draw)) {
                // (round EQUAL) a prepassed draw over its laid depth: tested EQUAL, writing none (its own pipeline when
                // the laid one isn't made yet - the same picture, its test after its shader)
                const bool at_laid = over_laid && draw.prepassed && before_unlaid;
                // ... and (round EQUAL) one that writes no depth with its own test declared before its shader (exact:
                // the same test before or after a shader that writes no depth) - its hidden fragments (glass, glows,
                // particles, overlays tracing their own sun) never shaded
                const bool early = at_laid || (over_laid && !draw.prepassed && draw.laid != VK_NULL_HANDLE);
                run.push_back({.draw = &draw.prepared,
                               .how = {.pipeline = early ? draw.laid : VK_NULL_HANDLE, .depth_laid = at_laid}});
                // (round RR2 - engine/gfx/rt_coverage.h) an alpha-blended draw that writes depth: the pixels it keeps
                // above; its part a half or under over what is shaded behind it (the game drew such a surface blended
                // over what it had drawn) - (round RR5) with the view's other such parts, above
                if ((draw.prepared.key.shaders.fragment.light & kLightDepthHalf) != 0U) {
                    ++own.stats.covering;
                    if (draw.under != VK_NULL_HANDLE) {
                        ++own.stats.under;
                        later.push_back({.draw = &draw.prepared, .how = {.pipeline = draw.under, .depth_kept = true}});
                        if (order == 0) {
                            emit_under();
                        }
                    }
                }
                continue;
            }
            emit_run();
            record_again(draw);
        }
        emit_under();
        emit_run();
    };
    shade(laid);
    if (check) {
        // (kCheck) the laid depth's shading copied, what was there before put back, and the view shaded again over the
        // cleared depth as before - the picture kept; the two compared once the device is done (check_compare)
        check_transfer(state, checked, 1, false);
        check_transfer(state, checked, 0, true);
        clear_depth(state);
        shade(false);
        check_transfer(state, checked, 2, false);
        own.check.pending = true;
        own.check.serial = state.frames.serial();
    }
    // (round RRLAYER) The see-through surfaces drawn in the colour (front_surface) laid over the guides: recorded again into
    // guide_over with the transparency layer's "over" blend (PipelineKey::layer: premultiplied, its alpha their coverage),
    // each fragment's colour its material's albedo (kLightGuides with kLightFront - ff_shaders.cpp): the upscaler's guides
    // become the composite the colour holds - the surface behind x (1 - coverage) + theirs (vulkan_upscale.cpp prepare) -
    // as the decals' composite is the surface's (round DECAL), so Ray Reconstruction resolves one surface there.
    const bool guided = (ray_reconstruction_active() || own.guides_forced) && std::ranges::any_of(kept, front_surface) &&
                        begin_layer(state, &own.guide_over);
    if (guided) {
        Surface* const colour = core::at(state.targets, 0);
        core::at(state.targets, 0) = &own.guide_over;
        state.bound = BoundState{};
        own.in_layer = true;
        own.in_guides = true;
        own.layer_early = laid;
        for (KeptDraw& draw : kept) {
            if (front_surface(draw)) {
                ++own.stats.guided;
                record_again(draw);
            }
        }
        own.in_layer = false;
        own.in_guides = false;
        own.layer_early = false;
        (void)outside_pass(state);
        core::at(state.targets, 0) = colour;
        state.bound = BoundState{};
        own.guide_over_frame = state.frames.serial();
    }
    if (layered) {
        // into the layer, recorded again for its target (no motion attachment there: what they cover is the layer's
        // alpha, not the reactive mask's) with its alpha blend (vulkan_pipelines.h PipelineKey::layer)
        Surface* const colour = core::at(state.targets, 0);
        core::at(state.targets, 0) = &own.layer;
        state.bound = BoundState{};
        own.in_layer = true;
        own.layer_early = laid; // (round EQUAL: their depth tests before their shaders - surface_light_finish)
        for (KeptDraw& draw : kept) {
            if (in_transparency_layer(draw)) {
                ++own.stats.shaded;
                ++own.stats.layered;
                record_again(draw);
            } else if (front_surface(draw)) {
                // (round RRLAYER) a see-through surface drawn in the colour hides, by its alpha, what the layer holds
                // behind it so far (the emitters' splat, a particle drawn before it): kLayerBehind - its albedo variant,
                // its colour unused
                own.in_guides = true;
                own.layer_behind = true;
                record_again(draw);
                own.in_guides = false;
                own.layer_behind = false;
            }
        }
        own.in_layer = false;
        own.layer_early = false;
        (void)outside_pass(state); // (the layer's pass ended)
        core::at(state.targets, 0) = colour;
        state.bound = BoundState{};
        own.layer_frame = state.frames.serial();
    }
    own.role = SurfaceDrawRole::kAsItComes;
    for (DeviceBuffer& copy : own.kept_buffers) {
        retire_buffer(state, &copy); // (freed once this frame's submission is done)
    }
    own.kept_buffers.clear();
    if (any_recorded) {
        cel_source_put(cel_before);
        surface_trail::set_current_ground(ground_before);
        surface_trail::set_current_character(character_before);
        water::set_current(water_before, material_before);
        water::set_current_body(body_before);
        water::set_current_waves(waves_before);
        state.motion.source = motion_before;
    }
    kept.clear();
    if (own.kept.empty()) {
        own.kept.swap(kept); // (the vector's storage kept for the next view)
    }
    own.unlaid_from = SIZE_MAX; // (round EQUAL: the view's)
    own.prefix_taken = false;
}

// (round DECAL - UE's DBuffer decals) The see-through overlays lit per pixel (kLightLayer: painted shadows, grime, stains
// - blended by their alpha, writing no depth) laid into the material layers of the surfaces they lie on, before the
// shading: each kept draw emitted from its own preparation with its laying variant (kLightLayerWrite: where it lies on
// the inputs' surface - the layer test, kLayerLift - its albedo, roughness and F0 x its alpha over the decals' inputs,
// the rest kept x (1 - alpha); nothing elsewhere) into a pass of the two inputs alone (PipelineKey::dbuffer: DBuffer's
// blend - each over the last, as the decals' pass lays its marks), in the game's order. The surface under it is then
// shaded once with the composite material - by the light inputs made for it - and writes Ray Reconstruction's guides
// from it; the overlay's shaded draw discards those fragments (kLightLayer). Outside a pass, after the decals' pass.
void lay_layers(Backend& state)
{
    LightState& own = light_state();
    const auto laid = [&state](const KeptDraw& draw) {
        return prepared_now(state, draw) && (draw.prepared.key.shaders.fragment.light & kLightLayer) != 0U;
    };
    if (own.decals.image == VK_NULL_HANDLE || own.layer_material.image == VK_NULL_HANDLE ||
        own.decals.format != own.layer_material.format || std::ranges::none_of(own.kept, laid)) {
        return;
    }
    restore_sampled_layouts(state, own.kept);
    VkCommandBuffer commands = outside_pass(state);
    std::array<Image*, 2> layers{&own.decals, &own.layer_material};
    std::array<VkRenderingAttachmentInfo, 2> attachments{};
    for (std::size_t i = 0; i < layers.size(); ++i) {
        Image* const image = core::at(layers, i);
        Memory::transition(commands, image, VK_IMAGE_LAYOUT_GENERAL, true);
        VkRenderingAttachmentInfo& info = core::at(attachments, i);
        info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        info.imageView = image->attachment_view != VK_NULL_HANDLE ? image->attachment_view : image->view;
        info.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        info.resolveMode = VK_RESOLVE_MODE_NONE;
        info.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    }
    VkRenderingInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rendering.renderArea = {.offset = {.x = 0, .y = 0},
                            .extent = {.width = own.decals.extent.width, .height = own.decals.extent.height}};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = static_cast<uint32_t>(attachments.size());
    rendering.pColorAttachments = attachments.data();
    vkCmdBeginRendering(commands, &rendering);
    state.bound = BoundState{};
    uint64_t drawn = 0;
    for (const KeptDraw& draw : own.kept) {
        if (!laid(draw)) {
            continue;
        }
        PipelineKey key = draw.prepared.key;
        FragmentKey& fragment = key.shaders.fragment;
        fragment.light = static_cast<uint8_t>((fragment.light & ~(kLightGuides | kLightFront)) | kLightLayerWrite);
        fragment.surface = static_cast<uint8_t>(fragment.surface & ~kSurfaceSunTraced); // (round SKIN2: it lights nothing)
        fragment.motion = 0;
        key.motion = 0;
        key.layer = 0;
        key.dbuffer = 1;
        key.colour_format = static_cast<uint32_t>(own.decals.format);
        key.depth_format = static_cast<uint32_t>(VK_FORMAT_UNDEFINED);
        key.samples = 1;
        key.blend = 0;
        key.source_blend = 0;
        key.dest_blend = 0;
        key.blend_operation = 0;
        key.write_mask = 0x0F;
        std::string error;
        const VkPipeline pipeline = state.pipelines.pipeline(key, &error);
        if (pipeline == VK_NULL_HANDLE) {
            if (first_report(state, kReportFailed + 0x40)) {
                get_log("vulkan: per-surface lighting: a layer's laying pipeline couldn't be made (%s) - drawn as before "
                        "where it lies: %s",
                        error.c_str(), describe(key.shaders.fragment).c_str());
            }
            continue;
        }
        emit_draw(state, draw.prepared, {.pipeline = pipeline, .light_inputs = true, .caller_pass = true});
        ++drawn;
    }
    vkCmdEndRendering(commands);
    state.bound = BoundState{};
    // (the layers' writes read by the shading's draws - and its guides - as the decals' pass's are)
    const VkMemoryBarrier written{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                  .pNext = nullptr,
                                  .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                                  .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                                   VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         0, 1, &written, 0, nullptr, 0, nullptr);
    const uint64_t serial = state.frames.serial();
    own.decals.used = serial;
    own.layer_material.used = serial;
    own.stats.laid += drawn;
}

bool begin_inputs(Backend& state);

// (round VEIL) This view's forward local lights (LightState::forward_lights): ReSTIR DI's picks of this frame
// (vulkan_light_list.h restir_forward_local_lights), the frame's count and pre-exposure - read by the shading's draws.
void write_forward_lights(Backend& state, VkCommandBuffer commands)
{
    LightState& own = light_state();
    if (own.forward_lights.buffer == VK_NULL_HANDLE) {
        return; // (no draw asked for it: no see-through fragment traces this view)
    }
    ForwardLocalLights lights = restir_forward_local_lights(state);
    // (round LEFTOVER) rt_lights' passes tier without ReSTIR GI - no pass made the local group's pool this frame: the
    // see-through fragments' lamps (ff_shaders.cpp kSurfaceLampsGlsl) took none. The list and its pool are made here
    // for them (restir_local_lights - the same lights, the same pool ReSTIR DI and GI sample), while the lamps pass owns
    // the lamps (lamps_drawn: else the light store holds their light). One light in both tiers.
    if (core::at(lights.pool, 2) == 0U && rt::lamps_drawn() > 0.0F) {
        RestirLocalLights local;
        if (restir_local_lights(state, commands, scene_lighting(false, true), &local)) {
            lights = restir_forward_local_lights(state);
        }
    }
    std::array<uint32_t, kForwardLightsWords> words{};
    std::copy(lights.pool.begin(), lights.pool.end(), words.begin());
    std::copy(lights.grid.begin(), lights.grid.end(), words.begin() + 4);
    std::copy(lights.lamps.begin(), lights.lamps.end(), words.begin() + 8);
    core::at(words, 12) = light_sequence_frame(state); // (round LD2b: the light passes' sequence)
    core::at(words, 13) = std::bit_cast<uint32_t>(rt::frame_pre_exposure());
    // (round DEPTH) ReSTIR GI's list as it lit this view: the sky and the radiance cache - the indirect light the rest of
    // the view has, for the fragments that read neither the inputs nor the front layer (ff_shaders.cpp kSurfaceIndirectGlsl)
    const auto address = [&state](VkBuffer buffer) {
        const VkBufferDeviceAddressInfo info{.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .pNext = nullptr, .buffer = buffer};
        return vkGetBufferDeviceAddress(state.context.device(), &info);
    };
    const auto put = [&words](std::size_t at, VkDeviceAddress a) {
        core::at(words, at) = static_cast<uint32_t>(a & 0xFFFFFFFFULL);
        core::at(words, at + 1) = static_cast<uint32_t>(a >> 32U);
    };
    // (round BIND) the scene's tables - the geometry table and the TLAS instances - as every light ray reads them (the
    // cut-outs' alpha, the seen-through surfaces' share, a bounce's hit): with or without ReSTIR GI
    const SceneView scene = current_scene(state);
    if (scene.geometry != VK_NULL_HANDLE && scene.instances_address != 0) {
        put(38, scene.instances_address);
        core::at(words, 40) = scene.instances;
        put(41, address(scene.geometry));
        core::at(words, 52) = 1U;
    }
    FrameLightList list;
    if (restir_gi_frame_lights(state, &list) && list.cache != VK_NULL_HANDLE && list.sky_cells != VK_NULL_HANDLE &&
        list.sky_alias != VK_NULL_HANDLE && list.table != VK_NULL_HANDLE && list.emitters != VK_NULL_HANDLE &&
        list.lamps != VK_NULL_HANDLE && list.membership != VK_NULL_HANDLE && list.slots != VK_NULL_HANDLE &&
        core::at(words, 52) != 0U) {
        put(16, address(list.sky_cells));
        put(18, address(list.sky_alias));
        put(20, address(list.cache));
        core::at(words, 22) = 1U;
        core::at(words, 23) = list.cache_on ? 1U : 0U;
        for (std::size_t k = 0; k < 3; ++k) {
            core::at(words, 24 + k) = std::bit_cast<uint32_t>(core::at(list.eye, k));
        }
        core::at(words, 27) = std::bit_cast<uint32_t>(list.cache_cells);
        core::at(words, 28) = std::bit_cast<uint32_t>(list.sky_dist);
        put(29, address(list.table));
        // (round BIND) the rest of the list - a miss of the cache traces the bounce on (vulkan_light_list.h
        // light_bounce_glsl: its hit lit by light_sample, as the front layer's): the emitters, the instances' first
        // triangles, the triangles' places, the entries, the disc; and the pool's share of the list's picks as GI read
        // it (light_sample's LL_POOL_SHARE - the local lights' own sampling, kSurfaceLampsGlsl, reads no share)
        put(32, address(list.emitters));
        put(34, address(list.membership));
        put(36, address(list.slots));
        core::at(words, 43) = list.entries;
        for (std::size_t k = 0; k < 4; ++k) {
            core::at(words, 44 + k) = std::bit_cast<uint32_t>(core::at(list.sun, k));
            core::at(words, 48 + k) = std::bit_cast<uint32_t>(core::at(list.sun_radiance, k));
        }
        if (core::at(list.pool, 2) != 0U && core::at(words, 2) != 0U && core::at(list.pool, 0) == core::at(words, 0) &&
            core::at(list.pool, 1) == core::at(words, 1)) { // (the same pool: ReSTIR DI's, this frame's)
            core::at(words, 3) = core::at(list.pool, 3);
        }
    }
    vkCmdUpdateBuffer(commands, own.forward_lights.buffer, 0, sizeof(words), words.data());
    // (the words, and the picks ReSTIR DI's compute passes wrote, read by the draws' fragments)
    const VkMemoryBarrier written{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                  .pNext = nullptr,
                                  .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                                  .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &written, 0, nullptr, 0, nullptr);
}

// A view's leftovers shaded (a view that ended without its opaque_drawn): its inputs begun - nothing traced, no lamps,
// no decals - and its draws shaded with them.
void flush(Backend& state)
{
    LightState& own = light_state();
    record_prepass_now(state); // (round CPU2)
    if (!own.kept.empty()) {
        if (first_report(state, kReportLeftOver)) {
            get_log("vulkan: per-surface lighting: a view's kept draws shaded without their passes' inputs (the view ended "
                    "before its opaque world was told)");
        }
        if (own.phase == Phase::kKeeping) {
            (void)begin_inputs(state);
        }
        VkCommandBuffer commands = outside_pass(state);
        for (Image* image : input_images()) {
            Memory::transition(commands, image, VK_IMAGE_LAYOUT_GENERAL, true);
        }
        state.bound = BoundState{};
        lay_layers(state); // (round DECAL: the overlays that discard where they lie on a surface laid in it)
        draw_kept(state);
    }
    own.phase = Phase::kIdle;
    own.inputs = {};
    own.decided = false;
    own.on = false;
}

// ViewOrder::kSurfaceInputs: the inputs begun from the prepass's depth.
bool begin_inputs(Backend& state)
{
    LightState& own = light_state();
    Image* const colour = image_of_surface(own.target);
    Image* const depth = image_of_surface(own.depth);
    if (colour == nullptr || depth == nullptr || own.begin == VK_NULL_HANDLE || own.visibility.image == VK_NULL_HANDLE) {
        return false;
    }
    const Extent extent{.width = own.visibility.extent.width, .height = own.visibility.extent.height};
    const uint32_t left = std::min(core::at(own.view.rect, 0), extent.width);
    const uint32_t top = std::min(core::at(own.view.rect, 1), extent.height);
    const uint32_t width = std::min(core::at(own.view.rect, 2), extent.width - left);
    const uint32_t height = std::min(core::at(own.view.rect, 3), extent.height - top);
    VkCommandBuffer commands = outside_pass(state);
    Memory::transition(commands, depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    for (Image* image : input_images()) {
        Memory::transition(commands, image, VK_IMAGE_LAYOUT_GENERAL, true);
    }
    for (Image* image : {&own.front_lamps_on, &own.front_specular, &own.front_visibility}) {
        Memory::transition(commands, image, VK_IMAGE_LAYOUT_GENERAL, true);
    }
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.begin);
    const VkDescriptorImageInfo depth_info{
        .sampler = own.sampler, .imageView = depth->view, .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    const std::size_t now = own.front_now;
    const std::array<VkDescriptorImageInfo, kBeginBindings - 1> storage{{
        {.sampler = VK_NULL_HANDLE, .imageView = own.depth_copy.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL},
        {.sampler = VK_NULL_HANDLE, .imageView = own.visibility.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL},
        {.sampler = VK_NULL_HANDLE, .imageView = own.lamps.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL},
        {.sampler = VK_NULL_HANDLE, .imageView = own.lamps_on.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL},
        {.sampler = VK_NULL_HANDLE, .imageView = own.decals.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL},
        {.sampler = VK_NULL_HANDLE, .imageView = own.guides.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL},
        {.sampler = VK_NULL_HANDLE, .imageView = own.specular.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL},
        {.sampler = VK_NULL_HANDLE, .imageView = own.layer_material.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL},
        {.sampler = VK_NULL_HANDLE, .imageView = core::at(own.front_depth, now).view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL},
        {.sampler = VK_NULL_HANDLE, .imageView = own.front_lamps.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL},
        {.sampler = VK_NULL_HANDLE, .imageView = core::at(own.front_sun, now).view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL},
        {.sampler = VK_NULL_HANDLE, .imageView = own.front_lamps_on.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL},
        {.sampler = VK_NULL_HANDLE, .imageView = own.front_specular.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL},
        {.sampler = VK_NULL_HANDLE, .imageView = own.front_visibility.view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL},
    }};
    std::array<VkWriteDescriptorSet, kBeginBindings> writes{};
    for (uint32_t binding = 0; binding < kBeginBindings; ++binding) {
        VkWriteDescriptorSet& write = core::at(writes, binding);
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstBinding = binding;
        write.descriptorCount = 1;
        write.descriptorType = binding == 0 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        write.pImageInfo = binding == 0 ? &depth_info : &core::at(storage, binding - 1);
    }
    vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, 0, kBeginBindings, writes.data());
    const std::array<int32_t, 4> rect{static_cast<int32_t>(left), static_cast<int32_t>(top), static_cast<int32_t>(width),
                                      static_cast<int32_t>(height)};
    vkCmdPushConstants(commands, own.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(rect), rect.data());
    vkCmdDispatch(commands, (width + kGroupSide - 1) / kGroupSide, (height + kGroupSide - 1) / kGroupSide, 1);
    const VkMemoryBarrier written{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                  .pNext = nullptr,
                                  .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                                  .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &written,
                         0, nullptr, 0, nullptr);
    state.bound = BoundState{};
    const uint64_t serial = state.frames.serial();
    for (Image* image : input_images()) {
        image->used = serial;
    }
    for (Image* image : {&own.front_lamps_on, &own.front_specular, &own.front_visibility}) {
        image->used = serial;
    }
    depth->used = serial;
    own.inputs = {.visibility = &own.visibility,
                  .lamps = &own.lamps,
                  .lamps_on = &own.lamps_on,
                  .depth = &own.depth_copy,
                  .decals = &own.decals,
                  .layer = &own.layer_material,
                  .guides = &own.guides,
                  .specular = &own.specular};
    return true;
}

// The listener: the view's beginning, its inputs begun, its draws shaded, its end.
class LightListener final : public rt::ViewListener {
public:
    explicit LightListener(bool shading) : shading_(shading) {}
    [[nodiscard]] int order() const override
    {
        return shading_ ? rt::ViewOrder::kSurfaceShading : rt::ViewOrder::kSurfaceInputs;
    }
    void view_begins(const rt::ViewDrawn& view) override
    {
        if (shading_) {
            return;
        }
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        if (!state.device_made || !state.draws_made) {
            return;
        }
        flush(state);
        LightState& own = light_state();
        own.phase = Phase::kKeeping;
        own.view = view;
        own.target = core::at(state.targets, 0);
        own.depth = state.depth;
        own.decided = false;
        own.on = false;
        own.depth_foreign = false;
        own.unlaid_from = SIZE_MAX;
        own.prefix_taken = false;
    }
    void opaque_drawn(const rt::ViewDrawn& /*view*/) override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        LightState& own = light_state();
        if (!state.device_made || !state.draws_made) {
            return;
        }
        if (!shading_) {
            if (own.phase != Phase::kKeeping || !own.on) {
                flush(state);
                return;
            }
            record_prepass_now(state); // (round CPU2: the inputs are begun from its depth)
            if (!begin_inputs(state)) {
                flush(state);
                return;
            }
            own.phase = Phase::kInputs;
            return;
        }
        if (own.phase != Phase::kInputs) {
            return;
        }
        // the passes' writes read by the draws
        VkCommandBuffer commands = outside_pass(state);
        for (Image* image : input_images()) {
            Memory::transition(commands, image, VK_IMAGE_LAYOUT_GENERAL, true);
        }
        own.guides_frame = ray_reconstruction_active() || own.guides_forced ? state.frames.serial() : 0;
        own.shaded_frame = state.frames.serial();
        own.shaded_rect = own.view.rect;
        own.phase = Phase::kIdle;
        write_forward_lights(state, commands);
        state.bound = BoundState{}; // (the inputs pushed afresh: draw_kept's draws then keep them)
        const SurfaceLightStats before = own.stats;
        const std::size_t kept = own.kept.size();
        lay_layers(state); // (round DECAL: the overlays laid into their surfaces' material first)
        draw_kept(state);
        if (own.stats.views <= 3 || own.stats.views % kLaidLogEvery == 0) { // (round EQUAL: every 600 views - was 3600)
            get_log("vulkan: per-surface lighting: view %llu: %zu draws kept, %llu prepassed so far, %llu shaded now "
                    "(%llu of "
                    "them recorded again, %llu laid into their surfaces); %llu world draws into other targets, %llu "
                    "buffers kept before a write so far; views shaded over the laid depth %llu, over the cleared depth "
                    "%llu (%llu fallen back; %llu of %llu draws laid); blended surfaces that write depth %llu, their "
                    "parts under half drawn %llu in %llu runs",
                    static_cast<unsigned long long>(own.stats.views), kept,
                    static_cast<unsigned long long>(own.stats.prepassed),
                    static_cast<unsigned long long>(own.stats.shaded - before.shaded),
                    static_cast<unsigned long long>(own.stats.recorded - before.recorded),
                    static_cast<unsigned long long>(own.stats.laid - before.laid),
                    static_cast<unsigned long long>(own.stats.elsewhere),
                    static_cast<unsigned long long>(own.stats.rewritten),
                    static_cast<unsigned long long>(own.laid_stats.laid),
                    static_cast<unsigned long long>(own.laid_stats.cleared),
                    static_cast<unsigned long long>(own.laid_stats.fallback),
                    static_cast<unsigned long long>(own.laid_stats.laid_draws),
                    static_cast<unsigned long long>(own.laid_stats.kept_draws),
                    static_cast<unsigned long long>(own.stats.covering - before.covering),
                    static_cast<unsigned long long>(own.stats.under - before.under),
                    static_cast<unsigned long long>(own.stats.under_groups - before.under_groups));
        }
        own.inputs = {};
        own.decided = false;
        own.on = false;
        // (Ray Reconstruction's albedo guide: the world now shaded - vulkan_upscale.h)
        record_reconstruction_albedo(state, own.view);
    }
    void world_drawn(const rt::ViewDrawn& /*view*/) override
    {
        if (shading_) {
            return;
        }
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        if (state.device_made && state.draws_made) {
            flush(state);
        }
    }

private:
    bool shading_ = false;
};

LightListener& inputs_listener()
{
    static LightListener instance(false);
    return instance;
}

LightListener& shading_listener()
{
    static LightListener instance(true);
    return instance;
}

} // namespace

void install_surface_light()
{
    rt::add_view_listener(&inputs_listener());
    rt::add_view_listener(&shading_listener());
}

void uninstall_surface_light()
{
    rt::remove_view_listener(&inputs_listener());
    rt::remove_view_listener(&shading_listener());
}

void set_laid_depth(LaidDepthMode mode) { light_state().laid_mode = mode; }

VkImageUsageFlags surface_light_depth_usage(const Backend& state, VkFormat format)
{
    if (!state.context.ray_tracing_enabled()) {
        return 0;
    }
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(state.context.physical_device(), format, &properties);
    constexpr VkFormatFeatureFlags kCopies = VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    return (properties.optimalTilingFeatures & kCopies) == kCopies
               ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT
               : 0;
}

LaidDepthStats laid_depth_stats(Backend& state)
{
    check_compare(state);
    return light_state().laid_stats;
}

void release_surface_light(Backend& state)
{
    LightState& own = light_state();
    if (own.check.buffer.buffer != VK_NULL_HANDLE) { // (round EQUAL: kCheck's read-back - the device idle)
        state.memory.destroy_buffer(&own.check.buffer);
    }
    own.check = LaidCheck{};
    own.prepass.clear(); // (round CPU2: its draws dropped with what they were kept from)
    state.frames.defer(nullptr);
    own.kept.clear();
    own.phase = Phase::kIdle;
    own.role = SurfaceDrawRole::kAsItComes;
    own.inputs = {};
    for (Image* image : {&own.depth_copy,
                         &own.visibility,
                         &own.lamps,
                         &own.lamps_on,
                         &own.decals,
                         &own.layer_material,
                         &own.guides,
                         &own.specular,
                         &own.layer.image,
                         &own.guide_over.image,
                         &own.prefix_depth,
                         &own.front.image,
                         &own.front_depth.front(),
                         &own.front_depth.back(),
                         &own.front_lamps,
                         &own.front_lamps_on,
                         &own.front_specular,
                         &own.front_visibility,
                         &own.front_sun.front(),
                         &own.front_sun.back()}) {
        if (image->image != VK_NULL_HANDLE) {
            state.memory.destroy_image(image);
        }
        *image = Image{};
    }
    if (own.forward_lights.buffer != VK_NULL_HANDLE) {
        state.memory.destroy_buffer(&own.forward_lights);
    }
    own.forward_lights = DeviceBuffer{};
    own.layer_frame = 0;
    own.front_history = false;
    own.front_lit = false;
    own.view_set = VK_NULL_HANDLE;
    const VkDevice device = state.context.device();
    if (device != VK_NULL_HANDLE) {
        for (SetSlot& slot : own.sets) { // (round FL: the view-wide descriptor sets)
            if (slot.pool != VK_NULL_HANDLE) {
                vkDestroyDescriptorPool(device, slot.pool, nullptr);
            }
            slot = SetSlot{};
        }
        if (own.begin != VK_NULL_HANDLE) {
            vkDestroyPipeline(device, own.begin, nullptr);
        }
        if (own.layout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device, own.layout, nullptr);
        }
        if (own.set_layout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device, own.set_layout, nullptr);
        }
        if (own.sampler != VK_NULL_HANDLE) {
            vkDestroySampler(device, own.sampler, nullptr);
        }
    }
    own.begin = VK_NULL_HANDLE;
    own.layout = VK_NULL_HANDLE;
    own.set_layout = VK_NULL_HANDLE;
    own.sampler = VK_NULL_HANDLE;
    own.failed = false;
}

namespace {

bool keep_draw(Backend& state, const GpuStateBlock& block, const DrawCall& call);

} // namespace

bool surface_light_keep(Backend& state, const GpuStateBlock& block, const DrawCall& call)
{
    LightState& own = light_state();
    // (round EQUAL) a draw into the view's depth as it comes - not kept - that writes it: the prepass's depth is then
    // not the kept draws' alone (draw_kept falls back to the cleared depth)
    const bool into_view_depth = (own.phase == Phase::kKeeping || own.phase == Phase::kInputs) &&
                                 own.role == SurfaceDrawRole::kAsItComes && own.depth != nullptr &&
                                 state.depth == own.depth;
    const bool kept = keep_draw(state, block, call);
    if (!kept && into_view_depth && block.render_state(GpuRenderState::kZEnable) != 0 &&
        block.render_state(GpuRenderState::kZWriteEnable) != 0) {
        own.depth_foreign = true;
    }
    return kept;
}

void surface_light_depth_cleared(Backend& state, float z)
{
    // (round EQUAL) a clear of the view's depth once its kept draws began laying it, or to another depth than the far
    // plane: its prepass's depth is no longer the kept draws' alone
    LightState& own = light_state();
    if ((own.phase == Phase::kKeeping || own.phase == Phase::kInputs) && own.depth != nullptr &&
        state.depth == own.depth && (!own.kept.empty() || z != 1.0F)) {
        own.depth_foreign = true;
    }
}

namespace {

// (round EQUAL) The kept draw just added writes depth but isn't prepassed: the first such marks where the shading over
// the laid depth ends (draw_kept), and the depth the prepassed draws before it laid is copied now - those waiting
// recorded first, in their order - as that shading's laid depth.
void note_unlaid_writer(Backend& state, const GpuStateBlock& block)
{
    LightState& own = light_state();
    if (own.unlaid_from != SIZE_MAX || own.kept.empty() || block.render_state(GpuRenderState::kZEnable) == 0 ||
        block.render_state(GpuRenderState::kZWriteEnable) == 0) {
        return;
    }
    own.unlaid_from = own.kept.size() - 1;
    if (own.laid_mode != LaidDepthMode::kOff) {
        record_prepass_now(state);
        own.prefix_taken = copy_prefix_depth(state, false);
    }
}

bool keep_draw(Backend& state, const GpuStateBlock& block, const DrawCall& call)
{
    LightState& own = light_state();
    if (own.phase != Phase::kKeeping || own.role != SurfaceDrawRole::kAsItComes || !rt::world_surfaces_drawing()) {
        return false;
    }
    if (core::at(state.targets, 0) != own.target || state.depth != own.depth) {
        own.stats.elsewhere += own.on ? 1U : 0U;
        return false;
    }
    if (!own.decided) {
        own.decided = true;
        own.on = view_can_be_lit(state);
        if (own.on) {
            ++own.stats.views;
            if (first_report(state, kReportFirstView)) {
                get_log("vulkan: per-surface lighting: the first view lit per surface (%ux%u) - its world kept, its "
                        "depth drawn first, its light inputs made, then its draws shaded",
                        core::at(own.view.rect, 2), core::at(own.view.rect, 3));
            }
        }
    }
    if (!own.on || own.kept.size() >= kMostKept) {
        return false;
    }
    KeptDraw& kept = own.kept.emplace_back(block, call);
    if (call.vertex_buffer != own.last_reads.front()) {
        own.kept_reads.insert(call.vertex_buffer);
        own.last_reads.front() = call.vertex_buffer;
    }
    if (call.indexed && call.index_buffer != own.last_reads.back()) {
        own.kept_reads.insert(call.index_buffer);
        own.last_reads.back() = call.index_buffer;
    }
    kept.cel = cel_source_now();
    kept.ground = surface_trail::current_ground();
    kept.character = surface_trail::current_character();
    kept.water_texture = water::current_texture();
    kept.water_material = water::current_material();
    kept.water_body = water::current_body();
    kept.water_waves = water::current_waves();
    kept.motion = state.motion.source;
    kept.particle = rt::particles_drawing();
    kept.ready = false;
    ++own.stats.kept;
    // (water rt_water shades: recorded at the shading, its copy behind the water made then - never in the prepass)
    if (water_candidate(state, block)) {
        kept.water = true;
        note_unlaid_writer(state, block); // (round EQUAL)
        return true;
    }
    // Prepared once as the shading will draw it (its key with the light inputs, its pipeline, blocks and descriptors)
    own.role = SurfaceDrawRole::kShaded;
    own.particle_now = kept.particle;
    state.frames.hold_deferred(true); // (round CPU2: its pass and textures made ready leave the prepass waiting)
    const Prepared prepared = prepare_draw(state, block, call, &kept.prepared);
    state.frames.hold_deferred(false);
    own.particle_now = false;
    own.role = SurfaceDrawRole::kAsItComes;
    if (prepared != Prepared::kDraw) {
        own.kept.pop_back(); // (nothing to draw: the shading would have skipped it too)
        --own.stats.kept;
        return true;
    }
    kept.ready = true;
    // (round CENSUS - the light energy audit's census, engine/gfx/rt_light_census.h) how the kept surface takes its light:
    // without a light store lit per pixel by the rays' light, or its colour kept and taken by shares
    const FragmentKey& kept_key = kept.prepared.key.shaders.fragment;
    if ((kept_key.surface & kSurfaceLighting) != 0U && (kept_key.surface & (kSurfaceRelit | kSurfaceLit)) == 0U) {
        rt::note_light_path(rt::LightPath::kSurfaceNoStore);
    } else if ((kept_key.light & kLightShare) != 0U) {
        rt::note_light_path(kept.particle ? rt::LightPath::kSurfaceParticle : rt::LightPath::kSurfaceShares);
    }
    // The prepass: the nearest surface the light inputs are made for - every draw that writes depth but an added or
    // multiplied one, an alpha-blended one by its mostly opaque part - emitted from the same preparation with its
    // depth-only pipeline (no colour, no blend, no light inputs; the draws are shaded later over a cleared depth).
    // (round CPU2) Not at once: kept in order and recorded together, in parallel (record_prepass), when anything else
    // uses the stream next - the stream's order as before.
    const Blend blend = blend_of(block);
    const bool writes_depth = block.render_state(GpuRenderState::kZEnable) != 0 &&
                              block.render_state(GpuRenderState::kZWriteEnable) != 0 && blend != Blend::kOther;
    if (writes_depth) {
        // (round CACHED: kept with the draw's translation once made)
        VkPipeline* const slot = translation_depth_pipeline(blend != Blend::kNone);
        const VkPipeline depth = slot != nullptr && *slot != VK_NULL_HANDLE
                                     ? *slot
                                     : depth_pipeline(state, kept.prepared.key, blend != Blend::kNone);
        if (slot != nullptr) {
            *slot = depth;
        }
        if (depth != VK_NULL_HANDLE) {
            own.prepass.emplace_back(own.kept.size() - 1, depth);
            state.frames.defer(&prepass_work());
            ++own.stats.prepassed;
            kept.prepassed = true;
        }
    }
    // (round EQUAL) its shading's pipeline with the depth test before the shader (kDepthLaid) - over its laid depth for
    // a prepassed draw, its own test for one that writes no depth (exact either way: no depth written) - kept with the
    // translation once made
    const bool tests_only =
        block.render_state(GpuRenderState::kZEnable) != 0 && block.render_state(GpuRenderState::kZWriteEnable) == 0;
    if (kept.prepassed || tests_only) {
        VkPipeline* const laid_slot = translation_laid_pipeline();
        kept.laid =
            laid_slot != nullptr && *laid_slot != VK_NULL_HANDLE ? *laid_slot : laid_pipeline(state, kept.prepared.key);
        if (laid_slot != nullptr) {
            *laid_slot = kept.laid;
        }
    }
    // (round RR2 - engine/gfx/rt_coverage.h) an alpha-blended draw that writes depth: the pipeline of its part a half or
    // under, kept with the translation once made ((round CUTEDGE) a cut-out by its texture has none)
    if ((kept_key.light & kLightDepthHalf) != 0U && !block.cut_out) {
        VkPipeline* const under_slot = translation_under_pipeline();
        kept.under = under_slot != nullptr && *under_slot != VK_NULL_HANDLE ? *under_slot
                                                                            : under_pipeline(state, kept.prepared.key);
        if (under_slot != nullptr) {
            *under_slot = kept.under;
        }
    }
    if (!kept.prepassed) {
        note_unlaid_writer(state, block); // (round EQUAL: an added or multiplied draw writing depth, a prepass refused)
    }
    return true;
}

} // namespace

SurfaceDrawRole surface_draw_role() { return light_state().role; }

std::array<uint32_t, 4> surface_light_forward_lights(Backend& state)
{
    LightState& own = light_state();
    if (own.forward_lights.buffer == VK_NULL_HANDLE &&
        !state.memory.create_buffer(kForwardLightsWords * sizeof(uint32_t),
                                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                    BufferPlace::kDevice, &own.forward_lights)) {
        own.forward_lights = DeviceBuffer{};
        return {};
    }
    const VkBufferDeviceAddressInfo info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .pNext = nullptr, .buffer = own.forward_lights.buffer};
    const VkDeviceAddress address = vkGetBufferDeviceAddress(state.context.device(), &info);
    return {static_cast<uint32_t>(address & 0xFFFFFFFFULL), static_cast<uint32_t>(address >> 32U), 1U, 0U};
}

void surface_light_force(const GpuStateBlock& block, bool relit, ShaderKey* shaders)
{
    if (light_state().role == SurfaceDrawRole::kAsItComes) {
        return;
    }
    FragmentKey& fragment = shaders->fragment;
    if (fragment.surface != 0 || fragment.water != 0U || fvf_pre_transformed(shaders->vertex.fvf)) {
        return; // (lit per pixel already, water, or not a 3D draw)
    }
    // (round LD2b) a filter multiplies the lit surface under it: its colour a factor, never lit (surface_light_finish
    // gives it the neutral vertex colour). Before, a store's filter was lit per pixel without the inputs - the sun's
    // light at no visibility, no lamps: ~0 at night, the surface under it multiplied to black (Barcelona's square by the
    // fountain 0.72 of LD1's).
    if (filters(block)) {
        return;
    }
    const VertexKey& vertex = shaders->vertex;
    if (relit) {
        fragment.surface = kSurfaceLighting; // (record_draw adds kSurfaceRelit with the store's words)
    } else if (vertex.lighting && vertex.light_count > 0 && (vertex.fvf & kFvfNormal) != 0U) {
        fragment.surface = kSurfaceLighting | kSurfaceLit;
    } else if (!vertex.lighting && surface_draw(block) && !light_state().particle_now) {
        // (NOT ORIGINAL - round CENSUS: the bake ratio retired) A surface drawn with its own colours and no light store -
        // an unlit object's baked colours, a world mesh the relit data has no entry for (a day-only mesh of a level baked
        // at night, one the mode can't relight, one shown before its light is written), a billboard - lit per pixel as
        // the rays see it: its material lit by the sun's traced visibility and the light inputs (ff_shaders.cpp
        // no_store_light). Before, its colour - the bake x the light field's now-over-bake ratio where it stands - was
        // taken by shares (kLightShare), its direct share standing for the sun. Only the surfaces the inputs are made for
        // (depth written, not added or multiplied); the particles keep the front layer's light on their colour
        // (share_front); a program the per-pixel lighting can't take is cleared by normalised and keeps the shares.
        fragment.surface = kSurfaceLighting;
    } else {
        return;
    }
    *shaders = normalised(*shaders); // (a program that can't take it: cleared again)
}

void surface_light_finish(Backend& state, const GpuStateBlock& block, ShaderKey* shaders, SurfaceInputDescriptors* out)
{
    *out = {};
    LightState& own = light_state();
    FragmentKey& fragment = shaders->fragment;
    // (the view's inputs' images: made when it was found lit per surface - the draws are prepared with them before the
    // passes write them)
    if (own.role != SurfaceDrawRole::kShaded || !own.on || own.visibility.image == VK_NULL_HANDLE || own.view_set == VK_NULL_HANDLE ||
        fvf_pre_transformed(shaders->vertex.fvf) || (fragment.surface & (kSurfaceCel | kSurfaceCelHull)) != 0U) {
        return;
    }
    // (NOT ORIGINAL - round LD2b: nothing of the original's bake as light, docs/design/lights-data.md "LD2b") The draws
    // whose light is the light inputs' - a world draw with a light store lit per pixel, a filter (its colour a factor on
    // the lit surface under it), rt_water's water lit by the front layer (below) - take the game's neutral vertex colour
    // (kVertexNeutralColour): on a world mesh the vertex colour is the original's bake.
    const auto neutral = [shaders] { shaders->vertex.surface = static_cast<uint8_t>(shaders->vertex.surface | kVertexNeutralColour); };
    // (round VCOLOUR) An object whose vertex colour is its material's colour (kSurfaceOwnColour) keeps it: no bake there.
    if (filters(block) || ((shaders->vertex.surface & kVertexRelitColour) != 0U && (fragment.surface & kSurfaceLighting) != 0U &&
                           (fragment.surface & kSurfaceOwnColour) == 0U)) {
        neutral();
    }
    // (round EQUAL) a transparency drawn into Ray Reconstruction's transparency layer after a view shaded over its laid
    // depth, writing no depth: its depth test declared before its shader (kDepthLaid - exact for a draw that writes no
    // depth), so its fragments behind the view's surfaces (a light shaft, a glow, a haze card behind a wall) aren't
    // shaded
    if (own.in_layer && own.layer_early &&
        (block.render_state(GpuRenderState::kZEnable) == 0 || block.render_state(GpuRenderState::kZWriteEnable) == 0)) {
        fragment.depth = kDepthLaid;
    }
    if (fragment.water != 0U) {
        // (round FL) rt_water's water reads the front layer alone - its body lit by the light list there
        if (own.front_on) {
            fragment.light = kLightFront;
            out->on = true;
            out->set = own.view_set;
            // (round LD2b) its light layer 1's alone, the water shader's (water_shader.cpp): its colour the program's under
            // the neutral light - never lit by the surface path as well. Before, a water draw rt_pbr's surface map had made
            // lit per pixel (kSurfaceRelit) was lit there without the inputs - the sun at no visibility, no lamps: black at
            // night - and the water shader took that as the game's colour (Barcelona's fountain: its wet rim 0.72 of LD1's)
            fragment.surface = 0;
            fragment.detail = 0;
            neutral();
        }
        return;
    }
    // (round SKIN - engine/gfx/rt_coverage.h) An alpha-blended draw that writes depth: its prepass keeps its pixels above
    // a half (kLightDepthHalf), and its shaded draw keeps the same pixels, wholly - there it is the surface its inputs
    // were made for. Before, the shaded draw was blended over pixels its own prepass had hidden from the shading.
    // (round RR2) The rest of it: what is behind the pixels it keeps traced by their fragments, and its part a half or
    // under drawn over the shaded surface behind by a second emission (kDepthUnder - draw_kept), lit by its own rays -
    // both the forward rays' (kSurfaceSunTraced, below). Round SKIN kept it by chance instead (rt dev coverage_by_chance).
    const uint8_t coverage = blend_of(block) == Blend::kAlpha && surface_draw(block) ? kLightDepthHalf : 0U;
    fragment.light = static_cast<uint8_t>(fragment.light | coverage);
    // (round RG) A draw that adds or multiplies - a glow, a light cone, a flare, a multiplied mark - is never the surface
    // the inputs were made for (the prepass leaves it out), even where its depth meets that surface's: it reads none of
    // them (lit per pixel, it added the surface's lamps and traced specular a second time).
    if (blend_of(block) == Blend::kOther) {
        return;
    }
    if ((fragment.surface & kSurfaceLighting) != 0U) {
        fragment.light = static_cast<uint8_t>(kLightInputs | coverage);
    } else if (fragment.surface == 0) {
        // (a colour lit already: its light by shares)
        fragment.light = static_cast<uint8_t>(kLightShare | coverage);
    } else {
        return;
    }
    out->on = true;
    out->set = own.view_set;
    // (Ray Reconstruction's guides: written while it denoises the view - by the surfaces the prepass drew alone: a
    // transparency over one leaves its guides, its light laid over in the transparency layer - NVIDIA's DLSS-RR
    // Integration Guide 3.4.1: the guides describe the opaque surface)
    if ((ray_reconstruction_active() || own.guides_forced) && surface_draw(block)) {
        fragment.light = static_cast<uint8_t>(fragment.light | kLightGuides);
    }
    // (round FL) a see-through surface lit by the light model - the relit world's glass and overlays, an object's
    // windows - reads the front layer where it is the nearest see-through surface (its prepass: surface_light_front_prepass)
    const bool overlay = fragment.light == kLightInputs && see_through(block) &&
                         (fragment.surface & (kSurfaceRelit | kSurfaceLit)) != 0U;
    // (round FRONT) and the particles (rt::particles_drawing - drawn inside the world's passes): see-through surfaces too,
    // their colour lit already in the game's way - the level's light as a whole on every particle, 0 at night. They read
    // the front layer at or behind it: its light on their colour under the game's neutral light (ff_shaders.cpp
    // share_front - the material's, as the path tracer's surface by its coverage is), the nearest see-through surface's
    // light for the whole of a cloud of them.
    // (round FRONT2) Whether it is a particle is the draw's own: kept with it (KeptDraw::particle) and given back when it
    // is recorded again at the shading - under Ray Reconstruction every transparency is (into its transparency layer),
    // after the particle passes have ended. Read from the passes' flag there, the particles drawn into the layer lost the
    // front layer: their colour was the game's light on them, 0 at night (Barcelona's fountain mist black over the facade).
    const bool particle = fragment.light == kLightShare && fragment.surface == 0 && see_through(block) &&
                          own.particle_now;
    if (own.front_on && (overlay || particle)) {
        fragment.light = static_cast<uint8_t>(fragment.light | kLightFront);
    }
    // (round RRLAYER) drawn again over the guides (LightState::guide_over - front_surface): its material's albedo as its
    // colour (kLightGuides with kLightFront - ff_shaders.cpp), nothing traced for it (its light isn't drawn there)
    const bool guide_over = own.in_guides && own.front_on && overlay;
    if (guide_over) {
        fragment.light = static_cast<uint8_t>(fragment.light | kLightGuides);
    }
    // (round SKIN2 - ff_shaders.cpp kSurfaceSunGlsl) such an overlay's fragments that are neither the inputs' surface nor
    // the front layer's (a second pane behind the first, a strand card behind another) trace their key light's
    // visibility themselves, through the frame's TLAS - one rule for every see-through fragment lit per pixel. Not
    // where the device can't trace from a fragment shader or no TLAS was built this frame (the fallbacks stand).
    // (round BIND: their rays read the material table - set 2 - as every light ray does)
    // (round GPU2: an alpha blend's alone - ff_shaders.cpp surface_rays_kept traces nothing for a fragment of alpha 0)
    // (round RR2 - engine/gfx/rt_coverage.h) ... and an alpha-blended draw that writes depth lit by the light model: its
    // part a half or under is such a fragment (over the surface behind it), and its fragments above a half trace what is
    // behind them (ff_shaders.cpp surface_behind_traced)
    // (round CUTEDGE - engine/gfx/rt_surface_class.h cut_by_texels) Not a cut-out by its texture: its pixels above a half
    // wholly its own, as a masked material's - nothing is behind a girder's solid part (its texels' 248 of 255 is what
    // the texture's compression left of 255) -, the edge resolved by the upscaler's jitter.
    const bool covering = coverage != 0U && !block.cut_out && (fragment.light & kLightInputs) != 0U &&
                          (fragment.surface & (kSurfaceRelit | kSurfaceLit)) != 0U;
    if (((overlay && !guide_over) || covering) && state.pipelines.ray_queries() && cel_scene() != VK_NULL_HANDLE &&
        state.materials.ready() &&
        state.materials.descriptor_set() != VK_NULL_HANDLE) {
        fragment.surface = static_cast<uint8_t>(fragment.surface | kSurfaceSunTraced);
    }
    // (round DECAL - UE's DBuffer decals) such an overlay of the relit world is a material layer of the surface it lies
    // on: laid into the decals' inputs before the shading (lay_layers) and discarded there by its shaded draw. Not a
    // draw whose stages read an environment map (the game's painted reflections on glass and chrome: a reflection is no
    // material - the reflections pass owns it), not an object's (a character's hair and prints keep their own light and
    // shadow - the rays' layer rule is the world's too: vulkan_rt_scene.h), and not where the view has no decals'
    // inputs to lay it in.
    if (overlay && ((fragment.surface & kSurfaceRelit) != 0U || own.lay_lit_forced) && !environment_mapped(shaders->vertex) &&
        own.decals.image != VK_NULL_HANDLE &&
        own.layer_material.image != VK_NULL_HANDLE) {
        fragment.light = static_cast<uint8_t>(fragment.light | kLightLayer);
    }
}

uint32_t surface_light_translation_bits(Backend& state)
{
    const LightState& own = light_state();
    const bool traced_overlays = state.pipelines.ray_queries() && cel_scene() != VK_NULL_HANDLE && state.materials.ready() &&
                                 state.materials.descriptor_set() != VK_NULL_HANDLE;
    const std::array<bool, 10> read{own.particle_now,
                                    own.on,
                                    own.visibility.image != VK_NULL_HANDLE,
                                    own.view_set != VK_NULL_HANDLE,
                                    own.front_on,
                                    ray_reconstruction_active() || own.guides_forced,
                                    traced_overlays,
                                    own.lay_lit_forced,
                                    own.decals.image != VK_NULL_HANDLE && own.layer_material.image != VK_NULL_HANDLE,
                                    own.in_layer && own.layer_early}; // (round EQUAL)
    uint32_t bits = 0;
    for (std::size_t i = 0; i < read.size(); ++i) {
        bits |= core::at(read, i) ? 1U << i : 0U;
    }
    return bits;
}

VkDescriptorSet surface_light_view_set() { return light_state().view_set; }

bool surface_light_front_prepass(Backend& state, FrontLayerImages* out)
{
    *out = {};
    LightState& own = light_state();
    if (own.phase != Phase::kInputs || !own.front_on || own.front.image.image == VK_NULL_HANDLE ||
        own.inputs.depth == nullptr) {
        return false;
    }
    const auto drawn_here = [&state](const KeptDraw& draw) {
        return draw.water ||
               (prepared_now(state, draw) && (draw.prepared.key.shaders.fragment.light & kLightFront) != 0U);
    };
    if (std::ranges::none_of(own.kept, drawn_here)) {
        return false;
    }
    restore_sampled_layouts(state, own.kept);
    clear_depth(state, &own.front.image);
    // The see-through draws' depth alone into the front layer's attachment, nearest kept (each tests and writes depth;
    // all of a draw's pixels - the layer is where the nearest see-through surface is, however clear): the prepared ones
    // emitted from their preparations with their depth-only pipelines, rt_water's prepared now as plain draws (the
    // water's rest surface - its shading finds the layer along the view within its waves' reach).
    Surface* const depth_before = state.depth;
    state.depth = &own.front;
    state.bound = BoundState{};
    const CelSourceNamed cel_before = cel_source_now();
    const bool ground_before = surface_trail::current_ground();
    const bool character_before = surface_trail::current_character();
    const GpuTexture* const water_before = water::current_texture();
    const uint32_t material_before = water::current_material();
    const water::WaterBody body_before = water::current_body();
    const bool waves_before = water::current_waves();
    const MotionSourceState motion_before = state.motion.source;
    uint32_t drawn = 0;
    for (const KeptDraw& draw : own.kept) {
        if (!drawn_here(draw)) {
            continue;
        }
        PreparedDraw front;
        if (draw.water) {
            cel_source_put(draw.cel);
            surface_trail::set_current_ground(draw.ground);
            surface_trail::set_current_character(draw.character);
            water::set_current(draw.water_texture, draw.water_material);
            water::set_current_body(draw.water_body);
            water::set_current_waves(draw.water_waves);
            state.motion.source = draw.motion;
            own.role = SurfaceDrawRole::kFrontDepth;
            const Prepared prepared = prepare_draw(state, draw.block, draw.call, &front);
            own.role = SurfaceDrawRole::kAsItComes;
            if (prepared != Prepared::kDraw) {
                continue;
            }
        } else {
            front = draw.prepared;
        }
        front.dynamics.depth_test = true;
        front.dynamics.depth_write = true;
        front.dynamics.depth_compare = VK_COMPARE_OP_LESS_OR_EQUAL;
        // (round FRONT) a particle - a colour lit already, read the layer from behind - is in it where it covers at all: a
        // quad's clear corners would hide the glass or water behind them from the layer
        const VkPipeline pipeline =
            depth_pipeline(state, front.key, false, (front.key.shaders.fragment.light & kLightShare) != 0U);
        if (pipeline != VK_NULL_HANDLE) {
            emit_draw(state, front, {.pipeline = pipeline, .light_inputs = false});
            ++drawn;
        }
    }
    cel_source_put(cel_before);
    surface_trail::set_current_ground(ground_before);
    surface_trail::set_current_character(character_before);
    water::set_current(water_before, material_before);
    water::set_current_body(body_before);
    water::set_current_waves(waves_before);
    state.motion.source = motion_before;
    (void)outside_pass(state); // (the front layer's pass ended)
    state.depth = depth_before;
    state.bound = BoundState{};
    own.stats.front += drawn;
    if (drawn == 0) {
        return false;
    }
    const std::size_t now = own.front_now;
    const std::size_t before = now ^ 1U;
    out->drawn = &own.front.image;
    out->opaque = own.inputs.depth;
    out->depth = {&core::at(own.front_depth, now), &core::at(own.front_depth, before)};
    out->light = &own.front_lamps;
    out->specular = &own.front_specular;
    out->sun = {&core::at(own.front_sun, now), &core::at(own.front_sun, before)};
    out->history = own.front_history;
    out->draws = drawn;
    return true;
}

void surface_light_front_lit() { light_state().front_lit = true; }

bool surface_light_front_images(FrontLayerImages* out)
{
    LightState& own = light_state();
    *out = {};
    if (own.front_depth.front().image == VK_NULL_HANDLE) {
        return false;
    }
    const std::size_t now = own.front_now;
    const std::size_t before = now ^ 1U;
    out->drawn = &own.front.image;
    out->opaque = &own.depth_copy;
    out->depth = {&core::at(own.front_depth, now), &core::at(own.front_depth, before)};
    out->light = &own.front_lamps;
    out->specular = &own.front_specular;
    out->sun = {&core::at(own.front_sun, now), &core::at(own.front_sun, before)};
    out->history = own.front_lit;
    return true;
}

bool surface_light_layer_one_inputs(SurfaceInputs* out)
{
    LightState& own = light_state();
    *out = {};
    if (own.phase != Phase::kInputs || !own.front_on || own.front_lamps.image == VK_NULL_HANDLE) {
        return false;
    }
    *out = {.visibility = &own.front_visibility,
            .lamps = &own.front_lamps,
            .lamps_on = &own.front_lamps_on,
            .depth = &core::at(own.front_depth, own.front_now),
            .specular = &own.front_specular};
    return true;
}

Image* surface_light_lamps_input()
{
    LightState& own = light_state();
    return own.lamps.image != VK_NULL_HANDLE ? &own.lamps : nullptr;
}

const SurfaceInputs* surface_inputs(Backend& state)
{
    (void)state;
    const LightState& own = light_state();
    return own.phase == Phase::kInputs && own.inputs.visibility != nullptr ? &own.inputs : nullptr;
}

SurfaceInputs surface_input_images(Backend& state)
{
    (void)state;
    LightState& own = light_state();
    const auto made = [](Image& image) { return image.image != VK_NULL_HANDLE ? &image : nullptr; };
    return {.visibility = made(own.visibility),
            .lamps = made(own.lamps),
            .lamps_on = made(own.lamps_on),
            .depth = made(own.depth_copy),
            .decals = made(own.decals),
            .layer = made(own.layer_material),
            .guides = made(own.guides),
            .specular = made(own.specular)};
}

bool surface_inputs_shaded(Backend& state, const std::array<uint32_t, 4>& rect, SurfaceInputs* out)
{
    const LightState& own = light_state();
    if (own.shaded_frame == 0 || own.shaded_frame != state.frames.serial() || own.shaded_rect != rect) {
        return false;
    }
    *out = surface_input_images(state);
    return out->visibility != nullptr && out->lamps != nullptr && out->depth != nullptr;
}

bool surface_light_view(const Backend& state)
{
    (void)state;
    const LightState& own = light_state();
    return own.on && (own.phase == Phase::kKeeping || own.phase == Phase::kInputs);
}

void surface_light_buffer_rewritten(Backend& state, VkBuffer buffer, VkDeviceSize bytes, VkCommandBuffer commands,
                                    const void* mapped)
{
    LightState& own = light_state();
    if (own.kept.empty() || buffer == VK_NULL_HANDLE || bytes == 0) {
        return;
    }
    if (!own.kept_reads.contains(buffer)) {
        return;
    }
    // (round CPU2) the prepass's draws waiting recorded first, reading the buffer they were kept with - as they were when
    // recorded at once
    record_prepass_now(state);
    DeviceBuffer copy;
    constexpr VkBufferUsageFlags kUsage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                          VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (!state.memory.create_buffer(bytes, kUsage, commands != nullptr ? BufferPlace::kDevice : BufferPlace::kUpload,
                                    &copy)) {
        if (first_report(state, kReportFailed + 0x10)) {
            get_log("vulkan: per-surface lighting: a kept draw's buffer couldn't be kept before it was written again");
        }
        return;
    }
    if (commands != nullptr) {
        const VkBufferCopy region{.srcOffset = 0, .dstOffset = 0, .size = bytes};
        vkCmdCopyBuffer(commands, buffer, copy.buffer, 1, &region);
        // (the copy read before the write that follows it writes)
        const VkMemoryBarrier done{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                   .pNext = nullptr,
                                   .srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                                   .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT |
                                                    VK_ACCESS_INDEX_READ_BIT};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 1, &done, 0, nullptr,
                             0, nullptr);
    } else if (mapped != nullptr && copy.mapped != nullptr) {
        std::memcpy(copy.mapped, mapped, static_cast<std::size_t>(bytes));
        state.memory.flush(copy, 0, bytes);
    }
    for (KeptDraw& kept : own.kept) {
        for (DrawCall* call : {&kept.call, &kept.prepared.call}) {
            if (call->vertex_buffer == buffer) {
                call->vertex_buffer = copy.buffer;
            }
            if (call->indexed && call->index_buffer == buffer) {
                call->index_buffer = copy.buffer;
            }
        }
    }
    own.kept_buffers.push_back(copy);
    own.kept_reads.erase(buffer); // (no kept draw reads it now)
    own.last_reads = {};
    ++own.stats.rewritten;
}

void set_surface_light_guides_forced(bool forced) { light_state().guides_forced = forced; }

void set_surface_light_layer_forced(bool forced) { light_state().layer_forced = forced; }

void set_surface_light_lay_lit_forced(bool forced) { light_state().lay_lit_forced = forced; }

Image* surface_light_layer(Backend& state)
{
    LightState& own = light_state();
    return own.layer_frame != 0 && own.layer_frame == state.frames.serial() && own.layer.image.image != VK_NULL_HANDLE
               ? &own.layer.image
               : nullptr;
}

bool surface_light_in_layer() { return light_state().in_layer; }

uint8_t surface_light_layer_key()
{
    const LightState& own = light_state();
    return !own.in_layer ? 0 : (own.layer_behind ? kLayerBehind : kLayerOver);
}

Image* surface_light_guide_over(Backend& state)
{
    LightState& own = light_state();
    return own.guide_over_frame != 0 && own.guide_over_frame == state.frames.serial() &&
                   own.guide_over.image.image != VK_NULL_HANDLE
               ? &own.guide_over.image
               : nullptr;
}

Image* surface_light_guides(Backend& state)
{
    LightState& own = light_state();
    return own.guides_frame != 0 && own.guides_frame == state.frames.serial() && own.guides.image != VK_NULL_HANDLE
               ? &own.guides
               : nullptr;
}

void surface_light_forget_buffer(const void* buffer)
{
    for (KeptDraw& kept : light_state().kept) {
        if (buffer == nullptr || kept.cel.vertices == buffer || kept.cel.stream == buffer || kept.cel.normals == buffer) {
            kept.cel = {};
        }
    }
}

void surface_light_forget_image(const Image* image)
{
    for (KeptDraw& kept : light_state().kept) {
        for (Image*& sampled : kept.prepared.sampled) {
            if (sampled == image) {
                sampled = nullptr;
            }
        }
    }
}

SurfaceLightStats surface_light_stats() { return light_state().stats; }

} // namespace render::vulkan
