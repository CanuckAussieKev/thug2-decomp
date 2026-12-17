// NOT ORIGINAL - what a board wipe shows: see board_wipe_scene.h.
#include "platform/board_wipe_scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <memory>
#include <numbers>
#include <span>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/parallel_for.h"
#include "platform/board_wipe_boards.h"
#include "platform/spray_paint.h"

namespace board_wipe {

namespace {

using spray::kOpaque;
using spray::kWhole;
using spray::Layer;
using spray::Point;
using spray::Random;
using spray::Rows;
using spray::Shape;

constexpr float kTurn = 2.0F * std::numbers::pi_v<float>;
constexpr float kWide = 1280.0F; // (the units: board_wipe_scene.h)
constexpr float kHigh = 720.0F;

// --- the boards and their timing ---------------------------------------------------------------------------------------

struct Look {
    DeckShape shape;
    uint32_t paint;
    float drip_shade; // (the drips: the paint, darker)
    int drips;
    double cover;
    double open;
    double spray_from; // the can going over the picture,
    double spray_time;
    double seal_from; // then what it missed filled in
    double seal_time;
    double drips_from;
    double hole_from; // (after the board began to go)
};
constexpr std::array<Look, kBoardCount> kBoards{{
    {.shape = DeckShape::kRound,
     .paint = 0xE8641BU,
     .drip_shade = 0.72F,
     .drips = 14,
     .cover = 0.85,
     .open = 0.65,
     .spray_from = 0.16,
     .spray_time = 0.56,
     .seal_from = 0.6,
     .seal_time = 0.24,
     .drips_from = 0.4,
     .hole_from = 0.0},
    {.shape = DeckShape::kPopsicle,
     .paint = 0x5B3592U,
     .drip_shade = 0.58F,
     .drips = 13,
     .cover = 0.8,
     .open = 0.7,
     .spray_from = 0.16,
     .spray_time = 0.54,
     .seal_from = 0.58,
     .seal_time = 0.22,
     .drips_from = 0.45,
     .hole_from = 0.06},
    {.shape = DeckShape::kPopsicle,
     .paint = 0x1D57B5U,
     .drip_shade = 0.58F,
     .drips = 13,
     .cover = 0.8,
     .open = 0.7,
     .spray_from = 0.16,
     .spray_time = 0.54,
     .seal_from = 0.58,
     .seal_time = 0.22,
     .drips_from = 0.45,
     .hole_from = 0.0},
}};
const Look& look_of(Board board) { return core::at(kBoards, static_cast<std::size_t>(board)); }

constexpr double kFadeSeconds = 0.14; // (the last paint, as the hole reaches the edges)
constexpr float kCanRadius = 178.0F;
constexpr float kCanStep = 28.0F; // (between a stroke's dabs)
constexpr float kTurnsAcross = 7.0F;
constexpr uint32_t kDabPart = 205U; // (0.8 of a dab at a time)
constexpr float kLean = -0.2F;      // the board on the wall
constexpr double kDropSeconds = 0.18;
constexpr float kDropScale = 1.5F; // (it comes from the one who holds it)
constexpr int kBandRows = 24;      // (a thread's share of the window at a time)

float fraction(double value) { return static_cast<float>(std::clamp(value, 0.0, 1.0)); }
float ease(float u) { return u * u * (3.0F - (2.0F * u)); }
uint32_t as_part(float part) { return static_cast<uint32_t>(std::lround(part * static_cast<float>(kWhole))); }

// --- where the board is ----------------------------------------------------------------------------------------------

struct Pose {
    Point at{.x = kWide / 2.0F, .y = kHigh / 2.0F};
    float turned = kLean;
    float scale = 1.0F;
    float flip = 1.0F; // (how wide it looks: 1 flat on the wall)
    float lift = 0.0F; // (off the wall: its shadow)
    Side side = Side::kGrip;
    bool there = false;
};
bool same(const Pose& a, const Pose& b)
{
    const std::array<float, 6> is{a.at.x, a.at.y, a.turned, a.scale, a.flip, a.lift};
    const std::array<float, 6> was{b.at.x, b.at.y, b.turned, b.scale, b.flip, b.lift};
    return a.there == b.there && a.side == b.side && is == was;
}

// How far it has rolled, `since` seconds after it was let go.
float rolled(double since) { return std::pow(fraction(since / 0.36), 1.7F) * 1500.0F; }

// Put on the wall by `time`; then, `opened` seconds after it began to go, each board's own way.
Pose pose_of(Board board, double time, double opened)
{
    Pose pose;
    const float down = ease(fraction(time / kDropSeconds));
    pose.scale = kDropScale - ((kDropScale - 1.0F) * down);
    pose.lift = 1.0F - down;
    pose.there = time > 0.0;
    if (opened <= 0.0) {
        return pose;
    }
    switch (board) {
    case Board::kOriginal: { // picked up
        const float u = ease(fraction(opened / 0.26));
        pose.at.y -= u * 760.0F;
        pose.turned -= u * 0.35F;
        pose.scale += u * 0.4F;
        pose.lift += u;
        pose.there = u < 1.0F;
        break;
    }
    case Board::kKickflip: { // a turn and a half, up and away
        const float u = fraction(opened / 0.62);
        const float facing = std::cos(u * kTurn * 1.5F);
        pose.at.x += u * 120.0F;
        pose.at.y += (u * u * u * 900.0F) - (std::sin(u * 2.5F) * 330.0F);
        pose.turned -= u * 0.25F;
        pose.scale -= u * 0.12F;
        pose.flip = std::max(0.05F, std::abs(facing));
        pose.lift += u;
        pose.side = facing >= 0.0F ? Side::kGrip : Side::kUnderside;
        pose.there = u < 1.0F;
        break;
    }
    case Board::kRidesAway: {
        const float gone = rolled(opened);
        pose.at.x += gone * std::cos(kLean);
        pose.at.y += gone * std::sin(kLean);
        pose.there = gone < 1400.0F;
        break;
    }
    }
    return pose;
}

// The holes in the paint, round the board's place on the wall.
std::vector<Outlined> holes_of(Board board, const Outlined& outline, double opened)
{
    const double since = opened - look_of(board).hole_from;
    if (opened <= 0.0 || since <= 0.0) {
        return {};
    }
    if (board == Board::kRidesAway) {
        std::vector<Outlined> holes{outline, box({.x = 0.0F, .y = -124.0F}, {.x = rolled(since), .y = 248.0F})};
        if (const float u = fraction((since - 0.22) / 0.44); u > 0.0F) {
            const float high = 124.0F + (std::pow(u, 1.8F) * 720.0F);
            holes.push_back(round_box({.x = -478.0F - (u * 700.0F), .y = -high}, {.x = 2600.0F, .y = high * 2.0F}, 122.0F));
        }
        return holes;
    }
    // the board's own outline, then bigger and bigger
    const float late = std::max(0.0F, (fraction(since / 0.6) - 0.35F) / 0.65F);
    const float times = 1.0F + (late * late * 7.0F);
    Outlined hole = outline;
    std::ranges::for_each(hole, [times](Point& at) { at = {.x = at.x * times, .y = at.y * times}; });
    return {hole};
}

// --- the board's shadow ----------------------------------------------------------------------------------------------

// How much light each place misses, a pixel of it `step` of the window's across.
struct Shade {
    int step = 1;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> dark;
};

void blur_line(std::span<const uint8_t> from, std::span<uint8_t> to, int radius)
{
    const int size = static_cast<int>(from.size());
    const int window = (radius * 2) + 1;
    int sum = 0;
    for (int i = -radius; i < size; ++i) {
        sum += i + radius < size ? core::at(from, i + radius) : 0;
        sum -= i - radius - 1 >= 0 ? core::at(from, i - radius - 1) : 0;
        if (i >= 0) {
            core::at(to, i) = static_cast<uint8_t>(sum / window);
        }
    }
}

// Along every row, then every column, three boxes each time: near enough a bell.
void blur(Shade* shade, int radius)
{
    if (radius < 1) {
        return;
    }
    const auto wide = static_cast<std::size_t>(shade->width);
    const auto high = static_cast<std::size_t>(shade->height);
    constexpr int kTimes = 3;
    core::parallel_for(high, [&](std::size_t y) {
        std::vector<uint8_t> was(wide);
        const std::span<uint8_t> row = std::span(shade->dark).subspan(y * wide, wide);
        for (int i = 0; i < kTimes; ++i) {
            std::ranges::copy(row, was.begin());
            blur_line(was, row, radius);
        }
    });
    core::parallel_for(wide, [&](std::size_t x) {
        std::vector<uint8_t> column(high);
        std::vector<uint8_t> was(high);
        for (std::size_t y = 0; y < high; ++y) {
            core::at(column, y) = core::at(shade->dark, (y * wide) + x);
        }
        for (int i = 0; i < kTimes; ++i) {
            was = column;
            blur_line(was, column, radius);
        }
        for (std::size_t y = 0; y < high; ++y) {
            core::at(shade->dark, (y * wide) + x) = core::at(column, y);
        }
    });
}

// A row of the window's shadow, between the shade's pixels.
void shade_row(const Shade& shade, float y, uint32_t part, std::span<uint32_t> out)
{
    const float down = std::clamp((y / static_cast<float>(shade.step)) - 0.5F, 0.0F, static_cast<float>(shade.height - 1));
    const auto top = static_cast<std::size_t>(down);
    const std::size_t under = std::min(top + 1, static_cast<std::size_t>(shade.height - 1));
    const auto low_part = as_part(down - static_cast<float>(top));
    const auto wide = static_cast<std::size_t>(shade.width);
    const std::span<const uint8_t> upper = std::span(shade.dark).subspan(top * wide, wide);
    const std::span<const uint8_t> lower = std::span(shade.dark).subspan(under * wide, wide);
    const auto dark = [&](std::size_t x) { return ((core::at(upper, x) * (kWhole - low_part)) + (core::at(lower, x) * low_part)) * part; };
    const auto step = static_cast<std::size_t>(shade.step);
    uint32_t from = dark(0);
    for (std::size_t column = 0; column < wide; ++column) {
        const uint32_t to = dark(std::min(column + 1, wide - 1));
        const std::size_t start = column * step;
        const std::span<uint32_t> pixels = out.subspan(start, std::min(step, out.size() - start));
        if ((from | to) == 0U) {
            std::ranges::fill(pixels, 0U);
        } else {
            const int more = (static_cast<int>(to) - static_cast<int>(from)) / shade.step;
            auto much = static_cast<int>(from); // (of 255 * 256 * 256)
            for (uint32_t& pixel : pixels) {
                pixel = (static_cast<uint32_t>(much) >> 16U) << 24U;
                much += more;
            }
        }
        from = to;
    }
}

// --- the paint -------------------------------------------------------------------------------------------------------

struct Drip {
    double from = 0.0;
    double time = 1.0;
    Point at;
    float length = 0.0F;
    float width = 0.0F;
    // Its bead at `now`: down the wall, slower and slower, never quite straight.
    [[nodiscard]] Point bead(double now) const
    {
        const float left = 1.0F - fraction((now - from) / time);
        const float y = at.y + (length * (1.0F - std::pow(left, 2.2F)));
        return {.x = at.x + (std::sin(y * 0.02F) * 0.8F), .y = y};
    }
};

// The can side to side from the top, `turns` times over the picture.
std::vector<Point> side_to_side(int turns, Point size, Random* random)
{
    std::vector<Point> out;
    constexpr float kPast = 40.0F; // (past the edges)
    constexpr float kShake = 50.0F;
    for (int i = 0; i <= turns; ++i) {
        const float y = std::lerp(20.0F, size.y - 20.0F, static_cast<float>(i) / static_cast<float>(turns));
        const float x = i % 2 == 1 ? size.x + kPast : -kPast;
        const float aside = ((*random)() - 0.5F) * kShake;
        out.push_back({.x = x + aside, .y = y + (((*random)() - 0.5F) * kShake * 0.5F)});
    }
    return out;
}

// What a frame adds to the paint, in order.
struct Added {
    std::vector<spray::Stamp> dabs;
    uint32_t seal = 0;   // (a part: under the paint that is there)
    bool sealed = false; // (nothing seen through it any more)
    std::vector<Shape> drips;
};

} // namespace

double cover_seconds(Board board) { return look_of(board).cover; }
double open_seconds(Board board) { return look_of(board).open; }

struct Scene::Parts {
    Parts(Board which, int wide, int high, bool alone);

    // A place in units, as pixels: the 1280 x 720 in the middle of the window.
    [[nodiscard]] Point pixel(Point at) const
    {
        return {.x = (static_cast<float>(width) / 2.0F) + ((at.x - (kWide / 2.0F)) * unit),
                .y = (static_cast<float>(height) / 2.0F) + ((at.y - (kHigh / 2.0F)) * unit)};
    }
    [[nodiscard]] Shape as_shape(Outlined outlined) const
    {
        std::ranges::transform(outlined, outlined.begin(), [this](Point at) { return pixel(at); });
        return Shape(std::move(outlined));
    }
    [[nodiscard]] Shape placed(Outlined round, const Pose& pose) const;

    void make_can();
    void add_dabs(double time, Added* added);
    void add_seal(double time, Added* added);
    void add_drips(double time, Added* added) const;
    void paint_rows(const Added& added, Rows rows);
    [[nodiscard]] uint32_t sprayed_part(double time) const;
    void place_board(const Pose& pose, uint32_t sprayed);
    void place_row(const Pose& pose, int y);
    struct Frame {
        double time;
        double opened;
        std::vector<Shape> holes;
        std::span<const uint32_t> behind;
        std::span<uint32_t> pixels;
    };
    void compose(const Frame& frame, Rows rows) const;

    Board board;
    int width;
    int height;
    float unit; // (pixels)
    Outlined outline;
    std::array<std::array<Layer, 2>, 2> sides; // (by Side: clean, sprayed)

    // a wipe in progress
    Layer paint;
    std::vector<spray::Dab> can;
    std::vector<Point> path; // (the can's, in pixels)
    std::vector<Drip> drips;
    Random random{1};
    double drawn = 0.0; // (the time of the last frame)
    std::size_t dabs_put = 0;
    bool sealed = false;
    // the board where it is now: its side - clean, sprayed - and its shadow, pixel for pixel in the window
    Pose put;
    Rows put_rows;
    std::array<bool, 2> put_wanted{}; // (a side nothing of which is seen isn't drawn)
    std::array<Layer, 2> put_side;
    Layer put_shade;
};

Scene::Parts::Parts(Board which, int wide, int high, bool alone)
    : board(which), width(wide), height(high), unit(std::min(static_cast<float>(wide) / kWide, static_cast<float>(high) / kHigh)),
      outline(deck_outline(look_of(which).shape))
{
    struct Task {
        Side side;
        std::size_t sprayed;
    };
    constexpr std::array<Task, 4> kTasks{{{.side = Side::kGrip, .sprayed = 0},
                                          {.side = Side::kGrip, .sprayed = 1},
                                          {.side = Side::kUnderside, .sprayed = 0},
                                          {.side = Side::kUnderside, .sprayed = 1}}};
    const Look& look = look_of(which);
    const auto paint_one = [&](std::size_t i) {
        const Task& task = core::at(kTasks, i);
        core::at(core::at(sides, task.side), task.sprayed) = paint_side(look.shape, task.side, look.paint, task.sprayed != 0, unit);
    };
    const std::size_t count = which == Board::kKickflip ? kTasks.size() : kTasks.size() / 2; // (only the one that flips shows its other side)
    if (alone) {
        for (std::size_t i = 0; i < count; ++i) {
            paint_one(i);
        }
    } else {
        core::parallel_for(count, paint_one);
    }
}

// An outline round its middle, as the pose has it.
Shape Scene::Parts::placed(Outlined round, const Pose& pose) const
{
    const float along = std::cos(pose.turned);
    const float down = std::sin(pose.turned);
    std::ranges::transform(round, round.begin(), [&](Point at) {
        const float x = at.x * pose.scale;
        const float y = at.y * pose.scale * pose.flip;
        return Point{.x = pose.at.x + (x * along) - (y * down), .y = pose.at.y + (x * down) + (y * along)};
    });
    return as_shape(std::move(round));
}

// The can's dabs: five kinds, each a few ways round, a little nearer or further.
void Scene::Parts::make_can()
{
    if (!can.empty()) {
        return;
    }
    constexpr std::size_t kKinds = 5;
    constexpr std::size_t kDabs = 15;
    can.resize(kDabs);
    core::parallel_for(kDabs, [this](std::size_t i) {
        const float nearer = 0.95F + (static_cast<float>(i / kKinds) * 0.05F);
        core::at(can, i) = spray::make_dab(kCanRadius * unit * nearer, spray::Cap::kFat, (static_cast<uint32_t>(i % kKinds) * 77U) + 5U,
                                           static_cast<float>(i) * 2.4F);
    });
}

void Scene::Parts::add_dabs(double time, Added* added)
{
    const Look& look = look_of(board);
    const float sprayed = ease(fraction((time - look.spray_from) / look.spray_time));
    const auto due = std::min(path.size(), static_cast<std::size_t>(std::ceil(sprayed * static_cast<float>(path.size()))));
    for (; dabs_put < due; ++dabs_put) {
        // (the can's pressure comes and goes along the stroke)
        constexpr std::array<float, 5> kShades{0.8F, 0.9F, 1.0F, 1.1F, 1.22F};
        const float wave = 2.0F + (1.9F * std::sin((static_cast<float>(dabs_put) * 0.043F) + 8.0F)) + ((random() - 0.5F) * 1.2F);
        const auto tone = static_cast<std::size_t>(std::lround(std::max(0.0F, wave))) % kShades.size();
        const Point at = core::at(path, dabs_put);
        added->dabs.push_back({.dab = &core::at(can, static_cast<std::size_t>(random() * static_cast<float>(can.size()))),
                               .x = static_cast<int>(std::lround(at.x)),
                               .y = static_cast<int>(std::lround(at.y)),
                               .rgb = spray::shade(look.paint, core::at(kShades, tone)),
                               .part = kDabPart});
    }
}

void Scene::Parts::add_seal(double time, Added* added)
{
    const Look& look = look_of(board);
    if (sealed || time <= look.seal_from) {
        return;
    }
    const double was = std::max(0.0, (drawn - look.seal_from) / look.seal_time);
    const double is = (time - look.seal_from) / look.seal_time;
    sealed = is >= 1.0;
    added->seal = as_part(fraction((is - was) * 1.2));
    added->sealed = sealed;
}

void Scene::Parts::add_drips(double time, Added* added) const
{
    for (const Drip& drip : drips) {
        const double end = drip.from + drip.time;
        if (time <= drip.from || drawn >= end) {
            continue;
        }
        added->drips.push_back(as_shape(line(drip.bead(drawn), drip.bead(time), drip.width)));
        if (time >= end) { // (a drop where it stops)
            const Point last = drip.bead(end);
            const Point half{.x = drip.width * 0.72F, .y = drip.width * 1.05F};
            added->drips.push_back(as_shape(round_box({.x = last.x - half.x, .y = last.y - half.y}, {.x = half.x * 2.0F, .y = half.y * 2.0F}, half.x)));
        }
    }
}

void Scene::Parts::paint_rows(const Added& added, Rows rows)
{
    const Look& look = look_of(board);
    for (const spray::Stamp& stamp : added.dabs) {
        spray::put_dab(&paint, rows, stamp);
    }
    if (added.seal != 0U || added.sealed) {
        const uint32_t under = added.sealed ? kOpaque | look.paint : spray::scaled(kOpaque | look.paint, added.seal);
        const uint32_t always = added.sealed ? kOpaque : 0U;
        for (int y = rows.from; y < rows.to; ++y) {
            const std::span<uint32_t> row = paint.row(y);
            std::ranges::transform(row, row.begin(), [under, always](uint32_t had) { return had >= kOpaque ? had : spray::over(under, had) | always; });
        }
    }
    const uint32_t wet = spray::shade(look.paint, look.drip_shade);
    for (const Shape& drip : added.drips) {
        spray::fill(&paint, rows, drip, wet, 1.0F);
    }
}

namespace {

// [first, last] cut down to where `at` + x * `step` is within [0, most].
void keep_within(float at, float step, float most, float* first, float* last)
{
    if (std::abs(step) < 1e-6F) {
        if (at < 0.0F || at > most) {
            *last = *first;
        }
        return;
    }
    const float a = -at / step;
    const float b = (most - at) / step;
    *first = std::max(*first, std::min(a, b));
    *last = std::max(*first, std::min(*last, std::max(a, b)));
}

} // namespace

// A row of the board's side, clean and sprayed, turned and scaled (between four pixels of its picture).
void Scene::Parts::place_row(const Pose& pose, int y)
{
    const std::array<Layer, 2>& from = core::at(sides, pose.side);
    const int wide = from.front().width;
    const int high = from.front().height;
    const Point middle = pixel(pose.at);
    const float along = std::cos(pose.turned) / pose.scale;
    const float down = std::sin(pose.turned) / pose.scale;
    const float below = static_cast<float>(y) + 0.5F - middle.y;
    const float start = 0.5F - middle.x;
    constexpr int kFixed = 65536; // (places in the picture: this many to a pixel)
    constexpr uint32_t kPerPart = kFixed / kWhole;
    const auto fixed = [](float value) { return static_cast<int>(std::lround(value * static_cast<float>(kFixed))); };
    const float u = (start * along) + (below * down) + (static_cast<float>(wide) / 2.0F) - 0.5F;
    const float v = (((below * along) - (start * down)) / pose.flip) + (static_cast<float>(high) / 2.0F) - 0.5F;
    const auto pitch = static_cast<std::size_t>(wide);
    // (only where the row crosses the picture - a pixel more either way, the check below settles it)
    const float deeper = -down / pose.flip;
    float first = 0.0F;
    float last = static_cast<float>(width);
    keep_within(u, along, static_cast<float>(wide - 1), &first, &last);
    keep_within(v, deeper, static_cast<float>(high - 1), &first, &last);
    const int from_x = std::clamp(static_cast<int>(first) - 1, 0, width);
    const int to_x = std::clamp(static_cast<int>(last) + 2, from_x, width);
    for (const std::span<uint32_t> row : {put_side.front().row(y), put_side.back().row(y)}) {
        std::ranges::fill(row.first(static_cast<std::size_t>(from_x)), 0U);
        std::ranges::fill(row.subspan(static_cast<std::size_t>(to_x)), 0U);
    }
    int across = fixed(u + (along * static_cast<float>(from_x)));
    int deep = fixed(v + (deeper * static_cast<float>(from_x)));
    const int across_step = fixed(along);
    const int deep_step = fixed(deeper);
    const auto place_side = [&](std::span<const uint32_t> texels, std::span<uint32_t> out) {
        int texel_x = across;
        int texel_y = deep;
        for (uint32_t& pixel : out.subspan(static_cast<std::size_t>(from_x), static_cast<std::size_t>(to_x - from_x))) {
            const int column = texel_x / kFixed;
            const int row = texel_y / kFixed;
            if (texel_x < 0 || texel_y < 0 || column + 1 >= wide || row + 1 >= high) {
                pixel = 0;
            } else {
                const uint32_t right_part = static_cast<uint32_t>(texel_x % kFixed) / kPerPart;
                const uint32_t low_part = static_cast<uint32_t>(texel_y % kFixed) / kPerPart;
                const std::size_t place = (static_cast<std::size_t>(row) * pitch) + static_cast<std::size_t>(column);
                const std::span<const uint32_t> upper = texels.subspan(place, 2);
                const std::span<const uint32_t> lower = texels.subspan(place + pitch, 2);
                pixel = spray::mixed(spray::mixed(upper.front(), upper.back(), right_part), spray::mixed(lower.front(), lower.back(), right_part), low_part);
            }
            texel_x += across_step;
            texel_y += deep_step;
        }
    };
    if (put_wanted.front()) {
        place_side(from.front().pixels, put_side.front().row(y));
    }
    if (put_wanted.back()) {
        place_side(from.back().pixels, put_side.back().row(y));
    }
}

// How much of the paint is on the board: it gets there with the spray.
uint32_t Scene::Parts::sprayed_part(double time) const
{
    return as_part(look_of(board).shape == DeckShape::kRound ? 0.5F * fraction((time - 0.3) / 0.3) : fraction((time - 0.25) / 0.35));
}

void Scene::Parts::place_board(const Pose& pose, uint32_t sprayed)
{
    const std::array<bool, 2> wanted{sprayed < kWhole, sprayed > 0};
    if (same(pose, put) && (put_wanted.front() || !wanted.front()) && (put_wanted.back() || !wanted.back())) {
        return;
    }
    put_wanted = wanted;
    put = pose;
    put_rows = {};
    if (!pose.there) {
        return;
    }
    const bool round = look_of(board).shape == DeckShape::kRound;
    const float spread = (round ? 10.0F + (pose.lift * 60.0F) : 8.0F + (pose.lift * 50.0F)) * unit / 2.0F; // (its edge: a bell this wide)
    const float lower = round ? 0.0F : (4.0F + (pose.lift * 60.0F)) * unit;
    const uint32_t part = as_part(round ? 0.6F : 0.65F);
    const Shape shape = placed(outline, pose);
    Shade shade{.step = spread > 8.0F ? 4 : 2};
    shade.width = (width + shade.step - 1) / shade.step;
    shade.height = (height + shade.step - 1) / shade.step;
    const auto wide = static_cast<std::size_t>(shade.width);
    shade.dark.resize(wide * static_cast<std::size_t>(shade.height));
    core::parallel_for(static_cast<std::size_t>(shade.height), [&](std::size_t y) {
        std::vector<uint8_t> covered(static_cast<std::size_t>(width));
        int first = 0;
        int last = 0;
        if (shape.cover((static_cast<int>(y) * shade.step) + (shade.step / 2), covered, &first, &last)) {
            for (int x = first / shade.step; x < shade.width; ++x) {
                core::at(shade.dark, (y * wide) + static_cast<std::size_t>(x)) =
                    core::at(covered, std::min(width - 1, (x * shade.step) + (shade.step / 2)));
            }
        }
    });
    blur(&shade, static_cast<int>(std::lround(std::max(0.0F, (spread / static_cast<float>(shade.step)) - 0.4F))));
    const float room = (spread * 3.0F) + 2.0F;
    put_rows = {.from = std::clamp(static_cast<int>(shape.top() - room), 0, height),
                .to = std::clamp(static_cast<int>(shape.bottom() + room + lower), 0, height)};
    core::parallel_for(static_cast<std::size_t>(std::max(0, put_rows.to - put_rows.from)), [&](std::size_t i) {
        const int y = put_rows.from + static_cast<int>(i);
        place_row(pose, y);
        shade_row(shade, static_cast<float>(y) + 0.5F - lower, part, put_shade.row(y));
    });
}

void Scene::Parts::compose(const Frame& frame, Rows rows) const
{
    const Look& look = look_of(board);
    const uint32_t kept = frame.opened > 0.0 ? as_part(fraction((look.open - frame.opened) / kFadeSeconds)) : kWhole;
    const uint32_t sprayed = sprayed_part(frame.time);
    const auto wide = static_cast<std::size_t>(width);
    std::vector<uint8_t> opening(wide);
    for (int y = rows.from; y < rows.to; ++y) {
        const std::span<uint32_t> out = frame.pixels.subspan(static_cast<std::size_t>(y) * wide, wide);
        const std::span<const uint32_t> from = paint.row(y);
        if (!frame.behind.empty()) {
            std::ranges::transform(from, frame.behind.subspan(static_cast<std::size_t>(y) * wide, wide), out.begin(),
                                   [](uint32_t top, uint32_t under) { return spray::over(under, top); });
        } else if (kept == kWhole) {
            std::ranges::copy(from, out.begin());
        } else {
            std::ranges::transform(from, out.begin(), [kept](uint32_t had) { return spray::scaled(had, kept); });
        }
        int first = width;
        int last = 0;
        for (const Shape& hole : frame.holes) {
            int from_x = 0;
            int to_x = 0;
            if (hole.cover(y, opening, &from_x, &to_x)) {
                first = std::min(first, from_x);
                last = std::max(last, to_x);
            }
        }
        if (first < last) {
            const auto begin = static_cast<std::size_t>(first);
            const auto much = static_cast<std::size_t>(last - first);
            const std::span<uint8_t> opened = std::span(opening).subspan(begin, much);
            const std::span<uint32_t> cut = out.subspan(begin, much);
            std::ranges::transform(cut, opened, cut.begin(), [](uint32_t had, uint8_t cover) { return spray::scaled(had, kWhole - spray::part_of(cover)); });
            std::ranges::fill(opened, uint8_t{0});
        }
        if (put.there && y >= put_rows.from && y < put_rows.to) {
            const std::span<const uint32_t> dark = put_shade.row(y);
            const std::span<const uint32_t> painted = put_side.back().row(y);
            const std::span<const uint32_t> one = sprayed < kWhole ? put_side.front().row(y) : painted;
            const bool both = sprayed > 0 && sprayed < kWhole;
            for (std::size_t x = 0; x < wide; ++x) {
                const uint32_t deck = core::at(one, x);
                const uint32_t shadow = core::at(dark, x);
                if ((deck | shadow) != 0U) {
                    core::at(out, x) = spray::over(spray::over(core::at(out, x), shadow), both ? spray::mixed(deck, core::at(painted, x), sprayed) : deck);
                }
            }
        }
    }
}

Scene::Scene(Board board, int width, int height, bool alone) : parts_(std::make_unique<Parts>(board, width, height, alone)) {}
Scene::~Scene() = default;

Board Scene::board() const { return parts_->board; }
int Scene::width() const { return parts_->width; }
int Scene::height() const { return parts_->height; }

void Scene::begin(uint32_t seed)
{
    Parts& own = *parts_;
    const Look& look = look_of(own.board);
    own.make_can();
    if (own.paint.pixels.empty()) {
        own.paint = Layer(own.width, own.height);
        own.put_side = {Layer(own.width, own.height), Layer(own.width, own.height)};
        own.put_shade = Layer(own.width, own.height);
    } else {
        std::ranges::fill(own.paint.pixels, 0U);
    }
    // (the window's own size in units - a wider or taller one than 16:9 has more of them: the can goes over all of it)
    const Point size{.x = static_cast<float>(own.width) / own.unit, .y = static_cast<float>(own.height) / own.unit};
    const Point corner{.x = (kWide - size.x) / 2.0F, .y = (kHigh - size.y) / 2.0F};
    own.random = Random(seed);
    std::vector<Point> turns = side_to_side(static_cast<int>(std::ceil(kTurnsAcross * size.y / kHigh)), size, &own.random);
    std::ranges::transform(turns, turns.begin(), [&](Point at) { return own.pixel({.x = at.x + corner.x, .y = at.y + corner.y}); });
    own.path = spray::curve(turns, kCanStep * own.unit);
    own.drips.clear();
    const int count = static_cast<int>(std::ceil(static_cast<float>(look.drips) * size.x / kWide));
    for (int i = 0; i < count; ++i) {
        Drip drip;
        drip.from = look.drips_from + (own.random() * 0.5F);
        drip.at.x = corner.x + 40.0F + (own.random() * (size.x - 80.0F));
        drip.at.y = corner.y + 60.0F + (own.random() * 330.0F);
        drip.length = 120.0F + (own.random() * 330.0F);
        drip.width = 4.0F + (own.random() * 6.0F);
        drip.time = 1.5F + (own.random() * 1.4F);
        own.drips.push_back(drip);
    }
    own.drawn = 0.0;
    own.dabs_put = 0;
    own.sealed = false;
    own.put = Pose{};
    own.put_rows = {};
    own.put_wanted = {};
}

void Scene::draw(double time, double opened, std::span<const uint32_t> behind, std::span<uint32_t> pixels)
{
    Parts& own = *parts_;
    Added added;
    own.add_dabs(time, &added);
    own.add_seal(time, &added);
    own.add_drips(time, &added);
    own.place_board(pose_of(own.board, time, opened), own.sprayed_part(time));
    Parts::Frame frame{.time = time, .opened = opened, .holes = {}, .behind = behind, .pixels = pixels};
    for (Outlined& hole : holes_of(own.board, own.outline, opened)) {
        frame.holes.push_back(own.placed(std::move(hole), Pose{}));
    }
    core::parallel_for(static_cast<std::size_t>((own.height + kBandRows - 1) / kBandRows), [&](std::size_t i) {
        const int from = static_cast<int>(i) * kBandRows;
        const Rows rows{.from = from, .to = std::min(own.height, from + kBandRows)};
        own.paint_rows(added, rows);
        own.compose(frame, rows);
    });
    own.drawn = time;
}

bool Scene::still(double time) const
{
    return time > cover_seconds(parts_->board) && std::ranges::all_of(parts_->drips, [this](const Drip& drip) { return parts_->drawn > drip.from + drip.time; });
}

void Scene::rest()
{
    Parts& own = *parts_;
    own.paint = {};
    own.put_side = {};
    own.put_shade = {};
    own.can = {};
}

} // namespace board_wipe
