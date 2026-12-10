// NOT ORIGINAL - the level's goals as a goals screen shows them (ours): see goal_view.h.

#include "game/goals/goal_view.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "base/core/checksums.h"
#include "engine/script/param_struct.h"
#include "game/goals/goal_manager.h"
#include "game/goals/goal_names.h"
#include "game/goals/objective.h"
#include "game/skate/skate_module_calls.h" // IWYU pragma: keep - modules::Skate::sole()

namespace goals::view {
namespace {

constexpr uint32_t kTimedScoreRun = 0xD3C2899D;   // TimedScoreRun
constexpr uint32_t kViewGoalsText = 0x4BC5229D;   // view_goals_text
constexpr uint32_t kClassicGoalList = 0x6ADA9629; // classic_goal_list
constexpr uint32_t kGoalId = 0x7C1956AF;          // goalId
constexpr uint32_t kLevel = 0x651533EC;           // level
constexpr uint32_t kName = 0xA1DC81F9;            // name

GoalManager* manager()
{
    GoalManager* board = get_objective_board();
    return board;
}

std::string text_of(Objective* goal)
{
    script::Struct* args = goal->fetch_args();
    const char* text = nullptr;
    if (args && args->fetch_text(kViewGoalsText, &text, 0) && text) {
        return text;
    }
    return {};
}

bool timed_run(Objective* goal)
{
    script::Struct* args = goal->fetch_args();
    return args && args->has_bare_flag(kTimedScoreRun);
}

// Whether the timed run's list from the run's start says `id` was won then (false: not in it, or no list).
bool won_at_start(script::Array* start_list, uint32_t id)
{
    if (!start_list || start_list->kind_tag() != script::QbValueKind::kStruct) {
        return false;
    }
    for (uint32_t i = 0; i < start_list->extent(); ++i) {
        script::Struct* entry = start_list->struct_at(i);
        uint32_t entry_id = 0;
        int won = 0;
        if (entry && entry->read_hash_value(kGoalId, &entry_id, 0) && entry_id == id) {
            entry->fetch_int_value(goal_names::kAlreadyWon, &won, 0);
            return won != 0;
        }
    }
    return false;
}

} // namespace

const char* state_name(GoalState state)
{
    switch (state) {
    case GoalState::kOpen:
        return "open";
    case GoalState::kWon:
        return "won";
    case GoalState::kWonThisRun:
        return "won this run";
    case GoalState::kLocked:
        return "locked";
    case GoalState::kUnseen:
        return "unseen";
    }
    return "";
}

std::vector<GoalLine> read_run_goals()
{
    std::vector<GoalLine> lines;
    GoalManager* board = manager();
    if (!board) {
        return lines;
    }
    // (the timed run's list kept at the run's start - classic_mode_setup_ghost_score_run's GoalManager_EditGoal)
    script::Array* start_list = nullptr;
    bool have_start = false;
    for (int i = 0; i < board->goals().num(); ++i) {
        Objective* goal = board->goals().get_by_index(i);
        if (goal && timed_run(goal)) {
            script::Struct* args = goal->fetch_args();
            have_start = args && args->fetch_list(kClassicGoalList, &start_list, 0);
            break;
        }
    }
    for (int i = 0; i < board->goals().num(); ++i) {
        Objective* goal = board->goals().get_by_index(i);
        if (!goal || timed_run(goal)) {
            continue;
        }
        GoalLine line;
        line.id = goal->get_objective_key();
        line.text = text_of(goal);
        line.reward = goal->get_reward_points();
        if (goal->has_won()) {
            line.state = !have_start || won_at_start(start_list, line.id) ? GoalState::kWon : GoalState::kWonThisRun;
        }
        lines.push_back(std::move(line));
    }
    return lines;
}

std::optional<GoalLine> read_goal(uint32_t id)
{
    GoalManager* board = manager();
    Objective* goal = board && id != 0U ? board->goals().get_pull(id) : nullptr;
    if (!goal) {
        return std::nullopt;
    }
    GoalLine line;
    line.id = id;
    line.text = text_of(goal);
    line.reward = goal->get_reward_points();
    if (goal->has_won()) {
        line.state = GoalState::kWon;
    } else if (goal->is_latched()) {
        line.state = GoalState::kLocked;
    } else if (goal->has_seen()) {
        line.state = GoalState::kOpen;
    } else {
        line.state = GoalState::kUnseen;
    }
    return line;
}

std::string level_name()
{
    modules::Skate* skate = modules::Skate::sole();
    script::Struct* level = skate ? script::read_sub_struct(skate->level_params()) : nullptr;
    const char* prefix = nullptr;
    if (!level || !level->fetch_text(kLevel, &prefix, 0) || !prefix) {
        return {};
    }
    const std::string info_name = std::string("Level_") + prefix;
    script::Struct* info = script::read_sub_struct(checksums::hash_from_text(info_name.c_str()));
    const char* name = nullptr;
    if (!info || !info->fetch_text(kName, &name, 0) || !name) {
        return {};
    }
    return name;
}

} // namespace goals::view
