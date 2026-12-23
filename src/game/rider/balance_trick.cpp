// The skater's balance trick component (GameObjects::RiderTeeterMoves): see balance_trick.h.

#include "base/maths/x87.h"
#include "game/rider/career_physics.h"
#include "game/rider/balance_trick.h"

#include <cstdint>
#include <new>
#include <gsl/pointers>
#include <array>
#include <span>

#include "engine/objects/anim_blender.h"
#include "engine/objects/entity.h"
#include "engine/script/cscript.h"
#include "engine/script/host.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "game/skate/point_tally.h"
#include "platform/run_log.h"
#include "game/rider/rider.h"
#include "game/rider/skitch.h"
#include "engine/objects/car_physics.h"
#include "engine/objects/node_components.h"
#include "engine/objects/camera_lookaround.h"
#include "game/rider/skater_score.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"

namespace objects {
namespace {
constexpr int kValueCount = 5;
constexpr uint32_t kDoingBalanceTrick = 0x6DF82E70; // DoingBalanceTrick
constexpr uint32_t kSkaterBalanceTrick = 0x589E5FB3; // SkaterBalanceTrick
} // namespace

std::array<script::MemberFunctionEntry, 2>& balance_trick_member_functions()
{
    static std::array<script::MemberFunctionEntry, 2> balance_trick_member_functions{{
        {.callsign_ = kDoingBalanceTrick, .owner_kind_ = kSkaterBalanceTrick}, {.callsign_ = 0, .owner_kind_ = kSkaterBalanceTrick}}};
    return balance_trick_member_functions;
}

namespace {

constexpr uint32_t kAnimBlender = 0x7149B753, kSkaterScore = 0xD262802F;

// Member functions
constexpr uint32_t kSwitchOffBalanceMeter = 0x78E669AB, kSwitchOnBalanceMeter = 0x73727701,
                   kStartBalanceTrick = 0x6CC475B7, kAdjustBalance = 0x7A0DCD4B, kSetWobbleDetails = 0xEA6D0EFD,
                   kStopBalanceTrick = 0xE553A5B8, kDoBalanceTrick = 0x7E92670C;
// Parameters
constexpr uint32_t kTimeAdd = 0x3A4E9413, kLeanAdd = 0x0B4CECC1, kPaceBoost = 0xEB9ECABB, kDurationScale = 0x4C074698,
                   kLeanMult = 0x24EBF718, kSpeedMult = 0x94DBBD1C, kWobble = 0x6D941203,
                   kDefaultWobbleParams = 0x5ADB96D4, kWobbleParams = 0xD095379C, kEquilibriumArgs = 0x647FACC2,
                   kTweak = 0x2BFD3D35, kButtonA = 0x4F1A0B01, kButtonB = 0xD6135ABB, kTypeName = 0x7321A8D6,
                   kIsATap = 0x2335E1E1, kDoFlipCheck = 0x1304E677, kPlayRangeAnimBackwards = 0x08FE31ED,
                   kClearCheese = 0xBBDB0F78;
// NOT ORIGINAL (round CAREERSKATER2): THPS3's / THPS4's skater member SetExceptionThatPreservesBalanceTrick <exception>.
constexpr uint32_t kSetExceptionThatPreservesBalanceTrick = 0xD9814B93;
// The wobble's values (each a structure for get_scaled_value).
constexpr std::array<uint32_t, 5> kWobbleNames = {{0xFD266A26 /* WobbleAmpA */, 0x642F3B9C /* WobbleAmpB */,
                                      0x0F43FD49 /* WobbleK1 */, 0x964AACF3 /* WobbleK2 */,
                                      0xF90B0824 /* SpazFactor */}};
// The physics structures of the types.
constexpr uint32_t kSwitchFactor = 0x9016B4E7; // switch (a stat range's switch factor)
constexpr uint32_t kGrindParams = 0x6B7FDADD, kManualParams = 0xB8CC8633, kSkitchParams = 0xFC87CC01,
                   kLipParams = 0xBE615D0A;

Rider* skater_of(GameEntity* object) { return core::down_cast<Rider>(object); }

} // namespace

// 0x004F9170
gsl::owner<ObjectModule*> RiderTeeterMoves::fabricate() { return new RiderTeeterMoves; }

// 0x004F8CD0
void RiderTeeterMoves::publish_method_table()
{
    script::register_member_function_table(balance_trick_member_functions());
}

// 0x004F8F80
RiderTeeterMoves::RiderTeeterMoves()
{
    // (the four balances - manual_, grind_, lip_, skitch_ - are constructed first, as members)
    set_kind_tag(kType);
}

// 0x004F8CF0 (0x004F9010 the deleting one)
// (the balances' destructors do nothing)
RiderTeeterMoves::~RiderTeeterMoves() = default;

// 0x004F9040
void RiderTeeterMoves::configure_from_data(script::Struct* /*params*/)
{
    manual_.prepare_all(entity());
    grind_.prepare_all(entity());
    lip_.prepare_all(entity());
    skitch_.prepare_all(entity());
}

// 0x004F9080
void RiderTeeterMoves::seal()
{
    anim_blender_ptr_ = core::down_cast<AnimBlenderComponent>(entity()->fetch_module(kAnimBlender));
}

// 0x004F8D70
int RiderTeeterMoves::in_balance_move(script::Struct* /*params*/, script::Script* /*script*/) const
{
    return started_ ? 1 : 0;
}

// 0x004F8D80
void RiderTeeterMoves::clear_best_times()
{
    manual_.clear_best_time();
    grind_.clear_best_time();
    lip_.clear_best_time();
    skitch_.clear_best_time();
}

// 0x004F8DB0
void RiderTeeterMoves::keep_best_times()
{
    manual_.keep_best_time();
    grind_.keep_best_time();
    lip_.keep_best_time();
    skitch_.keep_best_time();
}

// 0x004F8DE0
void RiderTeeterMoves::get_reset()
{
    manual_.get_reset();
    grind_.get_reset();
    skitch_.get_reset();
    lip_.get_reset();
    trick_ = 0;
    started_ = false;
}

// 0x004F8EE0
void RiderTeeterMoves::halt(const char* why)
{
    manual_.halt(why);
    grind_.halt(why);
    lip_.halt(why);
    skitch_.halt(why);
    trick_ = 0;
    started_ = false;
}

const char* RiderTeeterMoves::kind_name(const Balance* balance) const
{
    if (balance == &manual_) {
        return "manual";
    }
    if (balance == &grind_) {
        return "grind";
    }
    if (balance == &lip_) {
        return "lip";
    }
    if (balance == &skitch_) {
        return "skitch";
    }
    return "unknown";
}

template <typename Self>
auto* RiderTeeterMoves::balance_of(Self* self)
{
    using Result = decltype(&self->manual_);
    switch (self->trick_) {
    case kManual:
    case kNoseManual:
        return &self->manual_;
    case kGrind:
    case kSlide:
        return &self->grind_;
    case kSkitch:
        return &self->skitch_;
    case kLip:
        return &self->lip_;
    default:
        return static_cast<Result>(nullptr);
    }
}
Balance* RiderTeeterMoves::at_hand() { return balance_of(this); }
const Balance* RiderTeeterMoves::at_hand() const { return balance_of(this); }

// 0x004F8E20
void RiderTeeterMoves::get_buttons(int* count, std::span<uint32_t> buttons) const
{
    const Balance* balance = at_hand();
    if (!balance) {
        *count = 0;
        return;
    }
    *count = 2;
    core::at(buttons, 0) = balance->left_button();
    core::at(buttons, 1) = balance->right_press();
}

// 0x004F8F20
float RiderTeeterMoves::get_lean() const
{
    const Balance* balance = at_hand();
    return balance ? balance->lean() : 0.0F;
}

// 0x004F90A0
float RiderTeeterMoves::get_physics_value(uint32_t name)
{
    if (call_args_) {
        return skater_of(entity())->get_scaled_param(name, call_args_);
    }
    uint32_t structure = 0;
    switch (trick_) {
    case kGrind:
    case kSlide:
        structure = kGrindParams;
        break;
    case kManual:
    case kNoseManual:
        structure = kManualParams;
        break;
    case kSkitch:
        structure = kSkitchParams;
        break;
    case kLip:
        structure = kLipParams;
        break;
    default:
        return 0.0F;
    }
    Rider* skater = skater_of(entity());
    return skater->get_scaled_param(name, skater::career_physics::fetch_struct(structure));
}

// 0x004F91D0
void RiderTeeterMoves::clear_params()
{
    if (script::Struct* params = call_args_) {
        params->get_clear();
        script::delete_struct(params);
        call_args_ = nullptr;
    }
}

// 0x004F9370
void RiderTeeterMoves::change_args(script::Struct* params)
{
    if (!call_args_) {
        call_args_ = script::new_struct();
    }
    call_args_->get_clear();
    call_args_->append_structure_if_any(params);
}

// 0x004F9200
void RiderTeeterMoves::set_wobble(script::Struct* wobble)
{
    if (!entity()->own_script()) {
        // (a script from the script pool - the 0xF4 bytes the original carved - made by the runtime)
        entity()->set_own_script(script::host().create());
    }
    std::array<float, kValueCount> values{};
    script::Struct* value = nullptr; // (not cleared again: a missing one leaves the last found)
    for (int i = 0; i < kValueCount; ++i) {
        wobble->read_sub_struct(core::at(kWobbleNames, i), &value, 1);
        core::at(values, i) = skater_of(entity())->get_scaled_value(value);
    }
    if (skater::career_physics::balance_log_on()) { // (not original: [debug] balance_log)
        get_log("balance-log: wobble set: AmpA=%.6g AmpB=%.6g K1=%.6g K2=%.6g Spaz=%.6g (%s)", static_cast<double>(core::at(values, 0)),
                static_cast<double>(core::at(values, 1)), static_cast<double>(core::at(values, 2)), static_cast<double>(core::at(values, 3)),
                static_cast<double>(core::at(values, 4)),
                skater::career_physics::differs(skater::career_physics::EngineDifference::kWobbleFromManualParams)
                    ? "the career's ManualParams"
                    : "the PlayAnim's WobbleParams or DefaultWobbleParams");
    }
    anim_blender_ptr_->first_channel_47e_450(values, 1);
}

// NOT ORIGINAL (round CAREERSKATER2) - see balance_trick.h. THPS3.exe 0x0049A5DE-0x0049A60B: an exception whose name
// isn't +0x654 sets the balance kind and started to 0 and the panel's two meters off (0x00459A20 / 0x00459A60 with 0, 0);
// halt() does that (its Balance::halt per balance: the same panel's meters off, and the balance's buttons, read only
// while its kind is the one at hand, cleared - a new DoBalanceTrick sets them again).
void RiderTeeterMoves::end_balance_at_exception(script::Script* script, uint32_t exception)
{
    if (!skater::career_physics::differs(skater::career_physics::EngineDifference::kExceptionEndsBalance)) {
        return;
    }
    auto* object = dynamic_cast<GameEntity*>(script->entity().get_pull());
    if (object == nullptr) {
        return;
    }
    auto* balance = static_cast<RiderTeeterMoves*>(object->fetch_module(kType));
    if (balance == nullptr || exception == balance->balance_keeping_exception_) {
        return;
    }
    if (skater::career_physics::balance_log_on() && (balance->trick_ != 0U || balance->started_)) {
        get_log("balance-log: exception %08x ends the balance trick %08x (started=%d)", exception, balance->trick_,
                balance->started_ ? 1 : 0);
    }
    balance->halt("exception");
}

// 0x004F9420
int RiderTeeterMoves::invoke_method_by_name(uint32_t name, script::Struct* params, script::Script* /*script*/)
{
    switch (name) {
    case kSwitchOffBalanceMeter: {
        auto* score = entity()->fetch_module(kSkaterScore);
        modules::PointTally* display = core::down_cast<RiderPointKeeper>(score)->points_held();
        display->set_teeter_gauge(false, 0.0F);
        display->set_wheelie_gauge(false, 0.0F);
        manual_.hide_display();
        grind_.hide_display();
        lip_.hide_display();
        skitch_.hide_display();
        return 1;
    }
    case kSwitchOnBalanceMeter:
        manual_.show_display();
        grind_.show_display();
        lip_.show_display();
        skitch_.show_display();
        return 1;
    case kStartBalanceTrick:
        started_ = true;
        return 1;
    case kAdjustBalance: {
        if (trick_ == 0U) {
            return 1;
        }
        float time_add = 0.0F;
        float lean_add = 0.0F;
        float speed_add = 0.0F;
        float time_mult = 1.0F;
        float lean_mult = 1.0F;
        float speed_mult = 1.0F;
        params->fetch_float(kTimeAdd, &time_add, 0);
        params->fetch_float(kLeanAdd, &lean_add, 0);
        params->fetch_float(kPaceBoost, &speed_add, 0);
        params->fetch_float(kDurationScale, &time_mult, 0);
        params->fetch_float(kLeanMult, &lean_mult, 0);
        params->fetch_float(kSpeedMult, &speed_mult, 0);
        // (an unknown type has no balance: the original crashes here) NOT ORIGINAL (round BALREPEAT): the manual's
        // whatever the balance trick, in a career whose game did so (career_physics.h kAdjustBalanceManualOnly).
        Balance* balance =
            skater::career_physics::differs(skater::career_physics::EngineDifference::kAdjustBalanceManualOnly)
                ? &manual_
                : at_hand();
        const maths::X87 time = (maths::X87(time_mult) * balance->on_rail_seconds()) + time_add;
        balance->set_on_rail_seconds(time < 0.0 ? 0.0F : static_cast<float>(time));
        // The lean and its speed scaled, then pushed further the way they lean.
        const maths::X87 lean = maths::X87(lean_mult) * balance->lean();
        balance->set_lean(static_cast<float>(lean));
        balance->set_lean(static_cast<float>(((lean < 0.0 ? -1.0F : 1.0F) * maths::X87(lean_add)) + lean));
        const maths::X87 speed = maths::X87(speed_mult) * balance->lean_speed();
        balance->set_lean_speed(static_cast<float>(speed));
        balance->set_lean_speed(
            static_cast<float>(((speed < 0.0 ? -1.0F : 1.0F) * maths::X87(speed_add)) + speed));
        if (skater::career_physics::balance_log_on()) { // (not original: [debug] balance_log - round CAREERSKATER)
            get_log("balance-log: adjust trick=%08x time_add=%.6g speed_mult=%.6g -> on_rail=%.6g lean=%.9g lean_speed=%.9g",
                    trick_, static_cast<double>(time_add), static_cast<double>(speed_mult),
                    static_cast<double>(balance->on_rail_seconds()), static_cast<double>(balance->lean()),
                    static_cast<double>(balance->lean_speed()));
        }
        return 1;
    }
    case kSetWobbleDetails: {
        if (params->has_bare_flag(kWobble)) {
            manual_.show_meter();
            grind_.show_meter();
            lip_.show_meter();
            skitch_.show_meter();
        }
        if (skater::career_physics::differs(skater::career_physics::EngineDifference::kWobbleFromManualParams)) {
            // NOT ORIGINAL (round PHYSDIFF): a career whose game took the wobble from ManualParams alone - set once at
            // the skater's set-up and reset (THPS3.exe 0x004B29E0 from 0x004AB3A0 / 0x004ACA10), after the reset
            // put it in its own stance (not switch: the ranges' switch factor never applied). Every wobble anim plays
            // with those values, whatever the PlayAnim asks for.
            script::StructPtr manual = script::make_struct();
            manual->append_structure_if_any(skater::career_physics::fetch_struct(kManualParams));
            for (const uint32_t wobble_name : kWobbleNames) {
                script::Struct* range = nullptr;
                if (manual->read_sub_struct(wobble_name, &range, 0) && range) {
                    range->erase_module(kSwitchFactor);
                }
            }
            set_wobble(manual.get());
            return 1;
        }
        script::Struct* wobble = script::read_sub_struct(kDefaultWobbleParams); // (asserted)
        params->read_sub_struct(kWobbleParams, &wobble, 0);
        set_wobble(wobble);
        return 1;
    }
    case kStopBalanceTrick:
        halt("StopBalanceTrick");
        return 1;
    case kSetExceptionThatPreservesBalanceTrick:
        // NOT ORIGINAL (round CAREERSKATER2): THPS3.exe 0x004B1752 (the unnamed name into +0x654), THPS4.exe 0x004D455B
        // (+0x3394). Read only by end_balance_at_exception, in a career whose game had it.
        balance_keeping_exception_ = 0;
        params->read_hash_value(0U, &balance_keeping_exception_, 0);
        return 1;
    case kDoBalanceTrick: {
        clear_params();
        // NOT ORIGINAL (round BALREPEAT): a career whose game's DoBalanceTrick read only the kind, buttons, tweak and
        // flags (career_physics.h kBalanceStartByKindOnly): no balance args, a manual and a nose manual two kinds, no
        // tap, no ClearCheese.
        const bool by_kind_only =
            skater::career_physics::differs(skater::career_physics::EngineDifference::kBalanceStartByKindOnly);
        script::Struct* balance_params = nullptr;
        if (!by_kind_only && params->read_sub_struct(kEquilibriumArgs, &balance_params, 0)) {
            change_args(balance_params);
        }
        int tweak = 0;
        params->fetch_int_value(kTweak, &tweak, 0);
        uint32_t button_a = 0;
        uint32_t button_b = 0;
        uint32_t type = 0;
        params->read_hash_value(kButtonA, &button_a, 1);
        params->read_hash_value(kButtonB, &button_b, 1);
        params->read_hash_value(kTypeName, &type, 0);
        // The same trick (a manual and a nose manual count as one) or a tap: carried on. (NOT ORIGINAL, round
        // T1DIFFS2: only the same type, no tap, in a career whose game's DoBalanceTrick tested only that -
        // kBalanceSameTypeOnly, THUG.exe 0x0055C370.)
        const bool same_type_only =
            by_kind_only || skater::career_physics::differs(skater::career_physics::EngineDifference::kBalanceSameTypeOnly);
        if (trick_ == type ||
            (!same_type_only && ((trick_ == kManual && type == kNoseManual) || (trick_ == kNoseManual && type == kManual)))) {
            return 1;
        }
        int tap = 0;
        if (!same_type_only && params->fetch_int_value(kIsATap, &tap, 0)) {
            return 1;
        }
        trick_ = type;
        const bool check_flipped = params->has_bare_flag(kDoFlipCheck);
        const bool backwards = params->has_bare_flag(kPlayRangeAnimBackwards);
        const bool clear_cheese = !by_kind_only && params->has_bare_flag(kClearCheese);
        Balance* balance = at_hand();
        if (!balance) {
            return 1;
        }
        if (clear_cheese) {
            balance->get_reset();
        }
        balance->keep_best_time();
        balance->kickoff({.left_button_ = button_a, .right_button_ = button_b, .trick = static_cast<uint32_t>(tweak)},
                         check_flipped, backwards);
        return 1;
    }
    default:
        return 2;
    }
}

} // namespace objects
