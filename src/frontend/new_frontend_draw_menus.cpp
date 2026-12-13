// NOT ORIGINAL - the new front end's item lists: the menu and pause lists, their rows' values and the keyboard
// screen (ours). See new_frontend_draw.h.

#include "frontend/new_frontend_draw.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <utility>
#include <array>
#include <vector>
#include "frontend/new_frontend_mirror.h"
#include "frontend/new_frontend_model.h"
#include "frontend/new_frontend_text.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "base/core/ints.h"
#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/maths/maths.h"
#include "base/maths/trig.h"
#include "frontend/new_frontend_draw_internal.h"

namespace frontend::new_frontend::paint {
// What the source file's anonymous namespace held that its pieces share (new_frontend_draw_internal.h): visible as it
// was. (In each piece, not the header: SF.7.)
using namespace internal;
} // namespace frontend::new_frontend::paint

namespace frontend::new_frontend::paint {
namespace {

constexpr float kChannelMax = 255.0F;

constexpr float kKeyTextSize = 20.0F;

constexpr float kTypedTextSize = 48.0F;

constexpr uint32_t kOpaqueBlack = 0xFF000000;

constexpr float kEditorGroundDim = 0.15F; // an editor's view shows through more
constexpr float kKeyboardGroundDim = 0.7F;

constexpr float kScrollMargin = 2.0F; // the rows left in view past the selection
constexpr float kRowFitSlack = 10.0F;
constexpr float kLabelValueGap = 24.0F;
constexpr float kListHintsGap = 12.0F;
constexpr float kDividerRuleGap = 6.0F; // a divider row's rule over the row's foot
constexpr float kDividerStickerRise = 34.0F; // (its sticker's top above the row's foot: it sits on the rule)
constexpr float kTagRaise = 0.12F; // a row's tag sits this fraction of the text size above its baseline

// A colour menu's slider track: the value a track without a colour starts at, a full turn of hue, the fill and the
// marker when the row is not the selected one, the outline.
constexpr float kDefaultTrackValue = 40.0F;
constexpr float kDegreesPerTurn = 360.0F;
constexpr uint32_t kTrackFillIdle = 0xFF8C8C86;
constexpr uint32_t kMarkerIdle = 0xFFE8E8E0;
constexpr float kTrackOutlineAlpha = 0.6F;
constexpr float kTrackMinWidth = 40.0F; // a track narrower than this is not drawn

// The item lists: how many rows still count as few enough for the big type (the menu list, the pause list), the text
// under the name, the colour swatch and its numbers, the selected item's value.
constexpr int kListBigRows = 6;
constexpr int kPauseBigRows = 7;
constexpr int kPlainTextLines = 10;
constexpr std::size_t kSwatchNumbersBuffer = 48;
// Edit Tricks' table: the combo column's width and the gap to the trick's, the headings' drop under the header rule
// and the gap under them, a row's height and its bar's inset, the list's foot; the trick's and the combo's text sizes;
// a combo's arrows, gaps and keys (padding, rise above the text, corners); an arrow's head, shaft and wings (shares of
// its size); the game dimmed behind.
constexpr float kComboColumn = 330.0F;
constexpr float kTrickColumnGap = 40.0F;
constexpr float kTricksHeadingDrop = 22.0F;
constexpr float kTricksListGap = 14.0F;
constexpr float kTricksRowHeight = 30.0F;
constexpr float kTricksBarInset = 2.0F;
constexpr float kTricksListBottom = 650.0F;
constexpr float kTricksNameSize = 18.0F;
constexpr float kComboTextSize = 13.0F;
constexpr float kComboArrow = 15.0F;
constexpr float kComboGap = 6.0F;
constexpr float kKeyPad = 5.0F;
constexpr float kKeyRise = 2.0F;
constexpr float kKeyRounding = 3.0F;
constexpr float kArrowHeadShare = 0.45F;
constexpr float kArrowShaftShare = 0.14F;
constexpr float kArrowWingShare = 0.55F;
constexpr float kTricksGroundDim = 0.82F;
constexpr float kSwatchNumbersX = 76.0F;
constexpr float kSwatchNumbersDrop = 8.0F;
constexpr float kSwatchGap = 12.0F;
constexpr float kSelectedValueGap = 12.0F;
constexpr float kResumeHitPad = 6.0F;

// The on-screen keyboard: the typed text, its cursor bar and rule, the keys' rows and their hit ids.
constexpr float kTypedTextDrop = 12.0F;
constexpr float kCursorTop = 58.0F;
constexpr float kCursorBottom = 62.0F;
constexpr float kCursorWidth = 22.0F;
constexpr float kEntryRuleThickness = 2.0F;
constexpr float kKeyRowsDrop = 36.0F;
constexpr float kKeyHeight = 44.0F;
constexpr float kKeyGap = 8.0F;
constexpr float kKeyFillAlpha = 0.85F;
constexpr int kKeyHitStride = 64; // a key's hit id is its row times this plus its column

// A colour menu's slider track (Mirror::Row::track 1 hue, 2 saturation, 3 value, 4 alpha, 5 any other bar): a thin rail
// in the colour the slider sets - the hue spectrum at the colour's saturation limit and value, grey to the full saturation
// at the colour's hue and value, dark to bright at its hue and saturation - the colours as the skater shows them
// (Mirror::skater_colour), and a marker where the value stands. The numbers are the menu's own (View::hue / sat / val).
ImU32 skater_col(float hue, float sat, float val)
{
    std::array<float, 3> rgb{};
    mirror::skater_colour({.hue = hue, .sat = sat, .val = val}, rgb);
    return IM_COL32(maths::round_non_negative<int>(core::at(rgb, 0) * kChannelMax), maths::round_non_negative<int>(core::at(rgb, 1) * kChannelMax),
                    maths::round_non_negative<int>(core::at(rgb, 2) * kChannelMax), 255);
}

void colour_track(Ctx& ctx, const mirror::View& v, const mirror::Row& row, bool selected, Band band, float y_mid)
{
    const float x0 = band.left;
    const float x1 = band.right;
    constexpr float kSatLimit = 90.0F;
    constexpr float kValLow = 12.0F;
    constexpr float kValHigh = 60.0F;
    float hue = v.has_colour_ ? v.hue : 0.0F;
    float sat = v.has_colour_ ? v.sat : kSatLimit;
    float val = v.has_colour_ ? v.val : kDefaultTrackValue;
    const float rail_half = 3.0F;
    const float px0 = ctx.f->get_x(x0);
    const float px1 = ctx.f->get_x(x1);
    const float py0 = ctx.f->get_y(y_mid - rail_half);
    const float py1 = ctx.f->get_y(y_mid + rail_half);
    const int steps = row.track == 1 ? 12 : 8;
    if (row.track >= 1 && row.track <= 3) {
        for (int k = 0; k < steps; ++k) {
            const float from_fraction = static_cast<float>(k) / static_cast<float>(steps);
            const float to_fraction = static_cast<float>(k + 1) / static_cast<float>(steps);
            auto at = [&](float tracker) {
                if (row.track == 1) {
                    return skater_col(tracker * kDegreesPerTurn, kSatLimit, val);
                }
                if (row.track == 2) {
                    return skater_col(hue, tracker * kSatLimit, val);
                }
                return skater_col(hue, sat, kValLow + (tracker * (kValHigh - kValLow)));
            };
            ctx.dl->AddRectFilledMultiColor(ImVec2(px0 + ((px1 - px0) * from_fraction), py0),
                                            ImVec2(px0 + ((px1 - px0) * to_fraction), py1), at(from_fraction),
                                            at(to_fraction), at(to_fraction), at(from_fraction));
        }
    } else {
        ctx.dl->AddRectFilled(ImVec2(px0, py0), ImVec2(px1, py1), get_col(kRule));
        ctx.dl->AddRectFilled(ImVec2(px0, py0),
                              ImVec2(px0 + ((px1 - px0) * std::clamp(row.track_at_, 0.0F, 1.0F)), py1),
                              get_col(selected ? accent() : kTrackFillIdle));
    }
    ctx.dl->AddRect(ImVec2(px0, py0), ImVec2(px1, py1), get_col(kOpaqueBlack, kTrackOutlineAlpha), 0.0F, 0,
                    std::max(1.0F, ctx.f->current_s(1.0F)));
    // The marker: a post over the rail, ink-edged, the accent when its row is the selected one.
    const float mx = px0 + ((px1 - px0) * std::clamp(row.track_at_, 0.0F, 1.0F));
    const float half = std::max(1.5F, ctx.f->current_s(2.0F));
    const float top = ctx.f->get_y(y_mid - 9.0F);
    const float bottom = ctx.f->get_y(y_mid + 9.0F);
    if (row.track >= 1 && row.track <= 4) {
        ctx.dl->AddRectFilled(ImVec2(mx - half - 1.0F, top - 1.0F), ImVec2(mx + half + 1.0F, bottom + 1.0F),
                              get_col(kOpaqueBlack));
        ctx.dl->AddRectFilled(ImVec2(mx - half, top), ImVec2(mx + half, bottom),
                              get_col(selected ? accent() : kMarkerIdle));
    }
}

// A row's value (the selected row's in the house colour) - always shown: at the column's right on the label's line, or
// (`under`) on a line of its own under the label (list_layout decides which keeps it clear of every label).
void draw_row_value(Ctx& ctx, const RowStyle& rs, Style& value, const mirror::Row& row, float top, bool selected,
                    bool under)
{
    value.colour = selected ? accent() : kMuted;
    if (under) {
        const float line_top = top + rs.row_pad_top_ + (rs.name.css * rs.line_height_);
        draw_text(ctx.dl, value, *ctx.f,
                  {.x = ctx.f->get_x(rs.text_x_), .y = datum(value, *ctx.f, ctx.f->get_y(line_top), kTextLineHeight)},
                  row.value.c_str());
        return;
    }
    const float base = datum(rs.name, *ctx.f, ctx.f->get_y(top + rs.row_pad_top_), rs.line_height_);
    const float value_x = ctx.f->get_x(kColumnInner) - get_measure(value, *ctx.f, row.value.c_str());
    draw_text(ctx.dl, value, *ctx.f, {.x = value_x, .y = base}, row.value.c_str());
}

// How a plain list lays out its rows (round EDITTRICKS - a row's value was dropped where its label reached it, and the
// selected row's tilted label ran into the row above's value): the main menu's type while there are few rows and they
// fit, else the level list's; each value beside its label at the column's right while every label clears it - the
// selected one slid right in its cut, and its tilt rising toward the row above, so clear of that row's value too -,
// else every value on a line of its own under its label, the rows spaced so the tilt clears the line above.
struct ListLayout {
    RowStyle rs;
    float row_h = 0.0F;
    bool big = false;
    bool values_under = false;
};

ListLayout list_layout(Ctx& ctx, const mirror::View& v)
{
    const Style value_probe = mono12(kMuted, false);
    const size_t count = v.rows.size();
    std::vector<float> value_w(count, 0.0F);
    bool any_value = false;
    for (size_t i = 0; i < count; ++i) {
        const mirror::Row& row = core::at(v.rows, i);
        if (!row.value.empty()) {
            core::at(value_w, i) = get_measure(value_probe, *ctx.f, row.value.c_str()) / ctx.f->current_s(1.0F);
            any_value = true;
        }
    }
    // (the right end of row i's label - with the selected row's cut and slide where a value is near)
    auto label_right = [&](const RowStyle& style, size_t i, bool selected) {
        return style.text_x_ + (get_measure(style.name, *ctx.f, core::at(v.rows, i).label.c_str()) / ctx.f->current_s(1.0F)) +
               (selected ? style.cut_right_pad_ + kRowSlideDistance : 0.0F);
    };
    auto fits_beside = [&](const RowStyle& style) {
        for (size_t i = 0; i < count; ++i) {
            const bool own = core::at(value_w, i) > 0.0F;
            const bool above = i > 0 && core::at(value_w, i - 1) > 0.0F;
            if (!own && !above) {
                if (label_right(style, i, false) > kColumnInner + kRowFitSlack) {
                    return false;
                }
                continue;
            }
            float clear = kColumnInner;
            clear = own ? std::min(clear, kColumnInner - core::at(value_w, i)) : clear;
            clear = above ? std::min(clear, kColumnInner - core::at(value_w, i - 1)) : clear;
            if (label_right(style, i, true) + kLabelValueGap > clear) {
                return false;
            }
        }
        return true;
    };
    ListLayout layout;
    if (ints::as_signed(count) <= kListBigRows && fits_beside(main_row_style())) {
        layout.rs = main_row_style();
        layout.row_h = kMainRowHeight + 2.0F;
        layout.big = true;
        return layout;
    }
    layout.rs = level_row_style();
    layout.row_h = kLevelRowHeight;
    if (!any_value || fits_beside(layout.rs)) {
        return layout;
    }
    // (values under their labels: a line for the value, and room for the selected label's tilt - at its right end it
    // rises by its distance from the pivot at the column's left times the tilt's tangent)
    float widest = kColumnLeft;
    for (size_t i = 0; i < count; ++i) {
        widest = std::max(widest, label_right(layout.rs, i, true));
    }
    const float rise = (widest - kColumnLeft) * std::tan(kRowTiltDegrees * maths::kPi / kDegreesPerHalfTurn);
    layout.values_under = true;
    layout.row_h = kLevelRowHeight + (kNoteTextSize * kTextLineHeight) + rise;
    return layout;
}

// An editor's view (the skater, the park) keeps the right: only the selected item's value over the hints.
void draw_editor_value(Ctx& ctx, const mirror::View& v, float left, float bottom)
{
    const mirror::Row* sel = v.selected >= 0 ? &core::at(v.rows, v.selected) : nullptr;
    if (sel && !sel->value.empty()) {
        Style label_style = mono12(accent(), false);
        label_style.css = kLabelTextSize;
        draw_text(ctx.dl, label_style, *ctx.f,
                  {.x = ctx.f->get_x(left),
                   .y = datum(label_style, *ctx.f, ctx.f->get_y(bottom - (kLabelTextSize * kTextLineHeight)),
                              kTextLineHeight)},
                  sel->value.c_str());
    }
}

} // namespace
namespace internal {

// A plain list: the pause menus' look - the screen dimmed, the column's scrim, the items down the left (each
// one's value in mono at the column's right), the selected item's name on the right with the screen's other words.
void list_of_items(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height, float* scroll)
{
    const mirror::View& v = tracker.get_shown();
    if (v.over_game_ || v.editor) {
        // (a level's menu: the game behind, dimmed - an editor's view shows through more)
        pause_ground(ctx, window_width, window_height, v.editor ? kEditorGroundDim : kPauseGroundDim);
    } else {
        // (a front end list - the career choice, a career's levels: nothing of the front end's 3D scene shows - the
        // main menu's skater and wheel - the same ground and career art as the menu it came from; the rule of
        // every full screen that is not over a level)
        ctx.dl->AddRectFilled(ImVec2(0.0F, 0.0F), ImVec2(window_width, window_height), get_col(kGround));
        backdrop(ctx.dl, *ctx.f, art_for(*ctx.extras, art_by_id(ctx.extras->catalogue, "career")), 0.0F);
    }
    const float rule = get_header(ctx, {.x = kColumnInner, .y = 40.0F},
                                  v.title.empty() ? text_tools::kTitleMenu : v.title.c_str(), true, nullptr);
    const int row_count = static_cast<int>(v.rows.size());
    const ListLayout layout = list_layout(ctx, v);
    const RowStyle& rs = layout.rs;
    const float row_h = layout.row_h;
    const bool big = layout.big;
    const float list_top = rule + (big ? 36.0F : 20.0F);
    const float list_bottom = 620.0F;
    const int fit = std::max(1, static_cast<int>((list_bottom - list_top) / row_h));
    // (the selection kept in view, a row of margin)
    float first = scroll ? *scroll : 0.0F;
    if (v.selected >= 0) {
        if (static_cast<float>(v.selected) < first + 1.0F) {
            first = static_cast<float>(v.selected) - 1.0F;
        }
        if (static_cast<float>(v.selected) > first + static_cast<float>(fit) - kScrollMargin) {
            first = static_cast<float>(v.selected) - static_cast<float>(fit) + kScrollMargin;
        }
    }
    first = std::clamp(first, 0.0F, static_cast<float>(std::max(0, row_count - fit)));
    if (scroll) {
        *scroll = first;
    }
    Style value = mono12(kMuted, false);
    ctx.dl->PushClipRect(ImVec2(ctx.f->get_x(0.0F), ctx.f->get_y(list_top - kListClipAbove)),
                         ImVec2(ctx.f->get_x(kColumn + kScrimFeather), ctx.f->get_y(list_bottom + kListClipBelow)),
                         true);
    for (int i = 0; i < row_count; ++i) {
        const float top = list_top + ((static_cast<float>(i) - first) * row_h);
        if (top < list_top - row_h || top > list_bottom) {
            continue;
        }
        const mirror::Row& row = core::at(v.rows, i);
        const int order = i - static_cast<int>(first) + 1;
        get_row(ctx, rs, top, nullptr, row.label.c_str(),
                {.amount = tracker.row_amount(i), .cut = accent(), .dim = !row.focusable, .order = order});
        const int value_start = ctx.dl->VtxBuffer.Size;
        if (!row.value.empty()) {
            draw_row_value(ctx, rs, value, row, top, i == v.selected, layout.values_under);
        }
        if (row.track > 0 && row.focusable && !layout.values_under) {
            // (between the label and the value: from past the widest label to a fixed width, at most; a selected row's
            // label sits in its cut, shifted right by Row's 24 px - the track starts past the cut's end)
            const float value_w =
                row.value.empty() ? 0.0F
                                  : (get_measure(value, *ctx.f, row.value.c_str()) / ctx.f->current_s(1.0F)) + 14.0F;
            const float label_end = rs.text_x_ +
                                    (get_measure(rs.name, *ctx.f, row.label.c_str()) / ctx.f->current_s(1.0F)) + 16.0F +
                                    (tracker.row_amount(i) * (rs.cut_right_pad_ + 24.0F + 4.0F));
            const float x1 = kColumnInner - value_w;
            const float x0 = std::max(label_end, x1 - 190.0F);
            if (x1 - x0 > kTrackMinWidth) {
                colour_track(ctx, v, row, i == v.selected, {.left = x0, .right = x1}, top + (row_h * kHalf));
            }
        }
        enter_since(ctx, value_start, order);
        if (row.focusable && top >= list_top - 1.0F && top + row_h <= list_bottom + 1.0F) {
            ctx.get_hit(Hit::Kind::kItem, i, kColumnLeft, top, kColumnInner + kRowHitOverhang, top + row_h);
        }
    }
    ctx.dl->PopClipRect();

    // The right: the hints, the screen's other words, the selected item (its value under it), the title as the kicker.
    const float left = kRight;
    const float right = 1240.0F;
    // (round BATCH11: Left Right Change only for a row they change - Row::adjustable; a switch row that Accept flips,
    // CAREER RULES', said A Select and Left Right Change, which did nothing)
    const bool adjustable = v.selected >= 0 && core::at(v.rows, v.selected).adjustable;
    std::vector<std::string> hints = {text_tools::kHintSelect};
    if (adjustable) {
        hints.emplace_back(text_tools::kHintChange);
    }
    hints.emplace_back(text_tools::kHintBack);
    float bottom = get_hints(ctx, hints, {.left = left, .right = right}, kHintsBottom) - kListHintsGap;
    if (v.has_colour_) {
        // The colour chosen, as the skater shows it, with its numbers.
        const float swatch_top = bottom - 30.0F;
        const ImVec2 swatch_min(ctx.f->get_x(left), ctx.f->get_y(swatch_top));
        const ImVec2 swatch_max(ctx.f->get_x(left + 64.0F), ctx.f->get_y(swatch_top + 30.0F));
        ctx.dl->AddRectFilled(swatch_min, swatch_max, skater_col(v.hue, v.sat, v.val));
        ctx.dl->AddRect(swatch_min, swatch_max, get_col(kRule), 0.0F, 0, std::max(1.0F, ctx.f->current_s(1.0F)));
        Style note_style = mono12(kMuted, false);
        note_style.css = kNoteTextSize;
        std::array<char, kSwatchNumbersBuffer> numbers{};
        text::format_to(numbers, "H %d  S %d  V %d", maths::round_non_negative<int>(v.hue),
                        maths::round_non_negative<int>(v.sat), maths::round_non_negative<int>(v.val));
        draw_text(ctx.dl, note_style, *ctx.f,
                  {.x = ctx.f->get_x(left + kSwatchNumbersX),
                   .y = datum(note_style, *ctx.f, ctx.f->get_y(swatch_top + kSwatchNumbersDrop), kTextLineHeight)},
                  numbers.data());
        bottom = swatch_top - kSwatchGap;
    }
    if (v.editor) {
        draw_editor_value(ctx, v, left, bottom);
        return;
    }
    const mirror::Row* sel = v.selected >= 0 ? &core::at(v.rows, v.selected) : nullptr;
    if (sel && !sel->value.empty()) {
        Style label_style = mono12(accent(), false);
        label_style.css = kLabelTextSize;
        const float top = bottom - (13.0F * 1.3F);
        draw_text(ctx.dl, label_style, *ctx.f,
                  {.x = ctx.f->get_x(left), .y = datum(label_style, *ctx.f, ctx.f->get_y(top), kTextLineHeight)},
                  sel->value.c_str());
        bottom = top - kSelectedValueGap;
    }
    const float name_top = big_name(ctx, v.big_name_, 96.0F, {.left = left, .right = right}, bottom,
                                    {.amount = 0.0F, .colour = accent()});
    get_kicker(ctx, v.title.empty() ? std::string(text_tools::kTitleMenu) : v.title,
               {.x = left, .y = name_top - kKickerGap}, {.colour = accent()});
    if (!v.lines.empty()) {
        paragraphs(ctx, v.lines, {.left = left, .right = right}, {.top = kColumnLeft, .lines = kPlainTextLines});
    }
}

} // namespace internal
namespace {

// --- Edit Tricks' table (Kind::Tricks - round FEFIX) ---

// A d-pad direction drawn as an arrow (0 up, clockwise by 45 degrees) centred at `centre`, `size` pixels long.
void combo_arrow(ImDrawList* dl, ImVec2 centre, float size, int direction, ImU32 colour)
{
    const float angle = static_cast<float>(direction) * maths::kPi * 0.25F;
    const ImVec2 along(std::sin(angle), -std::cos(angle)); // (screen y down: up is -y)
    const ImVec2 across(-along.y, along.x);
    const float half = size * kHalf;
    const float head = size * kArrowHeadShare;
    const ImVec2 tip(centre.x + (along.x * half), centre.y + (along.y * half));
    const ImVec2 tail(centre.x - (along.x * half), centre.y - (along.y * half));
    const ImVec2 neck(tip.x - (along.x * head), tip.y - (along.y * head));
    dl->AddLine(tail, neck, colour, std::max(1.5F, size * kArrowShaftShare));
    dl->AddTriangleFilled(tip, ImVec2(neck.x + (across.x * head * kArrowWingShare), neck.y + (across.y * head * kArrowWingShare)),
                          ImVec2(neck.x - (across.x * head * kArrowWingShare), neck.y - (across.y * head * kArrowWingShare)),
                          colour);
}

// A combo's width in pixels as combo_draw draws it.
float combo_width(const TickCycle& f, const Style& style, const std::vector<mirror::ComboPart>& combo)
{
    float width = 0.0F;
    for (const mirror::ComboPart& part : combo) {
        if (width > 0.0F) {
            width += f.current_s(kComboGap);
        }
        if (part.direction >= 0) {
            width += f.current_s(kComboArrow);
        } else if (!part.key.empty()) {
            width += get_measure(style, f, part.key.c_str()) + (2.0F * f.current_s(kKeyPad));
        } else {
            width += get_measure(style, f, part.text.c_str());
        }
    }
    return width;
}

// A combo drawn from pixel x `left`, its text's top at design y `top`: arrows for the directions, each button a key
// (its name in a box - the button's glyph in the front end's type), the words between as they are.
void combo_draw(Ctx& ctx, const Style& style, const std::vector<mirror::ComboPart>& combo, float left, float top)
{
    const TickCycle& f = *ctx.f;
    const float line = kComboTextSize * kTextLineHeight;
    const float base = datum(style, f, f.get_y(top), kTextLineHeight);
    const float mid = f.get_y(top + (line * kHalf));
    float x = left;
    for (const mirror::ComboPart& part : combo) {
        if (x > left) {
            x += f.current_s(kComboGap);
        }
        if (part.direction >= 0) {
            const float size = f.current_s(kComboArrow);
            combo_arrow(ctx.dl, ImVec2(x + (size * kHalf), mid), size, part.direction, get_col(style.colour));
            x += size;
        } else if (!part.key.empty()) {
            const float w = get_measure(style, f, part.key.c_str());
            const float pad = f.current_s(kKeyPad);
            ctx.dl->AddRect(ImVec2(x, f.get_y(top - kKeyRise)), ImVec2(x + w + (2.0F * pad), f.get_y(top + line + kKeyRise)),
                            get_col(style.colour), f.current_s(kKeyRounding), 0, std::max(1.0F, f.current_s(1.0F)));
            draw_text(ctx.dl, style, f, {.x = x + pad, .y = base}, part.key.c_str());
            x += w + (2.0F * pad);
        } else {
            draw_text(ctx.dl, style, f, {.x = x, .y = base}, part.text.c_str());
            x += get_measure(style, f, part.text.c_str());
        }
    }
}

} // namespace
namespace internal {

// Edit Tricks' lists (Kind::Tricks): a table across the screen, as the game's own (its Combo and Single tap / Double
// tap columns) in the front end's type - the column headings, then a row a binding: its combo right-aligned in the
// first column (the d-pad's arrows, each button a key), its trick in the second, whole; every row in view (it scrolls
// only past what the screen holds), the selected row a full-width yellow bar. Nothing repeated big beside it, no
// numbers; a heading row (the trick picker's groups) a note over a rule.
void tricks_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height, float* scroll)
{
    const mirror::View& v = tracker.get_shown();
    const TickCycle& f = *ctx.f;
    if (v.over_game_) {
        pause_ground(ctx, window_width, window_height, kTricksGroundDim);
    } else {
        ctx.dl->AddRectFilled(ImVec2(0.0F, 0.0F), ImVec2(window_width, window_height), get_col(kGround));
    }
    const float rule = get_header(ctx, {.x = kColumnRight, .y = 40.0F}, v.title.c_str(), true, nullptr);
    // (no combo column when no row has a combo - the trick picker: the tricks from the left)
    const bool combos = !v.columns_.empty() && !v.columns_.front().empty();
    const float combo_right = kColumnLeft + kComboColumn;
    const float trick_left = combos ? combo_right + kTrickColumnGap : kColumnLeft + kTrickColumnGap;
    // The headings.
    Style heading = mono12(accent());
    const float heading_top = rule + kTricksHeadingDrop;
    const float heading_base = datum(heading, f, f.get_y(heading_top), kTextLineHeight);
    if (combos) {
        const std::string& combo_heading = v.columns_.front();
        draw_text(ctx.dl, heading, f,
                  {.x = f.get_x(combo_right) - get_measure(heading, f, combo_heading.c_str()), .y = heading_base},
                  combo_heading.c_str());
    }
    if (v.columns_.size() > 1) {
        draw_text(ctx.dl, heading, f, {.x = f.get_x(trick_left), .y = heading_base}, core::at(v.columns_, 1).c_str());
    }
    const float list_top = heading_top + (kNoteTextSize * kTextLineHeight) + kTricksListGap;
    ctx.dl->AddRectFilled(ImVec2(f.get_x(kColumnLeft), f.get_y(list_top - (kTricksListGap * kHalf))),
                          ImVec2(f.get_x(kColumnRight), f.get_y(list_top - (kTricksListGap * kHalf)) +
                                                            std::max(1.0F, f.current_s(1.0F))),
                          get_col(kRule));
    const float list_bottom = kTricksListBottom;
    const int row_count = static_cast<int>(v.rows.size());
    const int fit = std::max(1, static_cast<int>((list_bottom - list_top) / kTricksRowHeight));
    float first = scroll ? *scroll : 0.0F;
    if (v.selected >= 0) {
        first = std::clamp(first, static_cast<float>(v.selected - fit + 1), static_cast<float>(v.selected));
    }
    first = std::clamp(first, 0.0F, static_cast<float>(std::max(0, row_count - fit)));
    if (scroll) {
        *scroll = first;
    }
    Style name;
    name.face = Face::kBody;
    name.css = kTricksNameSize;
    Style combo = mono12(kMuted, false);
    combo.css = kComboTextSize;
    ctx.dl->PushClipRect(ImVec2(0.0F, f.get_y(list_top - kListClipAbove)),
                         ImVec2(window_width, f.get_y(list_bottom + kListClipBelow)), true);
    for (int i = 0; i < row_count; ++i) {
        const float top = list_top + ((static_cast<float>(i) - first) * kTricksRowHeight);
        if (top < list_top - kTricksRowHeight || top > list_bottom) {
            continue;
        }
        const mirror::Row& row = core::at(v.rows, i);
        if (row.heading) {
            Style note = mono12(kMuted2);
            const float base = datum(note, f, f.get_y(top + kTricksRowHeight - (kNoteTextSize * kTextLineHeight) - 6.0F),
                                     kTextLineHeight);
            draw_text(ctx.dl, note, f, {.x = f.get_x(trick_left), .y = base}, row.label.c_str());
            const float rule_y = f.get_y(top + kTricksRowHeight - 2.0F);
            ctx.dl->AddLine(ImVec2(f.get_x(kColumnLeft), rule_y), ImVec2(f.get_x(kColumnRight), rule_y), get_col(kRule), 1.0F);
            continue;
        }
        const float amount = tracker.row_amount(i);
        if (amount > kVisibleThreshold) {
            const float bar_right = kColumnLeft + ((kColumnRight - kColumnLeft) * amount);
            ctx.dl->AddRectFilled(ImVec2(f.get_x(kColumnLeft), f.get_y(top + kTricksBarInset)),
                                  ImVec2(f.get_x(bar_right), f.get_y(top + kTricksRowHeight - kTricksBarInset)),
                                  get_col(accent()));
        }
        const uint32_t ink = get_mix(row.focusable ? kPaper : kMuted2, kGround, amount);
        name.colour = ink;
        combo.colour = get_mix(row.focusable ? kMuted : kMuted2, kGround, amount);
        const float name_top = top + ((kTricksRowHeight - (kTricksNameSize * kTextLineHeight)) * kHalf);
        draw_text(ctx.dl, name, f, {.x = f.get_x(trick_left), .y = datum(name, f, f.get_y(name_top), kTextLineHeight)},
                  row.label.c_str());
        if (!row.combo.empty()) {
            const float combo_top = top + ((kTricksRowHeight - (kComboTextSize * kTextLineHeight)) * kHalf);
            combo_draw(ctx, combo, row.combo, f.get_x(combo_right) - combo_width(f, combo, row.combo), combo_top);
        }
        if (row.focusable && top >= list_top - 1.0F && top + kTricksRowHeight <= list_bottom + 1.0F) {
            ctx.get_hit(Hit::Kind::kItem, i, kColumnLeft, top, kColumnRight, top + kTricksRowHeight);
        }
    }
    ctx.dl->PopClipRect();
    get_hints(ctx, {text_tools::kHintSelect, text_tools::kHintBack}, {.left = kColumnLeft, .right = kColumnRight},
              kHintsBottom);
}

// A level's pause menu restyled (Kind::Freeze): the game's items as rows on the left (the main menu's type
// while they fit, the level list's past that), the level and the session on the right - the pause design, the menu
// itself the game's.
void pause_of_items(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height, float* scroll)
{
    const mirror::View& v = tracker.get_shown();
    pause_ground(ctx, window_width, window_height);
    const float rule = get_header(ctx, {.x = kColumnInner, .y = 40.0F}, text_tools::kTitlePaused, false, nullptr);
    const int row_count = static_cast<int>(v.rows.size());
    bool big = row_count <= kPauseBigRows;
    if (big) {
        const RowStyle probe = main_row_style();
        for (const mirror::Row& row : v.rows) {
            if (ctx.f->current_s(probe.text_x_) + get_measure(probe.name, *ctx.f, row.label.c_str()) >
                ctx.f->current_s(kColumnInner + kRowFitSlack)) {
                big = false;
            }
        }
    }
    const RowStyle rs = big ? main_row_style() : level_row_style();
    const float row_h = big ? kMainRowHeight + 2.0F : kLevelRowHeight;
    const float list_top = rule + (big ? 36.0F : 20.0F);
    const float list_bottom = 680.0F;
    const int fit = std::max(1, static_cast<int>((list_bottom - list_top) / row_h));
    float first = scroll ? *scroll : 0.0F;
    if (v.selected >= 0) {
        if (static_cast<float>(v.selected) < first + 1.0F) {
            first = static_cast<float>(v.selected) - 1.0F;
        }
        if (static_cast<float>(v.selected) > first + static_cast<float>(fit) - kScrollMargin) {
            first = static_cast<float>(v.selected) - static_cast<float>(fit) + kScrollMargin;
        }
    }
    first = std::clamp(first, 0.0F, static_cast<float>(std::max(0, row_count - fit)));
    if (scroll) {
        *scroll = first;
    }
    ctx.dl->PushClipRect(ImVec2(ctx.f->get_x(0.0F), ctx.f->get_y(list_top - kListClipAbove)),
                         ImVec2(ctx.f->get_x(kColumn + kScrimFeather), ctx.f->get_y(list_bottom + kListClipBelow)),
                         true);
    for (int i = 0; i < row_count; ++i) {
        const float top = list_top + ((static_cast<float>(i) - first) * row_h);
        if (top < list_top - row_h || top > list_bottom) {
            continue;
        }
        const mirror::Row& row = core::at(v.rows, i);
        get_row(ctx, rs, top, nullptr, row.label.c_str(),
                {.amount = tracker.row_amount(i),
                 .cut = accent(),
                 .dim = !row.focusable,
                 .order = i - static_cast<int>(first) + 1});
        if (row.focusable && top >= list_top - 1.0F && top + row_h <= list_bottom + 1.0F) {
            ctx.get_hit(Hit::Kind::kItem, i, kColumnLeft, top, kColumnInner + kRowHitOverhang, top + row_h);
        }
    }
    ctx.dl->PopClipRect();

    const float left = kRight;
    const float right = 1240.0F;
    const float bottom = get_hints(ctx, {text_tools::kHintSelect, text_tools::kHintResumeLevel},
                                   {.left = left, .right = right}, 688.0F) -
                         8.0F;
    const SideTitle title = pause_side(ctx, {.left = left, .right = right}, bottom);
    const float name_top = big_name(ctx, title.name, 120.0F, {.left = left, .right = right}, title.top,
                                    {.amount = 0.0F, .colour = title.colour});
    get_kicker(ctx, title.kicker, {.x = left, .y = name_top - kKickerGap}, {.colour = title.colour, .alpha = 1.0F});
}

// A front end menu restyled (Kind::Menu): the main menu's look - the highlighted item's art full-bleed behind the
// column, the game's items as rows in big type (a note after a label), the item's line at the foot, its name
// big on the right under the kicker; the main menu's Continue hint (X: the last level played).
void menu_of_items(Ctx& ctx, const mirror::Tracker& tracker, float* scroll)
{
    const mirror::View& v = tracker.get_shown();
    const mirror::Row* sel = v.selected >= 0 ? &core::at(v.rows, v.selected) : nullptr;
    std::string art = sel && !sel->art.empty() ? art_by_id(ctx.extras->catalogue, sel->art) : std::string();
    if (art.empty()) {
        art = art_by_id(ctx.extras->catalogue, v.screen_art_);
    }
    if (!v.over_game_) {
        backdrop(ctx.dl, *ctx.f, art_for(*ctx.extras, art), 0.0F);
    }
    const float rule = get_header(ctx, {.x = kColumnInner, .y = 40.0F}, v.title.c_str(), !v.main_menu_, nullptr);
    const int row_count = static_cast<int>(v.rows.size());
    bool big = row_count <= kPauseBigRows;
    if (big) {
        const RowStyle probe = main_row_style();
        for (const mirror::Row& row : v.rows) {
            if (ctx.f->current_s(probe.text_x_) + get_measure(probe.name, *ctx.f, row.label.c_str()) >
                ctx.f->current_s(kColumnInner + kRowFitSlack)) {
                big = false;
            }
        }
    }
    const RowStyle rs = big ? main_row_style() : level_row_style();
    const float row_h = big ? kMainRowHeight + 2.0F : kLevelRowHeight;
    const float list_top = rule + (big ? 36.0F : 20.0F);
    const float list_bottom = 620.0F;
    const int fit = std::max(1, static_cast<int>((list_bottom - list_top) / row_h));
    float first = scroll ? *scroll : 0.0F;
    if (v.selected >= 0) {
        if (static_cast<float>(v.selected) < first + 1.0F) {
            first = static_cast<float>(v.selected) - 1.0F;
        }
        if (static_cast<float>(v.selected) > first + static_cast<float>(fit) - kScrollMargin) {
            first = static_cast<float>(v.selected) - static_cast<float>(fit) + kScrollMargin;
        }
    }
    first = std::clamp(first, 0.0F, static_cast<float>(std::max(0, row_count - fit)));
    if (scroll) {
        *scroll = first;
    }
    ctx.dl->PushClipRect(ImVec2(ctx.f->get_x(0.0F), ctx.f->get_y(list_top - kListClipAbove)),
                         ImVec2(ctx.f->get_x(kColumn + kScrimFeather), ctx.f->get_y(list_bottom + kListClipBelow)),
                         true);
    for (int i = 0; i < row_count; ++i) {
        const mirror::Row& row = core::at(v.rows, i);
        const float top = list_top + ((static_cast<float>(i) - first) * row_h);
        if (top < list_top - row_h || top > list_bottom) {
            continue;
        }
        const int order = i - static_cast<int>(first) + 1;
        if (row.heading) {
            // (a divider: a section's sticker slapped over a rule, no key - round GAMEUI; was the goals screen's mono
            // group heading)
            const int start = ctx.dl->VtxBuffer.Size;
            const float rule_y = ctx.f->get_y(top + row_h - kDividerRuleGap);
            ctx.dl->AddLine(ImVec2(ctx.f->get_x(kColumnLeft), rule_y), ImVec2(ctx.f->get_x(kColumnInner), rule_y),
                            get_col(kRule), 1.0F);
            sticker(ctx, row.label.c_str(), {.x = rs.text_x_, .y = top + row_h - kDividerStickerRise}, 0.0F, 1.0F);
            enter_since(ctx, start, order);
            continue;
        }
        get_row(ctx, rs, top, nullptr, row.label.c_str(),
                {.amount = tracker.row_amount(i), .cut = accent(), .dim = !row.focusable, .order = order});
        const int tag_start = ctx.dl->VtxBuffer.Size;
        if (!row.tag.empty()) {
            const Style tag = mono12(kMuted2);
            const float base = datum(rs.name, *ctx.f, ctx.f->get_y(top + rs.row_pad_top_), rs.line_height_);
            const float x =
                ctx.f->get_x(rs.text_x_) + get_measure(rs.name, *ctx.f, row.label.c_str()) + ctx.f->current_s(16.0F);
            draw_text(ctx.dl, tag, *ctx.f, {.x = x, .y = base - ctx.f->current_s(rs.name.css * kTagRaise)},
                      row.tag.c_str());
        }
        enter_since(ctx, tag_start, order);
        if (row.focusable && top >= list_top - 1.0F && top + row_h <= list_bottom + 1.0F) {
            ctx.get_hit(Hit::Kind::kItem, i, kColumnLeft, top, kColumnInner + kRowHitOverhang, top + row_h);
        }
    }
    ctx.dl->PopClipRect();
    Style body;
    body.face = Face::kBody;
    body.css = kBodyTextSize;
    body.colour = kMuted;
    const std::vector<std::string> lines =
        get_wrap(body, *ctx.f, sel ? sel->blurb : std::string(), ctx.f->current_s(kColumnInner - 48.0F));
    const float line_h = 14.0F * 1.5F;
    float y = kHintsBottom - (line_h * static_cast<float>(lines.size()));
    for (const std::string& line : lines) {
        draw_text(ctx.dl, body, *ctx.f,
                  {.x = ctx.f->get_x(kColumnLeft), .y = datum(body, *ctx.f, ctx.f->get_y(y), kBodyLineHeight)},
                  line.c_str());
        y += line_h;
    }

    const float left = kRight;
    const float right = 1240.0F;
    std::vector<std::string> hints = {text_tools::kHintSelect};
    int resume_hint = -1;
    if (v.main_menu_ && !ctx.extras->continue_name_.empty()) {
        resume_hint = static_cast<int>(hints.size());
        hints.push_back(std::string(text_tools::kHintResume) + " " + ctx.extras->continue_name_);
    }
    if (!v.main_menu_) {
        hints.emplace_back(text_tools::kHintBack);
    }
    std::vector<std::pair<float, float>> spans;
    const float bottom = get_hints(ctx, hints, {.left = left, .right = right}, 688.0F, &spans) - 8.0F;
    if (resume_hint >= 0 && std::cmp_less(resume_hint, spans.size())) {
        ctx.get_hit(Hit::Kind::kContinue, 0, core::at(spans, resume_hint).first - kResumeHitPad,
                    kHintsBottom - (kNoteTextSize * kTextLineHeight) - kResumeHitPad,
                    core::at(spans, resume_hint).second + kResumeHitPad, kHintsBottom + kResumeHitPad);
    }
    const float name_top = big_name(ctx, v.big_name_, 120.0F, {.left = left, .right = right}, bottom,
                                    {.amount = 0.0F, .colour = accent()});
    get_kicker(ctx, v.kicker, {.x = left, .y = name_top - kKickerGap}, {.colour = accent(), .alpha = 1.0F});
}

// The on-screen keyboard restyled (Kind::Keyboard): the text typed big under the title, the keys as rows of mono boxes
// (the selected one in the house yellow); a click on a key selects it in the game's keyboard and chooses it (Hit::StageMap,
// row * 64 + key).
void keyboard_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height)
{
    const mirror::View& v = tracker.get_shown();
    if (v.over_game_) {
        pause_ground(ctx, window_width, window_height, kKeyboardGroundDim);
    }
    const float rule = get_header(ctx, {.x = 1232.0F, .y = 40.0F}, v.title.c_str(), true, nullptr);
    // The text typed (the game's cursor "_" kept as it shows it).
    Style entry;
    entry.face = Face::kDisplay;
    entry.css = kTitleTextSize;
    entry.upper = false;
    entry.colour = kPaper;
    const float entry_top = rule + 30.0F;
    // (the game's cursor "_": drawn as our own bar after the text - the display face has no underscore)
    std::string typed = v.entry;
    if (!typed.empty() && typed.back() == '_') {
        typed.pop_back();
    }
    Style typed_style = entry;
    typed_style.face = Face::kBody; // (the case as typed: the display face is capitals only)
    typed_style.css = kTypedTextSize;
    const float entry_x = ctx.f->get_x(48.0F);
    draw_text(ctx.dl, typed_style, *ctx.f,
              {.x = entry_x, .y = datum(typed_style, *ctx.f, ctx.f->get_y(entry_top + kTypedTextDrop), 1.0F)},
              typed.c_str());
    const float cursor_x = entry_x + get_measure(typed_style, *ctx.f, typed.c_str()) + ctx.f->current_s(4.0F);
    ctx.dl->AddRectFilled(ImVec2(cursor_x, ctx.f->get_y(entry_top + kCursorTop)),
                          ImVec2(cursor_x + ctx.f->current_s(kCursorWidth), ctx.f->get_y(entry_top + kCursorBottom)),
                          get_col(accent()));
    const float line = entry_top + 72.0F + 10.0F;
    ctx.dl->AddRectFilled(
        ImVec2(ctx.f->get_x(kColumnLeft), ctx.f->get_y(line)),
        ImVec2(ctx.f->get_x(kColumnRight), ctx.f->get_y(line) + std::max(1.0F, ctx.f->current_s(kEntryRuleThickness))),
        get_col(accent()));
    // The keys.
    Style key = mono12(kPaper, false);
    key.css = kKeyTextSize;
    key.upper = false; // (the keys as the game shows them: lower case is lower case)
    float top = line + kKeyRowsDrop;
    float const key_height = kKeyHeight;
    float const gap = kKeyGap;
    for (size_t row = 0; row < v.keys.size(); ++row) {
        float x = kColumnLeft;
        for (size_t k = 0; k < core::at(v.keys, row).size(); ++k) {
            const std::string& label = core::at(core::at(v.keys, row), k);
            const float w = std::max(52.0F, (get_measure(key, *ctx.f, label.c_str()) / ctx.f->scale()) + 28.0F);
            const bool sel = ints::as_signed(row) == v.key_row_ && ints::as_signed(k) == v.key_col_;
            ctx.dl->AddRectFilled(ImVec2(ctx.f->get_x(x), ctx.f->get_y(top)),
                                  ImVec2(ctx.f->get_x(x + w), ctx.f->get_y(top + key_height)),
                                  sel ? get_col(accent()) : get_col(kGround, kKeyFillAlpha));
            ctx.dl->AddRect(ImVec2(ctx.f->get_x(x), ctx.f->get_y(top)),
                            ImVec2(ctx.f->get_x(x + w), ctx.f->get_y(top + key_height)), get_col(kRule), 0.0F, 0,
                            std::max(1.0F, ctx.f->current_s(1.0F)));
            Style style = key;
            style.colour = sel ? kGround : kPaper;
            const float tx = ctx.f->get_x(x + (w * 0.5F)) - (get_measure(style, *ctx.f, label.c_str()) * 0.5F);
            draw_text(ctx.dl, style, *ctx.f,
                      {.x = tx,
                       .y = datum(style, *ctx.f,
                                  ctx.f->get_y(top + ((key_height - (kKeyTextSize * kTextLineHeight)) * kHalf)),
                                  kTextLineHeight)},
                      label.c_str());
            ctx.get_hit(Hit::Kind::kStageMap, (static_cast<int>(row) * kKeyHitStride) + static_cast<int>(k), x, top,
                        x + w, top + key_height);
            x += w + gap;
        }
        top += key_height + gap;
    }
    get_hints(ctx, {text_tools::kHintSelect, text_tools::kHintBack}, {.left = kRight, .right = kRowRight},
              kHintsBottom);
}

} // namespace internal
} // namespace frontend::new_frontend::paint
