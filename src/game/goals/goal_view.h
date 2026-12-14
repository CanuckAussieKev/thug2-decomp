#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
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
    int reward = 0;     // its reward_points (0: none - also for a goal whose rewards were given)
    // (round CAREERRESET) not beaten now, but won before in the ported career and rewarded (its level's goals reset:
    // ported_career::reward_given) - its screen marks it, and its reward isn't shown: it won't be given again
    bool won_before = false;
    // (round CAREERUI) its record as THPS4's VIEW GOALS column showed it - a won goal's (objective_record_text), else
    // "N/A"; "" a goal won without a record
    std::string record;
};

// The run's goals, as classic_mode_view_goals lists them: the goal manager's goals in its order, without the timed run
// (TimedScoreRun); won this run against the list the timed run kept when the run began (its classic_goal_list - what
// classic_mode_get_previous_goal_data reads). Empty without a goal manager or goals.
std::vector<GoalLine> read_run_goals();

// NOT ORIGINAL (round C4GOALS2) - whether a goal is under way now (the pause menu says RETRY GOAL then, RETRY LAST GOAL
// after it).
bool goal_is_active();

// One goal by its id (the story list's items): its state as view_goals_menu_add_item tells it (won, locked, seen, else
// unseen), its words and reward. None if the goal manager has no such goal.
std::optional<GoalLine> read_goal(uint32_t id);

// Every goal's run state in one line each, for tools (the automation channel's status): "<name> competition active
// paused won 0:45 clock" - its name (or 0x<id>) and only the words that hold: competition (a competition goal),
// active, paused (frozen), won, the time left when it has a time limit, clock when it is the one the HUD's timer shows.
// Empty without a goal manager.
std::vector<std::string> read_goal_states();

// NOT ORIGINAL (round C3COMP) - the competition under way (a competition goal active), as its screens show it: the
// run under way or judged last (1-3), the last run's five judges' scores and whether each counts (the three highest),
// its points (their average), the standings as sorted now (name, the best two runs so far, the player's), the
// player's place after the last run judged. Nothing without one.
struct CompetitionStanding {
    std::string name;
    int points = 0;
    bool player = false;
};
struct CompetitionState {
    int run = 0;
    std::vector<std::pair<int, bool>> judges;
    int points = 0;
    std::vector<CompetitionStanding> standings;
    int place = 0;
};
std::optional<CompetitionState> read_competition();

// The level's name as the goals screens title it (GetCurrentLevelName: its Level_<level> structure's name; "" none).
std::string level_name();

} // namespace goals::view
