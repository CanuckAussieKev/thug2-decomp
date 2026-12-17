// NOT ORIGINAL - the board wipes' boards: see board_wipe_boards.h.
#include "platform/board_wipe_boards.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <numbers>
#include <span>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "platform/spray_paint.h"

namespace board_wipe {

namespace {

using spray::kOpaque;
using spray::Layer;
using spray::Point;
using spray::Random;
using spray::Shape;

constexpr float kTurn = 2.0F * std::numbers::pi_v<float>;
constexpr float kDeckWide = 1040.0F; // (a side's picture: the deck in the middle, room round it)
constexpr float kDeckHigh = 400.0F;

constexpr uint32_t kBlack = 0x000000U;
constexpr uint32_t kInk = 0x101013U;
constexpr uint32_t kChrome = 0xC4C9CEU;
constexpr uint32_t kGraphic = 0xE8641BU;
constexpr uint32_t kWheel = 0xECE9E0U;
constexpr uint32_t kBolt = 0xC9CDD0U;
constexpr uint32_t kDabSeeds = 77U; // (a can's five kinds of dab)

struct Bend {
    Point first;
    Point second;
    Point end;
};

Outlined popsicle()
{
    constexpr Point kStart{.x = -330.0F, .y = -122.0F};
    constexpr std::array<Bend, 6> kBends{{
        {.first = {.x = -120.0F, .y = -127.0F}, .second = {.x = 120.0F, .y = -127.0F}, .end = {.x = 330.0F, .y = -122.0F}},
        {.first = {.x = 430.0F, .y = -118.0F}, .second = {.x = 478.0F, .y = -70.0F}, .end = {.x = 478.0F, .y = 0.0F}},
        {.first = {.x = 478.0F, .y = 70.0F}, .second = {.x = 430.0F, .y = 118.0F}, .end = {.x = 330.0F, .y = 122.0F}},
        {.first = {.x = 120.0F, .y = 127.0F}, .second = {.x = -120.0F, .y = 127.0F}, .end = {.x = -330.0F, .y = 122.0F}},
        {.first = {.x = -424.0F, .y = 116.0F}, .second = {.x = -468.0F, .y = 66.0F}, .end = {.x = -468.0F, .y = 0.0F}},
        {.first = {.x = -468.0F, .y = -66.0F}, .second = {.x = -424.0F, .y = -116.0F}, .end = kStart},
    }};
    constexpr int kPieces = 24; // (a bend's)
    Outlined out;
    Point from = kStart;
    for (const Bend& bend : kBends) {
        for (int i = 0; i < kPieces; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kPieces);
            const float left = 1.0F - t;
            const auto along = [t, left](float a, float b, float c, float d) {
                return (left * left * left * a) + (3.0F * left * left * t * b) + (3.0F * left * t * t * c) + (t * t * t * d);
            };
            out.push_back({.x = along(from.x, bend.first.x, bend.second.x, bend.end.x),
                           .y = along(from.y, bend.first.y, bend.second.y, bend.end.y)});
        }
        from = bend.end;
    }
    return out;
}

Outlined disc(Point middle, float radius)
{
    return round_box({.x = middle.x - radius, .y = middle.y - radius}, {.x = radius * 2.0F, .y = radius * 2.0F}, radius);
}

// Drawing in units on a picture whose middle is (0, 0).
class Painter {
public:
    Painter(Layer* layer, float scale) : layer_(layer), scale_(scale) {}

    [[nodiscard]] float scale() const { return scale_; }
    [[nodiscard]] Shape shape(const Outlined& outline) const
    {
        std::vector<Point> corners;
        corners.reserve(outline.size());
        std::ranges::transform(outline, std::back_inserter(corners), [this](Point at) { return place(at); });
        return Shape(std::move(corners));
    }
    void fill(const Outlined& outline, uint32_t rgb, float alpha = 1.0F)
    {
        spray::fill(layer_, {.from = 0, .to = layer_->height}, shape(outline), rgb, alpha);
    }
    void dab(const spray::Dab& dab, Point at, uint32_t rgb)
    {
        const Point middle = place(at);
        spray::put_dab(layer_, {.from = 0, .to = layer_->height},
                       {.dab = &dab, .x = static_cast<int>(std::lround(middle.x)), .y = static_cast<int>(std::lround(middle.y)), .rgb = rgb});
    }

private:
    [[nodiscard]] Point place(Point at) const
    {
        return {.x = (static_cast<float>(layer_->width) / 2.0F) + (at.x * scale_), .y = (static_cast<float>(layer_->height) / 2.0F) + (at.y * scale_)};
    }

    Layer* layer_;
    float scale_;
};

// A grip sheet: near black, sparkling where a grain catches the light.
void draw_grip(Painter* painter)
{
    painter->fill(box({.x = -kDeckWide / 2.0F, .y = -kDeckHigh / 2.0F}, {.x = kDeckWide, .y = kDeckHigh}), 0x17171AU);
    Random random(9);
    constexpr int kGrains = 52000; // (a sheet of 1280 x 720; those off the board aren't drawn)
    for (int i = 0; i < kGrains; ++i) {
        const float kind = random();
        uint32_t rgb = 0x08080AU;
        if (kind > 0.985F) {
            rgb = 0xB9BBC2U;
        } else if (kind > 0.8F) {
            rgb = 0x3B3C42U;
        } else if (kind > 0.4F) {
            rgb = 0x222226U;
        }
        const float x = (random() - 0.5F) * 1280.0F;
        const float y = (random() - 0.5F) * 720.0F;
        const float wide = 1.0F + (random() * 1.6F);
        const float high = 1.0F + (random() * 1.6F);
        if (std::abs(x) < 490.0F && std::abs(y) < 140.0F) {
            painter->fill(box({.x = x, .y = y}, {.x = wide, .y = high}), rgb);
        }
    }
}

void draw_bolts(Painter* painter, float truck, float apart)
{
    for (const float at : {-truck, truck}) {
        for (const float along : {-apart, apart}) {
            for (const float down : {-18.0F, 18.0F}) {
                painter->fill(disc({.x = at + along, .y = down + 1.0F}, 8.0F), 0x0A0A0CU);
                painter->fill(disc({.x = at + along, .y = down}, 6.0F), kBolt);
            }
        }
    }
}

// SKATE, a stroke or two a letter, each in a box 1 wide and 1.4 high.
struct Stroke {
    std::size_t letter = 0;
    std::size_t count = 0;
    std::array<Point, 9> points;
};
constexpr std::array<Stroke, 8> kSkate{{
    {.letter = 0, .count = 8, .points = {{{0.95F, 0.2F}, {0.6F, 0.0F}, {0.15F, 0.2F}, {0.3F, 0.6F}, {0.85F, 0.85F}, {0.75F, 1.3F}, {0.3F, 1.42F}, {-0.05F, 1.2F}}}},
    {.letter = 1, .count = 3, .points = {{{0.1F, -0.05F}, {0.16F, 0.7F}, {0.08F, 1.5F}}}},
    {.letter = 1, .count = 5, .points = {{{0.98F, -0.08F}, {0.5F, 0.5F}, {0.14F, 0.78F}, {0.55F, 0.98F}, {1.08F, 1.5F}}}},
    {.letter = 2, .count = 5, .points = {{{-0.05F, 1.48F}, {0.3F, 0.6F}, {0.55F, -0.08F}, {0.75F, 0.6F}, {1.0F, 1.5F}}}},
    {.letter = 2, .count = 3, .points = {{{0.02F, 0.98F}, {0.5F, 0.86F}, {1.05F, 0.92F}}}},
    {.letter = 3, .count = 3, .points = {{{-0.12F, 0.1F}, {0.5F, 0.0F}, {1.15F, 0.06F}}}},
    {.letter = 3, .count = 3, .points = {{{0.5F, 0.0F}, {0.54F, 0.8F}, {0.44F, 1.5F}}}},
    {.letter = 4, .count = 9, .points = {{{0.98F, 0.06F}, {0.45F, 0.02F}, {0.1F, 0.3F}, {0.2F, 0.64F}, {0.6F, 0.68F}, {0.2F, 0.76F}, {0.02F, 1.14F}, {0.4F, 1.44F}, {1.02F, 1.3F}}}},
}};

// The graphic: chrome letters, black round them.
void draw_letters(Painter* painter)
{
    constexpr Point kAt{.x = -178.0F, .y = -62.0F};
    constexpr Point kLetter{.x = 62.0F, .y = 104.0F};
    constexpr float kLetterStep = 76.0F;
    constexpr float kSlant = 0.12F;
    constexpr float kFat = 24.0F;
    constexpr std::size_t kKinds = 5;
    Random random(17);
    for (const auto& [rgb, radius] : {std::pair{kInk, kFat * 1.5F}, std::pair{kChrome, kFat}}) {
        std::vector<spray::Dab> caps;
        caps.reserve(kKinds);
        for (uint32_t kind = 0; kind < kKinds; ++kind) {
            caps.push_back(spray::make_dab(radius * painter->scale(), spray::Cap::kSkinny, (kind * kDabSeeds) + 905U, static_cast<float>(kind)));
        }
        for (const Stroke& stroke : kSkate) {
            const auto letter = static_cast<float>(stroke.letter);
            const float shaky = stroke.letter % 2 == 1 ? -0.03F : 0.03F; // (every other letter a little higher)
            std::vector<Point> points;
            for (const Point& at : std::span(stroke.points).first(stroke.count)) {
                points.push_back({.x = kAt.x + (letter * kLetterStep) + (at.x * kLetter.x) + ((1.0F - at.y) * kLetter.y * kSlant),
                                  .y = kAt.y + ((at.y + shaky) * kLetter.y)});
            }
            for (const Point& at : spray::curve(points, kFat * 0.16F)) {
                painter->dab(core::at(caps, static_cast<std::size_t>(random() * static_cast<float>(kKinds))), at, rgb);
            }
        }
    }
}

void draw_truck(Painter* painter, float at)
{
    painter->fill(box({.x = at - 40.0F, .y = -98.0F}, {.x = 88.0F, .y = 206.0F}), kBlack, 0.35F);
    painter->fill(box({.x = at - 42.0F, .y = -34.0F}, {.x = 84.0F, .y = 68.0F}), 0x9BA1A6U);
    painter->fill({{.x = at - 13.0F, .y = -92.0F},
                   {.x = at + 13.0F, .y = -92.0F},
                   {.x = at + 26.0F, .y = 0.0F},
                   {.x = at + 13.0F, .y = 92.0F},
                   {.x = at - 13.0F, .y = 92.0F},
                   {.x = at - 26.0F, .y = 0.0F}},
                  0xC9CED2U);
    painter->fill(disc({.x = at, .y = 0.0F}, 15.0F), 0x5F656AU);
    for (const float wheel : {-92.0F, 92.0F}) {
        painter->fill(round_box({.x = at - 31.0F, .y = wheel - 19.0F}, {.x = 62.0F, .y = 38.0F}, 10.0F), kWheel);
        painter->fill(box({.x = at - 31.0F, .y = wheel + 6.0F}, {.x = 62.0F, .y = 13.0F}), kBlack, 0.18F);
    }
}

// The other side: a checked nose and tail, the graphic, what the rails have done to it, trucks and wheels.
void draw_underside(Painter* painter)
{
    painter->fill(box({.x = -500.0F, .y = -200.0F}, {.x = 1000.0F, .y = 400.0F}), kGraphic);
    for (int i = 0; i < 7; ++i) {
        for (int j = -5; j < 5; ++j) {
            if (((i + j) % 2) != 0) {
                for (const float x : {-500.0F + (static_cast<float>(i) * 22.0F), 478.0F - (static_cast<float>(i) * 22.0F)}) {
                    painter->fill(box({.x = x, .y = static_cast<float>(j) * 40.0F}, {.x = 22.0F, .y = 40.0F}), kInk);
                }
            }
        }
    }
    draw_letters(painter);
    Random random(18);
    constexpr int kScratches = 46;
    for (int i = 0; i < kScratches; ++i) {
        const float x = (random() - 0.5F) * 480.0F;
        const float y = (random() - 0.5F) * 240.0F;
        const float along = 20.0F + (random() * 80.0F);
        painter->fill(line({.x = x, .y = y}, {.x = x + along, .y = y + ((random() - 0.5F) * 10.0F)}, 2.0F), 0x2A2320U, 0.5F);
    }
    draw_truck(painter, -290.0F);
    draw_truck(painter, 290.0F);
}

// The light on it: a shine from above, dull further down, in shadow below.
void draw_light(Layer* layer, float scale)
{
    constexpr float kHalf = 130.0F;   // (from the board's middle to where the light starts and ends)
    constexpr float kShineEnds = 0.3F; // (of the way down)
    for (int y = 0; y < layer->height; ++y) {
        const float down = (static_cast<float>(y) + 0.5F - (static_cast<float>(layer->height) / 2.0F)) / scale;
        const float at = std::clamp((down + kHalf) / (kHalf * 2.0F), 0.0F, 1.0F);
        const float below = std::max(0.0F, (at - kShineEnds) / (1.0F - kShineEnds));
        const float part = at < kShineEnds ? 0.13F * (1.0F - (at / kShineEnds)) : 0.3F * below;
        const uint32_t colour = kOpaque | spray::shade(0xFFFFFFU, 1.0F - below);
        const std::span<uint32_t> row = layer->row(y);
        std::ranges::transform(row, row.begin(), [colour, much = static_cast<uint32_t>(std::lround(part * static_cast<float>(spray::kWhole)))](
                                                     uint32_t had) { return spray::mixed(had, colour, much); });
    }
}

// The paint that got on it: dabs round its edge.
void draw_overspray(Painter* painter, DeckShape shape, uint32_t paint)
{
    if (shape == DeckShape::kRound) {
        constexpr std::array<Point, 8> kPlaces{{{.x = -470.0F, .y = -110.0F},
                                                {.x = -300.0F, .y = 122.0F},
                                                {.x = 0.0F, .y = -126.0F},
                                                {.x = 260.0F, .y = 124.0F},
                                                {.x = 470.0F, .y = 60.0F},
                                                {.x = 120.0F, .y = 122.0F},
                                                {.x = -120.0F, .y = -124.0F},
                                                {.x = 440.0F, .y = -110.0F}}};
        uint32_t seed = 5U;
        for (const Point& at : kPlaces) {
            painter->dab(spray::make_dab(90.0F * painter->scale(), spray::Cap::kFat, seed, 0.0F), at, paint);
            seed += kDabSeeds;
        }
        return;
    }
    Random random(31);
    constexpr int kDabs = 64;
    for (int i = 0; i < kDabs; ++i) {
        const float angle = static_cast<float>(i) / static_cast<float>(kDabs) * kTurn;
        const auto along = [](float part, float reach) { return std::copysign(std::sqrt(std::abs(part)), part) * reach; };
        const float radius = 58.0F + (random() * 52.0F);
        const float turned = random() * kTurn;
        const auto kind = static_cast<uint32_t>(random() * 5.0F);
        painter->dab(spray::make_dab(radius * painter->scale(), spray::Cap::kFat, (kind * kDabSeeds) + 5U, turned),
                     {.x = along(std::cos(angle), 500.0F), .y = along(std::sin(angle), 156.0F)}, paint);
    }
}

// Only what is on the board kept, its edge smoothed.
void cut_out(Layer* layer, const Shape& shape)
{
    std::vector<uint8_t> covered(static_cast<std::size_t>(layer->width));
    for (int y = 0; y < layer->height; ++y) {
        std::ranges::fill(covered, uint8_t{0});
        int first = 0;
        int last = 0;
        static_cast<void>(shape.cover(y, covered, &first, &last));
        const std::span<uint32_t> row = layer->row(y);
        std::ranges::transform(row, covered, row.begin(), [](uint32_t had, uint8_t cover) { return spray::scaled(had, spray::part_of(cover)); });
    }
}

// A band along an outline, half of it on either side: round it outside, then back inside.
Outlined edge_of(const Outlined& outline, float width)
{
    const std::size_t count = outline.size();
    const auto moved = [&](std::size_t i, float out) {
        const Point before = core::at(outline, (i + count - 1) % count);
        const Point after = core::at(outline, (i + 1) % count);
        const float length = std::max(1e-3F, std::hypot(after.x - before.x, after.y - before.y));
        const Point at = core::at(outline, i % count);
        return Point{.x = at.x + ((after.y - before.y) / length * out), .y = at.y - ((after.x - before.x) / length * out)};
    };
    Outlined band;
    for (std::size_t i = 0; i <= count; ++i) {
        band.push_back(moved(i % count, width / 2.0F));
    }
    for (std::size_t i = count + 1; i > 0; --i) {
        band.push_back(moved((i - 1) % count, -width / 2.0F));
    }
    return band;
}

} // namespace

Outlined box(Point corner, Point size)
{
    return {corner, {.x = corner.x + size.x, .y = corner.y}, {.x = corner.x + size.x, .y = corner.y + size.y}, {.x = corner.x, .y = corner.y + size.y}};
}

Outlined round_box(Point corner, Point size, float radius)
{
    constexpr int kPieces = 16; // (a corner's)
    constexpr float kQuarter = kTurn / 4.0F;
    radius = std::min({radius, size.x / 2.0F, size.y / 2.0F});
    const std::array<Point, 4> middles{{{.x = corner.x + size.x - radius, .y = corner.y + size.y - radius},
                                        {.x = corner.x + radius, .y = corner.y + size.y - radius},
                                        {.x = corner.x + radius, .y = corner.y + radius},
                                        {.x = corner.x + size.x - radius, .y = corner.y + radius}}};
    Outlined out;
    float start = 0.0F;
    for (const Point& middle : middles) {
        for (int i = 0; i <= kPieces; ++i) {
            const float angle = start + (kQuarter * static_cast<float>(i) / static_cast<float>(kPieces));
            out.push_back({.x = middle.x + (std::cos(angle) * radius), .y = middle.y + (std::sin(angle) * radius)});
        }
        start += kQuarter;
    }
    return out;
}

Outlined line(Point from, Point to, float width)
{
    Outlined out;
    constexpr int kPieces = 10; // (an end's)
    const float angle = std::atan2(to.y - from.y, to.x - from.x);
    for (const auto& [end, turned] : {std::pair{to, angle - (kTurn / 4.0F)}, std::pair{from, angle + (kTurn / 4.0F)}}) {
        for (int i = 0; i <= kPieces; ++i) {
            const float at = turned + (kTurn * 0.5F * static_cast<float>(i) / static_cast<float>(kPieces));
            out.push_back({.x = end.x + (std::cos(at) * width / 2.0F), .y = end.y + (std::sin(at) * width / 2.0F)});
        }
    }
    return out;
}

Outlined deck_outline(DeckShape shape)
{
    return shape == DeckShape::kRound ? round_box({.x = -470.0F, .y = -122.0F}, {.x = 940.0F, .y = 244.0F}, 122.0F) : popsicle();
}

Layer paint_side(DeckShape shape, Side side, uint32_t paint, bool sprayed, float scale)
{
    Layer layer(static_cast<int>(kDeckWide * scale), static_cast<int>(kDeckHigh * scale));
    Painter painter(&layer, scale);
    const Outlined outline = deck_outline(shape);
    if (side == Side::kGrip) {
        draw_grip(&painter);
    } else {
        draw_underside(&painter);
    }
    if (shape == DeckShape::kRound) {
        if (sprayed) {
            draw_overspray(&painter, shape, paint);
        }
        draw_bolts(&painter, 300.0F, 26.0F); // (clean: the paint is under them)
        cut_out(&layer, painter.shape(outline));
        return layer;
    }
    if (side == Side::kGrip) {
        draw_bolts(&painter, 290.0F, 28.0F);
    }
    draw_light(&layer, scale);
    if (sprayed) {
        draw_overspray(&painter, shape, paint);
    }
    cut_out(&layer, painter.shape(outline));
    painter.fill(edge_of(outline, 3.0F), kBlack, 0.55F);
    return layer;
}

} // namespace board_wipe
