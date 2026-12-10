// NOT ORIGINAL - (round GLAZING) the level's openings for light: painted windows' glass and light-only seals
// (rt_openings.h).
#include "render_pc/rt_openings.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/light_file.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/surface_material.h"
#include "engine/gfx/texel_decode.h"
#include "platform/run_log.h"
#include "render_pc/bitmap_texture.h"
#include "render_pc/rt_light_world.h"
#include "render_pc/rt_record.h"

namespace render::rt_openings {

namespace {

// A glazed texture: made once for a texture and a glass (its glazing's text), shared by the materials drawn with it.
struct GlazedTexture {
    GpuTexture* texture = nullptr;
    std::unique_ptr<TextureImage> image; // (what the materials' first pass points at while glazed)
    uint32_t users = 0;
};
using TextureKey = std::pair<const GpuTexture*, std::string>;

// A glazed material: its own first texture and alpha reference (put back), the glazed texture it draws with.
struct Glazed {
    TextureImage* own_texture = nullptr;
    uint8_t own_alpha_ref = 0;
    TextureKey key;
};

struct SealVertex {
    std::array<float, 3> position{};
    std::array<float, 3> normal{};
};

struct State {
    const rt::LightFile* file = nullptr; // (this frame's: begin_frame)
    uint64_t key = 0; // (the file's openings the verdicts below were taken for: rt_light_world.h openings_now)
    bool any = false; // (the file glazes something)
    std::unordered_map<const MaterialRef*, uint64_t> asked; // (each material's last verdict's key)
    std::unordered_map<const MaterialRef*, Glazed> glazed;
    std::map<TextureKey, GlazedTexture> textures;
    // the seals' mesh: its buffer, its id, the key it was made for, its material (black)
    GpuVertexBuffer* seal_buffer = nullptr;
    rt::MeshId seal_mesh = 0;
    uint64_t seal_key = 0;
    bool seal_tried = false;
    rt::MaterialId seal_material = 0;
};

State& state()
{
    static core::NoDestroy<State> made;
    return made.get();
}

// The glass's text: the glazing's own (its rects or key) - the same glass, the same texture.
std::string glass_text(const rt::LightGlazing& glazing)
{
    rt::LightFile one;
    rt::LightGlazing glass = glazing;
    glass.id.clear();
    glass.by_hand = false;
    glass.draft.clear();
    one.glazing.push_back(glass);
    return rt::write_light_file(one);
}

// The glazed copy of `own` (its first level decoded, its levels made - light_file.h glazed_levels), made once; null when
// it can't be (a format the processor can't read, no device texture).
GlazedTexture* glazed_texture(const TextureImage* own, const rt::LightGlazing& glazing, const TextureKey& key)
{
    State& st = state();
    const auto found = st.textures.find(key);
    if (found != st.textures.end()) {
        return &found->second;
    }
    texel::Image image;
    rt_record::decode_first_level(own->texture, &image);
    double glass_share = 0.0;
    const std::vector<rt::GlazedLevel> levels =
        image.empty() ? std::vector<rt::GlazedLevel>{}
                      : rt::glazed_levels(glazing, image.width, image.height, image.texels, &glass_share);
    if (levels.empty()) {
        get_log("glazing: %s - texture %08x can't be read: not glazed", glazing.id.c_str(), own->checksum);
        return nullptr;
    }
    GpuTexture* made = nullptr;
    const GpuTextureDesc desc{.width = levels.front().width,
                              .height = levels.front().height,
                              .levels = static_cast<uint32_t>(levels.size()),
                              .usage = 0,
                              .format = gpu_value::kFormatA8R8G8B8,
                              .pool = gpu_value::kPoolManaged};
    if (gpu().create_texture(desc, &made) != gpu_value::kResultOk || made == nullptr) {
        get_log("glazing: %s - its texture couldn't be made: not glazed", glazing.id.c_str());
        return nullptr;
    }
    for (std::size_t level = 0; level < levels.size(); ++level) {
        const rt::GlazedLevel& texels = core::at(levels, level);
        GpuLockedRect locked;
        if (gpu().lock_texture(made, static_cast<uint32_t>(level), &locked, nullptr, 0) != gpu_value::kResultOk ||
            locked.bits == nullptr || locked.pitch <= 0) {
            gpu().release_texture(made);
            get_log("glazing: %s - its texture couldn't be written: not glazed", glazing.id.c_str());
            return nullptr;
        }
        auto* const bytes = static_cast<uint8_t*>(locked.bits);
        std::vector<uint8_t> row(static_cast<std::size_t>(texels.width) * 4U);
        for (uint32_t y = 0; y < texels.height; ++y) {
            for (uint32_t x = 0; x < texels.width; ++x) {
                const std::array<uint8_t, 4>& t = core::at(texels.texels, (static_cast<std::size_t>(y) * texels.width) + x);
                // (A8R8G8B8 in memory: B, G, R, A)
                core::at(row, (x * 4U) + 0U) = t[2];
                core::at(row, (x * 4U) + 1U) = t[1];
                core::at(row, (x * 4U) + 2U) = t[0];
                core::at(row, (x * 4U) + 3U) = t[3];
            }
            std::memcpy(bytes + (static_cast<std::size_t>(y) * static_cast<uint32_t>(locked.pitch)), row.data(), row.size());
        }
        gpu().unlock_texture(made, static_cast<uint32_t>(level));
    }
    GlazedTexture entry;
    entry.texture = made;
    entry.image = std::make_unique<TextureImage>(*own);
    entry.image->texture = made;
    entry.image->levels = static_cast<uint8_t>(levels.size());
    entry.image->width = static_cast<uint16_t>(levels.front().width);
    entry.image->height = static_cast<uint16_t>(levels.front().height);
    get_log("glazing: %s - texture %08x %ux%u glazed: %.1f %% of its texels glass, %zu levels", glazing.id.c_str(),
            own->checksum, levels.front().width, levels.front().height, glass_share * 100.0, levels.size());
    return &st.textures.emplace(key, std::move(entry)).first->second;
}

// A glazed texture's user gone: released with its last.
void drop_user(const TextureKey& key)
{
    State& st = state();
    const auto found = st.textures.find(key);
    if (found == st.textures.end()) {
        return;
    }
    if (found->second.users > 1U) {
        --found->second.users;
        return;
    }
    if (found->second.texture != nullptr) {
        gpu().release_texture(found->second.texture);
    }
    st.textures.erase(found);
}

// `material` drawn with its own texture again.
void put_back(MaterialRef* material, const Glazed& glazed)
{
    core::at(material->textures(), 0) = glazed.own_texture;
    material->set_alpha_ref(glazed.own_alpha_ref);
}

} // namespace

void begin_frame()
{
    State& st = state();
    const rt_light_world::OpeningsNow now = rt_light_world::openings_now();
    st.file = now.file;
    if (now.key != st.key) {
        st.key = now.key;
        st.any = now.file != nullptr && !now.file->glazing.empty();
        st.asked.clear();
    }
}

void glaze(MaterialRef* material)
{
    State& st = state();
    if (material == nullptr || (!st.any && st.glazed.empty())) {
        return;
    }
    uint64_t& asked = st.asked[material];
    if (asked == st.key && st.key != 0U) {
        return;
    }
    asked = st.key;
    const auto was = st.glazed.find(material);
    const TextureImage* own = was != st.glazed.end() ? was->second.own_texture : core::at(material->textures(), 0);
    const rt::LightGlazing* glazing =
        st.file != nullptr && own != nullptr ? rt::glazing_of(*st.file, material->checksum(), own->checksum) : nullptr;
    const TextureKey key = glazing != nullptr && own->texture != nullptr ? TextureKey{own->texture, glass_text(*glazing)}
                                                                        : TextureKey{};
    if (was != st.glazed.end()) {
        if (glazing != nullptr && was->second.key == key) {
            return; // (glazed as the file still says)
        }
        put_back(material, was->second);
        drop_user(was->second.key);
        st.glazed.erase(was);
    }
    if (glazing == nullptr || own->texture == nullptr) {
        return;
    }
    GlazedTexture* made = glazed_texture(own, *glazing, key);
    if (made == nullptr) {
        return;
    }
    ++made->users;
    st.glazed.emplace(material, Glazed{.own_texture = core::at(material->textures(), 0),
                                       .own_alpha_ref = material->alpha_ref(),
                                       .key = key});
    core::at(material->textures(), 0) = made->image.get();
    material->set_alpha_ref(std::max(material->alpha_ref(), kGlazedAlphaRef));
    get_log("glazing: %s - material %08x drawn with its glass open (alpha reference %u)", glazing->id.c_str(),
            material->checksum(), unsigned{material->alpha_ref()});
}

void material_released(const MaterialRef* material)
{
    State& st = state();
    st.asked.erase(material);
    const auto found = st.glazed.find(material);
    if (found == st.glazed.end()) {
        return;
    }
    const TextureKey key = found->second.key;
    st.glazed.erase(found);
    drop_user(key);
}

void record_seals(rt::RayTracing& rt)
{
    State& st = state();
    const bool any = st.file != nullptr && !st.file->seals.empty();
    if (st.seal_key != st.key || (!any && st.seal_mesh != 0)) {
        forget_meshes(rt);
        st.seal_key = st.key;
    }
    if (!any) {
        return;
    }
    if (st.seal_mesh == 0 && !st.seal_tried) {
        st.seal_tried = true;
        std::vector<SealVertex> vertices;
        for (const rt::LightSeal& seal : st.file->seals) {
            for (const rt::LightTriangle& t : rt::seal_triangles(seal)) {
                const std::array<float, 3> e1{t[1][0] - t[0][0], t[1][1] - t[0][1], t[1][2] - t[0][2]};
                const std::array<float, 3> e2{t[2][0] - t[0][0], t[2][1] - t[0][1], t[2][2] - t[0][2]};
                std::array<float, 3> n{(e1[1] * e2[2]) - (e1[2] * e2[1]), (e1[2] * e2[0]) - (e1[0] * e2[2]),
                                       (e1[0] * e2[1]) - (e1[1] * e2[0])};
                const float length = std::sqrt((n[0] * n[0]) + (n[1] * n[1]) + (n[2] * n[2]));
                if (!(length > 0.0F)) {
                    continue;
                }
                for (float& c : n) {
                    c /= length;
                }
                for (const std::array<float, 3>& corner : t) {
                    vertices.push_back({.position = corner, .normal = n});
                }
            }
        }
        const auto bytes = static_cast<uint32_t>(vertices.size() * sizeof(SealVertex));
        void* data = nullptr;
        if (bytes == 0U ||
            gpu().create_vertex_buffer(bytes, gpu_value::kUsageWriteOnly, 0, gpu_value::kPoolDefault, &st.seal_buffer) !=
                gpu_value::kResultOk ||
            st.seal_buffer == nullptr) {
            st.seal_buffer = nullptr;
            get_log("seals: the level's seals couldn't be made - not in the rays");
            return;
        }
        if (gpu().lock_vertex_buffer(st.seal_buffer, 0, 0, &data, 0) != gpu_value::kResultOk || data == nullptr) {
            gpu().release_vertex_buffer(st.seal_buffer);
            st.seal_buffer = nullptr;
            get_log("seals: the level's seals couldn't be written - not in the rays");
            return;
        }
        std::memcpy(data, vertices.data(), bytes);
        gpu().unlock_vertex_buffer(st.seal_buffer);
        st.seal_mesh = rt::next_mesh_id();
        rt.add_mesh(st.seal_mesh, {.vertices = st.seal_buffer,
                                   .vertex_offset = 0,
                                   .vertex_stride = sizeof(SealVertex),
                                   .vertex_count = static_cast<uint32_t>(vertices.size()),
                                   .position_offset = 0,
                                   .vertex_buffer_bytes = bytes,
                                   .normal_offset = offsetof(SealVertex, normal),
                                   .normal_format = rt::kNormalFloat3});
        if (st.seal_material == 0) {
            // (black: a seal stands for a wall that takes the light - no colour sent on; the table keeps it over resets)
            rt::Material black;
            black.colour = {0.0F, 0.0F, 0.0F, 1.0F};
            st.seal_material = rt::next_material_id();
            rt.set_material(st.seal_material, black);
        }
        get_log("seals: %zu seals of the level's light file in the light rays: %zu triangles", st.file->seals.size(),
                vertices.size() / 3U);
    }
    if (st.seal_mesh == 0) {
        return;
    }
    rt::frame_record().instances.push_back(
        {.mesh = st.seal_mesh,
         .material = st.seal_material,
         .flags = rt::kWorld | rt::kOpaque | rt::kCastsShadow | rt::kLightOnly,
         .object_to_world = {{{1.0F, 0.0F, 0.0F, 0.0F}, {0.0F, 1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 1.0F, 0.0F}}}});
}

void forget_meshes(rt::RayTracing& rt)
{
    State& st = state();
    if (st.seal_mesh != 0) {
        rt.remove_mesh(st.seal_mesh);
        st.seal_mesh = 0;
    }
    if (st.seal_buffer != nullptr) {
        gpu().release_vertex_buffer(st.seal_buffer);
        st.seal_buffer = nullptr;
    }
    st.seal_tried = false;
}

} // namespace render::rt_openings
