// NOT ORIGINAL - (round REMASTER2) the level's placed light fittings (light_fixtures.h).
#include "render_pc/light_fixtures.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"
#include "base/maths/shape_tests.h"
#include "engine/gfx/engine_geom.h"
#include "engine/gfx/engine_scene.h"
#include "engine/gfx/engine_scene_list.h"
#include "engine/gfx/light_file.h"
#include "engine/gfx/sector.h"
#include "platform/run_log.h"
#include "render_pc/editor_support.h"
#include "render_pc/geom.h"
#include "render_pc/rt_light_world.h"
#include "render_pc/sub_mesh.h"

namespace render::light_fixtures {

namespace {

constexpr float kDegree = 0.017453292519943295F;

struct Placed {
    WorldScene* level = nullptr;   // the scene the fixtures stand in
    std::vector<uint32_t> sectors; // their sectors in it
    uint64_t key = 0;              // the file's fixtures they were made from (rt_light_world.h fixtures_now)
};
struct State {
    Placed now;
    bool made = false;
    // a level's scene that left the scene list without being unloaded (engine/gfx/resident_scenes.h parks a front-end
    // level's scenes): its fixtures stay in it until it comes back or is unloaded
    std::vector<Placed> parked;
};

State& state()
{
    static core::NoDestroy<State> made;
    return made.get();
}

struct Box {
    std::array<float, 3> min{1e30F, 1e30F, 1e30F};
    std::array<float, 3> max{-1e30F, -1e30F, -1e30F};
    void add(const std::array<float, 3>& p)
    {
        for (std::size_t k = 0; k < 3; ++k) {
            core::at(min, k) = std::min(core::at(min, k), core::at(p, k));
            core::at(max, k) = std::max(core::at(max, k), core::at(p, k));
        }
    }
    void add(const maths::BBox& box)
    {
        add({box.min.x, box.min.y, box.min.z});
        add({box.max.x, box.max.y, box.max.z});
    }
    [[nodiscard]] std::array<float, 3> middle() const
    {
        return {(min[0] + max[0]) * 0.5F, (min[1] + max[1]) * 0.5F, (min[2] + max[2]) * 0.5F};
    }
};

// A sector's geometry where its vertices are its own to move: the level's plain meshes (not an instance of a model).
PcGeom* plain_geom(WorldCell* sector)
{
    Geom* geom = sector != nullptr ? static_cast<Geom*>(sector->geom_handle()) : nullptr;
    if (geom == nullptr || !is_pc_geom(geom) || editor_support::geom_instance(geom) != nullptr) {
        return nullptr;
    }
    auto* pc = static_cast<PcGeom*>(geom);
    return pc->mesh_count() != 0 ? pc : nullptr;
}

// Whether `scene` is in the engine's scene list now.
bool in_list(const WorldScene* scene)
{
    for (memory::ListNode* node = first_scene_node(); node != nullptr; node = next_scene_node(node)) {
        if (scene_of_node(node) == scene) {
            return true;
        }
    }
    return false;
}

void take_out(State& st)
{
    if (st.now.level != nullptr && !st.now.sectors.empty() && !in_list(st.now.level)) {
        // (parked, not unloaded - scene_unloaded would have cleared it: kept as it is)
        st.parked.push_back(std::move(st.now));
    } else if (st.now.level != nullptr) {
        for (const uint32_t sector : st.now.sectors) {
            st.now.level->delete_sector_named(sector);
        }
    }
    st.now = {};
    st.made = false;
}

// One fixture: its sources found, then each copied, turned and moved. False: not placed (the log says why).
bool place(State& st, WorldScene* level, const rt::LightFixture& fixture)
{
    Box box;
    for (const uint32_t source : fixture.of) {
        WorldCell* from = level->look_up_sector(source);
        PcGeom* geom = plain_geom(from);
        if (geom == nullptr) {
            get_log("fixtures: \"%s\" is a copy of sector %08x, which %s - not placed", fixture.id.c_str(), source,
                    from == nullptr ? "the level hasn't got" : "has no meshes of its own to copy");
            return false;
        }
        box.add(*geom->fetch_bounds());
    }
    for (uint32_t part = 0; part < fixture.of.size(); ++part) {
        if (level->look_up_sector(rt::light_fixture_sector(fixture.id, part)) != nullptr) {
            get_log("fixtures: the level has a sector %08x already - \"%s\" not placed",
                    rt::light_fixture_sector(fixture.id, part), fixture.id.c_str());
            return false;
        }
    }
    const std::array<float, 3> middle = box.middle();
    const std::array<float, 3> move{fixture.at[0] - middle[0], fixture.at[1] - middle[1], fixture.at[2] - middle[2]};
    get_log("fixtures: \"%s\" - %zu sector%s copied, moved by (%.3f, %.3f, %.3f), turned %.1f degrees", fixture.id.c_str(),
            fixture.of.size(), fixture.of.size() == 1 ? "" : "s", static_cast<double>(move[0]), static_cast<double>(move[1]),
            static_cast<double>(move[2]), static_cast<double>(fixture.turn));
    for (uint32_t part = 0; part < fixture.of.size(); ++part) {
        const uint32_t name = rt::light_fixture_sector(fixture.id, part);
        const uint32_t made = level->clone_sector_named(core::at(fixture.of, part), level, 0, false, name);
        WorldCell* copy = made != 0U ? level->look_up_sector(made) : nullptr;
        PcGeom* geom = plain_geom(copy);
        if (geom == nullptr) {
            get_log("fixtures: \"%s\": sector %08x couldn't be copied", fixture.id.c_str(), core::at(fixture.of, part));
            if (copy != nullptr) {
                level->delete_sector_named(made);
            }
            return false;
        }
        st.now.sectors.push_back(made);
        for (MeshRef* mesh : geom->mesh_run()) {
            if (mesh != nullptr) {
                mesh->place_by(middle, fixture.turn * kDegree, move);
            }
        }
        // (a full copy's box isn't copied with it: the source's, where the copy stands)
        const maths::BBox from = *plain_geom(level->look_up_sector(core::at(fixture.of, part)))->fetch_bounds();
        Box placed;
        for (unsigned corner = 0; corner < 8; ++corner) {
            placed.add(rt::light_fixture_point(fixture, middle,
                                               {(corner & 1U) != 0U ? from.max.x : from.min.x,
                                                (corner & 2U) != 0U ? from.max.y : from.min.y,
                                                (corner & 4U) != 0U ? from.max.z : from.min.z}));
        }
        maths::BBox& bounds = *geom->fetch_bounds();
        bounds = from;
        bounds.min.x = placed.min[0], bounds.min.y = placed.min[1], bounds.min.z = placed.min[2];
        bounds.max.x = placed.max[0], bounds.max.y = placed.max[1], bounds.max.z = placed.max[2];
        // (never collided with: its collision's copy is out of the scene's grid - clone_sector_named without its flag -
        // and off)
        copy->enable_collision(false);
    }
    return true;
}

void put_in(State& st, WorldScene* level, const rt::LightFile& file)
{
    std::size_t placed = 0;
    for (const rt::LightFixture& fixture : file.fixtures) {
        placed += place(st, level, fixture) ? 1U : 0U;
    }
    get_log("fixtures: %zu of the light file's %zu fixtures placed in the level - copies of its own sectors", placed,
            file.fixtures.size());
}

} // namespace

void sync()
{
    State& st = state();
    WorldScene* level = get_main_scene();
    const rt_light_world::OpeningsNow now = rt_light_world::fixtures_now();
    if (st.made && st.now.level == level && st.now.key == now.key) {
        return;
    }
    take_out(st);
    // (a parked level back in the list: its fixtures are still in it)
    const auto back = std::ranges::find_if(st.parked, [level](const Placed& p) { return p.level == level; });
    if (back != st.parked.end()) {
        st.now = std::move(*back);
        st.made = true;
        st.parked.erase(back);
        if (st.now.key == now.key) {
            return;
        }
        take_out(st);
    }
    st.now.key = now.key;
    st.now.level = level;
    st.made = true;
    if (level != nullptr && now.file != nullptr && !now.file->fixtures.empty()) {
        put_in(st, level, *now.file);
    }
}

void remove() { take_out(state()); }

void scene_unloaded(const WorldScene* scene)
{
    State& st = state();
    std::erase_if(st.parked, [scene](const Placed& p) { return p.level == scene; });
    if (scene == nullptr || scene != st.now.level) {
        return;
    }
    // (the level's scene went with the copies in it)
    st.now = {};
    st.made = false;
}

} // namespace render::light_fixtures
