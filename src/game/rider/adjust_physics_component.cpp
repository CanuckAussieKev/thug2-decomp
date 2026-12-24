// The skater's adjust-physics component (adjust_physics.h): its life, its frame and the checks around Update
// (adjust_physics.cpp). From the disassembly of 0x004F8040-0x004F840F and 0x004F8AA0-0x004F8CC2.

#include "base/maths/x87.h"
#include "game/rider/adjust_physics.h"

#include <cstdint>
#include <string>
#include <gsl/pointers>

#include "engine/render/coll_obj.h"
#include "base/core/dbg.h"
#include "base/maths/vec4.h"
#include "engine/render/probe_ray.h"
#include "engine/objects/model_component.h"
#include "engine/objects/movable_contact.h"
#include "game/rider/walk_hang.h"
#include "engine/sys/game_clock.h"
#include "game/rider/career_physics.h"
#include "game/rider/collision_events.h"
#include "game/rider/core_physics.h"
#include "game/rider/physics_observer.h"
#include "engine/objects/control_pad.h"
#include "engine/objects/entity.h"
#include "game/rider/vehicle_sound.h"
#include "game/rider/skater_state.h"
#include "base/core/down_cast.h"
#include "engine/objects/shadow_component.h"

namespace objects {

namespace {
constexpr int kSourceLineAdjust = 0x182;
constexpr render::FaceFlag kShadeRequireFlags = render::FaceFlag::kShadeSurface;

constexpr uint32_t kSkaterCorePhysics = 0x5BD63B29, kModel = 0x286A8D26, kShadow = 0x8A897DD2,
                   kMovableContact = 0x408D2AA9, kSkaterState = 0x43686585;
constexpr uint32_t kUnderTheFloor = 0xAFAA46BA; // (as Update sends it)

// The core physics component's: the position as the frame began, its state component (+0x18 the physics state,
// +0x60 landed, +0x64 when, +0x88 skitching).

constexpr float kFeelerReach = 30.0F;     // 0x00646240
constexpr float kBrightnessAbove = 12.0F; // 0x0064546C

void change_phase(void* core, int state) { static_cast<skater::SkaterPhysicsModule*>(core)->set_physics_state(state); }

// The debug message's strings as the original passes them ("M:%s:%i: %s\n", the source file, "found to be inside a
// moving object").

} // namespace

// 0x004F80E0
gsl::owner<ObjectModule*> RiderPhysicsTweaks::fabricate() { return new RiderPhysicsTweaks; }

// (the constructor: inlined in fabricate in the original)
RiderPhysicsTweaks::RiderPhysicsTweaks() { set_kind_tag(kType); }

// 0x004F8040 (0x004F8050 the deleting one)
RiderPhysicsTweaks::~RiderPhysicsTweaks() = default;

// 0x004F8080
void RiderPhysicsTweaks::seal()
{
    core_ptr_ = core::down_cast<skater::SkaterPhysicsModule>(entity()->fetch_module(kSkaterCorePhysics));
    mesh_instance_ = core::down_cast<MeshInstanceModule>(entity()->fetch_module(kModel));
    shadow_handle_ = core::down_cast<GroundShadowModule>(entity()->fetch_module(kShadow));
    ride_ = core::down_cast<MovingSurfaceModule>(entity()->fetch_module(kMovableContact));
    state_ref_ = core::down_cast<RiderPoseState>(entity()->fetch_module(kSkaterState));
}

// 0x004F8C40
void RiderPhysicsTweaks::tick_frame()
{
    objects::RiderPoseState* flags = core_ptr_->state();
    if (flags->cur_phase() == 0 || entity()->vel().y < 0.0F) {
        if (flags->flag(PoseFlag::kDescended).on != 1) {
            flags->flag(PoseFlag::kDescended).on = 1;
            flags->flag(PoseFlag::kDescended).changed_at = frame_clock::game_clock_elapsed() + clock_offset();
        }
    }
    if (core_ptr_->state()->flag(PoseFlag::kSkitching).on == 0U) {
        check_inside_moving_object();
    }
    {
        // (not original: round TWIN14 - the twin's fe= note, the position before and after as float bits, the feeler's
        // line and hit; THUG1's wrapper of 0x0055B530 writes the same fields)
        const maths::Vec4 entry = entity()->at_point();
        keep_above_ground();
        if (skater::collision_events::get_on()) {
            using skater::collision_events::bits_text;
            skater::collision_events::note_step_field(
                core_ptr_, "fe",
                "pos:" + bits_text(entry) + ">" + bits_text(entity()->at_point()) +
                    ";start:" + bits_text(core_ptr_->probe_start()) + ";end:" + bits_text(core_ptr_->probe_end()) +
                    ";hit_at:" + bits_text(core_ptr_->feeler().contact_pos()));
        }
    }
    skater::collision_events::checkpoint(core_ptr_, "adjusted"); // (not original: round TWIN9)
    entity()->old_pos() = entity()->at_point();
    // NOT ORIGINAL (round T3CHEATS2): the skater drawn at its game's size cheats' scale (career_physics.h - THPS3.exe
    // 0x004A7930, each frame)
    if (mesh_instance_ != nullptr) {
        mesh_instance_->set_draw_scale(skater::career_physics::source_cheat_draw_scale());
    }
    // (not original: the physics validation's replayer, devtools/physrec.h - the skater's frame ends here, after the
    // ground feeler that keeps it over the ground, as THPS3's 0x004A8620 / THPS4's 0x004C8ED0 end with theirs)
    if (core_ptr_ != nullptr) {
        skater::physics_observer::end_frame(core_ptr_);
    }
}

// 0x004F8AA0
void RiderPhysicsTweaks::check_inside_moving_object()
{
    // (round PHYS17: nothing moving is solid to the skater of a career whose game's skater met only the static world -
    // kStaticWorldOnly - so it is never inside one)
    if (skater::career_physics::differs(skater::career_physics::EngineDifference::kStaticWorldOnly)) {
        return;
    }
    const maths::Vec4& frame_start = core_ptr_->safe_pos();
    if (!objects::MovingSurfaceModule::find_contact_ahead(&entity()->at_point(), &frame_start)) {
        return;
    }
    debug::printf("M:%s:%i: %s\n", "mponents\\SkaterAdjustPhysicsComponent.cpp", kSourceLineAdjust,
                  "found to be inside a moving object");
    render::ProbeRay feeler;
    const maths::Vec4& pos = entity()->at_point();
    const maths::Vec4 start = {.x = pos.x, .y = static_cast<float>(maths::X87(pos.y) + kFeelerReach), .z = pos.z, .w = pos.w};
    feeler.change_origin(&start);
    const maths::Vec4 end = {.x = pos.x, .y = static_cast<float>(maths::X87(pos.y) - kFeelerReach), .z = pos.z, .w = pos.w};
    feeler.change_finish(&end);
    if ((feeler.get_hit_shape(true, false) != 0) && feeler.hit_object_alive()) {
        ride_->ride_on(feeler.get_hit_object());
    }
    if (core_ptr_->state()->cur_phase() == 4) {
        change_phase(core_ptr_, 1);
        entity()->post_own_event(kUnderTheFloor, nullptr);
    } else if (entity()->at_point() == frame_start) {
        entity()->vel() = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    }
    feeler.entity().get_release();
}

// 0x004F82F0
void RiderPhysicsTweaks::get_update_brightness(render::ProbeRay* ground)
{
    const bool hit = ground->get_hit_shape(false, false) != 0;
    render::ProbeRay feeler;
    feeler.copy_construct(*ground);
    feeler.set_excluded({.ignore = render::kNoFaceFlags, .require = kShadeRequireFlags});
    feeler.line().start.y = static_cast<float>(maths::X87(feeler.line().start.y) + kBrightnessAbove);
    if (hit) {
        feeler.line().end = {.x = ground->contact_pos().x,
                             .y = static_cast<float>(maths::X87(ground->contact_pos().y) - 1.0F),
                             .z = ground->contact_pos().z,
                             .w = ground->contact_pos().w};
    } else {
        feeler.line().end = feeler.line().start;
    }
    if (feeler.get_hit_shape(false, false) != 0) {
        mesh_instance_->apply_brightness(&feeler, true, 1.0F);
    } else if (hit) {
        mesh_instance_->apply_brightness(ground, true, 1.0F);
    }
    feeler.entity().get_release();
}

} // namespace objects
