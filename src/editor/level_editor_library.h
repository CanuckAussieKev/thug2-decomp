#pragma once

#include <cstdint>
#include <span>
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
//
// Things drawn by their sectors (round EDCONTENT3): a LevelObject is drawn and collided by the scene sector of its name
// (content_rules::NodeFacts::drawn_by_sector) - every bouncy thing of the game's levels is one, and has no model field.
// Each new one gets a sector of its own name, a copy of its definition's (scenery::sector_for_object): in its own level
// the level's sector, in another an object pack's - its level's sectors of the definition's members cut out by the
// content pipeline (prop_packs.ts extract-objects, content::ask_object_pack) the first time, loaded beside the level
// (props::load) - and its record says which pack (`pack=`): a reopen loads it again, the bake copies the pack's sector
// into the level's scene and collision under the thing's name (tools/game/apply_layout.ts). Alike only with their own
// sectors: one definition per level and node.
//
// Sets (round EDCONTENT2): a level's bouncy things are its sets - those whose names share a stem
// (content_rules::set_stem, as the Place palette's "Bouncy set" entries) - and a set is one definition: placed whole,
// its members as their level placed them about the cursor (content_rules::pin_anchor_point), each turned as there; one
// `make` record a member, one undo step for the set.
//
// Sounds (round EDCONTENT2): the game's sounds are what the levels' scripts load - every LoadSound statement of each
// level structure's level_sfx_qb, level_qb and qb (content_rules::read_sound_loads; FLAG_PERM ones are always loaded
// already). A sound the level hasn't loaded is loaded when something of the editor's needs it - an emitter playing it
// (the Place palette's, the Game Library's, a layout's `emitter` record, a baked ed_sound), a script file playing it by
// name (PlaySound / Obj_PlaySound) - by the game's own LoadSound, with the arguments the level that loads it gives
// (its volume, dropoff, pitch, Doppler / reverb flags), into the level's table (gone with the level, as its own). The
// records keep only the sound's name: the file comes from the game's scripts again, so a baked copy plays it too.
namespace frontend::level_editor::library {

// A thing any level has.
struct Definition {
    content_rules::Kind kind = content_rules::Kind::kNone;
    std::string level;  // (its level's scene name, as the level structure's level=)
    uint32_t source = 0; // (the node it was read from)
    std::string label;
    V3 source_pos{};
    std::vector<fields::Edit> fields; // (portable_fields)
    // A set (bouncy things sharing a stem): its members, each as its level placed it (empty: one thing - the above).
    struct Member {
        uint32_t source = 0;
        V3 pos{};
        float yaw = 0.0F;
        std::vector<fields::Edit> fields;
        std::string name; // (round EDCONTENT3: its node's name as its level's file has it - 0x<hex> without one)
    };
    std::vector<Member> members;
    // (round EDCONTENT3) Drawn by their scene sectors (LevelObjects): placed in another level as copies of an object
    // pack's sectors (content::ask_object_pack - its name `name`: the set's stem, the thing's name), in this level as
    // copies of the level's own (scenery::sector_for_object).
    bool drawn_by_sector = false;
    std::string name;
};
// Every level's things, read the first time they're asked for (sorted by kind, then label).
const std::vector<Definition>& definitions();

// A new thing of definition `index` at `at`, turned `yaw` radians - one undo step, selected (a set: all its members,
// about `at`, each turned as its level had it). Null (`message`): not made (the first member's object for a set).
// (round EDCONTENT3) Another level's things drawn by their sectors whose object pack isn't cut out yet: null and
// `*pending` - placed so once it is, if the level is still up.
objects::GameEntity* place(int index, V3 at, float yaw, std::string* message, bool* pending = nullptr);

// A sound the game's levels load.
struct GameSound {
    content_rules::SoundLoad load;
    std::string level; // (the first level, by name, whose scripts load it)
};
// The game's sounds, read the first time they're asked for (sorted by file).
const std::vector<GameSound>& sounds();
// Sound `name` loaded if the level hasn't it (true: it's there now). Tried once a level for each name.
bool load_sound(uint32_t name);
// A sound emitter of game sound `index` at `at` (the sound loaded first) - one undo step, selected.
bool place_sound(int index, V3 at, float yaw, std::string* message);
// A script file the editor defines (level_editor_script.cpp): the sounds it plays by name loaded.
void load_sounds_played(std::span<const uint8_t> qb);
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
// (new things: an edited copy's, or a baked level's own) get their assets loaded before they're made.
void load_assets_of_array(uint32_t array);

} // namespace frontend::level_editor::library
