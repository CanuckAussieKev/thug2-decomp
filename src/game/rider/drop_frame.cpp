// NOT ORIGINAL - the frame a drop flies in (drop_frame.h).

#include "game/rider/drop_frame.h"

#include <unordered_map>

#include "base/maths/vec4.h"

#include "engine/objects/entity.h"
#include "engine/objects/movable_contact.h"
#include "engine/objects/ride_tracker.h"
#include "engine/objects/smtptr.h"
#include "game/rider/core_physics.h"

namespace skater::drop_frame {

namespace {

// Each skater's noted target (node-based: the smart pointers never move once made).
std::unordered_map<const SkaterPhysicsModule*, objects::SharedRef<objects::GameEntity>>& noted()
{
    static std::unordered_map<const SkaterPhysicsModule*, objects::SharedRef<objects::GameEntity>> targets;
    return targets;
}

// The object the skater rides, if it's still there (null: the world is its frame).
objects::GameEntity* ridden(SkaterPhysicsModule* core)
{
    objects::RideTracker* tracker = core->ride()->ride().get();
    return tracker ? tracker->entity().get_pull() : nullptr;
}

// A frame's velocity: its object's own (the velocity start_riding_hit_object takes off on a landing), the world's zero.
maths::Vec4 frame_velocity(const objects::GameEntity* frame)
{
    return frame ? frame->vel() : maths::Vec4{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 0.0F};
}

} // namespace

void note_target(const SkaterPhysicsModule* core, objects::GameEntity* object) { noted()[core].assign_value(object); }

objects::GameEntity* noted_target(const SkaterPhysicsModule* core)
{
    auto it = noted().find(core);
    return it == noted().end() ? nullptr : it->second.get_pull();
}

maths::Vec4 target_relative_velocity(SkaterPhysicsModule* core, const objects::GameEntity* target)
{
    return frame_velocity(target) - frame_velocity(ridden(core));
}

void enter_frame(SkaterPhysicsModule* core, objects::GameEntity* target)
{
    if (ridden(core) == target) {
        return; // (its frame already - the ride kept as it is, this frame's carry included)
    }
    if (target) {
        core->ride()->ride_on(target);
    } else {
        core->ride()->stop_riding();
    }
}

} // namespace skater::drop_frame
