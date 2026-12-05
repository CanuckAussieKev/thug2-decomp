// NOT ORIGINAL - the level's lights in the world the game draws: see rt_light_world.h.
#include "render_pc/rt_light_world.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "engine/file/disk_files.h"
#include "engine/gfx/day_clock.h"
#include "engine/gfx/engine_geom.h"
#include "engine/gfx/engine_parts.h"
#include "engine/gfx/engine_scene.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/light_file.h"
#include "engine/gfx/light_store.h"
#include "engine/gfx/mesh_records.h"
#include "engine/gfx/rt_cel.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/rt_lights.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/rt_sun.h"
#include "engine/gfx/sector.h"
#include "engine/gfx/surface_material.h"
#include "render_pc/bitmap_texture.h"
#include "engine/gfx/tod_manager.h"
#include "engine/lists/key_map.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"
#include "render_pc/geom.h"
#include "render_pc/rt_record.h"
#include "render_pc/sub_mesh.h"
#include "render_pc/vertex_buffers.h"

namespace render::rt_light_world {

namespace {

constexpr int kMaxSceneNodes = 256; // a scene list longer than this is taken as broken
constexpr uint32_t kNoLight = 0xFFFFFFFFU;
constexpr float kPiF = 3.14159265F;
constexpr double kSquareUnitsPerSquareMetre = 39.37 * 39.37;
constexpr uint64_t kFnvBasis = 14695981039346656037ULL;
constexpr uint64_t kFnvPrime = 1099511628211ULL;
constexpr float kLampSteps = 32.0F; // (a switch's amount in steps: a photocell's small moves write nothing)
constexpr uint64_t kLightsReportUpdates = 120; // (the report logged once it held this many updates)

template <typename T> uint64_t fnv_value(uint64_t hash, const T& value)
{
    std::array<uint8_t, sizeof(T)> bytes{};
    std::memcpy(bytes.data(), &value, sizeof(T));
    for (const uint8_t b : bytes) {
        hash = (hash ^ b) * kFnvPrime;
    }
    return hash;
}

enum class Status : uint8_t {
    kOff,     // ray tracing records nothing
    kWaiting, // for a still world
    kLit,
};

// A light of the level's light file as the light store shows it, and what of it the world matched.
struct FileLight {
    std::array<float, 3> radiance{}; // (in the global unit: light_file.h light_radiance over drawn_m2)
    std::array<float, 3> chroma{};   // (its colour, luma 1: light_file.h light_chromaticity)
    bool texels = false;
    uint32_t game_light = 0;
    float switch_sky = 0.0F;
    float on = 0.0F; // how much it is on now (steps of kLampSteps)
    // per surface of it: whether a mesh of its key was met, and per listed triangle whether it was found
    std::vector<uint8_t> surface_met;
    std::vector<std::vector<uint8_t>> triangle_found;
    // (summed over the entries each update - sum_lights) its matched triangles (world units^2, area-weighted centre) -
    // its emitter record's place and size - and (round PHOTOMETRY) the area it is drawn over (m^2: its luminance's,
    // light_file.h light_radiance)
    double area = 0.0;
    std::array<double, 3> centre_sum{};
    double drawn_m2 = 0.0;
};

// The level's light file (engine/gfx/light_file.h), read when the level arrives and on `lights reload`.
struct LevelLights {
    uint32_t level = 0;
    bool read = false;
    bool found = false;
    std::string why;
    std::string path;
    rt::LightFile file;
    rt::LightCardLists cards; // (its cards' lists, quick to ask: light_card_hidden)
    std::vector<FileLight> lights;
    // each surface by its key (object or sector, material): (light, surface)
    std::unordered_map<uint64_t, std::vector<std::pair<uint32_t, uint32_t>>> by_key;
    uint64_t generation = 0; // a new number at each reading (Entry::file_for)
    uint64_t reloads_seen = 0;
    // (the report) its text, the updates since it last changed, whether it was logged
    std::string report;
    uint64_t report_since = 0;
    bool report_logged = false;
    bool report_due = true;
    std::size_t faces_differ = 0; // lights whose faces aren't their material's (round LD3 makes them their own)
};

// A vertex the file makes emit: its light.
struct Emitting {
    uint32_t vertex = 0;
    uint32_t light = 0;
};

// (round PHOTOMETRY) What an entry gives one light of the file: its matched triangles' area (world units^2) and their
// area-weighted centre, and the area the light is drawn over in it (m^2): each triangle with a corner of the light, its
// area x the share of its corners that are the light's (the store interpolates a vertex's emission over its triangles)
// x the faces it emits from (two-sided: both - vulkan_rt_scene.cpp emitter_sides) x its emission map's mean over it in
// the light's colour (rt_record::emission_texels: the pattern's share - lamp texels, or the texture's colour).
struct EntryLight {
    uint32_t light = 0;
    double area = 0.0;
    std::array<double, 3> centre_sum{};
    double drawn_m2 = 0.0;
};

struct Entry {
    const MeshRef* mesh = nullptr;
    const void* object = nullptr; // (round P10) an object's mesh and where it stood when it was read
    std::array<float, 16> to_world{};
    ReadMesh read;
    bool baked_shadow = false; // the bake's shadow drawn as geometry: hidden
    int lamp_texels = -1; // (round FG) its texture's lamp-texel code (rt_record::lamp_texel_code_of; -1: not read yet)
    // (round SUBPIX) its emission map (rt_record::emission_map_texture - its texture under its code), made when the file
    // first makes it emit (null: it emits nothing), and the code it was made under
    GpuTexture* emission_map = nullptr;
    int emission_code = -1;
    std::vector<Emitting> emitting; // its vertices the light file makes emit
    std::vector<EntryLight> lit;    // (round PHOTOMETRY) what it gives each light of the file
    uint64_t file_for = 0;          // the file's reading they were matched for (LevelLights::generation; 0: not matched)
    uint64_t written = 0;           // the switches its store was written for (0: not written)
    uint64_t listed = 0;            // the update that last put it in the order
    GpuVertexBuffer* stream = nullptr; // its light store (light_store.h kStoreWords a vertex)
};

struct State {
    std::unordered_map<const VertexBufferData*, Entry> entries;
    std::unordered_map<const MeshRef*, const VertexBufferData*> buffer_of;
    uint64_t hidden_generation = 1; // (moved on whenever what ray_hidden reads may have changed)
    std::vector<const VertexBufferData*> order;
    uint64_t listing = 0;
    uint32_t level = 0;
    Status status = Status::kOff;
    LevelLights lights;
    // the level's sectors' meshes (sector_in), and the listing they were looked up for
    std::unordered_map<const MeshRef*, uint32_t> sectors;
    uint64_t sectors_listing = 0;
    uint32_t sectors_level = 0;
    uint64_t fits = 0; // (the level's suns published - rt_scene.h BakedSun::scene)
    uint64_t switches = 0; // the lights' switches now (a hash; written stores carry it)
    bool emission_changed = false;
    rt::CelWorld published; // (the lit world's light last published)
    std::unordered_map<const MeshRef*, const char*> refused; // (the census: why a world mesh has no store)
};

State& state()
{
    static core::NoDestroy<State> made;
    return made.get();
}

uint32_t main_scene()
{
    const memory::ListNode* node = engine_parts().scene_list().next();
    for (int guard = 0; node != nullptr && !node->is_head() && guard < kMaxSceneNodes; ++guard) {
        const auto* scene = static_cast<const WorldScene*>(node->data());
        if (scene != nullptr && !scene->is_sky()) {
            return scene->checksum();
        }
        node = node->next();
    }
    return 0;
}

// --- the level's light file ------------------------------------------------------------------------------------------

// A surface's key: an object's or a sector's mesh of a material.
uint64_t surface_key(bool object, uint32_t sector, uint32_t material)
{
    uint64_t hash = fnv_value(kFnvBasis, static_cast<uint8_t>(object ? 1 : 0));
    hash = fnv_value(hash, object ? 0U : sector);
    return fnv_value(hash, material);
}

// The level's light file, read the first time it is asked for after the level arrives or a reload is asked for.
LevelLights& level_lights(uint32_t level)
{
    State& st = state();
    LevelLights& lights = st.lights;
    const uint64_t reloads = rt::light_file_reloads();
    if (lights.read && lights.level == level && lights.reloads_seen == reloads) {
        return lights;
    }
    const bool again = lights.read && lights.level == level;
    const uint64_t generation = lights.generation + 1;
    lights = LevelLights{};
    lights.level = level;
    lights.read = true;
    lights.reloads_seen = reloads;
    lights.generation = generation;
    ++st.hidden_generation; // (ray_hidden's verdicts kept by the callers: taken again with the file's cards)
    if (level == 0) {
        return lights;
    }
    lights.path = text::format("%s%s\\%s", build_info::executable_directory(), rt::kLightFileFolder,
                               rt::light_file_name(level).c_str());
    std::string text;
    if (!fs::read_text(lights.path, &text)) {
        lights.why = "none";
    } else if (!rt::read_light_file(text, &lights.file, &lights.why)) {
        lights.why = "unreadable: " + lights.why;
    } else if (lights.file.scene != level) {
        lights.why = "made for another scene";
    } else {
        lights.found = true;
    }
    if (!lights.found) {
        get_log("lights: level %08x - no light file (%s: %s) - no lamps: the sun, the moon and the sky light it (draft "
                "its file: tools/game/lights_draft.ts)",
                level, lights.path.c_str(), lights.why.c_str());
        rt::set_light_file_report(text::format("lights: level %08x - no light file (%s) - no lamps", level, lights.why.c_str()));
        return lights;
    }
    lights.cards = rt::light_card_lists(lights.file);
    lights.lights.resize(lights.file.lights.size());
    for (std::size_t li = 0; li < lights.file.lights.size(); ++li) {
        const rt::LightEntry& entry = core::at(lights.file.lights, li);
        FileLight& light = core::at(lights.lights, li);
        light.chroma = rt::light_chromaticity(entry);
        light.texels = entry.pattern == rt::LightPattern::kTexels;
        light.game_light = rt::light_game_light(entry.on);
        light.switch_sky = rt::light_switch_sky(entry.on);
        light.surface_met.assign(entry.surfaces.size(), 0);
        light.triangle_found.resize(entry.surfaces.size());
        for (std::size_t si = 0; si < entry.surfaces.size(); ++si) {
            const rt::LightSurface& surface = core::at(entry.surfaces, si);
            core::at(light.triangle_found, si).assign(surface.triangles.size(), 0);
            lights.by_key[surface_key(surface.object, surface.sector, surface.material)].emplace_back(
                static_cast<uint32_t>(li), static_cast<uint32_t>(si));
        }
    }
    get_log("lights: level %08x - %s %s: %zu lights, %zu cards hidden by it, %zu shown%s", level,
            again ? "read again" : "its light file", lights.path.c_str(), lights.file.lights.size(), lights.file.hide.size(),
            lights.file.show.size(), lights.file.sun_given ? ", its own sun" : ", no sun of its own");
    return lights;
}

// The world's sectors' meshes (the level's scenes' sector tables) - sector_in's.
void look_up_sectors(State& st)
{
    st.sectors.clear();
    st.sectors_listing = st.listing;
    st.sectors_level = st.level;
    const memory::ListNode* node = engine_parts().scene_list().next();
    constexpr uint32_t kMostTableBits = 20;
    for (int guard = 0; node != nullptr && !node->is_head() && guard < kMaxSceneNodes; ++guard) {
        const auto* scene = static_cast<const WorldScene*>(node->data());
        node = node->next();
        if (scene == nullptr || scene->is_sky()) {
            continue;
        }
        const lists::KeyMap* table = scene->sectors();
        if (table == nullptr || std::cmp_greater(table->bits(), kMostTableBits) || table->buckets() == nullptr) {
            continue;
        }
        const std::span<const lists::KeyMap::Item> buckets(table->buckets(), std::size_t{1} << table->bits());
        for (const lists::KeyMap::Item& bucket : buckets) {
            for (const lists::KeyMap::Item* item = &bucket; item != nullptr; item = item->next) {
                const auto* sector = static_cast<const WorldCell*>(item->value);
                if (sector == nullptr || !is_pc_geom(sector->geom_handle())) {
                    continue;
                }
                const auto* geom = static_cast<const PcGeom*>(static_cast<const Geom*>(sector->geom_handle()));
                if (geom->meshes() == nullptr) {
                    continue;
                }
                for (const MeshRef* mesh : geom->mesh_run()) {
                    st.sectors.emplace(mesh, sector->checksum());
                }
            }
        }
    }
}

uint32_t sector_in(State& st, const MeshRef* mesh)
{
    if (st.sectors_level != st.level || st.sectors.empty()) {
        look_up_sectors(st);
    }
    auto found = st.sectors.find(mesh);
    if (found == st.sectors.end() && st.sectors_listing != st.listing) {
        look_up_sectors(st); // (a mesh a script made since: its sector looked for again, once a listing)
        found = st.sectors.find(mesh);
    }
    return found != st.sectors.end() ? found->second : 0U;
}

std::array<float, 3> centroid_of(const ReadMesh& mesh, const std::array<uint32_t, 3>& t)
{
    std::array<float, 3> c{};
    for (const uint32_t v : t) {
        for (std::size_t k = 0; k < 3; ++k) {
            core::at(c, k) += core::at(core::at(mesh.positions, v), k) / 3.0F;
        }
    }
    return c;
}

bool usable_triangle(const ReadMesh& mesh, const std::array<uint32_t, 3>& t)
{
    const std::size_t count = mesh.positions.size();
    return t[0] < count && t[1] < count && t[2] < count && t[0] != t[1] && t[1] != t[2] && t[0] != t[2];
}

// (round PHOTOMETRY) An entry's share of each light it emits for (EntryLight's): its triangles with a corner of a light,
// their emission map's mean read once (rt_record::emission_texels - `id` the mesh's, 0: none to read, white).
void measure_entry(const LevelLights& lights, Entry& entry, rt::MeshId id, std::span<const uint8_t> taken)
{
    const ReadMesh& mesh = entry.read;
    std::vector<uint32_t> light_of(mesh.positions.size(), kNoLight);
    for (const Emitting& emitting : entry.emitting) {
        if (core::at(entry.read.animated, emitting.vertex) == 0) { // (an animated vertex keeps the game's colour)
            core::at(light_of, emitting.vertex) = emitting.light;
        }
    }
    const auto light_at = [&](uint32_t v) { return v < light_of.size() ? core::at(light_of, v) : kNoLight; };
    std::vector<rt_record::EmissionTexelQuery> queries;
    std::vector<std::size_t> which;
    for (std::size_t ti = 0; ti < mesh.triangles.size(); ++ti) {
        const std::array<uint32_t, 3>& t = core::at(mesh.triangles, ti);
        if (std::ranges::none_of(t, [&](uint32_t v) { return light_at(v) != kNoLight; })) {
            continue;
        }
        const bool texels = std::ranges::any_of(t, [&](uint32_t v) {
            return light_at(v) != kNoLight && core::at(lights.lights, light_at(v)).texels;
        });
        queries.push_back({.mesh = id, .corner = t, .lamp_texels = texels});
        which.push_back(ti);
    }
    const std::vector<std::array<float, 3>> means = rt_record::emission_texels(queries);
    const double sides = mesh.two_sided ? 2.0 : 1.0;
    const auto share_of = [&entry](uint32_t li) -> EntryLight& {
        for (EntryLight& lit : entry.lit) {
            if (lit.light == li) {
                return lit;
            }
        }
        return entry.lit.emplace_back(EntryLight{.light = li});
    };
    for (std::size_t q = 0; q < which.size(); ++q) {
        const std::size_t ti = core::at(which, q);
        const std::array<uint32_t, 3>& t = core::at(mesh.triangles, ti);
        const rt::Vec3 n = rt::cross(rt::minus(core::at(mesh.positions, t[1]), core::at(mesh.positions, t[0])),
                                     rt::minus(core::at(mesh.positions, t[2]), core::at(mesh.positions, t[0])));
        const double area = 0.5 * std::sqrt(static_cast<double>(rt::dot(n, n)));
        const std::array<float, 3> map = q < means.size() ? core::at(means, q) : std::array<float, 3>{1.0F, 1.0F, 1.0F};
        for (const uint32_t v : t) {
            const uint32_t li = light_at(v);
            if (li == kNoLight) {
                continue;
            }
            const std::array<float, 3>& c = core::at(lights.lights, li).chroma;
            const double pattern = (0.2126 * static_cast<double>(c[0] * map[0])) +
                                   (0.7152 * static_cast<double>(c[1] * map[1])) +
                                   (0.0722 * static_cast<double>(c[2] * map[2]));
            share_of(li).drawn_m2 += area / kSquareUnitsPerSquareMetre * sides * pattern / 3.0;
        }
        // (the light's matched triangles - every corner its own - for its emitter record)
        if (ti < taken.size() && core::at(taken, ti) != 0) {
            EntryLight& lit = share_of(light_at(t[0]));
            lit.area += area;
            const std::array<float, 3> centre = centroid_of(mesh, t);
            for (std::size_t k = 0; k < 3; ++k) {
                core::at(lit.centre_sum, k) += area * static_cast<double>(core::at(centre, k));
            }
        }
    }
}

// An entry's vertices the light file makes emit: the triangles of each surface of its key (every one of its material,
// or those its centroids name), their corners that light's; then its share of each light (measure_entry).
void match_entry(State& st, LevelLights& lights, Entry& entry, rt::MeshId id)
{
    entry.file_for = lights.generation;
    entry.written = 0;
    lights.report_due = true;
    entry.emitting.clear();
    entry.lit.clear();
    if (!lights.found || entry.mesh == nullptr || entry.read.positions.empty()) {
        return;
    }
    const MaterialRef* material = entry.mesh->material();
    if (material == nullptr) {
        return;
    }
    const bool object = entry.object != nullptr;
    const uint32_t sector = object ? 0U : sector_in(st, entry.mesh);
    const auto found = lights.by_key.find(surface_key(object, sector, material->checksum()));
    if (found == lights.by_key.end()) {
        return;
    }
    const TextureImage* texture = core::at(material->textures(), 0);
    const uint32_t texture_checksum = texture != nullptr ? texture->checksum : 0U;
    const ReadMesh& mesh = entry.read;
    std::vector<std::size_t> usable;
    std::vector<std::array<float, 3>> centroids;
    for (std::size_t ti = 0; ti < mesh.triangles.size(); ++ti) {
        if (usable_triangle(mesh, core::at(mesh.triangles, ti))) {
            usable.push_back(ti);
            centroids.push_back(centroid_of(mesh, core::at(mesh.triangles, ti)));
        }
    }
    std::vector<uint32_t> light_of(mesh.positions.size(), kNoLight);
    std::vector<uint8_t> taken(mesh.triangles.size(), 0);
    const auto take = [&](uint32_t li, std::size_t ui) {
        const std::array<uint32_t, 3>& t = core::at(mesh.triangles, core::at(usable, ui));
        for (const uint32_t v : t) {
            core::at(light_of, v) = li;
        }
        core::at(taken, core::at(usable, ui)) = 1;
    };
    for (const auto& [li, si] : found->second) {
        const rt::LightEntry& light_entry = core::at(lights.file.lights, li);
        const rt::LightSurface& surface = core::at(light_entry.surfaces, si);
        if (surface.texture != 0U && surface.texture != texture_checksum) {
            continue;
        }
        FileLight& light = core::at(lights.lights, li);
        if (core::at(light.surface_met, si) == 0 && rt::light_faces_differ(light_entry, mesh.two_sided)) {
            ++lights.faces_differ;
        }
        core::at(light.surface_met, si) = 1;
        if (surface.triangles.empty()) {
            for (std::size_t ui = 0; ui < usable.size(); ++ui) {
                take(li, ui);
            }
            continue;
        }
        std::vector<std::size_t> matched;
        rt::match_light_triangles(surface.triangles, centroids, &matched);
        for (std::size_t k = 0; k < matched.size(); ++k) {
            if (core::at(matched, k) != SIZE_MAX) {
                core::at(core::at(light.triangle_found, si), k) = 1;
                take(li, core::at(matched, k));
            }
        }
    }
    for (std::size_t v = 0; v < light_of.size(); ++v) {
        if (core::at(light_of, v) != kNoLight) {
            entry.emitting.push_back({.vertex = static_cast<uint32_t>(v), .light = core::at(light_of, v)});
        }
    }
    // (a triangle taken by one light and overwritten at a corner by another: its whole area no longer one light's)
    for (std::size_t ti = 0; ti < taken.size(); ++ti) {
        const std::array<uint32_t, 3>& t = core::at(mesh.triangles, ti);
        if (core::at(taken, ti) != 0 && !(core::at(light_of, t[0]) == core::at(light_of, t[1]) &&
                                          core::at(light_of, t[1]) == core::at(light_of, t[2]))) {
            core::at(taken, ti) = 0;
        }
    }
    if (!entry.emitting.empty() && !entry.baked_shadow) {
        measure_entry(lights, entry, id, taken);
    }
}

// (round PHOTOMETRY) Each light's matched area, centre and drawn area summed over the entries now, and its radiance: its
// flux over pi x the area it is drawn over (light_file.h light_radiance) - the world sends the file's flux_lm. The hash
// of the radiances (the stores are written again when one changes - a mesh that came or went).
uint64_t sum_lights(State& st, LevelLights& lights)
{
    for (FileLight& light : lights.lights) {
        light.area = 0.0;
        light.centre_sum = {};
        light.drawn_m2 = 0.0;
    }
    for (const auto& [buffer, entry] : st.entries) {
        if (entry.file_for != lights.generation) {
            continue;
        }
        for (const EntryLight& lit : entry.lit) {
            if (lit.light >= lights.lights.size()) {
                continue;
            }
            FileLight& light = core::at(lights.lights, lit.light);
            light.area += lit.area;
            light.drawn_m2 += lit.drawn_m2;
            for (std::size_t k = 0; k < 3; ++k) {
                core::at(light.centre_sum, k) += core::at(lit.centre_sum, k);
            }
        }
    }
    const float unit_luminance = static_cast<float>(rt::unit_illuminance()) / kPiF;
    uint64_t hash = kFnvBasis;
    for (std::size_t li = 0; li < lights.lights.size(); ++li) {
        FileLight& light = core::at(lights.lights, li);
        light.radiance = rt::light_radiance(core::at(lights.file.lights, li), light.drawn_m2, unit_luminance);
        hash = fnv_value(hash, light.radiance);
    }
    return hash;
}

// The report: how many of the file's lights matched the world wholly, the stale ones named (the first few). Logged once
// it holds kLightsReportUpdates updates.
void report_lights(LevelLights& lights)
{
    if (!lights.found) {
        return;
    }
    if (lights.report_due) {
        lights.report_due = false;
        std::size_t whole = 0;
        std::size_t stale = 0;
        std::string named;
        for (std::size_t li = 0; li < lights.lights.size(); ++li) {
            const FileLight& light = core::at(lights.lights, li);
            std::size_t listed = 0;
            std::size_t found = 0;
            std::size_t surfaces_met = 0;
            for (std::size_t si = 0; si < light.surface_met.size(); ++si) {
                surfaces_met += core::at(light.surface_met, si);
                listed += core::at(light.triangle_found, si).size();
                for (const uint8_t f : core::at(light.triangle_found, si)) {
                    found += f;
                }
            }
            if (surfaces_met == light.surface_met.size() && found == listed) {
                ++whole;
                continue;
            }
            ++stale;
            if (stale <= 8) {
                named += text::format(" %s (%zu of %zu surfaces, %zu of %zu triangles)",
                                      core::at(lights.file.lights, li).id.c_str(), surfaces_met, light.surface_met.size(),
                                      found, listed);
            }
        }
        std::string text = text::format("lights: level %08x - %zu of %zu lights match the level", lights.level, whole,
                                        lights.lights.size());
        if (stale > 0) {
            text += text::format("; %zu no longer match (stale - open the editor):%s%s", stale, named.c_str(),
                                 stale > 8 ? " ..." : "");
        }
        if (lights.faces_differ > 0) {
            text += text::format("; %zu emit from their material's faces, not the file's (round LD3)", lights.faces_differ);
        }
        if (text != lights.report) {
            lights.report = text;
            lights.report_since = 0;
            lights.report_logged = false;
            rt::set_light_file_report(text);
        }
    }
    if (!lights.report_logged && ++lights.report_since >= kLightsReportUpdates) {
        lights.report_logged = true;
        get_log("%s", lights.report.c_str());
    }
}

// Each light on by its own switch now (rt_lights.h lamp_switch: the open sky now - the clock's or the level's own
// time's - against its switch, or the game's light node), in steps; the switches' hash.
uint64_t switch_lights(LevelLights& lights)
{
    uint64_t hash = fnv_value(kFnvBasis, lights.generation);
    if (!lights.found) {
        return hash == 0 ? 1 : hash;
    }
    const rt::DayLight day = rt::day_light();
    const std::shared_ptr<const rt::LevelEmitters> level = rt::level_emitters();
    const float sky_now = rt::lamp_sky_now(day, level.get());
    const float open = rt::open_sky_lamps(day, level.get());
    for (FileLight& light : lights.lights) {
        light.on = std::round(rt::lamp_switch(light.game_light, light.switch_sky, sky_now, open) * kLampSteps) / kLampSteps;
        hash = fnv_value(hash, light.on);
    }
    return hash == 0 ? 1 : hash;
}

// --- the meshes ------------------------------------------------------------------------------------------------------

// The buffer a world mesh's geometry was drawn from (its buffers take turns), or null.
VertexBuffer* drawn_buffer(const WorldMesh& world)
{
    const MeshRef* mesh = world.mesh;
    VertexBuffer* buffer = mesh->vertex_store(mesh->current_vertex_buffer_);
    if (mesh->vertex_buffer_count() > 1) {
        for (uint32_t iv = 0; iv < mesh->vertex_buffer_count(); ++iv) {
            if (mesh->vertex_store(iv) == world.source) {
                buffer = mesh->vertex_store(iv);
            }
        }
    }
    return buffer;
}

// The entry's store given to the ray tracing - or taken back (null): the light list and the ray-traced passes read its
// emission and flags through the geometry table (rt_scene.h set_light_stream)
void publish_stream(Entry& entry, GpuVertexBuffer* stream, rt::MeshId id)
{
    if (rt::RayTracing* tracer = rt::ray_tracing(); tracer != nullptr && id != 0) {
        tracer->set_light_stream(id, stream);
        tracer->set_emission_map(id, stream != nullptr ? entry.emission_map : nullptr);
    }
}

struct Ids {
    std::unordered_map<const VertexBufferData*, rt::MeshId> of; // (the RayTracing's: the hits are looked up by them)
};
Ids& ids()
{
    static core::NoDestroy<Ids> made;
    return made.get();
}

void release_stream(const VertexBufferData* buffer, Entry& entry)
{
    const auto id = ids().of.find(buffer);
    publish_stream(entry, nullptr, id != ids().of.end() ? id->second : 0);
    if (entry.stream != nullptr) {
        gpu().release_vertex_buffer(entry.stream);
        entry.stream = nullptr;
    }
    entry.written = 0;
}

void forget_entry(const VertexBufferData* buffer, Entry& entry)
{
    release_stream(buffer, entry);
    rt_record::release_emission_map(entry.emission_map);
    entry.emission_map = nullptr;
}

void restore_all()
{
    State& st = state();
    bool any = false;
    for (auto& [buffer, entry] : st.entries) {
        any = any || entry.stream != nullptr;
        release_stream(buffer, entry);
    }
    if (any || rt::cel_world().relit) {
        rt::set_cel_world({});
        st.published = {};
    }
    if (any) {
        rt::note_store_emission_written(); // (the stores gone - their emission with them)
    }
}

// The world's meshes listed (entries made for those not known yet) in the order the world gives them.
void list_world(std::span<const WorldMesh> world)
{
    State& st = state();
    st.order.clear();
    ++st.listing;
    for (const WorldMesh& mesh : world) {
        if (mesh.mesh == nullptr || mesh.geometry == nullptr || mesh.source == nullptr) {
            continue;
        }
        if (mesh.object != nullptr) {
            // (round P10) an object that stands elsewhere now: the entry made where it stood let go of
            if (const auto kept = st.entries.find(mesh.source);
                kept != st.entries.end() && (kept->second.object != mesh.object || kept->second.to_world != mesh.to_world)) {
                forget_entry(mesh.source, kept->second);
                std::erase(st.order, mesh.source);
                st.entries.erase(kept);
                ++st.hidden_generation;
            }
        }
        if (!st.entries.contains(mesh.source)) {
            Entry entry;
            if (!read_mesh(mesh, &entry.read)) {
                st.refused.insert_or_assign(mesh.mesh, refusal(mesh));
                continue;
            }
            st.refused.erase(mesh.mesh);
            entry.mesh = mesh.mesh;
            entry.baked_shadow = rt::baked_shadow_mesh(mesh.blended, mesh.surface, entry.read.colours);
            entry.read.colours = {}; // (read only for that)
            if (mesh.object != nullptr) {
                place_object(mesh.to_world, &entry.read);
                entry.object = mesh.object;
                entry.to_world = mesh.to_world;
            }
            st.buffer_of.insert_or_assign(mesh.mesh, mesh.source);
            st.entries.emplace(mesh.source, std::move(entry));
            ++st.hidden_generation;
        }
        ids().of.insert_or_assign(mesh.source, mesh.id);
        Entry& entry = st.entries.at(mesh.source);
        if (entry.listed != st.listing) {
            entry.listed = st.listing;
            st.order.push_back(mesh.source);
        }
    }
}

// A new level: what the level before left forgotten.
void level_changed(uint32_t level)
{
    State& st = state();
    if (level == st.level) {
        return;
    }
    rt::set_sun_relight({});
    restore_all();
    st.level = level;
    st.refused.clear();
    for (auto& [buffer, entry] : st.entries) {
        entry.file_for = 0;
    }
}

// An entry's store written: each vertex's flags (has a store, or hidden; its texture's lamp-texel code) and its
// emission (its light's radiance x how much it is on - none where no light makes it emit). False: it couldn't be.
bool write_store(const VertexBufferData* buffer, Entry& entry, const LevelLights& lights)
{
    const auto count = static_cast<uint32_t>(entry.read.positions.size());
    if (count == 0) {
        return false;
    }
    const auto drawn_in_texture = [&](uint32_t light) {
        return light < lights.lights.size() && core::at(lights.lights, light).texels;
    };
    // (round FG - one lamp-texel test) a mesh with a light drawn in its texture: its texture's code on every vertex but a
    // whole-surface light's own - the draws interpolate the code across a triangle
    const bool textured =
        std::ranges::any_of(entry.emitting, [&](const Emitting& emitting) { return drawn_in_texture(emitting.light); });
    if (textured && entry.lamp_texels < 0) {
        entry.lamp_texels = rt_record::lamp_texel_code_of(entry.mesh);
    }
    const auto code = static_cast<uint32_t>(textured ? entry.lamp_texels : 0);
    // (round SUBPIX - one emission map a mesh) the map its store's emission is drawn through, under the mesh's code
    if (entry.emission_map != nullptr && entry.emission_code >= 0 && std::cmp_not_equal(entry.emission_code, code) &&
        !entry.emitting.empty()) {
        rt_record::release_emission_map(entry.emission_map);
        entry.emission_map = nullptr;
    }
    if (entry.emission_map == nullptr && !entry.emitting.empty()) {
        entry.emission_map = rt_record::emission_map_texture(entry.mesh, code);
        entry.emission_code = static_cast<int>(code);
    }
    if (entry.stream == nullptr && gpu().create_vertex_buffer(count * rt::kStoreBytes, gpu_value::kUsageWriteOnly, 0,
                                                              gpu_value::kPoolDefault, &entry.stream) < 0) {
        entry.stream = nullptr;
        return false;
    }
    void* locked = nullptr;
    if (gpu().lock_vertex_buffer(entry.stream, 0, 0, &locked, 0) < 0 || locked == nullptr) {
        return false;
    }
    std::vector<rt::StoreWords> words(count, rt::kStoreNone);
    for (std::size_t vi = 0; vi < count; ++vi) {
        core::at(words, vi) = entry.baked_shadow                   ? rt::kStoreHidden
                              : core::at(entry.read.animated, vi) != 0 ? rt::kStoreNone
                                                                     : rt::store_words(code, {});
    }
    for (const Emitting& emitting : entry.emitting) {
        if (emitting.vertex >= count || entry.baked_shadow || core::at(entry.read.animated, emitting.vertex) != 0) {
            continue;
        }
        const FileLight& light = core::at(lights.lights, emitting.light);
        core::at(words, emitting.vertex) =
            rt::store_words(light.texels ? code : 0U, rt::scaled(light.radiance, light.on));
    }
    std::memcpy(locked, words.data(), std::size_t{count} * rt::kStoreBytes);
    gpu().unlock_vertex_buffer(entry.stream);
    const auto id = ids().of.find(buffer);
    publish_stream(entry, entry.stream, id != ids().of.end() ? id->second : 0);
    return true;
}

// (round PHOTOMETRY) Each light's photometry logged once its report is (the level steady): its flux, the area it is drawn
// over (sum_lights) against the file's emitting_m2, the luminance that gives - a light whose drawn area isn't its file's
// emitting_m2 shows another luminance than the file states, its flux the file's.
void log_photometry(const LevelLights& lights)
{
    double flux = 0.0;
    std::size_t differ = 0;
    for (std::size_t li = 0; li < lights.lights.size(); ++li) {
        const rt::LightEntry& entry = core::at(lights.file.lights, li);
        const FileLight& light = core::at(lights.lights, li);
        const double ratio = entry.emitting_m2 > 0.0F ? light.drawn_m2 / static_cast<double>(entry.emitting_m2) : 0.0;
        const bool off = entry.luminance_nits <= 0.0F && std::abs(std::log2(std::max(ratio, 1e-9))) > 0.05;
        differ += off ? 1 : 0;
        flux += entry.luminance_nits > 0.0F ? static_cast<double>(entry.luminance_nits) * kPiF * light.drawn_m2
                                            : static_cast<double>(entry.flux_lm);
        get_log("lights: photometry %s: %.0f lm drawn over %.3g m^2 (the file's emitting_m2 %.3g: x %.3g) - %.0f cd/m^2%s",
                entry.id.c_str(),
                entry.luminance_nits > 0.0F ? static_cast<double>(entry.luminance_nits) * kPiF * light.drawn_m2
                                            : static_cast<double>(entry.flux_lm),
                light.drawn_m2, static_cast<double>(entry.emitting_m2), ratio,
                static_cast<double>(rt::light_luminance(entry, light.drawn_m2)),
                entry.luminance_nits > 0.0F ? " (luminance_nits given)" : "");
    }
    get_log("lights: photometry - %zu lights, %.0f lm when all on; %zu drawn over another area than their emitting_m2 "
            "(their luminance the flux's over the drawn area)",
            lights.lights.size(), flux, differ);
}

// The lit world's light published (rt_cel.h CelWorld - what the draws' sun and the light list read): the lighting state's
// sun and sky in the global unit (physical - the frame's pre-exposure divided out): the clock's, else the level's own
// time's (rt_daylight.h fit_native_day from the level's own sun).
void publish_world_light()
{
    State& st = state();
    rt::DayLight day = rt::day_light();
    float exposure = day.pre_exposure > 0.0F ? day.pre_exposure : 1.0F;
    if (!day.on) {
        day = level_own_day(rt::baked_sun());
        exposure = 1.0F;
    }
    const rt::CelWorld world{.relit = true,
                             .sun = rt::scaled(day.sun_light, 1.0F / exposure),
                             .toward = {std::get<0>(day.light), std::get<1>(day.light), std::get<2>(day.light)},
                             .sky = rt::scaled(day.sky_light, 1.0F / exposure)};
    if (!st.published.relit || st.published.sun != world.sun || st.published.toward != world.toward ||
        st.published.sky != world.sky) {
        st.published = world;
        rt::set_cel_world(world);
    }
}

} // namespace

// (round P10) A mesh read in its object's space put where the object stands: its positions through the transform
// (Direct3D's rows: p' = (x, y, z, 1) x M), its normals through the inverse transpose (renormalised); a mirroring
// transform (negative determinant) winds its triangles the other way, so they are turned back round.
bool place_object(const std::array<float, 16>& m, ReadMesh* mesh)
{
    const auto at = [&m](std::size_t row, std::size_t column) { return core::at(m, (row * 4) + column); };
    for (std::array<float, 3>& p : mesh->positions) {
        const std::array<float, 3> was = p;
        for (std::size_t c = 0; c < 3; ++c) {
            core::at(p, c) = (was[0] * at(0, c)) + (was[1] * at(1, c)) + (was[2] * at(2, c)) + at(3, c);
        }
    }
    std::array<std::array<float, 3>, 3> cofactor{};
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) {
            const std::size_t r1 = (r + 1) % 3;
            const std::size_t r2 = (r + 2) % 3;
            const std::size_t c1 = (c + 1) % 3;
            const std::size_t c2 = (c + 2) % 3;
            core::at(core::at(cofactor, r), c) = (at(r1, c1) * at(r2, c2)) - (at(r1, c2) * at(r2, c1));
        }
    }
    const float determinant = (at(0, 0) * cofactor[0][0]) + (at(0, 1) * cofactor[0][1]) + (at(0, 2) * cofactor[0][2]);
    for (std::array<float, 3>& n : mesh->normals) {
        const std::array<float, 3> was = n;
        std::array<float, 3> turned{};
        for (std::size_t c = 0; c < 3; ++c) {
            core::at(turned, c) = (was[0] * core::at(core::at(cofactor, 0), c)) + (was[1] * core::at(core::at(cofactor, 1), c)) +
                                  (was[2] * core::at(core::at(cofactor, 2), c));
        }
        const float length = std::sqrt(rt::dot(turned, turned));
        n = length > 0.0F ? rt::scaled(turned, (determinant < 0.0F ? -1.0F : 1.0F) / length) : was;
    }
    if (determinant < 0.0F) {
        for (std::array<uint32_t, 3>& triangle : mesh->triangles) {
            std::swap(std::get<0>(triangle), std::get<1>(triangle));
        }
    }
    return determinant < 0.0F;
}

rt::DayLight level_own_day(const rt::BakedSun& sun)
{
    rt::TodState state = rt::TodState::kAfternoon;
    if (const gfx::CtodManager* manager = gfx::tod_manager(); manager != nullptr) {
        const uint32_t own = manager->current_state();
        state = own == gfx::kMorning ? rt::TodState::kMorning
                : own == gfx::kEvening ? rt::TodState::kEvening
                : own == gfx::kNight   ? rt::TodState::kNight
                                       : rt::TodState::kAfternoon;
    }
    const rt::NativeDay native =
        rt::fit_native_day({.sun = sun.toward, .have_sun = sun.found, .from_bake = sun.found, .state = state});
    return rt::day_light_at(native, native.hours);
}

const char* refusal(const WorldMesh& world)
{
    const rt::Geometry& geometry = *world.geometry;
    const VertexBuffer* buffer = drawn_buffer(world);
    if (geometry.dynamic) {
        return "dynamic (rewritten by the processor)";
    }
    if (buffer == nullptr || buffer != world.source || buffer->data() == nullptr) {
        return "no copy of its vertices";
    }
    if (geometry.cpu_indices == nullptr) {
        return "no copy of its indices";
    }
    if (geometry.vertex_stride == 0 || geometry.colour_format != rt::kColourA8R8G8B8 ||
        geometry.colour_offset + sizeof(uint32_t) > geometry.vertex_stride) {
        return "no vertex colours";
    }
    return nullptr;
}

bool read_mesh(const WorldMesh& world, ReadMesh* out)
{
    if (refusal(world) != nullptr) {
        return false;
    }
    const rt::Geometry& geometry = *world.geometry;
    const MeshRef* mesh = world.mesh;
    const VertexBuffer* buffer = drawn_buffer(world);
    const uint32_t stride = geometry.vertex_stride;
    const uint32_t count = std::min(geometry.vertex_count, buffer->size() / stride);
    const std::span<const uint8_t> bytes(buffer->data(), std::size_t{count} * stride);
    ReadMesh read;
    read.two_sided = mesh->material() != nullptr && mesh->material()->two_sided() != 0U; // (round EMIT)
    read.positions.resize(count);
    read.colours.resize(count);
    read.animated.assign(count, 0);
    // (the normals and the colours where the geometry has them - the vertex format's places, rt_vertex_attributes.h)
    const bool normals = geometry.normal_format == rt::kNormalFloat3 && geometry.normal_offset + sizeof(rt::Vec3) <= stride;
    if (normals) {
        read.normals.resize(count);
    }
    const uint8_t* animation = mesh->per_vertex_bytes();
    const std::span<const uint8_t> per_vertex =
        animation != nullptr ? std::span<const uint8_t>(animation, count) : std::span<const uint8_t>();
    for (uint32_t vi = 0; vi < count; ++vi) {
        const std::span<const uint8_t> vertex = bytes.subspan(std::size_t{vi} * stride, stride);
        std::memcpy(&core::at(read.positions, vi), vertex.subspan(geometry.position_offset, sizeof(rt::Vec3)).data(),
                    sizeof(rt::Vec3));
        std::memcpy(&core::at(read.colours, vi), vertex.subspan(geometry.colour_offset, sizeof(uint32_t)).data(),
                    sizeof(uint32_t));
        if (normals) {
            std::memcpy(&core::at(read.normals, vi), vertex.subspan(geometry.normal_offset, sizeof(rt::Vec3)).data(),
                        sizeof(rt::Vec3));
        }
        if (!per_vertex.empty() && core::at(per_vertex, vi) != 0) {
            core::at(read.animated, vi) = 1;
        }
    }
    // the triangles as the RayTracing numbers them (a strip's odd ones turned back round)
    const std::size_t index_bytes = geometry.indices_32bit ? sizeof(uint32_t) : sizeof(uint16_t);
    const std::span<const uint8_t> indices(static_cast<const uint8_t*>(geometry.cpu_indices),
                                           (std::size_t{geometry.index_offset} + geometry.index_count) * index_bytes);
    const auto index = [&](uint32_t at) {
        const std::size_t byte = (std::size_t{geometry.index_offset} + at) * index_bytes;
        if (index_bytes == sizeof(uint32_t)) {
            uint32_t value = 0;
            std::memcpy(&value, indices.subspan(byte, sizeof(value)).data(), sizeof(value));
            return value;
        }
        uint16_t value = 0;
        std::memcpy(&value, indices.subspan(byte, sizeof(value)).data(), sizeof(value));
        return static_cast<uint32_t>(value);
    };
    uint32_t triangles = geometry.index_count / 3;
    if (geometry.strip) {
        triangles = geometry.index_count >= 3 ? geometry.index_count - 2 : 0U;
    }
    read.triangles.reserve(triangles);
    for (uint32_t tt = 0; tt < triangles; ++tt) {
        const uint32_t first = geometry.strip ? tt : tt * 3;
        std::array<uint32_t, 3> corners{index(first), index(first + 1), index(first + 2)};
        if (geometry.strip && (tt % 2) == 1) {
            std::swap(std::get<0>(corners), std::get<1>(corners));
        }
        read.triangles.push_back(corners);
    }
    *out = std::move(read);
    return true;
}

rt::BakedSun new_world(std::span<const WorldMesh> world)
{
    State& st = state();
    const uint32_t level = main_scene();
    level_changed(level);
    if (level == 0) {
        return {};
    }
    list_world(world);
    // (the world's surfaces matched with the file at once: the level's lamps - file_emitters - are taken this frame)
    LevelLights& lights = level_lights(level);
    for (const VertexBufferData* buffer : st.order) {
        Entry& entry = st.entries.at(buffer);
        if (entry.file_for != lights.generation) {
            const auto id = ids().of.find(buffer);
            match_entry(st, lights, entry, id != ids().of.end() ? id->second : 0);
        }
    }
    (void)sum_lights(st, lights); // (the lights' areas and radiance for file_emitters)
    rt::BakedSun sun;
    if (lights.found && lights.file.sun_given) {
        sun.found = true;
        sun.toward = {lights.file.sun_toward[0], lights.file.sun_toward[1], lights.file.sun_toward[2]};
    }
    sun.scene = ++st.fits;
    constexpr double kDegrees = 180.0 / 3.14159265358979323846;
    get_log("rt: the level's own sun (its light file): %s toward %.3f %.3f %.3f (heading %.0f, elevation %.0f)",
            sun.found ? "found" : "none of its own", static_cast<double>(rt::x_of(sun.toward)),
            static_cast<double>(rt::y_of(sun.toward)), static_cast<double>(rt::z_of(sun.toward)),
            std::atan2(static_cast<double>(rt::x_of(sun.toward)), static_cast<double>(rt::z_of(sun.toward))) * kDegrees,
            std::asin(std::clamp(static_cast<double>(rt::y_of(sun.toward)), -1.0, 1.0)) * kDegrees);
    return sun;
}

void update(std::span<const WorldMesh> world, bool stable)
{
    State& st = state();
    const uint32_t level = main_scene();
    level_changed(level);
    if (st.status == Status::kOff) {
        st.status = Status::kWaiting;
        ++st.hidden_generation;
    }
    if (!stable || world.empty() || level == 0) {
        return;
    }
    list_world(world);
    if (st.order.empty()) {
        return;
    }
    if (st.status != Status::kLit) {
        st.status = Status::kLit;
        ++st.hidden_generation;
        get_log("lights: level %08x lit by its light file and the sun, moon and sky (%zu world meshes with a store)",
                st.level, st.order.size());
    }
    rt::set_sun_relight({.relights = true});
    publish_world_light();
    LevelLights& lights = level_lights(st.level);
    for (const VertexBufferData* buffer : st.order) {
        Entry& entry = st.entries.at(buffer);
        if (entry.file_for != lights.generation) {
            const auto id = ids().of.find(buffer);
            match_entry(st, lights, entry, id != ids().of.end() ? id->second : 0);
        }
    }
    // (round PHOTOMETRY) the lights' radiance from the areas they are drawn over now - the stores written again when it
    // changes, as when a switch moves
    const uint64_t mixed = fnv_value(switch_lights(lights), sum_lights(st, lights));
    const uint64_t switches = mixed == 0 ? 1 : mixed;
    st.switches = switches;
    for (const VertexBufferData* buffer : st.order) {
        Entry& entry = st.entries.at(buffer);
        // (a store without emission holds the same words whatever the switches: written once)
        const uint64_t wanted = entry.emitting.empty() ? 1U : switches;
        if (entry.written == wanted) {
            continue;
        }
        if (write_store(buffer, entry, lights)) {
            st.emission_changed = st.emission_changed || !entry.emitting.empty() || entry.written != 0;
            entry.written = wanted;
        }
    }
    if (st.emission_changed) {
        st.emission_changed = false;
        rt::note_store_emission_written(); // (round PX: the emitters' scan reads it)
    }
    const bool logged = lights.report_logged;
    report_lights(lights);
    if (!logged && lights.report_logged) {
        log_photometry(lights);
    }
    rt::note_sun_used(rt::SunUser::kRelit, true, st.published.toward);
}

void mesh_released(const MeshRef* mesh)
{
    State& st = state();
    st.refused.erase(mesh);
    const auto found = st.buffer_of.find(mesh);
    if (found == st.buffer_of.end()) {
        return;
    }
    const VertexBufferData* buffer = found->second;
    st.buffer_of.erase(found);
    ++st.hidden_generation;
    const auto entry = st.entries.find(buffer);
    if (entry != st.entries.end() && entry->second.mesh == mesh) {
        forget_entry(buffer, entry->second);
        st.entries.erase(entry);
        std::erase(st.order, buffer);
        ids().of.erase(buffer);
    }
}

void buffer_released(const VertexBufferData* buffer)
{
    State& st = state();
    const auto entry = st.entries.find(buffer);
    if (entry == st.entries.end()) {
        return;
    }
    forget_entry(buffer, entry->second);
    std::erase_if(st.buffer_of, [buffer](const auto& kept) { return kept.second == buffer; });
    st.entries.erase(entry);
    ++st.hidden_generation;
    std::erase(st.order, buffer);
    ids().of.erase(buffer);
}

uint32_t level_scene() { return main_scene(); }

void file_emitters(std::vector<rt::Emitter>* out, std::vector<uint8_t>* surfaced)
{
    out->clear();
    surfaced->clear();
    const State& st = state();
    if (st.level == 0) {
        return;
    }
    // the file's lights, each its own surface (sampled as emitting triangles - none is an analytic light): the record the
    // lamps pass and the rain's drops read - at its matched triangles' centre, a disc of their area sending its flux
    LevelLights& lights = level_lights(st.level);
    const double unit_lux = rt::unit_illuminance();
    for (std::size_t li = 0; li < lights.lights.size(); ++li) {
        const FileLight& light = core::at(lights.lights, li);
        const rt::LightEntry& entry = core::at(lights.file.lights, li);
        const float brightest = std::max({light.radiance[0], light.radiance[1], light.radiance[2]});
        if (!(brightest > 0.0F) || !(light.area > 0.0)) {
            continue; // (dark, or its surface not met yet)
        }
        std::array<float, 3> position{};
        for (std::size_t k = 0; k < 3; ++k) {
            core::at(position, k) = static_cast<float>(core::at(light.centre_sum, k) / light.area);
        }
        const float core_radius = std::max(static_cast<float>(std::sqrt(light.area / kPiF)), rt::kEmitterMinCore);
        const double area_m2 = light.area / kSquareUnitsPerSquareMetre;
        const double flux = entry.luminance_nits > 0.0F ? static_cast<double>(entry.luminance_nits) * kPiF * area_m2
                                                        : static_cast<double>(entry.flux_lm);
        const float intensity = rt::light_point_intensity(flux, core_radius, unit_lux); // (per unit of luma)
        const std::array<float, 3> hue = rt::light_chromaticity(entry);
        const float hue_brightest = std::max({hue[0], hue[1], hue[2]});
        if (!(intensity > 0.0F) || !(hue_brightest > 0.0F)) {
            continue;
        }
        surfaced->push_back(1);
        out->push_back({.position = position,
                        .size = std::max(core_radius, rt::kEmitterMinSize),
                        .colour = {hue[0] / hue_brightest, hue[1] / hue_brightest, hue[2] / hue_brightest},
                        .intensity = intensity * hue_brightest,
                        .reach = 0.0F, // (rt_record: rt::lamp_reach from its light)
                        .material = 0,
                        .kind = light.texels ? rt::EmitterKind::kTextured : rt::EmitterKind::kSelfLit,
                        .core = core_radius,
                        .shape = rt::EmitterShape::kPoint,
                        .switch_sky = light.switch_sky,
                        .game_light = light.game_light});
    }
}

bool light_file_found()
{
    const State& st = state();
    return st.level != 0 && level_lights(st.level).found;
}

GpuVertexBuffer* light_store(const VertexBufferData* buffer)
{
    const State& st = state();
    const auto found = st.entries.find(buffer);
    return found != st.entries.end() && found->second.written != 0 ? found->second.stream : nullptr;
}

GpuTexture* emission_map(const VertexBufferData* buffer)
{
    const State& st = state();
    const auto found = st.entries.find(buffer);
    return found != st.entries.end() && found->second.written != 0 ? found->second.emission_map : nullptr;
}

bool light_card_hidden(const MeshRef* mesh)
{
    State& st = state();
    const LevelLights& lights = st.lights;
    if (st.status != Status::kLit || mesh == nullptr || !lights.found || lights.level != st.level ||
        rt::light_card_lists_empty(lights.cards)) {
        return false;
    }
    const MaterialRef* material = mesh->material();
    if (material == nullptr) {
        return false;
    }
    const uint32_t checksum = material->checksum();
    const uint32_t sector = rt::light_card_needs_sector(lights.cards, checksum) ? sector_in(st, mesh) : 0U;
    return rt::light_card_hidden_in(lights.cards, sector, checksum, false);
}

namespace {
// ray_hidden's part the stores decide: the mesh's entry the bake's shadow drawn as geometry.
bool entry_hidden(const State& st, const MeshRef* mesh)
{
    const auto buffer = st.buffer_of.find(mesh);
    if (buffer == st.buffer_of.end()) {
        return false;
    }
    const auto entry = st.entries.find(buffer->second);
    return entry != st.entries.end() && entry->second.baked_shadow;
}
} // namespace

bool ray_hidden(const MeshRef* mesh)
{
    const State& st = state();
    return st.status == Status::kLit && mesh != nullptr && (light_card_hidden(mesh) || entry_hidden(st, mesh));
}

bool ray_hidden(const MeshRef* mesh, HiddenKept* kept)
{
    const State& st = state();
    if (st.status != Status::kLit || mesh == nullptr) {
        return false;
    }
    if (kept->generation != st.hidden_generation) {
        kept->hidden = light_card_hidden(mesh) || entry_hidden(st, mesh);
        kept->generation = st.hidden_generation;
    }
    return kept->hidden;
}

bool hold_first_light(bool loading)
{
    struct Hold {
        bool armed = false;
        bool holding = false;
        std::chrono::steady_clock::time_point since{};
        uint32_t frames = 0;
    };
    static Hold hold;
    if (loading) {
        hold.armed = true;
        hold.holding = false;
        return false;
    }
    if (hold.armed) {
        hold.armed = false;
        // (only where the light can differ from the level's own at the first frame: the clock may light the level)
        hold.holding = rt::ray_tracing() != nullptr && rt::tod_may_run(rt::tod_settings());
        hold.since = std::chrono::steady_clock::now();
        hold.frames = 0;
    }
    if (!hold.holding) {
        return false;
    }
    ++hold.frames;
    const State& st = state();
    // (the stores written for the switches now: every listed entry)
    bool lit_ready = st.status == Status::kLit;
    if (lit_ready) {
        for (const VertexBufferData* buffer : st.order) {
            const Entry& entry = st.entries.at(buffer);
            lit_ready = lit_ready && entry.written == (entry.emitting.empty() ? 1U : st.switches);
        }
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - hold.since).count();
    const bool ready = lit_ready && day_clock::light_ready();
    if (ready || seconds >= kFirstLightMostSeconds) {
        hold.holding = false;
        get_log("lights: the level's first light %s after %u frames (%.0f ms) - %s", ready ? "ready" : "not ready",
                hold.frames, seconds * 1000.0, ready ? "shown" : "shown as it is");
        return false;
    }
    return true;
}

std::string describe_mesh(rt::MeshId id)
{
    const State& st = state();
    for (const auto& [buffer, entry] : st.entries) {
        const auto found = ids().of.find(buffer);
        if (found == ids().of.end() || found->second != id) {
            continue;
        }
        std::string out = text::format("light store: %s, %zu vertices (%zu animated), %zu emitting%s",
                                       entry.written == 0 ? "not written" : "written", entry.read.positions.size(),
                                       static_cast<std::size_t>(std::ranges::count(entry.read.animated, uint8_t{1})),
                                       entry.emitting.size(), entry.baked_shadow ? " - the bake's shadow: hidden" : "");
        std::map<uint32_t, std::size_t> by_light;
        for (const Emitting& emitting : entry.emitting) {
            by_light[emitting.light] += 1;
        }
        for (const auto& [light, vertices] : by_light) {
            if (light < st.lights.file.lights.size()) {
                const FileLight& file_light = core::at(st.lights.lights, light);
                out += text::format("\n    light %s: %zu vertices, on %.2f, radiance %.3g %.3g %.3g",
                                    core::at(st.lights.file.lights, light).id.c_str(), vertices,
                                    static_cast<double>(file_light.on), static_cast<double>(file_light.radiance[0]),
                                    static_cast<double>(file_light.radiance[1]), static_cast<double>(file_light.radiance[2]));
            }
        }
        return out;
    }
    return "light store: none kept for it (drawn with its own colours)";
}

std::string census_bucket(const WorldMesh& world)
{
    const State& st = state();
    if (world.geometry == nullptr || world.source == nullptr) {
        return "not traced";
    }
    if (const char* why = refusal(world); why != nullptr) {
        return std::string("no store: ") + why;
    }
    const auto found = st.entries.find(world.source);
    if (found == st.entries.end()) {
        return st.status == Status::kLit ? "no store: not met yet" : "no store: the level not lit yet";
    }
    const Entry& entry = found->second;
    if (entry.written == 0) {
        return "store: not written yet";
    }
    if (entry.baked_shadow) {
        return "store: the bake's shadow drawn as geometry - hidden";
    }
    const bool animated = std::ranges::any_of(entry.read.animated, [](uint8_t a) { return a != 0; });
    return animated ? "store (some vertices animated - those keep their colour)" : "store";
}

std::string status_text()
{
    const State& st = state();
    std::size_t vertices = 0;
    std::size_t written = 0;
    std::size_t emitting = 0;
    for (const auto& [buffer, entry] : st.entries) {
        vertices += entry.read.positions.size();
        written += entry.written != 0 ? 1 : 0;
        emitting += entry.emitting.size();
    }
    const char* status = st.status == Status::kLit ? "lit" : (st.status == Status::kWaiting ? "waiting for a still world" : "off");
    return text::format("lights: %s; level %08x, %zu meshes (%zu written), %zu vertices, %zu emitting; light file %s", status,
                        st.level, st.entries.size(), written, vertices, emitting,
                        st.lights.found ? st.lights.path.c_str() : "none");
}

} // namespace render::rt_light_world
