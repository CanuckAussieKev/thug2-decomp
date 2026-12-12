#pragma once

// NOT ORIGINAL - the frame a drop flies in: the acid drop (start_acid_drop) and the spine / hip transfer
// (try_spine_transfer) fly the skater to a point found on a surface, and the velocity they set is relative to that
// surface - as everywhere else in the skater's physics the velocity is relative to its frame: what it rides (ride_, a
// RideTracker carrying the skater by the object's move each frame, on the ground and in the air), or the world.
//
// The original works the drop out in whatever frame the skater was in before it (the object it rode, or the world),
// and lands it with start_riding_hit_object, which takes the landed-on object's velocity off a velocity it treats as
// the world's. THUG2 never had a drop onto an object that moves, so that never showed; onto one that does (THPS4
// College's parade floats, any mover with collision) the drop cancels the skater's forward speed in the world and the
// target drives away from it.
//
// The rule, one formula for every surface: the skater's velocity goes into the target surface's frame - less the
// target's velocity, plus the old frame's (each the object's own velocity, as start_riding_hit_object and
// leave_moved_ride read it; the world's is zero) - and the target surface is the skater's frame from then on (its
// object ridden; the level's collision: none). Then the original's drop runs unchanged in that frame: the fall time,
// the speed to the point, the forward speed cancelled. A still surface from the world (both velocities zero) - and a
// drop within the object already ridden (the same velocity twice) - leave the velocity exactly as it was: it's taken
// as `velocity - (target - frame)`, and x - (+0) is x for every float, -0 included.

#include "base/maths/vec4.h"

namespace objects {
class GameEntity;
} // namespace objects

namespace skater {

class SkaterPhysicsModule;

namespace drop_frame {

// The object the target `core` last found for a drop or transfer lies on (null: the level's collision), kept until
// the move starts (a walking acid drop starts it on a later frame - the walk hands over to the skater). Followed by a
// smart pointer: an object gone in between reads as null - the world.
void note_target(const SkaterPhysicsModule* core, objects::GameEntity* object);
[[nodiscard]] objects::GameEntity* noted_target(const SkaterPhysicsModule* core);

// The target surface's velocity relative to the skater's frame now: the target object's velocity (none: zero) less
// the velocity of what the skater rides (none: zero). The skater's velocity in the target's frame is its velocity
// less this.
[[nodiscard]] maths::Vec4 target_relative_velocity(SkaterPhysicsModule* core, const objects::GameEntity* target);

// The target surface the skater's frame from now: its object ridden (the old ride let go, as a landing on another
// object does), or - the level's collision - no ride. Already riding it: nothing changes.
void enter_frame(SkaterPhysicsModule* core, objects::GameEntity* target);

} // namespace drop_frame

} // namespace skater
