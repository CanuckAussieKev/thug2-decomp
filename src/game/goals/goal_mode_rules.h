#pragma once

// NOT ORIGINAL - which goals the goal manager takes in the game mode (pure: src/tests/goal_mode_check.cpp). The
// original's rule (GoalManager::enrol_objective, 0x0055BA10): none in free skate outside a net game; in create-a-goal
// mode only the goals made there (edited_goal). Ours adds: free skate of a level's edited copy (the level editor's -
// game/skate/edited_copy_career.h) takes the editor's goals (edited_goal), as create-a-goal mode does; a level as
// shipped still takes none in free skate.
namespace goals {

struct GoalModeFacts {
    bool net_game = false;    // in a multiplayer game
    bool free_skate = false;  // the mode's is_freeskate
    bool create_goals = false; // the mode's is_creategoals
    bool edited_goal = false; // the goal's edited_goal flag (made in create-a-goal or the level editor)
    bool edited_copy = false; // the level is its edited copy now
};

constexpr bool mode_takes_goal(const GoalModeFacts& facts)
{
    if (!facts.net_game && facts.free_skate && !(facts.edited_goal && facts.edited_copy)) {
        return false;
    }
    return !(facts.create_goals && !facts.edited_goal);
}

} // namespace goals
