#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "editor/level_editor.h"
#include "editor/level_editor_content_rules.h"

// NOT ORIGINAL - the level editor's library of new things (ours, round EDCONTENT - the audit's G6: "place a ped, a car,
// a pickup, a particle system, a bouncy thing or a moving object any level of the game has, not only copies of this
// level's").
//
// The definitions: every level's node array, read from its .qb (the level structures' qb=, levels.qb and the ports')
// by content_rules::read_level_file - nothing defined, nothing run, so another level's shared structures and scripts
// never meet this one's. A node is a thing by rule (content_rules::kind_of: its class, bouncy flag and links); things
// alike (one class, type, profile, model and texture: content_rules::definition_key) are listed once.
//
// A new thing: a node of the editor's own node array (as copies are - level_editor_objects.h) made of the definition's
// portable fields (content_rules::portable_fields: nothing that names its home level's nodes or scripts), its own name,
// place and turn, and CreatedAtStart; then created as the level's objects are. What it needs loaded is loaded first, by
// the engine's own means: its animation sets (AnimName / Extra_Anims - the allanims scripts that load them), a particle
// system's texture (LoadParticleTexture "particles\<name>", as a level's LoadAllParticleTextures does); its model loads
// on demand through the asset manager, as any object's.
//
// Layout record (version 2 still - an older reader keeps it as another module's):
//   make <name> <level> <source> pos=x,y,z yaw=<radians> f.<field>=<value>...
// tools/game/apply_layout.ts bakes it into the edited copy's node array as a node of its own, flagged ed_made: the
// edited copy's load loads its assets before the node array's objects are made (on_node_array_added).
namespace frontend::level_editor::library {

// A thing any level has.
struct Definition {
    content_rules::Kind kind = content_rules::Kind::kNone;
    std::string level;  // (its level's scene name, as the level structure's level=)
    uint32_t source = 0; // (the node it was read from)
    std::string label;
    V3 source_pos{};
    std::vector<fields::Edit> fields; // (portable_fields)
};
// Every level's things, read the first time they're asked for (sorted by kind, then label).
const std::vector<Definition>& definitions();

// A new thing of definition `index` at `at`, turned `yaw` radians - one undo step, selected. Null (`message`): not
// made.
objects::GameEntity* place(int index, V3 at, float yaw, std::string* message);
// The new things in the level now.
const std::vector<content_rules::Made>& made();
bool is_made(uint32_t name);
// Those of `names` that are the library's taken away - one undo step. How many.
int remove(const std::vector<uint32_t>& names);

// The layout's records (registered once: add_extension).
void prepare_all();
// Once a frame while the editor runs.
void tick_frame();
// The Content Browser's Game Library folder.
void folder_body(float scale);
// The automation channel's `fe editor make ...` (level_editor_shell.cpp).
std::string automation(const std::vector<std::string>& words);
// A node array the node manager just added (level_editor_layout.cpp's on_node_array_added): its nodes flagged ed_made
// (an edited copy's new things) get their assets loaded before they're made.
void load_assets_of_array(uint32_t array);

} // namespace frontend::level_editor::library
