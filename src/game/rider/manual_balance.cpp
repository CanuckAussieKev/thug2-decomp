// The balance of a balance trick, 0x00579850-0x0057A177. See manual_balance.h.

#include "base/maths/x87.h"
#include "game/rider/career_physics.h"
#include "game/rider/manual_balance.h"
#include "platform/run_log.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <new>

#include "base/maths/maths.h"
#include "base/maths/random.h"
#include "game/online/gamenet_manager.h"
#include "engine/objects/anim_blender.h"
#include "engine/objects/control_pad.h"
#include "engine/objects/entity.h"
#include "engine/objects/rail_manager.h"
#include "engine/script/cscript.h"
#include "engine/script/host.h"
#include "engine/script/param_struct.h"
#include "game/rider/stats_manager.h"
#include "engine/sys/game_clock.h"
#include "engine/sys/stopwatch.h"
#include "game/skate/point_tally.h"
#include "game/rider/balance_trick.h"
#include "game/rider/core_physics.h"
#include "game/rider/skater_state.h"
#include "game/rider/skater_score.h"
#include "engine/objects/input_component.h"
#include "base/core/ints.h"
#include "base/core/down_cast.h"
#include "game/online/net_game_state.h"
#include "base/core/checksums.h"

namespace objects {

namespace {
constexpr float kRobotRunTime = 0.5F;
constexpr maths::X87 kHalf = 0.5;
constexpr float kBailFraction = 0.9F;
constexpr float kCheeseFloor = 0.01F;
constexpr int kShakeRange = 50;
constexpr float kShakeScale = 0.01F;
constexpr double kThug1ShakeDivisor = 100.0; // (THUG1.exe 0x0062EA00)
constexpr float kPositionToUnits = 0.0001220703125F; // 1 / 8192
constexpr float kLeanToUnits = 0.000244140625F;      // 1 / 4096

// Names.
constexpr uint32_t kSkaterBalanceTrick = 0x589E5FB3;
constexpr uint32_t kSkaterScore = 0xD262802F;
constexpr uint32_t kInput = 0x27D7CD28;
constexpr uint32_t kSkaterCorePhysics = 0x5BD63B29;
constexpr uint32_t kStatsManager = 0x4FF8DAC6;
constexpr uint32_t kAnimBlender = 0x7149B753;
constexpr uint32_t kResetBalanceIndicator = 0x18F77EA1; // reset_balance_indicator (a script)
constexpr uint32_t kShowBalanceIndicator = 0x5D07E2BE;  // (a script integer)
constexpr uint32_t kGrind = 0x255ED86F;
constexpr uint32_t kSlide = 0x8D10119D;
constexpr uint32_t kNosemanual = 0x0AC90769;
constexpr uint32_t kManual = 0xEF24413B;
constexpr uint32_t kUp = 0xBC6B118F;
constexpr uint32_t kDown = 0xE3006FC4;
constexpr uint32_t kOffMeterTop = 0xD77B6FF9;
constexpr uint32_t kOffMeterBottom = 0x47D44B84;
// The physics values (the balance trick component's, 0x004F90A0) and script globals.
constexpr uint32_t kCheese = 0x1231AE3C;
constexpr uint32_t kCheeseFrames = 0xA4362662;
constexpr uint32_t kSameGrindAddTime = 0xFBEC5B6C;
constexpr uint32_t kNewGrindSubTime = 0xC5E1C8EB;
constexpr uint32_t kRobotRailAddTime = 0xF54CA12F;
constexpr uint32_t kRobotRailNudge = 0x30990680;
constexpr uint32_t kRepeatMin = 0x8F4DB5D3;
constexpr uint32_t kRepeatMultiplier = 0x93DD6A10;
constexpr uint32_t kLeanRepeatMultiplier = 0x6CE10EA4;
constexpr uint32_t kLeanBailAngle = 0xF81AB0E9;
constexpr uint32_t kLeanGravityStat = 0x06851748;
constexpr uint32_t kInstableRate = 0xA9FEF5AB;
constexpr uint32_t kInstableBase = 0xB6A634F3;
constexpr uint32_t kLeanAcc = 0x61AD5596;
constexpr uint32_t kLeanMinSpeed = 0xEF27E8FF;
constexpr uint32_t kLeanRndSpeed = 0x32EB3308;
constexpr uint32_t kBalanceSafeButtonPeriod = 0x8CC8F176;
constexpr uint32_t kBalanceIgnoreButtonPeriod = 0x07DA1621;

constexpr maths::X87 kFrames = 60.0; // 0x00645EA0 (frames a second)

uint32_t get_clock() { return static_cast<uint32_t>(frame_clock::game_clock_elapsed() + clock_offset()); }
// A physics value (0x004F90A0 on the balance trick component).
maths::X87 get_physics(RiderTeeterMoves* balance_trick, uint32_t name) { return balance_trick->get_physics_value(name); }
uint32_t& get_trick_type(RiderTeeterMoves* balance_trick) { return balance_trick->trick(); }
modules::PointTally* score_display(RiderPointKeeper* score) { return score->points_held(); }
// The score's two balance displays (0x00563370 / 0x00563390): on or off, and the lean shown.
void show_lean(void* score, int on, float lean)
{
    static_cast<modules::PointTally*>(score)->set_teeter_gauge(on != 0, lean);
}
void show_lean2(void* score, int on, float lean)
{
    static_cast<modules::PointTally*>(score)->set_wheelie_gauge(on != 0, lean);
}
// A button of the input component's control data held (its first byte).
bool get_held(PadInputModule* input, uint32_t button)
{
    return input->pad_primary().read_button(button)->held_down() != 0;
}

void reset_state(Balance* b)
{
    b->set_cheese(0.0F);
    b->set_clock(0.0F);
    b->set_on_rail_seconds(0.0F);
    b->set_lean(0.0F);
    b->set_lean_speed(0.0F);
    b->set_pushed(false);
    b->set_show_meter(false);
    b->set_rail(-1);
}

} // namespace

// 0x00579860
void Balance::prepare_all(GameEntity* skater)
{
    skater_ = skater;
    balance_trick_ = core::down_cast<RiderTeeterMoves>(skater->fetch_module(kSkaterBalanceTrick));
    points_held_ = core::down_cast<RiderPointKeeper>(skater_->fetch_module(kSkaterScore));
    input_ = core::down_cast<PadInputModule>(skater_->fetch_module(kInput));
}

// 0x005798A0
void Balance::get_reset()
{
    if (script::fetch_int_value(kShowBalanceIndicator) != 0) {
        script::launch_script(kResetBalanceIndicator, nullptr, nullptr, false, nullptr);
    }
    reset_state(this);
}

// 0x005798F0
void Balance::clear_best_time() { best_time_ = 0.0F; }
// 0x00579900
void Balance::hide_display() { hide_display_ = true; }
// 0x00579910
void Balance::show_display() { hide_display_ = false; }

// 0x00579920
void Balance::keep_best_time()
{
    best_time_ = std::max(best_time_, clock_);
    clock_ = 0.0F;
}

// 0x00579940
void Balance::show_meter() { show_meter_ = true; }

// 0x00579950
Balance::Balance()
{
    if (script::fetch_int_value(kShowBalanceIndicator) != 0) {
        script::launch_script(kResetBalanceIndicator, nullptr, nullptr, false, nullptr);
    }
    reset_state(this);
}

// 0x005799D0
void Balance::halt(const char* why)
{
    if (skater::career_physics::balance_log_on() && left_button_ != 0U && right_press_ != 0U) { // (not original)
        get_log("balance: %s end halt why=%s frame=%u lean=%.6g time=%.6g rail_time=%.6g", balance_trick_->kind_name(this), why,
                log_frame_, static_cast<double>(lean_), static_cast<double>(clock_), static_cast<double>(on_rail_seconds_));
    }
    if (score_display(points_held_)) {
        show_lean(score_display(points_held_), 0, 0.0F);
        show_lean2(score_display(points_held_), 0, 0.0F);
    }
    left_button_ = 0;
    right_press_ = 0;
}

// 0x00579A00
void Balance::kickoff(BalanceKickoff balance_kickoff, bool check_flipped, bool backwards)
{
    const auto left_button = balance_kickoff.left_button_;
    const auto right_button = balance_kickoff.right_button_;
    const auto trick = balance_kickoff.trick;
    left_button_ = left_button;
    right_press_ = right_button;
    trick_ = trick;
    clock_ = 0.0F;
    pushed_ = false;
    check_flipped_ = check_flipped;
    backwards_ = backwards;
    int same_logged = -1; // (for [debug] balance_log: the rail test's answer, -1 none)
    const uint32_t type = get_trick_type(balance_trick_);
    if (type == kGrind || type == kSlide) {
        auto* core = core::down_cast<skater::SkaterPhysicsModule>(skater_->fetch_module(kSkaterCorePhysics));
        void* rail = core->rail_node();
        if (rail_ != -1) {
            // The same rail: the same node (NOT ORIGINAL, round BALREPEAT: or any node of its rail, in a career whose
            // game counted the whole rail - career_physics.h kSameGrindWholeRail).
            const auto* node = static_cast<GrindPoint*>(rail);
            const bool same =
                skater::career_physics::differs(skater::career_physics::EngineDifference::kSameGrindWholeRail)
                    ? node->on_same_rail(static_cast<uint32_t>(rail_))
                    : node->is_named(static_cast<uint32_t>(rail_));
            same_logged = same ? 1 : 0;
            if (same) {
                on_rail_seconds_ =
                    static_cast<float>(get_physics(balance_trick_, kSameGrindAddTime) + on_rail_seconds_);
            } else {
                const maths::X87 time = on_rail_seconds_ - get_physics(balance_trick_, kNewGrindSubTime);
                on_rail_seconds_ = static_cast<float>(time);
                if (time < 0.0) {
                    on_rail_seconds_ = 0.0F;
                }
                cheese_ = 0.0F;
            }
        }
        rail_ = static_cast<int>(static_cast<GrindPoint*>(rail)->label());
        // A robot rail: a short run (under half a second) gets time and a nudge. (NOT ORIGINAL, round PHYSDIFF: not in
        // a career whose game had none - career_physics.h kNoRobotRail.)
        const float run_time = score_display(points_held_)->robot_factor();
        if (run_time < kRobotRunTime &&
            !skater::career_physics::differs(skater::career_physics::EngineDifference::kNoRobotRail)) {
            auto inverse = static_cast<float>(1.0 / run_time);
            on_rail_seconds_ = static_cast<float>(
                (skater::career_physics::fetch_float(kRobotRailAddTime) * maths::X87(inverse) * kHalf) +
                on_rail_seconds_);
            float side = -1.0F;
            if (!(lean_speed_ < 0.0F)) {
                side = 1.0F;
            }
            lean_ = static_cast<float>(
                (skater::career_physics::fetch_float(kRobotRailNudge) * maths::X87(inverse) * side * kHalf) + lean_);
        }
    }
    auto repeat_min = static_cast<float>(get_physics(balance_trick_, kRepeatMin));
    if (maths::x87fn::fabs(lean_speed_) != 0.0F) {
        const maths::X87 speed = get_physics(balance_trick_, kRepeatMultiplier) * lean_speed_;
        lean_speed_ = static_cast<float>(speed);
        if (maths::x87fn::fabs(speed) < repeat_min) {
            lean_speed_ = static_cast<float>((speed < 0.0 ? -1.0 : 1.0) * repeat_min);
        }
    } else {
        lean_speed_ = repeat_min;
        const uint32_t balance = get_trick_type(balance_trick_);
        if (balance == kNosemanual) {
            lean_speed_ = -repeat_min;
        } else if (balance != kManual && (maths::rnd(2) != 0)) {
            lean_speed_ = -lean_speed_;
        }
    }
    const maths::X87 lean = get_physics(balance_trick_, kLeanRepeatMultiplier) * lean_;
    lean_ = static_cast<float>(lean);
    lean_ = static_cast<float>(((lean < 0.0 ? -1.0 : 1.0) * cheese_) + lean);
    const maths::X87 bail = get_physics(balance_trick_, kLeanBailAngle);
    if (maths::x87fn::fabs(lean_) > bail) {
        // Kept just inside the bail angle, leaning the way it speeds.
        auto limit = static_cast<float>(kBailFraction * bail);
        lean_ = limit;
        maths::X87 side = lean_speed_ < 0.0F ? -1.0 : 1.0;
        lean_ = static_cast<float>(maths::x87fn::fabs(limit) * side);
        side = lean_speed_ < 0.0F ? -1.0 : 1.0;
        lean_speed_ = static_cast<float>(side * bail);
    }
    if (skater::career_physics::balance_log_on()) { // (not original: [debug] balance_log)
        get_log("balance-log: start trick=%08x rail=%08x same_rail=%d on_rail=%.6g lean=%.9g lean_speed=%.9g cheese_carried=%.6g",
                get_trick_type(balance_trick_), static_cast<uint32_t>(rail_), same_logged, static_cast<double>(on_rail_seconds_),
                static_cast<double>(lean_), static_cast<double>(lean_speed_), static_cast<double>(cheese_));
    }
    if (skater::career_physics::balance_log_on()) { // (not original: [debug] balance_log)
        get_log("balance: %s start trick=%08x left=%08x right=%08x check_flipped=%d backwards=%d repeat_applied: lean=%.6g "
                "speed=%.6g rail_time=%.6g best=%.6g",
                balance_trick_->kind_name(this), trick, left_button, right_button, check_flipped ? 1 : 0, backwards ? 1 : 0,
                static_cast<double>(lean_), static_cast<double>(lean_speed_), static_cast<double>(on_rail_seconds_),
                static_cast<double>(best_time_));
    }
    log_frame_ = 0;
    cheese_ = static_cast<float>(get_physics(balance_trick_, kCheese));
    show_meter_ = false;
    start_time_ = get_clock();
}

// 0x00579CC0
void Balance::tick_frame()
{
    auto frame = static_cast<float>(frame_clock::get_slomo_frame_seconds());
    if ((left_button_ == 0U) || (right_press_ == 0U)) {
        return;
    }
    auto* net = online::net_game_state().online_hub();
    if (net->host()) {                                                         // (the folded getter 0x005480C0)
        net->roster().find_player_slot_by_obj(static_cast<uint16_t>(skater_->ident())); // (its result unused)
    }
    // NOT ORIGINAL (round T1BRAKE): THUG1's balance - career_physics.h kBalanceRampedSafePush.
    const bool thug1_balance =
        skater::career_physics::differs(skater::career_physics::EngineDifference::kBalanceRampedSafePush);
    // NOT ORIGINAL (round T4DIFFS1): THPS4's terms - career_physics.h kBalanceFrameScaleLast (THPS4.exe 0x0049CBF0; its
    // frame scale 0x004B3F10: x frame x 60, unrounded).
    const bool thps4_terms =
        !thug1_balance &&
        skater::career_physics::differs(skater::career_physics::EngineDifference::kBalanceFrameScaleLast);
    const auto frame_scaled = [&](float term) { return maths::X87(term) * frame * kFrames; };
    // The cheese wears off.
    if (cheese_ > kCheeseFloor) {
        auto cheese = static_cast<float>(get_physics(balance_trick_, kCheese));
        maths::X87 wear = cheese / get_physics(balance_trick_, kCheeseFrames) * frame * kFrames;
        if (thug1_balance) { // (THUG1.exe 0x0050BA53-0x0050BA6C: the rate and the wear stored as floats)
            const auto rate = static_cast<float>(cheese / get_physics(balance_trick_, kCheeseFrames));
            wear = static_cast<float>(maths::X87(rate) * frame * kFrames);
        } else if (thps4_terms) { // (THPS4.exe 0x0049CC3F-0x0049CC6D: the rate stored, the wear left unrounded)
            wear = frame_scaled(static_cast<float>(cheese / get_physics(balance_trick_, kCheeseFrames)));
        }
        const maths::X87 left = cheese_ - wear;
        cheese_ = static_cast<float>(left);
        if (left < 0.0) {
            cheese_ = 0.0F;
        }
    }
    score_display(points_held_)->tweak_trick(static_cast<int>(trick_));
    clock_ = static_cast<float>(maths::X87(frame) + clock_);
    on_rail_seconds_ = static_cast<float>(maths::X87(frame) + on_rail_seconds_);
    ObjectModule* stats = skater_->fetch_module(kStatsManager);
    core::down_cast<AttributeTracker>(stats)->check_balance_time(checksums::Name{get_trick_type(balance_trick_)}, clock_, 0);
    // The lean speeds up.
    auto gravity = static_cast<float>(get_physics(balance_trick_, kLeanGravityStat));
    auto instable_rate = static_cast<float>(get_physics(balance_trick_, kInstableRate));
    const maths::X87 instable =
        get_physics(balance_trick_, kInstableBase) + (instable_rate * maths::X87(on_rail_seconds_));
    if (thug1_balance) {
        // (THUG1.exe 0x0050BB0F-0x0050BB7F: each part stored as a float)
        const auto unstable = static_cast<float>(instable);
        const auto leaned = static_cast<float>(maths::X87(lean_) * gravity * unstable);
        const auto leaned_frame = static_cast<float>(maths::X87(leaned) * frame * kFrames);
        const auto grown = static_cast<float>(maths::X87(leaned_frame) + lean_);
        const auto speed = static_cast<float>(maths::X87(unstable) * lean_speed_);
        const auto moved = static_cast<float>(kFrames * (maths::X87(frame) * speed));
        lean_ = static_cast<float>(maths::X87(grown) + moved);
    } else if (thps4_terms) {
        // (THPS4.exe 0x0049CCEE-0x0049CD3D: instable stored; instable x lean x gravity, scaled, added and stored; then
        // instable x lean speed, scaled, added to that and stored)
        const auto unstable = static_cast<float>(instable);
        const auto leaned = static_cast<float>(maths::X87(unstable) * lean_ * gravity);
        lean_ = static_cast<float>(frame_scaled(leaned) + lean_);
        const auto speed = static_cast<float>(maths::X87(unstable) * lean_speed_);
        lean_ = static_cast<float>(frame_scaled(speed) + lean_);
    } else {
        const maths::X87 grown = ((gravity * instable * frame * kFrames) + 1.0) * lean_;
        lean_ = static_cast<float>(grown + (instable * lean_speed_ * frame * kFrames));
    }
    if (skater::career_physics::balance_log_on()) { // (not original: [debug] balance_log)
        get_log("balance-log: tick trick=%08x frame=%.6g on_rail=%.6g gravity=%.6g instable_rate=%.6g instable=%.9g lean=%.9g "
                "lean_speed=%.9g cheese=%.6g",
                get_trick_type(balance_trick_), static_cast<double>(frame), static_cast<double>(on_rail_seconds_),
                static_cast<double>(gravity), static_cast<double>(instable_rate), instable.value(), static_cast<double>(lean_),
                static_cast<double>(lean_speed_), static_cast<double>(cheese_));
    }
    const bool left = get_held(input_, left_button_);
    const bool right = get_held(input_, right_press_);
    if (!left && !right) {
        pushed_ = true;
    }
    auto safe_period = static_cast<uint32_t>(skater::career_physics::fetch_int(kBalanceSafeButtonPeriod));
    const uint32_t elapsed = get_clock() - start_time_;
    if (skater::career_physics::balance_log_on()) { // (not original: [debug] balance_log)
        get_log("balance-log: buttons %08x=%d %08x=%d pushed=%d elapsed=%u ms", left_button_, left ? 1 : 0, right_press_,
                right ? 1 : 0, pushed_ ? 1 : 0, elapsed);
    }
    if (!pushed_ && elapsed > ints::as_unsigned(skater::career_physics::fetch_int(kBalanceIgnoreButtonPeriod))) {
        pushed_ = true;
    }
    // THUG1's push (0x0050BC34-0x0050BC62): the push's step stored as a float, then times the ramp.
    const auto thug1_push = [&](float scale) {
        const auto step = static_cast<float>(maths::X87(static_cast<float>(get_physics(balance_trick_, kLeanAcc))) *
                                             frame * kFrames);
        return maths::X87(step) * scale;
    };
    // THPS4's push (0x0049CE07-0x0049CE24, 0x0049CE77-0x0049CE91): Lean_Acc stored, scaled by the frame, times the
    // ramp - unrounded.
    const auto thps4_push = [&](float scale) {
        return frame_scaled(static_cast<float>(get_physics(balance_trick_, kLeanAcc))) * scale;
    };
    // The safe period's ramp: THUG2's integer division (0 inside the period), THUG1's float one (0x0050BC10).
    const auto safe_ramp = [&]() {
        if (thug1_balance) {
            return static_cast<float>(maths::X87(elapsed) / maths::X87(safe_period));
        }
        const auto ratio = elapsed / safe_period; // (an integer division: 0 here)
        return static_cast<float>(ratio);
    };
    if (left && pushed_) {
        // Pushing back - not at all before the safe period while leaning the other way (the original's ratio is an
        // integer division: 0 then).
        float scale = 1.0F;
        if (lean_ < 0.0F && elapsed < safe_period) {
            scale = safe_ramp();
        }
        lean_speed_ = thug1_balance ? static_cast<float>(maths::X87(lean_speed_) - thug1_push(scale))
                      : thps4_terms ? static_cast<float>(maths::X87(lean_speed_) - thps4_push(scale))
                                    : static_cast<float>(lean_speed_ - (get_physics(balance_trick_, kLeanAcc) * scale *
                                                                        frame * kFrames));
    } else if (right && pushed_) {
        float scale = 1.0F;
        if (lean_ > 0.0F && elapsed < safe_period) {
            scale = safe_ramp();
        }
        lean_speed_ = thug1_balance ? static_cast<float>(thug1_push(scale) + lean_speed_)
                      : thps4_terms ? static_cast<float>(thps4_push(scale) + lean_speed_)
                                    : static_cast<float>((get_physics(balance_trick_, kLeanAcc) * scale * frame *
                                                          kFrames) + lean_speed_);
    } else {
        // No button: a random shake.
        const float speed = maths::x87fn::fabs(lean_speed_);
        if (get_physics(balance_trick_, kLeanMinSpeed) > speed) {
            const int range = static_cast<int>(get_physics(balance_trick_, kLeanRndSpeed)) | 1;
            auto shake = static_cast<float>(maths::rnd(range));
            lean_speed_ = maths::get_sign(lean_speed_) * shake;
        } else {
            auto shake = static_cast<float>(maths::rnd(kShakeRange));
            if (thug1_balance) { // (THUG1.exe 0x0050BD81-0x0050BDA1: / 100.0, a double)
                lean_speed_ = static_cast<float>(((maths::X87(shake) / kThug1ShakeDivisor) * maths::get_sign(lean_speed_)) +
                                                 lean_speed_);
            } else {
                lean_speed_ = (maths::get_sign(lean_speed_) * shake * kShakeScale) + lean_speed_;
            }
        }
    }
    if (skater::career_physics::balance_log_on()) { // (not original: [debug] balance_log - only reads)
        ++log_frame_;
        get_log("balance: %s frame=%u lean=%.6g speed=%.6g push=%s cheese=%.6g time=%.6g rail_time=%.6g best=%.6g bail_at=%.6g",
                balance_trick_->kind_name(this), log_frame_, static_cast<double>(lean_), static_cast<double>(lean_speed_),
                (left && pushed_) ? "left" : ((right && pushed_) ? "right" : "none"), static_cast<double>(cheese_),
                static_cast<double>(clock_), static_cast<double>(on_rail_seconds_), static_cast<double>(best_time_),
                static_cast<double>(static_cast<float>(get_physics(balance_trick_, kLeanBailAngle))));
    }
    if (!skater_->own_script()) {
        skater_->set_own_script(script::host().create());
    }
    // Past the bail angle: the skater falls.
    const float lean = maths::x87fn::fabs(lean_);
    if (get_physics(balance_trick_, kLeanBailAngle) < lean) {
        if (skater::career_physics::balance_log_on()) { // (not original: [debug] balance_log)
            get_log("balance: %s end bail why=|lean| %.6g > Lean_Bail_Angle %.6g (%s) frame=%u time=%.6g", balance_trick_->kind_name(this),
                    static_cast<double>(lean), static_cast<double>(static_cast<float>(get_physics(balance_trick_, kLeanBailAngle))),
                    lean_ > 0.0F ? "OffMeterTop" : "OffMeterBottom", log_frame_, static_cast<double>(clock_));
        }
        skater_->post_own_event(lean_ > 0.0F ? kOffMeterTop : kOffMeterBottom, nullptr);
        lean_ = 0.0F;
        get_trick_type(balance_trick_) = 0;
    }
    // The balance meter (the anim blender's).
    if (show_meter_) {
        bool flip = backwards_;
        if (check_flipped_) {
            auto* core = core::down_cast<skater::SkaterPhysicsModule>(skater_->fetch_module(kSkaterCorePhysics));
            if (core->state()->flag(PoseFlag::kFlipped).on != 0U) {
                flip = !flip;
            }
        }
        if (ObjectModule* blender = skater_->fetch_module(kAnimBlender)) {
            const maths::X87 position = flip ? 4096.0 - lean_ : lean_ + 4096.0;
            core::down_cast<AnimBlenderComponent>(blender)->first_channel_47e_280(
                static_cast<float>(position * kPositionToUnits), 1);
        }
    }
    auto shown = lean_ * -kLeanToUnits;
    if (hide_display_ || (get_trick_type(balance_trick_) == 0U)) {
        return;
    }
    const bool up_down =
        (left_button_ == kUp || left_button_ == kDown) && (right_press_ == kUp || right_press_ == kDown);
    void* score = score_display(points_held_);
    if (!score) {
        return;
    }
    if (up_down) {
        show_lean2(score, 1, shown);
    } else {
        show_lean(score, 1, shown);
    }
}

} // namespace objects
