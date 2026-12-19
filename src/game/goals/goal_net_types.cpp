// The horse, network and race goals, 0x005608C0-0x0056123F (see goal_net_types.h).

#include "game/goals/goal_net_types.h"
#include "game/skate/ported_career.h"

#include <cstddef>
#include <cstdint>
#include <array>

#include "base/core/enum_ops.h"
#include "base/core/checksums.h"
#include "base/core/dbg.h"
#include "game/goals/goal_manager.h"
#include "game/goals/goal_names.h"
#include "game/online/gamenet_manager.h"
#include "game/online/hub_roster.h"
#include "engine/objects/entity.h"
#include "engine/script/cscript.h"
#include "engine/script/param_struct.h"
#include "game/goals/objective.h"
#include "game/skate/game_mode.h"
#include "game/skate/skate_module_calls.h"
#include "game/skate/victory_conditions.h"
#include "game/rider/end_run.h"
#include "game/rider/rider.h"
#include "game/online/player_info.h"
#include "game/skate/point_tally.h"
#include "base/core/down_cast.h"
#include "base/core/format.h"
#include "game/online/net_game_state.h"
#include "platform/run_log.h"

namespace goals {

namespace {
constexpr size_t kScriptNameSize = 0x100;

using namespace goal_names;

constexpr uint32_t kHorseRunDone = 0xA32FAF13;           // (name unknown: the horse goal's run over)
constexpr uint32_t kLetterSpots = 0x92C6E839;            // (name unknown: the horse spots)
constexpr uint32_t kElimiskateInterval = 0xF92E5D89;     // elimiskate_interval
constexpr uint32_t kScavengerInterval = 0x8A6B04AD;      // scavenger_interval
constexpr uint32_t kNetElimiskate = 0x10F84276;          // netelimiskate
constexpr uint32_t kNetScavengerHunt = 0xFC13B531;       // netscavengerhunt
constexpr uint32_t kScavengerHunt = 0x846504FC;          // scavengerhunt
constexpr uint32_t kScavengerCollectPeriod = 0xD4F04E7F; // scavenger_collect_period
constexpr uint32_t kGameContinues = 0xA4BA22BA;          // game_continues_after_expiration
constexpr uint32_t kRaceTotalLaps = 0x1DAAE95B;          // race_total_laps
constexpr uint32_t kRaceAddTime = 0xA4038EC9;            // (name unknown: a race whose waypoints add time)
constexpr uint32_t kRaceWaypoints = 0xA77B1F07;          // race_waypoints
constexpr uint32_t kStartLap = 0x61FB20D5;               // start_lap
constexpr uint32_t kLastWaypoint = 0x3442E2E0;           // last_waypoint
constexpr uint32_t kFirstWaypoint = 0xF83B9525;          // first_waypoint
constexpr uint32_t kScr = 0xA6D2D890;                    // scr
constexpr uint32_t kCheckpointMessage = 0x1E1B568A;      // goal_race_checkpoint_message
constexpr uint32_t kAddedTime = 0xC906B763;              // added_time
constexpr uint32_t kGoalName = 0xBFECC45B;               // goal_name
constexpr uint32_t kRaceNextWaypoint = 0xD3741449;       // goal_race_next_waypoint

uint32_t active_ruleset_label() { return game_mode()->get_name_key(); }
// Whether every goal is completed (a goal attack's victory condition; the original calls the condition's check with
// whatever ECX holds - it doesn't use its object).
bool goals_completed() { return CompleteGoalsVictoryCondition::all_goals_complete(); }

using PlayerSearch = online::PlayerSearch;

} // namespace

// --- LetterGameObjective -----------------------------------------------------------------------------------------------------

// 0x005608C0
LetterGameObjective::LetterGameObjective(script::Struct* params) : Objective(params) {}

// 0x005608E0
LetterGameObjective::~LetterGameObjective() = default;

// 0x00560930
bool LetterGameObjective::wants_to_end()
{
    int done = 0;
    args()->fetch_int_value(kHorseRunDone, &done, 1);
    return done == 1 ? false : Objective::wants_to_end();
}

// 0x005608F0
bool LetterGameObjective::has_run_out()
{
    int done = 0;
    args()->fetch_int_value(kHorseRunDone, &done, 1);
    return done == 1 ? false : Objective::has_run_out();
}

// 0x00560970
void LetterGameObjective::expire() { Objective::expire(); }

// 0x005609B0
void LetterGameObjective::land()
{
    script::Array* spots = nullptr;
    args()->fetch_list(kLetterSpots, &spots, 1);
    const int count = static_cast<int>(spots->extent());
    int index = 0;
    int score = 0; // (both set before they're read)
    uint32_t flag = 0;
    for (; index < count; ++index) {
        auto* spot = spots->struct_at(static_cast<uint32_t>(index));
        spot->read_hash_value(kFlag, &flag, 1);
        int set = 0;
        goal_flags()->fetch_int_value(flag, &set, 1);
        if (set != 0) {
            continue;
        }
        if (!spot->fetch_int_value(kScore, &score, 0)) {
            args()->fetch_int_value(kScore, &score, 1);
        }
        break;
    }
    if (index == count) {
        return;
    }
    const int landed = static_cast<modules::PointTally*>(
                           core::down_cast<objects::Rider>(skate_calls::get_home_rider())->get_points_total())
                           ->pot_score();
    if (landed > 0) {
        const uint32_t id = get_objective_key();
        GoalManager* manager = get_objective_board();
        if (landed > score) {
            manager->raise_bit(id, checksums::Name{flag}, 1, checksums::Name{0});
            manager->step_to_next_waypoint(id);
        } else {
            manager->fail_objective(id);
        }
    }
    args()->put_int(checksums::Name{kHorseRunDone}, 0);
}

// --- OnlineObjective -------------------------------------------------------------------------------------------------------

// 0x00560AC0
OnlineObjective::OnlineObjective(script::Struct* params) : Objective(params) { set_run_ending(1); }

// 0x00560AF0
OnlineObjective::~OnlineObjective() = default;

// 0x00560B00
bool OnlineObjective::shows_clock() { return !(core::any(cur_phase() & Objective::State::kNoTimeLimit)); }

// 0x00560B10
bool OnlineObjective::timer_beeps()
{
    return get_objective_key() != kElimiskateInterval && get_objective_key() != kScavengerInterval;
}

// 0x00560BC0
bool OnlineObjective::activate()
{
    online::online_hub()->reset_match_ended();
    return Objective::activate();
}

// 0x00560BE0
bool OnlineObjective::disengage(bool force, bool reset_tree)
{
    if (!force && active_ruleset_label() == kNetGoalAttack) {
        return false;
    }
    return Objective::disengage(force, reset_tree);
}

// 0x00560B70
bool OnlineObjective::tick_frame()
{
    if (!is_prepared_) {
        prepare_all();
        is_prepared_ = true;
    }
    if (active_ruleset_label() == kNetGoalAttack && goals_completed() && is_operative()) {
        expire();
        return true;
    }
    return Objective::tick_frame();
}

// 0x00560C20
bool OnlineObjective::wants_to_end()
{
    bool timed = false;
    bool scavenger = false;
    if (active_ruleset_label() == kNetElimiskate) {
        timed = true;
    }
    if (active_ruleset_label() == kNetScavengerHunt || active_ruleset_label() == kScavengerHunt) {
        scavenger = true;
        if (get_objective_key() != kScavengerCollectPeriod) {
            timed = true;
        }
    }
    if (active_ruleset_label() == kNetGoalAttack) {
        return goals_completed() && all_skaters_run_done();
    }
    if (timed) {
        return seconds_remaining() <= 0;
    }
    online::Hub* net = online::online_hub();
    PlayerSearch search;
    if (net->roster().count_players() == 0) {
        return true;
    }
    if (core::any(cur_phase() & Objective::State::kNoTimeLimit)) {
        return false;
    }
    if (!net->final_scores_received() && net->in_net_game() && !scavenger) {
        return false;
    }
    if (run_ending() == 2) {
        return seconds_remaining() <= 0;
    }
    if (all_skaters_run_done() && seconds_remaining() <= 0) {
        return true;
    }
    for (void* player = net->roster().begin_player_walk(&search, false); player;
         player = net->roster().step_player_walk(&search, false)) {
        objects::Rider* skater = static_cast<online::PlayerRecord*>(player)->rider();
        auto* end_run = core::down_cast<objects::RiderSessionEnd>(skater->fetch_module(kSkaterEndRun));
        if (!end_run->run_done() && !skater->is_halted() && run_ending() != 2 && seconds_remaining() <= 0) {
            flag_bits() |= Objective::Flags::kEndOfRunStarted;
            end_run->end_run(false);
        }
    }
    return net->has_match_ended();
}

// 0x00560E20
void OnlineObjective::expire()
{
    online::Hub* net = online::online_hub();
    if (!args()->has_bare_flag(kGameContinues)) {
        net->mark_match_ended();
    }
    set_seconds_remaining(0);
    Objective::expire();
}

// --- RaceObjective ------------------------------------------------------------------------------------------------------

// 0x00560E60
RaceObjective::RaceObjective(script::Struct* params)
    : Objective(params), add_time_(params->has_entry_named(kRaceAddTime))
{
    params->fetch_int_value(kRaceTotalLaps, &laps_, 0);
}

// 0x00560EE0
RaceObjective::~RaceObjective() = default;

// 0x00560EF0
bool RaceObjective::activate()
{
    lap_ = 1;
    return Objective::activate();
}

// 0x00560F00
bool RaceObjective::has_run_out() { return !core::any(cur_phase() & Objective::State::kNoTimeLimit) && seconds_remaining() <= 0; }

// 0x00560F20
bool RaceObjective::wants_to_end()
{
    if (core::any(cur_phase() & Objective::State::kNoTimeLimit) || seconds_remaining() > 0) {
        return false;
    }
    Objective::wants_to_end();
    return true;
}

// 0x00560F40
void RaceObjective::expire()
{
    invoke_hook_script(kExpireScript);
    disengage(false, true);
}

// 0x00560F90
bool RaceObjective::advance_race_gate(uint32_t id)
{
    if (wants_to_end()) {
        debug::printf("expired!\n"); // "expired!\n"
        return false;
    }
    if (ported_career::active_career() != 0U) {
        return advance_career_race_gate(id);
    }
    script::Array* waypoints = nullptr;
    args()->fetch_list(kRaceWaypoints, &waypoints, 1);
    for (uint32_t i = 0; i < waypoints->extent(); ++i) {
        auto* waypoint = waypoints->struct_at(i);
        uint32_t flag = 0;
        waypoint->read_hash_value(kFlag, &flag, 1);
        if (bit_matches(checksums::Name{flag}, 1, checksums::Name{0})) {
            if (i != waypoints->extent() - 1) {
                continue;
            }
            if (lap_++ >= laps_) {
                return true;
            }
            zero_objective_bits();
            return advance_race_gate(id);
        }
        script::StructPtr params = script::make_struct();
        params->put_name_key(checksums::Name{kGoalIdChecksum}, id);
        if (i == 0 && laps_ > 1) {
            params->put_int(checksums::Name{kStartLap}, lap_);
        }
        if (i == waypoints->extent() - 1 && lap_ == laps_) {
            params->put_name_key(checksums::Name{kLastWaypoint}, 1);
        }
        if (args()->has_bare_flag(kQuickStart)) {
            params->put_name_key(checksums::Name{0U}, kQuickStart);
        } else {
            params->remove_flag(kQuickStart);
        }
        if (lap_ == 1 && i == 0) {
            params->put_int(checksums::Name{kFirstWaypoint}, 1);
        } else {
            params->put_name_key(checksums::Name{kScr}, kCheckpointMessage);
            if (!core::any(cur_phase() & Objective::State::kNoTimeLimit) && add_time_) {
                int time = 0;
                waypoint->fetch_int_value(kTime, &time, 0);
                advance_clock(time);
                params->put_int(checksums::Name{kAddedTime}, time);
            }
        }
        params->append_structure_if_any(waypoint);
        const char* goal_name = nullptr;
        args()->fetch_text(kGoalName, &goal_name, 1);
        std::array<char, kScriptNameSize> script_name{};
        text::format_to(script_name, "%s_next_waypoint_script_id",
                        goal_name); // "%s_next_waypoint_script_id"
        script::spawn_script(ported_career::hook_script("goal_race_next_waypoint", kRaceNextWaypoint), params.get(), {.id = checksums::hash_from_text(script_name.data())});
        params.reset();
        return true;
    }
    return true;
}

// NOT ORIGINAL (round RACETIME): the source games' race step (THPS4.exe 0x004F4020, THUG1.exe 0x004F4410 - the same
// function in both, THUG1's with the quick_start and no-time-limit tests). The first waypoint not passed is started
// with goal_id (first_waypoint while no flag is set) and its own parameters; the clock is that waypoint's time - set
// to it while no flag is set (the goal's `time` dropped), added to it after (+20 ms each, Objective::advance_clock -
// THPS4's 0x004E6210, THUG1's 0x004E7470) - unless the goal has no time limit. No laps, no checkpoint message, no
// added_time / last_waypoint / start_lap: all waypoints passed, it is done.
bool RaceObjective::advance_career_race_gate(uint32_t id)
{
    script::Array* waypoints = nullptr;
    args()->fetch_list(kRaceWaypoints, &waypoints, 1);
    for (uint32_t i = 0; i < waypoints->extent(); ++i) {
        auto* waypoint = waypoints->struct_at(i);
        uint32_t flag = 0;
        waypoint->read_hash_value(kFlag, &flag, 1);
        if (bit_matches(checksums::Name{flag}, 1, checksums::Name{0})) {
            continue;
        }
        script::StructPtr params = script::make_struct();
        const bool first = num_flags_set() == 0;
        if (first) {
            set_seconds_remaining(0);
            params->put_int(checksums::Name{kFirstWaypoint}, 1);
        }
        params->put_name_key(checksums::Name{kGoalIdChecksum}, id);
        if (args()->has_bare_flag(kQuickStart)) {
            params->put_name_key(checksums::Name{0U}, kQuickStart);
        }
        params->append_structure_if_any(waypoint);
        script::spawn_script(ported_career::hook_script("goal_race_next_waypoint", kRaceNextWaypoint), params.get());
        int time = 0;
        waypoint->fetch_int_value(kTime, &time, 0);
        if (!core::any(cur_phase() & Objective::State::kNoTimeLimit)) {
            advance_clock(time);
        }
        get_log("goals: race %08x - waypoint %u of %u, %d s %s: %d ms on the clock", id, i + 1, waypoints->extent(), time,
                first ? "to start" : "added", seconds_remaining());
        return true;
    }
    return true;
}

} // namespace goals
