// NOT ORIGINAL - the Vulkan Gpu's draws, rendering passes, transfers and frames (vulkan_backend.h's second half;
// docs/design/vulkan.md, V7). The caller holds the backend's lock.
//
// - Passes are inferred (V5d): a draw or clear opens one on the device's targets (render target 0, the depth surface)
//   with dynamic rendering, loading what is there - or clearing it, when a clear of the whole target opens it; it stays
//   open while the targets stay, and ends at a copy, a transfer into something the stream used, a read-back, the
//   present, or a draw or clear into other targets. Its attachments are moved to their attachment layouts as it opens
//   (a barrier after their earlier use) and back to their resting layout as it ends (textures: to be sampled).
// - A draw's pipeline comes from the state block (vulkan_draw_state.h, vulkan_pipelines.h); its uniform blocks are copied
//   into the draws' ring when they change; its textures and samplers are pushed descriptors; its dynamic states are set
//   when they change. No barrier is recorded per draw.
// - Transfers go before the stream (the uploads command buffer) unless the stream already used what they write.
// - The present copies the back buffer (resolved first when multisampled) into the swapchain's image and ends the frame
//   (vulkan_frames.h).
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>
#include <volk.h>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/parallel_for.h"
#include "engine/gfx/light_store.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/gpu_markers.h"
#include "engine/gfx/rt_cel.h"
#include "engine/gfx/rt_coverage.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/rt_display.h"
#include "gpu_vulkan/ff_key.h"
#include "gpu_vulkan/ff_uniforms.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_cel_draw.h"
#include "gpu_vulkan/vulkan_draw_state.h"
#include "gpu_vulkan/vulkan_frames.h"
#include "gpu_vulkan/vulkan_memory.h"
#include "gpu_vulkan/vulkan_motion.h"
#include "gpu_vulkan/vulkan_objects.h"
#include "gpu_vulkan/vulkan_pipelines.h"
#include "gpu_vulkan/vulkan_pixel_program.h"
#include "gpu_vulkan/vulkan_prepared_draw.h"
#include "gpu_vulkan/vulkan_ring.h"
#include "gpu_vulkan/vulkan_hdr.h"
#include "gpu_vulkan/vulkan_rt_effects.h"
#include "gpu_vulkan/vulkan_rt_lights.h"
#include "gpu_vulkan/vulkan_rt_fog.h"
#include "gpu_vulkan/vulkan_rt_sky_pass.h"
#include "gpu_vulkan/vulkan_rt_sun.h"
#include "gpu_vulkan/vulkan_rt_reflections.h"
#include "gpu_vulkan/vulkan_rt_shadows.h"
#include "gpu_vulkan/vulkan_style.h"
#include "gpu_vulkan/vulkan_camera_fx.h"
#include "gpu_vulkan/vulkan_grass.h"
#include "gpu_vulkan/vulkan_scatter.h"
#include "gpu_vulkan/vulkan_paint.h"
#include "gpu_vulkan/vulkan_air.h"
#include "gpu_vulkan/vulkan_light_window.h"
#include "gpu_vulkan/vulkan_precip.h"
#include "gpu_vulkan/vulkan_rain.h"
#include "gpu_vulkan/vulkan_snow.h"
#include "gpu_vulkan/vulkan_style_film.h"
#include "gpu_vulkan/vulkan_framegen.h"
#include "gpu_vulkan/vulkan_upscale.h"
#include "gpu_vulkan/vulkan_samplers.h"
#include "gpu_vulkan/vulkan_surface.h"
#include "gpu_vulkan/vulkan_surface_light.h"
#include "gpu_vulkan/vulkan_water.h"
#include "platform/run_log.h"
#include "platform/frame_profile.h"

namespace render::vulkan {

namespace {

constexpr long kOk = gpu_value::kResultOk;
// The staging ring's size past which a frame's loading is submitted and waited for before it goes on.
constexpr VkDeviceSize kStagingLimit = VkDeviceSize{32} << 20U;
constexpr VkDeviceSize kStagingAlignment = 16;
// A line of counts every so many seconds (and the caches written to disk then).
constexpr double kStatsSeconds = 10.0;
// D3DRS_DEPTHBIAS is in depth units; Vulkan's constant factor in the depth format's smallest step (24 bits).
constexpr float kDepthBiasSteps = 16777216.0F;
constexpr std::size_t kSlopeScaleDepthBias = 175; // D3DRS_SLOPESCALEDEPTHBIAS
constexpr uint32_t kWriteMaskBits = 0xFU;
constexpr std::array<uint8_t, 4> kBlankTexel{0xFF, 0xFF, 0xFF, 0xFF}; // (opaque white)
constexpr VkDeviceSize kLeastUniformAlignment = 16;
constexpr std::size_t kMostClearRects = 8;
constexpr uint64_t kReportBadTarget = 0x7A55U; // (the once-only reports' keys)
constexpr uint64_t kReportGamma = 0x6A33U;
constexpr uint64_t kReportUi = 0x0175U;
constexpr double kMilliseconds = 1000.0;
constexpr double kMegabyte = 1024.0 * 1024.0;

// What reads vertex, index and uniform data.
constexpr VkPipelineStageFlags kBufferReaders = VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
constexpr VkAccessFlags kBufferReads =
    VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT;

// Two values' bytes the same (the uniform blocks and the viewport: plain floats, no padding).
template <typename T>
bool same_bytes(const T& one, const T& other)
{
    return std::ranges::equal(std::as_bytes(std::span(&one, 1)), std::as_bytes(std::span(&other, 1)));
}

double seconds_now()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void memory_barrier(VkCommandBuffer commands, VkPipelineStageFlags from, VkAccessFlags writes, VkPipelineStageFlags to,
                    VkAccessFlags reads)
{
    const VkMemoryBarrier barrier{
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .pNext = nullptr, .srcAccessMask = writes, .dstAccessMask = reads};
    vkCmdPipelineBarrier(commands, from, to, 0, 1, &barrier, 0, nullptr, 0, nullptr);
}

// Something logged once (keyed by a hash of what it is about).
bool first_report(Backend& state, uint64_t what) { return state.reported.insert(what).second; }

// The stream's command buffer (a new one forgets what the last one had bound).
VkCommandBuffer stream(Backend& state)
{
    VkCommandBuffer commands = state.frames.stream();
    if (state.frames.take_stream_restarted()) {
        state.bound = BoundState{};
    }
    return commands;
}

// The image a surface draws into (a texture's level 0, a render target's, a depth surface's); none for the others.
Image* attachment_of(Surface* surface)
{
    if (surface == nullptr) {
        return nullptr;
    }
    Image* image = nullptr;
    switch (surface->kind) {
    case SurfaceKind::kTextureLevel:
        image = surface->level == 0 ? &surface->texture->image : nullptr;
        break;
    case SurfaceKind::kRenderTarget:
    case SurfaceKind::kDepth:
        image = &surface->image;
        break;
    case SurfaceKind::kSystemMemory:
        break;
    }
    return image != nullptr && image->attachment_view != VK_NULL_HANDLE ? image : nullptr;
}

bool is_depth(const Image& image) { return (image.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0; }

void end_query_in_pass(VkCommandBuffer commands, Backend& state, Query* query)
{
    vkCmdEndQuery(commands, query->pool, query->slot);
    query->submission = state.frames.serial();
}

void end_pass(Backend& state)
{
    OpenPass& pass = state.pass;
    if (!pass.open) {
        return;
    }
    VkCommandBuffer commands = state.frames.stream();
    for (Query* query : pass.queries) {
        end_query_in_pass(commands, state, query); // (a query still open when its pass ends: its draws so far)
    }
    vkCmdEndRendering(commands);
    for (Image* image : {pass.colour_image, pass.depth_image, pass.motion ? &state.motion.image : nullptr}) {
        if (image != nullptr && image->layout != image->resting) {
            Memory::transition(commands, image, image->resting); // (a texture drawn into: ready to be sampled)
        }
    }
    pass = OpenPass{};
}

// What a clear that opens a pass clears (its load operations).
struct PassClear {
    bool colour = false;
    bool depth = false;
    VkClearColorValue colour_value{};
    float z = 1.0F;
};

// The pass on the device's targets open (the one open kept when it is on them and nothing is to be cleared as it
// opens); false when they can't be drawn into. `secondaries` (round CPU2): a pass whose contents are secondary command
// buffers (emit_draws) - the same attachments, loaded and stored as an inline one.
bool ensure_pass(Backend& state, const PassClear* clear, bool secondaries = false)
{
    const Frames::Quiet quiet(state.frames); // (round CPU2: a kept draw's pass leaves the deferred depth prepass waiting)
    Surface* const colour = core::at(state.targets, 0);
    Surface* const depth = state.depth;
    OpenPass& pass = state.pass;
    if (pass.open && pass.colour == colour && pass.depth == depth && clear == nullptr &&
        pass.motion == motion_wanted(state, colour, pass.colour_image) && pass.secondaries == secondaries) {
        return true;
    }
    end_pass(state);
    Image* const colour_image = attachment_of(colour);
    if (colour_image == nullptr || is_depth(*colour_image)) {
        if (first_report(state, kReportBadTarget)) {
            get_log("vulkan: a draw into a surface that can't be drawn into - skipped");
        }
        return false;
    }
    Image* depth_image = attachment_of(depth);
    if (depth_image != nullptr && (!is_depth(*depth_image) || depth_image->samples != colour_image->samples)) {
        depth_image = nullptr; // (Direct3D 9 would refuse the draw; drawn without depth)
    }
    const VkExtent2D area{
        .width = depth_image ? std::min(colour_image->extent.width, depth_image->extent.width) : colour_image->extent.width,
        .height =
            depth_image ? std::min(colour_image->extent.height, depth_image->extent.height) : colour_image->extent.height};
    VkCommandBuffer commands = stream(state);
    Memory::transition(commands, colour_image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, true);
    if (depth_image != nullptr) {
        Memory::transition(commands, depth_image, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, true);
    }
    VkRenderingAttachmentInfo colour_info{};
    colour_info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    colour_info.imageView = colour_image->attachment_view;
    colour_info.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colour_info.resolveMode = VK_RESOLVE_MODE_NONE;
    colour_info.loadOp = clear != nullptr && clear->colour ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    colour_info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    if (clear != nullptr) {
        colour_info.clearValue.color = clear->colour_value;
    }
    VkRenderingAttachmentInfo depth_info{};
    depth_info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    if (depth_image != nullptr) {
        depth_info.imageView = depth_image->attachment_view;
        depth_info.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth_info.resolveMode = VK_RESOLVE_MODE_NONE;
        depth_info.loadOp = clear != nullptr && clear->depth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        depth_info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        if (clear != nullptr) {
            depth_info.clearValue.depthStencil = {.depth = clear->z, .stencil = 0};
        }
    }
    // NOT ORIGINAL - the upscaler's motion attachment (vulkan_motion.h): second, cleared as the view's first pass opens
    const bool motion = motion_wanted(state, colour, colour_image);
    std::array<VkRenderingAttachmentInfo, 2> colours{colour_info, VkRenderingAttachmentInfo{}};
    if (motion) {
        Image& image = state.motion.image;
        Memory::transition(commands, &image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, state.motion.fresh);
        VkRenderingAttachmentInfo& motion_info = core::at(colours, 1);
        motion_info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        motion_info.imageView = image.attachment_view;
        motion_info.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        motion_info.resolveMode = VK_RESOLVE_MODE_NONE;
        motion_info.loadOp = state.motion.fresh ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        motion_info.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        motion_info.clearValue.color = {.float32 = {kNoMotion, 0.0F, 0.0F, 0.0F}};
        state.motion.fresh = false;
        image.used = state.frames.serial();
    }
    VkRenderingInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    info.flags = secondaries ? VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT : 0U;
    info.renderArea = {.offset = {.x = 0, .y = 0}, .extent = area};
    info.layerCount = 1;
    info.colorAttachmentCount = motion ? 2U : 1U;
    info.pColorAttachments = colours.data();
    info.pDepthAttachment = depth_image != nullptr ? &depth_info : nullptr;
    vkCmdBeginRendering(commands, &info);
    const uint64_t serial = state.frames.serial();
    colour_image->used = serial;
    if (depth_image != nullptr) {
        depth_image->used = serial;
    }
    pass.open = true;
    pass.colour = colour;
    pass.depth = depth;
    pass.colour_image = colour_image;
    pass.depth_image = depth_image;
    pass.motion = motion;
    pass.area = area;
    pass.secondaries = secondaries;
    ++state.stats.passes;
    return true;
}

// The viewport's rectangle within the pass's area.
VkRect2D viewport_rect(const GpuViewport& viewport, VkExtent2D area)
{
    const uint32_t left = std::min(viewport.x, area.width);
    const uint32_t top = std::min(viewport.y, area.height);
    return {.offset = {.x = static_cast<int32_t>(left), .y = static_cast<int32_t>(top)},
            .extent = {.width = std::min(viewport.width, area.width - left),
                       .height = std::min(viewport.height, area.height - top)}};
}

// A draw's dynamic states from its block, in the open pass.
DrawDynamics dynamics_of(const Backend& state, const GpuStateBlock& block, const DrawCall& call)
{
    DrawDynamics out;
    const GpuViewport& from = block.viewport;
    const bool pre_transformed = fvf_pre_transformed(block.vertex_format);
    // (pre-transformed positions carry their own depth: Direct3D 9 doesn't scale it by the viewport's)
    out.viewport = {.x = static_cast<float>(from.x),
                    .y = static_cast<float>(from.y),
                    .width = static_cast<float>(from.width),
                    .height = static_cast<float>(from.height),
                    .minDepth = pre_transformed ? 0.0F : std::clamp(from.min_z, 0.0F, 1.0F),
                    .maxDepth = pre_transformed ? 1.0F : std::clamp(from.max_z, 0.0F, 1.0F)};
    out.scissor = {.offset = {.x = 0, .y = 0}, .extent = state.pass.area};
    if (block.frame_aspect > 0.0F) { // (round CASSETTE3: cut at the viewport's centred frame - GpuStateBlock::frame_aspect)
        const std::array<uint32_t, 2> columns = Gpu::frame_columns(from, block.frame_aspect);
        out.scissor = viewport_rect({.x = std::get<0>(columns), .y = from.y, .width = std::get<1>(columns),
                                      .height = from.height, .min_z = 0.0F, .max_z = 1.0F},
                                     state.pass.area);
    }
    out.cull = cull_mode(block.render_state(GpuRenderState::kCullMode));
    out.topology = topology(call.primitive);
    const bool has_depth = state.pass.depth_image != nullptr;
    out.depth_test = has_depth && block.render_state(GpuRenderState::kZEnable) != 0;
    out.depth_write = has_depth && block.render_state(GpuRenderState::kZWriteEnable) != 0;
    out.depth_compare = compare_op(block.render_state(GpuRenderState::kZFunc));
    out.depth_bias = {std::bit_cast<float>(block.render_state(GpuRenderState::kDepthBias)) * kDepthBiasSteps,
                      std::bit_cast<float>(core::at(block.render_states, kSlopeScaleDepthBias))};
    out.blend_constants = colour_of(block.render_state(GpuRenderState::kBlendFactor));
    return out;
}

// The dynamic states set where they differ from the stream's.
void set_dynamic_states(BoundState& bound, VkCommandBuffer commands, const DrawDynamics& dynamics)
{
    const bool first = !bound.dynamic_set;
    if (first) {
        vkCmdSetFrontFace(commands, VK_FRONT_FACE_CLOCKWISE);
    }
    if (first || !same_bytes(dynamics.viewport, bound.viewport)) {
        vkCmdSetViewport(commands, 0, 1, &dynamics.viewport);
        bound.viewport = dynamics.viewport;
    }
    if (first || !same_bytes(dynamics.scissor, bound.scissor)) {
        vkCmdSetScissor(commands, 0, 1, &dynamics.scissor);
        bound.scissor = dynamics.scissor;
    }
    if (first || dynamics.cull != bound.cull) {
        vkCmdSetCullMode(commands, dynamics.cull);
        bound.cull = dynamics.cull;
    }
    if (first || dynamics.topology != bound.topology) {
        vkCmdSetPrimitiveTopology(commands, dynamics.topology);
        bound.topology = dynamics.topology;
    }
    if (first || dynamics.depth_test != bound.depth_test) {
        vkCmdSetDepthTestEnable(commands, dynamics.depth_test ? VK_TRUE : VK_FALSE);
        bound.depth_test = dynamics.depth_test;
    }
    if (first || dynamics.depth_write != bound.depth_write) {
        vkCmdSetDepthWriteEnable(commands, dynamics.depth_write ? VK_TRUE : VK_FALSE);
        bound.depth_write = dynamics.depth_write;
    }
    if (first || dynamics.depth_compare != bound.depth_compare) {
        vkCmdSetDepthCompareOp(commands, dynamics.depth_compare);
        bound.depth_compare = dynamics.depth_compare;
    }
    if (first || dynamics.depth_bias != bound.depth_bias) {
        vkCmdSetDepthBias(commands, dynamics.depth_bias.front(), 0.0F, dynamics.depth_bias.back());
        bound.depth_bias = dynamics.depth_bias;
    }
    if (first || dynamics.blend_constants != bound.blend_constants) {
        vkCmdSetBlendConstants(commands, dynamics.blend_constants.data());
        bound.blend_constants = dynamics.blend_constants;
    }
    bound.dynamic_set = true;
}

// (round F - a linear, scene-referred frame; Backend::linear_phase) Whether a draw writes linear light: a world view's
// draw into a float target. Its stages' float textures - copies of the world drawn this view - hold linear light too.
bool linear_target(const Backend& state)
{
    return state.linear_phase && state.pass.colour_image != nullptr && state.pass.colour_image->format == kHdrFormat;
}

// The uniform blocks into the ring (when they differ from the last ones copied).
bool set_uniforms(Backend& state, const GpuStateBlock& block, const VertexKey& key, const std::array<Image*, kStageCount>& images)
{
    BoundState& bound = state.bound;
    VertexUniforms vertex{};
    FragmentUniforms fragment{};
    fill_vertex_uniforms(block, &vertex);
    fill_fragment_uniforms(block, &fragment);
    // (round F) the fragment's colour decoded to linear light at its output (y), and the stages whose texture already
    // holds linear light encoded where they are sampled (z: a bit per stage) - the game's colour arithmetic stays the
    // original's, on display-referred values (ff_shaders.cpp fragment_linear_output)
    if (linear_target(state)) {
        uint32_t linear_stages = 0;
        for (uint32_t stage = 0; stage < kStageCount; ++stage) {
            const Image* const image = core::at(images, stage);
            if (image != nullptr && image->format == kHdrFormat) {
                linear_stages |= 1U << stage;
            }
        }
        core::at(fragment.alpha_reference, 1) = 1.0F;
        core::at(fragment.alpha_reference, 2) = static_cast<float>(linear_stages);
    }
    // (NOT ORIGINAL - round BIAS) the stages sampled along the reflection vector - the game's environment maps (w: a bit
    // per stage): a surface lit per pixel takes no albedo from them (ff_shaders.cpp environment_texel_black)
    uint32_t environment_stages = 0;
    for (uint32_t stage = 0; stage < kStageCount; ++stage) {
        if ((key.coord_mask & (1U << stage)) != 0U && core::at(key.coords, stage).gen == TexGen::kCameraSpaceReflection) {
            environment_stages |= 1U << stage;
        }
    }
    core::at(fragment.alpha_reference, 3) = static_cast<float>(environment_stages);
    // (NOT ORIGINAL - round SKIN, engine/gfx/rt_coverage.h) a blended surface's threshold (read by the kept blended draws
    // that write depth - kLightDepthHalf): (round RR2) a half, and the rule's other parts on (y) - but under the comparison
    // switch (rt dev coverage_by_chance: round SKIN's rule - a frame's seed while a jittered temporal resolve draws the view)
    // - and the ray behind the surface's own part (z; rt dev coverage_behind 0: without it), and its part a half or under
    // lit by its kept part beside it (w; rt dev coverage_beside 0: its own rays everywhere); y is 2 where the small
    // shares' light is traced by Russian roulette (kCoverageRouletteShare - an experiment, off: rt dev
    // coverage_roulette 1, and under a temporal resolve alone)
    const bool resolved = state.motion.active && state.motion.resolve;
    const float rule = resolved && rt::dev::on(rt::dev::Key::kCoverageRoulette) ? 2.0F : 1.0F;
    fragment.coverage = {rt::coverage_seed(state.frames.serial(), resolved),
                         rt::dev::count(rt::dev::Key::kCoverageByChance, 0) != 0 ? 0.0F : rule,
                         rt::dev::on(rt::dev::Key::kCoverageBehind) ? 1.0F : 0.0F,
                         rt::dev::on(rt::dev::Key::kCoverageBeside) ? 1.0F : 0.0F};
    // NOT ORIGINAL - the upscaler (vulkan_motion.h): the frame before's transforms; a scaled view's pre-transformed
    // positions put into its drawn part
    if (key.motion != 0U) {
        fill_motion_uniforms(state, block, &vertex);
    } else if (state.motion.active && fvf_pre_transformed(key.fvf)) {
        scale_pre_transformed(state, &vertex);
    }
    if (key.retro != 0U) { // (NOT ORIGINAL - the retro art style's grid: vulkan_style_film.h)
        vertex.retro = retro_vertex_uniform({.width = block.viewport.width, .height = block.viewport.height});
    }
    // (NOT ORIGINAL - round L) the relit light store's physical light x the frame's pre-exposure where it is drawn
    vertex.light_store = {rt::frame_pre_exposure(), 0.0F, 0.0F, 0.0F};
    const auto copy = [&state](const void* data, std::size_t bytes, VkDescriptorBufferInfo* where) {
        const std::span<const uint8_t> raw(static_cast<const uint8_t*>(data), bytes);
        const std::optional<RingSpan> span = state.ring.copy(raw, state.uniform_alignment);
        if (!span) {
            return false;
        }
        *where = {.buffer = span->buffer, .offset = span->offset, .range = bytes};
        return true;
    };
    if (!bound.uniforms_kept || !same_bytes(vertex, bound.vertex_uniforms)) {
        if (!copy(&vertex, sizeof(vertex), &bound.vertex_block)) {
            return false;
        }
        bound.vertex_uniforms = vertex;
    }
    if (!bound.uniforms_kept || !same_bytes(fragment, bound.fragment_uniforms)) {
        if (!copy(&fragment, sizeof(fragment), &bound.fragment_block)) {
            return false;
        }
        bound.fragment_uniforms = fragment;
    }
    bound.uniforms_kept = true;
    return true;
}

bool same_buffer_info(const VkDescriptorBufferInfo& a, const VkDescriptorBufferInfo& b)
{
    return a.buffer == b.buffer && a.offset == b.offset && a.range == b.range;
}

bool same_image_info(const VkDescriptorImageInfo& a, const VkDescriptorImageInfo& b)
{
    return a.sampler == b.sampler && a.imageView == b.imageView && a.imageLayout == b.imageLayout;
}

// (NOT ORIGINAL - rt_detail) The detail textures' sampler: repeating, linear between texels and levels, anisotropic.
SamplerKey detail_sampler_key()
{
    return {.address_u = gpu_value::kAddressWrap,
            .address_v = gpu_value::kAddressWrap,
            .address_w = gpu_value::kAddressWrap,
            .border_colour = 0,
            .mag_filter = gpu_value::kFilterLinear,
            .min_filter = gpu_value::kFilterAnisotropic,
            .mip_filter = gpu_value::kFilterLinear,
            .mip_lod_bias = 0,
            .max_mip_level = 0,
            .max_anisotropy = kDetailAnisotropy};
}

// The draw's descriptors pushed (when they differ from those last pushed; `light_inputs` false: without its light inputs -
// its depth alone drawn).
void push_descriptors(const Backend& state, BoundState& bound, VkCommandBuffer commands, const PreparedDraw& draw,
                      bool light_inputs)
{
    const std::array<VkDescriptorImageInfo, kStageCount>& images = draw.images;
    const SurfaceDescriptors& surface = draw.surface;
    const WaterDescriptors& water = draw.water;
    const SnowDescriptors& snow = draw.snow;
    const PaintDescriptors& paint = draw.paint;
    const WetDescriptors& wet = draw.wet;
    const SurfaceInputDescriptors none;
    const SurfaceInputDescriptors& light = light_inputs ? draw.light : none;
    const bool same_surface = !surface.on || (bound.surface_pushed && same_buffer_info(bound.pushed_surface_block, surface.block) &&
                                              (!surface.has_map || same_image_info(bound.pushed_surface_map, surface.map)) &&
                                              (!surface.has_emission || same_image_info(bound.pushed_emission, surface.emission)));
    // (NOT ORIGINAL - round V; round FL: the view's light inputs are a descriptor set of their own - set 1, bound once
    // for the view's draws)
    if (light.on && light.set != VK_NULL_HANDLE && bound.light_set != light.set) {
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, state.pipelines.layout(), kLightInputsSet, 1,
                                &light.set, 0, nullptr);
        bound.light_set = light.set;
    }
    // (NOT ORIGINAL - round BIND) a see-through surface's own rays (kSurfaceSunTraced, not cel's) read the material table:
    // set 2, the table's descriptor set as it is now (a new generation's when the table grew), bound when it changes
    if (surface.scene != VK_NULL_HANDLE && !surface.cel) {
        const VkDescriptorSet materials = state.materials.descriptor_set();
        if (materials != VK_NULL_HANDLE && bound.material_set != materials) {
            vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, state.pipelines.layout(), kSceneMaterialsSet, 1,
                                    &materials, 0, nullptr);
            bound.material_set = materials;
        }
    }
    const bool same =bound.descriptors_set && same_buffer_info(bound.pushed_vertex_block, draw.vertex_block) &&
                      same_buffer_info(bound.pushed_fragment_block, draw.fragment_block) &&
                      std::ranges::equal(images, bound.images, same_image_info) && same_surface && !surface.cel &&
                      !surface.detail && surface.scene == VK_NULL_HANDLE;
    if (same && !water.on && !snow.on && !paint.on && !wet.on) {
        return;
    }
    constexpr std::size_t kWaterWrites = 5; // (NOT ORIGINAL - rt_water's: kWaterUniformsBinding - kWaterWavesBinding)
    constexpr std::size_t kDetailWrites = 2; // (NOT ORIGINAL - rt_detail's: kDetailUniformsBinding, kDetailMapBinding)
    constexpr std::size_t kSnowWrites = 3;   // (NOT ORIGINAL - snow's: kSnowUniformsBinding, kSnowSkyBinding, the map)
    constexpr std::size_t kPaintWrites = 3;  // (NOT ORIGINAL - paint's: kPaintUniformsBinding - kPaintPlaceBinding)
    constexpr std::size_t kWetWrites = 2;    // (NOT ORIGINAL - rain's: kWetUniformsBinding, kWetMapBinding)
    constexpr std::size_t kEmissionWrites = 1; // (NOT ORIGINAL - round SUBPIX: kEmissionMapBinding)
    std::array<VkWriteDescriptorSet,
               2 + kStageCount + 4 + kWaterWrites + kDetailWrites + kSnowWrites + kPaintWrites + kWetWrites + kEmissionWrites>
        writes{};
    for (VkWriteDescriptorSet& write : writes) {
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.descriptorCount = 1;
    }
    core::at(writes, 0).dstBinding = kVertexUniformsBinding;
    core::at(writes, 0).descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    core::at(writes, 0).pBufferInfo = &draw.vertex_block;
    core::at(writes, 1).dstBinding = kFragmentUniformsBinding;
    core::at(writes, 1).descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    core::at(writes, 1).pBufferInfo = &draw.fragment_block;
    for (uint32_t stage = 0; stage < kStageCount; ++stage) {
        VkWriteDescriptorSet& write = core::at(writes, 2 + stage);
        write.dstBinding = kFirstTextureBinding + stage;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &core::at(images, stage);
    }
    uint32_t count = 2 + kStageCount;
    if (surface.on) {
        VkWriteDescriptorSet& block = core::at(writes, count++);
        block.dstBinding = kSurfaceUniformsBinding;
        block.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        block.pBufferInfo = &surface.block;
        if (surface.has_map) {
            VkWriteDescriptorSet& map = core::at(writes, count++);
            map.dstBinding = kSurfaceMapBinding;
            map.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            map.pImageInfo = &surface.map;
        }
        if (surface.has_emission) { // (NOT ORIGINAL - round SUBPIX: a relit draw's emission map)
            VkWriteDescriptorSet& emission = core::at(writes, count++);
            emission.dstBinding = kEmissionMapBinding;
            emission.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            emission.pImageInfo = &surface.emission;
        }
    }
    // (added by cel shading) its block, and the scene for the ray queries; a cel draw's descriptors are always pushed
    const VkWriteDescriptorSetAccelerationStructureKHR scene{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .pNext = nullptr,
        .accelerationStructureCount = 1,
        .pAccelerationStructures = &surface.scene};
    if (surface.cel) {
        VkWriteDescriptorSet& block = core::at(writes, count++);
        block.dstBinding = kCelUniformsBinding;
        block.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        block.pBufferInfo = &surface.cel_block;
    }
    if (surface.scene != VK_NULL_HANDLE) { // (a cel draw's, or - round SKIN2 - a see-through surface's own sun rays)
        VkWriteDescriptorSet& traced = core::at(writes, count++);
        traced.pNext = &scene;
        traced.dstBinding = kCelSceneBinding;
        traced.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    }
    if (water.on) { // (NOT ORIGINAL - rt_water: the water's block, the copy behind it, the sky, the ripples)
        VkWriteDescriptorSet& block = core::at(writes, count++);
        block.dstBinding = kWaterUniformsBinding;
        block.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        block.pBufferInfo = &water.block;
        const std::array<std::pair<uint32_t, const VkDescriptorImageInfo*>, 4> images_of_water{{
            {kWaterSceneBinding, &water.scene},
            {kWaterDepthBinding, &water.depth},
            {kWaterSkyBinding, &water.sky},
            {kWaterWavesBinding, &water.waves},
        }};
        for (const auto& [binding, info] : images_of_water) {
            VkWriteDescriptorSet& image = core::at(writes, count++);
            image.dstBinding = binding;
            image.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            image.pImageInfo = info;
        }
    }
    if (surface.detail) { // (NOT ORIGINAL - rt_detail / rt_delight: the detail layer's block and texture)
        VkWriteDescriptorSet& block = core::at(writes, count++);
        block.dstBinding = kDetailUniformsBinding;
        block.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        block.pBufferInfo = &surface.detail_block;
        if (surface.has_detail_map) {
            VkWriteDescriptorSet& map = core::at(writes, count++);
            map.dstBinding = kDetailMapBinding;
            map.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            map.pImageInfo = &surface.detail_map;
        }
    }
    if (snow.on) { // (NOT ORIGINAL - snow: its block and the sky map)
        VkWriteDescriptorSet& block = core::at(writes, count++);
        block.dstBinding = kSnowUniformsBinding;
        block.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        block.pBufferInfo = &snow.block;
        VkWriteDescriptorSet& sky = core::at(writes, count++);
        sky.dstBinding = kSnowSkyBinding;
        sky.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        sky.pImageInfo = &snow.sky;
    }
    // (NOT ORIGINAL - round W: the snow's reach - the precipitation occlusion map at the rain's binding, unless the wet
    // ground pushes it below)
    if (snow.on && snow.map_on && !wet.on) {
        VkWriteDescriptorSet& map = core::at(writes, count++);
        map.dstBinding = kWetMapBinding;
        map.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        map.pImageInfo = &snow.map;
    }
    if (paint.on) { // (NOT ORIGINAL - paint: its block, the coats and their places)
        VkWriteDescriptorSet& block = core::at(writes, count++);
        block.dstBinding = kPaintUniformsBinding;
        block.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        block.pBufferInfo = &paint.block;
        VkWriteDescriptorSet& coats = core::at(writes, count++);
        coats.dstBinding = kPaintCoatBinding;
        coats.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        coats.pImageInfo = &paint.coats;
        VkWriteDescriptorSet& places = core::at(writes, count++);
        places.dstBinding = kPaintPlaceBinding;
        places.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        places.pImageInfo = &paint.places;
    }
    if (wet.on) { // (NOT ORIGINAL - rain: its block and the precipitation occlusion map)
        VkWriteDescriptorSet& block = core::at(writes, count++);
        block.dstBinding = kWetUniformsBinding;
        block.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        block.pBufferInfo = &wet.block;
        VkWriteDescriptorSet& map = core::at(writes, count++);
        map.dstBinding = kWetMapBinding;
        map.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        map.pImageInfo = &wet.map;
    }
    vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, state.pipelines.layout(), 0, count, writes.data());
    bound.images = images;
    bound.pushed_vertex_block = draw.vertex_block;
    bound.pushed_fragment_block = draw.fragment_block;
    // (added by cel shading: the next draw pushes again - its block is per draw; so the detail layer's)
    bound.descriptors_set = !surface.cel && !surface.detail && surface.scene == VK_NULL_HANDLE; // (round SKIN2: the scene too)
    bound.surface_pushed = surface.on;
    bound.pushed_surface_block = surface.block;
    bound.pushed_surface_map = surface.map;
    bound.pushed_emission = surface.emission;
}

// (NOT ORIGINAL - rt_pbr) The draw's SurfaceUniforms into the ring (the vertex block's lights as just filled).
bool set_surface_uniforms(Backend& state, const GpuStateBlock& block, const SurfaceDraw& draw, uint8_t flags,
                          VkDescriptorBufferInfo* where)
{
    SurfaceUniforms uniforms{};
    fill_surface_uniforms(block, state.bound.vertex_uniforms, draw, state.frames.serial(), &uniforms);
    if ((flags & kSurfaceSunTraced) != 0U && (flags & kSurfaceCel) == 0U) {
        fill_eye_to_world(block, &uniforms.eye_to_world); // (round SKIN2: its fragments' own sun rays start in the world)
        uniforms.local_lights = surface_light_forward_lights(state); // (round VEIL: ... and their lamps)
    }
    // (round M) the roughest texel whose environment the reflections pass traces for this surface (0: it traces none -
    // the light store's estimate stands everywhere)
    std::get<1>(uniforms.params) = draw.traced && rt_reflections_active(state) ? kReflectionRoughest : 0.0F;
    BoundState& bound = state.bound;
    if (bound.surface_kept && same_bytes(uniforms, bound.surface_uniforms)) {
        *where = bound.surface_block;
        return true;
    }
    const void* const data = &uniforms;
    const std::span<const uint8_t> raw(static_cast<const uint8_t*>(data), sizeof(uniforms));
    const std::optional<RingSpan> span = state.ring.copy(raw, state.uniform_alignment);
    if (!span) {
        return false;
    }
    bound.surface_block = {.buffer = span->buffer, .offset = span->offset, .range = sizeof(uniforms)};
    bound.surface_uniforms = uniforms;
    bound.surface_kept = true;
    *where = bound.surface_block;
    return true;
}

PipelineKey pipeline_key(const Backend& state, const GpuStateBlock& block, const ShaderKey& shaders, GpuPrimitive primitive);

// (added by cel shading, vulkan_cel_draw.h) A cel draw's block (and the scene for its ray queries) into the ring.
bool set_cel_descriptors(Backend& state, const GpuStateBlock& block, uint8_t surface, SurfaceDescriptors* descriptors)
{
    if ((surface & kSurfaceCel) == 0U) {
        return true;
    }
    CelUniforms cel_uniforms{};
    fill_cel_uniforms(state, block, &cel_uniforms);
    const void* const data = &cel_uniforms;
    const std::optional<RingSpan> span =
        state.ring.copy(std::span<const uint8_t>(static_cast<const uint8_t*>(data), sizeof(cel_uniforms)), state.uniform_alignment);
    if (!span) {
        return false;
    }
    descriptors->cel = true;
    descriptors->cel_block = {.buffer = span->buffer, .offset = span->offset, .range = sizeof(cel_uniforms)};
    if ((surface & kSurfaceSunTraced) != 0U) {
        descriptors->scene = cel_scene();
    }
    return true;
}

// (NOT ORIGINAL - rt_pbr) A draw lit per pixel's descriptors filled (its block in the ring, its map); nothing for one
// that isn't. False: the ring is full.
struct SurfaceSource {
    SurfaceDraw surface;
    uint8_t flags = 0;          // the key's surface bits
    const Image* image = nullptr; // the map's image (null: the blank texture)
    VkSampler sampler = VK_NULL_HANDLE; // stage 0's
    // (added by the detail materials) the key's detail bits, the kind's texture's image and its sampler (repeating)
    uint8_t detail = 0;
    const Image* detail_image = nullptr;
    VkSampler detail_sampler = VK_NULL_HANDLE;
    const Image* emission_image = nullptr; // (round SUBPIX) a relit draw's emission map (null: the blank texture)
};

// (NOT ORIGINAL - rt_detail / rt_delight) A draw's DetailUniforms into the ring and its texture; nothing without the bits.
bool set_detail_descriptors(Backend& state, const SurfaceSource& source, SurfaceDescriptors* out)
{
    if (source.detail == 0U) {
        return true;
    }
    // (round STILL: with the level bias the detail sampler is made with - the layer's fade reads the level it samples)
    DetailUniforms uniforms = source.surface.detail_uniforms;
    std::get<3>(uniforms.delight) = upscale_texture_lod_bias();
    const void* const data = &uniforms;
    const std::optional<RingSpan> span =
        state.ring.copy(std::span<const uint8_t>(static_cast<const uint8_t*>(data), sizeof(uniforms)), state.uniform_alignment);
    if (!span) {
        return false;
    }
    out->detail = true;
    out->detail_block = {.buffer = span->buffer, .offset = span->offset, .range = sizeof(uniforms)};
    if ((source.detail & kDetailMaterial) != 0U) {
        const Image& shown = source.detail_image != nullptr ? *source.detail_image : state.blank;
        out->has_detail_map = true;
        out->detail_map = {.sampler = source.detail_sampler, .imageView = shown.view, .imageLayout = shown.layout};
    }
    return true;
}
bool surface_descriptors_for(Backend& state, const GpuStateBlock& block, const SurfaceSource& source, SurfaceDescriptors* out)
{
    if (source.flags == 0) {
        return true;
    }
    out->on = true;
    if (!set_surface_uniforms(state, block, source.surface, source.flags, &out->block)) {
        return false;
    }
    if ((source.flags & kSurfaceMap) != 0U) {
        const Image& shown = source.image != nullptr ? *source.image : state.blank;
        out->has_map = true;
        out->map = {.sampler = source.sampler, .imageView = shown.view, .imageLayout = shown.layout};
    }
    // (round SUBPIX) a relit draw's emission map, sampled with stage 0's sampler (its addressing, filter and level bias:
    // where the colour's texel is read). A relit mesh without one emits nothing (its store's emission is 0 there).
    if ((source.flags & kSurfaceRelit) != 0U) {
        const Image& shown = source.emission_image != nullptr ? *source.emission_image : state.blank;
        out->has_emission = true;
        out->emission = {.sampler = source.sampler, .imageView = shown.view, .imageLayout = shown.layout};
    }
    if (!set_detail_descriptors(state, source, out)) { // (added by the detail materials)
        return false;
    }
    if ((source.flags & kSurfaceSunTraced) != 0U && (source.flags & kSurfaceCel) == 0U) {
        out->scene = cel_scene(); // (round SKIN2: a see-through surface's fragments trace their own sun - the frame's TLAS)
    }
    return set_cel_descriptors(state, block, source.flags, out); // (added by cel shading)
}

// (round LD2) The world's light store at binding 2 (light_store.h), vertex for vertex from its start.
VkBuffer cel_stream_of(Backend& state, uint8_t vertex_surface, Buffer* stream)
{
    if ((vertex_surface & (kVertexCelStream | kVertexRelitColour)) == 0U || stream == nullptr) {
        return VK_NULL_HANDLE;
    }
    return cel_stream_buffer(state, stream);
}
// (round RAMP1) A mesh's shading normals at binding 3 (render_pc/mesh_normals.h), vertex for vertex from their start.
void bind_normal_stream(VkCommandBuffer commands, VkBuffer normals)
{
    if (normals == VK_NULL_HANDLE) {
        return;
    }
    const VkDeviceSize offset = 0;
    const VkDeviceSize stride = 3 * sizeof(float);
    vkCmdBindVertexBuffers2(commands, kNormalStreamBinding, 1, &normals, &offset, nullptr, &stride);
}
void bind_cel_stream(VkCommandBuffer commands, VkBuffer stream_buffer)
{
    if (stream_buffer == VK_NULL_HANDLE) {
        return;
    }
    const VkDeviceSize stream_offset = 0;
    const VkDeviceSize stream_stride = rt::kStoreBytes;
    vkCmdBindVertexBuffers2(commands, kCelStreamBinding, 1, &stream_buffer, &stream_offset, nullptr, &stream_stride);
}

// The draw itself (its indices bound when they changed).
void issue_draw(BoundState& bound, VkCommandBuffer commands, const DrawCall& call)
{
    if (call.indexed) {
        if (call.index_buffer != bound.index_buffer || call.index_offset != bound.index_offset ||
            call.index_type != bound.index_type) {
            vkCmdBindIndexBuffer(commands, call.index_buffer, call.index_offset, call.index_type);
            bound.index_buffer = call.index_buffer;
            bound.index_offset = call.index_offset;
            bound.index_type = call.index_type;
        }
        vkCmdDrawIndexed(commands, call.vertices, 1, call.first_index, call.base_vertex, 0);
    } else {
        vkCmdDraw(commands, call.vertices, 1, call.first_vertex, 0);
    }
}

// (added by cel shading) A lit object's outline: the same vertices again as an inverted hull - pushed out along their
// normals, the faces turned toward the camera culled, its colour the ink (the draw's descriptors as pushed). Its
// pipeline; VK_NULL_HANDLE: no hull (not wanted, or its pipeline couldn't be made).
VkPipeline cel_hull_pipeline(Backend& state, const GpuStateBlock& block, const ShaderKey& shaders, GpuPrimitive primitive,
                             bool wanted)
{
    if (!wanted || (shaders.fragment.surface & kSurfaceLit) == 0U) {
        return VK_NULL_HANDLE;
    }
    ShaderKey hull = shaders;
    hull.fragment.surface = static_cast<uint8_t>(kSurfaceLighting | kSurfaceCel | kSurfaceLit | kSurfaceCelHull);
    hull.fragment.water = 0;
    hull = normalised(hull);
    if ((hull.fragment.surface & kSurfaceCelHull) == 0U) {
        return VK_NULL_HANDLE;
    }
    std::string error;
    return state.pipelines.pipeline(pipeline_key(state, block, hull, primitive), &error);
}
void draw_cel_hull(BoundState& bound, VkCommandBuffer commands, VkPipeline pipeline, const DrawCall& call)
{
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    bound.pipeline = pipeline;
    vkCmdSetCullMode(commands, VK_CULL_MODE_FRONT_BIT);
    bound.cull = VK_CULL_MODE_FRONT_BIT;
    issue_draw(bound, commands, call);
}

// A texture's image made ready to be sampled; null (the blank texture) when there is none, it was released while still
// set, or the open pass draws into it.
Image* image_to_sample(Backend& state, Texture* texture)
{
    const Frames::Quiet quiet(state.frames); // (round CPU2: so do its textures made ready)
    if (texture == nullptr || !state.textures.contains(texture)) {
        return nullptr;
    }
    Image* image = &texture->image;
    if (image->layout != image->resting) {
        if (state.pass.open && (image == state.pass.colour_image || image == state.pass.depth_image)) {
            return nullptr; // (sampled while drawn into)
        }
        VkCommandBuffer commands = outside_pass(state);
        Memory::transition(commands, image, image->resting);
        image->used = state.frames.serial();
    }
    return image;
}

// The stages' textures a draw samples: each one's image (null: the blank texture), made ready to be sampled.
std::array<Image*, kStageCount> sampled_images(Backend& state, const GpuStateBlock& block, uint32_t sampled)
{
    std::array<Image*, kStageCount> images{};
    for (std::size_t stage = 0; stage < kStageCount; ++stage) {
        if ((sampled & (1U << stage)) == 0U) {
            continue;
        }
        Texture* const texture = core::at(block.textures, stage) ? object(core::at(block.textures, stage)) : nullptr;
        core::at(images, stage) = image_to_sample(state, texture);
    }
    return images;
}

uint8_t topology_class(GpuPrimitive primitive)
{
    switch (primitive) {
    case GpuPrimitive::kPointList:
        return 0;
    case GpuPrimitive::kLineList:
    case GpuPrimitive::kLineStrip:
        return 1;
    default:
        return 2;
    }
}

PipelineKey pipeline_key(const Backend& state, const GpuStateBlock& block, const ShaderKey& shaders,
                         GpuPrimitive primitive)
{
    PipelineKey key;
    key.shaders = shaders;
    key.colour_format = static_cast<uint32_t>(state.pass.colour_image->format);
    key.depth_format =
        state.pass.depth_image != nullptr ? static_cast<uint32_t>(state.pass.depth_image->format) : VK_FORMAT_UNDEFINED;
    key.samples = static_cast<uint8_t>(state.pass.colour_image->samples);
    key.topology_class = topology_class(primitive);
    key.wireframe = block.render_state(GpuRenderState::kFillMode) == gpu_value::kFillWireframe &&
                            state.context.enabled_features().fillModeNonSolid == VK_TRUE
                        ? 1
                        : 0;
    key.blend = block.render_state(GpuRenderState::kAlphaBlendEnable) != 0 ? 1 : 0;
    if (key.blend != 0) {
        key.source_blend = static_cast<uint8_t>(block.render_state(GpuRenderState::kSrcBlend));
        key.dest_blend = static_cast<uint8_t>(block.render_state(GpuRenderState::kDestBlend));
        key.blend_operation = static_cast<uint8_t>(block.render_state(GpuRenderState::kBlendOp));
        // (NOT ORIGINAL - round RG) one x the source + zero x what is there (added or subtracted) is no blend: the game
        // draws most of its opaque passes so. The same colour either way; the upscaler's motion attachment
        // (vulkan_motion.h) takes such a draw as the opaque one it is - its motion written, no share of a blended draw
        // in the reactive mask (before, every such pixel - the world, the skater - was "blended": motion from the
        // camera alone, and the reactive mask 0.9 over the whole frame)
        if (key.source_blend == gpu_value::kBlendOne && key.dest_blend == gpu_value::kBlendZero &&
            (key.blend_operation == gpu_value::kBlendOpAdd || key.blend_operation == gpu_value::kBlendOpSubtract)) {
            key.blend = 0;
            key.source_blend = 0;
            key.dest_blend = 0;
            key.blend_operation = 0;
        }
    }
    key.write_mask = static_cast<uint8_t>(block.render_state(GpuRenderState::kColourWriteEnable) & kWriteMaskBits);
    key.motion = state.pass.motion ? 1 : 0; // (NOT ORIGINAL: the upscaler's motion attachment)
    // (NOT ORIGINAL - round RG) a blended draw that writes depth is the pixel's surface - what the depth the upscaler is
    // given says: its motion written as an opaque draw's, no share in the reactive mask (the alpha-blended walls, the
    // fences, the skater's shoes drawn so were each "0.9 the current frame's" before - Ray Reconstruction biased to the
    // noisy frame over whole surfaces)
    if (key.motion != 0U && key.blend != 0U && block.render_state(GpuRenderState::kZEnable) != 0 &&
        block.render_state(GpuRenderState::kZWriteEnable) != 0) {
        key.motion = kMotionSurface;
    }
    key.layer = key.blend != 0U ? surface_light_layer_key() : 0; // (round RG: Ray Reconstruction's transparency layer)
    return key;
}

void log_stats(Backend& state)
{
    const PipelineStats made = state.pipelines.stats();
    DrawStats& stats = state.stats;
    const double frames = static_cast<double>(std::max<uint64_t>(stats.frames, 1));
    // (round SLOT) the frame slot's waits - at the frames' start (begin_scene) or early, by a use before it
    const Frames::SlotWaits slot_waits = state.frames.take_slot_waits();
    stats.wait_seconds += slot_waits.seconds;
    get_log("vulkan: frame %llu: %u pipelines (%u refused), shaders %u compiled in %.1f s and %u from the disk cache, "
            "pipelines made in %.1f s (%u from the pipeline cache, %u not; %u while drawing in %.2f s, %u ahead; %u draws without their traced light meanwhile); %.2f ms a frame (%.2f ms of it waiting for the device and the swapchain), %.0f draws and %.1f passes a frame over the last %llu; uploads "
            "%llu (%.1f MB) in %.2f s; %llu waits for the device; %.0f draws a frame recorded in parallel (%.1f command "
            "buffers); %.0f draws a frame prepared from cached translations (%.1f translated and kept)",
            static_cast<unsigned long long>(state.frame), static_cast<unsigned>(made.pipelines),
            static_cast<unsigned>(made.refused), static_cast<unsigned>(made.shaders_compiled), made.compile_seconds,
            static_cast<unsigned>(made.shaders_from_disk), made.pipeline_seconds, static_cast<unsigned>(made.from_parts),
            static_cast<unsigned>(made.not_from_parts), static_cast<unsigned>(made.made_drawing),
            made.drawing_seconds, static_cast<unsigned>(made.made_ahead), static_cast<unsigned>(made.fallbacks),
            stats.frame_seconds * kMilliseconds / frames, stats.wait_seconds * kMilliseconds / frames,
            static_cast<double>(stats.draws) / frames,
            static_cast<double>(stats.passes) / frames, static_cast<unsigned long long>(stats.frames),
            static_cast<unsigned long long>(stats.uploads), static_cast<double>(stats.upload_bytes) / kMegabyte,
            stats.upload_seconds, static_cast<unsigned long long>(stats.finishes),
            static_cast<double>(stats.parallel_draws) / frames, static_cast<double>(stats.parallel_chunks) / frames,
            static_cast<double>(stats.translations_reused) / frames, static_cast<double>(stats.translations_made) / frames);
    get_log("vulkan: memory by type:%s", state.memory.type_usage_text().c_str()); // (round TWIN16)
    const std::string_view early_file = slot_waits.early != 0 ? slot_waits.first_early.file_name() : "";
    const std::size_t slash = early_file.find_last_of("\\/");
    const std::string first_early =
        slot_waits.early != 0 ? text::format(" (the first by %s:%u)",
                                             std::string(slash == std::string_view::npos ? early_file : early_file.substr(slash + 1)).c_str(),
                                             static_cast<unsigned>(slot_waits.first_early.line()))
                              : std::string();
    get_log("vulkan: the frame slot waited for at %llu frames' start, early at %llu%s; %.2f ms a frame waiting for it",
            static_cast<unsigned long long>(slot_waits.at_start), static_cast<unsigned long long>(slot_waits.early),
            first_early.c_str(), slot_waits.seconds * kMilliseconds / frames);
    const double last = stats.last_present;
    stats = DrawStats{};
    stats.last_present = last;
    stats.last_log = last;
}

// --- the gamma ramp (Gpu::set_gamma_ramp) ---------------------------------------------------------------------------
// Direct3D 9 gives a swap chain's ramp to the display hardware, full screen only (D3DCAPS2_FULLSCREENGAMMA; in a window
// it is ignored without an error); the hardware looks each channel's 8-bit value up in its 256 entries and shows the
// entry's top 8 bits. Vulkan has no ramp: in full screen the frame goes through a pass that does the same lookup before
// it is copied into the swapchain's image - skipped when the ramp leaves every value as it is (the game's default).

// A full-screen pass's fragment shader: each pixel of t0 (the frame) looked up in the ramp's entries (the fragment
// uniform block's place, as 256 vec4s: red, green, blue, unused - each entry's top 8 bits as 0 - 1).
constexpr const char* kGammaFragment = R"(#version 450
layout(set = 0, binding = 1, std140) uniform Ramp { vec4 entry[256]; } ramp;
layout(set = 0, binding = 2) uniform sampler2D t0;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 o_colour;
void main()
{
    vec4 texel = texelFetch(t0, ivec2(gl_FragCoord.xy), 0);
    ivec3 at = ivec3(clamp(floor(texel.rgb * 255.0 + 0.5), 0.0, 255.0));
    o_colour = vec4(ramp.entry[at.r].r, ramp.entry[at.g].g, ramp.entry[at.b].b, texel.a);
}
)";

constexpr std::size_t kGammaEntries = kGpuGammaSteps;
constexpr uint32_t kRampTopByteShift = 8;
constexpr float kRampByteScale = 255.0F;

// The ramp's entries as the pass reads them; none when the ramp changes nothing.
std::optional<std::array<Float4, kGammaEntries>> gamma_entries(const GpuGammaRamp& ramp)
{
    std::array<Float4, kGammaEntries> entries{};
    bool identity = true;
    for (std::size_t index = 0; index < kGammaEntries; ++index) {
        Float4& entry = core::at(entries, index);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            const uint32_t top = static_cast<uint32_t>(core::at(core::at(ramp, channel), index)) >> kRampTopByteShift;
            identity = identity && top == index;
            core::at(entry, channel) = static_cast<float>(top) / kRampByteScale;
        }
        core::at(entry, 3) = 1.0F;
    }
    if (identity) {
        return std::nullopt;
    }
    return entries;
}

// An image of the frame's size and format made (again, when either changed) for the gamma pass.
bool ensure_gamma_image(Backend& state, Image* image, const Image& like, VkImageUsageFlags usage)
{
    if (image->image != VK_NULL_HANDLE && image->extent.width == like.extent.width &&
        image->extent.height == like.extent.height && image->format == like.format) {
        return true;
    }
    retire_image(state, image);
    const ImageRequest request{.format = like.format,
                               .aspect = VK_IMAGE_ASPECT_COLOR_BIT,
                               .extent = like.extent,
                               .levels = 1,
                               .samples = VK_SAMPLE_COUNT_1_BIT,
                               .usage = usage,
                               .alpha_one = false};
    return state.memory.create_image(request, image);
}

} // namespace

bool gamma_ramp_applies(const Backend& state) { return !state.settings.windowed && gamma_entries(state.gamma).has_value(); }

Image* record_gamma_pass(Backend& state, Image* frame)
{
    const std::optional<std::array<Float4, kGammaEntries>> entries = gamma_entries(state.gamma);
    if (!entries) {
        return nullptr;
    }
    if (!ensure_gamma_image(state, &state.gamma_source, *frame,
                            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
        !ensure_gamma_image(state, &state.gamma_target, *frame,
                            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) {
        return nullptr;
    }
    std::string error;
    const VkPipeline pipeline = state.pipelines.screen_pass(frame->format, kGammaFragment, &error);
    const void* const bytes = entries->data();
    const std::span<const uint8_t> raw(static_cast<const uint8_t*>(bytes), sizeof(*entries));
    const std::optional<RingSpan> block = state.ring.copy(raw, state.uniform_alignment);
    if (pipeline == VK_NULL_HANDLE || !block) {
        if (first_report(state, kReportGamma)) {
            get_log("vulkan: no gamma pass (%s) - the frame shown without the ramp", error.c_str());
        }
        return nullptr;
    }
    VkCommandBuffer commands = outside_pass(state);
    // the frame copied into an image the pass can sample
    Memory::transition(commands, frame, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    Memory::transition(commands, &state.gamma_source, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, true);
    const VkImageSubresourceLayers layers{
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .mipLevel = 0, .baseArrayLayer = 0, .layerCount = 1};
    const VkImageCopy copy{.srcSubresource = layers,
                           .srcOffset = {},
                           .dstSubresource = layers,
                           .dstOffset = {},
                           .extent = {.width = frame->extent.width, .height = frame->extent.height, .depth = 1}};
    vkCmdCopyImage(commands, frame->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, state.gamma_source.image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    Memory::transition(commands, frame, frame->resting);
    Memory::transition(commands, &state.gamma_source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    // the pass: one triangle over the target
    Memory::transition(commands, &state.gamma_target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, true);
    VkRenderingAttachmentInfo colour{};
    colour.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    colour.imageView = state.gamma_target.attachment_view;
    colour.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colour.resolveMode = VK_RESOLVE_MODE_NONE;
    colour.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colour.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    const VkExtent2D area{.width = frame->extent.width, .height = frame->extent.height};
    VkRenderingInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    info.renderArea = {.offset = {.x = 0, .y = 0}, .extent = area};
    info.layerCount = 1;
    info.colorAttachmentCount = 1;
    info.pColorAttachments = &colour;
    vkCmdBeginRendering(commands, &info);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const VkViewport viewport{.x = 0.0F,
                              .y = 0.0F,
                              .width = static_cast<float>(area.width),
                              .height = static_cast<float>(area.height),
                              .minDepth = 0.0F,
                              .maxDepth = 1.0F};
    vkCmdSetViewport(commands, 0, 1, &viewport);
    const VkRect2D scissor{.offset = {.x = 0, .y = 0}, .extent = area};
    vkCmdSetScissor(commands, 0, 1, &scissor);
    const VkDescriptorBufferInfo ramp{.buffer = block->buffer, .offset = block->offset, .range = raw.size()};
    const VkDescriptorImageInfo image{.sampler = state.samplers.sampler(SamplerKey{}),
                                      .imageView = state.gamma_source.view,
                                      .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    std::array<VkWriteDescriptorSet, 2> writes{};
    for (VkWriteDescriptorSet& write : writes) {
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.descriptorCount = 1;
    }
    writes.front().dstBinding = kFragmentUniformsBinding;
    writes.front().descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    writes.front().pBufferInfo = &ramp;
    writes.back().dstBinding = kFirstTextureBinding;
    writes.back().descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes.back().pImageInfo = &image;
    vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, state.pipelines.layout(), 0,
                              static_cast<uint32_t>(writes.size()), writes.data());
    vkCmdDraw(commands, 3, 1, 0, 0);
    vkCmdEndRendering(commands);
    state.bound = BoundState{}; // (the pipeline, descriptors and dynamic states the draws had are gone)
    const uint64_t serial = state.frames.serial();
    frame->used = serial;
    state.gamma_source.used = serial;
    state.gamma_target.used = serial;
    return &state.gamma_target;
}

namespace {

// The back buffer copied into the swapchain's image `index` (resolved first when it is multisampled).
void record_present_copy(Backend& state, uint32_t index)
{
    VkCommandBuffer commands = stream(state);
    Image* source = &state.back_buffer->image;
    if (source->samples != VK_SAMPLE_COUNT_1_BIT) {
        Image& resolved = state.present_source;
        if (resolved.image == VK_NULL_HANDLE || resolved.extent.width != source->extent.width ||
            resolved.extent.height != source->extent.height || resolved.format != source->format) {
            retire_image(state, &resolved);
            const ImageRequest request{.format = source->format,
                                       .aspect = VK_IMAGE_ASPECT_COLOR_BIT,
                                       .extent = source->extent,
                                       .levels = 1,
                                       .samples = VK_SAMPLE_COUNT_1_BIT,
                                       .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                       .alpha_one = false};
            if (!state.memory.create_image(request, &resolved)) {
                return;
            }
        }
        Memory::record_resolve(commands, source, &resolved);
        source = &resolved;
    }
    if (!state.settings.windowed) {
        if (Image* const corrected = record_gamma_pass(state, source)) {
            source = corrected; // (full screen: through the gamma ramp)
        }
    }
    const VkImage target = state.context.swapchain_image(index);
    const VkExtent2D size = state.context.extent();
    Memory::transition(commands, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    const VkImageSubresourceRange range{
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .baseMipLevel = 0, .levelCount = 1, .baseArrayLayer = 0, .layerCount = 1};
    VkImageMemoryBarrier to_copy{};
    to_copy.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    to_copy.srcAccessMask = 0;
    to_copy.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_copy.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    to_copy.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_copy.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_copy.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_copy.image = target;
    to_copy.subresourceRange = range;
    // (the acquire's semaphore is waited for at the transfer stage)
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &to_copy);
    const VkImageSubresourceLayers layers{
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .mipLevel = 0, .baseArrayLayer = 0, .layerCount = 1};
    VkImageBlit region{};
    region.srcSubresource = layers;
    region.srcOffsets[1] = {.x = static_cast<int32_t>(source->extent.width),
                            .y = static_cast<int32_t>(source->extent.height), .z = 1};
    region.dstSubresource = layers;
    region.dstOffsets[1] = {.x = static_cast<int32_t>(size.width), .y = static_cast<int32_t>(size.height), .z = 1};
    vkCmdBlitImage(commands, source->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_LINEAR);
    VkImageMemoryBarrier to_present = to_copy;
    to_present.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_present.dstAccessMask = 0;
    to_present.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_present.newLayout = state.context.present_layout(); // (NOT ORIGINAL - a swapchain owner's: frame generation)
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr,
                         0, nullptr, 1, &to_present);
    Memory::transition(commands, source, source->resting);
    source->used = state.frames.serial();
}

} // namespace

bool create_draw_objects(Backend& state)
{
    if (!state.context.draws_supported()) {
        get_log("vulkan: the device has no dynamic rendering or push descriptors - it can't draw");
        return false;
    }
    if (!state.staging.init(&state.memory, VK_BUFFER_USAGE_TRANSFER_SRC_BIT) ||
        !state.frames.init(state.context, &state.memory, {.draws = &state.ring, .staging = &state.staging})) {
        return false;
    }
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(state.context.physical_device(), &properties);
    state.uniform_alignment = std::max<VkDeviceSize>(properties.limits.minUniformBufferOffsetAlignment, kLeastUniformAlignment);
    state.draws_made = true;
    // the blank texture: one opaque white texel
    const ImageRequest request{.format = VK_FORMAT_B8G8R8A8_UNORM,
                               .aspect = VK_IMAGE_ASPECT_COLOR_BIT,
                               .extent = {.width = 1, .height = 1},
                               .levels = 1,
                               .samples = VK_SAMPLE_COUNT_1_BIT,
                               .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                               .alpha_one = false};
    if (!state.memory.create_image(request, &state.blank)) {
        return false;
    }
    const std::optional<RingSpan> staged = state.staging.copy(kBlankTexel, kStagingAlignment);
    if (!staged) {
        return false;
    }
    Memory::record_upload_level(state.frames.uploads(), &state.blank, 0,
                                {.buffer = staged->buffer, .offset = staged->offset});
    state.stats.last_present = seconds_now();
    state.stats.last_log = state.stats.last_present;
    get_log("vulkan: drawing on %s (dynamic rendering, push descriptors; shader and pipeline caches %s)",
            std::data(properties.deviceName), state.cache_folder.empty() ? "not kept" : "kept beside the exe");
    if (state.context.ray_tracing_enabled()) {
        state.materials.init(state); // NOT ORIGINAL - ray tracing's material table (logged when it can't be made)
    }
    // (round BIND: after the material table - its set layout is set 2 of the draws' layout with ray queries)
    if (!state.pipelines.init(state.context.device(), state.context.physical_device(), state.cache_folder,
                              state.context.ray_tracing_enabled(), state.materials.layout())) {
        return false;
    }
    install_crash_markers(state); // NOT ORIGINAL - (round GD) the passes' markers (vulkan_crash_markers.h)
    return true;
}

void release_draw_objects(Backend& state)
{
    if (!state.memory.ready()) {
        return;
    }
    remove_crash_markers(); // (NOT ORIGINAL - round GD)
    state.frames.shutdown(); // (everything waited for, the retired objects destroyed)
    state.materials.shutdown(state);
    forget_draw_translations(); // (NOT ORIGINAL - round CACHED: their pipelines go)
    state.pipelines.shutdown();
    release_rt_shadows(state); // (NOT ORIGINAL - ray-traced shadows' pipelines: vulkan_rt_shadows.h)
    release_rt_effects(state); // (NOT ORIGINAL - ray-traced ambient occlusion's: vulkan_rt_effects.h)
    release_rt_lights(state); // (NOT ORIGINAL - the night lighting's: vulkan_rt_lights.h)
    release_rt_reflections(state); // (NOT ORIGINAL - ray-traced reflections': vulkan_rt_reflections.h)
    release_hdr(state); // (NOT ORIGINAL - HDR's tone mapping: vulkan_hdr.h)
    release_rt_fog(state); // (NOT ORIGINAL - the volumetric fog's: vulkan_rt_fog.h)
    release_rt_sky(state); // (NOT ORIGINAL - the sky's atmosphere and clouds: vulkan_rt_sky_pass.h)
    release_rt_sun(state); // (NOT ORIGINAL - the sun's, the bloom's and the sky's: vulkan_rt_sun.h)
    release_upscale(state); // (NOT ORIGINAL - the upscaler's: vulkan_upscale.h)
    release_frame_generation(state); // (NOT ORIGINAL - frame generation's pictures: vulkan_framegen.h)
    release_style(state); // (NOT ORIGINAL - the art style's: vulkan_style.h)
    release_camera_fx(state); // (NOT ORIGINAL - the camera effects': vulkan_camera_fx.h)
    release_grass(state); // (NOT ORIGINAL - the grass's: vulkan_grass.h)
    release_snow(state); // (NOT ORIGINAL - the snow's: vulkan_snow.h)
    release_paint(state); // (NOT ORIGINAL - the paint trails': vulkan_paint.h)
    release_rain(state); // (NOT ORIGINAL - the rain's: vulkan_rain.h)
    release_precip(state); // (NOT ORIGINAL - the precipitation occlusion map: vulkan_precip.h)
    release_air(state);    // (NOT ORIGINAL - round W: the air's window, vulkan_air.h)
    release_light_window(state); // (NOT ORIGINAL - round W2: the light store round the camera)
    release_scatter(state); // (NOT ORIGINAL - the decals' and clutter's: vulkan_scatter.h)
    release_cel(state); // (NOT ORIGINAL - cel shading's outlines: vulkan_cel_draw.h)
    release_water(state); // (NOT ORIGINAL - rt_water's: vulkan_water.h)
    release_film_looks(state); // (NOT ORIGINAL - the vhs / retro / watercolour styles': vulkan_style_film.h)
    state.memory.destroy_image(&state.blank);
    state.memory.destroy_image(&state.present_source);
    state.memory.destroy_image(&state.gamma_source);
    state.memory.destroy_image(&state.gamma_target);
    state.staging.shutdown();
    state.pass = OpenPass{};
    state.bound = BoundState{};
    state.draws_made = false;
}

VkCommandBuffer outside_pass(Backend& state)
{
    end_pass(state);
    return stream(state);
}

void prepare_image(Backend& state, Image* image)
{
    if (state.draws_made && image->image != VK_NULL_HANDLE) {
        Memory::transition(state.frames.uploads(), image, image->resting);
    }
}

TransferTarget transfer_commands(Backend& state, uint64_t touched)
{
    if (touched < state.frames.serial()) {
        return {.commands = state.frames.uploads(), .in_stream = false};
    }
    VkCommandBuffer commands = outside_pass(state);
    // the stream's reads before it of the buffers it may overwrite, and the copies before it into them (images have
    // their own barriers)
    memory_barrier(commands, kBufferReaders | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    return {.commands = commands, .in_stream = true};
}

void copy_after_copy(VkCommandBuffer commands)
{
    memory_barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                   VK_ACCESS_TRANSFER_WRITE_BIT);
}

void transfer_done(Backend& state, const TransferTarget& target, VkDeviceSize staged)
{
    if (target.in_stream) {
        memory_barrier(target.commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, kBufferReaders,
                       kBufferReads);
    }
    ++state.stats.uploads;
    state.stats.upload_bytes += staged;
    if (state.staging.used() > kStagingLimit) {
        finish_work(state);
    }
}

void retire_image(Backend& state, Image* image)
{
    if (image->image == VK_NULL_HANDLE) {
        return;
    }
    if (state.draws_made) {
        state.frames.retire(*image);
        *image = Image{};
    } else {
        state.memory.destroy_image(image);
    }
}

void retire_buffer(Backend& state, DeviceBuffer* buffer)
{
    if (buffer->buffer == VK_NULL_HANDLE) {
        return;
    }
    if (state.draws_made) {
        state.frames.retire(*buffer);
        *buffer = DeviceBuffer{};
    } else {
        state.memory.destroy_buffer(buffer);
    }
}

bool finish_work(Backend& state)
{
    if (!state.draws_made) {
        return true;
    }
    end_pass(state);
    ++state.stats.finishes;
    const frame_profile::Scope phase("vk_finish"); // (where a frame's time goes - platform/frame_profile.h)
    const bool done = state.frames.finish();
    state.bound = BoundState{};
    check_device_lost(state); // (NOT ORIGINAL - round GD: reported once, the game asked to quit)
    return done;
}

namespace {

// --- (round CACHED) cached draw translations ------------------------------------------------------------------------
// A draw's translation (its shaders' key, its pipeline, its samplers - most of prepare_draw's processor time) kept and
// reused by the draws after it that translate alike: cached draw commands, as 2026 renderers keep them for their static
// meshes (UE's cached mesh draw commands - made once, reused while the primitive's state and the view-independent
// inputs stay the same, rebuilt by rule when they change). Here the key is all a translation reads: the state block's
// translated fields (GpuStateBlock::translation - its states, which textures are set, the vertex format, the pixel
// shader, the lights switched on), the draw's shape (primitive, stride, a relit light store), and the frame's state the
// translation decides by (the draw's role, the view's per-surface light, the upscaler's motion and texture bias, the
// retro geometry, the volumetric fog, the pipelines' scene); the surface map's bits (surface_draw - its maps and
// material table) are worked out again for each draw and must match. Everything made per draw is made for each draw as
// before - the textures made ready, the uniform blocks copied into the ring, the surface's, the light inputs' and the
// dynamic states' values. Not kept: a draw some feature decides alone (rt_water's water, the snow's cover, the paint, the
// wet ground, cel shading - while any is on), a draw drawn meanwhile without its traced light (round HITCH).
struct TranslationKey {
    std::array<uint64_t, 2> block{}; // GpuStateBlock::translation
    uint32_t stride = 0;
    uint32_t lod_bias = 0; // (upscale_texture_lod_bias's bits)
    uint32_t scene = 0;    // (the pipelines' scene: a pipeline is recorded for each scene that uses it)
    uint32_t light = 0;    // surface_light_translation_bits
    uint8_t primitive = 0;
    uint8_t role = 0;
    uint8_t flags = 0; // kTranslated*
    uint8_t spare = 0;
    uint32_t spare_word = 0; // (keeps the key free of padding)
    bool operator==(const TranslationKey&) const = default;
};
static_assert(sizeof(TranslationKey) == 40);
constexpr uint8_t kTranslatedMotion = 1;      // the upscaler's motion wanted for the draw's target
constexpr uint8_t kTranslatedRetro = 2;       // the retro art style's geometry
constexpr uint8_t kTranslatedFogReplaced = 4; // the level's fog left to the volumetric fog
constexpr uint8_t kTranslatedRelit = 8;       // the draw's vertices have a relit light store (relit_stream_of)
constexpr uint8_t kTranslatedNormals = 16;    // (round RAMP1) ... have shading normals of their own (normal_stream_of)

struct TranslationKeyHash {
    std::size_t operator()(const TranslationKey& key) const
    {
        uint64_t hash = std::get<0>(key.block);
        hash ^= (key.stride | (static_cast<uint64_t>(key.lod_bias) << 32U)) * 0x9E3779B97F4A7C15ULL;
        hash ^= (key.scene | (static_cast<uint64_t>(key.light) << 32U)) * 0xC2B2AE3D27D4EB4FULL;
        hash ^= (key.primitive | (static_cast<uint64_t>(key.role) << 8U) | (static_cast<uint64_t>(key.flags) << 16U)) *
                0x165667B19E3779F9ULL;
        return static_cast<std::size_t>(hash ^ (hash >> 29U));
    }
};

// What a translation keeps.
struct Translation {
    ShaderKey drawn;            // draw_shader_key's (with the motion and retro bits) - surface_draw's input
    uint8_t surface_flags = 0;  // surface_draw's bits it was made with (worked out again for each draw)
    uint8_t surface_detail = 0;
    bool light_inputs = false;  // the view's light inputs given (surface_light_finish)
    PipelineKey key;            // its shaders' final key (key.shaders) and the pipeline's
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipeline hull = VK_NULL_HANDLE;
    std::array<VkSampler, kStageCount> samplers{}; // a stage's with its texture (VK_NULL_HANDLE: not made yet)
    VkSampler blank = VK_NULL_HANDLE;              // a stage's without one
    VkSampler detail = VK_NULL_HANDLE;
    std::array<VkPipeline, 2> depth{}; // its depth prepass's pipelines, whole and by coverage (translation_depth_pipeline)
    VkPipeline laid = VK_NULL_HANDLE;  // (round EQUAL) its shading's over the laid depth (translation_laid_pipeline)
    VkPipeline under = VK_NULL_HANDLE; // (round RR2) its part a half or under (translation_under_pipeline)
    uint64_t used = 0; // the frame it was last used in
};

// The kept translations (under the backend's lock).
struct Translations {
    std::unordered_map<TranslationKey, Translation, TranslationKeyHash> kept;
    DrawCacheMode mode = DrawCacheMode::kOn;
    DrawCacheStats stats;
    Translation* last = nullptr; // the translation the last draw was prepared with or kept (null: none)
};
Translations& translations()
{
    static Translations kept;
    return kept;
}
// The most translations kept: past it those not used for kUnusedFrames frames are dropped (all of them when that leaves
// too many) - a level's draws translate to a few thousand.
constexpr std::size_t kMostTranslations = 16384;
constexpr uint64_t kUnusedFrames = 600;

// A draw's translation key now; false where its translation can't be reused (a feature decides it for each draw).
// `relit`: the relit light store of the draw's vertices (relit_stream_of).
bool translation_key(Backend& state, const GpuStateBlock& block, const DrawCall& call, TranslationKey* key, Buffer** relit)
{
    if (cel_on() || snow_may_cover() || paint_may_cover() || rain_may_wet() || water_candidate(state, block)) {
        return false;
    }
    key->block = block.translation;
    key->stride = call.stride;
    key->lod_bias = std::bit_cast<uint32_t>(upscale_texture_lod_bias());
    key->scene = state.pipelines.scene();
    key->light = surface_light_translation_bits(state);
    key->primitive = static_cast<uint8_t>(call.primitive);
    key->role = static_cast<uint8_t>(surface_draw_role());
    const bool motion = motion_wanted(state, core::at(state.targets, 0), attachment_of(core::at(state.targets, 0)));
    *relit = relit_stream_of(state, call);
    key->flags = static_cast<uint8_t>((motion ? kTranslatedMotion : 0U) | (retro_geometry() ? kTranslatedRetro : 0U) |
                                      (rt_fog_replaces_level_fog() ? kTranslatedFogReplaced : 0U) |
                                      (*relit != nullptr ? kTranslatedRelit : 0U) |
                                      (normal_stream_of(call) != nullptr ? kTranslatedNormals : 0U));
    return true;
}

// The images a draw samples, made ready to be sampled (for each draw).
struct DrawImages {
    std::array<Image*, kStageCount> stages{};
    Image* surface = nullptr;  // the surface map
    Image* emission = nullptr; // (round SUBPIX) a relit draw's emission map
    Image* detail = nullptr;   // the detail material's texture
};
DrawImages draw_images(Backend& state, const GpuStateBlock& block, const DrawCall& call, const FragmentKey& fragment,
                       const SurfaceDraw& surface)
{
    // The pass on other targets ended first: what it drew into can be sampled now (the screen effects draw from the
    // target before into the next one - kept open, its attachment would be taken for one sampled while drawn into).
    if (state.pass.open && (state.pass.colour != core::at(state.targets, 0) || state.pass.depth != state.depth)) {
        end_pass(state);
    }
    DrawImages images;
    images.stages = sampled_images(state, block, sampled_stages(fragment));
    images.surface = (fragment.surface & kSurfaceMap) != 0U ? image_to_sample(state, surface.map) : nullptr;
    // (round SUBPIX) a relit draw's emission map (the cel source's, with the store - rt_emission_map.h)
    images.emission =
        (fragment.surface & kSurfaceRelit) != 0U ? image_to_sample(state, relit_emission_of(state, call)) : nullptr;
    // (added by the detail materials) the kind's detail texture, sampled repeating, trilinear and anisotropic
    images.detail = (fragment.detail & kDetailMaterial) != 0U ? image_to_sample(state, surface.detail_map) : nullptr;
    return images;
}

// The rest of a draw's preparation, made for each draw (its translation made or reused): the uniform blocks into the
// ring, the surface's descriptors, the dynamic states, the streams. `out` has its key, pipelines and images.
Prepared finish_prepared(Backend& state, const GpuStateBlock& block, const DrawCall& call, const SurfaceDraw& surface,
                         const DrawImages& images, VkSampler detail_sampler, Buffer* stream_source, PreparedDraw* out)
{
    const ShaderKey& shaders = out->key.shaders;
    {
        const Frames::Quiet quiet(state.frames); // (round CPU2)
        (void)stream(state); // (a new command buffer: what the last one had bound forgotten - the ring's blocks with it)
    }
    if (!set_uniforms(state, block, shaders.vertex, images.stages)) {
        return Prepared::kRingFull;
    }
    out->vertex_block = state.bound.vertex_block;
    out->fragment_block = state.bound.fragment_block;
    out->surface = {}; // NOT ORIGINAL - rt_pbr
    if (!surface_descriptors_for(state, block, {.surface = surface, .flags = shaders.fragment.surface, .image = images.surface,
                                                .sampler = core::at(out->images, 0).sampler,
                                                .detail = shaders.fragment.detail, .detail_image = images.detail,
                                                .detail_sampler = detail_sampler, .emission_image = images.emission},
                                 &out->surface)) {
        return Prepared::kRingFull;
    }
    out->dynamics = dynamics_of(state, block, call);
    out->call = call;
    out->motion = shaders.vertex.motion != 0U;
    if (out->motion) {
        // (the positions the frame before: binding 1 - vulkan_motion.h)
        std::tie(out->previous_buffer, out->previous_offset) = previous_vertices(state, call);
    }
    // (the light store: its flags and emission)
    out->stream = cel_stream_of(state, shaders.vertex.surface, stream_source);
    // (round RAMP1: the mesh's shading normals, where the key reads them)
    Buffer* const normals = (shaders.vertex.surface & kVertexNormalStream) != 0U ? normal_stream_of(call) : nullptr;
    out->normals = normals != nullptr ? cel_stream_buffer(state, normals) : VK_NULL_HANDLE;
    if ((shaders.vertex.surface & kVertexNormalStream) != 0U && normals == nullptr) {
        return Prepared::kNone; // (its pipeline reads a stream that is gone: nothing sensible to draw)
    }
    count_cel_draw(shaders.fragment.surface, out->hull != VK_NULL_HANDLE);
    const uint64_t serial = state.frames.serial();
    for (std::size_t stage = 0; stage < kStageCount; ++stage) {
        core::at(out->sampled, stage) = core::at(images.stages, stage);
    }
    core::at(out->sampled, kStageCount) = images.surface;
    core::at(out->sampled, kStageCount + 1) = images.detail;
    core::at(out->sampled, kStageCount + 2) = images.emission;
    for (Image* image : out->sampled) {
        if (image != nullptr) {
            image->used = serial;
        }
    }
    out->serial = serial;
    return Prepared::kDraw;
}

// A draw translated afresh (`made`: filled with its translation to keep - `keep` false where it can't be kept).
Prepared prepare_translated(Backend& state, const GpuStateBlock& block, const DrawCall& call, PreparedDraw* out,
                            Translation* made, bool* keep)
{
    *keep = false;
    const SurfaceDrawRole light_role = surface_draw_role();
    const ShaderProgram* program = nullptr;
    if (block.pixel_shader != nullptr) {
        const PixelShader* const shader = object(block.pixel_shader);
        if (state.shaders.contains(shader)) {
            program = &shader->program;
        }
    }
    ShaderKey shaders = draw_shader_key(block, program, call.primitive == GpuPrimitive::kPointList);
    // NOT ORIGINAL - the upscaler's motion vectors (vulkan_motion.h): a 3D draw into a view drawn for upscaling
    if (motion_wanted(state, core::at(state.targets, 0), attachment_of(core::at(state.targets, 0))) &&
        !fvf_pre_transformed(shaders.vertex.fvf)) {
        shaders.vertex.motion = 1;
        shaders.fragment.motion = 1;
    }
    // NOT ORIGINAL - the retro art style's geometry (vulkan_style_film.h): a 3D draw of a view's world while it is on
    shaders.vertex.retro = retro_key_bit(shaders.vertex.fvf);
    const ShaderKey drawn = shaders;
    // NOT ORIGINAL - per-pixel lighting where the draw takes it ([Graphics] rt_pbr, vulkan_surface.h; nothing with it off)
    // - or (added by cel shading, vulkan_cel_draw.h; [Graphics] rt_cel) the light in bands, which takes its place
    const CelDraw cel = cel_draw(state, block, shaders, call);
    const SurfaceDraw surface = cel.flags != 0 ? SurfaceDraw{.flags = cel.flags} : surface_draw(block, shaders);
    if (surface.flags != 0) {
        shaders.fragment.surface = surface.flags;
        shaders.fragment.detail = surface.detail; // (added by the detail materials - rt_detail / rt_delight)
        shaders = normalised(shaders);
    }
    // NOT ORIGINAL - water shaded where render_pc marked the material ([Graphics] rt_water, vulkan_water.h; nothing with
    // it off): the key with the water bit, the copy behind the water made first (outside the pass); opaque water before
    // the opaque world is finished kept back and drawn then
    // (round FL: not for the front layer's depth - the water's rest surface, no copy behind it made then)
    out->water = {};
    if (light_role != SurfaceDrawRole::kFrontDepth && !water_key(state, block, call, &shaders, &out->water)) {
        return Prepared::kNone; // (drawn as water once the opaque world is finished)
    }
    // NOT ORIGINAL - the snow's cover on the world's ground and the scene objects ([Graphics] snow, vulkan_snow.h; nothing
    // with it off)
    snow_key(state, block, call, &shaders, &out->snow);
    // NOT ORIGINAL - the paint trails' coat on the same draws, over the snow ([Graphics] paint_trails, vulkan_paint.h)
    paint_key(state, block, &shaders, &out->paint);
    // NOT ORIGINAL - the rain's wet ground on the same draws ([Graphics] rain, vulkan_rain.h; nothing with it off)
    rain_key(state, block, call, &shaders, &out->wet);
    // NOT ORIGINAL - (round LD2) a world draw of the lit level: its light store's flags (a mesh the lit level hides drawn as
    // nothing) and emission; (round LD2b) where the draw takes its light from the light inputs, surface_light_finish
    // gives it the neutral vertex colour (kVertexNeutralColour). The game's vertex buffers are never written.
    // NOT ORIGINAL - round V: a kept draw's key: the relit world and the lit objects lit per pixel
    if (light_role == SurfaceDrawRole::kShaded) {
        surface_light_force(block, relit_colour_stream(state, call, shaders.vertex) != nullptr, &shaders);
    }
    Buffer* const relit = relit_colour_stream(state, call, shaders.vertex);
    if (relit != nullptr) {
        shaders.vertex.surface = static_cast<uint8_t>(shaders.vertex.surface | kVertexRelitColour);
        // (round M) a world draw lit per pixel reads the store's terms (words 0 - 2: the environment's light, the tint and
        // the sun's visibility, the lamps') and lights them with the light model - not the store's finished colour
        const uint8_t lit = shaders.fragment.surface;
        if ((lit & kSurfaceLighting) != 0U && (lit & (kSurfaceLit | kSurfaceCel | kSurfaceCelHull)) == 0U) {
            shaders.fragment.surface = static_cast<uint8_t>(lit | kSurfaceRelit);
            shaders.vertex.surface = static_cast<uint8_t>(shaders.vertex.surface | kVertexCelStream);
        }
    }
    // NOT ORIGINAL - round VCOLOUR: an object's draw whose vertex colour is its material's colour (GpuStateBlock::own_colour,
    // render_pc's record - engine/gfx/rt_own_colour.h): its per-pixel material run with that colour (ff_key.h
    // kSurfaceOwnColour), as the rays' instance of it takes it
    if (block.own_colour) {
        shaders.fragment.surface = static_cast<uint8_t>(shaders.fragment.surface | kSurfaceOwnColour);
        if (!takes_own_colour(shaders)) {
            shaders.fragment.surface = static_cast<uint8_t>(shaders.fragment.surface & ~kSurfaceOwnColour);
        }
    }
    // NOT ORIGINAL - round V: a kept draw's light inputs
    out->light = {};
    if (light_role == SurfaceDrawRole::kShaded) {
        surface_light_finish(state, block, &shaders, &out->light);
    }
    // NOT ORIGINAL - round RAMP1: a mesh without normals lit per pixel reads the normals its geometry describes
    // (render_pc/mesh_normals.h) - the key's last change, on a key that hands the surface's inputs on
    if ((shaders.vertex.surface & ~kVertexColourBits) != 0U && (shaders.vertex.fvf & kFvfNormal) == 0U &&
        !fvf_pre_transformed(shaders.vertex.fvf) && !shaders.vertex.points && normal_stream_of(call) != nullptr) {
        shaders.vertex.surface = static_cast<uint8_t>(shaders.vertex.surface | kVertexNormalStream);
    }
    std::string why;
    if (!supported(shaders, &why)) {
        if (first_report(state, hash_of(shaders.vertex) ^ hash_of(shaders.fragment))) {
            get_log("vulkan: a draw the fixed-function emulation can't make (%s) - skipped: %s / %s", why.c_str(),
                    describe(shaders.vertex).c_str(), describe(shaders.fragment).c_str());
        }
        return Prepared::kNone;
    }
    const VertexLayout layout = vertex_layout(block.vertex_format);
    if (call.stride < layout.bytes) {
        return Prepared::kNone; // (the stream's stride shorter than its format: nothing sensible to draw)
    }
    const DrawImages images = draw_images(state, block, call, shaders.fragment, surface);
    if (!ensure_pass(state, nullptr)) {
        return Prepared::kNone;
    }
    out->key = pipeline_key(state, block, shaders, call.primitive);
    // (round HITCH - vulkan_pipelines.h) a see-through draw whose fragments trace their own light, its pipeline not made
    // yet: made by the workers, and drawn meanwhile as on a frame without the scene's tables - the same key without the
    // traced bit (its fragments' light the engine's lower tier, never a missing draw)
    bool fallback = false;
    if (has_fallback(shaders.fragment) && state.pipelines.ready_or_made_ahead(out->key) == VK_NULL_HANDLE) {
        shaders.fragment.surface = static_cast<uint8_t>(shaders.fragment.surface & ~kSurfaceSunTraced);
        out->key = pipeline_key(state, block, shaders, call.primitive);
        fallback = true;
    }
    std::string error;
    out->pipeline = state.pipelines.pipeline(out->key, &error);
    if (out->pipeline == VK_NULL_HANDLE) {
        if (first_report(state, PipelineKeyHash{}(out->key))) {
            get_log("vulkan: no pipeline for a draw (%s) - skipped: %s / %s", error.c_str(),
                    describe(shaders.vertex).c_str(), describe(shaders.fragment).c_str());
        }
        return Prepared::kNone;
    }
    // (round GRIT) a view drawn smaller and upscaled samples its textures for the output's pixels (vulkan_upscale.h)
    const float lod_bias = upscale_texture_lod_bias();
    for (std::size_t stage = 0; stage < kStageCount; ++stage) {
        const Image* const image = core::at(images.stages, stage);
        const VkSampler sampler = state.samplers.sampler(
            image != nullptr ? with_lod_bias(sampler_key(block, static_cast<uint32_t>(stage)), lod_bias) : SamplerKey{});
        if (sampler == VK_NULL_HANDLE) {
            return Prepared::kNone;
        }
        const Image& shown = image != nullptr ? *image : state.blank;
        core::at(out->images, stage) = {.sampler = sampler, .imageView = shown.view, .imageLayout = shown.layout};
        if (made != nullptr && image != nullptr) {
            core::at(made->samplers, stage) = sampler;
        }
    }
    const VkSampler detail_sampler =
        shaders.fragment.detail != 0U ? state.samplers.sampler(with_lod_bias(detail_sampler_key(), lod_bias)) : VK_NULL_HANDLE;
    // (added by cel shading) a lit object's outline
    out->hull = cel_hull_pipeline(state, block, shaders, call.primitive, cel.hull);
    const Prepared prepared =
        finish_prepared(state, block, call, surface, images, detail_sampler,
                        relit, out);
    if (made != nullptr && prepared == Prepared::kDraw && !fallback && out->water.on == false) {
        made->drawn = drawn;
        made->surface_flags = surface.flags;
        made->surface_detail = surface.detail;
        made->light_inputs = out->light.on;
        made->key = out->key;
        made->pipeline = out->pipeline;
        made->hull = out->hull;
        made->blank = state.samplers.sampler(SamplerKey{});
        made->detail = detail_sampler;
        *keep = made->blank != VK_NULL_HANDLE;
    }
    return prepared;
}

// A draw prepared from its kept translation; none where it doesn't hold for this draw (its surface map's bits differ, or
// the pass it is drawn in takes another pipeline) - translated afresh then. `relit_store`: relit_stream_of's.
std::optional<Prepared> prepare_reused(Backend& state, const GpuStateBlock& block, const DrawCall& call, Translation& kept,
                                       Buffer* relit_store, PreparedDraw* out)
{
    const SurfaceDraw surface = surface_draw(block, kept.drawn);
    if (surface.flags != kept.surface_flags || surface.detail != kept.surface_detail) {
        return std::nullopt;
    }
    const ShaderKey& shaders = kept.key.shaders;
    out->water = {};
    out->snow = {};
    out->paint = {};
    out->wet = {};
    out->light = {.on = kept.light_inputs, .set = kept.light_inputs ? surface_light_view_set() : VK_NULL_HANDLE};
    const DrawImages images = draw_images(state, block, call, shaders.fragment, surface);
    if (!ensure_pass(state, nullptr)) {
        return Prepared::kNone;
    }
    // (the pass's part of the pipeline's key: as when the translation was made)
    const OpenPass& pass = state.pass;
    const PipelineKey& key = kept.key;
    const uint32_t depth_format =
        pass.depth_image != nullptr ? static_cast<uint32_t>(pass.depth_image->format) : VK_FORMAT_UNDEFINED;
    if (key.colour_format != static_cast<uint32_t>(pass.colour_image->format) || key.depth_format != depth_format ||
        key.samples != static_cast<uint8_t>(pass.colour_image->samples) || (key.motion != 0U) != pass.motion ||
        key.layer != (key.blend != 0U ? surface_light_layer_key() : 0)) {
        return std::nullopt;
    }
    out->key = key;
    out->pipeline = kept.pipeline;
    out->hull = kept.hull;
    const float lod_bias = upscale_texture_lod_bias();
    for (std::size_t stage = 0; stage < kStageCount; ++stage) {
        const Image* const image = core::at(images.stages, stage);
        VkSampler sampler = kept.blank;
        if (image != nullptr) {
            VkSampler& made = core::at(kept.samplers, stage);
            if (made == VK_NULL_HANDLE) {
                made = state.samplers.sampler(with_lod_bias(sampler_key(block, static_cast<uint32_t>(stage)), lod_bias));
            }
            sampler = made;
        }
        if (sampler == VK_NULL_HANDLE) {
            return Prepared::kNone;
        }
        const Image& shown = image != nullptr ? *image : state.blank;
        core::at(out->images, stage) = {.sampler = sampler, .imageView = shown.view, .imageLayout = shown.layout};
    }
    Buffer* const relit = (shaders.vertex.surface & kVertexRelitColour) != 0U ? relit_store : nullptr;
    return finish_prepared(state, block, call, surface, images, kept.detail, relit, out);
}

// (the cache's check) Two preparations of a draw alike in all but where their surface blocks went in the ring.
bool same_prepared(const PreparedDraw& a, const PreparedDraw& b)
{
    const auto same_buffer = [](const VkDescriptorBufferInfo& x, const VkDescriptorBufferInfo& y) {
        return x.buffer == y.buffer && x.offset == y.offset && x.range == y.range;
    };
    const DrawDynamics& da = a.dynamics;
    const DrawDynamics& db = b.dynamics;
    bool same = a.key == b.key && a.pipeline == b.pipeline && a.hull == b.hull && same_bytes(da.viewport, db.viewport) &&
                same_bytes(da.scissor, db.scissor) && da.cull == db.cull && da.topology == db.topology &&
                da.depth_test == db.depth_test && da.depth_write == db.depth_write && da.depth_compare == db.depth_compare &&
                da.depth_bias == db.depth_bias && da.blend_constants == db.blend_constants &&
                same_buffer(a.vertex_block, b.vertex_block) && same_buffer(a.fragment_block, b.fragment_block) &&
                a.motion == b.motion && a.previous_buffer == b.previous_buffer && a.previous_offset == b.previous_offset &&
                a.stream == b.stream && a.normals == b.normals && a.sampled == b.sampled && a.light.on == b.light.on && a.light.set == b.light.set &&
                a.water.on == b.water.on && a.paint.on == b.paint.on && a.wet.on == b.wet.on;
    for (std::size_t stage = 0; stage < kStageCount; ++stage) {
        same = same && same_image_info(core::at(a.images, stage), core::at(b.images, stage));
    }
    const SurfaceDescriptors& sa = a.surface;
    const SurfaceDescriptors& sb = b.surface;
    return same && sa.on == sb.on && sa.has_map == sb.has_map && same_image_info(sa.map, sb.map) && sa.cel == sb.cel &&
           sa.scene == sb.scene && sa.detail == sb.detail && sa.has_detail_map == sb.has_detail_map &&
           same_image_info(sa.detail_map, sb.detail_map) && sa.has_emission == sb.has_emission &&
           same_image_info(sa.emission, sb.emission) && a.call.vertex_buffer == b.call.vertex_buffer &&
           a.call.index_buffer == b.call.index_buffer && a.call.vertices == b.call.vertices;
}

// Translations unused for a while dropped once there are many.
void sweep_translations(Backend& state, Translations& cache)
{
    if (cache.kept.size() < kMostTranslations) {
        return;
    }
    std::erase_if(cache.kept, [&state](const auto& entry) { return entry.second.used + kUnusedFrames < state.frame; });
    if (cache.kept.size() >= kMostTranslations / 2) {
        cache.kept.clear();
    }
}

} // namespace

void set_draw_cache(DrawCacheMode mode) { translations().mode = mode; }

DrawCacheStats draw_cache_stats() { return translations().stats; }

void forget_draw_translations()
{
    translations().kept.clear();
    translations().last = nullptr;
}

VkPipeline* translation_depth_pipeline(bool coverage)
{
    Translation* const last = translations().last;
    return last != nullptr ? &core::at(last->depth, coverage ? 1 : 0) : nullptr;
}

VkPipeline* translation_laid_pipeline()
{
    Translation* const last = translations().last;
    return last != nullptr ? &last->laid : nullptr;
}

VkPipeline* translation_under_pipeline()
{
    Translation* const last = translations().last;
    return last != nullptr ? &last->under : nullptr;
}

Prepared prepare_draw(Backend& state, const GpuStateBlock& block, const DrawCall& call, PreparedDraw* out)
{
    Translations& cache = translations();
    cache.last = nullptr;
    TranslationKey key;
    Buffer* relit = nullptr;
    const bool reusable = cache.mode != DrawCacheMode::kOff && translation_key(state, block, call, &key, &relit);
    if (reusable) {
        const auto found = cache.kept.find(key);
        if (found != cache.kept.end()) {
            Translation& kept = found->second;
            if (cache.mode == DrawCacheMode::kCheck) {
                // (the check: prepared from the translation, then afresh - the fresh one drawn; any difference counted)
                PreparedDraw reused_draw;
                const std::optional<Prepared> reused = prepare_reused(state, block, call, kept, relit, &reused_draw);
                Translation made;
                bool keep = false;
                const Prepared fresh = prepare_translated(state, block, call, out, &made, &keep);
                if (reused) {
                    ++cache.stats.checked;
                    ++state.stats.translations_reused; // (kCheck: the draws checked)
                    if (*reused != fresh || (fresh == Prepared::kDraw && !same_prepared(reused_draw, *out))) {
                        ++cache.stats.differing;
                        if (cache.stats.differing <= 8) {
                            get_log("vulkan: a cached draw translation differs from its translation afresh: %s / %s "
                                    "(kept %s / %s)",
                                    describe(out->key.shaders.vertex).c_str(), describe(out->key.shaders.fragment).c_str(),
                                    describe(reused_draw.key.shaders.vertex).c_str(),
                                    describe(reused_draw.key.shaders.fragment).c_str());
                        }
                    }
                }
                return fresh;
            }
            const std::optional<Prepared> reused = prepare_reused(state, block, call, kept, relit, out);
            if (reused) {
                kept.used = state.frame;
                cache.last = &kept;
                ++cache.stats.reused;
                ++state.stats.translations_reused;
                return *reused;
            }
        }
    }
    Translation made;
    bool keep = false;
    const Prepared prepared = prepare_translated(state, block, call, out, reusable ? &made : nullptr, &keep);
    if (reusable && keep) {
        made.used = state.frame;
        sweep_translations(state, cache);
        cache.last = &cache.kept.insert_or_assign(key, made).first->second;
        ++cache.stats.made;
        ++state.stats.translations_made;
    }
    return prepared;
}

namespace {

// A prepared draw's commands into `commands`, each set where it differs from `bound` (what that command buffer has bound
// and set so far): the pipeline, the dynamic states, the descriptors, the vertex streams, the draw (and a cel outline).
// It reads `state` and writes only `bound` and `commands` - emit_draws' chunks run it on several threads at once, each
// with a command buffer and a bound state of its own.
void emit_commands(const Backend& state, BoundState& bound, VkCommandBuffer commands, const PreparedDraw& draw,
                   const Emission& how)
{
    const VkPipeline pipeline = how.pipeline != VK_NULL_HANDLE ? how.pipeline : draw.pipeline;
    if (pipeline != bound.pipeline) {
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        bound.pipeline = pipeline;
    }
    if (how.depth_laid) {
        // (round EQUAL) over its prepass's depth: only the fragments at it, none written
        DrawDynamics laid = draw.dynamics;
        laid.depth_write = false;
        laid.depth_compare = VK_COMPARE_OP_EQUAL;
        set_dynamic_states(bound, commands, laid);
    } else if (how.depth_kept) {
        // (round RR2) a draw's part that isn't its pixel's surface: its own test, no depth written
        DrawDynamics over = draw.dynamics;
        over.depth_write = false;
        set_dynamic_states(bound, commands, over);
    } else {
        set_dynamic_states(bound, commands, draw.dynamics);
    }
    push_descriptors(state, bound, commands, draw, how.light_inputs);
    const DrawCall& call = draw.call;
    if (call.vertex_buffer != bound.vertex_buffer || call.vertex_offset != bound.vertex_offset ||
        call.stride != bound.vertex_stride) {
        const VkDeviceSize stride = call.stride;
        vkCmdBindVertexBuffers2(commands, 0, 1, &call.vertex_buffer, &call.vertex_offset, nullptr, &stride);
        bound.vertex_buffer = call.vertex_buffer;
        bound.vertex_offset = call.vertex_offset;
        bound.vertex_stride = stride;
    }
    if (draw.motion) {
        // (the positions the frame before: binding 1 - vulkan_motion.h)
        if (draw.previous_buffer != bound.previous_buffer || draw.previous_offset != bound.previous_offset ||
            call.stride != bound.previous_stride) {
            const VkDeviceSize stride = call.stride;
            vkCmdBindVertexBuffers2(commands, 1, 1, &draw.previous_buffer, &draw.previous_offset, nullptr, &stride);
            bound.previous_buffer = draw.previous_buffer;
            bound.previous_offset = draw.previous_offset;
            bound.previous_stride = stride;
        }
    }
    bind_cel_stream(commands, draw.stream);
    bind_normal_stream(commands, draw.normals);
    issue_draw(bound, commands, call);
    if (draw.hull != VK_NULL_HANDLE && how.pipeline == VK_NULL_HANDLE) {
        draw_cel_hull(bound, commands, draw.hull, call); // (added by cel shading)
    }
}

} // namespace

bool ensure_draw_pass(Backend& state) { return ensure_pass(state, nullptr); }

void emit_draw(Backend& state, const PreparedDraw& draw, const Emission& how)
{
    if (!how.caller_pass && !ensure_pass(state, nullptr)) {
        return;
    }
    VkCommandBuffer commands = stream(state);
    emit_commands(state, state.bound, commands, draw, how);
    ++state.stats.draws;
}

namespace {

// (round CPU2) The fewest draws a chunk of emit_draws is given: below it a command buffer's own cost (begun, its states
// all set again, executed) outweighs what another thread saves.
constexpr std::size_t kLeastChunkDraws = 64;
// The most chunks a list is split into (Frames::secondary's pools a frame slot).
constexpr std::size_t kMostChunks = Frames::kSecondaryPools;
constexpr uint64_t kReportChunkFailed = 0xC4C2U;
// (set_parallel_recording; read under the backend's lock)
bool& parallel_on()
{
    static bool on = true;
    return on;
}
// (parallel_recorded_draws)
uint64_t& parallel_recorded()
{
    static uint64_t recorded = 0;
    return recorded;
}
} // namespace

void set_parallel_recording(bool on) { parallel_on() = on; }

uint64_t parallel_recorded_draws() { return parallel_recorded(); }

void emit_draws(Backend& state, std::span<const DrawEmission> draws)
{
    const std::size_t chunks = std::min({core::parallel_threads(), draws.size() / kLeastChunkDraws, kMostChunks});
    // (inline, one at a time: too few to share, or a query counting the open pass's draws - a pass of secondary command
    // buffers would end it)
    const bool counted = state.pass.open && !state.pass.queries.empty();
    if (!parallel_on() || chunks < 2 || counted || !ensure_pass(state, nullptr, true)) {
        for (const DrawEmission& each : draws) {
            emit_draw(state, *each.draw, each.how);
        }
        return;
    }
    const OpenPass& pass = state.pass;
    const std::array<VkFormat, 2> colour_formats{pass.colour_image->format,
                                                 pass.motion ? state.motion.image.format : VK_FORMAT_UNDEFINED};
    const VkCommandBufferInheritanceRenderingInfo rendering{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO,
        .pNext = nullptr,
        .flags = 0,
        .viewMask = 0,
        .colorAttachmentCount = pass.motion ? 2U : 1U,
        .pColorAttachmentFormats = colour_formats.data(),
        .depthAttachmentFormat = pass.depth_image != nullptr ? pass.depth_image->format : VK_FORMAT_UNDEFINED,
        .stencilAttachmentFormat = VK_FORMAT_UNDEFINED,
        .rasterizationSamples = pass.colour_image->samples};
    const VkCommandBufferInheritanceInfo inheritance{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO,
                                                     .pNext = &rendering,
                                                     .renderPass = VK_NULL_HANDLE,
                                                     .subpass = 0,
                                                     .framebuffer = VK_NULL_HANDLE,
                                                     .occlusionQueryEnable = VK_FALSE,
                                                     .queryFlags = 0,
                                                     .pipelineStatistics = 0};
    const VkCommandBufferBeginInfo begin{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                         .pNext = nullptr,
                                         .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT |
                                                  VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT,
                                         .pInheritanceInfo = &inheritance};
    std::array<VkCommandBuffer, kMostChunks> buffers{};
    for (std::size_t chunk = 0; chunk < chunks; ++chunk) {
        core::at(buffers, chunk) = state.frames.secondary(chunk);
    }
    // Each chunk a run of the list in its order, recorded on its own thread from a fresh bound state (its first draw sets
    // everything); executed in the chunks' order, the commands are the list's, drawn as emit_draw draws them one by one.
    std::array<bool, kMostChunks> recorded{};
    const Backend& reading = state;
    core::parallel_for(chunks, [&](std::size_t chunk) {
        VkCommandBuffer commands = core::at(buffers, chunk);
        if (commands == VK_NULL_HANDLE || vkBeginCommandBuffer(commands, &begin) != VK_SUCCESS) {
            return;
        }
        BoundState bound;
        const std::size_t first = draws.size() * chunk / chunks;
        const std::size_t end = draws.size() * (chunk + 1) / chunks;
        for (std::size_t i = first; i < end; ++i) {
            const DrawEmission& each = draws[i];
            emit_commands(reading, bound, commands, *each.draw, each.how);
        }
        core::at(recorded, chunk) = vkEndCommandBuffer(commands) == VK_SUCCESS;
    });
    const bool all = std::all_of(recorded.begin(), recorded.begin() + static_cast<std::ptrdiff_t>(chunks),
                                 [](bool done) { return done; });
    if (all) {
        vkCmdExecuteCommands(stream(state), static_cast<uint32_t>(chunks), buffers.data());
        state.stats.draws += draws.size();
        state.stats.parallel_draws += draws.size();
        state.stats.parallel_chunks += chunks;
        parallel_recorded() += draws.size();
    }
    end_pass(state);
    // (the stream's commands' state after secondary command buffers: undefined - set again; the uniform blocks copied
    // into the ring are still there)
    BoundState fresh;
    fresh.uniforms_kept = state.bound.uniforms_kept;
    fresh.vertex_uniforms = state.bound.vertex_uniforms;
    fresh.fragment_uniforms = state.bound.fragment_uniforms;
    fresh.vertex_block = state.bound.vertex_block;
    fresh.fragment_block = state.bound.fragment_block;
    fresh.surface_kept = state.bound.surface_kept;
    fresh.surface_uniforms = state.bound.surface_uniforms;
    fresh.surface_block = state.bound.surface_block;
    state.bound = fresh;
    if (!all) {
        if (first_report(state, kReportChunkFailed)) {
            get_log("vulkan: a list of draws couldn't be recorded in parallel - recorded one by one");
        }
        for (const DrawEmission& each : draws) {
            emit_draw(state, *each.draw, each.how);
        }
    }
}


long record_draw(Backend& state, const GpuStateBlock& block, const DrawCall& call)
{
    if (!state.draws_made || call.vertices == 0 || block.viewport.width == 0 || block.viewport.height == 0) {
        return kOk;
    }
    // NOT ORIGINAL - round V (vulkan_surface_light.h): a view's world lit per surface - its draws kept for after their
    // light inputs are made (their depth drawn first)
    if (surface_light_keep(state, block, call)) {
        return kOk;
    }
    PreparedDraw draw;
    switch (prepare_draw(state, block, call, &draw)) {
    case Prepared::kDraw:
        emit_draw(state, draw);
        return kOk;
    case Prepared::kNone:
        return kOk;
    case Prepared::kRingFull:
        break;
    }
    return gpu_value::kResultInvalidCall;
}

long record_clear(Backend& state, const GpuStateBlock& block, std::span<const GpuRect> rects, const ClearRequest& request)
{
    const uint32_t flags = request.flags;
    const uint32_t colour = request.colour;
    const float z = request.z;
    if (!state.draws_made) {
        return kOk;
    }
    const Image* const target = attachment_of(core::at(state.targets, 0));
    if (target == nullptr) {
        return gpu_value::kResultInvalidCall;
    }
    Float4 rgba = colour_of(colour);
    if (state.linear_phase && target->format == kHdrFormat) { // (round F: the game's colour as linear light)
        for (std::size_t channel = 0; channel < 3; ++channel) {
            core::at(rgba, channel) = rt::linear_from_display(core::at(rgba, channel));
        }
    }
    PassClear clear;
    clear.colour = (flags & gpu_value::kClearTarget) != 0;
    clear.depth = (flags & gpu_value::kClearDepth) != 0;
    clear.z = z;
    if (clear.depth) {
        surface_light_depth_cleared(state, z); // (round EQUAL)
    }
    std::ranges::copy(rgba, std::begin(clear.colour_value.float32));
    // a clear of the whole of the targets with no pass open on them: the pass opens clearing them
    const bool on_targets =
        state.pass.open && state.pass.colour == core::at(state.targets, 0) && state.pass.depth == state.depth;
    const VkExtent2D whole{.width = target->extent.width, .height = target->extent.height};
    const VkRect2D area = viewport_rect(block.viewport, whole);
    const bool everything = rects.empty() && area.offset.x == 0 && area.offset.y == 0 &&
                            area.extent.width == whole.width && area.extent.height == whole.height;
    if (!on_targets && everything) {
        const bool opened = ensure_pass(state, &clear);
        const bool covered = opened && state.pass.area.width == whole.width && state.pass.area.height == whole.height;
        if (covered) {
            return kOk;
        }
    }
    if (!ensure_pass(state, nullptr)) {
        return kOk;
    }
    std::array<VkClearAttachment, 2> attachments{};
    uint32_t count = 0;
    if (clear.colour) {
        core::at(attachments, count++) = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .colorAttachment = 0, .clearValue = {.color = clear.colour_value}};
    }
    if (clear.depth && state.pass.depth_image != nullptr) {
        VkClearAttachment depth{};
        depth.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        depth.clearValue.depthStencil = {.depth = z, .stencil = 0};
        core::at(attachments, count++) = depth;
    }
    if (count == 0) {
        return kOk;
    }
    // the viewport (Direct3D 9 clears within it), or each rectangle within it
    const VkRect2D inside = viewport_rect(block.viewport, state.pass.area);
    std::array<VkClearRect, kMostClearRects> areas{};
    uint32_t area_count = 0;
    if (rects.empty()) {
        core::at(areas, area_count++) = {.rect = inside, .baseArrayLayer = 0, .layerCount = 1};
    } else {
        for (const GpuRect& rect : rects) {
            const int32_t left = std::max(rect.left, inside.offset.x);
            const int32_t top = std::max(rect.top, inside.offset.y);
            const int32_t right = std::min(rect.right, inside.offset.x + static_cast<int32_t>(inside.extent.width));
            const int32_t bottom = std::min(rect.bottom, inside.offset.y + static_cast<int32_t>(inside.extent.height));
            if (right > left && bottom > top && area_count < areas.size()) {
                core::at(areas, area_count++) = {
                    .rect = {.offset = {.x = left, .y = top},
                             .extent = {.width = static_cast<uint32_t>(right - left),
                                        .height = static_cast<uint32_t>(bottom - top)}},
                    .baseArrayLayer = 0,
                    .layerCount = 1};
            }
        }
    }
    const bool any = std::ranges::any_of(std::span(areas).first(area_count), [](const VkClearRect& one) {
        return one.rect.extent.width != 0 && one.rect.extent.height != 0;
    });
    if (any) {
        vkCmdClearAttachments(stream(state), count, attachments.data(), area_count, areas.data());
    }
    return kOk;
}

long record_present(Backend& state)
{
    ++state.frame;
    if (!state.draws_made || state.back_buffer == nullptr) {
        return kOk;
    }
    end_pass(state);
    // NOT ORIGINAL - (round GD) a lost device: nothing more shown or waited for - what was recorded dropped (the game
    // quits: check_device_lost asked it to)
    if (check_device_lost(state)) {
        state.frames.end_frame(VK_NULL_HANDLE, VK_NULL_HANDLE);
        state.bound = BoundState{};
        return kOk;
    }
    Context& context = state.context;
    if (context.surface_changed()) {
        context.window_resized();
    }
    if (context.swapchain_stale()) {
        finish_work(state);
        context.remake();
        const VkExtent2D made = context.swapchain_stale() ? VkExtent2D{} : context.extent();
        if (made.width != state.shown_extent.width || made.height != state.shown_extent.height) {
            get_log("vulkan: the swapchain made again: %ux%u%s", made.width, made.height,
                    made.width == 0 ? " (minimised: nothing shown until it has a size)" : "");
            state.shown_extent = made;
        }
    }
    VkSemaphore acquired = VK_NULL_HANDLE;
    VkSemaphore presented = VK_NULL_HANDLE;
    uint32_t index = 0;
    // NOT ORIGINAL - frame generation (vulkan_framegen.h): the frame on or off, its UI image, before the swapchain's image
    frame_generation_before_present(state);
    if (!context.swapchain_stale()) {
        const double before_acquire = seconds_now();
        const frame_profile::Scope acquire_phase("vk_acquire");
        const VkResult result = context.acquire(state.frames.acquire_semaphore(), &index);
        state.stats.wait_seconds += seconds_now() - before_acquire;
        if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) {
            acquired = state.frames.acquire_semaphore();
            presented = context.present_semaphore(index);
            state.frames.mark({.phase = gpu_markers::Phase::kGpu, .id = gpu_markers::section::kPresent});
            record_present_copy(state, index);
            state.frames.mark({.phase = gpu_markers::Phase::kGpu, .id = gpu_markers::section::kPresent, .end = true});
        } else {
            state.frames.note_lost("vkAcquireNextImageKHR", result); // (NOT ORIGINAL - round GD)
            context.window_resized(); // (out of date: made again before the next frame)
        }
    }
    const double before_end = seconds_now();
    bool ended = false;
    {
        const frame_profile::Scope phase("vk_submit"); // (round SLOT: the submission alone - no slot wait)
        ended = state.frames.end_frame(acquired, presented);
    }
    state.stats.wait_seconds += seconds_now() - before_end;
    state.bound = BoundState{};
    if (presented != VK_NULL_HANDLE) {
        const frame_profile::Scope phase("vk_queue_present");
        frame_generation_present_marker(state, true); // (NOT ORIGINAL - Reflex's markers: vulkan_framegen.h)
        state.frames.note_lost("vkQueuePresentKHR", context.queue_present(index)); // (round GD: a loss noted)
        frame_generation_present_marker(state, false);
    }
    check_device_lost(state); // (NOT ORIGINAL - round GD: reported once, the game asked to quit)
    frame_generation_after_present(state); // (NOT ORIGINAL - the frames shown, the frame's token let go)
    present_ui_windows(state); // (the UI's own windows drawn this frame - vulkan_ui_windows.cpp)
    // NOT ORIGINAL - (round FASTBOOT) Streamline's device set-up, begun with the device on its own thread, done: taken
    // between this frame and the next - the work in flight done, the swapchain made again through Streamline's routes
    // before the next frame (swapchain_stale above), the upscaler and frame generation chosen again
    // (vulkan_upscale.h streamline_taken). The first frames were drawn without it.
    if (context.additions_ready()) {
        finish_work(state);
        if (context.switch_to_additions(false)) {
            streamline_taken(state);
        }
    }
    DrawStats& stats = state.stats;
    const double now = seconds_now();
    stats.frame_seconds += now - stats.last_present;
    stats.last_present = now;
    ++stats.frames;
    if (now - stats.last_log >= kStatsSeconds) {
        log_stats(state);
        state.pipelines.save(); // (when something new was made: the game may end without shutting the device down)
    }
    return ended ? kOk : gpu_value::kResultInvalidCall;
}

void record_begin_query(Backend& state, const GpuStateBlock& /*block*/, Query* query)
{
    query->recorded = false;
    if (!state.draws_made) {
        return;
    }
    const uint64_t serial = state.frames.serial();
    uint64_t& used = core::at(state.query_slot_used, query->index);
    if (!query->fresh) {
        if (used >= serial) {
            return; // (its slot already used in this submission: no reset can go before it - 0 pixels)
        }
        vkCmdResetQueryPool(state.frames.uploads(), query->pool, query->slot, 1);
        query->fresh = true;
    }
    if (!ensure_pass(state, nullptr)) {
        return;
    }
    vkCmdBeginQuery(stream(state), query->pool, query->slot, 0);
    used = serial;
    query->fresh = false;
    query->recorded = true;
    state.pass.queries.push_back(query);
}

void record_end_query(Backend& state, Query* query)
{
    std::vector<Query*>& open = state.pass.queries;
    const auto found = std::ranges::find(open, query);
    if (found != open.end()) {
        end_query_in_pass(state.frames.stream(), state, query);
        open.erase(found);
    }
}

namespace {

// What a UI batch is drawn into: the open pass's colour (and depth) formats, its samples and area.
struct UiTarget {
    VkFormat colour = VK_FORMAT_UNDEFINED;
    VkFormat depth = VK_FORMAT_UNDEFINED;
    uint32_t samples = 1;
    VkExtent2D area{};
};

// The batch's draws recorded in the pass open in the stream (its textures' images in `images`, one per draw, made
// ready to be sampled before the pass opened); the stream's bound state forgotten after.
void draw_ui_batch(Backend& state, const UiBatch& batch, const std::vector<Image*>& images, const UiTarget& target)
{
    const float width = core::at(batch.display, 2);
    const float height = core::at(batch.display, 3);
    std::string error;
    const VkPipeline pipeline = state.pipelines.ui_pass(target.colour, target.depth, target.samples, &error);
    const SamplerKey linear{.address_u = gpu_value::kAddressClamp,
                            .address_v = gpu_value::kAddressClamp,
                            .address_w = gpu_value::kAddressClamp,
                            .mag_filter = gpu_value::kFilterLinear,
                            .min_filter = gpu_value::kFilterLinear};
    const VkSampler sampler = state.samplers.sampler(linear);
    // the display's rectangle to the target's -1 - 1: x' = x * 2 / width - 1 - left * 2 / width (and y the same)
    const float left = core::at(batch.display, 0);
    const float top = core::at(batch.display, 1);
    const std::array<float, 4> transform{2.0F / width, 2.0F / height, -1.0F - (left * 2.0F / width),
                                         -1.0F - (top * 2.0F / height)};
    const void* const transform_bytes = transform.data();
    const void* const index_bytes = batch.indices.data();
    const std::optional<RingSpan> vertices = state.ring.copy(batch.vertices, kLeastUniformAlignment);
    const std::optional<RingSpan> indices =
        state.ring.copy(std::span(static_cast<const uint8_t*>(index_bytes), batch.indices.size_bytes()),
                        kLeastUniformAlignment);
    const std::optional<RingSpan> block =
        state.ring.copy(std::span(static_cast<const uint8_t*>(transform_bytes), sizeof(transform)), state.uniform_alignment);
    if (pipeline == VK_NULL_HANDLE || sampler == VK_NULL_HANDLE || !vertices || !indices || !block) {
        if (first_report(state, kReportUi)) {
            get_log("vulkan: the UI not drawn (%s)", error.empty() ? "no room for its vertices" : error.c_str());
        }
        return;
    }
    VkCommandBuffer commands = stream(state);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    const VkViewport viewport{.x = 0.0F,
                              .y = 0.0F,
                              .width = static_cast<float>(target.area.width),
                              .height = static_cast<float>(target.area.height),
                              .minDepth = 0.0F,
                              .maxDepth = 1.0F};
    vkCmdSetViewport(commands, 0, 1, &viewport);
    vkCmdBindVertexBuffers(commands, 0, 1, &vertices->buffer, &vertices->offset);
    vkCmdBindIndexBuffer(commands, indices->buffer, indices->offset, VK_INDEX_TYPE_UINT16);
    const VkDescriptorBufferInfo uniforms{.buffer = block->buffer, .offset = block->offset, .range = sizeof(transform)};
    const Image* pushed = nullptr;
    bool any_pushed = false;
    const auto area_width = static_cast<int32_t>(target.area.width);
    const auto area_height = static_cast<int32_t>(target.area.height);
    const uint64_t serial = state.frames.serial();
    for (std::size_t at = 0; at < batch.draws.size(); ++at) {
        const UiDraw& draw = core::at(batch.draws, at);
        const GpuRect clip{.left = std::max(draw.clip.left, 0),
                           .top = std::max(draw.clip.top, 0),
                           .right = std::min(draw.clip.right, area_width),
                           .bottom = std::min(draw.clip.bottom, area_height)};
        if (draw.indices == 0 || clip.right <= clip.left || clip.bottom <= clip.top) {
            continue;
        }
        Image* const image = core::at(images, at);
        if (!any_pushed || image != pushed) {
            const Image& shown = image != nullptr ? *image : state.blank;
            const VkDescriptorImageInfo texture{.sampler = sampler, .imageView = shown.view, .imageLayout = shown.layout};
            std::array<VkWriteDescriptorSet, 2> writes{};
            for (VkWriteDescriptorSet& write : writes) {
                write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                write.descriptorCount = 1;
            }
            writes.front().dstBinding = kVertexUniformsBinding;
            writes.front().descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            writes.front().pBufferInfo = &uniforms;
            writes.back().dstBinding = kFirstTextureBinding;
            writes.back().descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes.back().pImageInfo = &texture;
            vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, state.pipelines.layout(), 0,
                                      static_cast<uint32_t>(writes.size()), writes.data());
            pushed = image;
            any_pushed = true;
        }
        const VkRect2D scissor{.offset = {.x = clip.left, .y = clip.top},
                               .extent = {.width = static_cast<uint32_t>(clip.right - clip.left),
                                          .height = static_cast<uint32_t>(clip.bottom - clip.top)}};
        vkCmdSetScissor(commands, 0, 1, &scissor);
        vkCmdDrawIndexed(commands, draw.indices, 1, draw.first_index, draw.base_vertex, 0);
        if (image != nullptr) {
            image->used = serial;
        }
        ++state.stats.draws;
    }
    state.bound = BoundState{}; // (the draws' pipeline, descriptors, buffers and dynamic states are gone)
}

// Whether a batch has anything to draw.
bool batch_drawn(const Backend& state, const UiBatch& batch)
{
    return state.draws_made && !batch.draws.empty() && !batch.vertices.empty() && !batch.indices.empty() &&
           core::at(batch.display, 2) > 0.0F && core::at(batch.display, 3) > 0.0F;
}

// The images a batch's draws sample, made ready to be sampled (outside the pass).
std::vector<Image*> batch_images(Backend& state, const UiBatch& batch)
{
    std::vector<Image*> images;
    images.reserve(batch.draws.size());
    for (const UiDraw& draw : batch.draws) {
        images.push_back(image_to_sample(state, draw.texture));
    }
    return images;
}

// A swapchain image's layout change, the stages and accesses either side.
struct ImageMove {
    VkImageLayout from = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout to = VK_IMAGE_LAYOUT_UNDEFINED;
    VkPipelineStageFlags after = 0;
    VkAccessFlags written = 0;
    VkPipelineStageFlags before = 0;
    VkAccessFlags read = 0;
};

void move_swapchain_image(VkCommandBuffer commands, VkImage image, const ImageMove& move)
{
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = move.written;
    barrier.dstAccessMask = move.read;
    barrier.oldLayout = move.from;
    barrier.newLayout = move.to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .baseMipLevel = 0, .levelCount = 1, .baseArrayLayer = 0, .layerCount = 1};
    vkCmdPipelineBarrier(commands, move.after, move.before, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

} // namespace

long record_ui_draws(Backend& state, const UiBatch& batch)
{
    if (!batch_drawn(state, batch)) {
        return kOk;
    }
    // (as a draw: the pass on other targets ended first, so what it drew can be sampled)
    if (state.pass.open && (state.pass.colour != core::at(state.targets, 0) || state.pass.depth != state.depth)) {
        end_pass(state);
    }
    const std::vector<Image*> images = batch_images(state, batch);
    if (!ensure_pass(state, nullptr)) {
        return kOk;
    }
    const OpenPass& pass = state.pass;
    state.frames.mark({.phase = gpu_markers::Phase::kGpu, .id = gpu_markers::section::kUi}); // (round GD)
    draw_ui_batch(state, batch, images,
                  {.colour = pass.colour_image->format,
                   .depth = pass.depth_image != nullptr ? pass.depth_image->format : VK_FORMAT_UNDEFINED,
                   .samples = static_cast<uint32_t>(pass.colour_image->samples),
                   .area = pass.area});
    state.frames.mark({.phase = gpu_markers::Phase::kGpu, .id = gpu_markers::section::kUi, .end = true});
    return kOk;
}

long record_ui_window_draws(Backend& state, UiWindow* window, const UiBatch& batch)
{
    if (!state.draws_made || window == nullptr || !window->pending) {
        return kOk;
    }
    end_pass(state); // (the game's pass ended: what it drew - the Scene panel's picture - can be sampled)
    const bool drawn = batch_drawn(state, batch);
    const std::vector<Image*> images = drawn ? batch_images(state, batch) : std::vector<Image*>{};
    VkCommandBuffer commands = stream(state);
    const VkImage image = core::at(window->images, window->image);
    // (the acquire's semaphore is waited for at the colour output stage)
    move_swapchain_image(commands, image,
                         {.from = VK_IMAGE_LAYOUT_UNDEFINED,
                          .to = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          .after = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                          .written = 0,
                          .before = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                          .read = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT});
    VkRenderingAttachmentInfo colour{};
    colour.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    colour.imageView = core::at(window->views, window->image);
    colour.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colour.resolveMode = VK_RESOLVE_MODE_NONE;
    colour.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colour.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colour.clearValue.color = {.float32 = {0.0F, 0.0F, 0.0F, 1.0F}};
    VkRenderingInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    info.renderArea = {.offset = {.x = 0, .y = 0}, .extent = window->extent};
    info.layerCount = 1;
    info.colorAttachmentCount = 1;
    info.pColorAttachments = &colour;
    vkCmdBeginRendering(commands, &info);
    if (drawn) {
        draw_ui_batch(state, batch, images, {.colour = window->format, .samples = 1, .area = window->extent});
    }
    commands = stream(state);
    vkCmdEndRendering(commands);
    move_swapchain_image(commands, image,
                         {.from = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          .to = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                          .after = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                          .written = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                          .before = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                          .read = 0});
    state.bound = BoundState{};
    ++state.stats.passes;
    state.frames.add_wait({.semaphore = core::at(window->acquired, state.frames.slot_index()),
                           .stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT});
    state.frames.add_signal(core::at(window->presented, window->image));
    return kOk;
}

} // namespace render::vulkan
