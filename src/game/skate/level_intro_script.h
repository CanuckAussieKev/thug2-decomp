#pragma once

#include <cstdint>

namespace script {
class Struct;
class Context;
} // namespace script

// NOT ORIGINAL (round T3INTRO) - THPS3's level intro script, for THPS3's game flow where the level layer runs it (its
// free-skate levels: career_moves.h place_level_layer). THPS3's skate module keeps one intro script (+0x494) and a
// one-shot "run the intro" flag (+0x490); its game flow (gameflow.qb) asks for them:
//   GameFlow_Startup  `if ShouldRunIntroScript { DisablePause  SpawnLevelScript target=once_on_startup ... }`, then
//                     `while { if IntroScriptFinished {break} wait 1 gameframe }`
//   GameFlow_End      `SpawnLevelScript target=once_on_exit`, then the same wait.
// The level's scripts are named by its level structure's once_on_startup / once_on_exit (THPS3's levels.qb
// master_level_list entry's, which the converter writes into the ported level's structure - core level_port
// ported_levels.ts). The flag, as THPS3.exe keeps it:
//   set      by a level's load when its load script isn't the level loaded before (0x00438BA0, called by
//            LoadRequestedLevel 0x0043A4C0: a retry, which reloads nothing, and the same level chosen again don't set
//            it), and by ReinsertSkaters (0x00422880 - THPS3's network level change; THUG2's loads the level: the load's
//            rule). Here: Skate::enter_stage's level (THUG2's level is its load script) - level_loading. (THPS3 sets 0
//            for its custom park, the park editor's level, whatever came before. Not mapped, as it can't arise: the
//            layer that asks - THPS3's game flow - is placed only for a converted THPS3 level, and THPS3's custom park
//            is not converted; THUG2's park levels run THUG2's game flow, which never asks.)
//   cleared  by ShouldRunIntroScript (0x00422AD0), which answers it once: also cleared when the game mode lacks
//            should_run_intro_camera (0x00433FC0 - THUG2's game modes have the same flag), when the game is paused (the
//            pause manager's +0x49, set by PauseGame 0x0041E910 -> 0x00449EB0 - THUG2's front end paused, frozen or
//            live) and while a replay plays back (DAT_00850BC0 & 6 - THUG2 plays no replays: never).
// The intro script is THPS3's spawned by SpawnLevelScript (0x00422620): the level's <target> script made on the local
// skater (0x004384D0), given its first Update at once (0x00427940), then the skater's camera updated once (0x004B8840(0):
// THUG2's chase camera and camera movies - level_intro_script.cpp update_skater_camera); stepped once per call by IntroScriptFinished
// (0x00422BA0 -> 0x00437C10: "No intro script" true without one; true when its Update finds it ended - "Finished intro
// script", deleted -; else false); deleted by the level's cleanup (0x00438880) - level_tidied (Skate::tidy_up).
namespace ported_career::level_intro {

// Skate::enter_stage: `level` (its load script) about to load.
void level_loading(uint32_t level);
// Skate::tidy_up: the level's session cleaned up.
void level_tidied();

// NOT ORIGINAL (round TWINTH22) - while set, ShouldRunIntroScript answers false: the twin's --career with THPS3, whose
// side has its own ShouldRunIntroScript answer false (the recorder's skip_intro) - both careers start their runs without
// the level's intro (devtools/twin.cpp -twin-skip-intro). Off in every game.
void suppress_for_twin(bool on);

bool cfunc_should_run_intro_script(script::Struct* params, script::Context context);
bool cfunc_spawn_level_script(script::Struct* params, script::Context context);
bool cfunc_intro_script_finished(script::Struct* params, script::Context context);

} // namespace ported_career::level_intro
