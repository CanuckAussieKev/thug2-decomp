#pragma once

// NOT ORIGINAL (round T4MINI) - THPS4's minigames, for its ported career (game/skate/ported_career.h): a goal whose
// parameters carry the bare flag `minigame` (THPS4's goal_utilities.qb AddMinigame_* wrappers, their minigame_*.qb
// GenericParams). THUG2's own goals never carry it. THPS4's engine made such a goal its minigame class (Skate4.exe's
// AddGoal 0x004EA4E0 - the `minigame` test -, constructor 0x004F35D0, vtable 0x0058B2F0) and its goal manager treated
// it apart; this is that behaviour on THUG2's goal (Objective), each piece with the THPS4 function it follows:
//   - no time limit unless it has a `time` (0x004F3730: GotParam time; THPS4's Activate 0x004E6230 starts no timer for
//     a minigame without one) - its clock shown only then; out of time it expires at once (0x004F3740), not at the
//     end of the run;
//   - starting a timed one stops the other timed minigames that run (0x004F36E0 -> 0x004ED560);
//   - not a running goal to the goal manager: GoalManager_HasActiveGoals leaves it out unless count_all (0x004EEAE0
//     counts vtable slot +0x0C, which the minigame's 0x004E2600 answers false), and so does the career's goal offer
//     hold (ported_career::goal_offer_held);
//   - never retried (its slot +0x4C, 0x00535F00: false), never won by the engine (nothing calls its Win; the "every
//     goal" cheat 0x004EDFC0 skips it), so no goal point and not in the career's goal count;
//   - its cash: what its scripts pay (GoalManager_AwardMinigameCash, 0x004F3830) comes out of its cash_limit, which
//     runs out ("You've collected all the cash for this minigame"); its record (minigame_record, GoalManager_
//     CheckMinigameRecord 0x004EFD10 / 0x004E7530); both saved with the goal (0x004F37F0 / 0x004F3790).

#include <cstdint>

#include "game/goals/objective.h"

#include "engine/script/context.h"

namespace script {
class Struct;
} // namespace script

namespace goals {

class MinigameObjective final : public Objective {
public:
    explicit MinigameObjective(script::Struct* params);
    ~MinigameObjective() override;
    MinigameObjective(const MinigameObjective&) = delete;
    MinigameObjective& operator=(const MinigameObjective&) = delete;

    // Whether `params` are a minigame's (the bare flag `minigame`).
    static bool is_minigame(script::Struct* params);

    bool activate() override;
    bool has_time_limit() override;
    bool wants_to_end() override;
    bool shows_clock() override;
    bool may_try_again() override;
    bool counts_as_running_goal() override;
    void restore_save_block(script::Struct* data) override;
    void capture_save_block(script::Struct* data) override;

    // Whether it has a time limit: a `time` (THPS4 0x004F3730; has_time_limit the same).
    [[nodiscard]] bool timed();
    // GoalManager_AwardMinigameCash: `amount` of the cash left paid to the career (minigame_got_cash), none left:
    // minigame_cash_depleted. Whether anything was paid.
    bool award_cash(int amount);
    // GoalManager_AddMinigameTime: `seconds` more on its clock while it runs. Whether it runs.
    bool add_time(int seconds);
    // GoalManager_CheckMinigameRecord / the saved record: `value` the last attempt, the record if it beats it.
    // Whether it did.
    bool check_record(int value);

private:
    int cash_left_{0}; // cash_limit: what it may still pay (THPS4's +0x70)
};

// The commands, registered by the ported career under its names (PortedCareer_<THPS4's name without GoalManager_>:
// thug2-thps4-level-converter's thps4_minigames.ts renames THPS4's calls).
bool cfunc_award_minigame_cash(script::Struct* params, script::Context context);     // AwardMinigameCash
bool cfunc_add_minigame_time(script::Struct* params, script::Context context);       // AddMinigameTime
bool cfunc_check_minigame_record(script::Struct* params, script::Context context);   // CheckMinigameRecord
bool cfunc_initialize_all_minigames(script::Struct* params, script::Context context); // InitializeAllMinigames
bool cfunc_deactivate_all_minigames(script::Struct* params, script::Context context); // DeactivateAllMinigames
bool cfunc_bet_is_active(script::Struct* params, script::Context context);           // BetIsActive
bool cfunc_bet_offered(script::Struct* params, script::Context context);             // BetOffered
bool cfunc_bet_accepted(script::Struct* params, script::Context context);            // BetAccepted
bool cfunc_bet_refused(script::Struct* params, script::Context context);             // BetRefused
bool cfunc_move_betting_guy_now(script::Struct* params, script::Context context);    // MoveBettingGuyNow
bool cfunc_win_bet(script::Struct* params, script::Context context);                 // WinBet
bool cfunc_start_bet_attempt(script::Struct* params, script::Context context);       // StartBetAttempt
bool cfunc_end_bet_attempt(script::Struct* params, script::Context context);         // EndBetAttempt

} // namespace goals
