// NOT ORIGINAL - thug2_goal_mode_check.exe: which goals the goal manager takes in each game mode
// (game/goals/goal_mode_rules.h) - none in free skate of a level as shipped, the level editor's goals in free skate of
// its edited copy, every goal in a net game and in career, only edited goals in create-a-goal mode. Exit code 0 when
// everything holds.

#include <cstdio>
#include <string>

#include "game/goals/goal_mode_rules.h"
#include "tests/no_error_dialogs.h"

namespace {

int g_failures = 0;
int g_checked = 0;

void expect(bool ok, const std::string& what)
{
    ++g_checked;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

void check_free_skate()
{
    using goals::mode_takes_goal;
    // (a level as shipped: free skate takes no goal - the level's own, or an edited one)
    expect(!mode_takes_goal({.free_skate = true}), "free skate: a level's goal refused");
    expect(!mode_takes_goal({.free_skate = true, .edited_goal = true}), "free skate, as shipped: an edited goal refused");
    // (the edited copy: the editor's goals taken, the level's own still not)
    expect(mode_takes_goal({.free_skate = true, .edited_goal = true, .edited_copy = true}),
           "free skate of the edited copy: an edited goal taken");
    expect(!mode_takes_goal({.free_skate = true, .edited_copy = true}),
           "free skate of the edited copy: a level's goal refused");
    // (a net game's free skate: every goal, as the original)
    expect(mode_takes_goal({.net_game = true, .free_skate = true}), "net free skate: a goal taken");
}

void check_other_modes()
{
    using goals::mode_takes_goal;
    expect(mode_takes_goal({}), "career / single session: a level's goal taken");
    expect(mode_takes_goal({.edited_copy = true}), "single session of the edited copy: a level's goal taken");
    expect(!mode_takes_goal({.create_goals = true}), "create-a-goal: a level's goal refused");
    expect(mode_takes_goal({.create_goals = true, .edited_goal = true}), "create-a-goal: an edited goal taken");
}

} // namespace

int main()
{
    tests::no_error_dialogs();
    check_free_skate();
    check_other_modes();
    std::printf("goal_mode_check: %d checked, %d failed\n", g_checked, g_failures);
    return g_failures == 0 ? 0 : 1;
}
