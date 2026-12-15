#pragma once

#include <cstdint>
#include <map>
#include <span>

// NOT ORIGINAL - a ported career's reward record (round CAREERRESET): which of its goals have paid out their rewards,
// kept apart from whether they are beaten now. A goal's state can go back to unbeaten (Reset Level Goals - the level's
// goals played again); its rewards - stat points, career points, cash, trick slots, the levels it opens - are given
// once per career, on the first win. A replayed goal is won as any goal is (its success script, its cutscene, its
// words) without its rewards. Competitions keep their best medal here too: a medal won is never lost, a better one on
// a replay is recorded (no reward: a competition's reward in a ported career is the same for every medal).
// Pure (no game): ported_career.cpp keeps it in the career's file; thug2_career_rewards_check tests it.
namespace career_rewards {

// A competition's place as a medal: 1 gold, 2 silver, 3 bronze; 0 none (not a competition, or no medal).
constexpr int kNoMedal = 0;
[[nodiscard]] constexpr bool is_medal(int place) { return place >= 1 && place <= 3; }

// What one win did to the record.
struct WinOutcome {
    bool rewarded = false;     // the goal's first win in the career: its rewards are given (and recorded)
    bool better_medal = false; // a competition's medal better than the one kept (recorded)
    int medal_before = kNoMedal;
};

// A goal as an older career file kept it (before the record): beaten, and a competition's best medal.
struct SavedGoal {
    uint32_t id = 0;
    bool beaten = false;
    int medal = kNoMedal;
};

class Record {
public:
    // The goal's rewards were given in this career.
    [[nodiscard]] bool given(uint32_t goal) const { return goals_.contains(goal); }
    // A competition's best medal kept (kNoMedal: none, or not a competition).
    [[nodiscard]] int medal(uint32_t goal) const;
    // A goal won (`place`: a competition's place, else kNoMedal): rewarded when it is its first win; a better medal kept.
    WinOutcome win(uint32_t goal, int place);
    // The goal recorded as rewarded with `medal` (a file read): a better medal of the two kept.
    void put(uint32_t goal, int medal);
    void clear() { goals_.clear(); }
    // (round CAREERSHOP4) The goal as never won in the career: its game's own unset of it (THPS3's UnSetGoal) - the
    // goal's rewards given again on its next win, as its game gave them. Whether it was in the record.
    bool forget(uint32_t goal) { return goals_.erase(goal) != 0U; }
    [[nodiscard]] const std::map<uint32_t, int>& goals() const { return goals_; }

private:
    std::map<uint32_t, int> goals_; // goal id -> its best medal (kNoMedal for a goal that isn't a competition)
};

// The record an older career file implies: every goal beaten in it counts as rewarded (it was rewarded when it was
// won), with its medal.
[[nodiscard]] Record from_saved_goals(std::span<const SavedGoal> goals);

// A goal counts as won in the career's progress (GAME PROGRESS, the level list, the levels' unlock rules) when it is
// beaten now or was rewarded before - progress never goes back when a level's goals are reset.
[[nodiscard]] inline bool ever_won(const Record& record, uint32_t goal, bool beaten_now)
{
    return beaten_now || record.given(goal);
}

} // namespace career_rewards
