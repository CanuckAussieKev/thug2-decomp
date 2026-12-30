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

// (round PORTGAP 4) Project 8's and Proving Ground's goal manager's questions about one goal, `goal=<id>`, answered by
// THUG2's goal manager for the goal of that id (none: a goal the manager hasn't - the ported levels bring no goal of
// theirs into it, so a free-skate level's scripts find none, as the source's do with no goal of the id). Never an
// assert for a missing goal, which THUG2's own GoalManager_ commands raise (name_then_goal).
// GMan_GoalExists goal=<id>: whether the manager has the goal. Proving Ground's goal_wait_retry_zone_load waits a frame at
// a time, after a goal's retry changed the level, until the goal is there again.
bool cfunc_gman_goal_exists(script::Struct* params, script::Context context);
// GMan_GoalIsActive goal=<id>: the goal is there and running (Objective::is_operative - GoalManager_GoalIsActive's test).
bool cfunc_gman_goal_is_active(script::Struct* params, script::Context context);
// GMan_GoalIsInitialized goal=<id>: the goal is there and set up (Objective::is_prepared).
bool cfunc_gman_goal_is_initialized(script::Struct* params, script::Context context);
// GMan_HasWonGoal goal=<id>: the goal was won (GoalManager::has_beaten_goal - GoalManager_HasWonGoal's test: also a goal
// the manager has only the saved data of).
bool cfunc_gman_has_won_goal(script::Struct* params, script::Context context);
// GMan_GoalIsFinishedDeactivating goal=<id>: the goal's deactivation is over - true unless it is there and still active.
// The source's goals end over frames (goal_generic_exit_menu deactivates the goal, then waits a frame at a time on this
// before it goes on); THUG2's deactivation is done when GoalManager_DeactivateGoal returns, so a goal no longer active
// has finished, and one the manager hasn't has nothing to finish.
bool cfunc_gman_goal_is_finished_deactivating(script::Struct* params, script::Context context);
// GMan_GoalIsFinishedUninitializing goal=<id>: likewise for uninitializing - true unless the goal is there and still set
// up (Objective::is_prepared).
bool cfunc_gman_goal_is_finished_uninitializing(script::Struct* params, script::Context context);

// (round PORTGAP 4) IsCompositeObjectManagerEnabled: always true. THAW's (THAW's reference build 0x004843D0) reads a byte
// its start-up sets to 1 and nothing clears (0x00430FB6): true while the game plays, so its particle_scripts.qb
// CreateGameObject makes the particle object with CreateCompositeObject. THUG2's composite object manager is up from
// start-up too.
bool cfunc_is_composite_object_manager_enabled(script::Struct* params, script::Context context);

// The commands above installed.
void register_script_functions();

} // namespace ported_career::level_queries
