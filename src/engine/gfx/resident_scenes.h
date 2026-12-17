#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

// NOT ORIGINAL - (round RESIDENTFE) the front-end levels' scenes kept loaded: switching between THUG2's main menu and a
// career's skate shop needs no scene load and no loading screen.
//
// The original loads one level at a time: a level change (Skate::change_level) runs Cleanup, which unloads every scene
// with its collision and texture dictionary (unload_all_scenes), and the next level's load script loads its own
// (LoadScene, LoadCollision). Here a scene can be resident: loaded once and kept while it isn't the level's -
// out of the engine's scene list (engine_parts scene_list), so nothing draws it, collides with it or traces it (every
// consumer walks that list: the renderer, the collision grids, the ray-tracing scene, the time of day, the light
// worlds), with its texture dictionary, its collision and its ray-tracing meshes kept (they live as long as the scene).
// Exactly one level's scenes are in the list: the active level's.
//
//   - A level change whose old and new levels both keep their scenes (keep_through_change - the game decides which
//     levels: game/skate/resident_front_end.h) parks the old level's scenes instead of unloading them; any other level
//     change unloads every scene, the parked ones too (a game level loads with the memory the original had).
//   - LoadScene of a parked scene puts it back in the list (reactivate) - nothing read from disk; LoadCollision of a
//     scene put back with its collision loads nothing (collision_kept).
//   - preload: a scene (and its collision) loaded and parked at once - the game preloads the other front-end levels
//     while a front-end level loads behind its loading screen.
//   - stays_in_place (round RESUMELIVE): the level change in progress is between two levels of one place - the same scene,
//     sky and node array under two level structures (the game decides - resident_front_end.h). Nothing of the place is
//     taken down and nothing of it is made again: its scenes stay in the list, its objects live on with their scripts,
//     their clips, sounds and particles, and the game goes on between the press and the new level's screen.
//   - soft_switch: the level change in progress keeps its scenes (from keep_through_change(true) until the level's
//     HideLoadingScreen - switch_ended): the level's loading picture isn't shown for it; the frame kept before the change
//     stays up until that hide (round T3SEL), as the original's screen hid the level's start.
// A scene put back is the scene as it was left: its sectors as the old visit left them - the level's ParseNodeArray
// shows / hides and collides each level-geometry sector by its node again, as a restart of the level does.
namespace render {
struct WorldScene;
}

namespace render::resident_scenes {

// The level change about to run Cleanup keeps its scenes (true) or unloads them all (false). Set by the game before its
// Cleanup; a Cleanup without it (a script's, a network join's) unloads them all.
void keep_through_change(bool keep);
// The level change in progress stays in the place it is in (from the game's word before its Cleanup until it says the
// new level's load script ran).
void stay_in_place(bool stay);
[[nodiscard]] bool stays_in_place();
// Whether a scene named `name` is in the scene list.
[[nodiscard]] bool in_list(const char* name);
// Whether the level change in progress keeps its scenes (the soft switch): from keep_through_change(true) until
// switch_ended.
[[nodiscard]] bool soft_switch();
// The level's HideLoadingScreen: the soft switch over; its time since keep_through_change(true) in milliseconds (-1:
// none was in progress).
double switch_ended();
// The soft switch's time so far in milliseconds (-1: none in progress).
[[nodiscard]] double switch_ms();

// unload_all_scenes's part: true when the scenes in the list were parked (the change keeps them) - else every parked
// scene is unloaded and false returned (the caller unloads the list's as the original).
bool park_or_drop_parked();
// LoadScene's: the parked scene named `name` back at the end of the scene list (true), or false (not parked).
bool reactivate(const char* name);
// LoadCollision's: whether `scene`'s collision came back with it (put back by reactivate with its collision loaded).
[[nodiscard]] bool collision_kept(const void* scene);
// Whether a scene named `name` is parked.
[[nodiscard]] bool is_parked(const char* name);

// A scene loaded as LoadScene loads it (world_scene.h load_level_scene: its texture dictionary and the scene) and, with
// `collision`, its collision as LoadCollision; then parked. Nothing if it is in the list or parked already. Whether it
// was loaded. (The .pre files it is read from are the caller's.)
bool preload(const char* name, bool collision);

// The parked scenes, for what must reach every loaded scene (a device reset's buffers).
void for_each_parked(const std::function<void(WorldScene* scene)>& fn);
[[nodiscard]] std::size_t parked_count();

} // namespace render::resident_scenes
