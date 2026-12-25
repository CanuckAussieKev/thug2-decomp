// NOT ORIGINAL - the new front end's goals screen (round GOALSUI): a level's goals as the game's goal manager has them -
// classic mode's end-of-run list and VIEW GOALS, the story's VIEW GOALS list. See new_frontend_mirror.h (Kind::Goals).
// And a competition's screens (round C3COMP, Kind::Competition): a heat's results, the final results.

#include <algorithm>
#include <string>
#include <utility>
#include <vector>
#include "base/core/checked_index.h"
#include "frontend/new_frontend_draw.h"
#include "frontend/new_frontend_mirror.h"
#include "frontend/new_frontend_model.h"
#include "frontend/new_frontend_text.h"
#include "imgui.h"
#include "frontend/new_frontend_draw_internal.h"

namespace frontend::new_frontend::paint {
using namespace internal;
} // namespace frontend::new_frontend::paint

namespace frontend::new_frontend::paint {
namespace {

constexpr float kPanelRight = 760.0F;   // the list's panel: x 0 .. this, feathered past it
constexpr float kPanelFeather = 80.0F;
constexpr float kPanelAlpha = 0.86F;
constexpr float kListRight = 712.0F;    // the rows' right edge (the state words end here)
constexpr float kListBottom = 660.0F;
constexpr float kRowMax = 44.0F;        // a row's height, at most (less when many goals must fit)
constexpr float kRowMin = 28.0F;
constexpr float kMarkX = 60.0F;         // the state mark: a slanted block
constexpr float kMarkW = 22.0F;
constexpr float kMarkH = 14.0F;
constexpr float kMarkInset = 4.0F;
constexpr float kLabelX = 98.0F;
constexpr float kLabelSize = 19.0F;
constexpr float kStateGap = 18.0F;      // between a goal's words and its state word
constexpr float kBandInset = 3.0F;
constexpr float kBandAlpha = 0.07F;
constexpr float kSelectBarW = 4.0F;
constexpr float kNewChipPadX = 6.0F;
constexpr float kNewChipPadY = 3.0F;
constexpr float kSideLeft = 820.0F;
constexpr float kSideRight = 1232.0F;
// (round SHOPCAM3, D-116) the side column under the list when the screen's focus is on the right
constexpr float kStackedListBottom = 372.0F; // the list ends here
constexpr float kStackedNotesSplit = 380.0F; // the notes' two columns: kColumnLeft .. this - 16, this + 16 .. kListRight
constexpr float kCountSize = 76.0F;   // (round CAREERUI2: was 96 - the big count a little smaller)
constexpr float kCountOfSize = 48.0F; // (the "/171 DONE" beside it, as it was)
constexpr float kCountLineHeight = 0.95F;
constexpr float kCountKickerGap = 10.0F;
constexpr float kCountGap = 36.0F;
constexpr float kLevelNameSize = 84.0F;
constexpr float kProgressHeight = 6.0F;
constexpr float kProgressGap = 18.0F;
constexpr float kHeadingRuleGap = 6.0F;  // a heading row's rule over the row's foot
constexpr float kFigureSize = 52.0F;     // a career's figure (CASH, PRO PTS): its value
constexpr float kFigureGap = 30.0F;
// (round CAREERUI) the right column's notes: the skater's name, then a label / words table
constexpr float kNotesTop = 22.0F;       // below the header's rule
// (round CAREERUI2) a ported career's level list in the front end: its levels in one lane, its game's career menu rows
// (Game Progress, Edit Tricks...) in a lane of their own beside them, under their kicker
constexpr float kLevelsRight = 448.0F;   // the levels' lane: kColumnLeft .. this
constexpr float kActionsLeft = 488.0F;   // the actions' lane: this .. kListRight
constexpr float kActionsLabelInset = 18.0F;
constexpr float kActionsKickerRoom = 26.0F; // (the kicker over the actions' lane, above its first row)

// The x extents a list row is drawn in: its band (left .. right), its state mark, its words.
struct Lane {
    float left;
    float mark_x;
    float label_x;
    float right;
};
constexpr Lane kWholeLane{.left = kColumnLeft, .mark_x = kMarkX, .label_x = kLabelX, .right = kListRight};

const char* state_word(mirror::GoalMark mark)
{
    switch (mark) {
    case mirror::GoalMark::kWon:
        return text_tools::kGoalWon;
    case mirror::GoalMark::kWonThisRun:
        return text_tools::kGoalWonThisRun;
    case mirror::GoalMark::kLocked:
        return text_tools::kGoalLocked;
    case mirror::GoalMark::kUnseen:
        return text_tools::kGoalUnseen;
    case mirror::GoalMark::kOpen:
    case mirror::GoalMark::kNone:
        break;
    }
    return "";
}

bool won(mirror::GoalMark mark) { return mark == mirror::GoalMark::kWon || mark == mirror::GoalMark::kWonThisRun; }

// `text` cut to fit `width` (window px) with an ellipsis.
std::string fitted(const Style& style, const TickCycle& frame, const std::string& text, float width)
{
    if (get_measure(style, frame, text.c_str()) <= width) {
        return text;
    }
    std::string cut = text;
    while (!cut.empty() && get_measure(style, frame, (cut + "\xE2\x80\xA6").c_str()) > width) {
        cut.pop_back();
        while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0U) == 0x80U) {
            cut.pop_back(); // (not inside a UTF-8 character)
        }
    }
    while (!cut.empty() && cut.back() == ' ') {
        cut.pop_back();
    }
    return cut + "\xE2\x80\xA6";
}

// One goal's row: its state mark (a slanted block: yellow won, outlined open, dark locked), its words, its
// state word (DONE, NEW on a yellow chip, LOCKED) or its reward on the right; the selected row (the story's list) a band
// and a yellow bar. (A career's GAME PROGRESS: a level's row has its goals won / listed - its value - in place of the
// state word unless it is LOCKED; a row without a mark - its points - has `marked` false.)
void goal_row(Ctx& ctx, const mirror::Row& row, bool marked, float top, float row_h, float selected, const Lane& lane)
{
    const TickCycle& f = *ctx.f;
    const float mid = top + (row_h * kHalf);
    if (row.heading) {
        // (a career's group of levels - UNLOCK WITH CASH: a note over a rule, no mark, no key)
        const Style note = mono12(kMuted2);
        const float base = datum(note, f, f.get_y(top + row_h - (kNoteTextSize * kTextLineHeight) - kHeadingRuleGap - 4.0F), kTextLineHeight);
        draw_text(ctx.dl, note, f, {.x = f.get_x(lane.label_x), .y = base}, row.label.c_str());
        // (a word-less heading - a career menu's divider - its rule through the row's middle)
        const float rule_y = row.label.empty() ? f.get_y(mid) : f.get_y(top + row_h - kHeadingRuleGap);
        ctx.dl->AddLine(ImVec2(f.get_x(lane.left), rule_y), ImVec2(f.get_x(lane.right), rule_y), get_col(kRule), 1.0F);
        return;
    }
    if (selected > kVisibleThreshold) {
        ctx.dl->AddRectFilled(ImVec2(f.get_x(lane.left), f.get_y(top + kBandInset)),
                              ImVec2(f.get_x(lane.right), f.get_y(top + row_h - kBandInset)),
                              get_col(kPaper, kBandAlpha * selected));
        ctx.dl->AddRectFilled(ImVec2(f.get_x(lane.left), f.get_y(top + kBandInset)),
                              ImVec2(f.get_x(lane.left + kSelectBarW), f.get_y(top + row_h - kBandInset)),
                              get_col(accent(), selected));
    }
    const bool is_won = won(row.goal);
    // (round T3CAS5: and a row that can't be chosen and has no state - a career menu's row the port doesn't run yet -
    // looks as a locked one does)
    const bool dark = row.goal == mirror::GoalMark::kLocked || row.goal == mirror::GoalMark::kUnseen ||
                      (row.goal == mirror::GoalMark::kNone && !row.focusable);

    const maths::Rect mark{.x0 = f.get_x(lane.mark_x),
                           .y0 = f.get_y(mid - (kMarkH * kHalf)),
                           .x1 = f.get_x(lane.mark_x + kMarkW),
                           .y1 = f.get_y(mid + (kMarkH * kHalf))};
    const Slant slant{.top = f.current_s(kMarkInset), .bottom = f.current_s(kMarkInset)};
    if (!marked) {
        // (no mark)
    } else if (is_won) {
        get_cut(ctx.dl, mark, slant, get_col(accent()));
    } else {
        get_cut(ctx.dl, mark, slant, get_col(dark ? kRule : kMuted2));
        const float inner = f.current_s(2.0F);
        get_cut(ctx.dl, {.x0 = mark.x0 + inner, .y0 = mark.y0 + inner, .x1 = mark.x1 - inner, .y1 = mark.y1 - inner},
                slant, get_col(kGround));
    }

    // The state word (or the reward) on the right, then the goal's words in what is left.
    Style state = mono12(is_won ? accent() : kMuted2);
    std::string word = state_word(row.goal);
    if (row.goal == mirror::GoalMark::kLocked && !row.cost.empty()) {
        // (a closed level of a career: what it costs in place of LOCKED - yellow while it can be had)
        word = row.cost;
        state.colour = row.focusable ? accent() : kMuted;
    } else if (!row.value.empty() && row.goal != mirror::GoalMark::kLocked) {
        word = row.value;
        if (!is_won) {
            state.colour = kMuted;
        }
    } else if (word.empty() && row.reward > 0) {
        word = "+" + std::to_string(row.reward);
        state.colour = kMuted;
    }
    const float state_base = datum(state, f, f.get_y(mid - (kNoteTextSize * kTextLineHeight * kHalf)), kTextLineHeight);
    float label_right = f.get_x(lane.right);
    if (!word.empty()) {
        const float w = get_measure(state, f, word.c_str());
        const float x = f.get_x(lane.right) - w;
        if (row.goal == mirror::GoalMark::kWonThisRun) {
            // (NEW: dark words on a yellow chip)
            get_cut(ctx.dl,
                    {.x0 = x - f.current_s(kNewChipPadX),
                     .y0 = f.get_y(mid) - f.current_s((kNoteTextSize * kHalf) + kNewChipPadY),
                     .x1 = x + w + f.current_s(kNewChipPadX),
                     .y1 = f.get_y(mid) + f.current_s((kNoteTextSize * kHalf) + kNewChipPadY)},
                    {.top = f.current_s(kMarkInset), .bottom = 0.0F}, get_col(accent()));
            state.colour = kGround;
        }
        draw_text(ctx.dl, state, f, {.x = x, .y = state_base}, word.c_str());
        label_right = x - f.current_s(kStateGap + kNewChipPadX);
    }
    Style label;
    label.face = Face::kBody;
    label.css = kLabelSize;
    if (row.goal == mirror::GoalMark::kWonThisRun) {
        label.colour = accent();
    } else if (is_won) {
        label.colour = kPaper;
    } else {
        label.colour = dark ? kMuted2 : kMuted;
    }
    if (selected > kVisibleThreshold) {
        label.colour = get_mix(label.colour, kPaper, selected);
    }
    const float label_base = datum(label, f, f.get_y(mid - (kLabelSize * kTextLineHeight * kHalf)), kTextLineHeight);
    const std::string text = fitted(label, f, row.label, label_right - f.get_x(lane.label_x));
    draw_text(ctx.dl, label, f, {.x = f.get_x(lane.label_x), .y = label_base}, text.c_str());
    if (row.struck) {
        // (round CAREERUI: THPS4's VIEW GOALS struck a won goal through - its goal_line)
        const float line_y = f.get_y(mid) - f.current_s(1.0F);
        const float line_right = f.get_x(lane.label_x) + get_measure(label, f, text.c_str());
        ctx.dl->AddRectFilled(ImVec2(f.get_x(lane.label_x), line_y), ImVec2(line_right, line_y + f.current_s(2.0F)),
                              get_col(label.colour));
    }
}

// --- a competition's screens (round C3COMP) ---

constexpr float kNotesNameScale = 0.5F; // (round CAREERUI: the big name beside a career's notes)
constexpr float kJudgeTileW = 64.0F;
constexpr float kJudgeTileH = 64.0F;
constexpr float kJudgeTileGap = 18.0F;
constexpr float kJudgeScoreSize = 40.0F;
constexpr float kJudgeNumberGap = 8.0F;
constexpr float kCompScoreSize = 96.0F;
constexpr float kPlaceSize = 150.0F;
constexpr float kMedalSize = 40.0F;
constexpr float kSectionGap = 34.0F;
constexpr float kStandRowH = 44.0F;
constexpr float kStandRankX = 56.0F;
constexpr float kStandNameX = 104.0F;
constexpr float kYouChipPadX = 6.0F;
constexpr float kYouChipPadY = 3.0F;

// 1st, 2nd, 3rd, 4th ...
std::string ordinal(int place)
{
    const char* suffix = "th";
    if (place == 1) {
        suffix = "st";
    } else if (place == 2) {
        suffix = "nd";
    } else if (place == 3) {
        suffix = "rd";
    }
    return std::to_string(place) + suffix;
}

const char* medal_words(int place)
{
    switch (place) {
    case 1:
        return text_tools::kCompetitionGold;
    case 2:
        return text_tools::kCompetitionSilver;
    case 3:
        return text_tools::kCompetitionBronze;
    default:
        return text_tools::kCompetitionNoMedal;
    }
}

// One row of the standings: the rank, the name (the player's yellow, with a YOU chip), the points on the right.
void standing_row(Ctx& ctx, const mirror::Row& row, int rank, float top)
{
    const TickCycle& f = *ctx.f;
    const float mid = top + (kStandRowH * kHalf);
    if (row.player) {
        ctx.dl->AddRectFilled(ImVec2(f.get_x(kColumnLeft), f.get_y(top + kBandInset)),
                              ImVec2(f.get_x(kListRight), f.get_y(top + kStandRowH - kBandInset)),
                              get_col(kPaper, kBandAlpha));
        ctx.dl->AddRectFilled(ImVec2(f.get_x(kColumnLeft), f.get_y(top + kBandInset)),
                              ImVec2(f.get_x(kColumnLeft + kSelectBarW), f.get_y(top + kStandRowH - kBandInset)),
                              get_col(accent()));
    }
    Style num = mono12(rank <= 3 ? accent() : kMuted2, false);
    draw_text(ctx.dl, num, f,
              {.x = f.get_x(kStandRankX),
               .y = datum(num, f, f.get_y(mid - (kNoteTextSize * kTextLineHeight * kHalf)), kTextLineHeight)},
              pad2(rank).c_str());
    Style points = mono12(row.player ? accent() : kMuted);
    const float points_w = get_measure(points, f, row.value.c_str());
    draw_text(ctx.dl, points, f,
              {.x = f.get_x(kListRight) - points_w,
               .y = datum(points, f, f.get_y(mid - (kNoteTextSize * kTextLineHeight * kHalf)), kTextLineHeight)},
              row.value.c_str());
    Style label;
    label.face = Face::kBody;
    label.css = kLabelSize;
    label.colour = row.player ? accent() : kPaper;
    const float label_base = datum(label, f, f.get_y(mid - (kLabelSize * kTextLineHeight * kHalf)), kTextLineHeight);
    float label_right = f.get_x(kListRight) - points_w - f.current_s(kStateGap);
    if (row.player) {
        Style you = mono12(kGround);
        const float you_w = get_measure(you, f, text_tools::kCompetitionYou);
        const float x = label_right - you_w - f.current_s(kYouChipPadX);
        get_cut(ctx.dl,
                {.x0 = x - f.current_s(kYouChipPadX),
                 .y0 = f.get_y(mid) - f.current_s((kNoteTextSize * kHalf) + kYouChipPadY),
                 .x1 = x + you_w + f.current_s(kYouChipPadX),
                 .y1 = f.get_y(mid) + f.current_s((kNoteTextSize * kHalf) + kYouChipPadY)},
                {.top = f.current_s(kMarkInset), .bottom = 0.0F}, get_col(accent()));
        draw_text(ctx.dl, you, f,
                  {.x = x, .y = datum(you, f, f.get_y(mid - (kNoteTextSize * kTextLineHeight * kHalf)), kTextLineHeight)},
                  text_tools::kCompetitionYou);
        label_right = x - f.current_s(kStateGap);
    }
    const std::string text = fitted(label, f, row.label, label_right - f.get_x(kStandNameX));
    draw_text(ctx.dl, label, f, {.x = f.get_x(kStandNameX), .y = label_base}, text.c_str());
}

// The five judges' scores in a row of tiles over their numbers: the three that count yellow, the two dropped dim.
// Returns the top of what it drew.
float judge_tiles(Ctx& ctx, const mirror::View& v, float bottom)
{
    const TickCycle& f = *ctx.f;
    Style number = mono12(kMuted2);
    const float numbers_top = bottom - (kNoteTextSize * kTextLineHeight);
    const float tiles_bottom = numbers_top - kJudgeNumberGap;
    const float tiles_top = tiles_bottom - kJudgeTileH;
    for (size_t i = 0; i < v.comp_judges_.size(); ++i) {
        const auto& [score, counts] = core::at(v.comp_judges_, i);
        const float left = kSideLeft + (static_cast<float>(i) * (kJudgeTileW + kJudgeTileGap));
        const maths::Rect tile{.x0 = f.get_x(left),
                               .y0 = f.get_y(tiles_top),
                               .x1 = f.get_x(left + kJudgeTileW),
                               .y1 = f.get_y(tiles_bottom)};
        const Slant slant{.top = f.current_s(kMarkInset * 2.0F), .bottom = f.current_s(kMarkInset * 2.0F)};
        get_cut(ctx.dl, tile, slant, get_col(counts ? accent() : kRule));
        Style big;
        big.face = Face::kDisplay;
        big.css = kJudgeScoreSize;
        big.upper = true;
        big.colour = counts ? kGround : kMuted2;
        const std::string text = std::to_string(score);
        const float w = get_measure(big, f, text.c_str());
        draw_text(ctx.dl, big, f,
                  {.x = ((tile.x0 + tile.x1) * kHalf) - (w * kHalf),
                   .y = datum(big, f, f.get_y(tiles_top + ((kJudgeTileH - kJudgeScoreSize) * kHalf)), 1.0F)},
                  text.c_str());
        const std::string label = std::to_string(i + 1);
        const float lw = get_measure(number, f, label.c_str());
        draw_text(ctx.dl, number, f,
                  {.x = ((tile.x0 + tile.x1) * kHalf) - (lw * kHalf), .y = datum(number, f, f.get_y(numbers_top), kTextLineHeight)},
                  label.c_str());
    }
    get_kicker(ctx, text_tools::kCompetitionJudges, {.x = kSideLeft, .y = tiles_top - kKickerGap}, {.colour = kMuted});
    return tiles_top - kKickerGap - kNoteTextSize;
}

} // namespace
namespace internal {

// The goals screen (Kind::Goals): on a panel on the left, the level's goals - each with its state mark, its
// words and its state (DONE, NEW for one won this run, LOCKED) or its reward -; on the right the level's name big, the
// count won (5/9) over a bar, the kicker (GOALS, RUN OVER at the end of a run); the hints along the foot. The game
// behind, dimmed, in a level. The keys are the game's own (the screen's pad handlers, the story list's menu).
// Hits: Back (the header's arrow; at the end of a run its Continue hint too) and the story list's rows (Item).
void goals_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height, float* scroll)
{
    const mirror::View& v = tracker.get_shown();
    const TickCycle& f = *ctx.f;
    // (round SHOPCAM3, D-116) The screen's focus on the right (THPS4's level select frames the focused level's taxi sign
    // right of centre - Extras::focus_side_): the right kept clear - the side column under the list, on its panel: the
    // notes under the list in two columns (the skater and the row's; the career's), the figures at the foot over the
    // hints; no big count (the header carries it), no name block.
    const bool stacked = v.goals_career_ && ctx.extras != nullptr && ctx.extras->focus_side_ > 0;
    const float list_bottom = stacked ? kStackedListBottom : kListBottom;
    const float side_left = stacked ? kColumnLeft : kSideLeft;
    const float side_right = stacked ? kListRight : kSideRight;
    ctx.dl->AddRectFilled(ImVec2(0.0F, 0.0F), ImVec2(window_width, window_height),
                          v.over_game_ ? get_col(kGround, kPauseGroundDim) : get_col(kGround));
    ctx.dl->AddRectFilled(ImVec2(0.0F, 0.0F), ImVec2(f.get_x(kPanelRight), window_height),
                          get_col(kGround, kPanelAlpha));
    ctx.dl->AddRectFilledMultiColor(ImVec2(f.get_x(kPanelRight), 0.0F),
                                    ImVec2(f.get_x(kPanelRight + kPanelFeather), window_height),
                                    get_col(kGround, kPanelAlpha), get_col(kGround, 0.0F), get_col(kGround, 0.0F),
                                    get_col(kGround, kPanelAlpha));
    // (round CAREERUI: a screen of its own words - the shop's - its header, no count)
    const bool own_kicker = !v.goals_kicker_.empty();
    // (round T4GOALS4: nor a career's list whose game counted none - THPS4's VIEW GOALS)
    const std::string count = own_kicker || v.goals_uncounted_
                                  ? std::string()
                                  : std::to_string(v.goals_won_) + "/" + std::to_string(v.goals_total_);
    const char* header = own_kicker           ? v.goals_kicker_.c_str()
                         : v.goals_career_     ? text_tools::kCareerKicker
                         : v.goals_progress_   ? text_tools::kProgressKicker
                                               : text_tools::kGoalsKicker;
    const float rule = get_header(ctx, {.x = kListRight, .y = 40.0F}, header, true, count.c_str());

    // The list (scrolled to keep the selected row in view). (round CAREERUI2) A career's level list with its game's
    // career menu rows (Row::action - from the first on) has them in a lane of their own beside the levels, under their
    // kicker; the order the keys walk stays the menu's (the levels, then the lane beside them, top to bottom).
    const int row_count = static_cast<int>(v.rows.size());
    const float list_top = rule + 20.0F;
    const int split = mirror::lane_split(v); // (round CAREERFE: the keys' Left / Right read the same lanes)
    const bool lanes = split < row_count;
    const Lane levels_lane = lanes ? Lane{.left = kColumnLeft, .mark_x = kMarkX, .label_x = kLabelX, .right = kLevelsRight}
                                   : kWholeLane;
    const Lane actions_lane{.left = kActionsLeft,
                            .mark_x = kActionsLeft,
                            .label_x = kActionsLeft + kActionsLabelInset,
                            .right = kListRight};
    // One lane's rows [from, to) from `top` down, scrolled by `scroll_at` (null: not scrolled).
    const auto draw_lane = [&](int from, int to, float top_y, const Lane& lane, float* scroll_at) {
        const int count = to - from;
        const float row_h =
            std::clamp((list_bottom - top_y) / static_cast<float>(std::max(count, 1)), kRowMin, kRowMax);
        const int fit = std::max(1, static_cast<int>((list_bottom - top_y) / row_h));
        float first = scroll_at ? *scroll_at : 0.0F;
        if (v.selected >= from && v.selected < to) {
            const auto at = static_cast<float>(v.selected - from);
            first = std::clamp(first, at - static_cast<float>(fit) + 1.0F, at);
        }
        first = std::clamp(first, 0.0F, static_cast<float>(std::max(0, count - fit)));
        if (scroll_at) {
            *scroll_at = first;
        }
        ctx.dl->PushClipRect(ImVec2(f.get_x(lane.left), f.get_y(top_y - kListClipAbove)),
                             ImVec2(f.get_x(lane.right + (kPanelRight - kListRight)), f.get_y(list_bottom + kListClipBelow)),
                             true);
        for (int i = from; i < to; ++i) {
            const float top = top_y + ((static_cast<float>(i - from) - first) * row_h);
            if (top < top_y - row_h || top > list_bottom) {
                continue;
            }
            const mirror::Row& row = core::at(v.rows, i);
            const float selected = i == v.selected ? std::max(tracker.row_amount(i), 0.35F) : tracker.row_amount(i);
            const bool marked = !(v.goals_progress_ && row.goal == mirror::GoalMark::kNone) && !row.heading;
            goal_row(ctx, row, marked, top, row_h, v.selected >= 0 ? selected : 0.0F, lane);
            if (row.index >= 0 && row.focusable && top >= top_y - 1.0F && top + row_h <= list_bottom + 1.0F) {
                ctx.get_hit(Hit::Kind::kItem, i, lane.left, top, lane.right, top + row_h);
            }
        }
        ctx.dl->PopClipRect();
    };
    draw_lane(0, split, list_top, levels_lane, scroll);
    if (lanes) {
        get_kicker(ctx, text_tools::kCareerActionsKicker, {.x = kActionsLeft, .y = list_top + kNoteTextSize},
                   {.colour = kMuted});
        draw_lane(split, row_count, list_top + kActionsKickerRoom, actions_lane, nullptr);
    }
    if (row_count == 0) {
        Style none = mono12(kMuted2);
        draw_text(ctx.dl, none, f, {.x = f.get_x(kLabelX), .y = datum(none, f, f.get_y(list_top + 8.0F), 1.3F)},
                  v.goals_progress_ ? text_tools::kProgressNone : text_tools::kGoalsNone);
    }

    // The foot: the hints (the story's list: play, the lists, back; else the one key that goes on).
    std::vector<std::string> hints;
    if (v.goals_end_run_) {
        hints.emplace_back(text_tools::kHintContinue);
    } else if (v.goals_career_) {
        if (v.selected >= 0) {
            const mirror::Row& chosen = core::at(v.rows, v.selected);
            if (!chosen.chooses) {
                // (a row whose key does nothing - a closed level, a GAME PROGRESS row: no key hint)
            } else if (chosen.goal != mirror::GoalMark::kLocked) {
                if (chosen.focusable) {
                    hints.emplace_back(v.goals_select_hint_ ? text_tools::kHintSelect : text_tools::kHintPlayGoal);
                }
            } else if (chosen.focusable) {
                hints.emplace_back(chosen.cost_is_cash ? text_tools::kHintBuy : text_tools::kHintUnlock);
            }
        }
        hints.emplace_back(text_tools::kHintBack);
    } else if (v.goals_progress_) {
        hints.emplace_back(text_tools::kHintBack); // (round CAREERUI: GAME PROGRESS' rows choose nothing)
    } else if (v.selected >= 0) {
        hints.emplace_back(text_tools::kHintPlayGoal);
        hints.emplace_back(text_tools::kHintGoalList);
        hints.emplace_back(text_tools::kHintBack);
    } else {
        hints.emplace_back(text_tools::kHintBack);
    }
    std::vector<std::pair<float, float>> spans;
    float bottom = get_hints(ctx, hints, {.left = side_left, .right = side_right}, kHintsBottom, &spans) - kCountGap;
    if (v.goals_end_run_ && !spans.empty()) {
        ctx.get_hit(Hit::Kind::kBack, 0, spans.front().first - 8.0F, kHintsBottom - 24.0F, spans.front().second + 8.0F,
                    kHintsBottom + 4.0F);
    }

    // The right: the count over its bar, the level's name, the kicker.
    if (v.goals_total_ > 0 && !v.goals_uncounted_ && !stacked) {
        const float bar_top = bottom - kProgressHeight;
        const float share = static_cast<float>(v.goals_won_) / static_cast<float>(v.goals_total_);
        ctx.dl->AddRectFilled(ImVec2(f.get_x(kSideLeft), f.get_y(bar_top)),
                              ImVec2(f.get_x(kSideRight), f.get_y(bottom)), get_col(kRule));
        if (share > 0.0F) {
            ctx.dl->AddRectFilled(ImVec2(f.get_x(kSideLeft), f.get_y(bar_top)),
                                  ImVec2(f.get_x(kSideLeft + ((kSideRight - kSideLeft) * share)), f.get_y(bottom)),
                                  get_col(accent()));
        }
        Style big;
        big.face = Face::kDisplay;
        big.css = kCountSize;
        big.upper = true; // (the display face has capitals only)
        big.colour = v.goals_won_ > 0 ? accent() : kMuted2;
        const float count_top = bar_top - kProgressGap - (kCountSize * kCountLineHeight);
        const std::string won_text = std::to_string(v.goals_won_);
        draw_text(ctx.dl, big, f,
                  {.x = f.get_x(kSideLeft), .y = datum(big, f, f.get_y(count_top), kCountLineHeight)},
                  won_text.c_str());
        Style of = big;
        of.colour = kMuted2;
        of.css = kCountOfSize;
        const float won_w = get_measure(big, f, won_text.c_str());
        const std::string total_text = "/" + std::to_string(v.goals_total_) + " " + text_tools::kGoalsDone;
        draw_text(ctx.dl, of, f,
                  {.x = f.get_x(kSideLeft) + won_w + f.current_s(6.0F),
                   .y = datum(big, f, f.get_y(count_top), kCountLineHeight)},
                  total_text.c_str());
        bottom = count_top - kCountKickerGap;
    }
    if (!v.career_figures_.empty()) {
        // A career's figures (PRO PTS, CASH): each a small label over its value, side by side over the count.
        bottom -= kCountGap * kHalf;
        const float value_top = bottom - (kFigureSize * kCountLineHeight);
        float left = side_left;
        for (const auto& [label, value] : v.career_figures_) {
            Style big;
            big.face = Face::kDisplay;
            big.css = kFigureSize;
            big.upper = true;
            big.colour = kPaper;
            draw_text(ctx.dl, big, f, {.x = f.get_x(left), .y = datum(big, f, f.get_y(value_top), kCountLineHeight)},
                      value.c_str());
            get_kicker(ctx, label, {.x = left, .y = value_top - kKickerGap}, {.colour = kMuted});
            const Style label_style = mono12(kMuted);
            const float unit = f.get_x(1.0F) - f.get_x(0.0F);
            left += std::max(get_measure(big, f, value.c_str()), get_measure(label_style, f, label.c_str())) / unit +
                    kFigureGap;
        }
        bottom = value_top - kKickerGap - kNoteTextSize - kCountKickerGap;
    }
    // (round CAREERUI) a ported career's notes at the top of the right column: the skater, the selected row's notes,
    // then the screen's own - the name below them smaller, so that they have the room
    const bool has_notes = !v.career_skater_.empty() || !v.career_notes_.empty() ||
                           (v.selected >= 0 && !core::at(v.rows, v.selected).notes.empty());
    // (round CAREERUI2) A ported career's own screens - its level list, its GAME PROGRESS (goals_progress_) - are
    // titled with the career's name: the header says which screen, the career is the one being played - no name block
    // (kicker and name) on the right; the notes go down to the figures.
    const bool name_block = !v.goals_progress_ && !stacked;
    float name_top = bottom + kKickerGap + 44.0F;
    if (name_block) {
        const float name_size = has_notes ? kLevelNameSize * kNotesNameScale : kLevelNameSize;
        name_top = big_name(ctx, v.title, name_size, {.left = side_left, .right = side_right}, bottom,
                            {.amount = 0.0F, .colour = accent()});
    }
    if (has_notes) {
        std::vector<mirror::Note> notes;
        if (v.selected >= 0) {
            notes = core::at(v.rows, v.selected).notes;
        }
        notes.insert(notes.end(), v.career_notes_.begin(), v.career_notes_.end());
        if (stacked) {
            const maths::Vec2 span{.x = list_bottom + kNotesTop, .y = bottom};
            std::vector<mirror::Note> row_notes;
            if (v.selected >= 0) {
                row_notes = core::at(v.rows, v.selected).notes;
            }
            career_notes(ctx, v.career_skater_, row_notes, {.left = kColumnLeft, .right = kStackedNotesSplit - 16.0F},
                         span);
            career_notes(ctx, "", v.career_notes_, {.left = kStackedNotesSplit + 16.0F, .right = kListRight}, span);
        } else {
            career_notes(ctx, v.career_skater_, notes, {.left = side_left, .right = side_right},
                         {.x = rule + kNotesTop, .y = name_top - kKickerGap - 44.0F});
        }
    }
    if (!name_block) {
        return;
    }
    std::string kicker = !v.goals_kicker_.empty() ? v.goals_kicker_
                         : v.goals_career_       ? std::string(text_tools::kCareerKicker)
                                                 : std::string(text_tools::kGoalsKicker);
    if (v.goals_end_run_) {
        kicker += std::string(" \xE2\x80\x94 ") + text_tools::kGoalsEndRun;
    }
    get_kicker(ctx, kicker, {.x = side_left, .y = name_top - kKickerGap}, {.colour = accent()});
}


// A competition's screen (Kind::Competition): on the left panel the standings - each skater's rank, name and points
// (the best two heats so far), the player's row marked -; on the right the level's name big, and either the heat's
// judges (five tiles, the three that count yellow) over the run's score, or the final results - the place big and its
// medal. The kicker says which heat (or the final results); the one hint goes on (the original's speech box takes the
// pad). The game behind, dimmed.
void competition_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height)
{
    const mirror::View& v = tracker.get_shown();
    const TickCycle& f = *ctx.f;
    ctx.dl->AddRectFilled(ImVec2(0.0F, 0.0F), ImVec2(window_width, window_height), get_col(kGround, kPauseGroundDim));
    ctx.dl->AddRectFilled(ImVec2(0.0F, 0.0F), ImVec2(f.get_x(kPanelRight), window_height),
                          get_col(kGround, kPanelAlpha));
    ctx.dl->AddRectFilledMultiColor(ImVec2(f.get_x(kPanelRight), 0.0F),
                                    ImVec2(f.get_x(kPanelRight + kPanelFeather), window_height),
                                    get_col(kGround, kPanelAlpha), get_col(kGround, 0.0F), get_col(kGround, 0.0F),
                                    get_col(kGround, kPanelAlpha));
    const char* after = v.comp_heat_ <= 1 ? text_tools::kCompetitionAfterOne : text_tools::kCompetitionAfterTwo;
    const float rule = get_header(ctx, {.x = kListRight, .y = 40.0F}, text_tools::kCompetitionStandings, false, after);
    const float list_top = rule + 20.0F;
    for (size_t i = 0; i < v.rows.size(); ++i) {
        standing_row(ctx, core::at(v.rows, i), static_cast<int>(i) + 1, list_top + (static_cast<float>(i) * kStandRowH));
    }

    const std::vector<std::string> hints = {text_tools::kHintContinue};
    float bottom = get_hints(ctx, hints, {.left = kSideLeft, .right = kSideRight}, kHintsBottom) - kCountGap;
    std::string kicker = text_tools::kCompetitionKicker;
    if (v.comp_final_) {
        // The final results: the place big (yellow with a medal), the medal's words under it.
        Style medal = mono12(v.comp_place_ >= 1 && v.comp_place_ <= 3 ? accent() : kMuted, false);
        medal.face = Face::kBody;
        medal.css = kMedalSize * kHalf;
        const float medal_top = bottom - (medal.css * kTextLineHeight);
        draw_text(ctx.dl, medal, f, {.x = f.get_x(kSideLeft), .y = datum(medal, f, f.get_y(medal_top), kTextLineHeight)},
                  medal_words(v.comp_place_));
        Style big;
        big.face = Face::kDisplay;
        big.css = kPlaceSize;
        big.upper = true;
        big.colour = v.comp_place_ >= 1 && v.comp_place_ <= 3 ? accent() : kMuted2;
        const float place_top = medal_top - kProgressGap - (kPlaceSize * kCountLineHeight);
        const std::string place = v.comp_place_ > 0 ? ordinal(v.comp_place_) : "-";
        draw_text(ctx.dl, big, f, {.x = f.get_x(kSideLeft), .y = datum(big, f, f.get_y(place_top), kCountLineHeight)},
                  place.c_str());
        Style of = big;
        of.colour = kMuted2;
        of.css = kPlaceSize * kHalf * kHalf;
        draw_text(ctx.dl, of, f,
                  {.x = f.get_x(kSideLeft) + get_measure(big, f, place.c_str()) + f.current_s(8.0F),
                   .y = datum(big, f, f.get_y(place_top), kCountLineHeight)},
                  text_tools::kCompetitionPlace);
        bottom = place_top - kCountKickerGap;
        kicker += std::string(" \xE2\x80\x94 ") + text_tools::kCompetitionFinal;
    } else {
        // A heat's results: the run's score big, the judges' tiles over it.
        Style big;
        big.face = Face::kDisplay;
        big.css = kCompScoreSize;
        big.upper = true;
        big.colour = accent();
        const float score_top = bottom - (kCompScoreSize * kCountLineHeight);
        const std::string score = std::to_string(v.comp_points_);
        draw_text(ctx.dl, big, f, {.x = f.get_x(kSideLeft), .y = datum(big, f, f.get_y(score_top), kCountLineHeight)},
                  score.c_str());
        Style of = big;
        of.colour = kMuted2;
        of.css = kCompScoreSize * kHalf * kHalf;
        draw_text(ctx.dl, of, f,
                  {.x = f.get_x(kSideLeft) + get_measure(big, f, score.c_str()) + f.current_s(8.0F),
                   .y = datum(big, f, f.get_y(score_top), kCountLineHeight)},
                  text_tools::kCompetitionScore);
        bottom = judge_tiles(ctx, v, score_top - kSectionGap) - kCountKickerGap;
        kicker += std::string(" \xE2\x80\x94 ") + text_tools::kCompetitionHeat + " " + std::to_string(v.comp_heat_) +
                  " " + text_tools::kCompetitionOf + " 3";
    }
    const float name_top = big_name(ctx, v.title, kLevelNameSize, {.left = kSideLeft, .right = kSideRight}, bottom,
                                    {.amount = 0.0F, .colour = accent()});
    get_kicker(ctx, kicker, {.x = kSideLeft, .y = name_top - kKickerGap}, {.colour = accent()});
}

// --- a ported career's statistics and level records (round T3CEND2) ---

namespace {
constexpr float kRecordRowH = 34.0F;
constexpr float kRecordSectionGap = 22.0F;
constexpr float kRecordKickerRoom = 22.0F;
constexpr float kRecordInitialsW = 64.0F; // (the initials' column before a value)
constexpr float kRecordSplit = 384.0F;    // the two tables: kColumnLeft .. this - 12, this + 12 .. kListRight
constexpr float kRecordTricksSize = 15.0F;
constexpr int kRecordTricksLines = 6; // (THPS3's six lines of the best combo's tricks: texts 7-12)

struct RecordLane {
    float left;
    float right;
    bool ranked; // (a table's row: its rank in the mono face)
};

// One row: a band and the accent when the run made it (with a NEW chip), its label, its initials before its value.
void record_row(Ctx& ctx, const mirror::RecordRow& row, RecordLane lane, float top, bool initials)
{
    const TickCycle& f = *ctx.f;
    const float mid = top + (kRecordRowH * kHalf);
    const float small_top = mid - (kNoteTextSize * kTextLineHeight * kHalf);
    if (row.fresh) {
        ctx.dl->AddRectFilled(ImVec2(f.get_x(lane.left), f.get_y(top + kBandInset)),
                              ImVec2(f.get_x(lane.right), f.get_y(top + kRecordRowH - kBandInset)), get_col(kPaper, kBandAlpha));
        ctx.dl->AddRectFilled(ImVec2(f.get_x(lane.left), f.get_y(top + kBandInset)),
                              ImVec2(f.get_x(lane.left + kSelectBarW), f.get_y(top + kRecordRowH - kBandInset)),
                              get_col(accent()));
    }
    const float text_left = lane.left + kStandRankX - kColumnLeft;
    Style value = mono12(row.fresh ? accent() : kMuted);
    const float value_w = get_measure(value, f, row.value.c_str());
    draw_text(ctx.dl, value, f, {.x = f.get_x(lane.right) - value_w, .y = datum(value, f, f.get_y(small_top), kTextLineHeight)},
              row.value.c_str());
    float right = f.get_x(lane.right) - value_w - f.current_s(kStateGap);
    if (initials) {
        Style mark = mono12(row.fresh ? accent() : kPaper, false);
        const float x = right - f.current_s(kRecordInitialsW) + f.current_s(kStateGap);
        draw_text(ctx.dl, mark, f, {.x = x, .y = datum(mark, f, f.get_y(small_top), kTextLineHeight)},
                  mirror::clean_text(row.initials).c_str());
        right = x - f.current_s(kStateGap);
    }
    if (row.fresh) {
        Style chip = mono12(kGround);
        const float chip_w = get_measure(chip, f, text_tools::kRecordsNew);
        const float x = right - chip_w - f.current_s(kYouChipPadX);
        get_cut(ctx.dl,
                {.x0 = x - f.current_s(kYouChipPadX),
                 .y0 = f.get_y(mid) - f.current_s((kNoteTextSize * kHalf) + kYouChipPadY),
                 .x1 = x + chip_w + f.current_s(kYouChipPadX),
                 .y1 = f.get_y(mid) + f.current_s((kNoteTextSize * kHalf) + kYouChipPadY)},
                {.top = f.current_s(kMarkInset), .bottom = 0.0F}, get_col(accent()));
        draw_text(ctx.dl, chip, f, {.x = x, .y = datum(chip, f, f.get_y(small_top), kTextLineHeight)}, text_tools::kRecordsNew);
        right = x - f.current_s(kStateGap);
    }
    Style label;
    label.face = lane.ranked ? Face::kMono : Face::kBody;
    label.css = lane.ranked ? kNoteTextSize : kLabelSize;
    label.colour = row.fresh ? accent() : (lane.ranked ? kMuted2 : kPaper);
    const float label_size = lane.ranked ? kNoteTextSize : kLabelSize;
    const float label_base = datum(label, f, f.get_y(mid - (label_size * kTextLineHeight * kHalf)), kTextLineHeight);
    const std::string text = fitted(label, f, row.label, right - f.get_x(text_left));
    draw_text(ctx.dl, label, f, {.x = f.get_x(text_left), .y = label_base}, text.c_str());
}

// A table under its kicker; the y below its last row.
float record_table(Ctx& ctx, const char* kicker, const std::vector<mirror::RecordRow>& rows, RecordLane lane, float top,
                   bool initials)
{
    get_kicker(ctx, kicker, {.x = lane.left, .y = top}, {.colour = kMuted});
    float y = top + kRecordKickerRoom;
    for (const mirror::RecordRow& row : rows) {
        record_row(ctx, row, lane, y, initials);
        y += kRecordRowH;
    }
    return y;
}
} // namespace

void records_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height)
{
    const mirror::View& v = tracker.get_shown();
    const mirror::RecordsPanel& p = v.records_;
    const TickCycle& f = *ctx.f;
    ctx.dl->AddRectFilled(ImVec2(0.0F, 0.0F), ImVec2(window_width, window_height), get_col(kGround, kPauseGroundDim));
    ctx.dl->AddRectFilled(ImVec2(0.0F, 0.0F), ImVec2(f.get_x(kPanelRight), window_height), get_col(kGround, kPanelAlpha));
    ctx.dl->AddRectFilledMultiColor(ImVec2(f.get_x(kPanelRight), 0.0F),
                                    ImVec2(f.get_x(kPanelRight + kPanelFeather), window_height),
                                    get_col(kGround, kPanelAlpha), get_col(kGround, 0.0F), get_col(kGround, 0.0F),
                                    get_col(kGround, kPanelAlpha));
    const char* heading = p.level_records ? text_tools::kRecordsLevel : text_tools::kRecordsStatistics;
    const float rule = get_header(ctx, {.x = kListRight, .y = 40.0F}, heading, false, nullptr);
    float y = rule + 20.0F;
    const RecordLane whole{.left = kColumnLeft, .right = kListRight, .ranked = false};
    if (p.level_records) {
        // (records_display: the high scores beside the best combos, then the four longest)
        const RecordLane left{.left = kColumnLeft, .right = kRecordSplit - 12.0F, .ranked = true};
        const RecordLane right{.left = kRecordSplit + 12.0F, .right = kListRight, .ranked = true};
        const float below_left = record_table(ctx, text_tools::kRecordsHighScores, p.high_scores, left, y, true);
        const float below_right = record_table(ctx, text_tools::kRecordsBestCombos, p.best_combos, right, y, true);
        y = std::max(below_left, below_right) + kRecordSectionGap;
        for (const mirror::RecordRow& row : p.longest) {
            record_row(ctx, row, whole, y, true);
            y += kRecordRowH;
        }
    } else {
        // (statistics_display: the run's lines, then its best combo's tricks)
        for (const mirror::RecordRow& row : p.statistics) {
            record_row(ctx, row, whole, y, false);
            y += kRecordRowH;
        }
        if (!p.best_combo_tricks.empty()) {
            y += kRecordSectionGap;
            get_kicker(ctx, text_tools::kRecordsBestCombo, {.x = kColumnLeft, .y = y}, {.colour = kMuted});
            y += kRecordKickerRoom;
            std::string tricks;
            for (const std::string& trick : p.best_combo_tricks) {
                tricks += trick;
            }
            Style body;
            body.face = Face::kBody;
            body.css = kRecordTricksSize;
            body.colour = kPaper;
            std::vector<std::string> lines =
                get_wrap(body, f, mirror::clean_text(tricks), f.current_s(kListRight - kStandRankX));
            if (lines.size() > static_cast<std::size_t>(kRecordTricksLines)) {
                lines.resize(kRecordTricksLines);
            }
            for (const std::string& line : lines) {
                draw_text(ctx.dl, body, f, {.x = f.get_x(kStandRankX), .y = datum(body, f, f.get_y(y), kTextLineHeight)},
                          line.c_str());
                y += kRecordTricksSize * kTextLineHeight;
            }
        }
    }
    // (the CONTINUE: the dialog's choice - the hint, clickable)
    std::vector<std::pair<float, float>> spans;
    const std::vector<std::string> hints = {text_tools::kHintContinue};
    float bottom = get_hints(ctx, hints, {.left = kSideLeft, .right = kSideRight}, kHintsBottom, &spans) - kCountGap;
    for (std::size_t i = 0; i < v.rows.size(); ++i) {
        if (core::at(v.rows, i).focusable && !spans.empty()) {
            ctx.get_hit(Hit::Kind::kItem, static_cast<int>(i), spans.front().first, kHintsBottom - 24.0F, spans.front().second,
                        kHintsBottom + 8.0F);
            break;
        }
    }
    const std::string name = p.level.empty() ? std::string(heading) : p.level;
    const float name_top = big_name(ctx, name, kLevelNameSize, {.left = kSideLeft, .right = kSideRight}, bottom,
                                    {.amount = 0.0F, .colour = accent()});
    get_kicker(ctx, heading, {.x = kSideLeft, .y = name_top - kKickerGap}, {.colour = accent()});
}
} // namespace internal
} // namespace frontend::new_frontend::paint

namespace frontend::new_frontend::paint::internal {
namespace {
// (round CAREERUI) the notes' measures (career_notes)
constexpr float kNoteNameSize = 34.0F;
constexpr float kNoteLineHeight = 0.95F;
constexpr float kNoteLine = 22.0F;
constexpr float kNoteLabels = 150.0F;
constexpr float kNoteGroupGap = 10.0F;

// `text` cut to fit `width` (window px) with an ellipsis.
std::string note_fitted(const Style& style, const TickCycle& frame, const std::string& text, float width)
{
    if (get_measure(style, frame, text.c_str()) <= width) {
        return text;
    }
    std::string out = text;
    while (!out.empty() && get_measure(style, frame, (out + "...").c_str()) > width) {
        out.pop_back();
    }
    return out + "...";
}
} // namespace

// (round CAREERUI) A ported career's notes in the right column, from design y `top` down to `bottom` at most: the
// skater the career is played with (a kicker over the name), then each note - its label in the mono labels' column, its
// words in the body face (the accent when done, struck through when struck), a word-less note a group's heading in the
// accent over a rule. Returns the y below the last.
float career_notes_height(const std::vector<mirror::Note>& notes)
{
    float height = 0.0F;
    for (const mirror::Note& note : notes) {
        height += kNoteLine + (note.text.empty() ? kNoteGroupGap : 0.0F);
    }
    return height;
}

float career_notes(Ctx& ctx, const std::string& skater, const std::vector<mirror::Note>& notes, Band band,
                   maths::Vec2 span)
{
    const TickCycle& f = *ctx.f;
    float y = span.x;
    const float bottom = span.y;
    if (!skater.empty()) {
        get_kicker(ctx, text_tools::kNotePlayingAs, {.x = band.left, .y = y + kNoteLine}, {.colour = kMuted});
        Style name;
        name.face = Face::kDisplay;
        name.css = kNoteNameSize;
        name.upper = true;
        name.colour = kPaper;
        y += kNoteLine;
        draw_text(ctx.dl, name, f, {.x = f.get_x(band.left), .y = datum(name, f, f.get_y(y), kNoteLineHeight)},
                  note_fitted(name, f, skater, f.current_s(band.right - band.left)).c_str());
        y += (kNoteNameSize * kNoteLineHeight) + kNoteGroupGap;
    }
    Style words;
    words.face = Face::kBody;
    words.css = kBodyTextSize;
    const Style label_style = mono12(kMuted);
    for (const mirror::Note& note : notes) {
        if (y + kNoteLine > bottom) {
            break;
        }
        if (note.text.empty()) {
            y += kNoteGroupGap;
            get_kicker(ctx, note.label, {.x = band.left, .y = y + kNoteLine - 6.0F}, {.colour = accent()});
            ctx.dl->AddRectFilled(ImVec2(f.get_x(band.left), f.get_y(y + kNoteLine - 1.0F)),
                                  ImVec2(f.get_x(band.right), f.get_y(y + kNoteLine)), get_col(kRule));
            y += kNoteLine;
            continue;
        }
        if (note.wide) {
            y = paragraphs(ctx, {note.text}, band, {.top = y, .lines = 3, .colour = kPaper}) + 6.0F;
            continue;
        }
        draw_text(ctx.dl, label_style, f,
                  {.x = f.get_x(band.left), .y = datum(label_style, f, f.get_y(y + 4.0F), 1.3F)},
                  note_fitted(label_style, f, note.label, f.current_s(kNoteLabels - 8.0F)).c_str());
        words.colour = note.done ? accent() : kPaper;
        const float left = band.left + kNoteLabels;
        const std::string shown = note_fitted(words, f, note.text, f.current_s(band.right - left));
        const float base = datum(words, f, f.get_y(y + 2.0F), 1.3F);
        draw_text(ctx.dl, words, f, {.x = f.get_x(left), .y = base}, shown.c_str());
        if (note.struck) {
            const float mid = f.get_y(y + 2.0F + (kBodyTextSize * 0.7F));
            ctx.dl->AddRectFilled(ImVec2(f.get_x(left), mid),
                                  ImVec2(f.get_x(left) + get_measure(words, f, shown.c_str()), mid + f.current_s(1.5F)),
                                  get_col(words.colour));
        }
        y += kNoteLine;
    }
    return y;
}

} // namespace frontend::new_frontend::paint::internal
