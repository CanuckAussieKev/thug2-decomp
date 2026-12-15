// NOT ORIGINAL (round T4MINI) - THPS4's minigames (see goal_minigame.h) and their commands.

#include "game/goals/goal_minigame.h"

#include <algorithm>
#include <cstdint>

#include "base/core/checksums.h"
#include "base/core/enum_ops.h"
#include "engine/script/context.h"
#include "engine/script/cscript.h"
#include "engine/script/param_struct.h"
#include "game/goals/goal_manager.h"
#include "game/goals/objective.h"
#include "game/skate/ported_career.h"
#include "platform/run_log.h"

namespace goals {

namespace {

uint32_t name_hash(const char* name) { return checksums::hash_from_text(name); }

const uint32_t kMinigame = name_hash("minigame");
const uint32_t kBettingGuy = name_hash("betting_guy");
const uint32_t kTime = name_hash("time");
const uint32_t kCashLimit = name_hash("cash_limit");
const uint32_t kMinigameRecord = name_hash("minigame_record");
const uint32_t kLastAttempt = name_hash("last_attempt");
const uint32_t kAmount = name_hash("amount");
const uint32_t kName = name_hash("name");
const uint32_t kInit = name_hash("init");
constexpr int kMillisecondsPerSecond = 1000;
constexpr int kNoRecord = -1; // a saved record of none (THPS4 0x004E7590's default)

// THPS4's minigame panel scripts (minigame_utilities.qb), the career's version of each (its script prefix).
uint32_t panel_script(const char* name) { return ported_career::hook_script(name, name_hash(name)); }

uint32_t goal_name(script::Struct* params)
{
    uint32_t name = 0;
    params->read_hash_value(kName, &name, 0);
    return name;
}

// The minigame the command names, null if it names none (or a goal of another kind).
MinigameObjective* named_minigame(script::Struct* params)
{
    GoalManager* manager = get_objective_board();
    Objective* goal = manager != nullptr ? manager->goals().get_pull(goal_name(params)) : nullptr;
    if (goal == nullptr || !MinigameObjective::is_minigame(goal->fetch_args())) {
        return nullptr;
    }
    return static_cast<MinigameObjective*>(goal);
}

// THPS4's betting guy (a goal with `betting_guy` - goal_utilities.qb AddBettingGuy): the bet commands act on the first
// one (0x004F0DE0 and the others walk the goals for it). No level of THPS4 registers one, and the port has no betting
// guy class: one found is reported and taken as none.
bool betting_guy_present(const char* command)
{
    GoalManager* manager = get_objective_board();
    if (manager == nullptr) {
        return false;
    }
    for (int i = 0; i < manager->goals().num(); ++i) {
        if (manager->goals().get_by_index(i)->fetch_args()->has_bare_flag(kBettingGuy)) {
            get_log("goals: %s - a betting guy goal is registered, which THPS4's levels never do; not ported, ignored",
                    command);
            return false;
        }
    }
    return false;
}

} // namespace

MinigameObjective::MinigameObjective(script::Struct* params) : Objective(params)
{
    // (0x004F35D0: the cash it may pay - cash_limit, 0 without one)
    fetch_args()->fetch_int_value(kCashLimit, &cash_left_, 0);
}

MinigameObjective::~MinigameObjective() = default;

bool MinigameObjective::is_minigame(script::Struct* params) { return params != nullptr && params->has_bare_flag(kMinigame); }

bool MinigameObjective::timed() { return fetch_args()->has_entry_named(kTime); }

// 0x004F3730: its clock runs (tick_frame) and it can run out only with a time.
bool MinigameObjective::has_time_limit() { return timed(); }

// 0x004F36E0: a timed one starting stops the other timed minigames that run (0x004ED560); then the goal's start. A
// minigame without a time has no time limit (THPS4's start sets no clock for it): the no-time-limit state.
bool MinigameObjective::activate()
{
    if (!is_operative() && timed()) {
        GoalManager* manager = get_objective_board();
        for (int i = 0; i < manager->goals().num(); ++i) {
            Objective* other = manager->goals().get_by_index(i);
            if (other != this && other->is_operative() && is_minigame(other->fetch_args()) &&
                static_cast<MinigameObjective*>(other)->timed()) {
                other->disengage(false, true);
            }
        }
    }
    if (!Objective::activate()) {
        return false;
    }
    if (!timed()) {
        cur_phase() |= Objective::State::kNoTimeLimit;
    }
    return true;
}

// 0x004F3740: out of time - timed and no time left. At once (THPS4's other goals wait for the run's end).
bool MinigameObjective::wants_to_end() { return timed() && get_seconds_remaining() < 1; }

bool MinigameObjective::shows_clock() { return timed() && Objective::shows_clock(); }

bool MinigameObjective::may_try_again() { return false; }

bool MinigameObjective::counts_as_running_goal() { return false; }

// 0x004F3790: the record (when there is one) and the cash left, then the goal's state.
void MinigameObjective::restore_save_block(script::Struct* data)
{
    int record = kNoRecord;
    data->fetch_int_value(kMinigameRecord, &record, 0);
    if (record != kNoRecord) {
        check_record(record);
    }
    data->fetch_int_value(kCashLimit, &cash_left_, 0);
    Objective::restore_save_block(data);
}

// 0x004F37F0
void MinigameObjective::capture_save_block(script::Struct* data)
{
    int record = kNoRecord;
    fetch_args()->fetch_int_value(kMinigameRecord, &record, 0);
    data->put_int(checksums::Name{kMinigameRecord}, record);
    data->put_int(checksums::Name{kCashLimit}, cash_left_);
    Objective::capture_save_block(data);
}

// 0x004F3830
bool MinigameObjective::award_cash(int amount)
{
    if (cash_left_ < 1) {
        script::launch_script(panel_script("minigame_cash_depleted"), nullptr, nullptr, false, nullptr);
        return false;
    }
    const int paid = std::min(amount, cash_left_);
    if (!ported_career::add_cash(paid)) {
        return false;
    }
    cash_left_ -= paid;
    get_log("goals: minigame %08x paid $%d - $%d of its cash left", get_objective_key(), paid, cash_left_);
    const script::StructPtr params = script::make_struct();
    params->put_int(checksums::Name{kAmount}, paid);
    script::launch_script(panel_script("minigame_got_cash"), params.get(), nullptr, false, nullptr);
    return true;
}

// 0x004F3760
bool MinigameObjective::add_time(int seconds)
{
    if (!is_operative()) {
        return false;
    }
    add_milliseconds_remaining(seconds * kMillisecondsPerSecond);
    return true;
}

// 0x004E7530
bool MinigameObjective::check_record(int value)
{
    script::Struct* args = fetch_args();
    int record = 0;
    args->fetch_int_value(kMinigameRecord, &record, 0);
    args->put_int(checksums::Name{kLastAttempt}, value);
    if (record < value) {
        args->put_int(checksums::Name{kMinigameRecord}, value);
        return true;
    }
    return false;
}

// --- the commands (the career's names for THPS4's: thug2-thps4-level-converter thps4_minigames.ts) -----------------

// GoalManager_AwardMinigameCash name=<minigame> <amount> (0x004F2860): false unless the minigame paid.
bool cfunc_award_minigame_cash(script::Struct* params, script::Context /*context*/)
{
    MinigameObjective* minigame = named_minigame(params);
    int amount = 0;
    params->fetch_int_value(0U, &amount, 0);
    return minigame != nullptr && minigame->award_cash(amount);
}

// GoalManager_AddMinigameTime name=<minigame> <seconds> (0x004F1660)
bool cfunc_add_minigame_time(script::Struct* params, script::Context /*context*/)
{
    MinigameObjective* minigame = named_minigame(params);
    int seconds = 0;
    params->fetch_int_value(0U, &seconds, 0);
    if (minigame != nullptr) {
        minigame->add_time(seconds);
    }
    return true;
}

// GoalManager_CheckMinigameRecord name=<minigame> <value> (0x004EFD10): condition - a new record.
bool cfunc_check_minigame_record(script::Struct* params, script::Context /*context*/)
{
    MinigameObjective* minigame = named_minigame(params);
    int value = 0;
    params->fetch_int_value(0U, &value, 0);
    return minigame != nullptr && minigame->check_record(value);
}

// GoalManager_InitializeAllMinigames (0x004F0600): each minigame's init script, with its parameters.
bool cfunc_initialize_all_minigames(script::Struct* /*params*/, script::Context /*context*/)
{
    GoalManager* manager = get_objective_board();
    for (int i = 0; i < manager->goals().num(); ++i) {
        Objective* goal = manager->goals().get_by_index(i);
        uint32_t init = 0;
        if (MinigameObjective::is_minigame(goal->fetch_args()) && goal->fetch_args()->read_hash_value(kInit, &init, 0)) {
            script::launch_script(init, goal->fetch_args(), nullptr, false, nullptr);
        }
    }
    return true;
}

// GoalManager_DeactivateAllMinigames (0x004F0560): every running minigame stopped.
bool cfunc_deactivate_all_minigames(script::Struct* /*params*/, script::Context /*context*/)
{
    GoalManager* manager = get_objective_board();
    for (int i = 0; i < manager->goals().num(); ++i) {
        Objective* goal = manager->goals().get_by_index(i);
        if (MinigameObjective::is_minigame(goal->fetch_args()) && goal->is_operative()) {
            goal->disengage(false, true);
        }
    }
    return true;
}

// The betting guy's commands with no betting guy: what THPS4's do then - BetIsActive (0x004F1540), StartBetAttempt
// (0x004F0DE0) and EndBetAttempt (0x004F0F00) false; WinBet (0x004F1020), MoveBettingGuyNow (0x004F1340), BetOffered
// (0x004F1140), BetAccepted (0x004F1440) and BetRefused (0x004F1240) true, nothing done.
bool cfunc_bet_is_active(script::Struct* /*params*/, script::Context /*context*/)
{
    return betting_guy_present("BetIsActive");
}
bool cfunc_start_bet_attempt(script::Struct* /*params*/, script::Context /*context*/)
{
    return betting_guy_present("StartBetAttempt");
}
bool cfunc_end_bet_attempt(script::Struct* /*params*/, script::Context /*context*/)
{
    return betting_guy_present("EndBetAttempt");
}
bool cfunc_win_bet(script::Struct* /*params*/, script::Context /*context*/)
{
    betting_guy_present("WinBet");
    return true;
}
bool cfunc_move_betting_guy_now(script::Struct* /*params*/, script::Context /*context*/)
{
    betting_guy_present("MoveBettingGuyNow");
    return true;
}
bool cfunc_bet_offered(script::Struct* /*params*/, script::Context /*context*/)
{
    betting_guy_present("BetOffered");
    return true;
}
bool cfunc_bet_accepted(script::Struct* /*params*/, script::Context /*context*/)
{
    betting_guy_present("BetAccepted");
    return true;
}
bool cfunc_bet_refused(script::Struct* /*params*/, script::Context /*context*/)
{
    betting_guy_present("BetRefused");
    return true;
}

} // namespace goals
