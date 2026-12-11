#include "render_pc/rt_world_paint.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <map>
#include <tuple>
#include <unordered_map>
#include <utility>

#include "base/core/checked_index.h"
#include "engine/gfx/mesh_records.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/rt_world_paint.h"
#include "engine/gfx/surface_material.h"
#include "engine/gfx/texel_decode.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"
#include "render_pc/bitmap_texture.h"
#include "render_pc/rt_light_world.h"
#include "render_pc/rt_record.h"
#include "render_pc/sub_mesh.h"

// NOT ORIGINAL - (round WORLDPAINT) the level's world paint: rt_world_paint.h.
namespace render::rt_world_paint {

namespace {

struct ReadLevelMesh {
    const MeshRef* mesh = nullptr;
    uint32_t sector = 0;
    uint32_t texture = 0; // (its first texture's checksum, for the log)
    rt_light_world::ReadMesh read;
};

// A first texture's colour of its own (rt::paint_texture_chroma), read once a texture; false: unreadable.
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
    const auto [at, made] = cache->try_emplace(texture->texture, false, 0.0F);
    if (made) {
        texel::Image image;
        rt_record::decode_first_level(texture->texture, &image);
        if (!image.empty()) {
            std::vector<std::array<uint8_t, 3>> texels;
            texels.reserve(image.texels.size());
            for (const auto& t : image.texels) {
                texels.push_back({t[0], t[1], t[2]});
            }
            at->second = {true, rt::paint_texture_chroma(texels)};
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

void decide(std::span<const LevelMesh> meshes, const rt::LightFile* file,
            std::unordered_map<const MeshRef*, std::vector<uint8_t>>* out)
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
        read.push_back(std::move(one));
    }
    for (ReadLevelMesh& one : read) {
        float chroma = 0.0F;
        const bool known = texture_chroma(one.mesh->material(), &textures, &chroma, &one.texture);
        inputs.push_back({.positions = one.read.positions,
                          .colours = one.read.colours,
                          .triangles = one.read.triangles,
                          .material = one.mesh->material()->checksum(),
                          .texture_chroma = chroma,
                          .textured_known = known});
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
    std::vector<std::vector<uint8_t>> paint;
    std::vector<rt::PaintRegion> regions;
    rt::decide_world_paint(inputs, lamps, &paint, &regions);
    // the log: each painted surface (sector, material) - its regions and colour - as tools/world_paint_survey.ts lists it
    struct Surface {
        std::size_t regions = 0;
        std::array<double, 3> bytes{};
        uint32_t texture = 0;
    };
    std::map<std::pair<uint32_t, uint32_t>, Surface> surfaces;
    std::size_t painted_regions = 0;
    std::size_t lamp_lit = 0;
    for (const rt::PaintRegion& region : regions) {
        lamp_lit += region.lamp_lit ? 1U : 0U;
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
    }
    for (std::size_t mi = 0; mi < paint.size(); ++mi) {
        if (!core::at(paint, mi).empty()) {
            out->emplace(core::at(read, mi).mesh, std::move(core::at(paint, mi)));
        }
    }
    get_log("rt: world paint - %zu world meshes, %zu lamps: %zu regions even and coloured on a plain texture, %zu painted "
            "on %zu surfaces (%zu meshes), %zu a lamp's light",
            read.size(), lamps.size(), regions.size(), painted_regions, surfaces.size(), out->size(), lamp_lit);
    for (const auto& [key, s] : surfaces) {
        const auto n = static_cast<double>(s.regions);
        get_log("rt: world paint - sector %08x material %08x texture %08x: %zu regions, colour %.0f,%.0f,%.0f", key.first,
                key.second, s.texture, s.regions, s.bytes[0] / n, s.bytes[1] / n, s.bytes[2] / n);
    }
}

} // namespace render::rt_world_paint
