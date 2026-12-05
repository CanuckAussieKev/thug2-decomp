#pragma once

// NOT ORIGINAL - the light files' draft tool (round LD2, docs/design/lights-data.md): the original's bake read as
// evidence of lamps, never as light. Nothing here runs in a normal game.
//
// Two runs make a level's draft light file:
//   - the relit bake (render_pc/draft/relit_bake.h - `thug2-decomp.exe -relit-bake <level>`, tools/game/relit_bake.ts):
//     the bake taken apart and the lamps inferred from it (engine/gfx/draft/rt_relit.h - LAMPS1-6's rules, the fixture
//     models, the light cards, the baked sun's fit), written as the level's relit data
//     (thug2-decomp-relit\<scene>.relit - engine/gfx/draft/relit_data.h);
//   - the draft ([debug] lights_draft=1 or lamp_inventory=1 - render_pc/draft/lamp_inventory.h, tools/game/lights_draft.ts
//     collect): the world's meshes as the game shows them (noon and night) matched with that data by their content, and
//     the data's lamps that show light written as a light file (thug2-decomp-lights-draft\<scene>.json), with the
//     inventory's table.
// This file is the draft's side of the data: the level's relit data read and the world's meshes matched with it - only
// while one of those debug settings is on (draft_wanted). The game itself lights a level from its light file alone
// (render_pc/rt_light_world.h).
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "engine/gfx/draft/rt_relit.h"
#include "render_pc/rt_light_world.h"

namespace render {

struct MeshRef;
namespace rt {
struct RelitDataMesh;
struct RelitLevelData;
} // namespace rt

namespace relit_draft_world {

using WorldMesh = rt_light_world::WorldMesh;

// A world mesh as the relit bake and the draft read it (rt_light_world.h read_mesh, with the bake's evidence: the made
// vertices' sources, the file's own triangles - mesh_smoothing.h - and the content hashes the relit data keys it by).
struct BakeMesh {
    rt::RelitMesh mesh;
    std::vector<uint8_t> animated;
    uint64_t content = 0;
    uint64_t original = 0; // (round LV) its content as the level's file gives it (relit_mesh_original)
    bool card = false;    // one of the original's light cards (WorldMesh::glow)
    bool blended = false; // drawn blended over what is behind it, not the bake's shadow
    bool object = false;  // an object's mesh where it stands (WorldMesh::object)
    uint64_t model = 0;   // ... and its content in its own space: the same model's mesh at every place
};
bool read_world_mesh(const WorldMesh& world, BakeMesh* out);

// Whether a draft is wanted this run ([debug] lights_draft or lamp_inventory): only then is the relit data read.
[[nodiscard]] bool draft_wanted();
// Each frame while a draft is wanted (rt_record's relit work): the world's meshes matched with the level's relit data.
void update(std::span<const WorldMesh> world, bool stable);
// The level's relit data and the world meshes matched with it, as they stand now: each one's mesh, its vertices and
// triangles as read (world space - an object's where it stands), its mesh in the data (its emitting vertices: the lamps'
// own surfaces) and whether it is a light card. Null: no data for this world. The pointers live until the next update.
struct InventoryMesh {
    const MeshRef* mesh = nullptr;
    const void* object = nullptr;
    const rt::RelitMesh* read = nullptr;
    const rt::RelitDataMesh* data = nullptr;
    bool glow_card = false;
};
[[nodiscard]] const rt::RelitLevelData* inventory_meshes(std::vector<InventoryMesh>* out);

} // namespace relit_draft_world
} // namespace render
