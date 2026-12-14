// NOT ORIGINAL - [debug] jump_log, the skater's half (see jump_log.h).

#include "game/rider/jump_log.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <string>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "engine/objects/control_pad.h"
#include "engine/objects/entity.h"
#include "engine/objects/input_component.h"
#include "engine/objects/jump_log.h"
#include "engine/objects/signal.h"
#include "engine/script/cscript.h"
#include "game/rider/core_physics.h"
#include "game/rider/core_physics_fields.h"
#include "game/rider/skater_state.h"
#include "game/rider/walk_physics.h"

namespace skater::jump_log {

namespace {
using objects::PoseFlag;
using skater::physics::get_since;
namespace log = objects::jump_log;

constexpr std::array<const char*, objects::kPoseFlagCount> kFlagNames = {
    "crouched", "flipped", "vert_air", "vert_wall", "on_vert", "left_vert", "lip_to_air", "slide",
    "descended", "spin", "bailing", "acid_drop", "recover_in_air", "skitching", "cancel_ground", "ground_snapped",
    "wallplanted", "from_acid_drop", "no_acid_drop", "cancel_wallpush", "no_second_spin", "first_time_on_rail",
    "jumped_off_rail", "jumped"};
constexpr std::array<const char*, 6> kStateNames = {"ground", "air", "wall", "lip", "rail", "wallplant"};

// What the last frame saw (one skater is enough: the lines carry the object's id).
struct Seen {
    bool crouched = false;
    bool button_down = false;
    int state = -1;
    int mode = -2;
};
Seen& seen()
{
    static Seen state;
    return state;
}

const char* state_name(int state)
{
    return state >= 0 && state < static_cast<int>(kStateNames.size()) ? kStateNames[static_cast<std::size_t>(state)]
                                                                          : "?";
}

std::string flags_on(const objects::RiderPoseState* pose)
{
    std::string out;
    for (int i = 0; i < objects::kPoseFlagCount; ++i) {
        if (pose->is_on(static_cast<PoseFlag>(i)) != 0U) {
            out += out.empty() ? "" : ",";
            out += kFlagNames[static_cast<std::size_t>(i)];
        }
    }
    return out.empty() ? "none" : out;
}

// The handlers the skater's own script has for the jump events: type -> script, and how it runs.
std::string handlers_of(const objects::Entity* object)
{
    const script::Script* script = object->own_script();
    if (!script || !script->signal_routes()) {
        return "no event handlers";
    }
    std::string out;
    int rows = 0;
    for (const objects::SignalRouteTable::TableRow& row : script->signal_routes()->entries()) {
        if (row.script == 0U) {
            continue;
        }
        ++rows;
        if (log::is_jump_event(row.type)) {
            out += text::format("%s%s -> %s%s", out.empty() ? "" : ", ", log::name_of(row.type).c_str(),
                                log::name_of(row.script).c_str(),
                                (row.flags & objects::SignalRouteTable::TableRow::kFlagReplacesRunning) != 0 ? " (exception)" : "");
        }
    }
    return text::format("%d handler rows; jump handlers: %s", rows, out.empty() ? "NONE" : out.c_str());
}

std::string snapshot(SkaterPhysicsModule* skater)
{
    const objects::RiderPoseState* pose = skater->state();
    const objects::GameEntity* object = skater->entity();
    const objects::PadInputModule* input = skater->input();
    const objects::ControlButton& button = input->pad_primary().pos_x();
    const script::Script* running = object->own_script();
    const int state = pose->cur_phase();
    const bool crouched = pose->is_on(PoseFlag::kCrouched) != 0U;
    return text::format(
        "object %08X state=%s mode=%s crouched=%d (held %d ms) button[down=%d fired=%d held %d ms] flags=[%s] script=%s "
        "input[disabled=%d net_disabled=%d events=%d blocked=%d] | %s",
        object->ident(), state_name(state),
        pose->physics_mode() == objects::RiderPoseState::PhysicsMode::kWalking ? "walking" : "skating",
        static_cast<int>(crouched), crouched ? static_cast<int>(get_since(static_cast<uint32_t>(pose->flag(PoseFlag::kCrouched).changed_at))) : 0,
        static_cast<int>(button.held_down()), static_cast<int>(button.fired()), button.get_held_millis(),
        flags_on(pose).c_str(), running ? log::name_of(running->script_title()).c_str() : "none",
        static_cast<int>(input->disabled()), static_cast<int>(input->net_disabled()),
        static_cast<int>(input->input_events()), static_cast<int>(objects::PadInputModule::is_input_blocked()),
        handlers_of(object).c_str());
}
// (round PHYS5) A row's heading about the world's up, degrees (0: +z).
int heading_of(const maths::Vec4& row) { return static_cast<int>(std::lround(std::atan2(row.x, row.z) * 57.29577951308232)); }

// (round PHYS5) The skater's orientation this frame: the object's facing, the core physics' display matrix's, the drawn
// matrix's, the velocity's heading and how much of it is along the facing, and the flip.
std::string orientation(SkaterPhysicsModule* skater)
{
    const objects::GameEntity* object = skater->entity();
    const maths::Vec4& v = object->vel();
    const maths::Vec4& at = core::at(object->basis_frame().row, 2);
    const float speed = std::sqrt((v.x * v.x) + (v.y * v.y) + (v.z * v.z));
    const float along = speed > 0.0F ? ((v.x * at.x) + (v.y * at.y) + (v.z * at.z)) / speed : 0.0F;
    return text::format("facing=%d display=%d drawn=%d vel=%d speed=%.0f along=%+.2f flipped=%d state=%s",
                        heading_of(at), heading_of(core::at(skater->display_matrix().row, 2)),
                        heading_of(core::at(object->display_matrix().row, 2)), heading_of(v), speed, along,
                        static_cast<int>(skater->state()->is_on(PoseFlag::kFlipped) != 0U),
                        state_name(skater->state()->cur_phase()));
}
} // namespace

void turned_round(SkaterPhysicsModule* skater, const char* how)
{
    if (log::on()) {
        log::line(text::format("turned round (rolling backwards, %s): %s", how, orientation(skater).c_str()));
    }
}

void end_frame(SkaterPhysicsModule* skater)
{
    log::tick();
    if (!log::on()) {
        return;
    }
    const objects::RiderPoseState* pose = skater->state();
    Seen& before = seen();
    const bool crouched = pose->is_on(PoseFlag::kCrouched) != 0U;
    const bool button_down = skater->input()->pad_primary().pos_x().held_down() != 0U;
    const int state = pose->cur_phase();
    const int mode = static_cast<int>(pose->physics_mode());
    if (button_down != before.button_down) {
        log::line(text::format("skater %s: %s", button_down ? "sees the button go DOWN" : "sees the button go UP",
                               snapshot(skater).c_str()));
        if (!button_down) {
            log::open_window(skater->entity()->ident(), "the skater's input saw the button go up");
        }
    }
    if (crouched != before.crouched) {
        log::line(text::format("skater %s: %s", crouched ? "CROUCH begins" : "CROUCH ends", snapshot(skater).c_str()));
    } else if (crouched && (state != before.state || mode != before.mode)) {
        log::line(text::format("skater state changes while crouched: %s", snapshot(skater).c_str()));
    }
    // (round PHYS5) A landing opens the window: the scripts that take over and the orientation each frame.
    if (state == 0 && before.state == 1) {
        log::open_window(skater->entity()->ident(), "landed");
    }
    if (log::watching(skater->entity()->ident())) {
        log::line(text::format("orientation %s", orientation(skater).c_str()));
    }
    before = {.crouched = crouched, .button_down = button_down, .state = state, .mode = mode};
}

void release_check(SkaterPhysicsModule* skater, bool crouched, bool button_down, bool taken)
{
    if (!log::on() || (!crouched && !taken)) {
        return;
    }
    static bool held_reported = false;
    if (!taken && button_down) { // (every frame of the hold: once per crouch)
        if (!held_reported) {
            held_reported = true;
            log::line(text::format("release check: crouched, button still down - waiting (object %08X)",
                                   skater->entity()->ident()));
        }
        return;
    }
    held_reported = false;
    log::line(text::format("release check: crouched=%d button_down=%d -> %s (%s)", static_cast<int>(crouched),
                           static_cast<int>(button_down),
                           taken ? "release TAKEN: Ollied posted to the skater, crouch cleared" : "not taken",
                           snapshot(skater).c_str()));
}

void jump_member(SkaterPhysicsModule* skater, const char* refused, int charge_ms, float speed)
{
    if (!log::on()) {
        return;
    }
    log::line(text::format("Jump member (core physics): %s, charge %d ms, speed %.1f; %s",
                           refused ? text::format("did NOT jump - %s", refused).c_str() : "jumped", charge_ms,
                           static_cast<double>(speed), snapshot(skater).c_str()));
}

void walk_jump(const objects::FootMovement* walker, const char* where, const char* refused, float factor)
{
    if (!log::on()) {
        return;
    }
    log::line(text::format("Walk_Jump (%s): %s, height factor %.2f, object %08X", where,
                           refused ? text::format("did NOT jump - %s", refused).c_str() : "jumped",
                           static_cast<double>(factor), walker->entity()->ident()));
}

} // namespace skater::jump_log
