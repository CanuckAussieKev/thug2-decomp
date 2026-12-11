#include "render_pc/rt_world_paint.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <map>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "engine/file/data_overlay.h"
#include "engine/file/file_load.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/mesh_formats.h"
#include "engine/gfx/mesh_records.h"
#include "engine/gfx/rt_lights.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/rt_world_paint.h"
#include "engine/gfx/surface_material.h"
#include "engine/gfx/texel_decode.h"
#include "engine/gfx/texture_sets.h"
#include "formats/byte_stream.h"
#include "formats/texture_format.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"
#include "render_pc/bitmap_texture.h"
#include "render_pc/rt_light_world.h"
#include "render_pc/rt_record.h"
#include "render_pc/sub_mesh.h"
#include "render_pc/water_materials.h"

// NOT ORIGINAL - (round WORLDPAINT) the level's world paint: rt_world_paint.h.
namespace render::rt_world_paint {

namespace {

struct ReadLevelMesh {
    const MeshRef* mesh = nullptr;
    uint32_t sector = 0;
    uint32_t texture = 0; // (its first texture's checksum, for the log)
    rt_light_world::ReadMesh read;
};

constexpr uint32_t kLargestDictionary = 512U * 1024U * 1024U;

// (round WORLDPAINT2) The game's own textures' colours of their own where a texture set serves their dictionary, by
// checksum (note_dictionary).
std::unordered_map<uint32_t, float>& originals()
{
    static std::unordered_map<uint32_t, float> kOriginals;
    return kOriginals;
}

// A dictionary texture's first level's format as the loader makes it (pc_texture.cpp pixel_layout): DXT1 / DXT5 by its
// compression, else A1R5G5B5 / A8R8G8B8 by its depth; 0 (not read) for a palette's - the loader draws those blank.
uint32_t stored_format(const texture_format::TextureHeader& header)
{
    constexpr uint32_t kCompressionDxt5 = 5;
    constexpr uint32_t kDepth16 = 16;
    constexpr uint32_t kDepth32 = 32;
    if (header.palette_size != 0U) {
        return 0;
    }
    if (header.compression == 1 || header.compression == 2) {
        return gpu_value::kFormatDxt1;
    }
    if (header.compression == kCompressionDxt5) {
        return gpu_value::kFormatDxt5;
    }
    if (header.compression != 0U) {
        return 0;
    }
    return header.depth == kDepth16 ? gpu_value::kFormatA1R5G5B5 : header.depth == kDepth32 ? gpu_value::kFormatA8R8G8B8 : 0U;
}

float chroma_of(const texel::Image& image)
{
    std::vector<std::array<uint8_t, 3>> texels;
    texels.reserve(image.texels.size());
    for (const auto& t : image.texels) {
        texels.push_back({t[0], t[1], t[2]});
    }
    return rt::paint_texture_chroma(texels);
}

// A first texture's colour of its own (rt::paint_texture_chroma) - the game's own texture's (originals) or, where its
// dictionary is the game's own, the one drawn - read once a texture; false: unreadable.
bool texture_chroma(const MaterialRef* material, std::unordered_map<const void*, std::pair<bool, float>>* cache,
                    float* out, uint32_t* checksum)
{
    const TextureImage* texture = core::at(material->textures(), 0);
    if (texture == nullptr || texture->texture == nullptr) {
        *out = 0.0F; // (untextured: white)
        *checksum = 0;
        return true;
    }
    *checksum = texture->checksum;
    if (const auto original = originals().find(texture->checksum); original != originals().end()) {
        *out = original->second;
        return true;
    }
    const auto [at, made] = cache->try_emplace(texture->texture, false, 0.0F);
    if (made) {
        texel::Image image;
        rt_record::decode_first_level(texture->texture, &image);
        if (!image.empty()) {
            at->second = {true, chroma_of(image)};
        }
    }
    *out = at->second.second;
    return at->second.first;
}

} // namespace

bool on()
{
    static const bool kOn = build_info::fetch_flag("debug", "world_paint", true);
    return kOn;
}

void note_dictionary(const char* name)
{
    std::array<char, file::kOverlayPathSize> relative{};
    frontend::data_overlay::overlay_name(name, relative);
    std::string set_file;
    if (!on() || !texture_sets::file_for(relative.data(), &set_file)) {
        return; // (the game's own dictionary: its texels are drawn - texture_chroma reads them)
    }
    std::vector<uint8_t> bytes;
    {
        const texture_sets::OriginalFiles from_the_game;
        file::Hdl handle = file::unseal(name, "rb");
        if (handle == nullptr) {
            get_log("rt: world paint - %s: the game's own dictionary isn't there - the set's textures judged", name);
            return;
        }
        const uint32_t size = file::get_file_size(handle);
        if (size > 0 && size <= kLargestDictionary) {
            bytes.resize(size);
            if (file::get_take_in(bytes.data(), static_cast<int>(size), 1, handle) != static_cast<int>(size)) {
                bytes.clear();
            }
        }
        file::shut(handle);
    }
    util::ByteReader reader(std::span<const uint8_t>(bytes.data(), bytes.size()));
    texture_format::DictionaryHeader dictionary;
    if (!texture_format::read_dictionary_header(reader, &dictionary)) {
        return;
    }
    std::size_t read = 0;
    for (int32_t i = 0; i < dictionary.count; ++i) {
        texture_format::TextureHeader header;
        if (!texture_format::read_texture_header(reader, &header) || !reader.skip(header.palette_size)) {
            break;
        }
        bool whole = true;
        for (uint32_t level = 0; level < header.levels && whole; ++level) {
            const uint8_t* data = nullptr;
            uint32_t level_bytes = 0;
            whole = texture_format::read_level(reader, &data, &level_bytes);
            const uint32_t format = stored_format(header);
            if (!whole || level != 0 || format == 0 || !texel::decodable(format)) {
                continue;
            }
            constexpr uint32_t kBlockSide = 4;
            const bool block = format == gpu_value::kFormatDxt1 || format == gpu_value::kFormatDxt5;
            const uint32_t rows = block ? (header.height + kBlockSide - 1) / kBlockSide : header.height;
            const uint32_t pitch = rows > 0 ? level_bytes / rows : 0U;
            texel::Image image;
            if (pitch > 0 && texel::decode(format, header.width, header.height,
                                           std::span<const uint8_t>(data, level_bytes), pitch, &image)) {
                originals().insert_or_assign(header.checksum, chroma_of(image));
                ++read;
            }
        }
        if (!whole) {
            break;
        }
    }
    get_log("rt: world paint - %s served by the %s set: %zu of the game's own textures' colours read", name,
            texture_sets::active().c_str(), read);
}

bool log_regions()
{
    static const bool kOn = build_info::fetch_flag("debug", "world_paint_regions", false);
    return kOn;
}

void decide(std::span<const LevelMesh> meshes, const rt::LightFile* file,
            std::unordered_map<const MeshRef*, std::vector<uint32_t>>* out)
{
    out->clear();
    if (!on()) {
        return;
    }
    std::vector<ReadLevelMesh> read;
    read.reserve(meshes.size());
    std::vector<rt::PaintMesh> inputs;
    inputs.reserve(meshes.size());
    std::unordered_map<const void*, std::pair<bool, float>> textures;
    std::size_t own_read = 0;
    for (const LevelMesh& level : meshes) {
        const MeshRef* mesh = level.mesh;
        if (mesh == nullptr || mesh->material() == nullptr || mesh->billboard() != nullptr ||
            rt_record::light_volume_mesh(mesh)) {
            continue;
        }
        rt::Geometry geometry;
        const VertexBufferData* source = nullptr;
        if (!rt_record::mesh_geometry(mesh, &geometry, &source)) {
            continue;
        }
        const rt_light_world::WorldMesh world{.mesh = mesh, .geometry = &geometry, .source = source};
        ReadLevelMesh one{.mesh = mesh, .sector = level.sector};
        if (!rt_light_world::read_mesh(world, &one.read)) {
            continue;
        }
        // (round WORLDPAINT3) the level's own colours, not the time of day's: the kept copy's RGBA words as D3DCOLOR
        const std::size_t own = std::min(level.own_colours.size(), one.read.colours.size());
        for (std::size_t vi = 0; vi < own; ++vi) {
            const uint32_t rgba = core::at(level.own_colours, vi);
            core::at(one.read.colours, vi) = (rgba & 0xFF00FF00U) | ((rgba & 0xFFU) << 16U) | ((rgba >> 16U) & 0xFFU);
        }
        own_read += own > 0 ? 1U : 0U;
        read.push_back(std::move(one));
    }
    for (ReadLevelMesh& one : read) {
        float chroma = 0.0F;
        const bool known = texture_chroma(one.mesh->material(), &textures, &chroma, &one.texture);
        const uint32_t blend = core::at(one.mesh->material()->blend_modes(), 0) & static_cast<uint32_t>(kBlendModeMask);
        inputs.push_back({.positions = one.read.positions,
                          .colours = one.read.colours,
                          .triangles = one.read.triangles,
                          .material = one.mesh->material()->checksum(),
                          .texture_chroma = chroma,
                          .textured_known = known,
                          .water = water_materials::is_water(one.mesh->material()),
                          .surface = rt::blend_shows_surface(blend),
                          .layer = blend == rt::kBlendShowsAlpha || blend == rt::kBlendShowsFixedAlpha});
    }
    // the light file's lamps: their listed triangles' centroids, or every vertex of the meshes of their surfaces
    std::vector<rt::PaintLamp> lamps;
    if (file != nullptr) {
        for (const rt::LightEntry& light : file->lights) {
            if (light.off) {
                continue;
            }
            rt::PaintLamp lamp{.linear = rt::light_chromaticity(light)};
            for (const rt::LightSurface& surface : light.surfaces) {
                if (!surface.triangles.empty()) {
                    lamp.points.insert(lamp.points.end(), surface.triangles.begin(), surface.triangles.end());
                    continue;
                }
                for (const ReadLevelMesh& one : read) {
                    if (!surface.object && one.sector == surface.sector && one.mesh->material()->checksum() == surface.material) {
                        lamp.points.insert(lamp.points.end(), one.read.positions.begin(), one.read.positions.end());
                    }
                }
            }
            if (!lamp.points.empty()) {
                lamps.push_back(std::move(lamp));
            }
        }
    }
    std::vector<std::vector<uint32_t>> paint;
    std::vector<rt::PaintRegion> regions;
    rt::decide_world_paint(inputs, lamps, &paint, &regions);
    // the log: each painted surface (sector, material) - its regions and colour
    struct Surface {
        std::size_t regions = 0;
        std::array<double, 3> bytes{};
        double brightness = 0.0;
        uint32_t texture = 0;
    };
    std::map<std::pair<uint32_t, uint32_t>, Surface> surfaces;
    std::size_t painted_regions = 0;
    std::size_t lamp_lit = 0;
    std::size_t in_water = 0;
    std::size_t shades = 0;
    for (const rt::PaintRegion& region : regions) {
        lamp_lit += region.lamp_lit ? 1U : 0U;
        in_water += region.in_water ? 1U : 0U;
        shades += region.shade ? 1U : 0U;
        if (log_regions()) {
            // (round WORLDPAINT2) every region looked at, its measures and verdict - tools/game/world_paint_check.ts;
            // (round WORLDPAINT3) a layer's surface beneath and shade, the paint's brightness over its surroundings
            const ReadLevelMesh& one = core::at(read, region.mesh);
            const rt::PaintMesh& input = core::at(inputs, region.mesh);
            get_log("rt: world paint region - sector %08x material %08x texture %08x texC %.3f verts %zu colour %.0f,%.0f,%.0f "
                    "sat %.3f spread %.3f share %.3f lamp %d water %d paint %d aim %.2f,%.2f,%.2f normal %.3f,%.3f,%.3f "
                    "radius %.2f least %.0f,%.0f,%.0f most %.0f,%.0f,%.0f layer %d beneath %.0f,%.0f,%.0f on %.2f "
                    "over %.3f,%.3f,%.3f shade %d bright %.3f around %.4f",
                    one.sector, one.mesh->material()->checksum(), one.texture,
                    static_cast<double>(core::at(inputs, region.mesh).texture_chroma), region.vertices.size(),
                    static_cast<double>(region.mean_bytes[0]), static_cast<double>(region.mean_bytes[1]),
                    static_cast<double>(region.mean_bytes[2]), static_cast<double>(region.saturation),
                    static_cast<double>(region.spread), static_cast<double>(region.share), region.lamp_lit ? 1 : 0,
                    region.in_water ? 1 : 0, region.paint ? 1 : 0, static_cast<double>(region.aim[0]),
                    static_cast<double>(region.aim[1]), static_cast<double>(region.aim[2]),
                    static_cast<double>(region.aim_normal[0]), static_cast<double>(region.aim_normal[1]),
                    static_cast<double>(region.aim_normal[2]), static_cast<double>(region.aim_radius),
                    static_cast<double>(region.least[0]), static_cast<double>(region.least[1]),
                    static_cast<double>(region.least[2]), static_cast<double>(region.most[0]),
                    static_cast<double>(region.most[1]), static_cast<double>(region.most[2]), input.layer ? 1 : 0,
                    static_cast<double>(region.beneath_bytes[0]), static_cast<double>(region.beneath_bytes[1]),
                    static_cast<double>(region.beneath_bytes[2]), static_cast<double>(region.beneath_share),
                    static_cast<double>(region.over_beneath[0]), static_cast<double>(region.over_beneath[1]),
                    static_cast<double>(region.over_beneath[2]), region.shade ? 1 : 0,
                    static_cast<double>(region.brightness), static_cast<double>(region.surroundings_luma));
        }
        if (!region.paint) {
            continue;
        }
        ++painted_regions;
        const ReadLevelMesh& one = core::at(read, region.mesh);
        Surface& s = surfaces[{one.sector, one.mesh->material()->checksum()}];
        ++s.regions;
        s.texture = one.texture;
        for (std::size_t k = 0; k < 3; ++k) {
            s.bytes[k] += region.mean_bytes[k];
        }
        s.brightness += region.brightness;
    }
    for (std::size_t mi = 0; mi < paint.size(); ++mi) {
        if (!core::at(paint, mi).empty()) {
            out->emplace(core::at(read, mi).mesh, std::move(core::at(paint, mi)));
        }
    }
    get_log("rt: world paint - %zu world meshes (%zu with their own colours kept apart from the buffer's), %zu lamps: %zu "
            "regions even and coloured on a plain texture, %zu painted on %zu surfaces (%zu meshes), %zu a lamp's light, %zu "
            "in water, %zu a shade",
            read.size(), own_read, lamps.size(), regions.size(), painted_regions, surfaces.size(), out->size(), lamp_lit,
            in_water, shades);
    for (const auto& [key, s] : surfaces) {
        const auto n = static_cast<double>(s.regions);
        get_log("rt: world paint - sector %08x material %08x texture %08x: %zu regions, colour %.0f,%.0f,%.0f, brightness %.3f",
                key.first, key.second, s.texture, s.regions, s.bytes[0] / n, s.bytes[1] / n, s.bytes[2] / n,
                s.brightness / n);
    }
}

} // namespace render::rt_world_paint
