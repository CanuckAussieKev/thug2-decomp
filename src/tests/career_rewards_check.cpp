// NOT ORIGINAL - thug2_career_rewards_check.exe: a ported career's reward record (game/skate/career_rewards.h) checked
// without the game - a goal rewarded on its first win only, won again after its level's goals are reset without its
// rewards; a competition's medal kept, a better one recorded (no reward), a worse one ignored; an older career file's
// beaten goals counted as rewarded; progress (ever won) never going back. Exit code 0 when everything holds.

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

#include "game/skate/career_rewards.h"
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

constexpr uint32_t kGoal = 0x1234ABCDU;
constexpr uint32_t kOther = 0x0BADF00DU;
constexpr uint32_t kComp = 0xC0FFEE01U;

// A goal won, reset (its state unbeaten - the record isn't touched), won again: the rewards once.
void first_win_only()
{
    career_rewards::Record record;
    expect(!record.given(kGoal), "a new career: nothing rewarded");
    const career_rewards::WinOutcome first = record.win(kGoal, career_rewards::kNoMedal);
    expect(first.rewarded, "the first win is rewarded");
    expect(!first.better_medal, "a goal that isn't a competition has no medal");
    expect(record.given(kGoal), "the first win recorded");
    expect(!record.given(kOther), "another goal not recorded");
    // (Reset Level Goals: the goal unbeaten now - the record stays)
    const career_rewards::WinOutcome again = record.win(kGoal, career_rewards::kNoMedal);
    expect(!again.rewarded, "won again after a reset: no reward");
    const career_rewards::WinOutcome third = record.win(kGoal, career_rewards::kNoMedal);
    expect(!third.rewarded, "won a third time: no reward");
    expect(record.goals().size() == 1, "one goal in the record");
    // Counting rewards over many replays: exactly one.
    career_rewards::Record many;
    int rewards = 0;
    for (int i = 0; i < 10; ++i) {
        rewards += many.win(kOther, career_rewards::kNoMedal).rewarded ? 1 : 0;
    }
    expect(rewards == 1, "ten wins of a goal (nine after resets): one reward");
}

// Competitions: the first medal rewarded and kept; a better one on a replay recorded, no reward; a worse one ignored.
void medals()
{
    career_rewards::Record record;
    const career_rewards::WinOutcome bronze = record.win(kComp, 3);
    expect(bronze.rewarded && bronze.better_medal, "the first medal (bronze) rewarded and recorded");
    expect(record.medal(kComp) == 3, "bronze kept");
    const career_rewards::WinOutcome silver = record.win(kComp, 2);
    expect(!silver.rewarded, "silver on a replay: no reward");
    expect(silver.better_medal && silver.medal_before == 3, "silver better than bronze");
    expect(record.medal(kComp) == 2, "silver kept");
    const career_rewards::WinOutcome bronze_again = record.win(kComp, 3);
    expect(!bronze_again.rewarded && !bronze_again.better_medal, "bronze after silver: nothing");
    expect(record.medal(kComp) == 2, "silver still kept");
    const career_rewards::WinOutcome none = record.win(kComp, career_rewards::kNoMedal);
    expect(!none.rewarded && !none.better_medal && record.medal(kComp) == 2, "no medal: the medal kept");
    const career_rewards::WinOutcome gold = record.win(kComp, 1);
    expect(!gold.rewarded && gold.better_medal && record.medal(kComp) == 1, "gold on a replay: kept, no reward");
    expect(record.medal(kGoal) == career_rewards::kNoMedal, "a goal not won: no medal");
    // put (a file read): the better medal of two.
    record.put(kComp, 3);
    expect(record.medal(kComp) == 1, "put: a worse medal doesn't replace gold");
    record.put(kOther, 2);
    expect(record.given(kOther) && record.medal(kOther) == 2, "put: recorded with its medal");
    record.put(kOther, 7);
    expect(record.medal(kOther) == 2, "put: a place that isn't a medal changes nothing");
    record.clear();
    expect(record.goals().empty(), "clear: a new career");
}

// An older file (no record): its beaten goals count as rewarded, with their medals; the others don't.
void old_files()
{
    const std::array<career_rewards::SavedGoal, 4> saved = {{
        {.id = kGoal, .beaten = true, .medal = career_rewards::kNoMedal},
        {.id = kOther, .beaten = false, .medal = career_rewards::kNoMedal},
        {.id = kComp, .beaten = true, .medal = 2},
        {.id = 0U, .beaten = true, .medal = career_rewards::kNoMedal},
    }};
    career_rewards::Record record = career_rewards::from_saved_goals(saved);
    expect(record.given(kGoal), "an old file's beaten goal: rewarded");
    expect(!record.given(kOther), "an old file's unbeaten goal: not rewarded");
    expect(record.given(kComp) && record.medal(kComp) == 2, "an old file's competition: rewarded, its silver kept");
    expect(record.goals().size() == 2, "no goal id 0 in the record");
    expect(!record.win(kGoal, career_rewards::kNoMedal).rewarded, "an old file's beaten goal won again: no reward");
    expect(record.win(kOther, career_rewards::kNoMedal).rewarded, "an old file's unbeaten goal won: rewarded");
}

// Progress: ever won = beaten now or rewarded before.
void progress()
{
    career_rewards::Record record;
    expect(!career_rewards::ever_won(record, kGoal, false), "not won, not rewarded: not counted");
    expect(career_rewards::ever_won(record, kGoal, true), "beaten now: counted");
    record.win(kGoal, career_rewards::kNoMedal);
    expect(career_rewards::ever_won(record, kGoal, false), "reset (unbeaten now) but rewarded: still counted");
    // (round CAREERSHOP4) its game's own unset (THPS3's UnSetGoal): never won - not counted, rewarded on its next win
    expect(record.forget(kGoal), "unset: it was in the record");
    expect(!career_rewards::ever_won(record, kGoal, false), "unset by its game: not counted");
    expect(!record.forget(kGoal), "unset again: nothing to forget");
    expect(record.win(kGoal, career_rewards::kNoMedal).rewarded, "unset, won again: rewarded again");
}

} // namespace

int main()
{
    tests::no_error_dialogs();
    first_win_only();
    medals();
    old_files();
    progress();
    std::printf("career rewards: %d checks, %d failed\n", g_checked, g_failures);
    return g_failures == 0 ? 0 : 1;
}
