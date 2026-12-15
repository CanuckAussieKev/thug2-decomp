#pragma once

#include <cstdint>

// NOT ORIGINAL (round RESIDENTFE) - which levels keep their scenes loaded (engine/gfx/resident_scenes.h) and when they
// are loaded: the front-end levels - THUG2's main menu (its level structure's frontend_level) and every career's front
// end (the careers table's front_end: THPS4's Load_practice, THPS3's Load_thps3_skateshop, the careers to come by the same
// entry). A level change between two of them parks the old level's scenes and puts the new level's back - no scene
// load and no loading screen; everything else a level change does (Cleanup's objects, scripts, assets, the level's
// .qb files; the load script's node array, level scripts, objects, lights, fog, sky, time of day and music) runs as
// always, and the skate module's level is the new one (LevelIs answers as before). Not in a network or split-screen
// game (their levels load as the original's).
namespace ported_career::resident_front_end {

// Whether the level of load script `load` keeps its scenes.
[[nodiscard]] bool keeps_scenes(uint32_t load);
// Skate::change_level, before its Cleanup: the change from `from` to `to` keeps the scenes when both keep them.
void level_changing(uint32_t from, uint32_t to);
// Skate::change_level, after its Cleanup (a soft switch logs its time so far).
void cleaned_up();
// Skate::enter_stage, before the load script of `level` runs (a soft switch logs its time so far).
void level_launching(uint32_t level);
// Skate::enter_stage, after the load script of `level` ran: a front-end level loaded behind its loading screen
// preloads the other front-end levels' scenes (their sky, scene and collision - with the .pre files their level
// structures name), logging the time and the memory it took.
void level_launched(uint32_t level);

} // namespace ported_career::resident_front_end
