// modules::Contest: 0x0054FFD0-0x005517BF (see contest.h).

#include "game/skate/contest.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <array>
#include <string>
#include <utility>

#include "base/core/checksums.h"
#include "base/core/dbg.h"
#include "engine/util/text_store.h"
#include "base/maths/random.h"
#include "engine/script/cell.h"
#include "engine/script/cscript.h"
#include "engine/script/param_struct.h"
#include "game/skate/profile_manager.h"
#include "game/goals/goal_manager.h"
#include "game/skate/skate_module_calls.h" // IWYU pragma: keep - modules::Skate::sole()
#include "engine/script/token_reader.h"
#include "engine/objects/anim_movies.h"
#include "engine/gfx/tod_manager.h"
#include "engine/gfx/render_constants.h"
#include "base/core/checked_index.h"
#include <gsl/pointers>

namespace modules {

namespace {
constexpr std::size_t kPrunedProCapacity = 96; // the pros that can compete (the original's stack room)
constexpr int kLeaderSlot5 = 5;                // the opponent slots 1-7 of the random order
constexpr int kLeaderSlot6 = 6;
constexpr int kLeaderSlot7 = 7;
constexpr int kBoardRows = 5; // the leader board shows five lines
constexpr float kCompetitionTwo{2.0F};
constexpr float kCompetitionThird{0.33333334F};
constexpr float kCompetitionThree{3.0F};
constexpr float kCompetitionEighth{0.125F};
constexpr float kCompetitionNearlyHalf{0.499999F};
constexpr float kCompetitionNinetyNine{99.0F};
constexpr float kCompetitionOverHalf{0.500099F};
constexpr float kCompetitionMaxJudge{99.85F};
constexpr float kCompetitionMaxPoints{99.9F};

constexpr uint32_t kNoName = 0;                    // (an unnamed component: a flag)
constexpr uint32_t kLeaderBoardNames = 0x1CC6F48D; // leader_board_names
constexpr uint32_t kFirstPlaceName = 0xFAF19012;   // first_place_name
constexpr uint32_t kName = 0xA1DC81F9;             // Name
constexpr uint32_t kScore = 0xCD66C8AE;            // score
constexpr uint32_t kPlayer = 0x67E6859A;           // player
constexpr uint32_t kTopJudge = 0x7B1B959F;         // top_judge
constexpr uint32_t kRankingList = 0x370B9420;      // leader_board
constexpr uint32_t kAddLeaderBoard = 0xCE76F8C1;   // goal_comp_add_leader_board
constexpr std::array<uint32_t, Contest::kJudges> kJudgeNames = {{
    0x84F93830, 0x1DF0698A, 0x6AF7591C, 0xF493CCBF, 0x8394FC29, // comp_str_Judge1..5
}};

// The constants, as the original reads them.
float tenth() { return script::kParseNudge; }           // 0.1
float eighth() { return kCompetitionEighth; }           // 0.125
float two() { return kCompetitionTwo; }                 // 2.0
float nearly_half() { return kCompetitionNearlyHalf; } // 0.4999990 (rounding to the nearest)
float hundred() { return gfx::kHundred; }                // 100
float max_points() { return kCompetitionMaxPoints; }   // 99.9
float get_half() { return gfx::kHalf; }                  // 0.5
float get_zero() { return objects::kFloatZero; }        // 0
float max_judge() { return kCompetitionMaxJudge; }     // 99.85
float three() { return kCompetitionThree; }             // 3
float ten() { return render::kFloatTen; }               // 10
float tiny() { return kCompetitionTiny; }               // 0.0001
float over_half() { return kCompetitionOverHalf; }     // 0.500099
float ninety_nine() { return kCompetitionNinetyNine; } // 99
float get_third() { return kCompetitionThird; }         // 1/3
constexpr float kScoreSpread = 1.9F;                    // (0x3FF33333, pushed as an immediate)

// The x87 code's conversions: truncation toward zero (_ftol).
int truncate(double value) { return static_cast<int>(value); }
// A score rounded to the nearest (the original adds 0.499999 and truncates).
int nearest_int(float value) { return truncate(static_cast<double>(value) + nearly_half()); }

// The profile manager's template at `index` (0x00557FB0) and its count (0x00469490: the table's).
objects::RiderIdentity* template_at(objects::ProfileRoster* manager, int index)
{
    // (0x00557FB0 is the lookup table's by-index code, shared with the goal manager's: its first member is the table too)
    return manager->get_template_at(index);
}

// The goal manager (0x005591B0) and its active competition goal (0x00558D90; null: none).
bool competition_goal_active() { return goals::get_objective_board()->get_active_competition() != nullptr; }

// An array handed to a structure (which copied it): its contents and itself freed.

} // namespace

int best_two(const Contest::Leader& leader, int count)
{
    int best = 0;
    int second = 0;
    for (int i = 0; i < count; ++i) {
        const int score = core::at(leader.scores, i);
        if (score > best) {
            second = best;
            best = score;
        } else if (score > second) {
            second = score;
        }
    }
    return best + second;
}

int best_two_of_four_words(const Contest::Leader& leader)
{
    int best = 0;
    int second = 0;
    for (int i = 0; i < 4; ++i) {
        const int score = get_word(leader, i);
        if (score > best) {
            second = best;
            best = score;
        } else if (score > second) {
            second = score;
        }
    }
    return best + second;
}

// 0x0054FFD0
// 0x00550010
void Contest::rewrite_args(script::Struct* params) { args_->append_structure_if_any(params); }

// 0x00550020
void Contest::begin_timed_session()
{
    ++runs_;
    path_vertices_ = 0.0F;
    crash_penalty_ = 0.0F;
}

// 0x00550040
bool Contest::is_leading_scorer(int judge)
{
    // The judges by score, highest first (a selection sort; equal scores keep their order).
    std::array<int, kJudges> order = {{0, 1, 2, 3, 4}};
    for (int i = 0; i < kJudges; ++i) {
        for (int j = i; j < kJudges; ++j) {
            if (core::at(judge_scores_, core::at(order, i)) < core::at(judge_scores_, core::at(order, j))) {
                const int swap = core::at(order, i);
                core::at(order, i) = core::at(order, j);
                core::at(order, j) = swap;
            }
        }
    }
    return core::at(order, 0) == judge || core::at(order, 1) == judge || core::at(order, 2) == judge;
}

// 0x005501A0
bool Contest::place_is(int place) const { return place == standing_; }

// 0x005501C0
bool Contest::round_is(int round) const { return round == runs_ + 1; }

// 0x005501E0
void Contest::get_end() { ended_ = true; }

// 0x005501F0
bool Contest::is_ended() const { return ended_; }

// NOT ORIGINAL (round THPS3PAUSE): see the header.
void Contest::settle_early_end()
{
    if (!end_after_run_) {
        return;
    }
    end_after_run_ = false;
    ended_ = true;
    sort_leaders();
    for (int i = 0; i < kLeaders; ++i) {
        if (core::at(leaders_, i).ident == 0) {
            standing_ = i + 1;
        }
    }
}

// 0x00550200
void Contest::sort_leaders()
{
    const int count = rounds_counted();
    for (int i = 0; i < kLeaders - 1; ++i) {
        int best = i;
        for (int j = i + 1; j < kLeaders; ++j) {
            const int score = best_two(core::at(leaders_, j), count);
            const int best_score = best_two(core::at(leaders_, best), count);
            if (score > best_score || (core::at(leaders_, j).ident == 0 && score == best_score)) {
                best = j;
            }
        }
        if (best != i) {
            // (a leader's copy: the name, the id, the scores and unknown1c - not the padding)
            Leader& best_leader = core::at(leaders_, best);
            Leader& this_leader = core::at(leaders_, i);
            const text::Chars name(best_leader.label);
            const int id = best_leader.ident;
            const std::array<int, kRuns> scores = {{core::at(best_leader.scores, 0), core::at(best_leader.scores, 1), core::at(best_leader.scores, 2)}};
            const bool unknown = best_leader.unknown1c;
            best_leader.label = this_leader.label;
            best_leader.ident = this_leader.ident;
            for (int k = 0; k < kRuns; ++k) {
                core::at(best_leader.scores, k) = core::at(this_leader.scores, k);
            }
            best_leader.unknown1c = this_leader.unknown1c;
            this_leader.label = name;
            this_leader.ident = id;
            for (int k = 0; k < kRuns; ++k) {
                core::at(this_leader.scores, k) = core::at(scores, k);
            }
            this_leader.unknown1c = unknown;
        }
    }
}

// 0x005504B0
// (the leaders made first by their constructors - the compiler's array-constructor helper, 0x0062388B; destroyed by
// the implicit destructor, 0x0054FFF0, through its array-destructor helper 0x0062382B: last to first)
Contest::Contest() : args_(script::new_struct()) {}

// 0x00550560
void Contest::kickoff(const ContestTargets& targets)
{
    auto bronze = targets.bronze;
    auto silver = targets.silver;
    auto gold = targets.gold;
    const auto bronze_score = targets.bronze_score_;
    const auto silver_score = targets.silver_score_;
    const auto gold_score = targets.gold_score_;
    const auto bail_penalty = targets.bail_penalty_;
    third_mark_ = bronze;
    second_mark_ = silver;
    top_mark_ = gold;
    bronze_score_ = bronze_score;
    silver_score_ = silver_score;
    gold_score_ = gold_score;
    bail_penalty_ = bail_penalty;
    ended_ = false;
    end_after_run_ = false;

    objects::ProfileRoster* manager = objects::profile_roster();
    core::at(leaders_, 0).label = manager->fetch_active_account()->fetch_shown_name();

    // The pros that can compete: not hidden (0xF3149AC5) and not the player, in a random order.
    std::array<int, kPrunedProCapacity> pros{}; // (the original's stack room)
    int pro_count = 0;
    const int templates = manager->templates().num();
    for (int i = 0; i < templates; ++i) {
        objects::RiderIdentity* profile = template_at(manager, i);
        if (profile->is_pro() && !profile->has_flag_f_3149a_c5() &&
            checksums::hash_from_text(profile->fetch_shown_name()) !=
                checksums::hash_from_text(core::at(leaders_, 0).label.c_str())) {
            core::at(pros, pro_count++) = i;
        }
    }
    for (int i = 0; i < pro_count; ++i) {
        const int other = maths::roll_side_stream(pro_count);
        const int swap = core::at(pros, i);
        core::at(pros, i) = core::at(pros, other);
        core::at(pros, other) = swap;
    }
    std::array<int, kLeaders - 1> ids = {{1, 2, 3, 4, kLeaderSlot5, kLeaderSlot6, kLeaderSlot7}};
    for (int& id : ids) {
        const int other = maths::roll_side_stream(kLeaders - 1);
        const int swap = id;
        id = core::at(ids, other);
        core::at(ids, other) = swap;
    }

    core::at(leaders_, 0).ident = 0;
    for (int& score : core::at(leaders_, 0).scores) {
        score = 0;
    }
    bronze = static_cast<float>(maths::plus_or_minus_exact(two()) + bronze);
    silver = static_cast<float>(maths::plus_or_minus_exact(two()) + silver);
    gold = static_cast<float>(maths::plus_or_minus_exact(two()) + gold);
    if (!(silver < gold)) {
        silver = static_cast<float>(static_cast<double>(gold) - tenth());
    }
    if (!(bronze < silver)) {
        bronze = static_cast<float>(static_cast<double>(silver) - tenth());
    }

    for (int i = 0; i < kLeaders - 1; ++i) {
        Leader& leader = core::at(leaders_, i + 1);
        leader.ident = core::at(ids, i);
        script::Array* names = nullptr;
        const char* name = nullptr;
        if (args_->fetch_list(kLeaderBoardNames, &names, 0)) {
            name = names->find_inline_text(static_cast<uint32_t>(i));
        } else {
            name = manager->get_template(manager->get_template_name(core::at(pros, i)))->fetch_shown_name();
        }
        leader.label = name;

        // The first three pros near the medal points, the others near the bronze.
        float points = 0.0F;
        if (i == 0) {
            points = gold;
        } else if (i == 1) {
            points = silver;
        } else if (i == 2) {
            points = bronze;
        } else {
            auto spread = static_cast<float>(static_cast<double>(bronze) * eighth());
            const double random = maths::plus_or_minus_exact(spread);
            points = static_cast<float>(static_cast<double>(bronze) - spread + random);
            if (!(points < bronze)) {
                points = static_cast<float>(static_cast<double>(bronze) - tenth());
            }
        }
        // Two judges' scores either side of the points, the third a little lower.
        auto high = static_cast<float>(maths::plus_or_minus_exact(two()) + points);
        float low = high;
        auto mirrored = static_cast<float>(static_cast<double>(points) + points - high);
        if (mirrored < high) {
            low = mirrored;
        }
        const int first = maths::roll_side_stream(3);
        int second = 0;
        for (bool again = true; again; again = second == first) {
            second = maths::roll_side_stream(3);
        }
        const float base = low - two();
        for (int& score : leader.scores) {
            score = truncate(maths::plus_or_minus_exact(kScoreSpread) + base + nearly_half());
        }
        core::at(leader.scores, first) = nearest_int(high);
        core::at(leader.scores, second) = nearest_int(mirrored);
    }

    debug::printf("\n\n");
    for (int i = 0; i < kLeaders; ++i) {
        const Leader& leader = core::at(leaders_, i);
        debug::printf("%d: pos %d, name %12s, %3d, %3d, %3d, %3d\n", i, leader.ident, leader.label.c_str(),
                      get_word(leader, 0), get_word(leader, 1), get_word(leader, 2), best_two_of_four_words(leader));
    }
    sort_leaders();
    const char* first_place = nullptr;
    if (args_->fetch_text(kFirstPlaceName, &first_place, 0)) {
        core::at(leaders_, 0).label = first_place;
    }
    debug::printf("\nSorted\n");
    for (int i = 0; i < kLeaders; ++i) {
        const Leader& leader = core::at(leaders_, i);
        debug::printf("%d: pos %d, name %12s, %3d, %3d, %3d, %3d\n", i, leader.ident, leader.label.c_str(),
                      get_word(leader, 0), get_word(leader, 1), get_word(leader, 2), best_two_of_four_words(leader));
    }
    for (int i = 0; i < kJudges; ++i) {
        core::at(judge_names_, i) = script::fetch_text(core::at(kJudgeNames, i));
    }
    runs_ = -1;
}

// 0x00550B50
void Contest::show_leader_board()
{
    if (!competition_goal_active()) {
        return;
    }
    const script::StructPtr params = script::make_struct();
    script::ArrayPtr board = script::make_array();
    board->configure_size_kind(kBoardRows, script::QbValueKind::kStruct);
    debug::printf("\nSetupJudgeText\n");
    for (int i = 0; i < kLeaders; ++i) {
        const Leader& leader = core::at(leaders_, i);
        debug::printf("%d: pos %d, name %12s, %3d, %3d, %3d, %3d\n", i, leader.ident, leader.label.c_str(),
                      get_word(leader, 0), get_word(leader, 1), get_word(leader, 2), best_two_of_four_words(leader));
    }
    for (int i = 0; i < kBoardRows; ++i) {
        const Leader& leader = core::at(leaders_, i);
        gsl::owner<script::Struct*> entry = script::new_struct();
        entry->append_word(kName, leader.label.c_str());
        debug::printf("m_current_round: %i\n", runs_);
        entry->put_int(checksums::Name{kScore}, best_two(leader, rounds_counted()));
        if (leader.ident == 0) {
            entry->put_name_key(checksums::Name{kNoName}, kPlayer);
        }
        board->set_cell(static_cast<uint32_t>(i), script::Cell::of(entry));
    }
    params->append_array_value(kRankingList, board.get());
    board.reset();
    script::spawn_script(kAddLeaderBoard, params.get());
}

// 0x00550EF0
void Contest::end_run(int score)
{
    if (ended_) {
        return;
    }
    debug::printf("Ending Competition with score of %d\n", score);
    debug::printf("Bronze %f, silver %f, gold %f\n", static_cast<double>(bronze_score_),
                  static_cast<double>(silver_score_), static_cast<double>(gold_score_));

    // The points: linear between the medal scores (above gold: towards 100 at twice the gold score).
    const double x = score;
    float points = 0.0F;
    if (x < bronze_score_) {
        points = static_cast<float>(static_cast<double>(third_mark_) / bronze_score_ * x);
    } else if (x < silver_score_) {
        points = static_cast<float>(((static_cast<double>(second_mark_) - third_mark_) * (x - bronze_score_) /
                                     (static_cast<double>(silver_score_) - bronze_score_)) +
                                    third_mark_);
    } else if (x < gold_score_) {
        points = static_cast<float>(((static_cast<double>(top_mark_) - second_mark_) * (x - silver_score_) /
                                     (static_cast<double>(gold_score_) - silver_score_)) +
                                    second_mark_);
    } else {
        points = static_cast<float>(((x - gold_score_) * (static_cast<double>(hundred()) - top_mark_) /
                                     (static_cast<double>(gold_score_) + gold_score_ - gold_score_)) +
                                    top_mark_);
    }
    debug::printf("points calculated at %f\n", static_cast<double>(points));
    points = points - crash_penalty_;
    debug::printf("points decremented by %f bail points to %f\n", static_cast<double>(crash_penalty_),
                  static_cast<double>(points));

    const float max = max_points();
    path_vertices_ = points;
    if (!(points <= max)) {
        path_vertices_ = max;
    }
    auto spread = static_cast<float>((static_cast<double>(max) - path_vertices_) * tenth());
    path_vertices_ = static_cast<float>(maths::plus_or_minus_exact(static_cast<float>(
                                            (static_cast<double>(max) - path_vertices_) * tenth() * get_half())) +
                                        path_vertices_);
    if (!(path_vertices_ <= max)) {
        path_vertices_ = max;
    }
    if (path_vertices_ < get_zero()) {
        path_vertices_ = 0.0F;
    }

    // The judges: two near the points, the third making the average.
    auto& judges = judge_scores_;
    for (int i = 0; i < 2; ++i) {
        core::at(judges, i) = static_cast<float>(maths::plus_or_minus_exact(spread) + path_vertices_);
        if (!(core::at(judges, i) <= max_judge())) {
            core::at(judges, i) = max;
        }
        if (core::at(judges, i) < get_zero()) {
            core::at(judges, i) = 0.0F;
        }
    }
    core::at(judges, 2) = static_cast<float>((static_cast<double>(path_vertices_) * three()) -
                                             (static_cast<double>(core::at(judges, 1)) + core::at(judges, 0)));
    if (core::at(judges, 2) < get_zero()) {
        core::at(judges, 2) = 0.0F;
    }
    if (!(core::at(judges, 2) <= max_judge())) {
        core::at(judges, 2) = max;
    }
    // Each to a tenth (the third with a nudge up), then to a whole score.
    core::at(judges, 2) = static_cast<float>(
        (truncate(static_cast<double>(core::at(judges, 2)) * ten()) * static_cast<double>(tenth())) + tiny());
    core::at(judges, 0) = static_cast<float>(truncate(
        (truncate(static_cast<double>(core::at(judges, 0)) * ten()) * static_cast<double>(tenth())) + over_half()));
    const float first = core::at(judges, 0);
    const double second = truncate(
        (truncate(static_cast<double>(core::at(judges, 1)) * ten()) * static_cast<double>(tenth())) + over_half());
    core::at(judges, 1) = static_cast<float>(second);
    core::at(judges, 2) = static_cast<float>(truncate(static_cast<double>(core::at(judges, 2)) + nearly_half()));
    const float limit = ninety_nine();
    if (!(first <= limit)) {
        core::at(judges, 0) = limit;
    }
    if (!(second <= limit)) {
        core::at(judges, 1) = limit;
    }
    if (!(core::at(judges, 2) <= limit)) {
        core::at(judges, 2) = limit;
    }
    path_vertices_ = static_cast<float>(truncate(
        ((static_cast<double>(core::at(judges, 1)) + core::at(judges, 2) + core::at(judges, 0)) * get_third()) +
        nearly_half()));
    if (!(path_vertices_ <= limit)) {
        path_vertices_ = limit;
    }
    core::at(run_totals_, runs_) = truncate(path_vertices_);
    debug::printf("3 scores are %f,%f,%f, total is %f\n", static_cast<double>(core::at(judges, 0)),
                  static_cast<double>(core::at(judges, 1)), static_cast<double>(core::at(judges, 2)), static_cast<double>(path_vertices_));

    // The player's score of the run, the standings, the place.
    for (Leader& leader : leaders_) {
        if (leader.ident == 0) {
            core::at(leader.scores, runs_) = core::at(run_totals_, runs_);
        }
    }
    sort_leaders();
    for (int i = 0; i < kLeaders; ++i) {
        if (core::at(leaders_, i).ident == 0) {
            standing_ = i + 1;
        }
    }

    // The two other judges near the lowest of the three.
    float lowest = core::at(judges, 0);
    lowest = std::min(lowest, core::at(judges, 1));
    lowest = std::min(lowest, core::at(judges, 2));
    debug::printf("Lowest = %f\n", static_cast<double>(lowest));
    const float base = lowest - spread;
    for (int i = 3; i < kJudges; ++i) {
        const double judge = maths::plus_or_minus_exact(spread) + base;
        core::at(judges, i) = static_cast<float>(judge);
        debug::printf("Score %d is %f\n", i, judge); // (the unrounded value)
    }
    for (int i = 0; i < kJudges; ++i) {
        if (core::at(judges, i) < get_zero()) {
            core::at(judges, i) = 0.0F;
        }
    }
    // The first four shuffled.
    for (int i = 0; i < kJudges - 1; ++i) {
        const int other = maths::roll_side_stream(kJudges);
        const float swap = core::at(judges, i);
        core::at(judges, i) = core::at(judges, other);
        core::at(judges, other) = swap;
    }

    if (!competition_goal_active()) {
        return;
    }
    const script::StructPtr params = script::make_struct();
    script::ArrayPtr scores = script::make_array();
    scores->configure_size_kind(kBoardRows, script::QbValueKind::kStruct);
    debug::printf("\nJudgement Day\n\n");
    for (int i = 0; i < kJudges; ++i) {
        gsl::owner<script::Struct*> entry = script::new_struct();
        entry->put_int("score", nearest_int(core::at(judges, i))); // "score"
        if (is_leading_scorer(i)) {
            entry->put_name_key(checksums::Name{kNoName}, kTopJudge);
        }
        scores->set_cell(static_cast<uint32_t>(i), script::Cell::of(entry));
        debug::printf("%d: %f Top=%d\n", i, static_cast<double>(core::at(judges, i)), static_cast<int>(is_leading_scorer(i)));
    }
    params->append_array_value("scores", scores.get());                  // "scores"
    params->put_int("total_score", nearest_int(path_vertices_));         // "total_score"
    scores.reset();
    script::spawn_script("goal_comp_show_run_scores", params.get()); // goal_comp_show_run_scores
}

// --- NOT ORIGINAL (round C3COMP): read only ---

int Contest::judge_score(int judge) const { return nearest_int(core::at(judge_scores_, judge)); }

bool Contest::judge_counts(int judge) const
{
    // (is_leading_scorer's own order: the same selection sort, so the same three as goal_comp_show_run_scores is told)
    std::array<int, kJudges> order = {{0, 1, 2, 3, 4}};
    for (int i = 0; i < kJudges; ++i) {
        for (int j = i; j < kJudges; ++j) {
            if (core::at(judge_scores_, core::at(order, i)) < core::at(judge_scores_, core::at(order, j))) {
                std::swap(core::at(order, i), core::at(order, j));
            }
        }
    }
    return core::at(order, 0) == judge || core::at(order, 1) == judge || core::at(order, 2) == judge;
}

int Contest::board_points(int index) const { return best_two(core::at(leaders_, index), rounds_counted()); }

int Contest::run_points() const { return nearest_int(path_vertices_); }

const Contest* active_contest()
{
    if (!competition_goal_active()) {
        return nullptr;
    }
    return skate_calls::get_competition();
}

std::string competition_status()
{
    const Contest* contest = active_contest();
    if (!contest) {
        return {};
    }
    std::string line = "run " + std::to_string(contest->runs_begun()) + " place " + std::to_string(contest->place()) +
                       (contest->is_ended() ? " ended" : "") + " judges";
    for (int i = 0; i < Contest::kJudges; ++i) {
        line += " " + std::to_string(contest->judge_score(i));
    }
    line += " points " + std::to_string(contest->run_points()) + " board";
    for (int i = 0; i < Contest::kLeaders; ++i) {
        const Contest::Leader& leader = contest->leader(i);
        line += std::string(" ") + leader.label.c_str() + (leader.ident == 0 ? "*" : "") + ":" +
                std::to_string(contest->board_points(i));
    }
    return line;
}

} // namespace modules
