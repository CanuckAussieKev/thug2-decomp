// NOT ORIGINAL - the new front end's goals screen (round GOALSUI): a level's goals as the game's goal manager has them -
// classic mode's end-of-run list and VIEW GOALS, the story's VIEW GOALS list. See new_frontend_mirror.h (Kind::Goals).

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
constexpr float kNumberX = 56.0F;
constexpr float kMarkX = 96.0F;         // the state mark: a slanted block
constexpr float kMarkW = 22.0F;
constexpr float kMarkH = 14.0F;
constexpr float kMarkInset = 4.0F;
constexpr float kLabelX = 134.0F;
constexpr float kLabelSize = 19.0F;
constexpr float kStateGap = 18.0F;      // between a goal's words and its state word
constexpr float kBandInset = 3.0F;
constexpr float kBandAlpha = 0.07F;
constexpr float kSelectBarW = 4.0F;
constexpr float kNewChipPadX = 6.0F;
constexpr float kNewChipPadY = 3.0F;
constexpr float kSideLeft = 820.0F;
constexpr float kSideRight = 1232.0F;
constexpr float kCountSize = 96.0F;
constexpr float kCountLineHeight = 0.95F;
constexpr float kCountKickerGap = 10.0F;
constexpr float kCountGap = 36.0F;
constexpr float kLevelNameSize = 84.0F;
constexpr float kProgressHeight = 6.0F;
constexpr float kProgressGap = 18.0F;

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

// One goal's row: its number, its state mark (a slanted block: yellow won, outlined open, dark locked), its words, its
// state word (DONE, NEW on a yellow chip, LOCKED) or its reward on the right; the selected row (the story's list) a band
// and a yellow bar. (A career's GAME PROGRESS: a level's row has its goals won / listed - its value - in place of the
// state word unless it is LOCKED; a row without a mark - its points - has no number and no mark, number 0.)
void goal_row(Ctx& ctx, const mirror::Row& row, int number, float top, float row_h, float selected)
{
    const TickCycle& f = *ctx.f;
    const float mid = top + (row_h * kHalf);
    if (selected > kVisibleThreshold) {
        ctx.dl->AddRectFilled(ImVec2(f.get_x(kColumnLeft), f.get_y(top + kBandInset)),
                              ImVec2(f.get_x(kListRight), f.get_y(top + row_h - kBandInset)),
                              get_col(kPaper, kBandAlpha * selected));
        ctx.dl->AddRectFilled(ImVec2(f.get_x(kColumnLeft), f.get_y(top + kBandInset)),
                              ImVec2(f.get_x(kColumnLeft + kSelectBarW), f.get_y(top + row_h - kBandInset)),
                              get_col(Menu::kHouseYellow, selected));
    }
    const bool is_won = won(row.goal);
    const bool dark = row.goal == mirror::GoalMark::kLocked || row.goal == mirror::GoalMark::kUnseen;

    const bool marked = number > 0;
    if (marked) {
        Style num = mono12(kMuted2, false);
        const float num_base =
            datum(num, f, f.get_y(mid - (kNoteTextSize * kTextLineHeight * kHalf)), kTextLineHeight);
        draw_text(ctx.dl, num, f, {.x = f.get_x(kNumberX), .y = num_base}, pad2(number).c_str());
    }

    const maths::Rect mark{.x0 = f.get_x(kMarkX),
                           .y0 = f.get_y(mid - (kMarkH * kHalf)),
                           .x1 = f.get_x(kMarkX + kMarkW),
                           .y1 = f.get_y(mid + (kMarkH * kHalf))};
    const Slant slant{.top = f.current_s(kMarkInset), .bottom = f.current_s(kMarkInset)};
    if (!marked) {
        // (no mark)
    } else if (is_won) {
        get_cut(ctx.dl, mark, slant, get_col(Menu::kHouseYellow));
    } else {
        get_cut(ctx.dl, mark, slant, get_col(dark ? kRule : kMuted2));
        const float inner = f.current_s(2.0F);
        get_cut(ctx.dl, {.x0 = mark.x0 + inner, .y0 = mark.y0 + inner, .x1 = mark.x1 - inner, .y1 = mark.y1 - inner},
                slant, get_col(kGround));
    }

    // The state word (or the reward) on the right, then the goal's words in what is left.
    Style state = mono12(is_won ? Menu::kHouseYellow : kMuted2);
    std::string word = state_word(row.goal);
    if (!row.value.empty() && row.goal != mirror::GoalMark::kLocked) {
        word = row.value;
        if (!is_won) {
            state.colour = kMuted;
        }
    } else if (word.empty() && row.reward > 0) {
        word = "+" + std::to_string(row.reward);
        state.colour = kMuted;
    }
    const float state_base = datum(state, f, f.get_y(mid - (kNoteTextSize * kTextLineHeight * kHalf)), kTextLineHeight);
    float label_right = f.get_x(kListRight);
    if (!word.empty()) {
        const float w = get_measure(state, f, word.c_str());
        const float x = f.get_x(kListRight) - w;
        if (row.goal == mirror::GoalMark::kWonThisRun) {
            // (NEW: dark words on a yellow chip)
            get_cut(ctx.dl,
                    {.x0 = x - f.current_s(kNewChipPadX),
                     .y0 = f.get_y(mid) - f.current_s((kNoteTextSize * kHalf) + kNewChipPadY),
                     .x1 = x + w + f.current_s(kNewChipPadX),
                     .y1 = f.get_y(mid) + f.current_s((kNoteTextSize * kHalf) + kNewChipPadY)},
                    {.top = f.current_s(kMarkInset), .bottom = 0.0F}, get_col(Menu::kHouseYellow));
            state.colour = kGround;
        }
        draw_text(ctx.dl, state, f, {.x = x, .y = state_base}, word.c_str());
        label_right = x - f.current_s(kStateGap + kNewChipPadX);
    }
    Style label;
    label.face = Face::kBody;
    label.css = kLabelSize;
    if (row.goal == mirror::GoalMark::kWonThisRun) {
        label.colour = Menu::kHouseYellow;
    } else if (is_won) {
        label.colour = kPaper;
    } else {
        label.colour = dark ? kMuted2 : kMuted;
    }
    if (selected > kVisibleThreshold) {
        label.colour = get_mix(label.colour, kPaper, selected);
    }
    const float label_base = datum(label, f, f.get_y(mid - (kLabelSize * kTextLineHeight * kHalf)), kTextLineHeight);
    const std::string text = fitted(label, f, row.label, label_right - f.get_x(kLabelX));
    draw_text(ctx.dl, label, f, {.x = f.get_x(kLabelX), .y = label_base}, text.c_str());
}

} // namespace
namespace internal {

// The goals screen (Kind::Goals): on a panel on the left, the level's goals - each numbered, with its state mark, its
// words and its state (DONE, NEW for one won this run, LOCKED) or its reward -; on the right the level's name big, the
// count won (5/9) over a bar, the kicker (GOALS, RUN OVER at the end of a run); the hints along the foot. The game
// behind, dimmed, in a level. The keys are the game's own (the screen's pad handlers, the story list's menu).
// Hits: Back (the header's arrow; at the end of a run its Continue hint too) and the story list's rows (Item).
void goals_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height, float* scroll)
{
    const mirror::View& v = tracker.get_shown();
    const TickCycle& f = *ctx.f;
    ctx.dl->AddRectFilled(ImVec2(0.0F, 0.0F), ImVec2(window_width, window_height),
                          v.over_game_ ? get_col(kGround, kPauseGroundDim) : get_col(kGround));
    ctx.dl->AddRectFilled(ImVec2(0.0F, 0.0F), ImVec2(f.get_x(kPanelRight), window_height),
                          get_col(kGround, kPanelAlpha));
    ctx.dl->AddRectFilledMultiColor(ImVec2(f.get_x(kPanelRight), 0.0F),
                                    ImVec2(f.get_x(kPanelRight + kPanelFeather), window_height),
                                    get_col(kGround, kPanelAlpha), get_col(kGround, 0.0F), get_col(kGround, 0.0F),
                                    get_col(kGround, kPanelAlpha));
    const std::string count = std::to_string(v.goals_won_) + "/" + std::to_string(v.goals_total_);
    const float rule = get_header(ctx, {.x = kListRight, .y = 40.0F},
                                  v.goals_progress_ ? text_tools::kProgressKicker : text_tools::kGoalsKicker, true,
                                  count.c_str());

    // The list (scrolled to keep the selected row in view).
    const int row_count = static_cast<int>(v.rows.size());
    const float list_top = rule + 20.0F;
    const float row_h =
        std::clamp((kListBottom - list_top) / static_cast<float>(std::max(row_count, 1)), kRowMin, kRowMax);
    const int fit = std::max(1, static_cast<int>((kListBottom - list_top) / row_h));
    float first = scroll ? *scroll : 0.0F;
    if (v.selected >= 0) {
        first = std::clamp(first, static_cast<float>(v.selected - fit + 1), static_cast<float>(v.selected));
    }
    first = std::clamp(first, 0.0F, static_cast<float>(std::max(0, row_count - fit)));
    if (scroll) {
        *scroll = first;
    }
    ctx.dl->PushClipRect(ImVec2(0.0F, f.get_y(list_top - kListClipAbove)),
                         ImVec2(f.get_x(kPanelRight), f.get_y(kListBottom + kListClipBelow)), true);
    for (int i = 0; i < row_count; ++i) {
        const float top = list_top + ((static_cast<float>(i) - first) * row_h);
        if (top < list_top - row_h || top > kListBottom) {
            continue;
        }
        const mirror::Row& row = core::at(v.rows, i);
        const float selected = i == v.selected ? std::max(tracker.row_amount(i), 0.35F) : tracker.row_amount(i);
        const int number = (v.goals_progress_ && row.goal == mirror::GoalMark::kNone) ? 0 : i + 1;
        goal_row(ctx, row, number, top, row_h, v.selected >= 0 ? selected : 0.0F);
        if (row.index >= 0 && row.focusable && top >= list_top - 1.0F && top + row_h <= kListBottom + 1.0F) {
            ctx.get_hit(Hit::Kind::kItem, i, kColumnLeft, top, kListRight, top + row_h);
        }
    }
    ctx.dl->PopClipRect();
    if (row_count == 0) {
        Style none = mono12(kMuted2);
        draw_text(ctx.dl, none, f, {.x = f.get_x(kLabelX), .y = datum(none, f, f.get_y(list_top + 8.0F), 1.3F)},
                  v.goals_progress_ ? text_tools::kProgressNone : text_tools::kGoalsNone);
    }

    // The foot: the hints (the story's list: play, the lists, back; else the one key that goes on).
    std::vector<std::string> hints;
    if (v.goals_end_run_) {
        hints.emplace_back(text_tools::kHintContinue);
    } else if (v.selected >= 0) {
        hints.emplace_back(text_tools::kHintPlayGoal);
        hints.emplace_back(text_tools::kHintGoalList);
        hints.emplace_back(text_tools::kHintBack);
    } else {
        hints.emplace_back(text_tools::kHintBack);
    }
    std::vector<std::pair<float, float>> spans;
    float bottom = get_hints(ctx, hints, {.left = kSideLeft, .right = kSideRight}, kHintsBottom, &spans) - kCountGap;
    if (v.goals_end_run_ && !spans.empty()) {
        ctx.get_hit(Hit::Kind::kBack, 0, spans.front().first - 8.0F, kHintsBottom - 24.0F, spans.front().second + 8.0F,
                    kHintsBottom + 4.0F);
    }

    // The right: the count over its bar, the level's name, the kicker.
    if (v.goals_total_ > 0) {
        const float bar_top = bottom - kProgressHeight;
        const float share = static_cast<float>(v.goals_won_) / static_cast<float>(v.goals_total_);
        ctx.dl->AddRectFilled(ImVec2(f.get_x(kSideLeft), f.get_y(bar_top)),
                              ImVec2(f.get_x(kSideRight), f.get_y(bottom)), get_col(kRule));
        if (share > 0.0F) {
            ctx.dl->AddRectFilled(ImVec2(f.get_x(kSideLeft), f.get_y(bar_top)),
                                  ImVec2(f.get_x(kSideLeft + ((kSideRight - kSideLeft) * share)), f.get_y(bottom)),
                                  get_col(Menu::kHouseYellow));
        }
        Style big;
        big.face = Face::kDisplay;
        big.css = kCountSize;
        big.upper = true; // (the display face has capitals only)
        big.colour = v.goals_won_ > 0 ? Menu::kHouseYellow : kMuted2;
        const float count_top = bar_top - kProgressGap - (kCountSize * kCountLineHeight);
        const std::string won_text = std::to_string(v.goals_won_);
        draw_text(ctx.dl, big, f,
                  {.x = f.get_x(kSideLeft), .y = datum(big, f, f.get_y(count_top), kCountLineHeight)},
                  won_text.c_str());
        Style of = big;
        of.colour = kMuted2;
        of.css = kCountSize * kHalf;
        const float won_w = get_measure(big, f, won_text.c_str());
        const std::string total_text = "/" + std::to_string(v.goals_total_) + " " + text_tools::kGoalsDone;
        draw_text(ctx.dl, of, f,
                  {.x = f.get_x(kSideLeft) + won_w + f.current_s(6.0F),
                   .y = datum(big, f, f.get_y(count_top), kCountLineHeight)},
                  total_text.c_str());
        bottom = count_top - kCountKickerGap;
    }
    const float name_top = big_name(ctx, v.title, kLevelNameSize, {.left = kSideLeft, .right = kSideRight}, bottom,
                                    {.amount = 0.0F, .colour = Menu::kHouseYellow});
    std::string kicker = v.goals_progress_ ? text_tools::kProgressKicker : text_tools::kGoalsKicker;
    if (v.goals_end_run_) {
        kicker += std::string(" \xE2\x80\x94 ") + text_tools::kGoalsEndRun;
    }
    get_kicker(ctx, kicker, {.x = kSideLeft, .y = name_top - kKickerGap}, {.colour = Menu::kHouseYellow});
}

} // namespace internal
} // namespace frontend::new_frontend::paint
