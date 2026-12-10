#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// NOT ORIGINAL - the level's goals as a goals screen shows them (ours): each goal's words and state read from the goal
// manager, for the new front end's goals screen (src/frontend) - classic mode's end-of-run list and VIEW GOALS
// (classic_mode_view_goals: every goal but the timed run, those won before this run dimmed, those won in it marked), and
// the story's VIEW GOALS list (view_goals_menu: its items are the goals' ids). Read only; nothing here changes a goal.
namespace goals::view {

enum class GoalState : uint8_t {
    kOpen,       // not won yet
    kWon,        // won (before this run, where the screen tells the run apart)
    kWonThisRun, // won in this run (classic: not won when the run began)
    kLocked,     // not playable yet (GoalManager_GoalIsLocked)
    kUnseen,     // not found in the level yet (the story's "??????????")
};
const char* state_name(GoalState state); // ("open", "won", "won this run", "locked", "unseen" - the log's)

struct GoalLine {
    uint32_t id = 0;
    std::string text;   // its view_goals_text (the game's escapes left in)
    GoalState state = GoalState::kOpen;
    int reward = 0;     // its reward_points (0: none)
};

// The run's goals, as classic_mode_view_goals lists them: the goal manager's goals in its order, without the timed run
// (TimedScoreRun); won this run against the list the timed run kept when the run began (its classic_goal_list - what
// classic_mode_get_previous_goal_data reads). Empty without a goal manager or goals.
std::vector<GoalLine> read_run_goals();

// One goal by its id (the story list's items): its state as view_goals_menu_add_item tells it (won, locked, seen, else
// unseen), its words and reward. None if the goal manager has no such goal.
std::optional<GoalLine> read_goal(uint32_t id);

// The level's name as the goals screens title it (GetCurrentLevelName: its Level_<level> structure's name; "" none).
std::string level_name();

} // namespace goals::view
