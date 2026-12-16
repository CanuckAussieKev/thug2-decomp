// NOT ORIGINAL - the new front end's dialog, skater-select and stats screens (ours). See new_frontend_draw.h.

#include "frontend/new_frontend_draw.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>
#include "frontend/new_frontend_mirror.h"
#include "frontend/new_frontend_model.h"
#include "frontend/new_frontend_text.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "base/core/ints.h"
#include "base/core/checked_index.h"
#include "base/maths/trig.h"
#include "frontend/new_frontend_draw_internal.h"
#include "frontend/new_frontend_style.h"

namespace frontend::new_frontend::paint {
// What the source file's anonymous namespace held that its pieces share (new_frontend_draw_internal.h): visible as it
// was. (In each piece, not the header: SF.7.)
using namespace internal;
} // namespace frontend::new_frontend::paint

namespace frontend::new_frontend::paint {
namespace {

constexpr float kCapBlockAlpha = 0.3F; // a stat block up to the cap, faint

constexpr float kColumnSpan = 1184.0F;  // its width (kColumnRight - kColumnLeft)

constexpr float kStatTextSize = 16.0F;
constexpr float kStripCenterX = kDesignWidth / 2;          // the centre of the design canvas (the skater strip centres the selection on it)

// The dialog: the dimmed screen, its band and the yellow edge, the title and the text under it, the hints' lift.
constexpr float kParagraphGap = 6.0F;
constexpr float kDialogDim = 0.62F;
constexpr float kDialogBandAlpha = 0.94F;
constexpr float kDialogEdgeHeight = 4.0F;
constexpr float kDialogTitleDrop = 56.0F;
constexpr float kDialogStickerDrop = 16.0F; // (round GAMEUI: the kicker's sticker under the band's edge)
constexpr float kDialogTitleLineHeight = 0.9F;
constexpr float kDialogTextGap = 14.0F;
constexpr int kDialogTextLines = 6;
constexpr float kDialogHintsLift = 18.0F;
constexpr float kHeaderTop = 36.0F;
// The message panel: its heading's and words' sizes, the words' right edge and most lines, the room for the hints, how
// near the screen's edges the band may come.
constexpr float kMessageTitleSize = 64.0F;
constexpr float kMessageBodySize = 19.0F;
constexpr float kMessageTextRight = 1040.0F;
constexpr int kMessageTextLines = 14;
constexpr float kMessageHintsRoom = 70.0F;
constexpr float kMessageTopMost = 40.0F;

// The skater select: the shades (top, panel, foot), the strip's clip, its cuts and hit boxes, the stat blocks.
constexpr float kSkaterTopShadeHeight = 170.0F;
constexpr float kSkaterTopShadeAlpha = 0.92F;
constexpr float kSkaterPanelFeather = 90.0F;
constexpr float kSkaterPanelAlpha = 0.86F;
constexpr float kSkaterFootShadeTop = 600.0F;
constexpr float kSkaterFootShadeAlpha = 0.9F;
constexpr float kStripClipAbove = 20.0F;
constexpr float kStripClipBelow = 60.0F;
constexpr float kStripCutLeadIn = 10.0F;
constexpr float kStripCutTop = 0.12F;
constexpr float kStripCutExtra = 26.0F;
constexpr float kStripCutBottom = 0.98F;
constexpr float kStripCutTopInset = 7.0F;
constexpr float kStripCutBottomInset = 10.0F;
constexpr float kStripTiltLift = 4.0F;
constexpr float kStripHitLeft = 10.0F;
constexpr float kStripHitRight = 16.0F;
constexpr float kStripHitVertical = 6.0F;
constexpr float kSkaterHintsLift = 22.0F;
constexpr int kStatBlockCount = 10;
constexpr float kStatBlockTop = 7.0F;
constexpr float kStatBlockGap = 4.0F;
constexpr float kStatBlockBottom = 19.0F;
constexpr float kStatBlockInset = 3.0F;

// The stats screen: the panel and its feather, the selected row's band and cut, the blocks, the hit padding, the
// points left and the text under the name.
constexpr float kStatsPanelAlpha = 0.88F;
constexpr float kStatsPanelFeather = 80.0F;
constexpr float kStatRowBandInset = 2.0F;
constexpr float kStatRowRightPad = 12.0F;
constexpr float kStatRowBandAlpha = 0.06F;
constexpr float kStatCutLeadIn = 12.0F;
constexpr float kStatCutTop = 0.18F;
constexpr float kStatCutExtra = 28.0F;
constexpr float kStatCutBottom = 0.82F;
constexpr float kStatCutInset = 6.0F;
constexpr int kStatsBlockCount = 10;
constexpr float kStatsBlockGap = 5.0F;
constexpr float kStatsBlockHeight = 14.0F;
constexpr float kStatsBlockInset = 3.0F;
constexpr float kStatBarHitPad = 6.0F;
constexpr float kStatsHintsGap = 16.0F;
constexpr float kPointsLineHeight = 0.95F;
constexpr float kPointsKickerGap = 4.0F;
constexpr float kPointsGap = 20.0F;
constexpr float kStatsTextTop = 96.0F;
constexpr int kStatsTextLines = 12;

// --- phase 3: the original screens restyled (new_frontend_mirror.h) ---

Style get_body(uint32_t colour = kMuted)
{
    Style style;
    style.face = Face::kBody;
    style.css = kBodyTextSize;
    style.colour = colour;
    return style;
}

} // namespace
namespace internal {

// Paragraphs of body text in `block` across `band`. Returns the bottom.
float paragraphs(Ctx& ctx, const std::vector<std::string>& texts, Band band, TextBlock block)
{
    const float left = band.left;
    const float right = band.right;
    float top = block.top;
    const int max_lines = block.lines;
    Style body = get_body(block.colour);
    body.css = block.size;
    const float line_h = block.size * kBodyLineHeight;
    int drawn = 0;
    for (const std::string& text : texts) {
        // (each \n of a dialog's text a line of its own)
        size_t at = 0;
        while (at <= text.size() && drawn < max_lines) {
            const size_t end = text.find('\n', at);
            const std::string part = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
            for (const std::string& line : get_wrap(body, *ctx.f, part, ctx.f->current_s(right - left))) {
                if (drawn >= max_lines) {
                    break;
                }
                draw_text(ctx.dl, body, *ctx.f,
                          {.x = ctx.f->get_x(left), .y = datum(body, *ctx.f, ctx.f->get_y(top), kBodyLineHeight)},
                          line.c_str());
                top += line_h;
                ++drawn;
            }
            if (end == std::string::npos) {
                break;
            }
            at = end + 1;
        }
        top += kParagraphGap;
    }
    return top;
}

// A dialog box: the screen dimmed, a band across it - the kicker and the title (Anton) with its text on the left,
// the choices down the right (the level list's rows, the kinetic selection).
void dialog_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height)
{
    const mirror::View& v = tracker.get_shown();
    ctx.dl->AddRectFilled(ImVec2(0.0F, 0.0F), ImVec2(window_width, window_height), get_col(kGround, kDialogDim));
    const float y0 = 196.0F;
    const float y1 = 548.0F;
    ctx.dl->AddRectFilled(ImVec2(0.0F, ctx.f->get_y(y0)), ImVec2(window_width, ctx.f->get_y(y1)),
                          get_col(kGround, kDialogBandAlpha));
    ctx.dl->AddRectFilled(ImVec2(0.0F, ctx.f->get_y(y0)), ImVec2(window_width, ctx.f->get_y(y0 + kDialogEdgeHeight)),
                          get_col(accent()));
    band_surface(ctx, {.x0 = 0.0F, .y0 = ctx.f->get_y(y0), .x1 = window_width, .y1 = ctx.f->get_y(y1)});
    const float left = 96.0F;
    const float text_right = 700.0F;
    int choices = 0;
    for (const mirror::Row& row : v.rows) {
        choices += row.focusable ? 1 : 0;
    }
    const char* kicker = text_tools::kPleaseWait; // (no choices: a wait; one: a notice; more: a question)
    if (choices >= 2) {
        kicker = text_tools::kDialogConfirm;
    } else if (choices == 1) {
        kicker = text_tools::kDialogNotice;
    }
    sticker(ctx, kicker, {.x = left, .y = y0 + kDialogStickerDrop}, style::entrance(ctx.opened, 0).dx, 1.0F);
    // The title (Anton 72, up to two lines) under the kicker.
    Style title;
    title.face = Face::kDisplay;
    title.css = kTitleTextSize;
    title.upper = true;
    std::vector<std::string> title_lines = get_wrap(title, *ctx.f, v.title, ctx.f->current_s(text_right - left));
    if (title_lines.size() > 2) {
        title_lines.resize(2);
    }
    float y = y0 + kDialogTitleDrop;
    for (const std::string& line : title_lines) {
        draw_text(ctx.dl, title, *ctx.f,
                  {.x = ctx.f->get_x(left), .y = datum(title, *ctx.f, ctx.f->get_y(y), kDialogTitleLineHeight)},
                  line.c_str());
        y += kTitleTextSize * kDialogTitleLineHeight;
    }
    paragraphs(ctx, v.lines, {.left = left, .right = text_right},
               {.top = y + kDialogTextGap, .lines = kDialogTextLines, .colour = kPaper});
    // The choices.
    RowStyle rs = level_row_style();
    const float rows_left = 760.0F;
    rs.text_x_ = rows_left + kRowCutLeadIn + kLevelRowCutPad;
    rs.cut_left_ = rows_left;
    const int row_count = static_cast<int>(v.rows.size());
    const float top = ((y0 + y1) * 0.5F) - (static_cast<float>(row_count) * kLevelRowHeight * 0.5F);
    rs.pivot_x_ = rows_left;
    for (int i = 0; i < row_count; ++i) {
        const float row_top = top + (static_cast<float>(i) * kLevelRowHeight);
        get_row(ctx, rs, row_top, nullptr, core::at(v.rows, i).label.c_str(),
                {.amount = tracker.row_amount(i), .cut = accent(), .dim = !core::at(v.rows, i).focusable, .order = i + 1});
        if (core::at(v.rows, i).focusable) {
            ctx.get_hit(Hit::Kind::kItem, i, rows_left, row_top, kRowRight, row_top + kLevelRowHeight);
        }
    }
    std::vector<std::string> hints = {text_tools::kHintSelect, text_tools::kHintBack};
    if (choices == 0) {
        hints = {text_tools::kPleaseWait};
    }
    get_hints(ctx, hints, {.left = left, .right = kColumnSpan}, y1 - kDialogHintsLift);
}

// A message panel (Kind::Message - round FEFIX): a screen with no menu, worked by its own pad handlers. The dialog's
// look across the screen: the screen dimmed, a band with the yellow edge, the kicker (the words above its heading, or
// Notice), the heading (Anton, up to two lines), its words wrapped in larger body text under it, the prompt with its
// button in the hints at the band's foot - no rows (nothing to choose: its own handlers take the buttons).
void message_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height)
{
    const mirror::View& v = tracker.get_shown();
    const float left = 96.0F;
    const float text_right = kMessageTextRight;
    Style title;
    title.face = Face::kDisplay;
    title.css = kMessageTitleSize;
    title.upper = true;
    std::vector<std::string> title_lines =
        v.title.empty() ? std::vector<std::string>{} : get_wrap(title, *ctx.f, v.title, ctx.f->current_s(text_right - left));
    if (title_lines.size() > 2) {
        title_lines.resize(2);
    }
    // (the band's height from what it holds: the kicker, the heading, the words' lines, the hints)
    Style body = get_body(kPaper);
    body.css = kMessageBodySize;
    int body_lines = 0;
    for (const std::string& text : v.lines) {
        size_t at = 0;
        while (at <= text.size()) {
            const size_t end = text.find('\n', at);
            const std::string part = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
            body_lines += std::max<int>(1, static_cast<int>(get_wrap(body, *ctx.f, part, ctx.f->current_s(text_right - left)).size()));
            if (end == std::string::npos) {
                break;
            }
            at = end + 1;
        }
    }
    body_lines = std::min(body_lines, kMessageTextLines);
    const float title_h = static_cast<float>(title_lines.size()) * kMessageTitleSize * kDialogTitleLineHeight;
    const float body_h = (static_cast<float>(body_lines) * kMessageBodySize * kBodyLineHeight) +
                         (static_cast<float>(v.lines.size()) * kParagraphGap);
    const float content = kDialogTitleDrop + title_h + kDialogTextGap + body_h + kMessageHintsRoom;
    const float y0 = std::max(kMessageTopMost, (kDesignHeight - content) * kHalf);
    const float y1 = std::min(kDesignHeight - kMessageTopMost, y0 + content);
    ctx.dl->AddRectFilled(ImVec2(0.0F, 0.0F), ImVec2(window_width, window_height), get_col(kGround, kDialogDim));
    ctx.dl->AddRectFilled(ImVec2(0.0F, ctx.f->get_y(y0)), ImVec2(window_width, ctx.f->get_y(y1)),
                          get_col(kGround, kDialogBandAlpha));
    ctx.dl->AddRectFilled(ImVec2(0.0F, ctx.f->get_y(y0)), ImVec2(window_width, ctx.f->get_y(y0 + kDialogEdgeHeight)),
                          get_col(accent()));
    band_surface(ctx, {.x0 = 0.0F, .y0 = ctx.f->get_y(y0), .x1 = window_width, .y1 = ctx.f->get_y(y1)});
    if (!v.kicker.empty()) {
        sticker(ctx, v.kicker.c_str(), {.x = left, .y = y0 + kDialogStickerDrop}, style::entrance(ctx.opened, 0).dx, 1.0F);
    }
    float y = y0 + kDialogTitleDrop;
    for (const std::string& line : title_lines) {
        draw_text(ctx.dl, title, *ctx.f,
                  {.x = ctx.f->get_x(left), .y = datum(title, *ctx.f, ctx.f->get_y(y), kDialogTitleLineHeight)},
                  line.c_str());
        y += kMessageTitleSize * kDialogTitleLineHeight;
    }
    paragraphs(ctx, v.lines, {.left = left, .right = text_right},
               {.top = y + kDialogTextGap, .lines = kMessageTextLines, .colour = kPaper, .size = kMessageBodySize});
    get_hints(ctx, v.hints, {.left = left, .right = kColumnSpan}, y1 - kDialogHintsLift);
}

// (round CASSETTE) A career's level select of 3D models (Kind::LevelModels): the 3D view clear - the models flying,
// the shop's TV - and the source screen's panel at its places: THPS3's cassette menu (mainmenu.qb BuildCassetteMenu,
// laid out on its 640 x 480 screen; THPS3.exe 0x00445480 its career-mode lines), that screen centred at its 4:3 in the
// design canvas (x 160 + 1.5 x, y 1.5 y - its menus' 480 lines the canvas's 720). Each piece centred in its box as
// THPS3's just_center_x did. (round CASSETTE2, port decision D-95b) In THPS3's own look - the entry's panel look
// (front_end_models::PanelLook): its text drawers' bitmap fonts at their scale on its screen (title for the heading,
// goals_text for the lines - no bigger than THPS3 drew them, the career-menu-fonts rule), their colours and shadows,
// its medal pictures in their colours and its stat points' pips (pip.png, pip_spacing apart). A career without a look
// keeps the skin's faces with a shade under them, the medal a disc and the pips squares (round CASSETTE's draft).
namespace {

constexpr float kModelsScreenLeft = 160.0F;
constexpr float kModelsScreenScale = 1.5F;
constexpr float kModelsHeadingSize = 34.0F;
constexpr float kModelsLineSize = 22.0F;
constexpr float kModelsShadeAlpha = 0.75F;
constexpr float kModelsShadeOffset = 2.0F;
constexpr int kModelsPips = 5; // (the pips' statsmenuelement: lower 0, upper 5)
constexpr float kModelsPipSize = 9.0F;
constexpr float kModelsPipGap = 4.0F;
constexpr float kModelsMedalRadius = 9.0F;
// THPS3's layout units of a line of its goals_text lines (small.fnt at scale 1: its rows 103 - 80 apart in the panel)
constexpr float kModelsSourceLine = 23.0F;
// THPS3's medal icons' size (32 x 32, the pictures' own)
constexpr float kModelsMedalSize = 32.0F;

// A piece of THPS3's layout: its box's left and width, its top (640 x 480 units).
struct SourceBox {
    float x;
    float y;
    float w;
};

// (round CASSETTE3) A colour as THPS3 draws it on a sprite or a glyph (THPS3.exe 0x004F6110 / 0x004F62A0, its text and
// its icons alike): the texture times twice the colour, held to 1 (stage 0's colour MODULATE2X - 128 leaves a texel as it
// is, more brightens it), and the colour's alpha doubled (128 opaque) times the texel's. ImGui multiplies a texel by a
// colour of at most 1, so the colour's part goes into the texels (`scale`, held to 1 there: ui_backend::load_sprite,
// BitmapLine::texel_scale) and the vertex colour is white with the doubled alpha.
struct SourceTint {
    std::array<float, 3> scale{};
    uint32_t colour = 0;
};
SourceTint source_tint(const std::array<int, 4>& rgba)
{
    constexpr float kTwiceOverFull = 2.0F / 255.0F;
    const auto alpha = static_cast<uint32_t>(std::clamp(std::get<3>(rgba) * 2, 0, 255));
    return {.scale = {static_cast<float>(std::get<0>(rgba)) * kTwiceOverFull,
                      static_cast<float>(std::get<1>(rgba)) * kTwiceOverFull,
                      static_cast<float>(std::get<2>(rgba)) * kTwiceOverFull},
            .colour = 0x00FFFFFFU | (alpha << 24U)};
}

// A point of THPS3's layout in window px.
ImVec2 source_point(Ctx& ctx, float x, float y)
{
    return {ctx.f->get_x(kModelsScreenLeft + (x * kModelsScreenScale)), ctx.f->get_y(y * kModelsScreenScale)};
}

// `text` centred in `box`, in `style`, with its shade.
void models_text(Ctx& ctx, const Style& style, SourceBox box, const char* text)
{
    const float centre = ctx.f->get_x(kModelsScreenLeft + ((box.x + (box.w * kHalf)) * kModelsScreenScale));
    const float width = get_measure(style, *ctx.f, text);
    const float top = datum(style, *ctx.f, ctx.f->get_y(box.y * kModelsScreenScale), 1.0F);
    Style shade = style;
    shade.colour = kGround;
    shade.alpha = kModelsShadeAlpha;
    const float off = ctx.f->current_s(kModelsShadeOffset);
    draw_text(ctx.dl, shade, *ctx.f, {.x = centre - (width * kHalf) + off, .y = top + off}, text);
    draw_text(ctx.dl, style, *ctx.f, {.x = centre - (width * kHalf), .y = top}, text);
}

// `text` centred in `box` in the source's text drawer `look` (its bitmap font) - else in `style`, the skin's.
void panel_text(Ctx& ctx, const ported_career::front_end_models::PanelText& look, const Style& style, SourceBox box,
                const char* text)
{
    if (!look.font.empty()) {
        BitmapLine line;
        line.texel = ctx.f->current_s(look.scale * kModelsScreenScale);
        const SourceTint tint = source_tint(look.rgba);
        line.colour = tint.colour;
        line.texel_scale = tint.scale;
        line.shadow = {.x = look.shadow_x, .y = look.shadow_y};
        line.shadow_colour = tint.colour & 0xFF000000U; // (black, the text's alpha)
        const float width = bitmap_line(nullptr, look.font, line, text);
        if (width > 0.0F) {
            const ImVec2 at = source_point(ctx, box.x + (box.w * kHalf), box.y);
            line.at = {.x = at.x - (width * kHalf), .y = at.y};
            bitmap_line(ctx.dl, look.font, line, text);
            return;
        }
    }
    models_text(ctx, style, box, text);
}

// A picture of THPS3's (images\<name>) over `box` of its layout, in its colour (false: no such picture).
bool source_picture(Ctx& ctx, const std::string& name, maths::Rect box, const std::array<int, 4>& rgba)
{
    const SourceTint tint = source_tint(rgba);
    const Art art = name.empty() || ctx.extras->sprite == nullptr ? Art{} : ctx.extras->sprite(name, tint.scale);
    if (art.texture == 0U) {
        return false;
    }
    const ImVec2 a = source_point(ctx, box.x0, box.y0);
    const ImVec2 b = source_point(ctx, box.x1, box.y1);
    const float v0 = art.bottom_up_ ? 1.0F : 0.0F;
    ctx.dl->AddImage(static_cast<ImTextureID>(art.texture), a, b, ImVec2(0.0F, v0), ImVec2(1.0F, 1.0F - v0),
                     tint.colour);
    return true;
}

// The stat points' pips (statsmenuelement x 430 y 80 w 70 h 23, centred): THPS3's pip picture, pip_spacing apart -
// else squares in the skin's accent.
void models_pips(Ctx& ctx, const mirror::ModelsPanel& panel)
{
    const ported_career::front_end_models::PanelLook& look = panel.look;
    const Art pip = look.pip.empty() ? Art{} : art_for(*ctx.extras, look.pip);
    if (pip.texture != 0U) {
        const float w = pip.width;
        const float h = pip.height;
        const float all = (kModelsPips * w) + ((kModelsPips - 1) * look.pip_spacing);
        const float x0 = 430.0F + ((70.0F - all) * kHalf);
        const float y0 = 80.0F + ((23.0F - h) * kHalf);
        for (int i = 0; i < kModelsPips; ++i) {
            const float x = x0 + (static_cast<float>(i) * (w + look.pip_spacing));
            source_picture(ctx, look.pip, {.x0 = x, .y0 = y0, .x1 = x + w, .y1 = y0 + h},
                           i < panel.stat_points ? look.pip_lit : look.pip_unlit);
        }
        return;
    }
    const float pips_w = (kModelsPips * kModelsPipSize) + ((kModelsPips - 1) * kModelsPipGap);
    const float pip_x0 = kModelsScreenLeft + ((430.0F + 35.0F) * kModelsScreenScale) - (pips_w * kHalf);
    const float pip_y = (80.0F * kModelsScreenScale) + ((kModelsLineSize - kModelsPipSize) * kHalf);
    for (int i = 0; i < kModelsPips; ++i) {
        const float x = pip_x0 + (static_cast<float>(i) * (kModelsPipSize + kModelsPipGap));
        const ImVec2 a(ctx.f->get_x(x), ctx.f->get_y(pip_y));
        const ImVec2 b(ctx.f->get_x(x + kModelsPipSize), ctx.f->get_y(pip_y + kModelsPipSize));
        ctx.dl->AddRectFilled(a, b, get_col(kGround, kModelsShadeAlpha));
        if (i < panel.stat_points) {
            ctx.dl->AddRectFilled(a, b, get_col(accent()));
        } else {
            ctx.dl->AddRect(a, b, get_col(kPaper, kHalf));
        }
    }
}

// The best medal (iconmenuelement x 490 y 110: gold / silver / bronze, or the none one - medal 1 - 3, 0) in THPS3's
// picture and colour - else a disc.
void models_medal(Ctx& ctx, const mirror::ModelsPanel& panel)
{
    const ported_career::front_end_models::PanelLook& look = panel.look;
    const size_t which = panel.medal >= 1 && panel.medal <= 3 ? static_cast<size_t>(panel.medal - 1) : 3U;
    if (source_picture(ctx, core::at(look.medals, which),
                       {.x0 = 490.0F, .y0 = 110.0F, .x1 = 490.0F + kModelsMedalSize, .y1 = 110.0F + kModelsMedalSize},
                       core::at(look.medal_rgba, which))) {
        return;
    }
    static constexpr std::array<uint32_t, 4> kMedalColours = {0xFF5A5A5A, 0xFFE8C34A, 0xFFC9CDD2, 0xFFB87333};
    const ImVec2 at(ctx.f->get_x(kModelsScreenLeft + (500.0F * kModelsScreenScale)),
                    ctx.f->get_y((110.0F * kModelsScreenScale) + (kModelsLineSize * kHalf)));
    const float r = ctx.f->current_s(kModelsMedalRadius);
    ctx.dl->AddCircleFilled(at, r + ctx.f->current_s(1.0F), get_col(kGround, kModelsShadeAlpha));
    ctx.dl->AddCircleFilled(at, r, get_col(core::at(kMedalColours, static_cast<size_t>(std::clamp(panel.medal, 0, 3)))));
}

} // namespace

void level_models_screen(Ctx& ctx, const mirror::Tracker& tracker)
{
    const mirror::ModelsPanel& panel = tracker.get_shown().models_;
    if (panel.level.empty()) {
        return;
    }
    const ported_career::front_end_models::PanelLook& look = panel.look;
    Style heading;
    heading.face = Face::kDisplay;
    heading.css = kModelsHeadingSize;
    Style line = get_body(kPaper);
    line.css = kModelsLineSize;
    // the heading (cassette_menu_heading: x 280 y 50 w 300, its title the level's name)
    panel_text(ctx, look.heading, heading, {.x = 280.0F, .y = 50.0F, .w = 300.0F}, panel.level.c_str());
    // "Stat points:" x 280 y 80 w 150, its pips x 430 w 70, "Deck: Yes / No" x 500 w 80
    panel_text(ctx, look.line, line, {.x = 280.0F, .y = 80.0F, .w = 150.0F}, "Stat points:");
    models_pips(ctx, panel);
    panel_text(ctx, look.line, line, {.x = 500.0F, .y = 80.0F, .w = 80.0F}, panel.deck_got ? "Deck: Yes" : "Deck: No");
    if (panel.competition) {
        // "Best medal:" x 320 y 115 w 150, its medal icon at x 490 y 110 (gold / silver / bronze, or the none one)
        panel_text(ctx, look.line, line, {.x = 320.0F, .y = 115.0F, .w = 150.0F}, "Best medal:");
        models_medal(ctx, panel);
    } else {
        // "Goals completed:" x 280 y 103 w 150, "%d of 9" x 430 w 150
        panel_text(ctx, look.line, line, {.x = 280.0F, .y = 103.0F, .w = 150.0F}, "Goals completed:");
        const std::string count = std::to_string(panel.goals_won) + " of " + std::to_string(panel.goals_total);
        panel_text(ctx, look.line, line, {.x = 430.0F, .y = 103.0F, .w = 150.0F}, count.c_str());
    }
    if (!panel.open) {
        // cassette_menu_goals_left x 280 y 170 w 296: "Level is locked !!!", then what it still needs
        panel_text(ctx, look.line, line, {.x = 280.0F, .y = 170.0F, .w = 296.0F}, "Level is locked !!!");
        if (!panel.needed.empty()) {
            const float next = look.line.font.empty() ? kModelsLineSize / kModelsScreenScale : kModelsSourceLine;
            panel_text(ctx, look.line, line, {.x = 280.0F, .y = 170.0F + next, .w = 296.0F}, panel.needed.c_str());
        }
    }
}

// The skater select: the game's 3D skater stays in view where its camera puts him (THUG2's: left of centre); the
// skaters as a strip across the top, the selected one's name and stats on a panel on the other side (round SHOPCAM:
// on the left when the skater stands right of centre - THPS4's skater select frames him there, its stats on the left -
// Extras::skater_side_).
void skaters_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height)
{
    const mirror::View& v = tracker.get_shown();
    // The top: a shade for the strip and the header.
    ctx.dl->AddRectFilledMultiColor(ImVec2(0.0F, 0.0F), ImVec2(window_width, ctx.f->get_y(kSkaterTopShadeHeight)),
                                    get_col(kGround, kSkaterTopShadeAlpha), get_col(kGround, kSkaterTopShadeAlpha),
                                    get_col(kGround, 0.0F), get_col(kGround, 0.0F));
    // The panel: right of x 800, feathered from x 720 - or, the skater on the right, its mirror: left of x 480,
    // feathered to x 560.
    const bool on_left = ctx.extras != nullptr && ctx.extras->skater_side_ > 0;
    const float panel = on_left ? kDesignWidth - 800.0F : 800.0F;
    const float feather = on_left ? panel + kSkaterPanelFeather : panel - kSkaterPanelFeather;
    const ImU32 clear = get_col(kGround, 0.0F);
    const ImU32 shade = get_col(kGround, kSkaterPanelAlpha);
    ctx.dl->AddRectFilledMultiColor(ImVec2(ctx.f->get_x(std::min(panel, feather)), 0.0F),
                                    ImVec2(ctx.f->get_x(std::max(panel, feather)), window_height),
                                    on_left ? shade : clear, on_left ? clear : shade, on_left ? clear : shade,
                                    on_left ? shade : clear);
    ctx.dl->AddRectFilled(ImVec2(on_left ? 0.0F : ctx.f->get_x(panel), 0.0F),
                          ImVec2(on_left ? ctx.f->get_x(panel) : window_width, window_height), shade);
    // The foot: a shade under the hints.
    ctx.dl->AddRectFilledMultiColor(ImVec2(0.0F, ctx.f->get_y(kSkaterFootShadeTop)),
                                    ImVec2(window_width, window_height), get_col(kGround, 0.0F), get_col(kGround, 0.0F),
                                    get_col(kGround, kSkaterFootShadeAlpha), get_col(kGround, kSkaterFootShadeAlpha));

    get_header(ctx, {.x = kColumnRight, .y = kHeaderTop}, v.title.c_str(), true, nullptr);

    // The strip: every skater's name (Anton 28), the selected one centred, cut and turned.
    Style name;
    name.face = Face::kDisplay;
    name.css = kNameTextSize;
    name.upper = true;
    const float gap = 34.0F;
    std::vector<float> widths;
    float total = 0.0F;
    float selected_centre = 0.0F;
    for (size_t i = 0; i < v.rows.size(); ++i) {
        widths.push_back(get_measure(name, *ctx.f, core::at(v.rows, i).label.c_str()) / ctx.f->scale());
        if (ints::as_signed(i) == v.selected) {
            selected_centre = total + (widths.back() * kHalf);
        }
        total += widths.back() + gap;
    }
    float shift = kStripCenterX - selected_centre; // (the strip's x 0 in design px)
    shift = std::min(shift, kColumnLeft);
    shift = std::max(shift, kColumnRight - (total - gap));
    if (total - gap < kColumnSpan) {
        shift = kColumnLeft;
    }
    const float strip_top = 88.0F;
    ctx.dl->PushClipRect(ImVec2(ctx.f->get_x(0.0F), ctx.f->get_y(strip_top - kStripClipAbove)),
                         ImVec2(ctx.f->get_x(kDesignWidth), ctx.f->get_y(strip_top + kStripClipBelow)), true);
    float x = shift;
    for (size_t i = 0; i < v.rows.size(); ++i) {
        const float amount = tracker.row_amount(static_cast<int>(i));
        ImDrawList* dl = ctx.dl;
        const int start = dl->VtxBuffer.Size;
        const float line_h = 28.0F * 1.05F;
        if (amount > kVisibleThreshold) {
            get_cut(dl,
                    {.x0 = ctx.f->get_x(x - kStripCutLeadIn),
                     .y0 = ctx.f->get_y(strip_top + (line_h * kStripCutTop)),
                     .x1 = ctx.f->get_x(x - kStripCutLeadIn) +
                           ((ctx.f->current_s(core::at(widths, i) + kStripCutExtra)) * amount),
                     .y1 = ctx.f->get_y(strip_top + (line_h * kStripCutBottom))},
                    {.top = ctx.f->current_s(kStripCutTopInset), .bottom = ctx.f->current_s(kStripCutBottomInset)},
                    get_col(accent()));
        }
        Style style = name;
        style.colour = get_mix(core::at(v.rows, i).focusable ? kPaper : kMuted2, kGround, amount);
        draw_text(dl, style, *ctx.f,
                  {.x = ctx.f->get_x(x), .y = datum(style, *ctx.f, ctx.f->get_y(strip_top), kTabLineHeight)},
                  core::at(v.rows, i).label.c_str());
        if (amount > kVisibleThreshold) {
            xform(dl, start, {.x = ctx.f->get_x(x), .y = ctx.f->get_y(strip_top + (line_h * kHalf))},
                  -kRowTiltDegrees * maths::kPi / kDegreesPerHalfTurn * amount,
                  {.x = 0.0F, .y = -ctx.f->current_s(kStripTiltLift) * amount});
        }
        if (core::at(v.rows, i).focusable && x + core::at(widths, i) > 0.0F && x < kDesignWidth) {
            ctx.get_hit(Hit::Kind::kItem, static_cast<int>(i), x - kStripHitLeft, strip_top - kStripHitVertical,
                        x + core::at(widths, i) + kStripHitRight, strip_top + line_h + kStripHitVertical);
        }
        x += core::at(widths, i) + gap;
    }
    ctx.dl->PopClipRect();
    // (a rule under the strip)
    ctx.dl->AddRectFilled(ImVec2(ctx.f->get_x(kColumnLeft), ctx.f->get_y(strip_top + kColumnLeft)),
                          ImVec2(ctx.f->get_x(kColumnRight),
                                 ctx.f->get_y(strip_top + kColumnLeft) + std::max(1.0F, ctx.f->current_s(1.0F))),
                          get_col(kRule));

    // The panel: the stats as a mono table with bars, the name over it, the kicker.
    const float left = on_left ? kColumnLeft : panel + 40.0F;
    const float right = on_left ? panel - 40.0F : kColumnRight;
    // (round T3LOAD: Load Skater only when the screen takes it - its pad_option; a ported career's is its game's, or none)
    std::vector<std::string> hints = {text_tools::kHintSkater, text_tools::kHintAccept, text_tools::kHintBack};
    if (v.load_skater_hint_) {
        hints.emplace_back(text_tools::kHintLoadSkater);
    }
    float bottom =
        get_hints(ctx, hints, {.left = kColumnLeft, .right = kColumnRight}, kPanelHintsBottom) - kSkaterHintsLift;
    Style label = mono12(kMuted, false);
    label.css = kLabelTextSize;
    Style number = mono12(kPaper, false);
    number.css = kLabelTextSize;
    const int stats = static_cast<int>(v.stats.size());
    // (round CAREERFIX) the stats' rows closer together when a career's notes need the room - every note shown (THPS3's
    // three competition medals), the rows 26 at most, 18 at least
    float row_h = 26.0F;
    const float notes_top = strip_top + kColumnLeft + 24.0F;
    const float name_size = v.career_notes_.empty() ? 84.0F : 84.0F * kHalf;
    if (!v.career_notes_.empty() && stats > 0) {
        const float room = bottom - 12.0F - kPanelStackGap - (name_size * 0.85F) - kKickerGap - 44.0F - notes_top -
                           career_notes_height(v.career_notes_);
        row_h = std::clamp(room / static_cast<float>(stats), 18.0F, 26.0F);
    }
    const float table_top = bottom - (row_h * static_cast<float>(stats));
    for (int i = 0; i < stats; ++i) {
        const float top = table_top + (row_h * static_cast<float>(i));
        const float base = datum(label, *ctx.f, ctx.f->get_y(top + 4.0F), 1.3F);
        draw_text(ctx.dl, label, *ctx.f, {.x = ctx.f->get_x(left), .y = base}, core::at(v.stats, i).first.c_str());
        const int value = std::clamp(core::at(v.stats, i).second, 0, 10);
        const float bar_left = left + 110.0F;
        const float bar_right = right - 40.0F;
        const float seg = (bar_right - bar_left) / 10.0F;
        for (int k = 0; k < kStatBlockCount; ++k) {
            const float sx = bar_left + (seg * static_cast<float>(k));
            get_cut(ctx.dl,
                    {.x0 = ctx.f->get_x(sx),
                     .y0 = ctx.f->get_y(top + kStatBlockTop),
                     .x1 = ctx.f->get_x(sx + seg - kStatBlockGap),
                     .y1 = ctx.f->get_y(top + kStatBlockBottom)},
                    {.top = ctx.f->current_s(kStatBlockInset), .bottom = ctx.f->current_s(kStatBlockInset)},
                    get_col(k < value ? accent() : kRule));
        }
        const std::string text = std::to_string(core::at(v.stats, i).second);
        draw_text(ctx.dl, number, *ctx.f,
                  {.x = ctx.f->get_x(right) - get_measure(number, *ctx.f, text.c_str()), .y = base}, text.c_str());
    }
    if (stats > 0) {
        const float rule = table_top - 12.0F;
        ctx.dl->AddRectFilled(ImVec2(ctx.f->get_x(left), ctx.f->get_y(rule)),
                              ImVec2(ctx.f->get_x(right), ctx.f->get_y(rule) + std::max(1.0F, ctx.f->current_s(1.0F))),
                              get_col(kRule));
        bottom = rule - kPanelStackGap;
    }
    // (round CAREERUI: beside a career's notes the name smaller, so that they have the room - name_size above)
    const float name_top = big_name(ctx, v.big_name_, name_size, {.left = left, .right = right}, bottom,
                                    {.amount = 0.0F, .colour = accent()});
    // (round CAREERUI) in a ported career, the highlighted skater's progress in it at the panel's top - the all-skaters
    // overview: choosing one is the switch
    if (!v.career_notes_.empty()) {
        career_notes(ctx, "", v.career_notes_, {.left = left, .right = right},
                     {.x = notes_top, .y = name_top - kKickerGap - 44.0F});
    }
    std::string kicker = text_tools::kSkater;
    if (v.selected >= 0 && !core::at(v.rows, v.selected).focusable) {
        kicker += std::string(" \xC2\xB7 ") + text_tools::kLocked;
    }
    get_kicker(ctx, kicker, {.x = left, .y = name_top - kKickerGap}, {.colour = accent()});
}

// The stats screen (EDIT STATS, the story's STATS): the stats as the skater select's table - each stat's name in mono
// caps, ten slanted blocks filled to its value (the story's earned but unspent ones faint), the number - on a panel on
// the left, the selected stat marked; the points left and the selected stat big on the right; the game behind, dimmed,
// in a level. The game's scripts change the stats (Left / Right reach them); this only shows what its stars show.
// Hits: Item for a row (its index), Choice for a row's blocks - row * 16 + 0 under its value (Left), + 1 past it (Right).
void stats_screen(Ctx& ctx, const mirror::Tracker& tracker, float window_width, float window_height)
{
    const mirror::View& v = tracker.get_shown();
    if (v.over_game_) {
        ctx.dl->AddRectFilled(ImVec2(0.0F, 0.0F), ImVec2(window_width, window_height),
                              get_col(kGround, kPauseGroundDim));
    } else {
        ctx.dl->AddRectFilled(ImVec2(0.0F, 0.0F), ImVec2(window_width, window_height), get_col(kGround));
    }
    // The panel: x 0 .. 720, feathered to 800.
    const float panel = 720.0F;
    ctx.dl->AddRectFilled(ImVec2(0.0F, 0.0F), ImVec2(ctx.f->get_x(panel), window_height),
                          get_col(kGround, kStatsPanelAlpha));
    ctx.dl->AddRectFilledMultiColor(ImVec2(ctx.f->get_x(panel), 0.0F),
                                    ImVec2(ctx.f->get_x(panel + kStatsPanelFeather), window_height),
                                    get_col(kGround, kStatsPanelAlpha), get_col(kGround, 0.0F), get_col(kGround, 0.0F),
                                    get_col(kGround, kStatsPanelAlpha));
    const float rule = get_header(ctx, {.x = panel - 48.0F, .y = 40.0F}, v.title.c_str(), true, nullptr);

    // The table.
    const int row_count = static_cast<int>(v.rows.size());
    const float row_h = std::min(44.0F, (600.0F - rule - 40.0F) / static_cast<float>(std::max(row_count, 1)));
    const float table_top = rule + 36.0F;
    const float label_x = 72.0F;
    const float bar_left = 250.0F;
    const float bar_right = 590.0F;
    const float number_right = panel - 48.0F;
    const float seg = (bar_right - bar_left) / 10.0F;
    Style label = mono12(kMuted, true);
    label.css = kStatTextSize;
    Style number = mono12(kPaper, false);
    number.css = kStatTextSize;
    for (int i = 0; i < row_count; ++i) {
        const mirror::Row& row = core::at(v.rows, i);
        const float top = table_top + (row_h * static_cast<float>(i));
        const bool selected = i == v.selected;
        const float amount = tracker.row_amount(i);
        const float base = datum(label, *ctx.f, ctx.f->get_y(top + ((row_h - (16.0F * 1.3F)) * 0.5F)), 1.3F);
        if (amount > kVisibleThreshold) {
            // (the selected stat: a slanted yellow cut behind its name, a faint band across its row)
            ctx.dl->AddRectFilled(
                ImVec2(ctx.f->get_x(kColumnLeft), ctx.f->get_y(top + kStatRowBandInset)),
                ImVec2(ctx.f->get_x(number_right + kStatRowRightPad), ctx.f->get_y(top + row_h - kStatRowBandInset)),
                get_col(kPaper, kStatRowBandAlpha * amount));
            const float w = get_measure(label, *ctx.f, row.label.c_str()) / ctx.f->scale();
            get_cut(ctx.dl,
                    {.x0 = ctx.f->get_x(label_x - kStatCutLeadIn),
                     .y0 = ctx.f->get_y(top + (row_h * kStatCutTop)),
                     .x1 = ctx.f->get_x(label_x - kStatCutLeadIn) + (ctx.f->current_s(w + kStatCutExtra) * amount),
                     .y1 = ctx.f->get_y(top + (row_h * kStatCutBottom))},
                    {.top = ctx.f->current_s(kStatCutInset), .bottom = ctx.f->current_s(kStatCutInset)},
                    get_col(accent()));
        }
        Style row_label = label;
        row_label.colour = get_mix(row.focusable ? kMuted : kMuted2, kGround, amount);
        draw_text(ctx.dl, row_label, *ctx.f, {.x = ctx.f->get_x(label_x), .y = base}, row.label.c_str());
        const int value = std::clamp(row.stat_value_, 0, 10);
        const int cap = std::clamp(row.stat_cap_, value, 10);
        const float block_top = top + (row_h * 0.5F) - 7.0F;
        for (int k = 0; k < kStatsBlockCount; ++k) {
            const float sx = bar_left + (seg * static_cast<float>(k));
            ImU32 colour = 0; // (the value's blocks yellow, up to the cap faint yellow, the rest the rule's)
            if (k < value) {
                colour = get_col(accent());
            } else if (k < cap) {
                colour = get_col(accent(), kCapBlockAlpha);
            } else {
                colour = get_col(kRule);
            }
            get_cut(ctx.dl,
                    {.x0 = ctx.f->get_x(sx),
                     .y0 = ctx.f->get_y(block_top),
                     .x1 = ctx.f->get_x(sx + seg - kStatsBlockGap),
                     .y1 = ctx.f->get_y(block_top + kStatsBlockHeight)},
                    {.top = ctx.f->current_s(kStatsBlockInset), .bottom = ctx.f->current_s(kStatsBlockInset)}, colour);
        }
        const std::string text = std::to_string(value);
        Style num = number;
        num.colour = selected ? accent() : kPaper;
        draw_text(ctx.dl, num, *ctx.f,
                  {.x = ctx.f->get_x(number_right) - get_measure(num, *ctx.f, text.c_str()), .y = base}, text.c_str());
        // (the blocks: under the value Left, past it Right; the row: select / choose)
        ctx.get_hit(Hit::Kind::kChoice, i * kHitChoiceStride, bar_left - kStatBarHitPad, top,
                    bar_left + (seg * static_cast<float>(value)), top + row_h);
        ctx.get_hit(Hit::Kind::kChoice, (i * kHitChoiceStride) + 1, bar_left + (seg * static_cast<float>(value)), top,
                    bar_right + kStatBarHitPad, top + row_h);
        ctx.get_hit(Hit::Kind::kItem, i, kColumnLeft, top, number_right + kStatRowRightPad, top + row_h);
    }

    // The right: the hints, the screen's other words (the description, the story's goals), the points left, the stat.
    const float left = 800.0F;
    const float right = 1232.0F;
    std::vector<std::string> hints = {text_tools::kHintStat};
    if (v.stat_columns_ > 1 && !v.stats_editing_) {
        hints.emplace_back(text_tools::kHintColumn);
        hints.emplace_back(text_tools::kHintEditStat);
        hints.emplace_back(text_tools::kHintBack);
    } else {
        hints.emplace_back(text_tools::kHintChange);
        hints.emplace_back(v.stats_editing_ ? text_tools::kHintDone : text_tools::kHintBack);
    }
    float bottom = get_hints(ctx, hints, {.left = kColumnLeft, .right = right}, kHintsBottom) - kStatsHintsGap;
    if (v.points >= 0) {
        Style big;
        big.face = Face::kDisplay;
        big.css = kTitleTextSize;
        big.colour = v.points > 0 ? accent() : kMuted2;
        const std::string points = std::to_string(v.points);
        const float top = bottom - (72.0F * 0.95F);
        draw_text(ctx.dl, big, *ctx.f,
                  {.x = ctx.f->get_x(left), .y = datum(big, *ctx.f, ctx.f->get_y(top), kPointsLineHeight)},
                  points.c_str());
        bottom = get_kicker(ctx, text_tools::kPointsLeft, {.x = left, .y = top - kPointsKickerGap},
                            {.colour = accent()}) -
                 kPointsGap;
    }
    const float name_top = big_name(ctx, v.big_name_, 84.0F, {.left = left, .right = right}, bottom,
                                    {.amount = 0.0F, .colour = accent()});
    get_kicker(ctx, v.title, {.x = left, .y = name_top - kKickerGap}, {.colour = accent()});
    if (!v.lines.empty()) {
        paragraphs(ctx, v.lines, {.left = left, .right = right}, {.top = kStatsTextTop, .lines = kStatsTextLines});
    }
}

} // namespace internal
} // namespace frontend::new_frontend::paint
