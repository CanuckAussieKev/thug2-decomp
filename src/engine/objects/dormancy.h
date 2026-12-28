#pragma once

#include <array>

namespace objects {

// NOT ORIGINAL - whether objects are suspended, animated less often and hidden by their distance to the camera (the
// original's dormancy: suspend_component.h's suspend_task, wants_animating, refresh_shown_state) - only in a net game
// (online or LAN), where it stays the original's for fairness with original players. Elsewhere every object is updated
// and animated on every step whatever the camera, the window or the settings (distance 0, never far: the simulation the
// same for every player and every replay), and the drawing culls by its view only: nothing is hidden or thinned by its
// distance to the camera (round NOCULL - a model, a particle system, the clutter: drawn wherever it is in view, up to
// the far plane; a level's DistanceClipping is that far plane). The decision (2026-11-17): peds, traffic and most animated level objects are
// AbsentInNetGames anyway (docs/design/simulation-rate.md "Objects' dormancy").
bool dormancy_by_distance();
// NOT ORIGINAL - the simulation check's guard of the net-game rule (tools/game/sim_check.ts, sim_reference/net): with
// it on, dormancy_by_distance() is true outside a net game too, so a demo plays under the original's dormancy without
// going online. Set once at start-up by devtools/demo.cpp, only for a command-line demo playback (-demo <name>
// -demo-net-rule) in a test workspace (platform::test_workspace); never by the main install's play. In a net game it
// changes nothing (the rule is on there anyway).
void force_net_dormancy(bool on);
[[nodiscard]] bool net_dormancy_forced();
// NOT ORIGINAL (round TWINTH19) - a THPS4 career's suspension (career_physics.h kSuspendAsSource): moving objects'
// and peds' updates stop while the camera is further than their game's suspend distance - THPS4.exe's set-up
// (0x004A01D1-0x004A0358: peds and objects with a SuspendDistance, the default DefaultMovingObjectSuspendDistance, 0 the
// object's lod_dist1, NeverSuspend / NoLOD never) and test (0x004A16E0, its distance squared x, z, y at 24 bits).
// Outside a net game only the updates: the drawing still culls nothing by distance, the animation isn't thinned.
void set_suspend_as_source(bool on);
// Whether it's on (set_suspend_as_source). (round TWINTH20) The game's viewer for it (game_hooks().suspend_viewer) is
// none while the skater's camera animation list holds an animation - THPS4.exe 0x004F9280 (+0x8D8).
[[nodiscard]] bool suspend_as_source();
// NOT ORIGINAL (round TWINTH28) - an object's first-frames counter of that far test (THPS4's +0x2A4: the twin's O lines
// write it beside THPS4's); -1 when it has no suspend component.
class GameEntity;
[[nodiscard]] int source_far_counter(GameEntity* object);
// NOT ORIGINAL - the animation LOD counters (frames, interleave 2 and 4) for the simulation check's state hash.
std::array<int, 3> suspend_counters();

} // namespace objects
