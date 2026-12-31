#pragma once

#include <array>
#include <span>
#include <string>
#include <string_view>
#include "engine/file/file_load.h"

// NOT ORIGINAL - the data overlay (ours, added at the user's request; not the game's and not PartyMod's): game files
// made by tools/pipeline/menu_level/make_menu_level.ts from the game's own (the playable skate shop, the level select's extra
// signs, the THPS4 levels, the pause menu's LEVEL EDITOR, the standard main menu) in a folder next to the exe,
// thug2-decomp-data, read before the game's archives and data folder (packs::ReadIn / load_file_into, FileLoad::unseal / Exist,
// the async file system).
//   - Files at the top of the folder are always used.
//   - Files in its front_end folder are used first (always: the new front end's menus - new_frontend.h menus_from_overlay).
//   - Files in its anteara folder (anteara\front_end first while the front end is on) are used before both while
//     thug2-decomp.ini [features] anteara_mod=1 (default 0): Anteara Mod, the user's own 2010/2011 script mod
//     (tools/anteara/README.md). make_menu_level.ts writes there the mod's complete script set - its qdir.txt, every
//     file it lists, localtext.qb - made from the game's loose Data\scripts with the mod's changes and this overlay's
//     own edits (levels, level select, LEVEL EDITOR, the front end's roundbar menu) re-applied. Off: the game as
//     before. One switch for the whole mod for now (per-feature switches would go in the mod's scripts).
//   - In a network game a file's network variant is used in its place, whatever the file: <name>_network.<...> beside
//     <name>.<...> (network_variant). The converters write one for each file of a level that a network game has other
//     than every other mode (round NETSCOPE: a compatibility profile's edits in network games only -
//     thug2-level-converter-core level_port/mode_layers.ts; tools/pipeline/thug2_levels/thugpro_apply.ts for THUG2's
//     own levels): the level's scripts and nodes, scene, collision, collision trees, textures, a model. The game keeps
//     the name it asked for.
namespace frontend::data_overlay {

// The overlay folder (<game folder>\thug2-decomp-data).
const std::string& get_folder();

// Whether that folder exists (a game folder as the original has it, without the overlay: false).
bool is_present();

// The overlay's file for a game file name ("levels\mainmenu\mainmenu.qb", "data/..." or a development machine's
// "c:\...\data\..." path), if it exists: its full path in `path`.
bool get_overlay_path(const char* name, std::span<char, file::kOverlayPathSize> path);

// A file name's network variant: "_network" before the file's first dot (levels\foun\foun.col.xbx ->
// levels\foun\foun_network.col.xbx) - the converters' networkName (core level_port/mode_layers.ts).
std::string network_variant(std::string_view name);

// [features] anteara_mod (read once; logs a line at start-up when on).
bool anteara_mod();

// The folders under the overlay folder a file is looked for in, first match wins ("anteara\front_end\",
// "anteara\", "front_end\", "" - the last always): Anteara Mod's while it's on, the front end's while the
// skate-shop front end is on. Returns how many are in `folders`.
int search_folders(bool anteara, bool front_end, std::array<const char*, 4>& folders);

// The game file name as the overlay keeps it: '/' as '\', lower case, without anything up to "data\" (exposed for
// the self-tests).
void overlay_name(const char* name, std::array<char, file::kOverlayPathSize>& out);

} // namespace frontend::data_overlay
