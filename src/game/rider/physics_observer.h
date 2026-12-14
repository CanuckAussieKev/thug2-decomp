#pragma once

// NOT ORIGINAL - a watcher of the local game's skaters' physics frames (round PHYSREC: the physics validation's replayer,
// devtools/physrec.h). The skater's core physics calls end_frame at the end of each of its updates
// (SkaterPhysicsModule::tick_frame), after the state's own step and what runs around it; a dev tool set as the observer
// reads the skater's state there. Nothing is set unless a tool asks: the update is the original's either way.

namespace skater {
class SkaterPhysicsModule;
} // namespace skater

namespace skater::physics_observer {

using Observer = void (*)(SkaterPhysicsModule* skater);

// The observer (null: none).
void set(Observer observer);
// Once a frame, at the end of a skater's update.
void end_frame(SkaterPhysicsModule* skater);

} // namespace skater::physics_observer
