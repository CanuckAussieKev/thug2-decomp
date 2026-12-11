// NOT ORIGINAL - a ported career's reward record (game/skate/career_rewards.h).

#include "game/skate/career_rewards.h"

#include <cstdint>
#include <span>

namespace career_rewards {

namespace {

// `place` is a better medal than `kept` (gold 1 beats silver 2 beats bronze 3 beats none).
bool better(int place, int kept) { return is_medal(place) && (!is_medal(kept) || place < kept); }

} // namespace

int Record::medal(uint32_t goal) const
{
    const auto at = goals_.find(goal);
    return at == goals_.end() ? kNoMedal : at->second;
}

WinOutcome Record::win(uint32_t goal, int place)
{
    WinOutcome outcome;
    const auto at = goals_.find(goal);
    if (at == goals_.end()) {
        outcome.rewarded = true;
        outcome.better_medal = is_medal(place);
        goals_.emplace(goal, is_medal(place) ? place : kNoMedal);
        return outcome;
    }
    outcome.medal_before = at->second;
    if (better(place, at->second)) {
        outcome.better_medal = true;
        at->second = place;
    }
    return outcome;
}

void Record::put(uint32_t goal, int medal)
{
    const auto at = goals_.find(goal);
    if (at == goals_.end()) {
        goals_.emplace(goal, is_medal(medal) ? medal : kNoMedal);
    } else if (better(medal, at->second)) {
        at->second = medal;
    }
}

Record from_saved_goals(std::span<const SavedGoal> goals)
{
    Record record;
    for (const SavedGoal& goal : goals) {
        if (goal.beaten && goal.id != 0U) {
            record.put(goal.id, goal.medal);
        }
    }
    return record;
}

} // namespace career_rewards
