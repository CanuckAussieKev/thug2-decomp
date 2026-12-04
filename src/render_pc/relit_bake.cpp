// NOT ORIGINAL - the relit bake: see relit_bake.h.
#include "render_pc/relit_bake.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "engine/config/settings_model.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "engine/gfx/game_hooks.h"
#include "engine/gfx/lamp_fixtures.h"
#include "engine/gfx/light_cards.h"
#include "engine/gfx/relit_data.h"
#include "engine/gfx/rt_display.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/rt_lights.h"
#include "engine/gfx/rt_relit.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/rt_sky.h"
#include "engine/gfx/rt_sun.h"
#include "engine/gfx/tod_manager.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "platform/platform_config.h"
#include "platform/process_flags.h"
#include "platform/run_log.h"
#include "platform/test_workspace.h"
#include "render_pc/rt_record.h"
#include "render_pc/snow_world.h"

namespace render::relit_bake {

namespace {

constexpr float kLumaRed = 0.299F;
constexpr float kLumaGreen = 0.587F;
constexpr float kLumaBlue = 0.114F;
constexpr std::size_t kKilobyte = 1024;
constexpr float kLeastColour = 1e-4F;
// (bake) The sun's candidates are told apart on a sample of about this many vertices (a level of up to this size is its
// own sample): enough edges that the fits' objectives are the whole level's to well within the candidates' differences.
constexpr std::size_t kCandidateVertices = 500000;

float luma(const rt::Rgbf& rgb)
{
    return (kLumaRed * std::get<0>(rgb)) + (kLumaGreen * std::get<1>(rgb)) + (kLumaBlue * std::get<2>(rgb));
}

struct State {
    uint64_t key = 0;     // the scenes' key the world has been ready for ...
    uint32_t steady = 0;  // ... this many frames in a row
    bool done = false;
    bool waiting = false;                        // the wait for the level begun ...
    std::chrono::steady_clock::time_point since; // ... then
    bool level_seen = false;                     // the level asked for running (logged once) ...
    uint32_t named_scene = 0;                    // ... and the scene its level structure names (0: none)
    // (round LAMPS) each found emitter triangle's lamp in the bake's list (rt::LevelEmitters::triangle_emitter through
    // the list's changes - rt_relit.h FixtureOwners::moved_to; kNoEmitter: none)
    std::vector<uint32_t> triangle_lamp;
};

State& state()
{
    static core::NoDestroy<State> made;
    return made.get();
}

// A found emitter triangle's lamp in the bake's list (kNoEmitter: none) - every reader of a triangle's lamp reads it here.
uint32_t triangle_lamp(std::size_t ti)
{
    const std::vector<uint32_t>& lamps = state().triangle_lamp;
    return ti < lamps.size() ? core::at(lamps, ti) : rt::kNoEmitter;
}

// The load script of the level asked for: Load_<name> (the name may have its Load_ already - as -level takes it,
// game/front_end/start_level.cpp read_in).
std::string requested_load_name()
{
    std::string name = level_name();
    constexpr std::size_t kPrefix = 5; // "load_"
    if (name.size() < kPrefix || _strnicmp(name.c_str(), "load_", kPrefix) != 0) {
        name = "Load_" + name;
    }
    return name;
}
uint32_t requested_load() { return checksums::hash_from_text(requested_load_name().c_str()); }

// The load script running now (the skate module's level: load_mainmenu in the front end), 0 without one.
uint32_t running_load()
{
    const auto level_script = render::game_hooks().level_script;
    return level_script != nullptr ? level_script() : 0;
}

std::string load_name(uint32_t load)
{
    if (load == requested_load()) {
        return requested_load_name();
    }
    const char* name = script::look_up_hash_name(load);
    return name != nullptr ? std::string(name) : text::format("%08x", load);
}

// The scene the level whose load script is `load` names: its level structure's level= (levels.qb's Level_<x>, and the
// ported levels' that make_menu_level adds the same way) - the scene its world is (rt_relit_world::level_scene). 0 when
// no level structure names one.
uint32_t named_scene(uint32_t load)
{
    static const uint32_t kLoadScript = checksums::hash_from_text("load_script");
    static const uint32_t kLevel = checksums::hash_from_text("level");
    for (script::SymbolTableEntry* entry = script::get_next_symbol(nullptr); entry != nullptr;
         entry = script::get_next_symbol(entry)) {
        script::Struct* level = entry->type() == script::QbValueKind::kStruct ? entry->value().structure() : nullptr;
        uint32_t its_load = 0;
        if (level == nullptr || !level->read_hash_value(kLoadScript, &its_load, 0) || its_load != load) {
            continue;
        }
        const char* scene = nullptr;
        if (level->fetch_text(kLevel, &scene, 0) && scene != nullptr && *scene != '\0') {
            return checksums::hash_from_text(scene);
        }
    }
    return 0;
}

// The bake given up: nothing written, the game closed with `code` (platform::kBatch...).
void give_up(State& st, int code)
{
    st.done = true;
    platform::end_batch_run(code);
}

// The level's lamps as the lamps pass shines them: the emitters found in the level (glows; self-lit and textured
// candidates - lamps only where the bake shows their light) and the point lights on now.
std::vector<rt::RelitLamp> level_lamps()
{
    std::vector<rt::RelitLamp> lamps;
    if (const std::shared_ptr<const rt::LevelEmitters> found = rt::level_emitters(); found != nullptr) {
        for (const rt::Emitter& emitter : found->emitters) {
            lamps.push_back({.position = emitter.position,
                             .size = emitter.size,
                             .light = rt::scaled(emitter.colour, emitter.intensity),
                             .core = emitter.core,
                             .reach = emitter.reach,
                             .shape = emitter.shape,
                             .axis = emitter.axis,
                             .half_length = emitter.half_length,
                             .kind = emitter.kind,
                             .other_state = emitter.other_state});
        }
    }
    // (round SL - the game's own lights, as RTX Remix takes a game's) every light the level's nodes define, on or off now:
    // one off at the bake's time (a night state's street lamp, Brightness 0 until the time of day's scripts turn it on)
    // is listed at its full colour and takes no part in the solve (its light isn't in the bake); one on is listed as the
    // bake saw it (its colour x the game's brightness). Before, only the frame's point lights that were on - and any
    // object's - were listed: Boston's 170 night lights were never lamps at all.
    for (const rt::GameLight& light : rt::frame_record().game_lights) {
        if (!(light.radius > 0.0F) || !(luma(light.colour) > kLeastColour)) {
            continue;
        }
        const float on = std::min(light.strength, 1.0F);
        lamps.push_back({.position = light.position,
                         .size = 0.0F,
                         .light = on > 0.0F ? rt::scaled(light.colour, on) : light.colour,
                         .core = rt::point_core(light.radius),
                         .reach = light.radius,
                         .kind = rt::EmitterKind::kPoint,
                         .game_light = light.owner,
                         .game_on = on});
    }
    return lamps;
}

// (round LAMPS2 - rule 3) The level's playable bounds: its collision (render_pc/snow_world.h collision_faces - every
// static collidable face of its sectors; the sky scenes have none) - its extent and each face's box. A lamp outside the
// extent, or whose reach meets no face, is the sky or a backdrop.
rt::PlayBounds play_bounds()
{
    bool has_sky = false;
    const std::vector<snow::Face> faces = snow_world::collision_faces(&has_sky);
    rt::PlayBounds bounds;
    constexpr float kFar = 1e30F;
    bounds.low = {kFar, kFar, kFar};
    bounds.high = {-kFar, -kFar, -kFar};
    bounds.faces.reserve(faces.size());
    for (const snow::Face& face : faces) {
        std::array<float, 6> box{kFar, kFar, kFar, -kFar, -kFar, -kFar};
        for (const std::array<float, 3>& corner : face.corners) {
            for (std::size_t k = 0; k < 3; ++k) {
                core::at(box, k) = std::min(core::at(box, k), core::at(corner, k));
                core::at(box, k + 3) = std::max(core::at(box, k + 3), core::at(corner, k));
                core::at(bounds.low, k) = std::min(core::at(bounds.low, k), core::at(corner, k));
                core::at(bounds.high, k) = std::max(core::at(bounds.high, k), core::at(corner, k));
            }
        }
        bounds.faces.push_back(box);
    }
    bounds.known = !faces.empty();
    return bounds;
}

// (lighting round A2) The level's own time's light (its own day from its baked sun and its time-of-day state at load -
// the same day the clock makes: rt_daylight.h fit_native_day), in the global unit.
// The level's own time-of-day state at load (the original's).
rt::TodState own_state()
{
    rt::TodState state = rt::TodState::kAfternoon;
    if (const gfx::CtodManager* manager = gfx::tod_manager(); manager != nullptr) {
        const uint32_t own = manager->current_state();
        state = own == gfx::kMorning ? rt::TodState::kMorning
                : own == gfx::kEvening ? rt::TodState::kEvening
                : own == gfx::kNight   ? rt::TodState::kNight
                                       : rt::TodState::kAfternoon;
    }
    return state;
}

rt::DayLight own_day_light(const rt::BakedSun& sun)
{
    const rt::NativeDay native = rt::fit_native_day(
        {.sun = sun.toward, .have_sun = sun.found, .from_bake = sun.found, .state = own_state()});
    return rt::day_light_at(native, native.hours);
}

// (lighting round A3) How much each lamp is on at the level's own time: by its own switch against the level's own open
// sky (rt_lights.h lamp_on - the photocell's rule, no "dark level").
float light_luma(const rt::Rgbf& rgb)
{
    return (0.2126F * std::get<0>(rgb)) + (0.7152F * std::get<1>(rgb)) + (0.0722F * std::get<2>(rgb));
}
std::vector<float> own_lamps_on(std::span<const rt::RelitLamp> lamps, const rt::DayLight& own_day)
{
    std::vector<float> on;
    on.reserve(lamps.size());
    for (const rt::RelitLamp& lamp : lamps) {
        // (round SL: one of the game's lights as bright as the game had it - its switch, not a photocell)
        on.push_back(lamp.game_light != 0U ? lamp.game_on
                                           : rt::lamp_on(lamp.switch_sky, light_luma(own_day.sky_light), own_day.lamps));
    }
    return on;
}

// (lighting round A3) The vertices of the lamps' own surfaces: the corners of a confirmed candidate's triangles (a
// self-lit or textured emitter the bake told lit, or one its fixture's model lights). (round relit-misses) Each
// triangle's own vertices in its own mesh (rt_lights.h EmitterTriangle::mesh, vertices - the bake's mesh of that
// content, `mesh_of`): before, every vertex of the level at a corner's position was taken - a neighbouring face's, a
// tree's cards laid over a candidate's -, and those surfaces glowed with the lamp's radiance at night (College's stand
// and the tree cards round it, at full brightness on a night level).
// A triangle of a mesh by its corners whatever their order (exact below 2^21 vertices, a hash beyond).
uint64_t triangle_key(uint32_t x, uint32_t y, uint32_t z)
{
    std::array<uint32_t, 3> sorted{x, y, z};
    std::ranges::sort(sorted);
    constexpr uint32_t kExact = 1U << 21U;
    if (sorted[2] < kExact) {
        return (static_cast<uint64_t>(sorted[0]) << 42U) | (static_cast<uint64_t>(sorted[1]) << 21U) |
               static_cast<uint64_t>(sorted[2]);
    }
    return (static_cast<uint64_t>(sorted[0]) * 0x9E3779B97F4A7C15ULL) ^ (static_cast<uint64_t>(sorted[1]) << 21U) ^
           static_cast<uint64_t>(sorted[2]) ^ (1ULL << 63U);
}

// `drawn` (round NOBIAS): per lamp the luminous area its marked vertices draw (m^2) - each triangle's area x its lit
// share (a lamp's own triangle's; 1 for a head's) x the mean of its corners that show the lamp (the store's emission is
// blended across the triangle from its corners), x (round EMIT) the faces it sends from; `shown` the same for one face.
// `joined` (round LAMPS3): per lamp, the lamp whose head its own head is - every vertex of it already that lamp's (two pool
// cards under one troffer, a node put on a pool's fitting) - or kNoEmitter: its flux goes onto that lamp (join_lamps).
std::vector<std::vector<rt::RelitEmitting>> emitting_vertices(std::span<const rt::RelitMesh> meshes,
                                                              std::span<const rt::RelitLamp> lamps,
                                                              const std::unordered_map<rt::MeshId, std::size_t>& mesh_of,
                                                              std::vector<double>* drawn, std::vector<double>* shown,
                                                              std::vector<double>* emitted, std::vector<double>* own_found,
                                                              std::vector<uint32_t>* joined)
{
    joined->assign(lamps.size(), rt::kNoEmitter);
    emitted->assign(lamps.size(), 0.0);
    own_found->assign(lamps.size(), 0.0);
    std::vector<std::vector<rt::RelitEmitting>> out(meshes.size());
    drawn->assign(lamps.size(), 0.0);
    shown->assign(lamps.size(), 0.0);
    const std::shared_ptr<const rt::LevelEmitters> found = rt::level_emitters();
    if (found == nullptr) {
        return out;
    }
    std::vector<std::unordered_map<uint32_t, uint32_t>> marked(meshes.size()); // a mesh's vertex -> its lamp
    // (round NOBIAS) A lamp's own triangles per mesh, by their corners (sorted) - the lamp and the triangle's lit share.
    std::vector<std::unordered_map<uint64_t, std::pair<uint32_t, float>>> own(meshes.size());
    for (std::size_t ti = 0; ti < found->triangles.size() && ti < found->triangle_emitter.size(); ++ti) {
        const uint32_t lamp = triangle_lamp(ti);
        const rt::EmitterTriangle& triangle = core::at(found->triangles, ti);
        // (round L: a candidate with light - solved or its fixture's model)
        if (lamp >= lamps.size() || !rt::candidate_kind(triangle.kind) || !(luma(core::at(lamps, lamp).light) > 0.0F)) {
            continue;
        }
        const auto owner = mesh_of.find(triangle.mesh);
        if (owner == mesh_of.end() || owner->second >= meshes.size()) {
            continue;
        }
        const std::size_t vertex_count = core::at(meshes, owner->second).positions.size();
        const auto [x, y, z] = triangle.vertices;
        if (x < vertex_count && y < vertex_count && z < vertex_count) {
            core::at(own, owner->second)
                .emplace(triangle_key(x, y, z), std::pair{lamp, std::clamp(triangle.lit_share, 0.0F, 1.0F)});
        }
    }
    // (round NOBIAS - one owner, one energy) A vertex shows its lamp on every triangle it is a corner of (the store's
    // emission is per vertex, blended across each triangle): only a vertex whose every triangle is one of that lamp's own
    // shows it - as the heads below. Before, every corner of a lamp's own triangles was marked, and a lamp drawn in a
    // facade's texture lit the facade's other triangles through their shared corners - New Orleans' lamp 1010 (a wall
    // light at 265 units) showed its luminance on the white trim of the wall's big triangles 11 m away at street level,
    // 80 % of `pt ref`'s whole picture at the street spot (the light list's emitting triangles 27 x their lamps' flux).
    // (Round LAMPS2 - the fixture emits) A fixture's glowing part shares its corners with its housing: a troffer's tubes
    // with its frame, a lens with its rim - and the rule above left most fixtures with no vertex to show their lamp (only
    // 2 of Training's lamps had a surface). A corner now shows its lamp unless it is a corner of a triangle that is no
    // lamp's own and larger than the lamp's own surface in the mesh (a wall, a facade - not the fitting round the lamp,
    // nor the next lamp of a fixture split in two): the housing's small faces round the lens take part of the blend, the
    // flux is still the lamp's (the drawn and emitted areas below count every triangle a marked corner touches), and a
    // lamp drawn in a texture still emits on its lamp texels alone (the mesh's emission map).
    // (Round LAMPS3 - the fixture's own surface always emits) ... and only where that larger triangle would show it: a
    // corner's emission is drawn on a triangle through its emission map, so a larger triangle of a lamp drawn in a texture
    // shows it only on its own lamp texels (a facade's other windows - New Orleans'); one with none (a troffer's housing
    // round its tubes, the ceiling it hangs from) shows nothing of it and keeps no corner from its lamp. Before, every
    // corner of Training's hall troffers' tubes was shared with their larger housing faces: their lamps (11 000 - 38 000
    // lm, drawn lit, indoors) had no vertex to emit from and went dark.
    struct Spread {
        std::size_t mesh = 0;
        uint32_t vertex = 0;
    };
    std::vector<Spread> spread_asked;
    std::vector<rt_record::EmissionTexelQuery> spread_queries;
    std::vector<std::unordered_map<uint32_t, uint32_t>> claims(meshes.size());
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        const auto& triangles = core::at(own, mi);
        if (triangles.empty()) {
            continue;
        }
        std::unordered_map<uint32_t, uint32_t> claimed; // (a vertex -> the first lamp whose own triangle it is a corner of)
        std::unordered_map<uint32_t, double> own_area;  // (a lamp's own triangles' area in this mesh, world units^2)
        const rt::RelitMesh& mesh = core::at(meshes, mi);
        const auto area_of = [&mesh](uint32_t x, uint32_t y, uint32_t z) {
            if (x >= mesh.positions.size() || y >= mesh.positions.size() || z >= mesh.positions.size()) {
                return 0.0;
            }
            const rt::Vec3 n = rt::cross(rt::minus(core::at(mesh.positions, y), core::at(mesh.positions, x)),
                                         rt::minus(core::at(mesh.positions, z), core::at(mesh.positions, x)));
            return 0.5 * std::sqrt(static_cast<double>(rt::dot(n, n)));
        };
        // (round LAMPS3) a lamp's own triangles are the level file's (the found emitters' - rt_lights.h EmitterTriangle:
        // the file's strip over its original vertices); the game's geometry passes at load (smoothing, building relief)
        // drew the mesh with other triangles over them and vertices made from theirs (RelitMesh::baked_triangles,
        // made). Before, the own triangles were looked for among the drawn ones: every lamp on a smoothed mesh - Training's
        // hall troffers - found none and had no vertex to emit from.
        const std::vector<std::array<uint32_t, 3>>& file_triangles =
            mesh.baked_triangles.empty() ? mesh.triangles : mesh.baked_triangles;
        for (const auto& [x, y, z] : file_triangles) {
            const auto found_own = triangles.find(triangle_key(x, y, z));
            if (found_own == triangles.end()) {
                continue;
            }
            own_area[found_own->second.first] += area_of(x, y, z);
            if (found_own->second.first < own_found->size()) {
                constexpr double kSquareMetres = (1.0 / 39.37) * (1.0 / 39.37);
                core::at(*own_found, found_own->second.first) +=
                    area_of(x, y, z) * kSquareMetres * static_cast<double>(found_own->second.second);
            }
            for (const uint32_t vertex : {x, y, z}) {
                claimed.emplace(vertex, found_own->second.first);
            }
        }
        for (const auto& [x, y, z] : file_triangles) {
            const auto found_own = triangles.find(triangle_key(x, y, z));
            for (const uint32_t vertex : {x, y, z}) {
                const auto claim = claimed.find(vertex);
                if (claim == claimed.end() || (found_own != triangles.end() && found_own->second.first == claim->second)) {
                    continue;
                }
                if (found_own == triangles.end() && area_of(x, y, z) > own_area[claim->second]) {
                    // (a larger surface no lamp's own at the corner: would it show the lamp?)
                    spread_asked.push_back({.mesh = mi, .vertex = vertex});
                    spread_queries.push_back(
                        {.mesh = mesh.id,
                         .corner = {x, y, z},
                         .lamp_texels = claim->second < lamps.size() &&
                                        core::at(lamps, claim->second).kind == rt::EmitterKind::kTextured});
                }
            }
        }
        core::at(claims, mi) = std::move(claimed);
    }
    {
        const std::vector<std::array<float, 3>> shows = rt_record::emission_texels(spread_queries);
        std::vector<std::unordered_set<uint32_t>> spreads(meshes.size()); // (a claimed vertex a larger surface would show)
        for (std::size_t qi = 0; qi < spread_asked.size() && qi < shows.size(); ++qi) {
            const std::array<float, 3>& texel = core::at(shows, qi);
            if (std::max({std::get<0>(texel), std::get<1>(texel), std::get<2>(texel)}) > 0.0F) {
                core::at(spreads, core::at(spread_asked, qi).mesh).insert(core::at(spread_asked, qi).vertex);
            }
        }
        for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
            for (const auto& [vertex, lamp] : core::at(claims, mi)) {
                if (!core::at(spreads, mi).contains(vertex)) {
                    core::at(marked, mi).emplace(vertex, lamp);
                }
            }
            // (round LAMPS3) a vertex the geometry passes made from marked ones only - all of one lamp's - shows that lamp
            // too: the drawn triangles over the lamp's own (in the order they were made: each from earlier ones)
            const rt::RelitMesh& mesh = core::at(meshes, mi);
            auto& marks = core::at(marked, mi);
            if (marks.empty() || mesh.file_vertices == 0 ||
                mesh.made.size() != mesh.positions.size() - std::min<std::size_t>(mesh.file_vertices, mesh.positions.size())) {
                continue;
            }
            for (std::size_t k = 0; k < mesh.made.size(); ++k) {
                const rt::RelitMesh::Source& from = core::at(mesh.made, k);
                uint32_t lamp = rt::kNoEmitter;
                bool one = from.count > 0;
                for (std::size_t c = 0; c < from.count && c < from.from.size() && one; ++c) {
                    const auto mark = marks.find(core::at(from.from, c));
                    one = mark != marks.end() && (lamp == rt::kNoEmitter || mark->second == lamp);
                    lamp = one ? mark->second : lamp;
                }
                if (one && lamp != rt::kNoEmitter) {
                    marks.emplace(static_cast<uint32_t>(mesh.file_vertices + k), lamp);
                }
            }
        }
    }
    // (round LAMPS2 - rule 1: the fixture emits, a card is only its look) A glow lamp left with no fixture of its own (no
    // candidate surface it was drawn round - rt_relit.h relit_fixture_owners) takes its head on the fitting the original
    // drew lit in its cards' column (lit_fitting_triangles); with none it lights nothing. A light node is never given a
    // head here: it is placed by the artists, and the fixture it takes is relit_adopt_game_lights'. (Before: a glow or a
    // pool lamp with no fitting took any small triangles within its luminous radius - a halo quad, a beam, a wall's
    // trim - as its emitting surface.)
    std::vector<uint8_t> has_head(lamps.size(), 0);
    for (const auto& mesh_marks : marked) {
        for (const auto& [vertex, lamp] : mesh_marks) {
            core::at(has_head, lamp) = 1;
        }
    }
    std::unordered_set<rt::MeshId> cards;
    for (const rt::EmitterTriangle& triangle : found->triangles) {
        if (triangle.kind == rt::EmitterKind::kGlow) {
            cards.insert(triangle.mesh);
        }
    }
    constexpr double kUnitsPerMetre = 39.37;
    constexpr double kPiD = 3.14159265358979323846;
    // (round FIXTURE) each glow lamp's cards' extent (x, z: the column its fitting hangs in - Training's hall fittings'
    // cards are the pools they throw on the floor, the fitting 11 m over them)
    std::vector<std::array<float, 4>> card_extent(lamps.size(), {1e30F, 1e30F, -1e30F, -1e30F});
    for (std::size_t ti = 0; ti < found->triangles.size() && ti < found->triangle_emitter.size(); ++ti) {
        const uint32_t lamp = triangle_lamp(ti);
        const rt::EmitterTriangle& triangle = core::at(found->triangles, ti);
        if (lamp >= lamps.size() || triangle.kind != rt::EmitterKind::kGlow) {
            continue;
        }
        std::array<float, 4>& extent = core::at(card_extent, lamp);
        for (const std::array<float, 3>& corner : triangle.corners) {
            std::get<0>(extent) = std::min(std::get<0>(extent), std::get<0>(corner));
            std::get<1>(extent) = std::min(std::get<1>(extent), std::get<2>(corner));
            std::get<2>(extent) = std::max(std::get<2>(extent), std::get<0>(corner));
            std::get<3>(extent) = std::max(std::get<3>(extent), std::get<2>(corner));
        }
    }
    std::vector<uint8_t> card_meshes(meshes.size(), 0); // (by the bake's mesh: a light card's - never a fitting)
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        core::at(card_meshes, mi) = cards.contains(core::at(meshes, mi).id) ? 1 : 0;
    }
    std::size_t on_fittings = 0;
    std::size_t no_fitting = 0; // (reported: the lamps on a fitting whose lit geometry is no head)
    for (std::size_t li = 0; li < lamps.size(); ++li) {
        const rt::RelitLamp& lamp = core::at(lamps, li);
        std::array<float, 4> extent = core::at(card_extent, li);
        if (lamp.on_fitting && std::get<0>(extent) > std::get<2>(extent)) {
            // (a light node put on a fitting: the fitting round it, within its reach - its nearest lit triangles taken)
            extent = {rt::x_of(lamp.position), rt::z_of(lamp.position), rt::x_of(lamp.position), rt::z_of(lamp.position)};
            const float reach = lamp.reach;
            extent = {std::get<0>(extent) - reach, std::get<1>(extent) - reach, std::get<2>(extent) + reach,
                      std::get<3>(extent) + reach};
        }
        if (core::at(has_head, li) != 0 || (lamp.kind != rt::EmitterKind::kGlow && !lamp.on_fitting) ||
            !(luma(lamp.light) > 0.0F) || !(lamp.lumens > 0.0F) || std::get<0>(extent) > std::get<2>(extent)) {
            continue;
        }
        if (lamp.on_fitting && lamp.kind == rt::EmitterKind::kGlow) {
            // (a pool's lamp on the fitting over it: the pool's footprint round the fitting - the fitting it was drawn
            // under is about the size of the pool it throws)
            const float across = 0.5F * (std::get<2>(extent) - std::get<0>(extent));
            const float deep = 0.5F * (std::get<3>(extent) - std::get<1>(extent));
            extent = {rt::x_of(lamp.position) - across, rt::z_of(lamp.position) - deep, rt::x_of(lamp.position) + across,
                      rt::z_of(lamp.position) + deep};
        }
        // (round FIXTURE) the geometry in its cards' column (x, z within their extent; within its size of it in height),
        // not a card's; a panel's in its plane (the diffuser, not the housing's sides); (round LAMPS3) the triangles the
        // original drew lit there (every corner full-bright - unshaded, as a lamp's lit fitting) - its head (rt_relit.h
        // relit_fitting_head) - and it must hold the flux at its kind's
        // brightest face: a few triangles of a sign or a lantern's frame over a big lamp's card would send it at 10^7
        // cd/m^2 - no lit fitting's
        const rt::FixtureValues& values = rt::fixture_values(static_cast<rt::LampFixture>(lamp.fixture));
        std::vector<rt::FittingTriangle> fitting = rt::relit_fitting_head(
            rt::lit_fitting_triangles(meshes, card_meshes, lamp, extent), rt::lit_fitting_area(lamp.lumens));
        double fitting_area = 0.0;
        for (const rt::FittingTriangle& each : fitting) {
            fitting_area += each.area;
        }
        const double least_fitting = values.most > 0.0F
                                         ? static_cast<double>(lamp.lumens) / (kPiD * static_cast<double>(values.most)) *
                                               kUnitsPerMetre * kUnitsPerMetre
                                         : 0.0;
        if (fitting.empty() || fitting_area < least_fitting) {
            if (no_fitting < 24) {
                ++no_fitting;
                get_log("relit bake: lamp %zu (%s, %s at %.0f %.0f %.0f) - its fitting's triangles %zu, %.0f of "
                        "the %.0f units^2 its flux needs at its kind's brightest: no head",
                        li, rt::fixture_name(static_cast<rt::LampFixture>(lamp.fixture)).data(),
                        lamp.on_fitting ? "on a fitting" : "a card's",
                        static_cast<double>(rt::x_of(lamp.position)), static_cast<double>(rt::y_of(lamp.position)),
                        static_cast<double>(rt::z_of(lamp.position)), fitting.size(), fitting_area, least_fitting);
            }
            continue;
        }
        ++on_fittings;
        std::ranges::sort(fitting, {}, &rt::FittingTriangle::mesh);
        std::size_t new_marks = 0;
        std::unordered_map<uint32_t, std::size_t> held; // (the lamps whose marks its head's vertices already are)
        for (std::size_t first = 0; first < fitting.size();) {
            const std::size_t mi = core::at(fitting, first).mesh;
            const rt::RelitMesh& mesh = core::at(meshes, mi);
            // (an emitting vertex shows its lamp on every triangle it is a corner of: not a vertex of a triangle larger
            // than the head - its light never spreads onto the floor or wall a small face touches; the fitting's own
            // small faces round it take part of the blend, as a fixture's housing round its lens)
            std::vector<std::array<uint32_t, 3>> head;
            double head_area = 0.0;
            while (first < fitting.size() && core::at(fitting, first).mesh == mi) {
                head.push_back(core::at(fitting, first).triangle);
                head_area += core::at(fitting, first).area;
                ++first;
            }
            std::unordered_set<uint32_t> in_head;
            for (const auto& corner : head) {
                in_head.insert(corner.begin(), corner.end());
            }
            std::unordered_set<uint32_t> spreads; // (a head vertex that is a corner of a triangle outside the head)
            std::unordered_set<uint64_t> head_keys;
            for (const auto& [x, y, z] : head) {
                head_keys.insert(triangle_key(x, y, z));
            }
            for (const auto& [x, y, z] : mesh.triangles) {
                if ((!in_head.contains(x) && !in_head.contains(y) && !in_head.contains(z)) ||
                    head_keys.contains(triangle_key(x, y, z)) || x >= mesh.positions.size() ||
                    y >= mesh.positions.size() || z >= mesh.positions.size()) {
                    continue;
                }
                const rt::Vec3 n = rt::cross(rt::minus(core::at(mesh.positions, y), core::at(mesh.positions, x)),
                                             rt::minus(core::at(mesh.positions, z), core::at(mesh.positions, x)));
                if (0.5 * static_cast<double>(std::sqrt(rt::dot(n, n))) > head_area) {
                    spreads.insert(x);
                    spreads.insert(y);
                    spreads.insert(z);
                }
            }
            for (const uint32_t vertex : in_head) {
                if (!spreads.contains(vertex)) {
                    const auto [at, made] = core::at(marked, mi).emplace(vertex, static_cast<uint32_t>(li));
                    new_marks += made ? 1 : 0;
                    held[at->second] += made ? 0 : 1;
                }
            }
        }
        if (new_marks == 0 && !held.empty()) {
            // (round LAMPS3 - rule 2) its whole head another lamp's: one fixture, its evidence that lamp's
            core::at(*joined, li) =
                std::ranges::max_element(held, [](const auto& a, const auto& b) { return a.second < b.second; })->first;
        }
    }
    {
        // (reported) the lamps whose head is drawn, by where it is: their own surface, or fixture geometry at them
        std::vector<uint8_t> shown(lamps.size(), 0);
        for (const auto& mesh_marks : marked) {
            for (const auto& [vertex, lamp] : mesh_marks) {
                core::at(shown, lamp) = 1;
            }
        }
        std::size_t own_surface = 0;
        std::size_t attached = 0;
        std::size_t none = 0;
        for (std::size_t li = 0; li < lamps.size(); ++li) {
            if (!(luma(core::at(lamps, li).light) > 0.0F)) {
                continue;
            }
            own_surface += core::at(has_head, li);
            attached += core::at(shown, li) != 0 && core::at(has_head, li) == 0 ? 1 : 0;
            none += core::at(shown, li) == 0 ? 1 : 0;
        }
        get_log("relit bake: lamp heads - %zu on their own surface, %zu on the fixture geometry at them (%zu glows on the "
                "full-bright fitting over their cards), %zu shining lamps with no surface to show (no fitting drawn lit, "
                "or their own surface's corners all shared with other surfaces)",
                own_surface, attached, on_fittings, none);
    }
    // (round NOBIAS) the area each lamp's marks draw: a triangle with a corner showing lamp L shows it over its area x its
    // lit share x the share of its corners that show L (the blend of the corners' emission). (Round EMIT) x the faces it
    // shows it from: a one-sided surface its front alone, a two-sided one both (RelitMesh::two_sided - the renderers'
    // emitter_sides) - so the lamp's flux is split between a card's two faces, not doubled.
    // (round EMIT2 - flux conserved) and the area each lamp's marks send it from as the renderers draw it: a surface emits
    // its store's luminance x the colour as drawn (the linear texel) on the texels they let emit (hit_surface_glsl
    // store_emission, ff_shaders.cpp's relit branch) - `emitted`, each triangle's area x the mean of that over it
    // (rt_record::emission_texels) relative to the lamp's own colour (luma(light x texel) / luma(light): lumens, the
    // pattern's colour counted), x its faces. drawn_luminances sets L from it, so the surface sends the lamp's flux with
    // its texture's pattern kept. Before, L was set as though the texel were white: the emitting surfaces sent 0.2 - 0.66
    // of their lamps' flux (round BOUNCE's lumen census - the texel's own colour).
    constexpr double kSquareMetresPerUnit = (1.0 / 39.37) * (1.0 / 39.37);
    struct Shown {
        std::size_t mesh = 0;
        std::array<uint32_t, 3> triangle{};
        std::array<uint32_t, 3> lamp_at{};
        double area = 0.0;  // (m^2, one face)
        double share = 1.0; // (its lit share - the bake's own measure of its luminous part)
    };
    std::vector<Shown> shown_triangles;
    std::vector<rt_record::EmissionTexelQuery> queries;
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        const auto& mesh_marks = core::at(marked, mi);
        if (mesh_marks.empty()) {
            continue;
        }
        const rt::RelitMesh& mesh = core::at(meshes, mi);
        const auto& own_triangles = core::at(own, mi);
        // (round SUBPIX - one emission map a mesh) the store carries the mesh's lamp-texel code when any of its marks is a
        // lamp drawn in its texture (rt_relit_world.cpp: the code the mesh's emission map is made with) - every triangle
        // of the mesh is read through that map
        const bool textured = std::ranges::any_of(mesh_marks, [&](const auto& mark) {
            return mark.second < lamps.size() && core::at(lamps, mark.second).kind == rt::EmitterKind::kTextured;
        });
        for (const auto& [x, y, z] : mesh.triangles) {
            if (x >= mesh.positions.size() || y >= mesh.positions.size() || z >= mesh.positions.size()) {
                continue;
            }
            std::array<uint32_t, 3> lamp_at{rt::kNoEmitter, rt::kNoEmitter, rt::kNoEmitter};
            std::size_t k = 0;
            bool any = false;
            for (const uint32_t vertex : {x, y, z}) {
                const auto mark = mesh_marks.find(vertex);
                const uint32_t lamp = mark != mesh_marks.end() ? mark->second : rt::kNoEmitter;
                core::at(lamp_at, k++) = lamp;
                any = any || lamp < lamps.size();
            }
            if (!any) {
                continue;
            }
            const rt::Vec3 n = rt::cross(rt::minus(core::at(mesh.positions, y), core::at(mesh.positions, x)),
                                         rt::minus(core::at(mesh.positions, z), core::at(mesh.positions, x)));
            const double area = 0.5 * std::sqrt(static_cast<double>(rt::dot(n, n))) * kSquareMetresPerUnit;
            const auto in_own = own_triangles.find(triangle_key(x, y, z));
            const double share = in_own != own_triangles.end() ? static_cast<double>(in_own->second.second) : 1.0;
            shown_triangles.push_back({.mesh = mi, .triangle = {x, y, z}, .lamp_at = lamp_at, .area = area, .share = share});
            queries.push_back({.mesh = mesh.id, .corner = {x, y, z}, .lamp_texels = textured});
        }
    }
    const std::vector<std::array<float, 3>> texels = rt_record::emission_texels(queries);
    // (round EMIT2) a bake mesh is one content: every world mesh of that content draws its store - its marks emit from
    // each copy (`mesh_of`: the world's meshes by content). The drawn and emitted areas count every copy, so the lamp's
    // flux is split over all the surfaces that send it, not sent once per copy (Training's and Barcelona's emitting
    // triangles sent 1.4 x their lamps' flux with one copy counted).
    std::vector<double> copies(meshes.size(), 0.0);
    for (const auto& [id, mi] : mesh_of) {
        if (mi < copies.size()) {
            core::at(copies, mi) += 1.0;
        }
    }
    std::size_t copied = 0;
    double most_copies = 0.0;
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        if (!core::at(marked, mi).empty() && core::at(copies, mi) > 1.0) {
            ++copied;
            most_copies = std::max(most_copies, core::at(copies, mi));
        }
    }
    get_log("relit bake: emitting meshes drawn more than once (their store's emission sent by each copy) - %zu, at most "
            "%.0f copies",
            copied, most_copies);
    emitted->assign(lamps.size(), 0.0);
    for (std::size_t si = 0; si < shown_triangles.size(); ++si) {
        const Shown& one = core::at(shown_triangles, si);
        // (the faces it sends from x its copies)
        const double sides = (core::at(meshes, one.mesh).two_sided ? 2.0 : 1.0) * std::max(core::at(copies, one.mesh), 1.0);
        const std::array<float, 3>& texel = core::at(texels, si);
        for (std::size_t c = 0; c < 3; ++c) {
            const uint32_t lamp = core::at(one.lamp_at, c);
            if (lamp >= drawn->size()) {
                continue;
            }
            core::at(*drawn, lamp) += sides * one.area * one.share / 3.0;
            core::at(*shown, lamp) += one.area * one.share / 3.0;
            const rt::Rgbf& colour = core::at(lamps, lamp).light;
            const double y = static_cast<double>(luma(colour));
            const double seen = y > 0.0 ? static_cast<double>(luma(rt::Rgbf{std::get<0>(colour) * std::get<0>(texel),
                                                                            std::get<1>(colour) * std::get<1>(texel),
                                                                            std::get<2>(colour) * std::get<2>(texel)})) /
                                              y
                                        : 0.0;
            core::at(*emitted, lamp) += sides * one.area * seen / 3.0;
        }
    }
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        std::vector<rt::RelitEmitting>& emitting = core::at(out, mi);
        for (const auto& [vertex, lamp] : core::at(marked, mi)) {
            emitting.push_back({.vertex = vertex, .lamp = lamp});
        }
        std::ranges::sort(emitting,
                          [](const rt::RelitEmitting& a, const rt::RelitEmitting& b) { return a.vertex < b.vertex; });
    }
    return out;
}

// (round LAMPS3 - rule 2: all the evidence of one light on its fixture, nothing counted twice) A lamp whose head is
// another's (emitting_vertices' `joined`: the same fixture) gives that lamp its flux and keeps none: pools add (each its
// light on another patch of floor - rt_relit.h RelitLamp::pool_lumens), any other statement of the light (a card's glare,
// a node, the fixture's own model, the bake's solve) is the same light - the largest of them stands. Its switch, a
// game's light's, goes with it where the lamp it joins has none.
void join_lamps(std::span<rt::RelitLamp> lamps, std::span<const uint32_t> joined)
{
    std::vector<double> pooled(lamps.size(), 0.0);
    std::vector<double> whole(lamps.size(), 0.0);
    for (std::size_t li = 0; li < lamps.size(); ++li) {
        const rt::RelitLamp& lamp = core::at(lamps, li);
        // (a pool card's own lamp on the fitting over it - solved or modelled - is a pool: its whole flux)
        const bool pool = lamp.kind == rt::EmitterKind::kGlow && lamp.on_fitting;
        const float pools = pool ? lamp.lumens : std::min(lamp.pool_lumens, lamp.lumens);
        core::at(pooled, li) = static_cast<double>(pools);
        core::at(whole, li) = pools >= lamp.lumens ? 0.0 : static_cast<double>(lamp.lumens);
    }
    std::size_t count = 0;
    double moved = 0.0;
    for (std::size_t li = 0; li < lamps.size() && li < joined.size(); ++li) {
        uint32_t to = core::at(joined, li);
        // (a chain: the lamp it joins joined another first - the fixture's lamp is the last)
        for (std::size_t hops = 0; hops < lamps.size() && to < joined.size() && core::at(joined, to) != rt::kNoEmitter;
             ++hops) {
            to = core::at(joined, to);
        }
        rt::RelitLamp& lamp = core::at(lamps, li);
        if (to >= lamps.size() || to == li || !(luma(lamp.light) > 0.0F)) {
            continue;
        }
        rt::RelitLamp& owner = core::at(lamps, to);
        core::at(pooled, to) += core::at(pooled, li);
        core::at(whole, to) = std::max(core::at(whole, to), core::at(whole, li));
        const double lumens = std::max(core::at(pooled, to), core::at(whole, to));
        if (owner.lumens > 0.0F && lumens > static_cast<double>(owner.lumens)) {
            owner.light = rt::scaled(owner.light, static_cast<float>(lumens / static_cast<double>(owner.lumens)));
            owner.candela *= static_cast<float>(lumens / static_cast<double>(owner.lumens));
            owner.lumens = static_cast<float>(lumens);
        }
        owner.pool_lumens = static_cast<float>(core::at(pooled, to));
        if (owner.game_light == 0U && lamp.game_light != 0U) {
            owner.game_light = lamp.game_light;
            owner.game_on = lamp.game_on;
        }
        moved += static_cast<double>(lamp.lumens);
        lamp.light = {};
        lamp.lumens = 0.0F;
        lamp.candela = 0.0F;
        lamp.source = static_cast<uint8_t>(rt::RelitLampSource::kJoined);
        ++count;
    }
    get_log("relit bake: lamps joined to the lamp on their fixture (its head theirs already) - %zu, %.0f lm of theirs (the "
            "pools added, the rest the largest)",
            count, moved);
}

// (round LAMPS5 - same fixture, same answer) A lamp is recognised by what it is: its head's mesh - the fixture object
// (rt_relit.h relit_twin_classes: one object placed more than once). The evidence of one instance of a fixture is
// evidence for every identical one in the level:
//   - a lamp whose head is a fixture's whole mesh (its marks all in that mesh) is that fixture's instance;
//   - an instance's own evidence of its flux is the bake's measure (solved) or the light cards drawn for it (its pools,
//     its glare, a card's core); a light node's reach or a fixture's kind is no measure of this fixture's light;
//   - the fixture's light (named "the fixture's evidence"): the median flux of its instances with evidence of their own
//     (each its fixture kind and colour), else of all its instances;
//   - an instance with evidence keeps its own; one without takes the fixture's kind, colour and flux (source kTwin; a light
//     node's switch stays its own);
//   - a copy of the fixture with no lamp on it (no head: no node or card found it, the bake couldn't tell it) is a lamp
//     too: the fixture's light at its place (moved and turned with its mesh), the same marks on its own vertices, its
//     switch the fixture's (source kTwin).
// Before, the light depended on which copy a node or card happened to find: Training's hall troffers - one 24-vertex
// mesh each - lit as a 12 000 lm high-bay where node afe4d9d8 hung, a 5 000 lm "bulb" where d8e3e94e did (its floor
// nearer), and dark where neither did. Returns the lamps added (their light traced by the caller).
struct TwinResult {
    std::size_t first_added = 0;
    std::size_t added = 0;
    std::size_t matched = 0;  // instances without evidence given the fixture's light
    std::size_t fixtures = 0; // fixtures (classes) with a lamp on one of their copies
};
TwinResult twin_fixtures(std::span<const rt::RelitMesh> meshes, std::vector<rt::RelitLamp>* lamps,
                         std::vector<std::vector<rt::RelitEmitting>>* emitting, std::vector<double>* drawn,
                         std::vector<double>* shown, std::vector<double>* emitted, std::vector<double>* own_found,
                         double unit_lux)
{
    TwinResult result{.first_added = lamps->size()};
    std::vector<uint32_t> ids;
    ids.reserve(meshes.size());
    for (const rt::RelitMesh& mesh : meshes) {
        ids.push_back(mesh.id);
    }
    const std::vector<uint64_t> looks = rt_record::mesh_looks(ids);
    std::vector<rt::TwinTransform> turns;
    const std::vector<uint32_t> classes = rt::relit_twin_classes(meshes, looks, &turns);
    // each lamp's head mesh (all its marks in one mesh; kNoEmitter: none or several)
    constexpr std::size_t kNoMesh = static_cast<std::size_t>(-1);
    constexpr std::size_t kSeveral = static_cast<std::size_t>(-2);
    std::vector<std::size_t> head_mesh(lamps->size(), kNoMesh);
    std::vector<uint8_t> mesh_lit(meshes.size(), 0);
    for (std::size_t mi = 0; mi < emitting->size() && mi < meshes.size(); ++mi) {
        for (const rt::RelitEmitting& mark : core::at(*emitting, mi)) {
            if (mark.lamp >= lamps->size() || !(luma(core::at(*lamps, mark.lamp).light) > 0.0F)) {
                continue;
            }
            core::at(mesh_lit, mi) = 1;
            std::size_t& head = core::at(head_mesh, mark.lamp);
            head = head == kNoMesh || head == mi ? mi : kSeveral;
        }
    }
    struct Fixture {
        std::vector<uint32_t> instances;
        std::vector<std::size_t> unlit; // (copies with no lit lamp's mark)
    };
    std::map<uint32_t, Fixture> fixtures; // (by class: in its order)
    for (std::size_t li = 0; li < head_mesh.size(); ++li) {
        const std::size_t mi = core::at(head_mesh, li);
        if (mi < meshes.size() && core::at(classes, mi) != rt::kNoTwin) {
            fixtures[core::at(classes, mi)].instances.push_back(static_cast<uint32_t>(li));
        }
    }
    // (a fixture of several meshes - a troffer's housing and its tubes' plane - is lit when any of them is: a copy whose
    // box comes within a fitting's depth of a lit mesh's (kPartGap: Training's tube planes hang 5 units over their
    // housings) is a part of a fixture that has its lamp already)
    constexpr float kPartGap = 0.3F * 39.37F;
    std::vector<std::array<float, 6>> boxes(meshes.size(), {1e30F, 1e30F, 1e30F, -1e30F, -1e30F, -1e30F});
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        std::array<float, 6>& box = core::at(boxes, mi);
        for (const rt::Vec3& at : core::at(meshes, mi).positions) {
            for (std::size_t k = 0; k < 3; ++k) {
                core::at(box, k) = std::min(core::at(box, k), core::at(at, k));
                core::at(box, k + 3) = std::max(core::at(box, k + 3), core::at(at, k));
            }
        }
    }
    std::vector<std::size_t> lit_meshes;
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        if (core::at(mesh_lit, mi) != 0) {
            lit_meshes.push_back(mi);
        }
    }
    const auto meets_lit = [&](std::size_t mi) {
        const std::array<float, 6>& box = core::at(boxes, mi);
        return std::ranges::any_of(lit_meshes, [&](std::size_t other) {
            const std::array<float, 6>& lit = core::at(boxes, other);
            for (std::size_t k = 0; k < 3; ++k) {
                if (core::at(box, k) > core::at(lit, k + 3) + kPartGap || core::at(lit, k) > core::at(box, k + 3) + kPartGap) {
                    return false;
                }
            }
            return true;
        });
    };
    std::size_t part_lit = 0;
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        const auto found = core::at(classes, mi) != rt::kNoTwin ? fixtures.find(core::at(classes, mi)) : fixtures.end();
        if (found == fixtures.end() || core::at(mesh_lit, mi) != 0) {
            continue;
        }
        if (meets_lit(mi)) {
            ++part_lit;
            continue;
        }
        found->second.unlit.push_back(mi);
    }
    const auto evidenced = [](const rt::RelitLamp& lamp) {
        return static_cast<rt::RelitLampSource>(lamp.source) == rt::RelitLampSource::kSolved || !lamp.pools.empty() ||
               lamp.glare > 0.0F || lamp.card_area > 0.0F;
    };
    for (auto& [id, fixture] : fixtures) {
        ++result.fixtures;
        std::vector<uint32_t> told;
        for (const uint32_t li : fixture.instances) {
            if (evidenced(core::at(*lamps, li))) {
                told.push_back(li);
            }
        }
        std::vector<uint32_t>& pick = told.empty() ? fixture.instances : told;
        std::ranges::sort(pick, [&](uint32_t a, uint32_t b) {
            const float la = core::at(*lamps, a).lumens;
            const float lb = core::at(*lamps, b).lumens;
            return la != lb ? la < lb : a < b;
        });
        const uint32_t model = core::at(pick, pick.size() / 2); // (the median instance)
        const rt::RelitLamp fixture_lamp = core::at(*lamps, model);
        const float fixture_intensity = rt::relit_lamp_intensity_for(fixture_lamp, fixture_lamp.lumens, unit_lux);
        for (const uint32_t li : fixture.instances) {
            rt::RelitLamp& lamp = core::at(*lamps, li);
            if (li == model || evidenced(lamp) || !(fixture_intensity > 0.0F)) {
                continue;
            }
            // (the fixture's colour and flux, sent by this lamp's own shape: its intensity for that flux)
            lamp.fixture = fixture_lamp.fixture;
            const float intensity = rt::relit_lamp_intensity_for(lamp, fixture_lamp.lumens, unit_lux);
            lamp.light = rt::scaled(fixture_lamp.light, intensity / fixture_intensity);
            lamp.source = static_cast<uint8_t>(rt::RelitLampSource::kTwin);
            // (and the fixture's head: the same vertices of its own copy glow - a head found by its own flux's area
            // took more or less of the fitting: one troffer's tubes, its twin's whole housing)
            const std::size_t own_mesh = core::at(head_mesh, li);
            const std::size_t model_mesh = core::at(head_mesh, model);
            if (own_mesh == model_mesh) {
                continue; // (two lamps on one copy: its head stays)
            }
            std::vector<rt::RelitEmitting>& marks = core::at(*emitting, own_mesh);
            std::erase_if(marks, [li](const rt::RelitEmitting& mark) { return mark.lamp == li; });
            for (const rt::RelitEmitting& mark : core::at(*emitting, model_mesh)) {
                if (mark.lamp == model) {
                    marks.push_back({.vertex = mark.vertex, .lamp = li});
                }
            }
            std::ranges::sort(marks, [](const rt::RelitEmitting& a, const rt::RelitEmitting& b) { return a.vertex < b.vertex; });
            core::at(*drawn, li) = core::at(*drawn, model);
            core::at(*shown, li) = core::at(*shown, model);
            core::at(*emitted, li) = core::at(*emitted, model);
            core::at(*own_found, li) = core::at(*own_found, model);
            rt::relit_lamp_photometry(&lamp, unit_lux);
            ++result.matched;
        }
        const std::size_t from = core::at(head_mesh, model);
        for (const std::size_t to : fixture.unlit) {
            // (the fixture's lamp moved and turned with its mesh: back to the class's first mesh, then to this copy)
            const rt::TwinTransform& there = core::at(turns, from);
            const rt::TwinTransform back{.from_centre = there.to_centre,
                                         .to_centre = there.from_centre,
                                         .cos_turn = there.cos_turn,
                                         .sin_turn = -there.sin_turn};
            const rt::TwinTransform& here = core::at(turns, to);
            const auto moved = [&](const rt::Vec3& point) {
                return rt::relit_twin_point(here, rt::relit_twin_point(back, point));
            };
            const auto turned = [&](const rt::Vec3& direction) {
                return rt::relit_twin_direction(here, rt::relit_twin_direction(back, direction));
            };
            rt::RelitLamp copy = fixture_lamp;
            copy.position = moved(fixture_lamp.position);
            copy.axis = turned(fixture_lamp.axis);
            copy.node_at = moved(fixture_lamp.node_at);
            copy.source = static_cast<uint8_t>(rt::RelitLampSource::kTwin);
            const auto added = static_cast<uint32_t>(lamps->size());
            for (const rt::RelitEmitting& mark : core::at(*emitting, from)) {
                if (mark.lamp == model) {
                    core::at(*emitting, to).push_back({.vertex = mark.vertex, .lamp = added});
                }
            }
            std::ranges::sort(core::at(*emitting, to), [](const rt::RelitEmitting& a, const rt::RelitEmitting& b) {
                return a.vertex < b.vertex;
            });
            lamps->push_back(copy);
            drawn->push_back(core::at(*drawn, model));
            shown->push_back(core::at(*shown, model));
            emitted->push_back(core::at(*emitted, model));
            own_found->push_back(core::at(*own_found, model));
            ++result.added;
        }
        if (!fixture.unlit.empty() || fixture.instances.size() > 1) {
            get_log("relit bake: fixture %u (%zu copies of mesh %zu's) - %zu lamps on it, %zu with evidence of their own; the "
                    "fixture's light lamp %u's: %s, %.0f lm; %zu copies with no lamp lit by it",
                    id, fixture.instances.size() + fixture.unlit.size(), from, fixture.instances.size(), told.size(), model,
                    rt::fixture_name(static_cast<rt::LampFixture>(fixture_lamp.fixture)).data(),
                    static_cast<double>(fixture_lamp.lumens), fixture.unlit.size());
        }
    }
    get_log("relit bake: identical fixtures (rt_relit.h relit_twin_classes) - %zu fixtures with a lamp on a copy; %zu lamps "
            "without evidence given their fixture's light, %zu copies with no lamp lit as theirs (%zu copies a part of a "
            "fixture lit already)",
            result.fixtures, result.matched, result.added, part_lit);
    return result;
}

// (round NOBIAS - one owner, one energy) A lamp whose surface shows it sends its flux from that surface: its luminance
// is its flux over pi x the area its marked vertices draw (emitting_vertices' `drawn`, x the faces it sends from - round
// EMIT), whatever its kind's or the
// bake's own area said. Before, the luminance was the flux over the area of its own triangles (or its kind's luminance)
// while the store blended it across every triangle its corners touch: the surfaces sent other than their lamps' flux
// (New Orleans' 2122 emitting triangles 27 x their 381 lamps'). Reported: the flux the surfaces would have sent at the
// luminance before against the lamps' own.
// (round EMIT - a surface owns its lamp only if it shows most of it; round NOBIAS's open rule) Returned: the lamps
// whose own surface (a self-lit or textured candidate's triangles) the store can show less than half of (`shown`: the
// marked area, one face, against the lamp's luminous area - rt_relit.h RelitLamp::area): their surface's corners are
// mostly shared with other surfaces, so the few triangles left would show the whole flux - School's line at 4 x 10^6
// cd/m^2, New Orleans' brightest triangle 3.3 x 10^6 after round NOBIAS (a sub-pixel firefly no fixture reaches). Such a
// lamp keeps its analytic light alone (its marks dropped: data_emitters' `surfaced` follows them - one owner).
// (round EMIT2 - flux conserved) L is the flux over pi x `emitted` - the drawn area weighted by the colour as drawn on
// the texels that emit (emitting_vertices) -, so the surface sends the lamp's flux in its texture's pattern. A lamp whose
// surface draws no emitting texel (every texel under its lamp-texel floor) can't send it: its analytic light alone, as
// one shown under half. Reported: the lamps' mean drawn texel (emitted / drawn) - what the luminance was divided by.
inline constexpr double kLeastShownShare = 0.5;
std::vector<uint8_t> drawn_luminances(std::span<rt::RelitLamp> lamps, std::span<const double> drawn,
                                      std::span<const double> shown, std::span<const double> emitted,
                                      std::span<const double> own_found)
{
    constexpr double kPiD = 3.14159265358979323846;
    double before = 0.0;
    double white = 0.0; // (what the surfaces sent with L set as though the texel were white - before round EMIT2)
    double after = 0.0;
    std::size_t lamps_drawn = 0;
    std::size_t too_small = 0;
    std::size_t no_texel = 0;
    std::vector<double> means;
    std::vector<uint8_t> dropped(lamps.size(), 0);
    for (std::size_t li = 0; li < lamps.size() && li < drawn.size() && li < shown.size() && li < emitted.size(); ++li) {
        rt::RelitLamp& lamp = core::at(lamps, li);
        const double area = core::at(drawn, li);
        const double sending = core::at(emitted, li);
        if (!(area > 0.0) || !(lamp.lumens > 0.0F) || !(luma(lamp.light) > 0.0F)) {
            continue;
        }
        // (round LAMPS2) against its own triangles the world's meshes hold (one face, x their lit share) where fewer than
        // its luminous area counts - a lamp's found triangles counted again from another pass or copy aren't surface
        const double own_surface = li < own_found.size() && core::at(own_found, li) > 0.0
                                       ? std::min(core::at(own_found, li), static_cast<double>(lamp.area))
                                       : static_cast<double>(lamp.area);
        if (rt::candidate_kind(lamp.kind) && lamp.area > 0.0F && core::at(shown, li) < kLeastShownShare * own_surface) {
            core::at(dropped, li) = 1;
            ++too_small;
            if (too_small + no_texel <= 24) {
                get_log("relit bake: lamp %zu (%s) at %.0f %.0f %.0f - its surface shows %.4f of its %.4f m^2: none shown",
                        li, rt::fixture_name(static_cast<rt::LampFixture>(lamp.fixture)).data(),
                        static_cast<double>(rt::x_of(lamp.position)), static_cast<double>(rt::y_of(lamp.position)),
                        static_cast<double>(rt::z_of(lamp.position)), core::at(shown, li), static_cast<double>(lamp.area));
            }
            continue;
        }
        if (!(sending > 0.0)) {
            core::at(dropped, li) = 1;
            ++no_texel;
            if (too_small + no_texel <= 24) {
                get_log("relit bake: lamp %zu (%s) at %.0f %.0f %.0f - its surface (%.4f m^2 drawn) has no texel that emits",
                        li, rt::fixture_name(static_cast<rt::LampFixture>(lamp.fixture)).data(),
                        static_cast<double>(rt::x_of(lamp.position)), static_cast<double>(rt::y_of(lamp.position)),
                        static_cast<double>(rt::z_of(lamp.position)), area);
            }
            continue;
        }
        before += kPiD * static_cast<double>(lamp.luminance) * sending;
        white += static_cast<double>(lamp.lumens) * sending / area;
        lamp.luminance = static_cast<float>(static_cast<double>(lamp.lumens) / (kPiD * sending));
        after += static_cast<double>(lamp.lumens);
        means.push_back(sending / area);
        ++lamps_drawn;
    }
    const auto quantile = [&means](double at) {
        if (means.empty()) {
            return 0.0;
        }
        const auto it = means.begin() + static_cast<std::ptrdiff_t>(static_cast<double>(means.size() - 1) * at);
        std::ranges::nth_element(means, it);
        return *it;
    };
    constexpr double kLow = 0.1;
    constexpr double kMiddle = 0.5;
    constexpr double kHigh = 0.9;
    const double low = quantile(kLow);
    const double middle = quantile(kMiddle);
    const double high = quantile(kHigh);
    get_log("relit bake: lamps' surfaces at their flux - %zu lamps shown by their surfaces, %.0f lm from them (at the "
            "luminance their area or kind gave: %.0f lm, x %.2f; with L as though the texel were white: %.0f lm, x %.2f); "
            "their mean drawn texel (L divided by it) 10%% %.3f, median %.3f, 90%% %.3f; %zu lamps' own surfaces shown "
            "under half, %zu with no texel that emits (no surface: no light, a light node at its place)",
            lamps_drawn, after, before, after > 0.0 ? before / after : 0.0, white, after > 0.0 ? white / after : 0.0, low,
            middle, high, too_small, no_texel);
    return dropped;
}
// (round P10, the bake's report) An emitter kind's name.
const char* kind_name(rt::EmitterKind kind)
{
    switch (kind) {
    case rt::EmitterKind::kGlow:
        return "a glow";
    case rt::EmitterKind::kSelfLit:
        return "self-lit";
    case rt::EmitterKind::kPoint:
        return "a point light";
    case rt::EmitterKind::kTextured:
        return "textured";
    }
    return "?";
}


// (round L) Each lamp's luminous area (m^2): its emissive triangles' areas x their lit share (rt_lights.h
// EmitterTriangle::lit_share - a light card's saturated core, a texture's lamp texels, a self-lit triangle whole).
std::vector<float> lamp_areas(std::size_t count)
{
    std::vector<float> out(count, 0.0F);
    const std::shared_ptr<const rt::LevelEmitters> found = rt::level_emitters();
    if (found == nullptr) {
        return out;
    }
    constexpr double kSquareMetresPerUnit = (1.0 / 39.37) * (1.0 / 39.37); // (the world's units are inches)
    for (std::size_t ti = 0; ti < found->triangles.size() && ti < found->triangle_emitter.size(); ++ti) {
        const uint32_t lamp = triangle_lamp(ti);
        if (lamp >= count) {
            continue;
        }
        const rt::EmitterTriangle& triangle = core::at(found->triangles, ti);
        const rt::Vec3 a = std::get<0>(triangle.corners);
        const rt::Vec3 n = rt::cross(rt::minus(std::get<1>(triangle.corners), a), rt::minus(std::get<2>(triangle.corners), a));
        const double area = 0.5 * std::sqrt(static_cast<double>(rt::dot(n, n))) * kSquareMetresPerUnit;
        core::at(out, lamp) += static_cast<float>(area * static_cast<double>(std::clamp(triangle.lit_share, 0.0F, 1.0F)));
    }
    return out;
}

// (round L, the bake report) The lamps by their light's source and fixture, and the lumens per lamp - median, 90th
// percentile, most - with the brightest few (tools/game/relit_bake.ts reads the "lamps by physics" line).
void log_lamp_models(std::span<const rt::RelitLamp> lamps, std::span<const rt::RelitLampTold> told,
                     const rt::LampModelCounts& counts)
{
    std::vector<float> lumens;
    double total = 0.0;
    for (const rt::RelitLamp& lamp : lamps) {
        if (luma(lamp.light) > 0.0F) {
            lumens.push_back(lamp.lumens);
            total += static_cast<double>(lamp.lumens);
        }
    }
    std::ranges::sort(lumens);
    const auto at = [&lumens](double share) {
        return lumens.empty() ? 0.0
                              : static_cast<double>(core::at(lumens, static_cast<std::size_t>(share * static_cast<double>(lumens.size() - 1))));
    };
    std::array<std::size_t, 5> verdicts{};
    for (const rt::RelitLampTold verdict : told) {
        core::at(verdicts, static_cast<std::size_t>(verdict)) += 1;
    }
    get_log("relit bake: lamps by physics - %zu lamps: %zu solved, %zu by their fixture's model (the bake couldn't tell), "
            "%zu implausible solves replaced by the model, %zu by their own surface, %zu not a fixture's size, %zu no "
            "light, %zu of the game's lights (or their heads) by their fixture's model; the bake knew: %zu told, "
            "%zu no edges, %zu off in the bake, %zu dark, %zu run off; fixtures shining: %zu sodium, %zu white street, "
            "%zu tubes, %zu panels, %zu bulbs, %zu neon, %zu signs / windows, %zu high-bays, %zu unknown; lumens per shining lamp: median "
            "%.0f, 90th percentile %.0f, most %.0f; %.0f lm in all; the art's lamp exposure %.3g (from %zu solved lamps; their "
            "quartiles %.3g - %.3g)",
            lamps.size(), core::at(counts.by_source, 1), core::at(counts.by_source, 2), core::at(counts.by_source, 3),
            core::at(counts.by_source, 4), core::at(counts.by_source, 5), core::at(counts.by_source, 0),
            core::at(counts.by_source, 6), core::at(verdicts, 0), core::at(verdicts, 1),
            core::at(verdicts, 2), core::at(verdicts, 3), core::at(verdicts, 4), core::at(counts.by_fixture, 1),
            core::at(counts.by_fixture, 2), core::at(counts.by_fixture, 3), core::at(counts.by_fixture, 4),
            core::at(counts.by_fixture, 5), core::at(counts.by_fixture, 6), core::at(counts.by_fixture, 7),
            core::at(counts.by_fixture, 8), core::at(counts.by_fixture, 0), at(0.5), at(0.9), lumens.empty() ? 0.0 : static_cast<double>(lumens.back()),
            total, counts.exposure, counts.exposure_lamps, counts.exposure_low, counts.exposure_high);
    // the implausible solves, each (a failed measurement replaced by the model)
    std::size_t shown = 0;
    for (std::size_t li = 0; li < lamps.size() && shown < 24; ++li) {
        const rt::RelitLamp& lamp = core::at(lamps, li);
        if (lamp.source != static_cast<uint8_t>(rt::RelitLampSource::kImplausible)) {
            continue;
        }
        ++shown;
        get_log("relit bake: lamp %zu (%s) at %.0f %.0f %.0f: an implausible solve - now %s, %.4f m^2 at %.0f cd/m^2, "
                "%.0f lm, %.0f K",
                li, rt::fixture_name(static_cast<rt::LampFixture>(lamp.fixture)).data(),
                static_cast<double>(rt::x_of(lamp.position)), static_cast<double>(rt::y_of(lamp.position)),
                static_cast<double>(rt::z_of(lamp.position)),
                rt::relit_lamp_source_name(static_cast<rt::RelitLampSource>(lamp.source)),
                static_cast<double>(lamp.area), static_cast<double>(lamp.luminance), static_cast<double>(lamp.lumens),
                static_cast<double>(lamp.kelvin));
    }
}

// (lamp solve check) Each lamp the bake told: its solved light against its fixture - the solved flux, its surface's
// luminance over its luminous area, its kind's ranges, and its pool: the lamp's own light at the vertex it lights most
// (unit and lux) and the light there in all.
void log_told_lamps(std::span<const rt::RelitLamp> solved, std::span<const rt::RelitLamp> lamps,
                    std::span<const rt::RelitLampTold> told, std::span<const float> areas,
                    const rt::RelitLampLinks& links, std::span<const rt::RelitVertices> light, double unit_lux)
{
    std::vector<float> most(lamps.size(), 0.0F);
    std::vector<float> there(lamps.size(), 0.0F);
    for (std::size_t mi = 0; mi < links.size() && mi < light.size(); ++mi) {
        const rt::RelitMeshLinks& mesh_links = core::at(links, mi);
        const rt::RelitVertices& vertices = core::at(light, mi);
        for (std::size_t vi = 0; vi < vertices.size() && vi + 1 < mesh_links.first.size(); ++vi) {
            for (uint32_t k = core::at(mesh_links.first, vi); k < core::at(mesh_links.first, vi + 1); ++k) {
                const rt::RelitLampLink& link = core::at(mesh_links.links, k);
                if (link.lamp < solved.size()) {
                    const float mine = luma(core::at(solved, link.lamp).light) * link.weight;
                    if (mine > core::at(most, link.lamp)) {
                        core::at(most, link.lamp) = mine;
                        core::at(there, link.lamp) = luma(core::at(vertices, vi).lamp);
                    }
                }
            }
        }
    }
    std::size_t shown = 0;
    for (std::size_t li = 0; li < lamps.size() && li < solved.size() && li < told.size() && shown < 40; ++li) {
        if (core::at(told, li) != rt::RelitLampTold::kSolved) {
            continue;
        }
        ++shown;
        rt::RelitLamp measured = core::at(solved, li);
        rt::relit_lamp_photometry(&measured, unit_lux);
        const rt::RelitLamp& lamp = core::at(lamps, li);
        const rt::FixtureValues& values = rt::fixture_values(static_cast<rt::LampFixture>(lamp.fixture));
        const double area = li < areas.size() ? static_cast<double>(core::at(areas, li)) : 0.0;
        const double luminance = area > 0.0 ? static_cast<double>(measured.lumens) / (3.14159265358979 * area) : 0.0;
        get_log("relit bake: told lamp %zu (%s, kind %u shape %u, core %.0f half %.0f) - solved %.4f in the unit: %.0f cd, "
                "%.0f lm; luminous area %.4f m^2 -> %.0f cd/m^2 (its kind's %.0f - %.0f cd/m^2, %.0f - %.0f lm, %.4f - "
                "%.2f m^2); its pool at most %.4f of the unit (%.0f lux), the lamps' light there %.4f; now %s, %.0f lm",
                li, rt::fixture_name(static_cast<rt::LampFixture>(lamp.fixture)).data(), static_cast<unsigned>(lamp.kind),
                static_cast<unsigned>(lamp.shape), static_cast<double>(lamp.core), static_cast<double>(lamp.half_length),
                static_cast<double>(luma(measured.light)), static_cast<double>(measured.candela),
                static_cast<double>(measured.lumens), area, luminance, static_cast<double>(values.least),
                static_cast<double>(values.most), static_cast<double>(values.least_lumens),
                static_cast<double>(values.most_lumens), static_cast<double>(values.least_area),
                static_cast<double>(values.most_area), static_cast<double>(core::at(most, li)),
                static_cast<double>(core::at(most, li)) * unit_lux, static_cast<double>(core::at(there, li)),
                rt::relit_lamp_source_name(static_cast<rt::RelitLampSource>(lamp.source)),
                static_cast<double>(lamp.lumens));
    }
    // the shining tubes: where they are (roofed or not), what they are, their source
    std::size_t tubes = 0;
    for (std::size_t li = 0; li < lamps.size() && li < told.size() && tubes < 30; ++li) {
        const rt::RelitLamp& lamp = core::at(lamps, li);
        if (lamp.fixture != static_cast<uint8_t>(rt::LampFixture::kTube) || !(luma(lamp.light) > 0.0F)) {
            continue;
        }
        ++tubes;
        get_log("relit bake: tube %zu at %.0f %.0f %.0f (kind %u, half %.0f, core %.0f, sky switch %.4f%s) - %s; told %u; "
                "luminous area %.4f m^2, %.0f lm, %.0f K",
                li, static_cast<double>(rt::x_of(lamp.position)), static_cast<double>(rt::y_of(lamp.position)),
                static_cast<double>(rt::z_of(lamp.position)), static_cast<unsigned>(lamp.kind),
                static_cast<double>(lamp.half_length), static_cast<double>(lamp.core), static_cast<double>(lamp.switch_sky),
                lamp.switch_sky >= 0.5F * rt::kLampAlwaysOn ? " - roofed" : "",
                rt::relit_lamp_source_name(static_cast<rt::RelitLampSource>(lamp.source)),
                static_cast<unsigned>(core::at(told, li)), li < areas.size() ? static_cast<double>(core::at(areas, li)) : 0.0,
                static_cast<double>(lamp.lumens), static_cast<double>(lamp.kelvin));
    }
    // and the lamps given no light: their kind, verdict, fixture and luminous area
    std::array<std::array<std::size_t, 5>, 8> none{}; // [kind][verdict]
    std::size_t listed = 0;
    for (std::size_t li = 0; li < lamps.size() && li < told.size(); ++li) {
        const rt::RelitLamp& lamp = core::at(lamps, li);
        const auto source = static_cast<rt::RelitLampSource>(lamp.source);
        if (source != rt::RelitLampSource::kNone && source != rt::RelitLampSource::kNotAFixture) {
            continue;
        }
        const auto kind = std::min<std::size_t>(static_cast<std::size_t>(lamp.kind), 7);
        core::at(core::at(none, kind), static_cast<std::size_t>(core::at(told, li))) += 1;
        if (listed < 40) {
            ++listed;
            get_log("relit bake: dark lamp %zu (%s, kind %u shape %u, core %.0f half %.0f, sky switch %.4f) - %s; told %u; "
                    "luminous area %.4f m^2 (its kind's %.4f - %.2f)",
                    li, rt::fixture_name(static_cast<rt::LampFixture>(lamp.fixture)).data(),
                    static_cast<unsigned>(lamp.kind), static_cast<unsigned>(lamp.shape), static_cast<double>(lamp.core),
                    static_cast<double>(lamp.half_length), static_cast<double>(lamp.switch_sky),
                    rt::relit_lamp_source_name(source), static_cast<unsigned>(core::at(told, li)),
                    li < areas.size() ? static_cast<double>(core::at(areas, li)) : 0.0,
                    static_cast<double>(rt::fixture_values(static_cast<rt::LampFixture>(lamp.fixture)).least_area),
                    static_cast<double>(rt::fixture_values(static_cast<rt::LampFixture>(lamp.fixture)).most_area));
        }
    }
    // (round indoor lamps) every lamp, one line each: where it is, what it is and what became of it
    std::vector<std::size_t> linked(lamps.size(), 0);
    for (const rt::RelitMeshLinks& mesh_links : links) {
        for (const rt::RelitLampLink& link : mesh_links.links) {
            if (link.lamp < linked.size()) {
                core::at(linked, link.lamp) += 1;
            }
        }
    }
    for (std::size_t li = 0; li < lamps.size() && li < told.size(); ++li) {
        const rt::RelitLamp& lamp = core::at(lamps, li);
        get_log("relit bake: list %zu kind %u shape %u axis %.2f %.2f %.2f links %zu at %.0f %.0f %.0f core %.0f half %.0f - "
                "told %u, switch %s, %s, %s, area %.4f m^2, %.0f lm%s%s",
                li, static_cast<unsigned>(lamp.kind), static_cast<unsigned>(lamp.shape),
                static_cast<double>(rt::x_of(lamp.axis)), static_cast<double>(rt::y_of(lamp.axis)),
                static_cast<double>(rt::z_of(lamp.axis)), core::at(linked, li),
                static_cast<double>(rt::x_of(lamp.position)), static_cast<double>(rt::y_of(lamp.position)),
                static_cast<double>(rt::z_of(lamp.position)), static_cast<double>(lamp.core),
                static_cast<double>(lamp.half_length), static_cast<unsigned>(core::at(told, li)),
                lamp.switch_sky >= 0.5F * rt::kLampAlwaysOn ? "roofed" : text::format("%.4f", static_cast<double>(lamp.switch_sky)).c_str(),
                rt::fixture_name(static_cast<rt::LampFixture>(lamp.fixture)).data(),
                rt::relit_lamp_source_name(static_cast<rt::RelitLampSource>(lamp.source)),
                li < areas.size() ? static_cast<double>(core::at(areas, li)) : 0.0, static_cast<double>(lamp.lumens),
                lamp.game_light != 0U ? text::format(" - the game's light %08x (%.2f on in the bake)%s", lamp.game_light,
                                                     static_cast<double>(lamp.game_on),
                                                     lamp.other_state ? ", another state's surface" : "")
                                            .c_str()
                : lamp.other_state ? " - another state's surface"
                                   : "",
                text::format(" [%s%s%s%s pools %zu (%.0f lm) glare %.2f m^2 card %.2f m^2; reach %.0f, light %.4g %.4g %.4g]",
                             lamp.unshaded ? "unshaded " : "", lamp.drawn_lit ? "drawn-lit " : "",
                             lamp.marked ? "marked " : "", lamp.on_fitting ? "on-fitting" : "", lamp.pools.size(),
                             static_cast<double>(lamp.pool_lumens), static_cast<double>(lamp.glare),
                             static_cast<double>(lamp.card_area), static_cast<double>(lamp.reach),
                             static_cast<double>(std::get<0>(lamp.light)), static_cast<double>(std::get<1>(lamp.light)),
                             static_cast<double>(std::get<2>(lamp.light)))
                    .c_str());
    }
    for (std::size_t kind = 0; kind < none.size(); ++kind) {
        const std::array<std::size_t, 5>& row = core::at(none, kind);
        if (row[0] + row[1] + row[2] + row[3] + row[4] > 0) {
            get_log("relit bake: dark lamps of kind %zu by verdict - solved %zu, no edges %zu, off in the bake %zu, dark "
                    "%zu, run off %zu",
                    kind, row[0], row[1], row[2], row[3], row[4]);
        }
    }
}

// (round A2) The median share of the sky the level's upward faces see (their traced K): under kRelitIndoorSky the
// level is roofed - indoors. The level's own surfaces' vertices (rt_relit.h relit_baked_vertex: not the water's grid or
// the smoothing's made ones - a grid's density would outvote the rest).
float open_sky(std::span<const rt::RelitMesh> meshes, std::span<const rt::RelitVertices> light)
{
    constexpr float kUpward = 0.7F;
    std::vector<float> open;
    for (std::size_t mi = 0; mi < meshes.size() && mi < light.size(); ++mi) {
        const rt::RelitVertices& vertices = core::at(light, mi);
        for (std::size_t vi = 0; vi < vertices.size(); ++vi) {
            const rt::RelitVertex& vertex = core::at(vertices, vi);
            if (vertex.used && rt::relit_baked_vertex(core::at(meshes, mi), vi) && rt::y_of(vertex.normal) >= kUpward) {
                open.push_back(vertex.sky);
            }
        }
    }
    if (open.empty()) {
        return 0.0F;
    }
    const auto middle = open.begin() + static_cast<std::ptrdiff_t>(open.size() / 2);
    std::ranges::nth_element(open, middle);
    return *middle;
}

// (reported - the evidence the fit's light colours come from) The bake's colours on the open upward faces (K at least a
// half) in the rays' sun and in their shade: each group's median per channel (light: rt_relit.h colour_light), the
// traced bounce's there, and their count.
void log_open_colours(std::span<const rt::RelitMesh> meshes, std::span<const rt::RelitVertices> light)
{
    constexpr float kUpward = 0.7F;
    constexpr float kOpen = 0.5F;
    constexpr float kSunlit = 0.9F;
    constexpr float kShaded = 0.1F;
    std::array<std::array<std::vector<float>, 3>, 2> colours;
    std::array<std::array<std::vector<float>, 3>, 2> bounces;
    for (std::size_t mi = 0; mi < meshes.size() && mi < light.size(); ++mi) {
        const rt::RelitMesh& mesh = core::at(meshes, mi);
        const rt::RelitVertices& vertices = core::at(light, mi);
        for (std::size_t vi = 0; vi < vertices.size() && vi < mesh.colours.size(); ++vi) {
            const rt::RelitVertex& vertex = core::at(vertices, vi);
            if (!vertex.used || !rt::relit_baked_vertex(mesh, vi) || rt::y_of(vertex.normal) < kUpward ||
                vertex.sky < kOpen || (vertex.sun > kShaded && vertex.sun < kSunlit)) {
                continue;
            }
            const std::size_t group = vertex.sun >= kSunlit ? 0 : 1;
            const rt::Rgbf colour = rt::colour_light(core::at(mesh.colours, vi));
            for (std::size_t ch = 0; ch < 3; ++ch) {
                core::at(core::at(colours, group), ch).push_back(core::at(colour, ch));
                core::at(core::at(bounces, group), ch).push_back(core::at(vertex.bounce, ch));
            }
        }
    }
    const auto median = [](std::vector<float>* values) {
        if (values->empty()) {
            return 0.0;
        }
        const auto middle = values->begin() + static_cast<std::ptrdiff_t>(values->size() / 2);
        std::ranges::nth_element(*values, middle);
        return static_cast<double>(*middle);
    };
    std::array<std::array<double, 3>, 2> y{};
    std::array<std::array<double, 3>, 2> b{};
    for (std::size_t group = 0; group < 2; ++group) {
        for (std::size_t ch = 0; ch < 3; ++ch) {
            core::at(core::at(y, group), ch) = median(&core::at(core::at(colours, group), ch));
            core::at(core::at(b, group), ch) = median(&core::at(core::at(bounces, group), ch));
        }
    }
    get_log("relit bake: the open upward faces - in the sun (%zu) colours %.3f %.3f %.3f, bounce %.3f %.3f %.3f; in the "
            "shade (%zu) colours %.3f %.3f %.3f, bounce %.3f %.3f %.3f",
            core::at(colours, 0).front().size(), std::get<0>(std::get<0>(y)), std::get<1>(std::get<0>(y)),
            std::get<2>(std::get<0>(y)), std::get<0>(std::get<0>(b)), std::get<1>(std::get<0>(b)),
            std::get<2>(std::get<0>(b)), core::at(colours, 1).front().size(), std::get<0>(std::get<1>(y)),
            std::get<1>(std::get<1>(y)), std::get<2>(std::get<1>(y)), std::get<0>(std::get<1>(b)),
            std::get<1>(std::get<1>(b)), std::get<2>(std::get<1>(b)));
}

// (round light cards - engine/gfx/light_cards.h) The bake's evidence of each surface's light: its vertex colours plus
// the light of the original's light cards laid on it (a floor's light pool drawn as a card over vertex colours the bake
// left dark - Training's lower floor); a card itself is no surface - its colours no surface's light (left out of the fit:
// black).
std::vector<std::pair<uint32_t, uint32_t>> put_card_light(std::span<rt::RelitMesh> meshes,
                                                          std::span<const uint8_t> card_meshes, float facing)
{
    std::vector<std::pair<uint32_t, uint32_t>> given; // (reported: the vertices given a card's light)
    const std::shared_ptr<const rt::LevelEmitters> found = rt::level_emitters();
    std::size_t card_vertices = 0;
    for (std::size_t mi = 0; mi < meshes.size() && mi < card_meshes.size(); ++mi) {
        if (core::at(card_meshes, mi) != 0) {
            rt::RelitMesh& mesh = core::at(meshes, mi);
            card_vertices += mesh.colours.size();
            std::ranges::fill(mesh.colours, 0U);
        }
    }
    if (found == nullptr || found->cards == nullptr) {
        get_log("relit bake: light cards - none read (%zu card vertices left out of the fit)", card_vertices);
        return given;
    }
    std::vector<rt::RelitVertices> normals(meshes.size());
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        rt::relit_normals(core::at(meshes, mi), facing, &core::at(normals, mi));
    }
    rt::CardReport report;
    const std::vector<std::vector<rt::Rgbf>> added =
        rt::card_light_on_surfaces(meshes, normals, card_meshes, *found->cards, facing, &report);
    for (std::size_t mi = 0; mi < meshes.size() && mi < added.size(); ++mi) {
        rt::RelitMesh& mesh = core::at(meshes, mi);
        const std::vector<rt::Rgbf>& light = core::at(added, mi);
        for (std::size_t vi = 0; vi < light.size() && vi < mesh.colours.size(); ++vi) {
            if (core::at(light, vi) != rt::Rgbf{}) {
                core::at(mesh.colours, vi) = rt::colour_with_light(core::at(mesh.colours, vi), core::at(light, vi));
                given.emplace_back(static_cast<uint32_t>(mi), static_cast<uint32_t>(vi));
            }
        }
    }
    get_log("relit bake: light cards - %zu card triangles (%zu textures; %zu card vertices left out of the fit), %zu lying "
            "on a surface: %zu surface vertices given their light (mean %.3f, display-referred: 1 a byte of 128); %zu "
            "vertices under a parallel card %.0f - %.0f units off (not on it)",
            report.cards, found->cards->images.size(), card_vertices, report.on_surface, report.vertices, report.light,
            report.near_misses, static_cast<double>(rt::kCardOnSurface), static_cast<double>(rt::kCardOnSurface * rt::kCardNearMiss));
    constexpr std::size_t kShown = 40;
    std::size_t shown = 0;
    for (const rt::CardSeen& seen : report.seen) {
        if (shown++ >= kShown) {
            break;
        }
        get_log("relit bake: light card mesh %u at %.0f %.0f %.0f - %.0f square units, facing up %.2f; %zu triangles on a "
                "surface, the nearest surface vertex under it %s%.1f units off",
                seen.mesh, static_cast<double>(rt::x_of(seen.centre)), static_cast<double>(rt::y_of(seen.centre)),
                static_cast<double>(rt::z_of(seen.centre)), static_cast<double>(seen.area), static_cast<double>(seen.up),
                seen.lying, seen.nearest < std::numeric_limits<float>::max() ? "" : "(none) ",
                seen.nearest < std::numeric_limits<float>::max() ? static_cast<double>(seen.nearest) : 0.0);
    }
    return given;
}

// (round light cards, reported) The surfaces the cards' light was put on, after the fit: their colours as baked and with
// the cards (luma, decoded: the fit's unit), their tints (albedos), sky share, bounce and lamps' light (the global unit).
void log_card_surfaces(std::span<const rt::RelitMesh> meshes, std::span<const rt::RelitVertices> light,
                       std::span<const std::pair<uint32_t, uint32_t>> given, std::span<const uint32_t> before)
{
    if (given.empty()) {
        return;
    }
    double baked = 0.0;
    double with_cards = 0.0;
    double tint = 0.0;
    double sky = 0.0;
    double bounce = 0.0;
    double lamp = 0.0;
    std::size_t lamp_lit = 0;
    for (std::size_t k = 0; k < given.size(); ++k) {
        const auto& [mi, vi] = core::at(given, k);
        const rt::RelitVertex& vertex = core::at(core::at(light, mi), vi);
        baked += luma(rt::colour_light(core::at(before, k)));
        with_cards += luma(rt::colour_light(core::at(core::at(meshes, mi).colours, vi)));
        tint += luma(vertex.tint);
        sky += vertex.sky;
        bounce += luma(vertex.bounce);
        lamp += luma(vertex.lamp);
        lamp_lit += luma(vertex.lamp) > 0.0F ? 1 : 0;
    }
    const auto n = static_cast<double>(given.size());
    get_log("relit bake: the surfaces under the light cards (%zu vertices), means - their light as baked %.4f, with the cards "
            "%.4f; their albedos %.3f, sky share %.3f, bounce %.5f, lamps' light %.6f (%zu of them lit by a lamp)",
            given.size(), baked / n, with_cards / n, tint / n, sky / n, bounce / n, lamp / n, lamp_lit);
}

// (round light cards, reported - the art's light cones) Each blended mesh against the lamps round it: how well it is a
// cone or frustum hanging from one (light_cards.h cone_fit, the best of the lamps within kConeReach of it) - the evidence a
// light-cone card would be told by.
void log_cones(std::span<const rt::RelitMesh> meshes, std::span<const uint8_t> blended, std::span<const rt::RelitLamp> lamps)
{
    constexpr float kConeReach = 1500.0F;
    constexpr float kConeMisfit = 0.25F;
    constexpr float kConeGap = 120.0F;
    constexpr float kConeOpening = 1.5F;
    constexpr float kConeWalls = 0.9F;
    constexpr std::size_t kShown = 40;
    std::size_t looked = 0;
    std::size_t cones = 0;
    for (std::size_t mi = 0; mi < meshes.size() && mi < blended.size(); ++mi) {
        const rt::RelitMesh& mesh = core::at(meshes, mi);
        if (core::at(blended, mi) == 0 || mesh.positions.size() < 3) {
            continue;
        }
        ++looked;
        rt::Vec3 mean{};
        for (const rt::Vec3& p : mesh.positions) {
            mean = rt::plus(mean, p);
        }
        mean = rt::scaled(mean, 1.0F / static_cast<float>(mesh.positions.size()));
        std::size_t best = lamps.size();
        rt::ConeFit best_fit;
        for (std::size_t li = 0; li < lamps.size(); ++li) {
            const rt::Vec3 d = rt::minus(core::at(lamps, li).position, mean);
            if (rt::dot(d, d) > kConeReach * kConeReach) {
                continue;
            }
            // (a line lamp - a tube, a troffer - hangs a cone from its nearest point)
            const rt::RelitLamp& lamp = core::at(lamps, li);
            rt::Vec3 apex = lamp.position;
            if (lamp.shape == rt::EmitterShape::kLine && lamp.half_length > 0.0F) {
                const float along = std::clamp(rt::dot(rt::minus(mean, lamp.position), lamp.axis), -lamp.half_length, lamp.half_length);
                apex = rt::plus(lamp.position, rt::scaled(lamp.axis, along));
            }
            const rt::ConeFit fit = rt::cone_fit(mesh, apex);
            if (!fit.fitted || !(fit.from > 0.0F) || !(fit.radius_far > kConeOpening * fit.radius_near) ||
                fit.residual > kConeMisfit || fit.gap_degrees > kConeGap || fit.walls < kConeWalls ||
                fit.from > fit.radius_far) {
                continue;
            }
            if (best == lamps.size() || fit.residual < best_fit.residual) {
                best = li;
                best_fit = fit;
            }
        }
        if (best == lamps.size()) {
            continue;
        }
        ++cones;
        if (cones <= kShown) {
            const rt::RelitLamp& lamp = core::at(lamps, best);
            uint32_t low = 0xFFFFFFFFU;
            uint32_t high = 0;
            for (const uint32_t colour : mesh.colours) {
                low = std::min(low, colour & 0xFFFFFFU);
                high = std::max(high, colour & 0xFFFFFFU);
            }
            get_log("relit bake: a cone-shaped blended mesh %u (%zu vertices, colours %06x - %06x) at %.0f %.0f %.0f from lamp "
                    "%zu (kind %u, %s) at %.0f %.0f %.0f - along its axis %.0f - %.0f, radius %.0f - %.0f, misfit %.3f, its "
                    "widest gap round the axis %.0f degrees, walls %.2f",
                    mesh.id, mesh.positions.size(), low, high, static_cast<double>(rt::x_of(mean)),
                    static_cast<double>(rt::y_of(mean)), static_cast<double>(rt::z_of(mean)), best,
                    static_cast<unsigned>(lamp.kind), rt::relit_lamp_source_name(static_cast<rt::RelitLampSource>(lamp.source)),
                    static_cast<double>(rt::x_of(lamp.position)), static_cast<double>(rt::y_of(lamp.position)),
                    static_cast<double>(rt::z_of(lamp.position)), static_cast<double>(best_fit.from),
                    static_cast<double>(best_fit.to), static_cast<double>(best_fit.radius_near),
                    static_cast<double>(best_fit.radius_far), static_cast<double>(best_fit.residual),
                    static_cast<double>(best_fit.gap_degrees), static_cast<double>(best_fit.walls));
        }
    }
    get_log("relit bake: light cones (reported) - %zu blended meshes looked at, %zu cone-shaped round a lamp", looked, cones);
}
// (round light cards, reported - the global unit's evidence; round bounce unit: the fit's anchor) The bounce against the
// bake where the bake's light can only be bounced light (rt_relit.h relit_bounce_evidence: under kRelitEnclosedSky of
// the sky, none of the sun, no listed lamp) - the quartiles of their colour over their traced bounce B (luma) - and what
// the fit made of it (round bounce unit 2: g and the bake's floor fitted - rt_relit.h kRelitLeastBounceEvidence)
// against the edges' own g and the raw medians, and the factor on the daylight. Also the medians of every lit vertex's
// colour, B and K.
void log_bounce_evidence(std::span<const rt::RelitMesh> meshes, std::span<const rt::RelitVertices> light,
                         const rt::RelitModel& model)
{
    constexpr float kLeastLight = 1.0F / 128.0F;
    std::vector<float> colours;
    std::vector<float> bounces;
    std::vector<float> skies;
    for (std::size_t mi = 0; mi < meshes.size() && mi < light.size(); ++mi) {
        const rt::RelitMesh& mesh = core::at(meshes, mi);
        const rt::RelitVertices& vertices = core::at(light, mi);
        for (std::size_t vi = 0; vi < vertices.size() && vi < mesh.colours.size(); ++vi) {
            const rt::RelitVertex& vertex = core::at(vertices, vi);
            const float y = luma(rt::colour_light(core::at(mesh.colours, vi)));
            if (!vertex.used || y < kLeastLight) {
                continue;
            }
            colours.push_back(y);
            bounces.push_back(luma(vertex.bounce));
            skies.push_back(vertex.sky);
        }
    }
    const auto median = [](std::vector<float>* values) {
        if (values->empty()) {
            return 0.0F;
        }
        const auto at = values->begin() + static_cast<std::ptrdiff_t>((values->size() - 1) / 2);
        std::ranges::nth_element(*values, at);
        return *at;
    };
    const rt::RelitBounceEvidence evidence = rt::relit_bounce_evidence(meshes, light);
    get_log("relit bake: the bounce's evidence - %zu enclosed vertices (sky under %.2f, no sun, no listed lamp): their "
            "colour over their bounce %.3f / %.3f / %.3f (quartiles); every lit vertex's medians - colour %.3f, bounce "
            "%.3f, sky share %.3f",
            evidence.vertices, static_cast<double>(rt::kRelitEnclosedSky), static_cast<double>(evidence.low),
            static_cast<double>(evidence.median), static_cast<double>(evidence.high),
            static_cast<double>(median(&colours)), static_cast<double>(median(&bounces)),
            static_cast<double>(median(&skies)));
    // the sky over the bounce in the unit is b / g: the anchor moved it by the daylight's factor x the edges' g over the
    // measured one
    const float moved = model.bounce_anchored && model.bounce_measured > 0.0F
                            ? model.daylight_scale * model.bounce_edges / model.bounce_measured
                            : 1.0F;
    get_log("relit bake: the bounce's strength - %s (%zu vertices of the evidence, at least %zu): the bounce g %.3f and "
            "the bake's floor %.4f %.4f %.4f fitted (t (g B + A), the least absolute log residual; %zu left out brighter "
            "than the fit by %.0f of its spread - unexplained, %zu whose colour the sky's leak explains); the edges' own "
            "g %.3f, the median of colour over B %.3f (with the floor in it), of (colour less the sky's leak) over B %.3f; "
            "the daylight x %.3f against it; the daylight over the bounce x %.3f of the edges' fit (the daylight's factor "
            "told over every lit vertex %.3f, over the daylit ones no listed lamp reaches %.3f); %zu vertices at the "
            "bake's clamp (bounds, not measures); the sun %.3f measured at %zu vertices (the edges' %.3f), the sky %.3f at %zu (the "
            "edges' %.3f) - fewer than %zu: the edges' kept",
            model.bounce_anchored ? "the bake's own measure" : "the edges' (too little evidence)", model.bounce_evidence,
            rt::kRelitLeastBounceEvidence, static_cast<double>(luma(model.bounce)),
            static_cast<double>(std::get<0>(model.floor)), static_cast<double>(std::get<1>(model.floor)),
            static_cast<double>(std::get<2>(model.floor)), model.bounce_unexplained,
            static_cast<double>(rt::kRelitUnexplained), model.bounce_leak_only, static_cast<double>(model.bounce_edges),
            static_cast<double>(model.bounce_ratio_median), static_cast<double>(model.bounce_leakless_median),
            static_cast<double>(model.daylight_scale), static_cast<double>(moved),
            static_cast<double>(model.daylight_scale_all), static_cast<double>(model.daylight_scale_lamp_free),
            model.clamped, static_cast<double>(luma(model.sun)), model.sun_seen, static_cast<double>(model.sun_edges),
            static_cast<double>(luma(model.sky)), model.sky_seen, static_cast<double>(model.sky_edges),
            rt::kRelitLeastBounceEvidence);
}

// (round LAMPS2 - no fitted lights) A lamp lights from its surface (its emitting vertices: the triangles a path tracer
// samples - ReSTIR DI's mesh lights) or not at all; the one exception is a light node the artists placed (rule 4), which
// stays a small light at its authored place when no fixture it took shows it. Every other lamp with no surface that
// emits - a light card with no fitting drawn lit, a candidate whose surface's corners are all shared, one with no
// emitting texel - lights nothing: before, each kept an analytic light at its fitted place (a card's centre, a mount
// over a pool, the middle of a few texels), often inside the geometry round it or a few units off a wall.
void no_fitted_lights(std::span<rt::RelitLamp> lamps, std::span<const std::vector<rt::RelitEmitting>> emitting,
                      double unit_lux)
{
    std::vector<uint8_t> surfaced(lamps.size(), 0);
    for (const std::vector<rt::RelitEmitting>& marks : emitting) {
        for (const rt::RelitEmitting& mark : marks) {
            if (mark.lamp < surfaced.size()) {
                core::at(surfaced, mark.lamp) = 1;
            }
        }
    }
    std::size_t authored = 0;
    std::size_t back_at_node = 0;
    std::size_t dark = 0;
    for (std::size_t li = 0; li < lamps.size(); ++li) {
        rt::RelitLamp& lamp = core::at(lamps, li);
        if (core::at(surfaced, li) != 0 || !(luma(lamp.light) > 0.0F)) {
            continue;
        }
        if (lamp.game_light == 0U) {
            if (dark < 32) {
                get_log("relit bake: lamp %zu (%s, kind %u, %s) at %.0f %.0f %.0f - %.0f lm with no surface that emits: dark",
                        li, rt::fixture_name(static_cast<rt::LampFixture>(lamp.fixture)).data(),
                        static_cast<unsigned>(lamp.kind), rt::relit_lamp_source_name(static_cast<rt::RelitLampSource>(lamp.source)),
                        static_cast<double>(rt::x_of(lamp.position)), static_cast<double>(rt::y_of(lamp.position)),
                        static_cast<double>(rt::z_of(lamp.position)), static_cast<double>(lamp.lumens));
            }
            lamp.light = {};
            lamp.source = static_cast<uint8_t>(rt::RelitLampSource::kNotAFixture);
            ++dark;
            continue;
        }
        if (lamp.kind == rt::EmitterKind::kPoint && !lamp.on_fitting) {
            ++authored;
            continue;
        }
        // (a head that shows nothing: its light node where the artists placed it, a small light of the same flux)
        const float lumens = lamp.lumens;
        lamp.position = lamp.node_at;
        lamp.on_fitting = false;
        lamp.kind = rt::EmitterKind::kPoint;
        lamp.shape = rt::EmitterShape::kPoint;
        lamp.axis = {0.0F, 1.0F, 0.0F};
        lamp.half_length = 0.0F;
        lamp.size = 0.0F;
        lamp.core = rt::point_core(lamp.reach);
        const float intensity = rt::relit_lamp_intensity_for(lamp, lumens, unit_lux);
        if (light_luma(lamp.light) > 0.0F && intensity > 0.0F) {
            lamp.light = rt::scaled(lamp.light, intensity / light_luma(lamp.light));
        }
        rt::relit_lamp_photometry(&lamp, unit_lux);
        ++back_at_node;
    }
    get_log("relit bake: lamps with no surface that emits - %zu light nodes at their authored place, %zu fixtures' heads "
            "showing nothing back at their light node's place, %zu others dark (no fitted light)",
            authored, back_at_node, dark);
}

// (round LAMPS3 - the energy measured) The light the level's lamps add against the bake's evidence of it, per level, in
// the bake's own colours: at each of the bake's vertices the bake's light less the fit's sun, sky and floor (what its
// lamps put there, directly and bounced - a lamp-lit hall's bounce term is its lamps' light again) against our lamps' L and
// its first bounce (traced: the lamps alone), x the fit's bounce coefficient over the art's lamp exposure (the physical
// lamps in the bake's colours - rt_relit.h relit_to_unit, relit_lamp_models). Reported: the sums' ratio, and the vertices'
// ratios (where both are lit) at their quartiles - the spread one lamp's pool shows against the next. Only where the lamps
// were on at the bake's time (`on`: the share of their flux) is it evidence. And the direct light alone: the bake's less
// its fit's bounce term too (`bake_bounce`: g B per vertex, luma, the bake's colours - what the fit told as reflected;
// a gain over 1 there is the art's fill, no lamp's) against our L.
void lamp_energy(std::span<const rt::RelitMesh> meshes, std::span<const rt::RelitVertices> light,
                 std::span<const rt::RelitLamp> lamps, std::span<const float> on, const rt::RelitModel& bake,
                 const rt::RelitModel& unit, std::span<const std::vector<float>> bake_bounce,
                 const rt::LampModelCounts& exposure, rt::RayTracing& tracer, const rt::RelitParams& params)
{
    double flux = 0.0;
    double flux_on = 0.0;
    for (std::size_t li = 0; li < lamps.size(); ++li) {
        flux += static_cast<double>(core::at(lamps, li).lumens);
        flux_on += static_cast<double>(core::at(lamps, li).lumens) * (li < on.size() ? static_cast<double>(core::at(on, li)) : 0.0);
    }
    if (!bake.valid || !(unit.lamp_exposure > 0.0F) || !(unit.albedo_scale > 0.0F)) {
        get_log("relit bake: the lamps' energy against the bake's - not measured (%s)",
                !bake.valid ? "no model" : "the art's lamp exposure untold");
        return;
    }
    // (our lamps' first bounce: the lamps' light alone, received, traced to every vertex)
    std::vector<rt::RelitMesh> lit(meshes.begin(), meshes.end());
    for (std::size_t mi = 0; mi < lit.size() && mi < light.size(); ++mi) {
        rt::RelitMesh& mesh = core::at(lit, mi);
        const rt::RelitVertices& vertices = core::at(light, mi);
        mesh.light.assign(mesh.positions.size(), rt::Rgbf{});
        for (std::size_t vi = 0; vi < mesh.light.size() && vi < vertices.size(); ++vi) {
            core::at(mesh.light, vi) = core::at(vertices, vi).lamp;
        }
    }
    std::vector<rt::RelitVertices> bounced(light.begin(), light.end());
    rt::RelitParams again = params;
    again.keep_sky = true;
    rt::RelitStats stats;
    rt::trace_relit_sky(lit, {}, again, tracer, &bounced, &stats);
    const double to_bake = static_cast<double>(unit.albedo_scale) / static_cast<double>(unit.lamp_exposure);
    double ours_sum = 0.0;
    double bake_sum = 0.0;
    double ours_direct = 0.0;
    double bake_direct = 0.0;
    std::vector<double> ratios;
    std::size_t counted = 0;
    // (round LAMPS4 - where the bake's lamp light is that ours doesn't explain) the bake's light less ours per cell of
    // kPlaceCell units, summed, and the cells' place (the vertices' mean): the places a lamp is missing
    constexpr float kPlaceCell = 160.0F; // (4 m)
    struct Place {
        double unexplained = 0.0;
        double bake = 0.0;
        double ours = 0.0;
        std::array<double, 3> at{};
        double weight = 0.0;
    };
    std::unordered_map<uint64_t, Place> places;
    for (std::size_t mi = 0; mi < meshes.size() && mi < light.size(); ++mi) {
        const rt::RelitMesh& mesh = core::at(meshes, mi);
        const rt::RelitVertices& vertices = core::at(light, mi);
        for (std::size_t vi = 0; vi < vertices.size() && vi < mesh.colours.size(); ++vi) {
            const rt::RelitVertex& vertex = core::at(vertices, vi);
            if (!vertex.used || !rt::relit_baked_vertex(mesh, vi)) {
                continue;
            }
            const float sun = vertex.sun_baked * std::max(0.0F, rt::dot(vertex.normal, bake.toward));
            const double daylight = static_cast<double>((luma(bake.sun) * sun) + (luma(bake.sky) * vertex.sky) + luma(bake.floor));
            const double bake_lamps = std::max(0.0, static_cast<double>(luma(rt::colour_light(core::at(mesh.colours, vi)))) - daylight);
            const double ours =
                static_cast<double>(luma(rt::plus(vertex.lamp, core::at(core::at(bounced, mi), vi).bounce))) * to_bake;
            if (!(bake_lamps > 0.0) && !(ours > 0.0)) {
                continue;
            }
            ++counted;
            bake_sum += bake_lamps;
            ours_sum += ours;
            const float reflected = mi < bake_bounce.size() && vi < core::at(bake_bounce, mi).size()
                                        ? core::at(core::at(bake_bounce, mi), vi)
                                        : 0.0F;
            bake_direct += std::max(0.0, bake_lamps - static_cast<double>(reflected));
            ours_direct += static_cast<double>(luma(vertex.lamp)) * to_bake;
            if (bake_lamps > 0.0 && ours > 0.0) {
                ratios.push_back(ours / bake_lamps);
            }
            if (vi < mesh.positions.size()) {
                const rt::Vec3& p = core::at(mesh.positions, vi);
                const auto cell = [](float v) { return static_cast<uint64_t>(static_cast<int64_t>(std::floor(v / kPlaceCell)) & 0x1FFFFF); };
                Place& place = places[(cell(rt::x_of(p)) << 42U) | (cell(rt::y_of(p)) << 21U) | cell(rt::z_of(p))];
                const double gap = std::max(0.0, bake_lamps - ours);
                place.unexplained += gap;
                place.bake += bake_lamps;
                place.ours += ours;
                for (std::size_t k = 0; k < 3; ++k) {
                    core::at(place.at, k) += static_cast<double>(core::at(p, k)) * gap;
                }
                place.weight += gap;
            }
        }
    }
    const auto quantile = [&ratios](double at) {
        if (ratios.empty()) {
            return 0.0;
        }
        const auto it = ratios.begin() + static_cast<std::ptrdiff_t>(static_cast<double>(ratios.size() - 1) * at);
        std::ranges::nth_element(ratios, it);
        return *it;
    };
    constexpr double kQuarter = 0.25;
    constexpr double kMiddle = 0.5;
    constexpr double kThree = 0.75;
    const double low = quantile(kQuarter);
    const double middle = quantile(kMiddle);
    const double high = quantile(kThree);
    // (the bake's light in physical units scales with the exposure: our lamps' in the bake's colours / it)
    const double implied = ours_direct > 0.0 ? static_cast<double>(unit.lamp_exposure) * ours_direct / bake_direct : 0.0;
    get_log("relit bake: the lamps' energy against the bake's - ours %.4g, the bake's %.4g (its colours less the fit's sun, "
            "sky and floor, over %zu vertices): x %.3f; per vertex (both lit, %zu) x %.3f / %.3f / %.3f (quartiles); direct "
            "alone (the bake's less its fit's bounce term too) ours %.4g, the bake's %.4g: x %.3f - the art's exposure that "
            "would make them one %.3g, against the told lamps' %.3g (quartiles %.3g - %.3g: %s); the lamps %.0f lm, %.0f lm "
            "of it on at the bake's time (%s)",
            ours_sum, bake_sum, counted, bake_sum > 0.0 ? ours_sum / bake_sum : 0.0, ratios.size(), low, middle, high,
            ours_direct, bake_direct, bake_direct > 0.0 ? ours_direct / bake_direct : 0.0, implied, exposure.exposure,
            exposure.exposure_low, exposure.exposure_high,
            implied >= exposure.exposure_low && implied <= exposure.exposure_high ? "within their spread"
                                                                                : "outside their spread",
            flux, flux_on, flux > 0.0 && flux_on >= 0.5 * flux ? "evidence" : "mostly off then: no evidence");
    // (round LAMPS4) the places whose light ours explains least - the most unexplained first, with the lamps nearest them:
    // the one lighting (the bake's evidence of a lamp there), the nearest of the list that lights nothing (a glow with
    // no light, a dark candidate - the lamp missing?)
    std::vector<const Place*> order;
    double unexplained_all = 0.0;
    double near_lamp = 0.0; // (the unexplained light within a listed lamp's reach - lighting or not)
    for (const auto& [key, place] : places) {
        order.push_back(&place);
        unexplained_all += place.unexplained;
        if (!(place.weight > 0.0)) {
            continue;
        }
        const rt::Vec3 at{static_cast<float>(core::at(place.at, 0) / place.weight),
                          static_cast<float>(core::at(place.at, 1) / place.weight),
                          static_cast<float>(core::at(place.at, 2) / place.weight)};
        for (const rt::RelitLamp& lamp : lamps) {
            const rt::Vec3 d = rt::minus(lamp.position, at);
            if (rt::dot(d, d) <= lamp.reach * lamp.reach) {
                near_lamp += place.unexplained;
                break;
            }
        }
    }
    get_log("relit bake: the bake's lamp light ours lacks - %.4g over %zu places of %.0f units; %.1f %% of it within a listed "
            "lamp's reach (lighting or not), the rest where the list has no lamp (the fit's residual, or a lamp no evidence "
            "names); the %zu places holding most of it below",
            unexplained_all, places.size(), static_cast<double>(kPlaceCell),
            unexplained_all > 0.0 ? 100.0 * near_lamp / unexplained_all : 0.0, std::min(places.size(), std::size_t{12}));
    constexpr std::size_t kPlacesShown = 12;
    const std::size_t shown = std::min(order.size(), kPlacesShown);
    std::partial_sort(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(shown), order.end(),
                      [](const Place* a, const Place* b) { return a->unexplained > b->unexplained; });
    for (std::size_t k = 0; k < shown; ++k) {
        const Place& place = *core::at(order, k);
        const rt::Vec3 at = place.weight > 0.0 ? rt::Vec3{static_cast<float>(core::at(place.at, 0) / place.weight),
                                                          static_cast<float>(core::at(place.at, 1) / place.weight),
                                                          static_cast<float>(core::at(place.at, 2) / place.weight)}
                                               : rt::Vec3{};
        std::size_t lit = lamps.size();
        std::size_t dark = lamps.size();
        float lit_apart = 0.0F;
        float dark_apart = 0.0F;
        for (std::size_t li = 0; li < lamps.size(); ++li) {
            const rt::Vec3 d = rt::minus(core::at(lamps, li).position, at);
            const float apart = std::sqrt(rt::dot(d, d));
            const bool lights = luma(core::at(lamps, li).light) > 0.0F;
            std::size_t& best = lights ? lit : dark;
            float& best_apart = lights ? lit_apart : dark_apart;
            if (best == lamps.size() || apart < best_apart) {
                best = li;
                best_apart = apart;
            }
        }
        const auto lamp_text = [&lamps](std::size_t li, float apart) {
            if (li >= lamps.size()) {
                return std::string("none");
            }
            const rt::RelitLamp& lamp = core::at(lamps, li);
            return text::format("%zu (kind %u, %s, %s, %.0f lm%s) %.0f away", li, static_cast<unsigned>(lamp.kind),
                                rt::fixture_name(static_cast<rt::LampFixture>(lamp.fixture)).data(),
                                rt::relit_lamp_source_name(static_cast<rt::RelitLampSource>(lamp.source)),
                                static_cast<double>(lamp.lumens), lamp.game_light != 0U ? ", the game's light" : "",
                                static_cast<double>(apart));
        };
        get_log("relit bake: unexplained light %zu at %.0f %.0f %.0f - %.1f %% of all the bake's lamp light ours lacks (the "
                "bake's there %.4g, ours %.4g); the nearest lamp lighting %s; the nearest lighting nothing %s",
                k + 1, static_cast<double>(rt::x_of(at)), static_cast<double>(rt::y_of(at)), static_cast<double>(rt::z_of(at)),
                unexplained_all > 0.0 ? 100.0 * place.unexplained / unexplained_all : 0.0, place.bake, place.ours,
                lamp_text(lit, lit_apart).c_str(), lamp_text(dark, dark_apart).c_str());
    }
}

void bake(std::span<const rt_relit_world::WorldMesh> world, rt::RayTracing& tracer)
{
    const auto start = std::chrono::steady_clock::now();
    const auto ms_since = [](std::chrono::steady_clock::time_point from) {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    };
    const uint32_t scene = rt_relit_world::level_scene();
    rt::RelitLevelData data;
    data.scene = scene;
    data.sun = rt::baked_sun();
    data.sun.scene = 0;
    data.sky_rays = rt::kRelitBakeSkyRays;
    data.sun_rays = rt::kRelitBakeSunRays;
    // the world's meshes, one each by content, in the order of their content's hash
    std::vector<rt_relit_world::BakeMesh> read;
    std::unordered_map<uint64_t, std::size_t> seen;
    std::size_t refused = 0;
    std::unordered_map<rt::MeshId, uint64_t> content_of; // (every world mesh's content - its copies' too)
    for (const rt_relit_world::WorldMesh& mesh : world) {
        rt_relit_world::BakeMesh one;
        if (!rt_relit_world::read_world_mesh(mesh, &one)) {
            ++refused;
            continue;
        }
        content_of.emplace(mesh.id, one.content);
        if (seen.emplace(one.content, read.size()).second) {
            read.push_back(std::move(one));
        }
    }
    // (round P10 - objects relit) the level's meshes first, its objects drawn with their own colours after them: the
    // light model is the level's bake - fitted over its own meshes (fit_count) -, the objects taken apart by it with the
    // rest (their lamps, tints, emission)
    std::ranges::sort(read, [](const rt_relit_world::BakeMesh& a, const rt_relit_world::BakeMesh& b) {
        return a.object != b.object ? !a.object : a.content < b.content;
    });
    const auto fit_count = static_cast<std::size_t>(
        std::ranges::count_if(read, [](const rt_relit_world::BakeMesh& mesh) { return !mesh.object; }));
    {
        const std::string census = rt_record::object_census(true);
        std::size_t from = 0;
        bool first = true;
        while (from <= census.size()) {
            const std::size_t end = std::min(census.find('\n', from), census.size());
            const std::string line = census.substr(from, end - from);
            if (first) {
                get_log("relit bake: the objects - %s; %zu of the bake's %zu meshes objects'", line.c_str(),
                        read.size() - fit_count, read.size());
            } else {
                get_log("relit bake: %s", line.c_str());
            }
            first = false;
            from = end + 1;
        }
    }
    std::vector<uint64_t> contents;
    std::vector<rt::RelitMesh> meshes;
    std::vector<uint8_t> card_meshes; // (round light cards) the original's light cards among them ...
    std::vector<uint8_t> blended_meshes; // ... and its blended meshes
    std::vector<uint64_t> object_models; // (round P10) each object's model (0: the level's own mesh)
    std::vector<std::pair<uint32_t, uint32_t>> card_given;
    std::size_t vertices = 0;
    for (rt_relit_world::BakeMesh& mesh : read) {
        contents.push_back(mesh.content);
        vertices += mesh.mesh.positions.size();
        meshes.push_back(std::move(mesh.mesh));
        card_meshes.push_back(mesh.card ? 1 : 0);
        blended_meshes.push_back(mesh.blended ? 1 : 0);
        object_models.push_back(mesh.object ? mesh.model : 0);
    }
    data.content = rt::relit_level_content(contents);
    std::unordered_map<rt::MeshId, std::size_t> mesh_of; // (a world mesh's id -> the bake's mesh of its content)
    {
        std::unordered_map<uint64_t, std::size_t> by_content;
        for (std::size_t mi = 0; mi < contents.size(); ++mi) {
            by_content.emplace(core::at(contents, mi), mi);
        }
        for (const auto& [id, content] : content_of) {
            if (const auto at = by_content.find(content); at != by_content.end()) {
                mesh_of.emplace(id, at->second);
            }
        }
    }
    data.facing = rt::relit_facing(std::span<const rt::RelitMesh>(meshes).first(fit_count));
    const auto fitted_part = [fit_count](auto& all) { return std::span(all).first(std::min(fit_count, all.size())); };
    std::vector<uint32_t> before_cards; // (reported: the colours the cards' light was put in, as baked)
    {
        std::vector<std::vector<uint32_t>> baked_colours;
        for (const rt::RelitMesh& mesh : meshes) {
            baked_colours.push_back(mesh.colours);
        }
        card_given = put_card_light(meshes, card_meshes, data.facing);
        for (const auto& [mi, vi] : card_given) {
            before_cards.push_back(core::at(core::at(baked_colours, mi), vi));
        }
    }
    std::vector<rt::RelitVertices> light(meshes.size());
    rt::RelitStats stats;
    rt::RelitStats lamp_stats;
    std::vector<rt::RelitLamp> lamps = level_lamps();
    {
        // (round LAMPS2 - rt_relit.h relit_fixture_owners) the backdrops out, each light card's light on the glowing
        // fixture it was drawn for (the card only its look), each light node on the nearest glowing fixture in its reach
        const rt::PlayBounds bounds = play_bounds();
        const std::size_t lights = rt::frame_record().game_lights.size();
        if (const std::shared_ptr<const rt::LevelEmitters> found = rt::level_emitters(); found != nullptr) {
            // (rule 2) each lamp's surface drawn unshaded by the original: every triangle of it at full brightness (the
            // found emitters are the list's first, in its order)
            std::vector<uint8_t> shaded(lamps.size(), 0);
            std::vector<uint8_t> seen(lamps.size(), 0);
            constexpr float kFullBright = static_cast<float>(rt::kFullBrightByte) / 128.0F; // (128: the game's white)
            constexpr float kRounding = 0.99F; // (a byte's rounding in the corners' mean)
            for (std::size_t ti = 0; ti < found->triangles.size() && ti < found->triangle_emitter.size(); ++ti) {
                const uint32_t lamp = core::at(found->triangle_emitter, ti);
                if (lamp >= lamps.size()) {
                    continue;
                }
                const std::array<float, 3>& colour = core::at(found->triangles, ti).colour;
                core::at(seen, lamp) = 1;
                if (std::max({std::get<0>(colour), std::get<1>(colour), std::get<2>(colour)}) < kFullBright * kRounding) {
                    core::at(shaded, lamp) = 1;
                }
            }
            for (std::size_t li = 0; li < lamps.size(); ++li) {
                core::at(lamps, li).unshaded = core::at(seen, li) != 0 && core::at(shaded, li) == 0;
            }
            // (round LAMPS3) each light card's own statement of its light's size: its luminous core (m^2 - its triangles x
            // their lit share), before the cards leave the list for their fixtures (relit_fixture_owners)
            constexpr double kSquareMetresPerUnit = (1.0 / 39.37) * (1.0 / 39.37);
            for (std::size_t ti = 0; ti < found->triangles.size() && ti < found->triangle_emitter.size(); ++ti) {
                const uint32_t lamp = core::at(found->triangle_emitter, ti);
                const rt::EmitterTriangle& triangle = core::at(found->triangles, ti);
                if (lamp >= lamps.size() || triangle.kind != rt::EmitterKind::kGlow) {
                    continue;
                }
                const rt::Vec3 a = std::get<0>(triangle.corners);
                const rt::Vec3 n =
                    rt::cross(rt::minus(std::get<1>(triangle.corners), a), rt::minus(std::get<2>(triangle.corners), a));
                core::at(lamps, lamp).card_area += static_cast<float>(
                    0.5 * std::sqrt(static_cast<double>(rt::dot(n, n))) * kSquareMetresPerUnit *
                    static_cast<double>(std::clamp(triangle.lit_share, 0.0F, 1.0F)));
            }
        }
        const rt::FixtureOwners owners = rt::relit_fixture_owners(&lamps, bounds, meshes, card_meshes, tracer);
        // (round LAMPS) the found triangles' lamps renumbered as the list now is
        std::vector<uint32_t>& triangle_lamps = state().triangle_lamp;
        triangle_lamps.clear();
        if (const std::shared_ptr<const rt::LevelEmitters> found = rt::level_emitters(); found != nullptr) {
            for (const uint32_t emitter : found->triangle_emitter) {
                triangle_lamps.push_back(emitter < owners.moved_to.size() ? core::at(owners.moved_to, emitter)
                                                                          : rt::kNoEmitter);
            }
        }
        get_log("relit bake: the lamps from their fixtures - playable bounds %s (%.0f %.0f %.0f - %.0f %.0f %.0f, the "
                "collision's extent): %zu lamps outside it or reaching no collision face (backdrops, no lamp); %zu pool cards, %zu on the fixture in their "
                "cone, %zu on the surface in it (their head the fitting drawn lit there, or nothing); %zu other light cards, %zu on the fixture they were drawn round (the cards light nothing: their "
                "look); %zu fixtures marked; %zu of %zu light nodes (%zu listed) on the nearest fixture in their reach, %zu "
                "on a fitting drawn lit there, the rest at their authored place",
                bounds.known ? "known" : "unknown", static_cast<double>(rt::x_of(bounds.low)),
                static_cast<double>(rt::y_of(bounds.low)), static_cast<double>(rt::z_of(bounds.low)),
                static_cast<double>(rt::x_of(bounds.high)), static_cast<double>(rt::y_of(bounds.high)),
                static_cast<double>(rt::z_of(bounds.high)), owners.backdrops, owners.pool_cards, owners.pools_on_fixtures,
                owners.pools_on_surfaces, owners.cards, owners.cards_on_fixtures, owners.fixtures_marked, owners.nodes_on_fixtures, owners.nodes,
                lights, owners.nodes_on_fittings);
    }
    data.lamps = static_cast<uint32_t>(lamps.size());
    rt::RelitLampLinks links;
    double trace_ms = 0.0;
    rt::Rgbf bake_sky{}; // (round A2, the evidence) the bake's own sky light in the global unit, and its sun's elevation
    float sun_elevation = 0.0F;
    float floors_open = 0.0F; // (the floors' sky share - open_sky -, reported)
    double fit_ms = 0.0;
    double bounce_ms = 0.0;
    rt::RelitModel bake_units; // (round LAMPS3) the fit before the unit ...
    std::vector<std::vector<float>> bake_bounce; // ... and its bounce term at each vertex (luma)
    {
        // (lighting round A) every bake is taken apart: with a sun, or - a night or indoor bake, no sun in it - by its sky,
        // bounce and lamps alone. (round A2) Which: the relit fit itself picks the baked sun - each of the baked sun's
        // search's candidates (rt_scene.h BakedSun::candidates: a correlation of "lit" with the brightness alone misses
        // a sun whose shadows fall on many-coloured ground; and a low sun's ring) traced and fitted, the one whose sun
        // improves the fit most (RelitModel::sun_needed); a sun when it does so by rt_relit.h kRelitMinSunGain - its
        // confidence the share of an open surface's light its sun carries (relit_sun_share, reported).
        const rt::RelitParams params{.sky_rays = rt::kRelitBakeSkyRays,
                                     .sun_rays = rt::kRelitBakeSunRays,
                                     .sun_radius_degrees = rt::kRelitSunRadiusDegrees,
                                     .detail = 1.0F,
                                     .keep_sky = false};
        const auto traced = std::chrono::steady_clock::now();
        const rt::Vec3 up{0.0F, 1.0F, 0.0F};
        rt::trace_relit_light(meshes, {}, up, params, tracer, &light, &stats);
        rt::trace_relit_lamps(meshes, {}, lamps, tracer, &light, &lamp_stats, &links);
        const auto set_suns = [&light](const std::vector<std::vector<float>>* suns) {
            for (std::size_t mi = 0; mi < light.size(); ++mi) {
                rt::RelitVertices& traced_vertices = core::at(light, mi);
                for (std::size_t vi = 0; vi < traced_vertices.size(); ++vi) {
                    const float sun = suns != nullptr ? core::at(core::at(*suns, mi), vi) : 0.0F;
                    core::at(traced_vertices, vi).sun = sun;
                    core::at(traced_vertices, vi).sun_baked = sun;
                }
            }
        };
        set_suns(nullptr);
        // (round relit-misses) the light's colours its sources' at the bake's own time: the physical sky's (and, for each
        // sun candidate, the physical sun's toward it)
        const auto colours_toward = [&data](const rt::Vec3* toward) {
            rt::BakedSun sun = data.sun;
            if (toward != nullptr) {
                sun.toward = *toward;
                sun.found = true;
            }
            const rt::DayLight day = own_day_light(sun);
            return rt::RelitLightColours{.sun = day.sun_light, .sky = day.sky_light};
        };
        rt::RelitModel model = rt::fit_relit_model(fitted_part(meshes), fitted_part(light), up,
                                                   true); // (the evidence: the bake's own colours)
        const float sunless_error = rt::relit_edge_error(fitted_part(meshes), fitted_part(light), model);
        get_log("relit bake: the sunless model - error %.4f (%s)", static_cast<double>(sunless_error),
                model.valid ? "valid" : "not valid");
        struct Pick {
            bool found = false;
            rt::Vec3 toward{};
            float error = 0.0F;
            float gain = 0.0F; // the fit's objective without the sun over with it (RelitModel::sun_needed)
            float share = 0.0F;
            rt::RelitModel model;
            std::vector<std::vector<float>> suns;
        } pick;
        // (round relit-misses) The candidates are told apart on a sample of the level: the meshes are in the order of their
        // content's hash - an order unrelated to where they are -, so the first of them up to kCandidateVertices
        // vertices are a random sample of the level, and each candidate's fit over it estimates the fit over the
        // whole. A level that size or smaller is its own sample (as before); a bigger one traces and fits each
        // candidate over the sample alone and the one it picks over the whole level. Before, every candidate was
        // traced and fitted over every vertex: Proving Ground's whole world (16000 meshes, 2.5 million vertices,
        // 32 candidates) spent 15 of its bake's 20 minutes there and was given up.
        std::size_t sample_count = 0;
        for (std::size_t sampled_vertices = 0;
             sample_count < meshes.size() && sampled_vertices < kCandidateVertices; ++sample_count) {
            sampled_vertices += core::at(meshes, sample_count).positions.size();
        }
        const bool sampled = sample_count < meshes.size();
        const std::span<const rt::RelitMesh> sample(meshes.data(), sample_count);
        std::vector<rt::RelitVertices> sample_light(light.begin(),
                                                    light.begin() + static_cast<std::ptrdiff_t>(sample_count));
        if (sampled) {
            std::size_t sample_vertices = 0;
            for (const rt::RelitMesh& mesh : sample) {
                sample_vertices += mesh.positions.size();
            }
            get_log("relit bake: the sun's candidates told apart on a sample - %zu of %zu meshes, %zu of %zu vertices",
                    sample_count, meshes.size(), sample_vertices, vertices);
        }
        const auto candidate_fit = [&](const rt::Vec3& toward, std::span<const rt::RelitMesh> over,
                                       std::vector<rt::RelitVertices>* over_light, float* error, float* share) {
            rt::trace_relit_sun(over, {}, toward, params, tracer, over_light, &stats);
            for (rt::RelitVertices& traced_vertices : *over_light) {
                for (rt::RelitVertex& vertex : traced_vertices) {
                    vertex.sun_baked = vertex.sun;
                }
            }
            // (the fit over the level's own meshes of them: the objects come after them)
            const std::size_t fitted_meshes = std::min(over.size(), fit_count);
            const std::span<const rt::RelitMesh> fit_over = over.first(fitted_meshes);
            const std::span<const rt::RelitVertices> fit_light = std::span<const rt::RelitVertices>(*over_light).first(fitted_meshes);
            rt::RelitModel fitted = rt::fit_relit_model(fit_over, fit_light, toward, false);
            *error = fitted.valid ? rt::relit_edge_error(fit_over, fit_light, fitted) : 1.0F;
            *share = rt::relit_sun_share(fitted);
            return fitted;
        };
        const std::vector<std::array<float, 4>> candidates = data.sun.candidates;
        for (const std::array<float, 4>& candidate : candidates) {
            const rt::Vec3 toward{std::get<0>(candidate), std::get<1>(candidate), std::get<2>(candidate)};
            float error = 1.0F;
            float share = 0.0F;
            const rt::RelitModel fitted = candidate_fit(toward, sample, &sample_light, &error, &share);
            constexpr double kDegrees = 180.0 / 3.14159265358979323846;
            get_log("relit bake: a sun candidate heading %.0f elevation %.0f (search score %.2f) - error %.4f, the sun's "
                    "share %.2f, the fit without the sun %.4f x worse (%s)",
                    std::atan2(static_cast<double>(rt::x_of(toward)), static_cast<double>(rt::z_of(toward))) * kDegrees,
                    std::asin(std::clamp(static_cast<double>(rt::y_of(toward)), -1.0, 1.0)) * kDegrees,
                    static_cast<double>(std::get<3>(candidate)), static_cast<double>(error), static_cast<double>(share),
                    static_cast<double>(fitted.sun_needed), fitted.valid ? "valid" : "no sunlight");
            if (fitted.valid && (!pick.found || fitted.sun_needed > pick.gain)) {
                pick.found = true;
                pick.toward = toward;
                pick.error = error;
                pick.gain = fitted.sun_needed;
                pick.share = share;
                pick.model = fitted;
                pick.suns.assign(sample_light.size(), {});
                for (std::size_t mi = 0; mi < sample_light.size(); ++mi) {
                    for (const rt::RelitVertex& vertex : core::at(sample_light, mi)) {
                        core::at(pick.suns, mi).push_back(vertex.sun);
                    }
                }
            }
        }
        if (pick.found && sampled) {
            // the pick over the whole level: its sun traced for every vertex, its fit, error and share the whole's
            pick.model = candidate_fit(pick.toward, meshes, &light, &pick.error, &pick.share);
            pick.gain = pick.model.sun_needed;
            pick.found = pick.model.valid;
            pick.suns.assign(light.size(), {});
            for (std::size_t mi = 0; mi < light.size(); ++mi) {
                for (const rt::RelitVertex& vertex : core::at(light, mi)) {
                    core::at(pick.suns, mi).push_back(vertex.sun);
                }
            }
            get_log("relit bake: the picked sun over the whole level - error %.4f, the sun's share %.2f, the fit without "
                    "the sun %.4f x worse (%s)",
                    static_cast<double>(pick.error), static_cast<double>(pick.share),
                    static_cast<double>(pick.gain), pick.found ? "valid" : "no sunlight");
        } else if (!sampled) {
            light = std::move(sample_light); // (the sample was the whole level: its traces are the level's)
        }
        // (the level's own data: a night state's bake shows the night - its directional light the moon's, not a sun;
        // a roofed level's floors see too little of the sky for its bake's sun to be told - daylight reaches it through
        // its openings, traced, whatever the bake)
        const float floors_sky = open_sky(fitted_part(meshes), fitted_part(light));
        floors_open = floors_sky;
        const bool night = own_state() == rt::TodState::kNight;
        const bool roofed = floors_sky < rt::kRelitIndoorSky;
        const bool sunless = night || roofed || !(pick.found && pick.gain >= rt::kRelitMinSunGain);
        get_log("relit bake: the relit fit's sun - %s (the fit %.4f x worse without it, its share %.2f of an open "
                "surface's light; the floors see %.2f of the sky%s%s; the sunless model's error %.4f, the sun's %.4f)",
                sunless ? "none" : "found", static_cast<double>(pick.gain), static_cast<double>(pick.share),
                static_cast<double>(floors_sky), roofed ? " - roofed" : "", night ? "; a night state" : "",
                static_cast<double>(sunless_error), static_cast<double>(pick.error));
        data.sun.found = !sunless;
        data.sun.confidence = pick.found ? pick.share : 0.0F;
        if (pick.found) {
            data.sun.toward = pick.toward;
        }
        data.sun_margin = pick.found ? pick.gain / rt::kRelitMinSunGain : 0.0F; // (the verdict's: the fit's gain)
        // (round relit-misses) the model the level is relit by: the light's strengths over every channel, its colours the
        // physical sun's and sky's at the bake's own time (the candidates and the verdict read each channel's own fit)
        if (!sunless) {
            set_suns(&pick.suns);
            const rt::RelitLightColours colours = colours_toward(&pick.toward);
            model = rt::fit_relit_model(fitted_part(meshes), fitted_part(light), pick.toward, false, &colours);
        } else {
            set_suns(nullptr);
            const rt::RelitLightColours colours = colours_toward(nullptr);
            model = rt::fit_relit_model(fitted_part(meshes), fitted_part(light), up, true, &colours);
        }
        log_open_colours(fitted_part(meshes), fitted_part(light));
        log_bounce_evidence(fitted_part(meshes), fitted_part(light), model);
        trace_ms = ms_since(traced);
        // (reported) the fit as it came out, in the bake's own colours - before the unit: each channel's sun, sky and
        // bounce coefficients
        get_log("relit bake: the fit in the bake's colours - sun %.3f %.3f %.3f, sky %.3f %.3f %.3f, bounce %.3f %.3f %.3f "
                "(%zu dead sun channels)",
                static_cast<double>(std::get<0>(model.sun)), static_cast<double>(std::get<1>(model.sun)),
                static_cast<double>(std::get<2>(model.sun)), static_cast<double>(std::get<0>(model.sky)),
                static_cast<double>(std::get<1>(model.sky)), static_cast<double>(std::get<2>(model.sky)),
                static_cast<double>(std::get<0>(model.bounce)), static_cast<double>(std::get<1>(model.bounce)),
                static_cast<double>(std::get<2>(model.bounce)), model.dead_channels);
        const auto fitted = std::chrono::steady_clock::now();
        // (round A2) each lamp's intensity solved from the bake (no level-wide c); (round A3) in every bake - the bake's
        // light tells which were on (told above the fit's noise), no "dark level" or lamps-on guess
        // (round L) each lamp's own colour as found (linear: its glow's or surface's) and what the bake knew of it
        std::vector<rt::Rgbf> own_colours;
        own_colours.reserve(lamps.size());
        for (const rt::RelitLamp& lamp : lamps) {
            own_colours.push_back({rt::linear_from_display(std::get<0>(lamp.light)),
                                   rt::linear_from_display(std::get<1>(lamp.light)),
                                   rt::linear_from_display(std::get<2>(lamp.light))});
        }
        std::vector<rt::RelitLampTold> told;
        {
            const rt::DayLight bake_day = own_day_light(data.sun);
            const rt::BakeTime bake_time{.unit_lux = rt::unit_illuminance(),
                                         .sky = light_luma(bake_day.sky_light),
                                         .lamps = bake_day.lamps};
            // (round LAMPS3 - rt_relit.h RelitLamp::drawn_lit) a candidate the original drew unshaded where the bake's
            // sun reaches none of its surface: its own light (the sun's rays at its corners - the picked sun's, none in a
            // sunless bake)
            {
                std::vector<uint8_t> sunlit(lamps.size(), 0);
                if (const std::shared_ptr<const rt::LevelEmitters> found = rt::level_emitters(); found != nullptr) {
                    for (std::size_t ti = 0; ti < found->triangles.size() && ti < found->triangle_emitter.size(); ++ti) {
                        const uint32_t lamp = triangle_lamp(ti);
                        const rt::EmitterTriangle& triangle = core::at(found->triangles, ti);
                        const auto owner = mesh_of.find(triangle.mesh);
                        if (lamp >= lamps.size() || owner == mesh_of.end() || owner->second >= light.size()) {
                            continue;
                        }
                        const rt::RelitVertices& vertices = core::at(light, owner->second);
                        for (const uint32_t vertex : triangle.vertices) {
                            if (vertex < vertices.size() && core::at(vertices, vertex).sun_baked > 0.0F) {
                                core::at(sunlit, lamp) = 1;
                            }
                        }
                    }
                }
                std::size_t drawn = 0;
                for (std::size_t li = 0; li < lamps.size(); ++li) {
                    rt::RelitLamp& lamp = core::at(lamps, li);
                    lamp.drawn_lit = rt::candidate_kind(lamp.kind) && lamp.unshaded && core::at(sunlit, li) == 0;
                    drawn += lamp.drawn_lit ? 1 : 0;
                }
                get_log("relit bake: candidates drawn lit (every triangle full-bright, no sun of the bake on them: their "
                        "own light) - %zu",
                        drawn);
            }
            const auto solving = std::chrono::steady_clock::now();
            rt::solve_relit_lamps(meshes, light, links, lamps, &model, bake_time, &told);
            get_log("relit bake: lamps told by the bake's light level (not its edges) - %zu; the level's tint where no lamp "
                    "reaches %.3f, its spread %.3f; %zu told in all (%zu lamps solved in %.0f ms)",
                    model.lamps_by_level, static_cast<double>(model.level_tint), static_cast<double>(model.level_spread),
                    model.lamps_solved, lamps.size(), ms_since(solving));
        }
        // (round U0b LIGHT COLOUR) each lamp's colour from the bake's light where it shines (rt_relit.h
        // RelitLampEvidence) - in the bake's own colours, before the decomposition and the unit
        rt::LampEvidenceReport evidence_report;
        const std::vector<rt::RelitLampEvidence> evidence =
            rt::relit_lamp_evidence(meshes, light, links, lamps, model, told, &evidence_report);
        get_log("relit bake: the lamps' colours from the bake's light where they shine - %zu lamps told apart (over %zu of "
                "the bake's vertices), %zu by their pool's light, %zu lit in the bake reaching none of it, %zu not in the "
                "bake",
                evidence_report.told, evidence_report.vertices, evidence_report.by_pool, evidence_report.too_little,
                evidence_report.not_in_bake);
        for (std::size_t li = 0; li < lamps.size() && li < evidence.size() && li < told.size(); ++li) {
            const rt::RelitLampEvidence& seen = core::at(evidence, li);
            const rt::RelitLamp& lamp = core::at(lamps, li);
            if (rt::candidate_kind(lamp.kind) && !lamp.solved) {
                continue; // (an unconfirmed candidate: no lamp)
            }
            get_log("relit bake: lamp %zu's colour evidence - told %u, %s, %.1f vertices' worth, %.0f K (r / g / b per luma "
                    "%.3f %.3f %.3f)",
                    li, static_cast<unsigned>(core::at(told, li)), lamp.solved ? "solved" : "not solved",
                    static_cast<double>(seen.vertices),
                    seen.vertices > 0.0F ? static_cast<double>(rt::colour_kelvin(seen.hue)) : 0.0,
                    static_cast<double>(std::get<0>(seen.hue)), static_cast<double>(std::get<1>(seen.hue)),
                    static_cast<double>(std::get<2>(seen.hue)));
        }
        {
            // (reported, the first candidates: what each lights and what the bake told of it)
            std::vector<std::size_t> reach(lamps.size(), 0);
            for (const rt::RelitMeshLinks& mesh_links : links) {
                for (const rt::RelitLampLink& link : mesh_links.links) {
                    if (link.lamp < reach.size()) {
                        core::at(reach, link.lamp) += 1;
                    }
                }
            }
            std::size_t shown = 0;
            for (std::size_t li = 0; li < lamps.size() && shown < 12; ++li) {
                const rt::RelitLamp& lamp = core::at(lamps, li);
                if (!rt::candidate_kind(lamp.kind)) {
                    continue;
                }
                ++shown;
                get_log("relit bake: candidate %zu (%s, shape %u) at %.0f %.0f %.0f core %.0f reach %.0f - lights %zu "
                        "vertices; %s, light %.3f %.3f %.3f",
                        li, lamp.kind == rt::EmitterKind::kTextured ? "textured" : "self-lit",
                        static_cast<unsigned>(lamp.shape), static_cast<double>(rt::x_of(lamp.position)),
                        static_cast<double>(rt::y_of(lamp.position)), static_cast<double>(rt::z_of(lamp.position)),
                        static_cast<double>(lamp.core), static_cast<double>(lamp.reach), core::at(reach, li),
                        lamp.solved ? "told lit" : "not told", static_cast<double>(std::get<0>(lamp.light)),
                        static_cast<double>(std::get<1>(lamp.light)), static_cast<double>(std::get<2>(lamp.light)));
            }
        }
        data.model_margin = sunless ? (luma(model.sky) + luma(model.bounce)) / rt::kRelitMinSunLight
                                    : luma(model.sun) / rt::kRelitMinSunLight;
        if (model.valid) {
            rt::decompose_relit(meshes, {}, params, &model, &light);
            // (round P10) an object's model's tint one wherever it stands (its colours are the model's)
            const rt::ObjectTints shared = rt::relit_object_tints(object_models, light);
            get_log("relit bake: the objects' tints - %zu models at two or more places (%zu meshes) given one tint each: "
                    "their places' tints were apart by x%.2f (median model), x%.2f (most) - the light at their places, "
                    "not in their colours",
                    shared.models, shared.meshes, static_cast<double>(shared.spread_median),
                    static_cast<double>(shared.spread_most));
            data.verdict = sunless ? rt::RelitVerdict::kRelitSunless : rt::RelitVerdict::kRelit;
        } else {
            data.verdict = rt::RelitVerdict::kNoModel;
        }
        fit_ms = ms_since(fitted);
        // (lighting round A2 - one light unit for every level) the tints as albedos and the light in the global unit by
        // the bounce's energy balance (rt_relit.h relit_to_unit: the same rule for every bake), then the level's own
        // light the physical sun's and sky's at its own time of day (rt_daylight.h - none from the sun in a sunless
        // bake); the bake's own daylight over the physical one reported
        const rt::DayLight own_day = own_day_light(data.sun);
        if (model.valid) {
            bake_units = model; // (round LAMPS3: the fit in the bake's own colours, for the energy's measure)
            bake_bounce.resize(light.size());
            for (std::size_t mi = 0; mi < light.size(); ++mi) {
                for (const rt::RelitVertex& vertex : core::at(light, mi)) {
                    core::at(bake_bounce, mi).push_back(luma(rt::Rgbf{std::get<0>(model.bounce) * std::get<0>(vertex.bounce),
                                                                      std::get<1>(model.bounce) * std::get<1>(vertex.bounce),
                                                                      std::get<2>(model.bounce) * std::get<2>(vertex.bounce)}));
                }
            }
            rt::relit_to_unit(&model, light, lamps);
            rt::relit_lamp_light(meshes, light, links, lamps); // (L in the unit: the lamps' own and the solved)
            rt::relit_lamp_switches(light, links, lamps, rt::unit_illuminance()); // (round A3: a photocell's switch)
            rt::relit_lamp_mounts(meshes, light, links, lamps); // (round indoor lamps: how high each hangs)
            const float elevation_sine = std::max(0.0F, rt::y_of(model.toward));
            const float baked = luma(rt::plus(rt::scaled(model.sun, elevation_sine), model.sky));
            const float physical = luma(rt::plus(rt::scaled(own_day.sun_light, elevation_sine), own_day.sky_light));
            model.daylight_ratio = !sunless && physical > 0.0F ? baked / physical : 0.0F;
            get_log("relit bake: in the global unit - albedo scale (the fit's bounce) %.3f; the bake's own sun %.3f %.3f "
                    "%.3f, sky %.3f %.3f %.3f against the physical sun %.3f %.3f %.3f per N.L%s, sky %.3f %.3f %.3f at its "
                    "own time - its daylight %.2f of the physical, its sky %.2f",
                    static_cast<double>(model.albedo_scale), static_cast<double>(std::get<0>(model.sun)),
                    static_cast<double>(std::get<1>(model.sun)), static_cast<double>(std::get<2>(model.sun)),
                    static_cast<double>(std::get<0>(model.sky)), static_cast<double>(std::get<1>(model.sky)),
                    static_cast<double>(std::get<2>(model.sky)), static_cast<double>(std::get<0>(own_day.sun_light)),
                    static_cast<double>(std::get<1>(own_day.sun_light)), static_cast<double>(std::get<2>(own_day.sun_light)),
                    sunless ? " (none: no sun in the bake)" : "", static_cast<double>(std::get<0>(own_day.sky_light)),
                    static_cast<double>(std::get<1>(own_day.sky_light)), static_cast<double>(std::get<2>(own_day.sky_light)),
                    static_cast<double>(model.daylight_ratio),
                    static_cast<double>(luma(own_day.sky_light) > 0.0F ? luma(model.sky) / luma(own_day.sky_light) : 0.0F));
            {
                // (round bounce unit 2 - a check, never an input) the albedos the unit gives the surfaces (the tints'
                // luminance: the vertex colour's part; round BAKEALB: a surface's albedo is its texel's x this, the bounce
                // rays' hits' mean texel albedo reported beside it) against real ones' range - built surfaces' diffuse
                // albedos are mostly 0.1 - 0.4, fresh snow ~0.9; and the bake's floor in the unit
                std::vector<float> albedos;
                for (std::size_t mi = 0; mi < meshes.size() && mi < light.size(); ++mi) {
                    const rt::RelitMesh& mesh = core::at(meshes, mi);
                    const rt::RelitVertices& mesh_light = core::at(light, mi);
                    for (std::size_t vi = 0; vi < mesh_light.size(); ++vi) {
                        if (core::at(mesh_light, vi).used && rt::relit_baked_vertex(mesh, static_cast<uint32_t>(vi))) {
                            albedos.push_back(luma(core::at(mesh_light, vi).tint));
                        }
                    }
                }
                const auto quantile = [&albedos](double at) {
                    if (albedos.empty()) {
                        return 0.0F;
                    }
                    const auto it = albedos.begin() + static_cast<std::ptrdiff_t>(static_cast<double>(albedos.size() - 1) * at);
                    std::ranges::nth_element(albedos, it);
                    return *it;
                };
                constexpr double kLow = 0.1;
                constexpr double kQuarter = 0.25;
                constexpr double kMiddle = 0.5;
                constexpr double kThree = 0.75;
                constexpr double kHigh = 0.9;
                get_log("relit bake: the albedos (a check) - %zu vertices' tints: 10%% %.3f, 25%% %.3f, median %.3f, "
                        "75%% %.3f, 90%% %.3f (x the texel's albedo: the bounce rays' hits' mean %.3f over %zu hits); the "
                        "bake's floor %.4f in the unit (taken out of the tints, not lit)",
                        albedos.size(), static_cast<double>(quantile(kLow)), static_cast<double>(quantile(kQuarter)),
                        static_cast<double>(quantile(kMiddle)), static_cast<double>(quantile(kThree)),
                        static_cast<double>(quantile(kHigh)),
                        stats.albedo_hits > 0 ? stats.albedo_sum / static_cast<double>(stats.albedo_hits) : 0.0,
                        stats.albedo_hits, static_cast<double>(model.floor_unit));
            }
            model.sun = sunless ? rt::Rgbf{} : own_day.sun_light;
            bake_sky = model.sky;
            sun_elevation = sunless ? 0.0F : static_cast<float>(std::asin(std::clamp(static_cast<double>(rt::y_of(model.toward)), -1.0, 1.0)) *
                                               180.0 / 3.14159265358979323846);
            model.sky = own_day.sky_light;
        }
        // (round L - lamps by physics) each lamp's light where the bake can't tell it, or told it implausibly: its
        // fixture's model (rt_relit.h relit_lamp_models: its kind from its own data x its luminous area); then L again.
        // The lamps in physical units (a path tracer's: candela, lumens, colour temperature) and the emissive triangles
        // with their lamps' radiance
        const std::vector<float> areas = lamp_areas(lamps.size());
        const std::vector<rt::RelitLamp> as_solved(lamps.begin(), lamps.end());
        const rt::LampModelCounts modelled =
            rt::relit_lamp_models(lamps, told, areas, own_colours, rt::unit_illuminance(), evidence);
        model.lamp_exposure = static_cast<float>(modelled.exposure);
        get_log("relit bake: the lamps' colours - white by the bake's evidence %zu, by an authored light's colour %zu, by "
                "the fixture's nominal temperature %zu; coloured (authored) %zu",
                modelled.white_by_evidence, modelled.white_by_authored, modelled.white_by_fixture, modelled.coloured);
        log_told_lamps(as_solved, lamps, told, areas, links, light, rt::unit_illuminance());
        if (model.valid) {
            rt::relit_lamp_light(meshes, light, links, lamps);
        }
        log_lamp_models(lamps, told, modelled);
        log_cones(meshes, blended_meshes, lamps);
        std::vector<double> drawn_areas;
        std::vector<double> shown_areas;
        std::vector<double> emitted_areas;
        std::vector<double> own_found;
        std::vector<uint32_t> joined;
        std::vector<std::vector<rt::RelitEmitting>> emitting =
            emitting_vertices(meshes, lamps, mesh_of, &drawn_areas, &shown_areas, &emitted_areas, &own_found, &joined);
        join_lamps(lamps, joined);
        {
            // (round LAMPS5) identical fixtures, one answer; the lamps it adds traced as the others were (their links
            // after the others' at each vertex)
            const TwinResult twins = twin_fixtures(meshes, &lamps, &emitting, &drawn_areas, &shown_areas, &emitted_areas,
                                                   &own_found, rt::unit_illuminance());
            if (twins.added > 0 && model.valid) {
                std::vector<rt::RelitVertices> scratch = light;
                rt::RelitLampLinks added_links;
                rt::RelitStats added_stats;
                rt::trace_relit_lamps(meshes, {}, std::span<const rt::RelitLamp>(lamps).subspan(twins.first_added), tracer,
                                      &scratch, &added_stats, &added_links);
                for (std::size_t mi = 0; mi < links.size() && mi < added_links.size(); ++mi) {
                    rt::RelitMeshLinks& was = core::at(links, mi);
                    const rt::RelitMeshLinks& more = core::at(added_links, mi);
                    if (more.links.empty() || was.first.size() != more.first.size()) {
                        continue;
                    }
                    rt::RelitMeshLinks merged;
                    merged.first.reserve(was.first.size());
                    merged.links.reserve(was.links.size() + more.links.size());
                    for (std::size_t vi = 0; vi + 1 < was.first.size(); ++vi) {
                        merged.first.push_back(static_cast<uint32_t>(merged.links.size()));
                        for (uint32_t k = core::at(was.first, vi); k < core::at(was.first, vi + 1); ++k) {
                            merged.links.push_back(core::at(was.links, k));
                        }
                        for (uint32_t k = core::at(more.first, vi); k < core::at(more.first, vi + 1); ++k) {
                            rt::RelitLampLink link = core::at(more.links, k);
                            link.lamp += static_cast<uint32_t>(twins.first_added);
                            merged.links.push_back(link);
                        }
                    }
                    merged.first.push_back(static_cast<uint32_t>(merged.links.size()));
                    was = std::move(merged);
                }
                rt::relit_lamp_light(meshes, light, links, lamps);
            }
        }
        const std::vector<uint8_t> dropped = drawn_luminances(lamps, drawn_areas, shown_areas, emitted_areas, own_found);
        for (std::vector<rt::RelitEmitting>& marks : emitting) {
            std::erase_if(marks, [&dropped](const rt::RelitEmitting& mark) {
                return mark.lamp < dropped.size() && core::at(dropped, mark.lamp) != 0;
            });
        }
        no_fitted_lights(lamps, emitting, rt::unit_illuminance());
        data.lamp_list = lamps;
        std::vector<uint8_t> surfaced(lamps.size(), 0); // (round LAMPS2: the lamps whose surface emits)
        for (const std::vector<rt::RelitEmitting>& marks : emitting) {
            for (const rt::RelitEmitting& mark : marks) {
                if (mark.lamp < surfaced.size()) {
                    core::at(surfaced, mark.lamp) = 1;
                }
            }
        }
        if (const std::shared_ptr<const rt::LevelEmitters> found = rt::level_emitters(); found != nullptr) {
            constexpr float kLambertian = 1.0F / 3.14159265F; // (a Lambertian emitter's radiance: its intensity over pi)
            for (std::size_t ti = 0; ti < found->triangles.size(); ++ti) {
                const rt::EmitterTriangle& triangle = core::at(found->triangles, ti);
                // (round LAMPS2) a light card's triangles are no lamp's surface (its look), nor are those of a lamp that
                // shines from elsewhere (its light node back at its place); a dark candidate keeps its own (a glowing
                // surface with no light - the inventory shows it)
                uint32_t lamp = ti < found->triangle_emitter.size() ? triangle_lamp(ti) : rt::kNoEmitter;
                if (triangle.kind == rt::EmitterKind::kGlow ||
                    (lamp < surfaced.size() && core::at(surfaced, lamp) == 0 && luma(core::at(lamps, lamp).light) > 0.0F)) {
                    lamp = rt::kNoEmitter;
                }
                rt::RelitEmissive emissive{.lamp = lamp};
                for (std::size_t k = 0; k < 3; ++k) {
                    core::at(emissive.corners, k) = core::at(triangle.corners, k);
                }
                if (lamp < lamps.size()) {
                    // (round L: its surface's luminance in the unit where the model or the solve gives one)
                    const rt::RelitLamp& owner = core::at(lamps, lamp);
                    const float y = luma(owner.light);
                    emissive.radiance =
                        owner.luminance > 0.0F && y > 0.0F
                            ? rt::scaled(owner.light, owner.luminance * 3.14159265F /
                                                          static_cast<float>(rt::unit_illuminance()) / y)
                            : rt::scaled(owner.light, kLambertian);
                }
                data.emissive.push_back(emissive);
            }
        }
        if (model.valid) {
            // the bounce of the relit light at the level's own time (the hits' light the relit one, x their albedo),
            // not the bake's colours - nothing of the bake's light is kept
            const auto bounced = std::chrono::steady_clock::now();
            // (round A3) the lamps on at the level's own time, each by its own switch - L with them, for the bounce
            const std::vector<float> on = own_lamps_on(lamps, own_day);
            rt::relit_lamp_light(meshes, light, links, lamps, on);
            const rt::RelitLighting own = rt::relit_own_lighting(model, 1.0F);
            std::vector<rt::RelitMesh> relit = meshes;
            for (std::size_t mi = 0; mi < relit.size(); ++mi) {
                rt::RelitMesh& mesh = core::at(relit, mi);
                const rt::RelitVertices& lit = core::at(light, mi);
                // (round L: the light each vertex reflects, physical - no 8-bit colour between)
                mesh.light.assign(mesh.positions.size(), rt::Rgbf{});
                for (std::size_t vi = 0; vi < mesh.light.size() && vi < lit.size(); ++vi) {
                    core::at(mesh.light, vi) = rt::relit_received(model, core::at(lit, vi), own);
                }
            }
            rt::RelitParams again = params;
            again.keep_sky = true;
            rt::RelitStats bounce_stats;
            rt::trace_relit_sky(relit, {}, again, tracer, &light, &bounce_stats);
            rt::relit_lamp_light(meshes, light, links, lamps); // (kept: L with every lamp on - the game switches them)
            stats.rays += bounce_stats.rays;
            bounce_ms = ms_since(bounced);
            lamp_energy(meshes, light, lamps, on, bake_units, model, bake_bounce, modelled, tracer, params);
        }
        data.model = model;
        log_card_surfaces(meshes, light, card_given, before_cards);
        for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
            // (round LV) and by the mesh as the level's file gives it: found by a game with other geometry settings
            const rt::RelitMesh& read_mesh = core::at(meshes, mi);
            rt::RelitDataMesh mesh{.content = core::at(contents, mi),
                                   .original = rt::relit_mesh_original(read_mesh),
                                   .file_vertices = read_mesh.file_vertices > 0
                                                        ? read_mesh.file_vertices
                                                        : static_cast<uint32_t>(read_mesh.positions.size()),
                                   .vertices = std::move(core::at(light, mi))};
            if (mi < links.size()) {
                mesh.links = std::move(core::at(links, mi));
            }
            mesh.emitting = core::at(emitting, mi);
            data.meshes.push_back(std::move(mesh));
        }
        {
            // (round P10, reported) the objects as taken apart: their tints, those held at the most a tint may be (light
            // the model doesn't explain), and their vertices that are a lamp's surface
            std::vector<float> tints;
            std::size_t held = 0;
            std::size_t lit = 0;
            std::unordered_set<uint32_t> their_lamps;
            for (std::size_t mi = 0; mi < data.meshes.size() && mi < object_models.size(); ++mi) {
                if (core::at(object_models, mi) == 0) {
                    continue;
                }
                const rt::RelitDataMesh& mesh = core::at(data.meshes, mi);
                for (const rt::RelitVertex& vertex : mesh.vertices) {
                    if (vertex.used) {
                        tints.push_back(luma(vertex.tint));
                        held += std::max({std::get<0>(vertex.tint), std::get<1>(vertex.tint), std::get<2>(vertex.tint)}) >=
                                        rt::kRelitMaxTint
                                    ? 1
                                    : 0;
                    }
                }
                lit += mesh.emitting.size();
                for (const rt::RelitEmitting& one : mesh.emitting) {
                    their_lamps.insert(one.lamp);
                }
                if (!mesh.emitting.empty() && mesh.emitting.front().vertex < core::at(meshes, mi).positions.size()) {
                    const rt::Vec3& p = core::at(core::at(meshes, mi).positions, mesh.emitting.front().vertex);
                    const uint32_t li = mesh.emitting.front().lamp;
                    const rt::RelitLamp* lamp = li < data.lamp_list.size() ? &core::at(data.lamp_list, li) : nullptr;
                    get_log("relit bake: an object's surface is lamp %u's (%s, %.0f lm at %.0f %.0f %.0f): %zu of its "
                            "vertices, at %.0f %.0f %.0f",
                            li, lamp != nullptr ? kind_name(lamp->kind) : "?",
                            lamp != nullptr ? static_cast<double>(lamp->lumens) : 0.0,
                            lamp != nullptr ? static_cast<double>(rt::x_of(lamp->position)) : 0.0,
                            lamp != nullptr ? static_cast<double>(rt::y_of(lamp->position)) : 0.0,
                            lamp != nullptr ? static_cast<double>(rt::z_of(lamp->position)) : 0.0, mesh.emitting.size(),
                            static_cast<double>(rt::x_of(p)), static_cast<double>(rt::y_of(p)), static_cast<double>(rt::z_of(p)));
                }
            }
            std::ranges::sort(tints);
            const auto at = [&tints](double share) {
                return tints.empty() ? 0.0
                                     : static_cast<double>(core::at(tints, static_cast<std::size_t>(
                                                                              static_cast<double>(tints.size() - 1) * share)));
            };
            constexpr double kQuarter = 0.25;
            constexpr double kHalfway = 0.5;
            constexpr double kThree = 0.75;
            get_log("relit bake: the objects taken apart - %zu vertices: tints 25%% %.3f, median %.3f, 75%% %.3f; %zu held at "
                    "the most a tint may be; %zu vertices a lamp's surface (%zu lamps)",
                    tints.size(), at(kQuarter), at(kHalfway), at(kThree), held, lit, their_lamps.size());
        }
    }
    // the file
    const std::string folder = std::string(build_info::executable_directory()) + rt::kRelitDataFolder;
    fs::disk().make_folders(folder.c_str());
    const std::string path = folder + "\\" + rt::relit_data_name(scene);
    const std::string bytes = rt::write_relit_data(data);
    const fs::Written written = fs::write_text(path, bytes);
    // the summary (tools/game/relit_bake.ts reads these lines)
    std::size_t used = 0;
    std::size_t lamp_lit = 0;
    double lamp_light = 0.0;
    std::vector<float> tints;
    for (const rt::RelitDataMesh& mesh : data.meshes) {
        for (const rt::RelitVertex& vertex : mesh.vertices) {
            used += vertex.tint != rt::Rgbf{} ? 1 : 0;
            if (vertex.tint != rt::Rgbf{}) {
                tints.push_back(luma(vertex.tint));
            }
            lamp_lit += luma(vertex.lamp) > kLeastColour ? 1 : 0;
            lamp_light += luma(vertex.lamp);
        }
    }
    float median_tint = 0.0F;
    if (!tints.empty()) {
        const auto middle = tints.begin() + static_cast<std::ptrdiff_t>(tints.size() / 2);
        std::ranges::nth_element(tints, middle);
        median_tint = *middle;
    }
    const rt::RelitModel& model = data.model;
    get_log("relit bake: level %08x (%s) - %s: %zu meshes (%zu not relightable), %zu vertices; the baked sun %s "
            "(confidence %.2f, margin %.2f); %zu lamps; %zu rays traced (%zu for the lamps) in %.0f ms, the fit and the "
            "tints %.0f ms",
            scene, level_name().c_str(), rt::relit_verdict_name(data.verdict), meshes.size(), refused, vertices,
            data.sun.found ? "found" : "none", static_cast<double>(data.sun.confidence),
            static_cast<double>(data.sun_margin), lamps.size(), stats.rays + lamp_stats.rays, lamp_stats.rays, trace_ms,
            fit_ms);
    get_log("relit bake: the model sun %.3f %.3f %.3f sky %.3f %.3f %.3f bounce %.3f %.3f %.3f lamps %.3f %.3f %.3f "
            "(%s; margin %.2f, median error %.4f, %zu vertices fitted, %zu dead sun channels); the median tint %.3f; the "
            "lamps light %zu vertices (mean L %.3f); the bounce of the relit light %.0f ms",
            static_cast<double>(std::get<0>(model.sun)), static_cast<double>(std::get<1>(model.sun)),
            static_cast<double>(std::get<2>(model.sun)), static_cast<double>(std::get<0>(model.sky)),
            static_cast<double>(std::get<1>(model.sky)), static_cast<double>(std::get<2>(model.sky)),
            static_cast<double>(std::get<0>(model.bounce)), static_cast<double>(std::get<1>(model.bounce)),
            static_cast<double>(std::get<2>(model.bounce)), static_cast<double>(std::get<0>(model.lamps)),
            static_cast<double>(std::get<1>(model.lamps)), static_cast<double>(std::get<2>(model.lamps)),
            model.sunless ? "no sun in the bake" : "the bake's sun",
            static_cast<double>(data.model_margin), static_cast<double>(model.error), model.vertices,
            model.dead_channels, static_cast<double>(median_tint), lamp_lit,
            lamp_lit > 0 ? lamp_light / static_cast<double>(lamp_lit) : 0.0, bounce_ms);
    std::array<std::size_t, 3> shapes{};
    double lumens = 0.0;
    std::vector<float> kelvins;
    for (const rt::RelitLamp& lamp : data.lamp_list) {
        core::at(shapes, static_cast<std::size_t>(lamp.shape)) += 1;
        lumens += static_cast<double>(lamp.lumens);
        if (lamp.kelvin > 0.0F) {
            kelvins.push_back(lamp.kelvin);
        }
    }
    {
        // (reported) the brightest lamp: an outlier the solve made shows here
        std::size_t brightest = 0;
        for (std::size_t li = 1; li < data.lamp_list.size(); ++li) {
            if (luma(core::at(data.lamp_list, li).light) > luma(core::at(data.lamp_list, brightest).light)) {
                brightest = li;
            }
        }
        if (!data.lamp_list.empty()) {
            const rt::RelitLamp& lamp = core::at(data.lamp_list, brightest);
            get_log("relit bake: the brightest lamp %zu (kind %u, shape %u, %s) at %.0f %.0f %.0f, core %.0f: %.3f %.3f %.3f "
                    "in the unit, %.0f lm",
                    brightest, static_cast<unsigned>(lamp.kind), static_cast<unsigned>(lamp.shape),
                    lamp.solved ? "told" : "its own surface's", static_cast<double>(rt::x_of(lamp.position)),
                    static_cast<double>(rt::y_of(lamp.position)), static_cast<double>(rt::z_of(lamp.position)),
                    static_cast<double>(lamp.core), static_cast<double>(std::get<0>(lamp.light)),
                    static_cast<double>(std::get<1>(lamp.light)), static_cast<double>(std::get<2>(lamp.light)),
                    static_cast<double>(lamp.lumens));
        }
    }
    float median_kelvin = 0.0F;
    if (!kelvins.empty()) {
        const auto middle = kelvins.begin() + static_cast<std::ptrdiff_t>(kelvins.size() / 2);
        std::ranges::nth_element(kelvins, middle);
        median_kelvin = *middle;
    }
    get_log("relit bake: the lamps' solve - %zu %zu %zu edges, %zu of %zu lamps told by the bake (the rest by their own "
            "surfaces' radiance; %zu told dark - %zu of them none at all, %zu under the daylight where they light (off by their own switch), %zu leaving their pools darker than any unlit surface; the fit's noise %.3f; the lit ones %.3f %.3f %.3f x their surfaces' light, median, %.2f at the "
            "95th percentile); shapes: %zu points, %zu panels, %zu lines; %.0f lumens in all, "
            "median %.0f K; %zu emissive triangles; the bake's light the model doesn't explain dropped - brighter at %zu "
            "vertices, darker (its shadows the rays don't see) at %zu, told across meshes at %zu",
            core::at(model.lamp_votes, 0), core::at(model.lamp_votes, 1), core::at(model.lamp_votes, 2),
            model.lamps_solved, data.lamp_list.size(), model.lamps_dark, model.lamps_zero, model.lamps_off_in_bake, model.lamps_implausible, static_cast<double>(model.lamp_noise), static_cast<double>(std::get<0>(model.lamp_median)),
            static_cast<double>(std::get<1>(model.lamp_median)), static_cast<double>(std::get<2>(model.lamp_median)),
            static_cast<double>(std::get<1>(model.lamp_high)),
            core::at(shapes, 0), core::at(shapes, 1), core::at(shapes, 2), lumens, static_cast<double>(median_kelvin),
            data.emissive.size(), model.brighter, model.darker, model.across);
    // (lighting round A) the level's lighting state as its own data shows it - never assumed: its time-of-day state at
    // load, its lamps, how bright its brightest surfaces are against its median, the baked sun's confidence - the
    // evidence the bake report's table gives for each level (tools/game/relit_bake.ts)
    {
        const char* state_name = "unknown";
        if (const gfx::CtodManager* manager = gfx::tod_manager(); manager != nullptr) {
            const uint32_t own = manager->current_state();
            state_name = own == gfx::kMorning     ? "morning"
                         : own == gfx::kAfternoon ? "afternoon"
                         : own == gfx::kEvening   ? "evening"
                         : own == gfx::kNight     ? "night"
                                                  : "other";
        }
        std::vector<float> lumas;
        for (const rt::RelitMesh& mesh : meshes) {
            for (const uint32_t colour : mesh.colours) {
                lumas.push_back(luma(rt::colour_light(colour)));
            }
        }
        float median = 0.0F;
        float brightest = 0.0F;
        if (!lumas.empty()) {
            constexpr double kBrightShare = 0.95;
            const auto middle = lumas.begin() + static_cast<std::ptrdiff_t>(lumas.size() / 2);
            std::ranges::nth_element(lumas, middle);
            median = *middle;
            const auto top = lumas.begin() + static_cast<std::ptrdiff_t>(static_cast<double>(lumas.size() - 1) * kBrightShare);
            std::ranges::nth_element(lumas, top);
            brightest = *top;
        }
        // (round A2) indoors or out, from the rays: the median share of the sky the level's upward faces see (a floor
        // under a roof sees none of it) - the fit's (open_sky)
        const std::shared_ptr<const rt::LevelEmitters> found = rt::level_emitters();
        // (round A3 - no "dark level": the lamps by the bake's light and their own daylight) the lamps the bake shows
        // lit, those whose surfaces see no sky (on whenever), those on at the level's own time; the candidates found
        const rt::DayLight own_day = own_day_light(data.sun);
        const std::vector<float> on = own_lamps_on(data.lamp_list, own_day);
        std::size_t shining = 0;
        std::size_t always = 0;
        std::size_t on_now = 0;
        for (std::size_t li = 0; li < data.lamp_list.size(); ++li) {
            const rt::RelitLamp& lamp = core::at(data.lamp_list, li);
            if (!(light_luma(lamp.light) > 0.0F)) {
                continue;
            }
            ++shining;
            always += lamp.switch_sky >= rt::kLampAlwaysOn ? 1 : 0;
            on_now += core::at(on, li) >= 0.5F ? 1 : 0;
        }
        get_log("relit bake: evidence - the level's own time of day %s; the baked sun's confidence %.2f (%s, %.0f degrees "
                "up); vertex light median %.3f, brightest 5%% from %.3f (x%.2f); %zu glow, %zu self-lit and %zu textured "
                "triangles (%zu glow meshes), %zu lamps - %zu shining, %zu lit in the bake, %zu always on (no sky where "
                "they light), %zu on at its own time (its open sky %.4f); upward faces see %.2f of the sky (median); the "
                "bake's sky %.3f %.3f %.3f in the global unit, its daylight %.2f of the physical",
                state_name, static_cast<double>(data.sun.confidence), data.sun.found ? "a sun" : "no sun",
                static_cast<double>(sun_elevation), static_cast<double>(median), static_cast<double>(brightest),
                median > 0.0F ? static_cast<double>(brightest / median) : 0.0,
                found != nullptr ? found->glow_triangles : 0U, found != nullptr ? found->self_lit_triangles : 0U,
                found != nullptr ? found->textured_triangles : 0U, found != nullptr ? found->glow_meshes : 0U,
                lamps.size(), shining, data.model.lamps_solved, always, on_now,
                static_cast<double>(light_luma(own_day.sky_light)), static_cast<double>(floors_open),
                static_cast<double>(std::get<0>(bake_sky)), static_cast<double>(std::get<1>(bake_sky)),
                static_cast<double>(std::get<2>(bake_sky)), static_cast<double>(data.model.daylight_ratio));
    }
    get_log("relit bake: %s %s (%zu KB, content %016llx) - %.0f ms in all", written.written && written.closed ? "wrote" : "couldn't write",
            path.c_str(), bytes.size() / kKilobyte, static_cast<unsigned long long>(data.content), ms_since(start));
}

} // namespace

bool requested() { return platform::batch_run(); }

rt::DayLight level_own_day(const rt::BakedSun& sun) { return own_day_light(sun); }

std::string level_name()
{
    // (-relit-bake <level>: the word after it)
    const std::string& line = sys::startup_command_line();
    const std::string flag = "-relit-bake ";
    const std::size_t at = line.find(flag);
    if (at == std::string::npos) {
        return {};
    }
    const std::size_t from = line.find_first_not_of(' ', at + flag.size());
    if (from == std::string::npos) {
        return {};
    }
    const std::size_t to = line.find_first_of(" \"", from);
    return line.substr(from, to == std::string::npos ? std::string::npos : to - from);
}

config::IniValues overrides()
{
    // (the level's bake in the buffers: no relit mode, no lighting pass to turn it on, the level's own time; ray tracing
    // for the rays; nothing the bake doesn't need - the geometry settings left as the user has them)
    // (round MATALB: the surface maps read - rt_pbr - for the albedo's calibration: the bounce's hits' albedo the game's)
    const std::array<std::pair<const char*, const char*>, 18> kGraphics{{
        {"renderer", "vulkan"},
        {"ray_tracing", "1"},
        {"rt_pbr", "1"},
        {"rt_relit", "0"},
        {"rt_shadows", "0"},
        {"rt_ao", "0"},
        {"rt_lights", "0"},
        {"tod", "level"},
        {"tod_cycle", "off"},
        {"tod_levels", ""},
        {"rt_sun_source", "level"},
        {"frame_generation", "off"},
        {"upscaler", "off"},
        {"compare_split", "0"},
        {"vulkan_validation", "0"},
        {"rt_style", "off"},
        {"Fullscreen", "0"},
        {"Windowed", "1"},
    }};
    config::IniValues values;
    for (const auto& [key, value] : kGraphics) {
        values[config::ini_slot("Graphics", key)] = value;
    }
    values[config::ini_slot("features", "mute_audio")] = "1";
    values[config::ini_slot("features", "skip_intro_movies")] = "1";
    return values;
}

void step(std::span<const rt_relit_world::WorldMesh> world, bool ready, uint64_t scene_key, rt::RayTracing& tracer)
{
    State& st = state();
    if (st.done) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!st.waiting) {
        st.waiting = true;
        st.since = now;
    }
    const double waited = std::chrono::duration<double>(now - st.since).count();
    // Only the level asked for is baked: the front end's world (the main menu is a level of its own, its scene up from
    // the first frames) or any other is waited past - game/front_end/start_level.h starts the level from the menu.
    const uint32_t load = requested_load();
    const uint32_t running = running_load();
    if (running != load) {
        st.steady = 0;
        if (waited > kLevelWaitSeconds) {
            get_log("relit bake: FAILED - %s never came up: %s still running after %.0f s (the log's \"start level:\" "
                    "line says why) - nothing written",
                    load_name(load).c_str(), running != 0 ? load_name(running).c_str() : "no level", waited);
            give_up(st, platform::kBatchNoLevel);
        }
        return;
    }
    if (!st.level_seen) {
        st.level_seen = true;
        st.named_scene = named_scene(load);
        get_log("relit bake: %s is up (%.0f s) - its world (scene %08x) baked once it has held for %u frames",
                load_name(load).c_str(), waited, st.named_scene, kSteadyFrames);
    }
    const bool emitters = rt::level_emitters() != nullptr && rt::level_emitters()->serial != 0;
    if (!ready || world.empty() || !emitters || rt_relit_world::level_scene() == 0) {
        st.steady = 0;
        if (waited > kLevelWaitSeconds) {
            get_log("relit bake: FAILED - %s came up but its world wasn't ready after %.0f s - nothing written",
                    load_name(load).c_str(), waited);
            give_up(st, platform::kBatchNoLevel);
        }
        return;
    }
    // (the world is the level's own - the scene its level structure names -, never another scene's data under its name:
    // a world of another scene, the menu's still up as the level begins to load, is waited past)
    const uint32_t scene = rt_relit_world::level_scene();
    if (const uint32_t named = st.named_scene; named != 0 && scene != named) {
        st.steady = 0;
        if (waited > kLevelWaitSeconds) {
            get_log("relit bake: FAILED - %s is up but its world is scene %08x, not %08x (its level structure's) after "
                    "%.0f s - nothing written",
                    load_name(load).c_str(), scene, named, waited);
            give_up(st, platform::kBatchOtherScene);
        }
        return;
    }
    if (scene_key != st.key) {
        st.key = scene_key;
        st.steady = 0;
    }
    if (++st.steady < kSteadyFrames) {
        return;
    }
    st.done = true;
    bake(world, tracer);
    platform::end_batch_run(platform::kBatchMade);
}

} // namespace render::relit_bake
