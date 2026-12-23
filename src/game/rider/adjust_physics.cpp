// The skater's adjust-physics component (adjust_physics.h). From the disassembly of 0x004F8420.

#include "base/maths/x87.h"
#include "game/rider/adjust_physics.h"

#include <cstdint>
#include <array>

#include "game/park_editing/park_editor.h"
#include "base/maths/vec4.h"
#include "engine/render/probe_ray.h"
#include "engine/objects/movable_contact.h"
#include "engine/objects/ride_tracker.h"
#include "engine/objects/shadow_component.h"
#include "engine/script/param_struct.h"
#include "game/rider/career_physics.h"
#include "game/rider/core_physics.h"
#include "game/rider/skater_state.h"
#include "game/rider/thaw_bmx.h"
#include "base/core/checked_index.h"
#include "engine/render/coll_obj.h"

namespace objects {

namespace {
constexpr int kUberFrigTries = 5;
constexpr render::FaceFlag kAdjustIgnoreFlags = render::FaceFlag::kNoLandingProbe | render::FaceFlag::kNotCollidable;

// The core physics component's fields read here.
// The skater object's.
// The state component's: the height over the ground the skater stands on.

constexpr uint32_t kUberFrigCurrentHeight = 0x801C9CB6; // uber_frig_current_height (feet)
constexpr uint32_t kUnderTheFloor = 0xAFAA46BA;         // the event sent when lifted out from under a floor (lip state)
constexpr uint32_t kParkEditorOff = 0xD443A2BC;         // the park editor's +0x40 off: a normal level

constexpr float kUpNudge = 0.01F;            // 0x0064544C
constexpr float kFeelerAbove = 8.0F;         // 0x006461D4
constexpr float kFeet = 12.0F;               // 0x0064546C
constexpr float kLeastHeight = 0.001F;       // 0x006461D8
constexpr float kFloorProbeHeight = 3000.0F; // 0x0064B9D0
constexpr float kFloorNear = 36.0F;          // 0x0064B9CC (6 squared)
constexpr float kOne = 1.0F;                 // 0x006453A8
constexpr float kBounce = -0.5F;             // (0xBF000000)
constexpr float kLift = 2.0F;                // 0x00645448
// The velocity's nudge after the uber frig (0x0064B9C8, 0x0064B9C8, 0x0064B9C4, 0x006453A8).
constexpr float kNudgeXy = 0.101F, kNudgeZ = 0.1001F;
// NOT ORIGINAL (round PHYS26) - career_physics.h kFrameEndFeelerPlumb: THPS3's / THPS4's feeler, 0.001 along the up
// (THPS4.exe 0x00589844, THPS3.exe 0x0058DB70) and 4800 below (0x0058AFDC / 0x0058EA28).
constexpr float kPlumbUpNudge = 0.001F;
constexpr float kPlumbReach = 4800.0F;
// The uber frig's offsets from the frame's start, one a try (the original's function-local static, 0x007CCD60).
constexpr std::array<std::array<float, 4>, 5> kUberFrigOffsets = {{
    {0.0F, 0.0F, 0.0F, 1.0F},
    {0.1F, 0.1F, 0.1F, 1.0F},
    {-0.2F, 0.0F, 0.0F, 1.0F},
    {0.0F, 0.0F, -0.2F, 1.0F},
    {0.2F, 0.0F, 0.0F, 1.0F},
}};

int state_of(skater::SkaterPhysicsModule* core) { return core->state()->cur_phase(); }
void change_phase(skater::SkaterPhysicsModule* core, int state) { core->set_physics_state(state); }

} // namespace

// Standing on a moving object (on the ground or in the air, not skitching nor wallriding) that isn't what the
// feeler hit: off it, with its velocity.
void RiderPhysicsTweaks::leave_moved_ride(skater::SkaterPhysicsModule* core)
{
    GameEntity* object = entity();
    objects::RiderPoseState* flags = core->state();
    if ((flags->flag(PoseFlag::kSkitching).on == 0U) && (flags->flag(PoseFlag::kAcidDrop).on == 0U) && ride_->ride()) {
        const RideTracker* ride = ride_->ride().get();
        bool leave = true;
        if (ride->entity().get_pull()) {
            const int state = flags->cur_phase();
            if (state == 0 || state == 1) {
                render::ProbeRay& feeler = core->feeler();
                if (feeler.hit_object_alive() && feeler.get_hit_object() == ride->entity().get_pull()) {
                    leave = false;
                }
            } else {
                leave = false;
            }
            if (leave) {
                object->vel() += ride_->ride()->entity().get_pull()->vel();
            }
        }
        if (leave) {
            ride_->stop_riding();
        }
    }
}

// 0x004F8420
void RiderPhysicsTweaks::keep_above_ground()
{
    skater::SkaterPhysicsModule* core = core_ptr_;
    GameEntity* object = entity();
    uber_frigged_ = 0;
    maths::Vec4& position = object->at_point();
    const maths::Vec4& frame_start = core->safe_pos();
    if (position.x == frame_start.x && position.y == frame_start.y && position.z == frame_start.z &&
        position.w == frame_start.w) {
        return; // (not moved this frame)
    }

    // The ground below: a feeler from just over the skater (8 up) to uber_frig_current_height feet under it.
    maths::Vec4& start = core->probe_start();
    maths::Vec4& end = core->probe_end();
    start = position;
    end = position;
    const maths::Vec4& up = core::at(object->basis_frame().row, 1);
    // (NOT ORIGINAL, round PHYS26: a career whose game's feeler was nearly plumb - career_physics.h
    // kFrameEndFeelerPlumb)
    const bool plumb = skater::career_physics::differs(skater::career_physics::EngineDifference::kFrameEndFeelerPlumb);
    const float nudge = plumb ? kPlumbUpNudge : kUpNudge;
    start.x = static_cast<float>((maths::X87(up.x) * nudge) + start.x);
    start.y = static_cast<float>((maths::X87(up.y) * nudge) + start.y);
    start.z = static_cast<float>((maths::X87(up.z) * nudge) + start.z);
    start.w = static_cast<float>((maths::X87(up.w) * nudge) + start.w);
    start.y = static_cast<float>(maths::X87(start.y) + kFeelerAbove);
    end.y =
        plumb
            ? static_cast<float>(maths::X87(end.y) - kPlumbReach)
            : static_cast<float>(maths::X87(end.y) - (maths::X87(script::fetch_float(kUberFrigCurrentHeight)) * kFeet));
    // Not original: THAW 0x005C2820 - on the bike the feeler starts higher (thaw_bmx_physics.cpp).
    const float raise = skater::thaw_bmx::live_now(core) ? skater::thaw_bmx::stuck_check_raise(core) : 0.0F;
    if (raise != 0.0F) {
        start.y += raise;
    }
    auto* physics = core;
    const park_editing::ParkBuilderMode* park_editor = park_editing::ParkBuilderMode::sole();

    if (!physics->feelers().probe_touches_zone(render::kDefaultIgnoredFaceFlags, render::kNoFaceFlags)) {
        // Nothing at all: the uber frig (not in a normal level while in states 3 / 4): back where the frame began (a
        // little off it each try), going the other way; out of the air states, into the air.
        int state = state_of(core);
        // (round PHYS8: a ported career's game - THPS3.exe 0x004A76CF - back at the frame's start itself, going
        // exactly the other way, and never on a rail in a normal level (state 4 and the park flag +0x60 clear skip
        // it, 0x004A76BB): kUberFrigStraightBack; round T3DIFFS1: the rail's skip had been tested the other way round,
        // only in a park)
        const bool straight_back =
            skater::career_physics::differs(skater::career_physics::EngineDifference::kUberFrigStraightBack);
        const bool normal_level = park_editor->editor_state() == kParkEditorOff;
        const bool skipped = straight_back ? state == 4 && normal_level : (state == 4 || state == 3) && normal_level;
        if (!skipped) {
            uber_frigged_ = 1;
            if (straight_back) {
                position = core->safe_pos();
            } else if (uber_frig_tries_ < kUberFrigTries) {
                const auto& offset = core::at(kUberFrigOffsets, uber_frig_tries_++);
                const maths::Vec4& from = core->safe_pos();
                position = {.x = core::at(offset, 0) + from.x, .y = from.y + core::at(offset, 1), .z = from.z + core::at(offset, 2),
                            .w = from.w + core::at(offset, 3)};
            } else {
                uber_frig_tries_ = 0;
            }
            maths::Vec4& velocity = object->vel();
            if (straight_back) {
                velocity = {.x = -velocity.x, .y = -velocity.y, .z = -velocity.z, .w = -velocity.w};
            } else {
                velocity = {.x = -velocity.x + kNudgeXy, .y = -velocity.y + kNudgeXy, .z = -velocity.z + kNudgeZ, .w = -velocity.w + kOne};
            }
            state = state_of(core);
            if (state != 0 && state != 1) {
                change_phase(core, 1);
            }
        }
        state_ref_->set_height_above_ground(0.0F);
        return;
    }

    // Ground. Standing on a moving object (the skater on the ground or in the air, not skitching (+0x88) nor
    // wallriding (+0x78)) that isn't what the feeler hit: off it, with its velocity.
    leave_moved_ride(core);

    // Kept just over the ground.
    {
        const maths::X87 over = maths::X87(position.y) - core->feeler().contact_pos().y;
        state_ref_->set_height_above_ground(static_cast<float>(over));
        if (skater::career_physics::differs(skater::career_physics::EngineDifference::kGroundKeptAtContact)) {
            // (round PHYS8: a ported career's game - THPS3.exe 0x004A7395 - puts it on the hit once it's under -0.001)
            if (over < -kLeastHeight) {
                position.y = core->feeler().contact_pos().y;
            }
        } else if (over < kLeastHeight) {
            position.y = static_cast<float>(maths::X87(core->feeler().contact_pos().y) + kLeastHeight);
        }
    }
    shadow_handle_->change_place(&core->feeler().contact_pos());
    shadow_handle_->set_normal(&core->feeler().surface_dir());
    if (state_of(core) != 4) {
        get_update_brightness(&core->feeler());
    }

    if (park_editor->editor_state() != kParkEditorOff) {
        // In a park, under the floor: a feeler from far above down to a unit over the skater (faces flagged 0x800 -
        // "under ok" - passed over) hits a floor. Within 6 of it: onto it. Further, moved this frame: back where the
        // frame began at half the speed the other way (a lip: out of it, into the air, 2 up); hardly moved: onto it.
        render::ProbeRay feeler;
        feeler.set_excluded({.ignore = kAdjustIgnoreFlags, .require = render::kNoFaceFlags});
        const maths::Vec4 from = {.x = position.x, .y = static_cast<float>(maths::X87(position.y) + kFloorProbeHeight),
                                  .z = position.z, .w = position.w};
        feeler.change_origin(&from);
        maths::Vec4 to = {.x = up.x + position.x, .y = position.y + up.y, .z = position.z + up.z, .w = position.w + up.w};
        // Not original: on the bike as far up as the ground check's start (thaw_bmx_physics.cpp stuck_check_raise).
        if (raise != 0.0F) {
            to.y += raise;
        }
        feeler.change_finish(&to);
        // (round PHYS17: without movables in a career whose game's skater met only the static world, kStaticWorldOnly)
        const bool movables =
            !skater::career_physics::differs(skater::career_physics::EngineDifference::kStaticWorldOnly);
        if (feeler.get_hit_shape(movables, false) != 0) {
            const maths::Vec4 off = {.x = position.x - feeler.contact_pos().x, .y = position.y - feeler.contact_pos().y,
                                     .z = position.z - feeler.contact_pos().z, .w = position.w - feeler.contact_pos().w};
            const maths::X87 near = (maths::X87(off.x) * off.x) + (maths::X87(off.y) * off.y) +
                                (maths::X87(off.z) * off.z);
            if (near < kFloorNear) {
                position = feeler.contact_pos();
            } else {
                const maths::Vec4& began = core->safe_pos();
                const maths::Vec4 moved = {.x = position.x - began.x, .y = position.y - began.y, .z = position.z - began.z,
                                           .w = position.w - began.w};
                const maths::X87 moved_sqr = (maths::X87(moved.x) * moved.x) +
                                         (maths::X87(moved.y) * moved.y) +
                                         (maths::X87(moved.z) * moved.z);
                position = moved_sqr < kOne ? feeler.contact_pos() : began;
                maths::Vec4& velocity = object->vel();
                velocity = {.x = kBounce * velocity.x, .y = kBounce * velocity.y, .z = kBounce * velocity.z, .w = kBounce * velocity.w};
                if (state_of(core) == 4) {
                    change_phase(core, 1);
                    static_cast<Entity*>(object)->post_own_event(kUnderTheFloor, nullptr);
                    position.y = static_cast<float>(maths::X87(position.y) + kLift);
                }
            }
        }
        feeler.entity().get_release();
    }
    uber_frig_tries_ = 0;
    core->safe_pos() = position;
}

} // namespace objects
