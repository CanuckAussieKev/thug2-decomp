#pragma once

// modules::Contest (the skate module's competition, modules::Skate +0x360, 0x168 bytes; 0x0054FFD0-0x005517BF): a
// competition goal's standings. Eight leaders - the player (id 0) and seven pros in a random order, each with a
// score per run (a run's score: the best two of the runs so far summed) - and the five judges' scores of the last
// run. Start makes up the pros' scores around the medal scores; EndRun turns the player's points into judges' scores
// and places everyone; the leader board and the judges' scores are shown by scripts.

#include <cstddef>
#include <cstdint>
#include <array>
#include <string>

#include "base/core/checked_index.h"
#include "engine/util/text_store.h"
#include "base/core/raw_view.h"

namespace script {
class Struct;
} // namespace script

namespace modules {
constexpr int kByteShift1 = 8; // little-endian byte positions of a word
constexpr int kByteShift2 = 16;
constexpr int kByteShift3 = 24;

struct Contest {
    static constexpr int kLeaders = 8;
    static constexpr int kJudges = 5;
    static constexpr int kRuns = 3;

    // One of the eight standings (0x20 bytes). A plain record: its helpers are free functions after Contest.
    struct Leader {
        text::Chars label;                       // +0x00
        int ident{};                             // +0x0C: 0 the player, 1-7 the pros (a random order)
        std::array<int, kRuns> scores{};         // +0x10: each run's score
        bool unknown1c{};                        // +0x1C (copied with the leader, never set: the leader board's debug
                                                 // output reads it and its padding as a fourth score)
        std::array<uint8_t, 3> pad1d{};

        // (0x0054FFD0, the constructor - the name's - and 0x0054FFE0, the destructor - a jump to TextUtil::Chars's
        // (text_store.cpp): the implicit ones)
    };

private:
    script::Struct* args_;             // +0x00: StartCompetition's extra parameters (leader_board_names,
                                       // first_place_name)
    int runs_{};                       // +0x04: the current run (begin_timed_session counts them; -1 after Start)
    std::array<Leader, kLeaders> leaders_;         // +0x08: sorted by score after each run (sort_leaders)
    float third_mark_{};               // +0x108: the medal points (Start; made a little random)
    float second_mark_{};              // +0x10C
    float top_mark_{};                 // +0x110
    float bronze_score_{};             // +0x114: the trick scores worth the medal points
    float silver_score_{};             // +0x118
    float gold_score_{};               // +0x11C
    float bail_penalty_{};             // +0x120 (stored by Start: not read here)
    float crash_penalty_{};            // +0x124: taken off the run's points (cleared when a run starts)
    std::array<float, kJudges> judge_scores_{};    // +0x128: the last run's judges' scores
    std::array<const char*, kJudges> judge_names_{}; // +0x13C: comp_str_Judge1..5
    float path_vertices_{};              // +0x150: the last run's points (cleared when a run starts)
    std::array<int, kRuns> run_totals_{};            // +0x154: the player's score of each run
    bool ended_{};                       // +0x160
    bool end_after_run_{};               // NOT ORIGINAL: EndCompetition 1 - ends once the run under way is judged
    int standing_{};                     // +0x164: the player's place (1-8) after the last run

public:

    // 0x005504B0: the constructor (the leaders' names, an empty parameter structure). The argument isn't used.
    // Returns this.
    // (The original's argument isn't used.)
    Contest();
    // 0x0054FFF0: the leaders' names destroyed, last first (the implicit destructor).
    Contest(const Contest&) = delete;
    Contest& operator=(const Contest&) = delete;
    ~Contest() = default;
    // 0x00550010: copies of `params`' components added to the competition's parameters (if any).
    void rewrite_args(script::Struct* params);
    // 0x00550020: a run starts.
    void begin_timed_session();
    // A contest's medal targets (bronze, silver, gold), their scores and the bail penalty.
    struct ContestTargets {
        float bronze{};
        float silver{};
        float gold{};
        float bronze_score_{};
        float silver_score_{};
        float gold_score_{};
        float bail_penalty_{};
    };

    // 0x00550560: the competition starts: the medal points and scores stored, the player first (the current
    // profile's name), seven pros (a random order of the pros that aren't hidden or the player) with scores made up
    // around the medal points, sorted; the judges' names.
    void kickoff(const ContestTargets& targets);
    // 0x00550B50: the top five shown (goal_comp_add_leader_board) - only while a competition goal is active.
    void show_leader_board();
    // 0x00550EF0: the run ends with the player's trick score `score`: its points (by the medal scores, less the bail
    // points), the judges' scores around them (rounded), the run's score, the standings sorted, the player's place;
    // shown (goal_comp_show_run_scores) while a competition goal is active. Nothing once ended.
    void end_run(int score);
    // 0x00550200: the leaders sorted by the best two of their scores so far (the first runs + 1, all three once
    // ended), highest first; a tie goes to the player.
    void sort_leaders();
    // The runs the standings count: those begun so far, all three once ended.
    [[nodiscard]] int rounds_counted() const { return (ended_ ? kRuns - 1 : runs_) + 1; }
    // 0x00550040: judge `judge` gave one of the three highest scores of the last run.
    bool is_leading_scorer(int judge);
    // 0x005501A0: the player's place is `place`. 0x005501C0: the run is round `round` (runs + 1).
    [[nodiscard]] bool place_is(int place) const;
    [[nodiscard]] bool round_is(int round) const;
    // 0x005501E0: the competition ends. 0x005501F0: it has.
    void get_end();
    [[nodiscard]] bool is_ended() const;
    // NOT ORIGINAL (round THPS3PAUSE): the competition ends once the run under way is judged (END COMPETITION in a
    // ported career's pause menu): the runs not skated count 0 for the player, the others keep theirs, and the board
    // and the player's place are those of all three runs. settle_early_end applies it (after end_run, before the board).
    void end_after_run() { end_after_run_ = true; }
    void settle_early_end();

    // NOT ORIGINAL (round C3COMP) - read only, for the new front end's competition screen and tools: the run under way
    // or judged last (1-3, as RoundIs counts; 0 before the first), the player's place after the last run judged, the
    // last run's judges' scores (rounded as goal_comp_show_run_scores is given them) and whether each is one of the
    // three that count, the player's points of the last run (their average), and the leaders as sorted now.
    [[nodiscard]] int runs_begun() const { return runs_ + 1; }
    [[nodiscard]] int place() const { return standing_; }
    [[nodiscard]] int judge_score(int judge) const;
    [[nodiscard]] bool judge_counts(int judge) const;
    [[nodiscard]] int run_points() const;
    [[nodiscard]] const Leader& leader(int index) const { return core::at(leaders_, index); }
    // A leader's points on the standings as the leader board shows them (the best two of the runs so far).
    [[nodiscard]] int board_points(int index) const;
};

// A leader's best two of the first `count` scores summed (none above 0: 0).
[[nodiscard]] int best_two(const Contest::Leader& leader, int count);
// The leader's words from +0x10: the three scores, then (the debug output reads four) the flag and its padding as
// one little-endian word - what the original reached past the scores; any other index ends the game.
[[nodiscard]] inline int get_word(const Contest::Leader& leader, int index)
{
    if (index == Contest::kRuns) {
        return static_cast<int>(static_cast<uint32_t>(leader.unknown1c) |
                                (static_cast<uint32_t>(core::at(leader.pad1d, 0)) << kByteShift1) |
                                (static_cast<uint32_t>(core::at(leader.pad1d, 1)) << kByteShift2) |
                                (static_cast<uint32_t>(core::at(leader.pad1d, 2)) << kByteShift3));
    }
    return core::at(leader.scores, index);
}
// best_two of the four words from the scores on (the debug output's: unknown1c and its padding the fourth).
[[nodiscard]] int best_two_of_four_words(const Contest::Leader& leader);

// NOT ORIGINAL (round C3COMP): the skate module's competition while a competition goal is active, else null.
[[nodiscard]] const Contest* active_contest();
// NOT ORIGINAL (round C3COMP): the active competition's state in one line for tools ("" none): "run 2 place 3 judges
// 71 80 77 69 74 points 76 board Kevin:152 Hawk:150 ...".
[[nodiscard]] std::string competition_status();

inline constexpr float kCompetitionTiny{0.0001F}; // 0x006453D4

} // namespace modules
