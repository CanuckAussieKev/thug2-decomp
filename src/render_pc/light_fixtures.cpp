// NOT ORIGINAL - (round REMASTER2) the level's placed light fittings (light_fixtures.h).
#include "render_pc/light_fixtures.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include <gsl/pointers>

#include "base/core/checked_index.h"
#include "base/core/down_cast.h"
#include "base/core/no_destroy.h"
#include "base/maths/shape_tests.h"
#include "engine/gfx/engine_geom.h"
#include "engine/gfx/engine_scene.h"
#include "engine/gfx/engine_scene_list.h"
#include "engine/gfx/light_file.h"
#include "engine/gfx/light_fixture.h"
#include "engine/gfx/sector.h"
#include "engine/memory/mem.h"
#include "formats/scene_format.h"
#include "platform/run_log.h"
#include "render_pc/geom.h"
#include "render_pc/pc_engine.h"
#include "render_pc/pc_scene.h"
#include "render_pc/rt_light_world.h"
#include "render_pc/scene_load.h"

namespace render::light_fixtures {

namespace {

// The level format's numbers for a plain lit mesh without a texture (as the levels' own untextured meshes carry them):
// a vertex of position, colour and one texture coordinate - no normal, as the level's own world meshes (their faces'
// normals are the surface's: a batten's faces are flat).
constexpr uint32_t kSectorFlags = 0x80000003U;   // texture coordinates, colours
constexpr uint32_t kMeshFlags = 0x20000U;
constexpr uint32_t kVertexFormat = 0x142U;       // XYZ | DIFFUSE | one texture coordinate
constexpr uint8_t kNormalOffset = 0;
constexpr uint8_t kColourOffset = 12;
constexpr uint8_t kTexCoordOffset = 16;
constexpr uint32_t kUntexturedShader = 4;        // an untextured pass's (pixel_shaders.cpp material_pixel_shader)
constexpr uint32_t kPassFlags = 0x1020U;         // smooth, ignore the vertex alpha: one untextured pass
constexpr uint32_t kPassFiltering = 0x10004U;
constexpr float kEnvTiling = 3.0F;
constexpr float kHalfGrey = 0.5F;
constexpr int kNoBone = -1;
constexpr const char* kSceneName = "light fixtures";

struct Vertex {
    std::array<float, 3> position{};
    uint32_t colour = 0;
    std::array<float, 2> uv{};
};
static_assert(sizeof(Vertex) == 24, "the level format's vertex: position, colour, one texture coordinate");

struct State {
    WorldScene* level = nullptr;         // the scene the fixtures stand in
    gsl::owner<PcScene*> own = nullptr;  // the scene they were built in: their materials' home while they stand
    std::vector<uint32_t> sectors;       // their sectors in `level`
    uint64_t key = 0;                    // the file's fixtures they were made from (rt_light_world.h fixtures_now)
    bool made = false;
    // a level's scene that left the scene list without being unloaded (engine/gfx/resident_scenes.h parks a front-end
    // level's scenes): its fixtures stay in it, and their own scene with them, until it comes back or is unloaded
    struct Parked {
        WorldScene* level = nullptr;
        gsl::owner<PcScene*> own = nullptr;
        std::vector<uint32_t> sectors;
        uint64_t key = 0;
    };
    std::vector<Parked> parked;
};

State& state()
{
    static core::NoDestroy<State> made;
    return made.get();
}

class Bytes {
public:
    template <typename T> void put(const T& value)
    {
        const auto* from = reinterpret_cast<const uint8_t*>(&value); // (plain numbers, the file's little-endian)
        bytes_.insert(bytes_.end(), from, from + sizeof(T));
    }
    void zeros(std::size_t count) { bytes_.insert(bytes_.end(), count, uint8_t{0}); }
    void raw(const void* data, std::size_t size)
    {
        const auto* from = static_cast<const uint8_t*>(data);
        bytes_.insert(bytes_.end(), from, from + size);
    }
    [[nodiscard]] const std::vector<uint8_t>& bytes() const { return bytes_; }

private:
    std::vector<uint8_t> bytes_;
};

// A material of one untextured pass (scene_format.h read_material's fields, in its order).
void put_material(Bytes* out, uint32_t checksum)
{
    out->put(checksum);            // checksum
    out->put(checksum);            // its name's
    out->put(uint32_t{1});         // passes
    out->put(uint32_t{1});         // alpha reference
    out->put(uint8_t{0});          // sort flag
    out->put(0.0F);                // sort key
    out->put(uint8_t{0});          // keep culling
    out->put(uint8_t{0});          // two sided
    out->put(int32_t{0});          // depth bias
    out->put(uint8_t{0});          // no extra words
    out->put(0.0F);                // specular power
    out->put(uint32_t{0});         // pass: no texture
    out->put(kPassFlags);
    out->put(uint8_t{0});
    out->put(kHalfGrey);
    out->put(kHalfGrey);
    out->put(kHalfGrey);
    out->put(uint32_t{0});         // blend mode
    out->put(uint32_t{0});         // fixed alpha
    out->put(uint32_t{0});         // U addressing
    out->put(uint32_t{0});         // V addressing
    out->put(kEnvTiling);
    out->put(kEnvTiling);
    out->put(kPassFiltering);
    out->zeros(scene_format::kSkippedPassBytes); // (no texture: its mip words skipped)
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
    void add(const rt::FixturePart& part)
    {
        for (const rt::FixtureVertex& v : part.vertices) {
            add(v.position);
        }
    }
    [[nodiscard]] std::array<float, 4> sphere() const
    {
        const std::array<float, 3> c{(min[0] + max[0]) * 0.5F, (min[1] + max[1]) * 0.5F, (min[2] + max[2]) * 0.5F};
        const float r = std::sqrt(((max[0] - c[0]) * (max[0] - c[0])) + ((max[1] - c[1]) * (max[1] - c[1])) +
                                  ((max[2] - c[2]) * (max[2] - c[2])));
        return {c[0], c[1], c[2], r};
    }
};

// A sector's mesh: its own fields, then its body (scene_format.h).
void put_mesh(Bytes* out, const rt::FixturePart& part, uint32_t material, uint32_t colour)
{
    Box box;
    box.add(part);
    out->put(box.sphere());
    out->put(box.min);
    out->put(box.max);
    out->put(kMeshFlags);
    out->put(material);
    const std::vector<uint16_t> strip = rt::fixture_strip(part);
    out->put(uint32_t{1}); // one index list (dropped by the PC's loader: the mesh's own strip follows)
    out->put(static_cast<uint32_t>(strip.size()));
    out->raw(strip.data(), strip.size() * sizeof(uint16_t));
    out->put(static_cast<uint16_t>(strip.size())); // the body's eight index buffers: the strip, seven empty
    out->raw(strip.data(), strip.size() * sizeof(uint16_t));
    for (int level = 1; level < scene_format::kIndexBuffers; ++level) {
        out->put(uint16_t{0});
    }
    out->put(static_cast<uint8_t>(sizeof(Vertex)));
    out->put(static_cast<uint16_t>(part.vertices.size()));
    out->put(uint8_t{1}); // one vertex buffer
    out->put(uint8_t{0}); // (not bone-scaled)
    out->put(static_cast<uint32_t>(part.vertices.size() * sizeof(Vertex)));
    for (const rt::FixtureVertex& v : part.vertices) {
        out->put(Vertex{.position = v.position, .colour = colour, .uv = {0.0F, 0.0F}});
    }
    out->put(kVertexFormat);
    out->put(uint32_t{0});
    out->put(kNormalOffset);
    out->put(kColourOffset);
    out->put(kTexCoordOffset);
    out->put(uint8_t{0});  // no per-vertex bytes
    out->put(int32_t{1});  // one level of detail
    out->put(kUntexturedShader);
}

// The fixtures as a scene in the level format: two materials, a sector a fixture (its body's mesh and its lens's).
std::vector<uint8_t> scene_bytes(std::span<const rt::LightFixture> fixtures, std::vector<uint32_t>* sectors)
{
    Bytes out;
    out.put(uint32_t{1}); // the header's three words
    out.put(uint32_t{1});
    out.put(uint32_t{1});
    out.put(uint32_t{2});
    put_material(&out, rt::kLightFixtureBody);
    put_material(&out, rt::kLightFixtureLens);
    std::vector<rt::FixtureMesh> meshes;
    for (const rt::LightFixture& fixture : fixtures) {
        rt::FixtureMesh mesh;
        if (!rt::fixture_mesh(fixture, &mesh)) {
            get_log("fixtures: %s has no shape (its size or its directions) - not placed", fixture.id.c_str());
            continue;
        }
        sectors->push_back(rt::light_fixture_sector(fixture.id));
        meshes.push_back(std::move(mesh));
    }
    out.put(static_cast<int32_t>(meshes.size()));
    for (std::size_t i = 0; i < meshes.size(); ++i) {
        const rt::FixtureMesh& mesh = core::at(meshes, i);
        Box box;
        box.add(mesh.body);
        box.add(mesh.lens);
        out.put(core::at(*sectors, i));
        out.put(int32_t{kNoBone});
        out.put(kSectorFlags);
        out.put(uint32_t{2});
        out.put(box.min);
        out.put(box.max);
        out.put(box.sphere());
        put_mesh(&out, mesh.body, rt::kLightFixtureBody, rt::kFixtureBodyColour);
        put_mesh(&out, mesh.lens, rt::kLightFixtureLens, rt::kFixtureLensColour);
    }
    out.put(int32_t{0}); // no hierarchy
    return out.bytes();
}

// The fixtures' own scene let go of (its sectors and materials; the copies in the level are gone or go with it).
void drop_own(State& st)
{
    if (st.own != nullptr) {
        render::unload_scene(st.own);
        gsl::owner<WorldScene*> owned = memory::owned_element(static_cast<WorldScene*>(st.own));
        delete owned;
        st.own = nullptr;
    }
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
    if (st.level != nullptr && st.own != nullptr && !in_list(st.level)) {
        // (parked, not unloaded - scene_unloaded would have cleared it: kept as it is)
        st.parked.push_back({.level = st.level, .own = st.own, .sectors = std::move(st.sectors), .key = st.key});
        st.own = nullptr;
    } else if (st.level != nullptr) {
        for (const uint32_t sector : st.sectors) {
            st.level->delete_sector_named(sector);
        }
    }
    st.sectors.clear();
    st.level = nullptr;
    drop_own(st);
    st.made = false;
}

void put_in(State& st, WorldScene* level, const rt::LightFile& file)
{
    std::vector<uint32_t> names;
    const std::vector<uint8_t> bytes = scene_bytes(file.fixtures, &names);
    if (names.empty()) {
        return;
    }
    st.own = load_scene_from_memory(bytes.data(), bytes.size(), level->texture_set(), false, false, false);
    if (st.own == nullptr) {
        get_log("fixtures: the level's fixtures couldn't be built - none placed");
        return;
    }
    st.own->set_checksum(0);
    st.own->finish_load(kSceneName, nullptr);
    st.level = level;
    std::size_t placed = 0;
    for (const uint32_t name : names) {
        if (level->look_up_sector(name) != nullptr) {
            get_log("fixtures: the level has a sector %08x already - that fixture not placed", name);
            continue;
        }
        WorldCell* from = st.own->look_up_sector(name);
        const uint32_t made = from != nullptr ? st.own->clone_sector_named(name, level, 0, false, name) : 0U;
        WorldCell* copy = made != 0U ? level->look_up_sector(made) : nullptr;
        if (copy == nullptr || copy->geom_handle() == nullptr || from->geom_handle() == nullptr) {
            get_log("fixtures: sector %08x couldn't be put in the level", name);
            continue;
        }
        // (a full copy's box isn't copied with it: the source's, where it stands)
        *static_cast<Geom*>(copy->geom_handle())->fetch_bounds() = *static_cast<Geom*>(from->geom_handle())->fetch_bounds();
        st.sectors.push_back(made);
        ++placed;
    }
    get_log("fixtures: %zu of the light file's %zu fixtures placed in the level as sectors of its scene", placed,
            file.fixtures.size());
}

} // namespace

void sync()
{
    State& st = state();
    WorldScene* level = get_main_scene();
    const rt_light_world::OpeningsNow now = rt_light_world::fixtures_now();
    if (st.made && st.level == level && st.key == now.key) {
        return;
    }
    take_out(st);
    // (a parked level back in the list: its fixtures are still in it)
    const auto back = std::ranges::find_if(st.parked, [level](const State::Parked& p) { return p.level == level; });
    if (back != st.parked.end()) {
        st.level = back->level;
        st.own = back->own;
        st.sectors = std::move(back->sectors);
        st.key = back->key;
        st.made = true;
        st.parked.erase(back);
        if (st.key == now.key) {
            return;
        }
        take_out(st);
    }
    st.key = now.key;
    st.made = true;
    st.level = level;
    if (level != nullptr && now.file != nullptr && !now.file->fixtures.empty()) {
        put_in(st, level, *now.file);
    }
}

void remove() { take_out(state()); }

void scene_unloaded(const WorldScene* scene)
{
    State& st = state();
    for (auto parked = st.parked.begin(); parked != st.parked.end(); ++parked) {
        if (parked->level == scene) {
            State gone;
            gone.own = parked->own;
            st.parked.erase(parked);
            drop_own(gone);
            return;
        }
    }
    if (scene == nullptr || scene != st.level) {
        return;
    }
    // (the level's scene went with the copies in it: the materials they were drawn with can go now)
    st.sectors.clear();
    st.level = nullptr;
    st.made = false;
    drop_own(st);
}

} // namespace render::light_fixtures
