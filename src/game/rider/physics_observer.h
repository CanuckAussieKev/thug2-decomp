#pragma once

// NOT ORIGINAL - a watcher of the local game's skaters' physics frames (round PHYSREC: the physics validation's replayer,
// devtools/physrec.h). The skater's adjust-physics component calls end_frame at the end of each of its updates
// (RiderPhysicsTweaks::tick_frame, after the core physics' frame and its ground feeler: round PHYS8 - where the
// originals' skater updates end, THPS3 0x004A8620 / THPS4 0x004C8ED0, after 0x004A7120 / 0x004C7D00); a dev tool set
// as the observer reads the skater's state there (and, set_begin, at the start of the core physics' update). Nothing is set unless a tool asks: the update is the original's either way.

namespace skater {
class SkaterPhysicsModule;
} // namespace skater

namespace skater::physics_observer {

using Observer = void (*)(SkaterPhysicsModule* skater);

// The observer (null: none).
void set(Observer observer);
// Once a frame, at the end of a skater's update.
void end_frame(SkaterPhysicsModule* skater);

// (round PHYS10) The observer called at the start of a skater's core physics update, before its balance and moves
// (null: none).
void set_begin(Observer observer);
void begin_frame(SkaterPhysicsModule* skater);

// (round PHYS18) The observer called where a career's skater update begins as its game's did - the Trick component's
// update, before the trick checks and the skater's script (THPS3 0x004A8620 / THPS4 0x004C8ED0 begin there: their
// script runs after the trick checks, career_physics.h kScriptAfterTricks) - (null: none). `skater`: its core physics.
void set_update_begin(Observer observer);
void update_begin_frame(SkaterPhysicsModule* skater);

// (round PHYS10) A walking skater's frame (the Walk component's update - the core physics and adjust-physics updates
// are suspended while it walks): the observers' begin / end. The observer itself tells whether the skater's own
// physics already began / ended this frame. `skater`: the walker's core physics (may be null).
void set_walk(Observer begin, Observer end);
void walk_begin_frame(SkaterPhysicsModule* skater);
void walk_end_frame(SkaterPhysicsModule* skater);

} // namespace skater::physics_observer
