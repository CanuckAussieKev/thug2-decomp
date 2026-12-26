#pragma once

#include <cstdint>

namespace script {
class Struct;
}

// NOT ORIGINAL (round RESIDENTFE) - which levels keep their scenes loaded (engine/gfx/resident_scenes.h) and when they
// are loaded: the front-end levels - THUG2's main menu (its level structure's frontend_level) and every career's front
// end (the careers table's front_end: THPS4's Load_practice, THPS3's Load_thps3_skateshop, the careers to come by the same
// entry). A level change between two of them parks the old level's scenes and puts the new level's back - no scene
// load and no loading screen; everything else a level change does (Cleanup's objects, scripts, assets, the level's
// .qb files; the load script's node array, level scripts, objects, lights, fog, sky, time of day and music) runs as
// always, and the skate module's level is the new one (LevelIs answers as before). Not in a network or split-screen
// game (their levels load as the original's).
namespace ported_career::resident_front_end {

// The level structure whose load_script is `load` (levels.qb's Level_<x>; the overlay's the same way), or null.
[[nodiscard]] script::Struct* level_structure(uint32_t load);
// (round TWINTH11) Whether the levels of load scripts `one` and `other` are one place: the same level, or level
// structures naming the same scene, sky and node array (THUG2's main-menu level in THPS4's skate shop and THPS4's
// career's front end, Load_practice - make_menu_level's home_front_end.ts).
[[nodiscard]] bool same_scenes(uint32_t one, uint32_t other);
// Whether the level of load script `load` keeps its scenes.
[[nodiscard]] bool keeps_scenes(uint32_t load);
// (round RESUMELIVE) A change between two front-end levels as the player sees it, for whatever is drawn over it: both only
// log their time. `screen_change_asked`: the press - a script asked for `level` (Skate's level request), nothing has
// changed yet, the game's thread isn't held up before the next frame. `next_screen_up`: the new front end has the next
// level's first screen (its main menu, a career's skater select...) up, drawn from this frame on.
void screen_change_asked(uint32_t level);
void next_screen_up();
// Skate::change_level, before its Cleanup: the change from `from` to `to` keeps the scenes when both keep them. (round
// RESUMELIVE) Between two levels of one place - their structures name the same scene, sky and node array, and the array
// is as its file has it (no career's nodes in it) - it stays in the place (render::resident_scenes::stays_in_place):
// nothing of it is taken down or made again, and the game goes on through the change.
void level_changing(uint32_t from, uint32_t to);
// Skate::change_level, after its Cleanup (a soft switch logs its time so far).
void cleaned_up();
// Skate::enter_stage, before the load script of `level` runs (a soft switch logs its time so far). (round FEHOME) Its
// level structure's node_names (a structure {<another level's node name>=<its own node> ...}) become the node manager's
// name aliases (level_nodes::set_node_name_aliases: THUG2's front-end scripts name its main-menu level's spots - the
// level THUG2's front end runs in answers for them with its own), none without; its front_end_backdrop=1 is noted.
void level_launching(uint32_t level);
// (round FEHOME) Whether level `load` is the level loaded and its structure says the front end's screens are drawn
// over it (front_end_backdrop=1: the new front end's menus show it behind them, as over a game level, instead of
// their art).
[[nodiscard]] bool shows_level_behind_screens(uint32_t load);
// Skate::enter_stage, after the load script of `level` ran: a front-end level loaded behind its loading screen
// preloads the other front-end levels' scenes (their sky, scene and collision - with the .pre files their level
// structures name), logging the time and the memory it took.
void level_launched(uint32_t level);
// (round RESUMELIVE) Once a frame, with the level loaded: while a front-end level is up and nothing is loaded, the clips
// the next press needs are brought in, a few a frame (engine/script/clips_ahead.h): the ported careers' tricks' (each
// entry's trick_anims, and its skater's skeleton's: its cas_set's skater_asset_info - those with saved progress first) and the clips THUG2 loads with every level but a front-end one
// (load_unloadable_anims). Not in a network or split-screen game.
void tick_frame(uint32_t level);

// (round FEHOME3) The start-up's first view - Skate::start_callback, after the start-up's loading screen, before the
// rest of the start-up's loads: a front-end level whose structure names its first view (first_view="<a camera clip>":
// the home front end's main-menu camera) is the first thing drawn. Its scenes (sky, scene, collision) are loaded as
// resident scenes (preload), put in the scene list and drawn from the clip's first frame (objects::camera_pose_from_clip,
// as its camera animation places the camera; round MENUCAM: the user's saved main-menu camera instead when there is one -
// game/front_end/menu_camera.h) - frames drawn outside the main loop under the loading screen's cover
// until the first ready one (render_pc/load_cover.h: the same rule as a level's first frames) - and that frame is then
// kept up (DisplayLoadingScreen freeze: no picture, no bar, no console over it) while the start-up goes on behind it.
// The level change to that level then keeps them (level_changing: a change from no level to the level of the first view
// is a soft switch - its LoadScene puts them back, nothing loaded), and the kept frame stays until the level's own
// HideLoadingScreen. False - nothing shown - without such a level, with a level asked for on the command line / in the ini (-level,
// -edit), in the editor mode, or when its scene doesn't load. Logged ("first view: ...").
[[nodiscard]] bool show_first_view();

} // namespace ported_career::resident_front_end
