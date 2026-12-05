// NOT ORIGINAL - ray tracing's material table on Vulkan (vulkan_rt_materials.h).
#include "gpu_vulkan/vulkan_rt_materials.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <span>
#include <string_view>
#include <vector>
#include <volk.h>

#include "base/core/checked_index.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/gpu_handles.h"
#include "engine/gfx/rt_scene.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_memory.h"
#include "gpu_vulkan/vulkan_objects.h"
#include "gpu_vulkan/vulkan_ring.h"
#include "gpu_vulkan/vulkan_surface.h"
#include "platform/run_log.h"

namespace render::vulkan {

namespace {

constexpr uint32_t kAddressMirror = 2;     // (gpu_value has wrap, clamp and border only)
constexpr uint32_t kAddressMirrorOnce = 5; // (read as mirror: Vulkan's mirror-clamp needs a feature not enabled)
constexpr VkDeviceSize kStagingAlignment = 16;
constexpr uint32_t kRowGap = 16; // changed rows this close together go up as one copy

// An address mode's place in the samplers' order: wrap, mirror, clamp, border.
uint32_t address_place(uint32_t d3d_address)
{
    switch (d3d_address) {
    case kAddressMirror:
    case kAddressMirrorOnce:
        return 1;
    case gpu_value::kAddressClamp:
        return 2;
    case gpu_value::kAddressBorder:
        return 3;
    case gpu_value::kAddressWrap:
    default:
        return 0;
    }
}

constexpr std::array<VkSamplerAddressMode, kMaterialAddressModes> kAddressModes{
    VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER};

// Whether a texture's image can sit in a slot: sampled, colour, never drawn into (its layout is always the resting one).
bool slot_worthy(const Texture& texture)
{
    const Image& image = texture.image;
    constexpr VkImageUsageFlags kDrawnInto =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    return image.view != VK_NULL_HANDLE && image.aspect == VK_IMAGE_ASPECT_COLOR_BIT &&
           (image.usage & kDrawnInto) == 0 && image.resting == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

// Barriers around the records' copies: the reads of earlier submissions before the copy, every later read after it.
void records_barrier(VkCommandBuffer commands, bool before)
{
    const VkMemoryBarrier barrier{
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .pNext = nullptr,
        .srcAccessMask = before ? VkAccessFlags{0} : VkAccessFlags{VK_ACCESS_TRANSFER_WRITE_BIT},
        .dstAccessMask = before ? VkAccessFlags{VK_ACCESS_TRANSFER_WRITE_BIT} : VkAccessFlags{VK_ACCESS_SHADER_READ_BIT}};
    vkCmdPipelineBarrier(commands, before ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT,
                         before ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &barrier, 0,
                         nullptr, 0, nullptr);
}

constexpr std::string_view kMaterialGlsl = R"(#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_scalar_block_layout : require
#ifndef THUG2_MATERIAL_SET
#define THUG2_MATERIAL_SET 1
#endif
struct Material {
    uint texture_slot;
    uint sampler_index;
    uint uv_set;
    uint blend;
    float alpha_ref;
    uint flags;
    vec4 colour;
    float reflectivity;
    uint environment_pass;
    uint reflection_class;
    uint reflection_mask;
    uint surface_slot;
    float f0;
    uint mask_texture[3];
    uint mask_sampler[3];
    uint mask_mode[3];
    float kind_roughness;
    float kind_roughness_weight;
    float albedo_scale;
    uint layer_texture[3];
    uint layer_sampler[3];
    uint layer_mode[3];
    vec4 layer_colour[3];
};
layout(set = THUG2_MATERIAL_SET, binding = 0, scalar) readonly buffer MaterialRecords { Material material_records[]; };
layout(set = THUG2_MATERIAL_SET, binding = 1) uniform sampler material_samplers[32];
layout(set = THUG2_MATERIAL_SET, binding = 2) uniform texture2D material_textures[];
const uint MATERIAL_ALPHA_TESTED = 2u;
const uint MATERIAL_TRANSPARENT = 64u;
const uint MATERIAL_TWO_SIDED = 1024u; // (round EMIT: rt::kTwoSided - drawn without culling; an emitter's faces are its light's since round LD3)
// (round PERF4) An id past the table reads its last row - always the default record (MaterialTable keeps one spare row:
// texture 0, white, no environment pass). One record loaded by index: the compiler loads only the fields the caller
// reads. Before, a whole 49-word record chosen between the table's and a constant - every field loaded and kept live
// (the ray-traced shaders' registers).
Material material(uint id)
{
    return material_records[min(id, uint(material_records.length()) - 1u)];
}
vec4 material_texel_lod(uint id, vec2 uv, float lod)
{
    Material m = material(id);
    uint slot = m.texture_slot;
    uint chosen = min(m.sampler_index, 31u);
    return textureLod(sampler2D(material_textures[nonuniformEXT(slot)], material_samplers[nonuniformEXT(chosen)]),
                      uv, lod);
}
vec4 material_texel(uint id, vec2 uv)
{
    return material_texel_lod(id, uv, 0.0);
}
vec4 material_sample(uint id, vec2 uv)
{
    return material_texel_lod(id, uv, 0.0) * material(id).colour;
}
bool material_alpha_passes(uint id, float alpha)
{
    Material m = material(id);
    if ((m.flags & MATERIAL_ALPHA_TESTED) == 0u) {
        return true;
    }
    return uint(round(clamp(alpha, 0.0, 1.0) * 255.0)) >= uint(round(clamp(m.alpha_ref, 0.0, 1.0) * 255.0));
}
// (path tracing, stage 3) The alpha the game's alpha test compares at `uv`, with the vertex alpha `vertex_alpha` (0 - 1,
// as the vertex colour holds it: 128 - 0.5 - the game's usual): the texel's alone where the material says so
// (MATERIAL_TEXTURE_ALPHA - rt::kTextureAlpha), else the vertex alpha x the texel's, doubled (render_pc's generated pixel
// shader: r0.a = t0.a, or v0.a x t0.a x 2). Never the pass's fixed alpha (colour.a), which the game keeps out of it - it
// is 0 on nearly every material, and multiplied in it cut every alpha-tested surface away.
const uint MATERIAL_TEXTURE_ALPHA = 128u;
float material_drawn_alpha(uint id, vec2 uv, float vertex_alpha)
{
    float a = material_texel_lod(id, uv, 0.0).a;
    if ((material(id).flags & MATERIAL_TEXTURE_ALPHA) == 0u) {
        a = clamp(2.0 * vertex_alpha * a, 0.0, 1.0);
    }
    return a;
}
bool material_alpha_passes_at(uint id, vec2 uv)
{
    return material_alpha_passes(id, material_drawn_alpha(id, uv, 0.5));
}
// (round MATALB - one albedo definition) The material's albedo from its composed colour `linear` (decoded): x the
// calibration toward its kind's measured range (Material::albedo_scale - rt_material_table.h material_albedo_scale), at
// most 1. Every ray's surface reads its albedo through here, as the draws' surface_finish does with the same factor;
// the original's vertex colours and the relit store's tint never enter it (the original's light). A lamp's emission
// takes the colour as drawn, not this.
vec3 material_albedo(uint id, vec3 linear)
{
    return min(linear * material(id).albedo_scale, vec3(1.0));
}
bool material_has_surface(uint id)
{
    return material(id).surface_slot != 0u;
}
vec4 material_surface_lod(uint id, vec2 uv, float lod)
{
    Material m = material(id);
    if (m.surface_slot == 0u) {
        return vec4(0.5, 0.5, 1.0, 0.5);
    }
    uint chosen = min(m.sampler_index, 31u);
    return textureLod(sampler2D(material_textures[nonuniformEXT(m.surface_slot)], material_samplers[nonuniformEXT(chosen)]),
                      uv, lod);
}
float material_mask_alpha(uint id, uint k, vec2 uv, float lod)
{
    Material m = material(id);
    uint slot = m.mask_texture[k];
    uint chosen = min(m.mask_sampler[k], 31u);
    return textureLod(sampler2D(material_textures[nonuniformEXT(slot)], material_samplers[nonuniformEXT(chosen)]),
                      uv, lod).a;
}
// (round BIAS) The surface's colour as the game composes its passes (render_pc/pixel_shaders.cpp generated_pixel_shader -
// the colour the frame's shading lights): r0 = the first pass's texel x its colour (doubled), each layer's L = its
// texel x its colour (doubled), its alpha a its texel's or 2 x the vertex alpha x it (held to 1 for mode 5), blended
// into r0 by its mode - 1 / 2 add L x a / x the fixed alpha, 3 / 4 subtract, 5 / 6 lerp toward L by a / the fixed alpha,
// 7 / 8 multiply by a / the fixed alpha, 9 / 10 brighten (r0 x (1 + a)), 12 / 13 lerp by the pass before's alpha.
// Display-referred, held to 0 - 1 (the pixel shader's registers); alpha the first pass's texel's (the coverage).
// Environment-mapped passes (painted reflections) add no colour: a first one is black, later ones aren't layers.
const uint MATERIAL_LAYER_TEXTURE_ALPHA = 4096u;
// (round PERF2) ... from the first pass's texel already read (material_texel_lod at the point's uv, lod 0) - a caller
// that has it (its drawn alpha's) doesn't sample the texture twice
// (round BAKEALB - ray cones) each layer at its own level (layer_lod[k]: its texture's level for the footprint - the
// raster's mip; 0: the most detailed)
vec4 material_colour_from_lod(uint id, vec4 first, vec2 layer_uv[3], float layer_lod[3], float vertex_alpha)
{
    Material m = material(id);
    // (an environment-mapped first pass is a painted reflection - the reflections pass's light -, no albedo: ff_shaders.cpp
    // environment_texel_black, the frame's rule)
    vec3 r0 = m.environment_pass == 0u ? vec3(0.0) : first.rgb * m.colour.rgb;
    float before = (m.flags & MATERIAL_TEXTURE_ALPHA) != 0u ? first.a : clamp(2.0 * vertex_alpha * first.a, 0.0, 1.0);
    for (uint k = 0u; k < 3u; ++k) {
        uint mode = m.layer_mode[k] & 255u;
        if (mode == 0u) {
            continue;
        }
        uint chosen = min(m.layer_sampler[k], 31u);
        vec4 t = textureLod(sampler2D(material_textures[nonuniformEXT(m.layer_texture[k])],
                                      material_samplers[nonuniformEXT(chosen)]), layer_uv[k], layer_lod[k]);
        vec3 l = t.rgb * m.layer_colour[k].rgb;
        float a = (m.layer_mode[k] & MATERIAL_LAYER_TEXTURE_ALPHA) != 0u ? t.a : 2.0 * vertex_alpha * t.a;
        if (mode == 5u) {
            a = clamp(a, 0.0, 1.0);
        }
        float fixed_a = m.layer_colour[k].a;
        if (mode == 1u) r0 += l * a;
        else if (mode == 2u) r0 += l * fixed_a;
        else if (mode == 3u) r0 -= l * a;
        else if (mode == 4u) r0 -= l * fixed_a;
        else if (mode == 5u) r0 = mix(r0, l, a);
        else if (mode == 6u) r0 = mix(r0, l, fixed_a);
        else if (mode == 7u) r0 *= a;
        else if (mode == 8u) r0 *= fixed_a;
        else if (mode == 9u) r0 += r0 * a;
        else if (mode == 10u) r0 += r0 * fixed_a;
        else if (mode == 12u) r0 = mix(r0, l, before);
        else if (mode == 13u) r0 = mix(l, r0, before);
        r0 = clamp(r0, vec3(0.0), vec3(1.0));
        if (mode != 12u && mode != 13u) {
            before = clamp(a, 0.0, 1.0);
        }
    }
    return vec4(clamp(r0, vec3(0.0), vec3(1.0)), first.a * m.colour.a);
}
vec4 material_colour_from(uint id, vec4 first, vec2 layer_uv[3], float vertex_alpha)
{
    float level_zero[3] = float[3](0.0, 0.0, 0.0);
    return material_colour_from_lod(id, first, layer_uv, level_zero, vertex_alpha);
}
// (round BAKEALB - ray cones) The level a sampler picks for texture `slot` from the texture coordinates' change across a
// pixel (duv_dx, duv_dy - the screen's derivatives, or a ray cone's): the Vulkan rule - rho the texels the footprint's
// axes span, eta their ratio up to `most_anisotropy` (1: isotropic), lambda = log2(rho_max / eta) + bias.
float texture_level(uint slot, vec2 duv_dx, vec2 duv_dy, float bias, float most_anisotropy)
{
    vec2 size = vec2(textureSize(sampler2D(material_textures[nonuniformEXT(slot)], material_samplers[0]), 0));
    float rho_x = length(duv_dx * size);
    float rho_y = length(duv_dy * size);
    float rho_max = max(rho_x, rho_y);
    float rho_min = min(rho_x, rho_y);
    if (!(rho_max > 0.0)) {
        return 0.0;
    }
    float eta = rho_min > 0.0 ? min(rho_max / rho_min, max(most_anisotropy, 1.0)) : max(most_anisotropy, 1.0);
    return log2(rho_max / eta) + bias;
}
vec4 material_colour(uint id, vec2 uv, vec2 layer_uv[3], float vertex_alpha)
{
    return material_colour_from(id, material_texel_lod(id, uv, 0.0), layer_uv, vertex_alpha);
}
// (round PERF2) material_drawn_alpha from the first pass's texel already read
float material_drawn_alpha_from(uint id, vec4 first, float vertex_alpha)
{
    float a = first.a;
    if ((material(id).flags & MATERIAL_TEXTURE_ALPHA) == 0u) {
        a = clamp(2.0 * vertex_alpha * a, 0.0, 1.0);
    }
    return a;
}
)";

} // namespace

uint32_t material_sampler_index(const rt::Material& material)
{
    const uint32_t linear = material.filter >= gpu_value::kFilterLinear ? 1 : 0;
    return (linear * kMaterialAddressModes * kMaterialAddressModes) +
           (address_place(material.address_u) * kMaterialAddressModes) + address_place(material.address_v);
}

float record_f0(const rt::Material& material, float map_f0)
{
    return material.reflection_class == rt::kReflectWater ? rt::kReflectWaterF0 : map_f0;
}

void surface_reflection(const rt::Material& material, const Texture* colour, MaterialRecord* record)
{
    if ((material.flags & rt::kTransparent) != 0U) {
        return;
    }
    SurfaceGloss found;
    // (changed for the reflections' one light model) a surface with a surface map is shaded by the light model, which
    // leaves its environment's specular to the reflections pass where its texels are smooth (ff_shaders.cpp
    // surface_finish) - it reflects as its map's material says, whether or not the game drew it with a shine (the
    // environment-mapped pass was the game's only evidence of a gloss: a kerb, a ledge drawn with a sheen). Water and
    // glass keep their own classes (their materials the table's).
    if (record->reflectivity > 0.0F && record->reflection_class != rt::kReflectShiny) {
        return;
    }
    if (surface_map_gloss(colour, &found) && found.gloss > 0.0F && found.f0 > 0.0F) {
        record->reflectivity = found.gloss;
        record->reflection_class = rt::kReflectSurface;
        record->reflection_mask = rt::kReflectEverywhere;
        record->f0 = found.f0;
        record->kind_roughness = found.kind_roughness;
        record->kind_roughness_weight = found.kind_roughness_weight;
    }
}

MaterialRecord material_record(const rt::Material& material, uint32_t slot,
                               const std::array<uint32_t, rt::Material::kMaskPasses>& mask_slots,
                               const std::array<uint32_t, rt::Material::kLayerPasses>& layer_slots)
{
    MaterialRecord record{.texture = slot,
                          .sampler = material_sampler_index(material),
                          .uv_set = material.uv_set,
                          .blend = material.blend,
                          .alpha_ref = material.alpha_ref,
                          .flags = material.flags,
                          .colour = material.colour,
                          .reflectivity = material.reflectivity,
                          .environment_pass = material.environment_pass,
                          .reflection_class = material.reflection_class,
                          .reflection_mask = material.reflection_mask,
                          .surface_texture = 0,
                          .f0 = record_f0(material, 0.0F)};

    for (std::size_t k = 0; k < rt::Material::kMaskPasses; ++k) {
        const rt::Material::MaskPass& mask = core::at(material.mask_passes, k);
        if (mask.kind == rt::kMaskNone) {
            continue;
        }
        // (filtered linearly, as the pass's own texture is)
        core::at(record.mask_texture, k) = core::at(mask_slots, k);
        core::at(record.mask_sampler, k) = (kMaterialAddressModes * kMaterialAddressModes) +
                                           (address_place(mask.address_u) * kMaterialAddressModes) +
                                           address_place(mask.address_v);
        core::at(record.mask_mode, k) = (mask.kind & 0xFU) | ((mask.uv_set & 0xFU) << kMaskUvSetShift) |
                                        (mask.texture_alpha ? kMaskTextureAlpha : 0U);
    }
    // (round BIAS) the layers composed over the first pass (filtered linearly, as the pass's own texture is)
    for (std::size_t k = 0; k < rt::Material::kLayerPasses; ++k) {
        const rt::Material::LayerPass& layer = core::at(material.layers, k);
        if (layer.mode == 0U) {
            continue;
        }
        core::at(record.layer_texture, k) = core::at(layer_slots, k);
        core::at(record.layer_sampler, k) = (kMaterialAddressModes * kMaterialAddressModes) +
                                            (address_place(layer.address_u) * kMaterialAddressModes) +
                                            address_place(layer.address_v);
        core::at(record.layer_mode, k) = (layer.mode & 0xFFU) | ((layer.uv_set & 0xFU) << kLayerUvSetShift) |
                                         (layer.texture_alpha ? kLayerTextureAlpha : 0U);
        core::at(record.layer_colour, k) = layer.colour;
    }
    return record;
}

static_assert(rt::kTwoSided == 1024U, "the GLSL's MATERIAL_TWO_SIDED");
std::string_view material_glsl() { return kMaterialGlsl; }

uint32_t MaterialTable::device_slot_limit(VkPhysicalDevice device)
{
    VkPhysicalDeviceDescriptorIndexingProperties indexing{};
    indexing.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES;
    VkPhysicalDeviceProperties2 properties{};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = &indexing;
    vkGetPhysicalDeviceProperties2(device, &properties);
    // (the records' buffer counts as one resource of the stage)
    const uint32_t resources = indexing.maxPerStageUpdateAfterBindResources > 1
                                   ? indexing.maxPerStageUpdateAfterBindResources - 1
                                   : 0;
    const uint32_t limit = std::min({indexing.maxDescriptorSetUpdateAfterBindSampledImages,
                                     indexing.maxPerStageDescriptorUpdateAfterBindSampledImages, resources});
    return std::min(limit > kReservedSampledImages ? limit - kReservedSampledImages : 0, kMostTextureSlots);
}

bool MaterialTable::init(Backend& state, const Options& options)
{
    const std::scoped_lock lock(mutex_);
    if (layout_ != VK_NULL_HANDLE || !state.context.ray_tracing_enabled() || !state.draws_made) {
        return false;
    }
    device_ = state.context.device();
    const uint32_t limit = device_slot_limit(state.context.physical_device());
    slot_count_ = std::min(options.texture_slots != 0 ? options.texture_slots : kDefaultTextureSlots, limit);
    constexpr uint32_t kFirstFree = kWaterRipplesSlot + 1;
    first_slot_ = std::clamp<uint32_t>(options.first_slot, kFirstFree, slot_count_ > kFirstFree ? slot_count_ - 1 : kFirstFree);
    next_slot_ = first_slot_;
    bool made = slot_count_ > kFirstFree;
    for (uint32_t index = 0; made && index < kMaterialSamplerCount; ++index) {
        const uint32_t per_filter = kMaterialAddressModes * kMaterialAddressModes;
        const bool linear = index >= per_filter;
        const VkFilter filter = linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        const VkSamplerCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .magFilter = filter,
            .minFilter = filter,
            .mipmapMode = linear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST,
            .addressModeU = core::at(kAddressModes, (index % per_filter) / kMaterialAddressModes),
            .addressModeV = core::at(kAddressModes, index % kMaterialAddressModes),
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,
            .mipLodBias = 0.0F,
            .anisotropyEnable = VK_FALSE,
            .maxAnisotropy = 1.0F,
            .compareEnable = VK_FALSE,
            .compareOp = VK_COMPARE_OP_ALWAYS,
            .minLod = 0.0F,
            .maxLod = VK_LOD_CLAMP_NONE,
            .borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK,
            .unnormalizedCoordinates = VK_FALSE};
        made = vkCreateSampler(device_, &info, nullptr, &core::at(samplers_, index)) == VK_SUCCESS;
    }
    if (made) {
        const std::array<VkDescriptorSetLayoutBinding, 3> bindings{
            VkDescriptorSetLayoutBinding{.binding = kMaterialRecordsBinding,
                                         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                         .descriptorCount = 1,
                                         .stageFlags = VK_SHADER_STAGE_ALL,
                                         .pImmutableSamplers = nullptr},
            VkDescriptorSetLayoutBinding{.binding = kMaterialSamplersBinding,
                                         .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER,
                                         .descriptorCount = kMaterialSamplerCount,
                                         .stageFlags = VK_SHADER_STAGE_ALL,
                                         .pImmutableSamplers = nullptr},
            VkDescriptorSetLayoutBinding{.binding = kMaterialTexturesBinding,
                                         .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                         .descriptorCount = slot_count_,
                                         .stageFlags = VK_SHADER_STAGE_ALL,
                                         .pImmutableSamplers = nullptr}};
        const std::array<VkDescriptorBindingFlags, 3> flags{
            0, 0,
            VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
                VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT};
        const VkDescriptorSetLayoutBindingFlagsCreateInfo flag_info{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
            .pNext = nullptr,
            .bindingCount = static_cast<uint32_t>(flags.size()),
            .pBindingFlags = flags.data()};
        const VkDescriptorSetLayoutCreateInfo info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                   .pNext = &flag_info,
                                                   .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT,
                                                   .bindingCount = static_cast<uint32_t>(bindings.size()),
                                                   .pBindings = bindings.data()};
        made = vkCreateDescriptorSetLayout(device_, &info, nullptr, &layout_) == VK_SUCCESS;
    }
    slot_textures_.assign(slot_count_, nullptr);
    slot_users_.assign(slot_count_, {});
    made = made && make_generation(state, std::max<uint32_t>(options.first_rows, 1), &current_);
    if (made) {
        // (slot 0: the white texture, in the first set for good; the water's ripples' slot white until they are made)
        write_slots(state, current_.set, {0, kWaterRipplesSlot});
    }
    if (!made) {
        get_log("vulkan: the ray-tracing material table could not be made");
        destroy_generation(state, &current_);
        if (layout_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device_, layout_, nullptr);
            layout_ = VK_NULL_HANDLE;
        }
        for (VkSampler& sampler : samplers_) {
            if (sampler != VK_NULL_HANDLE) {
                vkDestroySampler(device_, sampler, nullptr);
                sampler = VK_NULL_HANDLE;
            }
        }
        return false;
    }
    get_log("vulkan: ray-tracing material table: %u texture slots (the device allows %u), %u rows to begin with",
            slot_count_, limit, current_.rows);
    return true;
}

void MaterialTable::shutdown(Backend& state)
{
    const std::scoped_lock lock(mutex_);
    if (layout_ == VK_NULL_HANDLE) {
        return;
    }
    for (RetiredGeneration& retired : retired_generations_) {
        destroy_generation(state, &retired.generation);
    }
    retired_generations_.clear();
    destroy_generation(state, &current_);
    vkDestroyDescriptorSetLayout(device_, layout_, nullptr);
    layout_ = VK_NULL_HANDLE;
    for (VkSampler& sampler : samplers_) {
        vkDestroySampler(device_, sampler, nullptr);
        sampler = VK_NULL_HANDLE;
    }
    records_.clear();
    record_textures_.clear();
    record_mask_textures_.clear();
    record_layer_textures_.clear();
    dirty_.clear();
    dirty_mark_.clear();
    slots_.clear();
    ++slot_changes_;
    slot_textures_.clear();
    slot_users_.clear();
    free_slots_.clear();
    retired_slots_.clear();
    slots_to_write_.clear();
    water_ripples_ = VK_NULL_HANDLE;
    water_ripples_shown_ = false;
    slot_count_ = 0;
    device_ = nullptr;
}

bool MaterialTable::make_generation(Backend& state, uint32_t rows, Generation* made)
{
    const std::array<VkDescriptorPoolSize, 3> sizes{
        VkDescriptorPoolSize{.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1},
        VkDescriptorPoolSize{.type = VK_DESCRIPTOR_TYPE_SAMPLER, .descriptorCount = kMaterialSamplerCount},
        VkDescriptorPoolSize{.type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .descriptorCount = slot_count_}};
    const VkDescriptorPoolCreateInfo pool_info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                               .pNext = nullptr,
                                               .flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT,
                                               .maxSets = 1,
                                               .poolSizeCount = static_cast<uint32_t>(sizes.size()),
                                               .pPoolSizes = sizes.data()};
    if (vkCreateDescriptorPool(device_, &pool_info, nullptr, &made->pool) != VK_SUCCESS) {
        made->pool = VK_NULL_HANDLE;
        return false;
    }
    const VkDescriptorSetVariableDescriptorCountAllocateInfo count_info{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO,
        .pNext = nullptr,
        .descriptorSetCount = 1,
        .pDescriptorCounts = &slot_count_};
    const VkDescriptorSetAllocateInfo set_info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                               .pNext = &count_info,
                                               .descriptorPool = made->pool,
                                               .descriptorSetCount = 1,
                                               .pSetLayouts = &layout_};
    if (vkAllocateDescriptorSets(device_, &set_info, &made->set) != VK_SUCCESS) {
        made->set = VK_NULL_HANDLE;
        return false;
    }
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(rows) * sizeof(MaterialRecord);
    if (!state.memory.create_buffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                    BufferPlace::kDevice, &made->buffer)) {
        return false;
    }
    made->rows = rows;
    const VkDescriptorBufferInfo buffer{.buffer = made->buffer.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
    std::array<VkDescriptorImageInfo, kMaterialSamplerCount> samplers{};
    for (uint32_t index = 0; index < kMaterialSamplerCount; ++index) {
        core::at(samplers, index) = {.sampler = core::at(samplers_, index),
                                     .imageView = VK_NULL_HANDLE,
                                     .imageLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    }
    const std::array<VkWriteDescriptorSet, 2> writes{
        VkWriteDescriptorSet{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                             .pNext = nullptr,
                             .dstSet = made->set,
                             .dstBinding = kMaterialRecordsBinding,
                             .dstArrayElement = 0,
                             .descriptorCount = 1,
                             .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                             .pImageInfo = nullptr,
                             .pBufferInfo = &buffer,
                             .pTexelBufferView = nullptr},
        VkWriteDescriptorSet{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                             .pNext = nullptr,
                             .dstSet = made->set,
                             .dstBinding = kMaterialSamplersBinding,
                             .dstArrayElement = 0,
                             .descriptorCount = kMaterialSamplerCount,
                             .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER,
                             .pImageInfo = samplers.data(),
                             .pBufferInfo = nullptr,
                             .pTexelBufferView = nullptr}};
    vkUpdateDescriptorSets(device_, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
    // (every row the buffer holds goes up before anything reads it: the rows not set read as white)
    std::vector<MaterialRecord> all(rows);
    std::copy_n(records_.begin(), std::min<std::size_t>(records_.size(), rows), all.begin());
    std::vector<uint8_t> raw(all.size() * sizeof(MaterialRecord));
    std::memcpy(raw.data(), all.data(), raw.size());
    const std::optional<RingSpan> staged = state.staging.copy(raw, kStagingAlignment);
    if (!staged) {
        return false;
    }
    VkCommandBuffer commands = state.frames.uploads();
    const VkBufferCopy region{.srcOffset = staged->offset, .dstOffset = 0, .size = raw.size()};
    vkCmdCopyBuffer(commands, staged->buffer, made->buffer.buffer, 1, &region);
    records_barrier(commands, false);
    return true;
}

void MaterialTable::destroy_generation(Backend& state, Generation* generation)
{
    if (generation->pool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_, generation->pool, nullptr); // (its set with it)
    }
    state.memory.destroy_buffer(&generation->buffer);
    *generation = Generation{};
}

void MaterialTable::write_slots(Backend& state, VkDescriptorSet set, const std::vector<uint32_t>& slots)
{
    if (slots.empty()) {
        return;
    }
    std::vector<VkDescriptorImageInfo> images;
    std::vector<VkWriteDescriptorSet> writes;
    images.reserve(slots.size());
    writes.reserve(slots.size());
    for (const uint32_t slot : slots) {
        const Texture* const texture = core::at(slot_textures_, slot);
        const bool shown = texture != nullptr && state.textures.contains(texture) && slot_worthy(*texture);
        const Image& image = shown ? texture->image : state.blank;
        // (round MIST) the water's ripples' slot: their image, else white
        const bool ripples = slot == kWaterRipplesSlot && water_ripples_ != VK_NULL_HANDLE;
        if (slot == kWaterRipplesSlot) {
            water_ripples_shown_ = ripples;
        }
        images.push_back({.sampler = VK_NULL_HANDLE,
                          .imageView = ripples ? water_ripples_ : image.view,
                          .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
        writes.push_back({.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                          .pNext = nullptr,
                          .dstSet = set,
                          .dstBinding = kMaterialTexturesBinding,
                          .dstArrayElement = slot,
                          .descriptorCount = 1,
                          .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                          .pImageInfo = &images.back(),
                          .pBufferInfo = nullptr,
                          .pTexelBufferView = nullptr});
    }
    vkUpdateDescriptorSets(device_, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
}

uint32_t MaterialTable::slot_for(Texture* texture)
{
    if (const auto found = slots_.find(texture); found != slots_.end()) {
        return found->second;
    }
    uint32_t slot = 0;
    if (!free_slots_.empty()) {
        slot = free_slots_.back();
        free_slots_.pop_back();
    } else if (next_slot_ < slot_count_) {
        slot = next_slot_++;
    } else {
        if (!full_reported_) {
            full_reported_ = true;
            get_log("vulkan: the ray-tracing material table's %u texture slots are all used - more shown as white",
                    slot_count_);
        }
        return 0;
    }
    slots_.emplace(texture, slot);
    ++slot_changes_;
    core::at(slot_textures_, slot) = texture;
    slots_to_write_.push_back(slot);
    return slot;
}

void MaterialTable::mark_dirty(uint32_t row)
{
    if (dirty_mark_.size() <= row) {
        dirty_mark_.resize(static_cast<std::size_t>(row) + 1, 0);
    }
    if (core::at(dirty_mark_, row) == 0) {
        core::at(dirty_mark_, row) = 1;
        dirty_.push_back(row);
    }
}

void MaterialTable::set(rt::MaterialId id, const rt::Material& material)
{
    const std::scoped_lock lock(mutex_);
    if (layout_ == VK_NULL_HANDLE || id == 0) {
        return;
    }
    if (records_.size() <= id) {
        records_.resize(static_cast<std::size_t>(id) + 1);
        record_textures_.resize(static_cast<std::size_t>(id) + 1, nullptr);
        record_mask_textures_.resize(static_cast<std::size_t>(id) + 1);
        record_layer_textures_.resize(static_cast<std::size_t>(id) + 1);
    }
    Texture* const texture = material.texture != nullptr ? object(material.texture) : nullptr;
    const uint32_t slot = texture != nullptr ? slot_for(texture) : 0;
    MaterialRecord& record = core::at(records_, id);
    const bool user_known = core::at(record_textures_, id) == texture && record.texture == slot;
    // (the mask passes' textures: slots of their own, their users noted as the first texture's)
    std::array<Texture*, rt::Material::kMaskPasses> masks{};
    std::array<uint32_t, rt::Material::kMaskPasses> mask_slots{};
    std::array<bool, rt::Material::kMaskPasses> mask_known{};
    for (std::size_t k = 0; k < rt::Material::kMaskPasses; ++k) {
        const rt::Material::MaskPass& mask = core::at(material.mask_passes, k);
        Texture* const mask_texture =
            mask.kind != rt::kMaskNone && mask.texture != nullptr ? object(mask.texture) : nullptr;
        core::at(masks, k) = mask_texture;
        core::at(mask_slots, k) = mask_texture != nullptr ? slot_for(mask_texture) : 0;
        core::at(mask_known, k) = core::at(core::at(record_mask_textures_, id), k) == mask_texture &&
                                  core::at(record.mask_texture, k) == core::at(mask_slots, k);
    }
    // (round BIAS) the layers' textures likewise
    std::array<Texture*, rt::Material::kLayerPasses> layers{};
    std::array<uint32_t, rt::Material::kLayerPasses> layer_slots{};
    std::array<bool, rt::Material::kLayerPasses> layer_known{};
    for (std::size_t k = 0; k < rt::Material::kLayerPasses; ++k) {
        const rt::Material::LayerPass& layer = core::at(material.layers, k);
        Texture* const layer_texture = layer.mode != 0U && layer.texture != nullptr ? object(layer.texture) : nullptr;
        core::at(layers, k) = layer_texture;
        core::at(layer_slots, k) = layer_texture != nullptr ? slot_for(layer_texture) : 0;
        core::at(layer_known, k) = core::at(core::at(record_layer_textures_, id), k) == layer_texture &&
                                   core::at(record.layer_texture, k) == core::at(layer_slots, k);
    }
    record = material_record(material, slot, mask_slots, layer_slots);
    core::at(record_textures_, id) = texture;
    core::at(record_mask_textures_, id) = masks;
    core::at(record_layer_textures_, id) = layers;
    if (slot != 0 && !user_known) {
        core::at(slot_users_, slot).push_back(id);
    }
    // (NOT ORIGINAL - rt_pbr) the texture's surface map in a slot of its own (vulkan_surface.h)
    if (Texture* const map = texture != nullptr ? surface_map_for(texture) : nullptr; map != nullptr) {
        record.surface_texture = slot_for(map);
        record.f0 = record_f0(material, surface_map_f0(texture));
        // (round MATALB: the albedo's calibration; round POOL - water's body colour is its own model, as rt_material_table.h
        // material_albedo_scale says: its texture as drawn, the raster's water body's - water_shader.cpp)
        record.albedo_scale =
            material.reflection_class == rt::kReflectWater ? 1.0F : surface_map_albedo_scale(texture);
        if (record.surface_texture != 0) {
            core::at(slot_users_, record.surface_texture).push_back(id);
            // (added for the surface reflections) a surface the game gave no shine reflects as its map says it is glossy
            // (not one seen through: glows, panes and leaves keep their own look)
            surface_reflection(material, texture, &record);
        }
    }
    for (std::size_t k = 0; k < rt::Material::kMaskPasses; ++k) {
        if (core::at(mask_slots, k) != 0 && !core::at(mask_known, k)) {
            core::at(slot_users_, core::at(mask_slots, k)).push_back(id);
        }
    }
    for (std::size_t k = 0; k < rt::Material::kLayerPasses; ++k) {
        if (core::at(layer_slots, k) != 0 && !core::at(layer_known, k)) {
            core::at(slot_users_, core::at(layer_slots, k)).push_back(id);
        }
    }
    mark_dirty(id);
}

void MaterialTable::remove(rt::MaterialId id)
{
    const std::scoped_lock lock(mutex_);
    if (layout_ == VK_NULL_HANDLE || id == 0 || id >= records_.size()) {
        return;
    }
    core::at(records_, id) = MaterialRecord{};
    core::at(record_textures_, id) = nullptr;
    core::at(record_mask_textures_, id) = {};
    core::at(record_layer_textures_, id) = {};
    mark_dirty(id);
}

void MaterialTable::texture_released(Backend& state, Texture* texture)
{
    const std::scoped_lock lock(mutex_);
    const auto found = slots_.find(texture);
    if (found == slots_.end()) {
        return;
    }
    const uint32_t slot = found->second;
    slots_.erase(found);
    ++slot_changes_;
    core::at(slot_textures_, slot) = nullptr;
    // (white at once: the image goes when the submissions that may read it have finished, the slot no sooner)
    write_slots(state, current_.set, {slot});
    std::erase(slots_to_write_, slot);
    for (const rt::MaterialId id : core::at(slot_users_, slot)) {
        if (core::at(record_textures_, id) == texture) {
            core::at(records_, id).texture = 0;
            core::at(record_textures_, id) = nullptr;
            mark_dirty(id);
        }
        if (core::at(records_, id).surface_texture == slot) { // (NOT ORIGINAL - rt_pbr: a surface map let go of)
            core::at(records_, id).surface_texture = 0;
            mark_dirty(id);
        }
        for (std::size_t k = 0; k < rt::Material::kMaskPasses; ++k) {
            if (core::at(core::at(record_mask_textures_, id), k) == texture) {
                core::at(core::at(records_, id).mask_texture, k) = 0;
                core::at(core::at(record_mask_textures_, id), k) = nullptr;
                mark_dirty(id);
            }
        }
        for (std::size_t k = 0; k < rt::Material::kLayerPasses; ++k) {
            if (core::at(core::at(record_layer_textures_, id), k) == texture) {
                core::at(core::at(records_, id).layer_texture, k) = 0;
                core::at(core::at(record_layer_textures_, id), k) = nullptr;
                mark_dirty(id);
            }
        }
    }
    core::at(slot_users_, slot).clear();
    retired_slots_.push_back({.slot = slot, .serial = state.frames.serial()});
}

bool MaterialTable::upload_dirty_rows(Backend& state)
{
    // (one staging copy of every run, one copy command)
    std::ranges::sort(dirty_);
    std::vector<uint8_t> bytes;
    std::vector<VkBufferCopy> regions;
    std::size_t at = 0;
    while (at < dirty_.size()) {
        const uint32_t run_first = core::at(dirty_, at);
        uint32_t run_last = run_first;
        while (at + 1 < dirty_.size() && core::at(dirty_, at + 1) - run_last <= kRowGap) {
            run_last = core::at(dirty_, ++at);
        }
        ++at;
        regions.push_back({.srcOffset = bytes.size(),
                           .dstOffset = static_cast<VkDeviceSize>(run_first) * sizeof(MaterialRecord),
                           .size = static_cast<VkDeviceSize>(run_last - run_first + 1) * sizeof(MaterialRecord)});
        const std::span<const MaterialRecord> run(&core::at(records_, run_first), run_last - run_first + 1);
        const std::size_t end = bytes.size();
        bytes.resize(end + run.size_bytes());
        std::memcpy(&core::at(bytes, end), run.data(), run.size_bytes());
    }
    const std::optional<RingSpan> staged = state.staging.copy(bytes, kStagingAlignment);
    if (!staged) {
        return false;
    }
    for (VkBufferCopy& region : regions) {
        region.srcOffset += staged->offset;
    }
    VkCommandBuffer commands = state.frames.uploads();
    records_barrier(commands, true);
    vkCmdCopyBuffer(commands, staged->buffer, current_.buffer.buffer, static_cast<uint32_t>(regions.size()),
                    regions.data());
    records_barrier(commands, false);
    return true;
}

bool MaterialTable::make_visible(Backend& state)
{
    const std::scoped_lock lock(mutex_);
    if (layout_ == VK_NULL_HANDLE) {
        return true;
    }
    const uint64_t completed = state.frames.completed();
    std::erase_if(retired_generations_, [&](RetiredGeneration& retired) {
        if (retired.serial > completed) {
            return false;
        }
        destroy_generation(state, &retired.generation);
        return true;
    });
    std::erase_if(retired_slots_, [&](const RetiredSlot& retired) {
        if (retired.serial > completed) {
            return false;
        }
        free_slots_.push_back(retired.slot);
        return true;
    });
    bool ok = true;
    if (records_.size() >= current_.rows) {
        // a bigger buffer and a set naming it: every slot written again, every row copied up. (Round PERF4) The last
        // row is never a material's: it stays the default record, which material() returns for an id past the table
        // (kMaterialGlsl) - one load of the fields a shader reads, no whole record chosen between two.
        Generation grown;
        const auto rows =
            static_cast<uint32_t>(std::max<std::size_t>(records_.size() + 1, std::size_t{current_.rows} * 2));
        if (!make_generation(state, rows, &grown)) {
            destroy_generation(state, &grown);
            return false;
        }
        std::vector<uint32_t> slots{0, kWaterRipplesSlot};
        for (uint32_t slot = first_slot_; slot < next_slot_; ++slot) {
            slots.push_back(slot);
        }
        write_slots(state, grown.set, slots);
        if (current_.buffer.buffer != VK_NULL_HANDLE) {
            DeviceBuffer old_buffer = current_.buffer;
            current_.buffer = DeviceBuffer{};
            retire_buffer(state, &old_buffer);
        }
        retired_generations_.push_back({.generation = current_, .serial = state.frames.serial()});
        current_ = grown;
        ++changes_;
        slots_to_write_.clear();
        for (const uint32_t row : dirty_) {
            core::at(dirty_mark_, row) = 0;
        }
        dirty_.clear();
        return true;
    }
    if (!slots_to_write_.empty() || !dirty_.empty()) {
        ++changes_;
    }
    std::ranges::sort(slots_to_write_);
    const auto repeated = std::ranges::unique(slots_to_write_);
    slots_to_write_.erase(repeated.begin(), repeated.end());
    write_slots(state, current_.set, slots_to_write_);
    slots_to_write_.clear();
    if (!dirty_.empty()) {
        ok = upload_dirty_rows(state);
        for (const uint32_t row : dirty_) {
            core::at(dirty_mark_, row) = 0;
        }
        dirty_.clear();
    }
    return ok;
}

uint32_t MaterialTable::slots_in_use() const
{
    const std::scoped_lock lock(mutex_);
    return static_cast<uint32_t>(slots_.size());
}

uint32_t MaterialTable::texture_slot(GpuTexture* texture)
{
    const std::scoped_lock lock(mutex_);
    Texture* const found = texture != nullptr ? object(texture) : nullptr;
    return layout_ != VK_NULL_HANDLE && found != nullptr ? slot_for(found) : 0;
}

void MaterialTable::set_water_ripples(VkImageView view)
{
    const std::scoped_lock lock(mutex_);
    if (layout_ == VK_NULL_HANDLE || view == water_ripples_) {
        return;
    }
    water_ripples_ = view;
    slots_to_write_.push_back(kWaterRipplesSlot);
}

bool MaterialTable::water_ripples_shown() const
{
    const std::scoped_lock lock(mutex_);
    return water_ripples_shown_;
}

uint32_t MaterialTable::slot_of(GpuTexture* texture) const
{
    const std::scoped_lock lock(mutex_);
    const auto found = slots_.find(object(texture));
    return found != slots_.end() ? found->second : 0;
}

MaterialRecord MaterialTable::record(rt::MaterialId id) const
{
    const std::scoped_lock lock(mutex_);
    return id < records_.size() ? core::at(records_, id) : MaterialRecord{};
}

MaterialTable::TextureInfo MaterialTable::texture_info(rt::MaterialId id) const
{
    const std::scoped_lock lock(mutex_);
    TextureInfo info;
    if (id >= records_.size() || core::at(records_, id).texture == 0 || id >= record_textures_.size()) {
        return info;
    }
    const Texture* const texture = core::at(record_textures_, id);
    if (texture == nullptr) {
        return info;
    }
    info.slot = core::at(records_, id).texture;
    info.width = std::max(texture->desc.width, 1U);
    info.height = std::max(texture->desc.height, 1U);
    info.uploads = texture->level0_uploads;
    return info;
}

uint64_t MaterialTable::changes() const
{
    const std::scoped_lock lock(mutex_);
    return changes_;
}

uint64_t MaterialTable::slot_changes() const
{
    const std::scoped_lock lock(mutex_);
    return slot_changes_;
}

} // namespace render::vulkan
