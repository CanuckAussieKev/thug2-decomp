#pragma once

#include "engine/script/context.h"

namespace script {
class Struct;
} // namespace script

// NOT ORIGINAL (round PORTGAP) - the ported levels' tests of the engine's state that THUG2 has no command for: Project 8's
// and Proving Ground's scripts the converters bring (thug2-thp8-level-converter, thug2-thpg-level-converter: every file
// of the game's qb.pak a source) test them, and a test the port leaves out is answered false - the branch the source ran
// when the answer was true never ran. These answer them from THUG2's own state, with the meaning the source's scripts
// give them (neither game's executable is read: THAW's reference build has none of these commands). Registered by name
// at start-up (ported_career::register_script_functions); the converters keep the statements because core's
// level_port/thug2_cfuncs.ts ENGINE_CFUNC_NAMES lists them.
namespace ported_career::level_queries {

// ScriptIsRunning <name>: whether a spawned script is running `name` or has it on its call stack - what KillSpawnedScript
// name=<name> would stop (script::script_refers_to, 0x00472C50; the original's 0x00473FA0 walk). Proving Ground's
// wait_for_script_to_finish name=<script> waits on it a frame at a time (its crib's Bink and autosave scripts, the video
// editor's), crib_play_bink tests its own delay scripts.
bool cfunc_script_is_running(script::Struct* params, script::Context context);

// IsLoadingScreenActive: whether the loading screen is up (render::EngineParts::loading_screen_up: DisplayLoadingScreen
// until HideLoadingScreen). Proving Ground's ve_show_loading_screen / cas_show_loading_screen show one only when none is.
bool cfunc_is_loading_screen_active(script::Struct* params, script::Context context);

// MC_HasActiveFolder: whether the memory card has an active save folder. Proving Ground's save system keeps its progress
// in a folder of the card it opens (MC_EnumerateFolders, MC_LoadTOCInActiveFolder); THUG2's card is one folder, the PC's
// save folder, so with the card there (CardIsInSlot, save_cards::card_is_in_slot) its folder is the active one.
bool cfunc_mc_has_active_folder(script::Struct* params, script::Context context);

// GetNowPlayingTrackInfo: the track the music is playing as `trackartist` and `tracktitle` in the script's parameters
// (strings), true; false with nothing written when no track of the game's playlist is playing (the music off, a user
// soundtrack, between tracks). The title is the music's own ("band: track title" - audio::track_title_at): its band and
// its track title; one without ": " is all title. Proving Ground's ticker and playlist menu show it ("NOW PLAYING: %a -
// %t"), its crib_music_update waits for a track before it changes the playlist.
bool cfunc_get_now_playing_track_info(script::Struct* params, script::Context context);

// The commands above installed.
void register_script_functions();

} // namespace ported_career::level_queries
