// NOT ORIGINAL - the new front end's surfaces (ours, round GAMEUI): the textures laid over the screens (grip-tape
// grain, halftone wash, film noise), the torn paper shapes (stickers, the selection's tape) - every screen draws them
// through these, with the skin's tokens (new_frontend_style.h). See new_frontend_draw.h.

#include "frontend/new_frontend_draw.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include "frontend/new_frontend_model.h"
#include "frontend/new_frontend_style.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "base/core/checked_index.h"
#include "base/maths/rect.h"
#include "base/maths/trig.h"
#include "base/maths/vec2.h"
#include "frontend/new_frontend_draw_internal.h"

namespace frontend::new_frontend::paint {
using namespace internal;
} // namespace frontend::new_frontend::paint

namespace frontend::new_frontend::paint {
namespace {

constexpr int kTearPoints = 5;            // points down a torn end
constexpr float kTearDepth = 0.22F;       // how far a torn end bites in (a fraction of the strip's height)
constexpr float kStickerPadX = 12.0F;     // a sticker's paper past its words (design px)
constexpr float kStickerPadY = 4.0F;
constexpr float kStickerType = 22.0F;     // a header sticker's type (the display face)
constexpr float kStickerShadow = 3.0F;    // its shadow's drop
constexpr float kStickerShadowAlpha = 0.55F;
constexpr float kTapeGrainAlpha = 0.16F;  // the grit showing through the tape
constexpr float kTapeSheenAlpha = 0.14F;  // the light along its top
constexpr float kNoiseFps = 12.0F;        // the film noise moves this many times a second

// A hash of a text (a sticker's tilt and tear - the same each frame).
uint32_t text_seed(const char* text)
{
    uint32_t seed = 2166136261U;
    for (const char* c = text; c != nullptr && *c != '\0'; ++c) {
        seed = (seed ^ static_cast<uint8_t>(*c)) * 16777619U;
    }
    return seed;
}

float seeded(uint32_t seed, int index)
{
    uint32_t value = seed + (static_cast<uint32_t>(index) * 0x9E3779B9U);
    value ^= value >> 16U;
    value *= 0x85EBCA6BU;
    value ^= value >> 13U;
    return static_cast<float>(value & 0xFFFFU) / 65535.0F;
}

} // namespace
namespace internal {

// A tile repeated over `box` (window px) from `origin`, a texel `texel` window px: whole tiles, the edges' cut to the
// box; each vertex's alpha from left to right `alpha` (a fade across).
void tiled(ImDrawList* dl, Tile tile, const maths::Rect& box, maths::Vec2 origin, float texel, Ink ink, float alpha_right)
{
    const TileUv uv = tile_uv(tile);
    if (uv.texels <= 0.0F || box.x1 <= box.x0 || box.y1 <= box.y0 || ink.alpha <= kVisibleThreshold) {
        return;
    }
    const float side = uv.texels * std::max(0.5F, texel);
    const float start_x = box.x0 - std::fmod(std::fmod(box.x0 - origin.x, side) + side, side);
    const float start_y = box.y0 - std::fmod(std::fmod(box.y0 - origin.y, side) + side, side);
    const float du = uv.uv1.x - uv.uv0.x;
    const float dv = uv.uv1.y - uv.uv0.y;
    auto alpha_at = [&](float x) {
        const float t = (x - box.x0) / (box.x1 - box.x0);
        return get_col(ink.colour, ink.alpha + ((alpha_right - ink.alpha) * t));
    };
    for (float y = start_y; y < box.y1; y += side) {
        const float y0 = std::max(y, box.y0);
        const float y1 = std::min(y + side, box.y1);
        const float v0 = uv.uv0.y + (dv * (y0 - y) / side);
        const float v1 = uv.uv0.y + (dv * (y1 - y) / side);
        for (float x = start_x; x < box.x1; x += side) {
            const float x0 = std::max(x, box.x0);
            const float x1 = std::min(x + side, box.x1);
            const float u0 = uv.uv0.x + (du * (x0 - x) / side);
            const float u1 = uv.uv0.x + (du * (x1 - x) / side);
            const ImU32 left = alpha_at(x0);
            const ImU32 right = alpha_at(x1);
            dl->PrimReserve(6, 4);
            const auto base = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx);
            dl->PrimWriteVtx(ImVec2(x0, y0), ImVec2(u0, v0), left);
            dl->PrimWriteVtx(ImVec2(x1, y0), ImVec2(u1, v0), right);
            dl->PrimWriteVtx(ImVec2(x1, y1), ImVec2(u1, v1), right);
            dl->PrimWriteVtx(ImVec2(x0, y1), ImVec2(u0, v1), left);
            dl->PrimWriteIdx(base);
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(base + 1));
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(base + 2));
            dl->PrimWriteIdx(base);
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(base + 2));
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(base + 3));
        }
    }
}

// The column's surface: grip tape's grit over it (light glints and dark grains, drifting slowly), fading across the
// scrim's feather; the halftone wash in the skin's ink down the column's edge, as a photocopy's. `alpha`: the whole.
void column_surface(ImDrawList* dl, const TickCycle& f, float alpha)
{
    const style::Skin& skin = style::skin();
    const float drift = style::drift();
    const maths::Rect column{.x0 = f.get_x(0.0F), .y0 = f.get_y(0.0F), .x1 = f.get_x(kColumn), .y1 = f.get_y(kDesignHeight)};
    const maths::Rect feather{
        .x0 = f.get_x(kColumn), .y0 = f.get_y(0.0F), .x1 = f.get_x(kColumn + kScrimFeather), .y1 = f.get_y(kDesignHeight)};
    const float texel = std::max(1.0F, f.scale() * 0.75F);
    const maths::Vec2 glint_at{.x = f.get_x(0.0F) + (drift * f.current_s(18.0F)), .y = f.get_y(0.0F) - (drift * f.current_s(40.0F))};
    const maths::Vec2 grit_at{.x = glint_at.x + f.current_s(37.0F), .y = glint_at.y + f.current_s(53.0F)};
    const float glint = 0.10F * skin.grain * alpha;
    const float grit = 0.35F * skin.grain * alpha;
    tiled(dl, Tile::kGrain, column, grit_at, texel, {.colour = 0xFF000000, .alpha = grit}, grit);
    tiled(dl, Tile::kGrain, column, glint_at, texel, {.colour = 0xFFFFFFFF, .alpha = glint}, glint);
    tiled(dl, Tile::kGrain, feather, grit_at, texel, {.colour = 0xFF000000, .alpha = grit}, 0.0F);
    // (the halftone: strongest at the column's foot and its edge - a print's wash - never under the rows' words)
    const float wash = 0.22F * skin.halftone * alpha;
    const maths::Vec2 dots_at{.x = f.get_x(0.0F) - (drift * f.current_s(24.0F)), .y = f.get_y(0.0F)};
    const float dot_texel = std::max(0.5F, f.scale() * 0.5F);
    tiled(dl, Tile::kHalftone,
          {.x0 = f.get_x(kColumn - 120.0F), .y0 = f.get_y(0.0F), .x1 = f.get_x(kColumn + kScrimFeather), .y1 = f.get_y(kDesignHeight)},
          dots_at, dot_texel, {.colour = skin.halftone_ink, .alpha = 0.0F}, wash);
}

void band_surface(Ctx& ctx, const maths::Rect& band)
{
    const style::Skin& skin = style::skin();
    const TickCycle& f = *ctx.f;
    const float drift = style::drift();
    const float texel = std::max(1.0F, f.scale() * 0.75F);
    const float grit = 0.3F * skin.grain;
    tiled(ctx.dl, Tile::kGrain, band, {.x = drift * f.current_s(30.0F), .y = 0.0F}, texel, {.colour = 0xFF000000, .alpha = grit},
          grit);
    tiled(ctx.dl, Tile::kGrain, band, {.x = f.current_s(41.0F) - (drift * f.current_s(20.0F)), .y = f.current_s(17.0F)}, texel,
          {.colour = 0xFFFFFFFF, .alpha = grit * 0.25F}, grit * 0.25F);
    const float wash = 0.2F * skin.halftone;
    tiled(ctx.dl, Tile::kHalftone, {.x0 = band.x0 + ((band.x1 - band.x0) * 0.45F), .y0 = band.y0, .x1 = band.x1, .y1 = band.y1},
          {.x = band.x1 - (drift * f.current_s(24.0F)), .y = band.y0}, std::max(0.5F, f.scale() * 0.5F),
          {.colour = skin.halftone_ink, .alpha = 0.0F}, wash);
}

// The whole screen's film noise, faint, stepping a few times a second.
void noise_layer(Ctx& ctx, float window_width, float window_height)
{
    const float amount = style::skin().noise;
    if (amount <= 0.0F) {
        return;
    }
    const auto step = static_cast<int>(style::now() * kNoiseFps);
    const maths::Vec2 at{.x = seeded(0x51U, step) * 128.0F, .y = seeded(0x77U, step) * 128.0F};
    tiled(ctx.dl, Tile::kNoise, {.x0 = 0.0F, .y0 = 0.0F, .x1 = window_width, .y1 = window_height}, at, 1.0F,
          {.colour = 0xFFFFFFFF, .alpha = amount}, amount);
}

// A torn strip (window px): straight top and bottom, its ends torn - a few points each, bitten in by up to kTearDepth of
// its height. `seed` picks the tear (the same each frame).
void torn_strip(ImDrawList* dl, const maths::Rect& box, uint32_t seed, ImU32 colour)
{
    const float height = box.y1 - box.y0;
    const float bite = height * kTearDepth;
    std::array<ImVec2, (2 * kTearPoints) + 2> points{};
    size_t n = 0;
    // (the right end, top to bottom, then the left, bottom to top)
    for (int i = 0; i <= kTearPoints; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kTearPoints);
        core::at(points, n++) = ImVec2(box.x1 - (seeded(seed, i) * bite), box.y0 + (height * t));
    }
    for (int i = kTearPoints; i >= 0; --i) {
        const float t = static_cast<float>(i) / static_cast<float>(kTearPoints);
        core::at(points, n++) = ImVec2(box.x0 + (seeded(seed, i + 17) * bite), box.y0 + (height * t));
    }
    dl->AddConcavePolyFilled(points.data(), static_cast<int>(n), colour);
}

// The selection's tape (window px): a torn strip in the accent, the grit showing through it, light along its top.
void tape(Ctx& ctx, const maths::Rect& box, uint32_t colour, uint32_t seed)
{
    torn_strip(ctx.dl, box, seed, get_col(colour));
    const float height = box.y1 - box.y0;
    const float inset = height * kTearDepth;
    const maths::Rect inner{.x0 = box.x0 + inset, .y0 = box.y0, .x1 = box.x1 - inset, .y1 = box.y1};
    tiled(ctx.dl, Tile::kGrain, inner, {.x = box.x0, .y = box.y0}, std::max(1.0F, ctx.f->scale() * 0.6F),
          {.colour = 0xFF000000, .alpha = kTapeGrainAlpha * std::max(0.3F, style::skin().grain)},
          kTapeGrainAlpha * std::max(0.3F, style::skin().grain));
    ctx.dl->AddRectFilledMultiColor(ImVec2(inner.x0, inner.y0), ImVec2(inner.x1, inner.y0 + (height * 0.35F)),
                                    get_col(0xFFFFFFFF, kTapeSheenAlpha), get_col(0xFFFFFFFF, kTapeSheenAlpha),
                                    get_col(0xFFFFFFFF, 0.0F), get_col(0xFFFFFFFF, 0.0F));
}

// A sticker: `text` in the display face on a torn strip of the skin's sticker paper, a shadow under it, slapped on at a
// slight angle (from the text: the same each frame). Its left at design x `at.x`, its top at design y `at.y`; `dx` the
// entrance's slide (design px) and `alpha`. Returns its right (design x).
float sticker(Ctx& ctx, const char* text, maths::Vec2 at, float dx, float alpha)
{
    const style::Skin& skin = style::skin();
    const TickCycle& f = *ctx.f;
    Style words;
    words.face = Face::kDisplay;
    words.css = kStickerType;
    words.upper = true;
    words.colour = skin.sticker_ink;
    words.alpha = alpha;
    words.tracking = 0.5F;
    const float width = get_measure(words, f, text) / f.scale();
    const float height = (kStickerType * 1.1F) + (2.0F * kStickerPadY);
    const maths::Rect paper{.x0 = f.get_x(at.x + dx),
                            .y0 = f.get_y(at.y),
                            .x1 = f.get_x(at.x + dx + width + (2.0F * kStickerPadX)),
                            .y1 = f.get_y(at.y + height)};
    const uint32_t seed = text_seed(text);
    const float degrees = -1.0F - (seeded(seed, 3) * 1.8F);
    ImDrawList* dl = ctx.dl;
    const int start = dl->VtxBuffer.Size;
    const float drop = f.current_s(kStickerShadow);
    torn_strip(dl, {.x0 = paper.x0 + drop, .y0 = paper.y0 + drop, .x1 = paper.x1 + drop, .y1 = paper.y1 + drop}, seed,
               get_col(0xFF000000, kStickerShadowAlpha * alpha));
    torn_strip(dl, paper, seed, get_col(skin.sticker, alpha));
    tiled(dl, Tile::kGrain, {.x0 = paper.x0 + f.current_s(6.0F), .y0 = paper.y0, .x1 = paper.x1 - f.current_s(6.0F), .y1 = paper.y1},
          {.x = paper.x0, .y = paper.y0}, std::max(1.0F, f.scale() * 0.6F), {.colour = 0xFF000000, .alpha = 0.08F * alpha},
          0.08F * alpha);
    draw_text(dl, words, f,
              {.x = f.get_x(at.x + dx + kStickerPadX), .y = datum(words, f, f.get_y(at.y + kStickerPadY), 1.1F)}, text);
    xform(dl, start, {.x = (paper.x0 + paper.x1) * kHalf, .y = (paper.y0 + paper.y1) * kHalf},
          degrees * maths::kPi / kDegreesPerHalfTurn, {.x = 0.0F, .y = 0.0F});
    return at.x + dx + width + (2.0F * kStickerPadX);
}

uint32_t accent() { return style::skin().accent; }

} // namespace internal
} // namespace frontend::new_frontend::paint
