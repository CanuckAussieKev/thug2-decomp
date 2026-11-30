#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <volk.h>

#include "engine/gfx/gpu_handles.h"
#include "engine/gfx/rt_scene.h"
#include "gpu_vulkan/vulkan_memory.h"

// NOT ORIGINAL - ray tracing's material table on Vulkan (vulkan_rt_materials.cpp; docs/design/vulkan.md "Ray tracing",
// R3): every surface the renderer registers (rt::Material, engine/gfx/rt_scene.h) as a record a shader reads, and the
// textures they use as one bindless array, so a ray's hit can be shaded whatever it hit. Made only when ray tracing is
// enabled (Context::ray_tracing_enabled); without it nothing here exists and nothing else changes.
//
// The descriptor set (layout(): bind it at any set number - the GLSL below reads THUG2_MATERIAL_SET, 1 by default):
//   binding 0  readonly buffer, scalar layout: MaterialRecord records[] - row n is MaterialId n (ids are never reused,
//              so the rows grow with the session: kMaterialRecordBytes each); row 0 and rows never set are untextured white
//   binding 1  sampler samplers[kMaterialSamplerCount] - address u x address v (wrap, mirror, clamp, border transparent
//              black) x filter (nearest, linear), written once per set; sampled at an explicit level (a ray has no
//              derivatives), so no anisotropy. (Not immutable samplers: the AMD driver here read every index of an
//              immutable array, non-uniformly indexed, as its first sampler.)
//   binding 2  texture2D textures[] - partially bound, update-after-bind, a variable count (texture_slots()); slot 0 is
//              the backend's 1x1 opaque white texture
// Separate images and samplers rather than combined ones: a material picks its sampler independently of its texture
// (the game's passes set the addressing per pass, not per texture), with one slot per texture and no slot per pair;
// and combined image samplers would count against the device's sampler limits too.
//
// Textures: a texture gets a slot the first time a material uses it, kept until the texture is released; then the slot
// is set back to the white texture at once, every material using it reads slot 0, and the slot is handed out again
// only once the submissions that may have read it have finished. A texture the game draws into (a render target, a
// depth texture) is shown as white: its layout changes within the frame, and a slot must stay sampleable throughout.
// The sampled view is the raster draws' (the X formats' alpha reads 1), so a texel reads as it does there.
//
// The records: set() / remove() change a copy kept here (any thread; the table's own lock); make_visible() - once a
// frame, with the backend's lock held, before the work that reads the table is recorded - writes the new texture slots
// and copies the changed rows into the device's buffer in the frame's uploads (the reads of the frames before waited for
// first, every later read after). When the rows outgrow the buffer, a buffer twice the size and a new descriptor set are
// made (the old ones destroyed once their submissions have finished): fetch descriptor_set() after make_visible().
namespace render::vulkan {

struct Backend;
struct Texture;

// The samplers of binding 1, by index: sampler_index(address u, address v, linear).
inline constexpr uint32_t kMaterialAddressModes = 4; // wrap, mirror, clamp, border
inline constexpr uint32_t kMaterialSamplerCount = kMaterialAddressModes * kMaterialAddressModes * 2;
// (round MIST) the linear filter's sampler that wraps both ways (the linear ones follow the nearest ones; wrap is mode 0)
inline constexpr uint32_t kMaterialLinearWrapSampler = kMaterialAddressModes * kMaterialAddressModes;
// (round MIST - one water surface for every ray) The textures[] slot kept for the water's ripple texture (vulkan_water.cpp's
// waves image - the water shader's): every ray pass that binds the table reads the waves' ripples from it
// (vulkan_rt_scene.h water_facet). White until the image is made; the slots handed out to textures start after it.
inline constexpr uint32_t kWaterRipplesSlot = 1;
inline constexpr uint32_t kMaterialRecordsBinding = 0;
inline constexpr uint32_t kMaterialSamplersBinding = 1;
inline constexpr uint32_t kMaterialTexturesBinding = 2;

// A row of binding 0 (scalar layout: 196 bytes). The GLSL's `Material` has the same members in the same order.
struct MaterialRecord {
    uint32_t texture = 0; // slot in textures[] (0: white)
    uint32_t sampler = 0; // index in samplers[]
    uint32_t uv_set = 0;
    uint32_t blend = 0;
    float alpha_ref = 0.0F; // 0..1
    uint32_t flags = 0;     // rt::InstanceFlag's kAlphaTested / kTransparent
    std::array<float, 4> colour{1.0F, 1.0F, 1.0F, 1.0F};
    // (added by R5's reflections) rt::Material's reflectivity (0 - 1) and environment_pass (rt::kNoEnvironmentPass: none)
    float reflectivity = 0.0F;
    uint32_t environment_pass = rt::kNoEnvironmentPass;
    // (added for the water and glass) rt::Material's reflection_class (rt::kReflectShiny...) and reflection_mask
    // (rt::kReflectEverywhere...)
    uint32_t reflection_class = 0;
    uint32_t reflection_mask = 0;
    // (added by the per-pixel lighting, rt_pbr - vulkan_surface.h) the texture's surface map's slot in textures[] (0:
    // none): RGBA = tangent-space normal x (+u), y (+v) as 0 - 1 for -1 - 1, roughness, height (0.5: the surface) - for
    // displacement (tessellation), hit shading and the effects
    uint32_t surface_texture = 0;
    // The surface's Fresnel reflectance face-on (Schlick's F0) - the one value the ray-traced passes read: water
    // (reflection_class rt::kReflectWater) rt::kReflectWaterF0 whatever its map says; otherwise its surface map's class's
    // (surface_map_format.h; 0: no map). Glass's reflections take rt_glass_reflectance instead (an art setting, not a
    // material's: the game's windows are painted reflective sheets). record_f0() decides it.
    float f0 = 0.0F;
    // (added for the walls with windows) rt::Material::mask_passes: each one's texture slot (0: white), sampler index
    // and mode - its kind (rt::kMaskNone / Clear / Opaque) in bits 0 - 3, its texture coordinate set in bits 4 - 7,
    // kMaskTextureAlpha
    std::array<uint32_t, rt::Material::kMaskPasses> mask_texture{};
    std::array<uint32_t, rt::Material::kMaskPasses> mask_sampler{};
    std::array<uint32_t, rt::Material::kMaskPasses> mask_mode{};
    // (added for the surface reflections) the surface kind's roughness (the detail-material library's, rt_detail) and
    // how far it replaces the surface map's (0: the map's alone) - as the per-pixel lighting takes them
    float kind_roughness = 0.0F;
    float kind_roughness_weight = 0.0F;
    // (round MATALB - in the place of the retired least roughness) the factor the composed colour takes to be the
    // material's albedo: its texture's surface map's mean albedo held in its kind's measured range (vulkan_surface.h
    // surface_map_albedo_scale, rt_material_table.h material_albedo_scale; 1: as painted - no map)
    float albedo_scale = 1.0F;
    // (round BIAS) rt::Material::layers: each later pass composed over the first - its texture slot (0: white), sampler
    // index, mode word (its blend mode in bits 0 - 7, its coordinate set in 8 - 11, kLayerTextureAlpha; 0: none) and its
    // colour (doubled) with its fixed alpha
    std::array<uint32_t, rt::Material::kLayerPasses> layer_texture{};
    std::array<uint32_t, rt::Material::kLayerPasses> layer_sampler{};
    std::array<uint32_t, rt::Material::kLayerPasses> layer_mode{};
    std::array<std::array<float, 4>, rt::Material::kLayerPasses> layer_colour{};
};
inline constexpr std::size_t kMaterialRecordBytes = 196;
inline constexpr uint32_t kLayerUvSetShift = 8;
inline constexpr uint32_t kLayerTextureAlpha = 1U << 12;
inline constexpr uint32_t kMaskUvSetShift = 4;
inline constexpr uint32_t kMaskTextureAlpha = 1U << 8; // the alpha the texel's alone (else x the vertex alpha, doubled)
static_assert(sizeof(MaterialRecord) == kMaterialRecordBytes);

// The sampler index for a material's address modes (gpu_value::kAddress*) and filter (gpu_value::kFilter*).
uint32_t material_sampler_index(const rt::Material& material);
// A record as the table writes it for `material` with its texture in `slot` (its mask passes' textures in
// `mask_slots`; no surface map: the table adds it).
MaterialRecord material_record(const rt::Material& material, uint32_t slot,
                               const std::array<uint32_t, rt::Material::kMaskPasses>& mask_slots = {},
                               const std::array<uint32_t, rt::Material::kLayerPasses>& layer_slots = {});
// MaterialRecord::f0 for `material` whose surface map's class gives `map_f0` (0: no map): water's reflection class wins.
[[nodiscard]] float record_f0(const rt::Material& material, float map_f0);
// (added for the surface reflections) A record whose material isn't water or glass and isn't seen through, its texture
// `colour` with a surface map: reflective as the map's material says (vulkan_surface.h surface_map_gloss) - reflectivity
// the gloss, reflection class rt::kReflectSurface, f0 the map's - whether or not the game gave it a shine (the reflections
// pass adds its reflection where the light model left its own estimate out). Otherwise unchanged.
void surface_reflection(const rt::Material& material, const Texture* colour, MaterialRecord* record);

// The GLSL a shader puts right after its `#version 460` (and its own #extension lines; `#define THUG2_MATERIAL_SET n`
// first to bind the table at set n, 1 by default). It enables GL_EXT_nonuniform_qualifier and
// GL_EXT_scalar_block_layout, declares the three bindings and:
//   struct Material { uint texture_slot; uint sampler_index; uint uv_set; uint blend; float alpha_ref; uint flags;
//                     vec4 colour; float reflectivity; uint environment_pass;
//                     uint reflection_class; uint reflection_mask; uint surface_slot; float f0;
//                     uint mask_texture[3]; uint mask_sampler[3]; uint mask_mode[3];
//                     float kind_roughness; float kind_roughness_weight; float albedo_scale;
//                     uint layer_texture[3]; uint layer_sampler[3]; uint layer_mode[3]; vec4 layer_colour[3]; };
//   const uint MATERIAL_ALPHA_TESTED = 2u, MATERIAL_TRANSPARENT = 64u, MATERIAL_TWO_SIDED = 1024u;   (rt::InstanceFlag's values)
//   Material material(uint id)                       - the record (id: rt::MaterialId; 0: untextured white)
//   vec4 material_texel(uint id, vec2 uv)            - its texture at level 0 through its sampler (non-uniform indexing)
//   vec4 material_texel_lod(uint id, vec2 uv, float lod)
//   vec4 material_sample(uint id, vec2 uv)           - the texel times the material's colour
//   bool material_alpha_passes(uint id, float alpha) - the alpha test: true unless MATERIAL_ALPHA_TESTED and the
//                                                      8-bit alpha is below the 8-bit reference (GREATEREQUAL)
//   float material_drawn_alpha(uint id, vec2 uv, float vertex_alpha) - (path tracing, stage 3) the alpha the game draws
//                                                      and tests: the texel's (MATERIAL_TEXTURE_ALPHA, rt::kTextureAlpha)
//                                                      or the vertex alpha x the texel's, doubled - never colour.a (the
//                                                      pass's fixed alpha, kept out of it by the game)
//   bool material_alpha_passes_at(uint id, vec2 uv)  - the same for material_drawn_alpha(id, uv, 0.5) (the vertex alpha
//                                                      the game's vertices usually hold, 128)
//   vec3 material_albedo(uint id, vec3 linear)       - (round MATALB) its albedo from its composed colour (decoded): x
//                                                      albedo_scale, at most 1 - every ray's surface albedo
//   (rt_pbr) bool material_has_surface(uint id)      - whether its texture has a surface map
//   vec4 material_surface_lod(uint id, vec2 uv, float lod) - the map's texel through the material's sampler: normal
//                                                      x, y (0 - 1 for -1 - 1), roughness, height; (0.5, 0.5, 1, 0.5)
//                                                      without a map
//   float material_mask_alpha(uint id, uint k, vec2 uv, float lod) - mask pass k's texel alpha (uv: its set's
//                                                      coordinates, (mask_mode[k] >> 4) & 15)
//   (round BIAS) vec4 material_colour(uint id, vec2 uv, vec2 layer_uv[3], float vertex_alpha) - the surface's colour as
//                                                      the game composes its passes (display-referred, before the
//                                                      vertex colour): the first pass's texel x colour, each layer
//                                                      blended into it by its mode; alpha the first pass's texel's.
//                                                      layer_uv[k]: layer k's set's coordinates
//   (round PERF2) material_colour_from(uint id, vec4 first, ...) / material_drawn_alpha_from(uint id, vec4 first, float
//                                                      vertex_alpha) - the same from the first pass's texel already read
//                                                      ((layer_mode[k] >> 8) & 15); vertex_alpha as material_drawn_alpha's
//   (round BAKEALB) material_colour_from_lod(uint id, vec4 first, vec2 layer_uv[3], float layer_lod[3], float
//                                                      vertex_alpha) - the same with each layer at its own level
//   (round BAKEALB) float texture_level(uint slot, vec2 duv_dx, vec2 duv_dy, float bias, float most_anisotropy) - the
//                                                      level a sampler picks from the coordinates' change across a pixel
//                                                      (Vulkan's rule: anisotropy up to most_anisotropy, then the bias)
// The UVs are the caller's: the material says which set (uv_set) its texture uses.
std::string_view material_glsl();

class MaterialTable {
public:
    static constexpr uint32_t kDefaultTextureSlots = 1U << 16U;
    static constexpr uint32_t kDefaultFirstRows = 1U << 10U;
    struct Options {
        uint32_t texture_slots = 0;                // the textures[] count (0: kDefaultTextureSlots, within the limit)
        uint32_t first_rows = kDefaultFirstRows;   // the records' first buffer
        uint32_t first_slot = kWaterRipplesSlot + 1; // where new slots are handed out from (the checks: near the top)
    };
    // The most textures[] may hold, whatever the device allows (some allow billions: the table keeps a word or two per slot).
    static constexpr uint32_t kMostTextureSlots = 1U << 20U;
    // Sampled images left for the other sets of a pipeline that binds the table (its per-stage limits are shared).
    static constexpr uint32_t kReservedSampledImages = 64;

    MaterialTable() = default;
    MaterialTable(const MaterialTable&) = delete;
    MaterialTable& operator=(const MaterialTable&) = delete;
    MaterialTable(MaterialTable&&) = delete;
    MaterialTable& operator=(MaterialTable&&) = delete;
    ~MaterialTable() = default;

    // The textures[] count the device allows a set (its update-after-bind limits, kReservedSampledImages left over), at
    // most kMostTextureSlots.
    static uint32_t device_slot_limit(VkPhysicalDevice device);

    // The samplers, the layout, the first buffer and set (the backend's draw objects made; its lock held). False (and
    // nothing kept) when ray tracing isn't enabled or a step fails.
    bool init(Backend& state, const Options& options);
    bool init(Backend& state) { return init(state, Options{}); }
    // Everything destroyed (the device's work finished first: Frames::shutdown).
    void shutdown(Backend& state);
    [[nodiscard]] bool ready() const { return layout_ != VK_NULL_HANDLE; }

    // Any thread.
    void set(rt::MaterialId id, const rt::Material& material);
    void remove(rt::MaterialId id);

    // The backend's lock held. A texture released: its slot set back to white, its materials to slot 0.
    void texture_released(Backend& state, Texture* texture);
    // The frame's changes recorded (the uploads command buffer); false when the memory ran out.
    bool make_visible(Backend& state);

    [[nodiscard]] VkDescriptorSetLayout layout() const { return layout_; }
    [[nodiscard]] VkDescriptorSet descriptor_set() const { return current_.set; }
    // (round SUBPIX) A texture's slot, taken when it has none - a mesh's emission map (vulkan_rt_scene.cpp's geometry rows
    // name it: GeometryRecord::emission_slot); 0 when every slot is used or the table isn't made.
    [[nodiscard]] uint32_t texture_slot(GpuTexture* texture);

    // (round MIST) The water's ripple texture in kWaterRipplesSlot (the backend's lock held; VK_NULL_HANDLE: white again) -
    // written into the set at the next make_visible; water_ripples_shown: written there (the rays may read it).
    void set_water_ripples(VkImageView view);
    [[nodiscard]] bool water_ripples_shown() const;

    // For the checks.
    [[nodiscard]] uint32_t texture_slots() const { return slot_count_; }
    [[nodiscard]] uint32_t slots_in_use() const;
    [[nodiscard]] uint32_t slot_of(GpuTexture* texture) const; // 0: none
    [[nodiscard]] uint32_t rows() const { return current_.rows; }
    [[nodiscard]] MaterialRecord record(rt::MaterialId id) const;
    // (round OM - opacity micromaps, vulkan_rt_micromaps.h) A material's texture as the table has it: its slot (0: the
    // white texture), its size and how often its level 0 was uploaded (vulkan_objects.h Texture::level0_uploads; 0 and
    // 1 x 1 for the white texture)...
    struct TextureInfo {
        uint32_t slot = 0;
        uint32_t width = 1;
        uint32_t height = 1;
        uint64_t uploads = 0;
    };
    [[nodiscard]] TextureInfo texture_info(rt::MaterialId id) const;
    // ... and how many make_visible calls changed something the shaders read (rows, slots, a new buffer).
    [[nodiscard]] uint64_t changes() const;
    // (round PERSIST) ... and how many times a texture's slot was given, taken back or every slot dropped (slot_of's
    // answers changed) - the ray tracing scene's kept rows read the emission maps' slots.
    [[nodiscard]] uint64_t slot_changes() const;

private:
    // A buffer of records and the set that names it.
    struct Generation {
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
        DeviceBuffer buffer;
        uint32_t rows = 0;
    };
    struct RetiredGeneration {
        Generation generation;
        uint64_t serial = 0;
    };
    struct RetiredSlot {
        uint32_t slot = 0;
        uint64_t serial = 0;
    };

    uint32_t slot_for(Texture* texture); // (the table's lock held)
    void mark_dirty(uint32_t row);
    bool make_generation(Backend& state, uint32_t rows, Generation* made);
    void destroy_generation(Backend& state, Generation* generation);
    void write_slots(Backend& state, VkDescriptorSet set, const std::vector<uint32_t>& slots);
    bool upload_dirty_rows(Backend& state);

    mutable std::mutex mutex_;
    VkDevice device_ = nullptr;
    std::array<VkSampler, kMaterialSamplerCount> samplers_{};
    VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
    uint32_t slot_count_ = 0;
    uint32_t first_slot_ = kWaterRipplesSlot + 1;
    Generation current_;
    std::vector<RetiredGeneration> retired_generations_;

    std::vector<MaterialRecord> records_;           // by MaterialId
    std::vector<Texture*> record_textures_;         // by MaterialId: the texture its slot came from
    std::vector<std::array<Texture*, rt::Material::kMaskPasses>> record_mask_textures_; // ... its mask passes'
    std::vector<std::array<Texture*, rt::Material::kLayerPasses>> record_layer_textures_; // (round BIAS) its layers'
    std::vector<uint32_t> dirty_;                   // rows changed since the last make_visible
    std::vector<uint8_t> dirty_mark_;               // by row
    std::unordered_map<Texture*, uint32_t> slots_;  // the textures with a slot
    std::vector<Texture*> slot_textures_;           // by slot (null: free or white)
    std::vector<std::vector<rt::MaterialId>> slot_users_; // by slot: the materials set with it (some since changed)
    std::vector<uint32_t> free_slots_;
    std::vector<RetiredSlot> retired_slots_;
    uint32_t next_slot_ = kWaterRipplesSlot + 1;
    VkImageView water_ripples_ = VK_NULL_HANDLE; // (round MIST) kWaterRipplesSlot's image (null: white)
    bool water_ripples_shown_ = false;           // ... written into the current set
    std::vector<uint32_t> slots_to_write_;          // slots whose descriptor changed since the last make_visible
    bool full_reported_ = false;
    uint64_t changes_ = 0; // (round OM)
    uint64_t slot_changes_ = 0; // (round PERSIST)
};

} // namespace render::vulkan
