// NOT ORIGINAL - spray paint on a picture in memory: see spray_paint.h.
#include "platform/spray_paint.h"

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

namespace spray {

namespace {

constexpr float kTurn = 2.0F * std::numbers::pi_v<float>;
constexpr float kDabRadius = 128.0F; // (a dab is made in units of which its radius is this many)
constexpr int kLines = 4;            // (a pixel's edge smoothed over this many lines of it)
constexpr int kFullLine = 64;        // (kWhole / kLines: a line's share of a pixel)
constexpr int kMostCover = 255;

std::size_t place_of(int x, int y, int width)
{
    return (static_cast<std::size_t>(y) * static_cast<std::size_t>(width)) + static_cast<std::size_t>(x);
}

// How much paint the solid part of a dab leaves, by the distance from its middle: a ramp between stops.
struct Stop {
    float at;
    float paint;
};
constexpr std::array<Stop, 4> kFatCore{{{.at = 0.0F, .paint = 0.8F}, {.at = 0.4F, .paint = 0.62F}, {.at = 0.7F, .paint = 0.16F}, {.at = 0.95F, .paint = 0.0F}}};
constexpr std::array<Stop, 4> kSkinnyCore{{{.at = 0.0F, .paint = 1.0F}, {.at = 0.42F, .paint = 0.92F}, {.at = 0.6F, .paint = 0.25F}, {.at = 0.8F, .paint = 0.0F}}};

float core_paint(std::span<const Stop> stops, float at)
{
    const auto next = std::ranges::find_if(stops, [at](const Stop& stop) { return stop.at > at; });
    if (next == stops.end()) {
        return 0.0F;
    }
    const Stop& before = *std::prev(next);
    return std::lerp(before.paint, next->paint, (at - before.at) / (next->at - before.at));
}

// The specks round it: the ring they start at, how far out they go, how much their sizes differ.
struct Specks {
    int count;
    float from;
    float reach;
    float sizes;
};
constexpr Specks kFatSpecks{.count = 950, .from = 30.0F, .reach = 98.0F, .sizes = 1.7F};
constexpr Specks kSkinnySpecks{.count = 260, .from = 38.0F, .reach = 62.0F, .sizes = 1.8F};

// A speck on a dab: a disc, its edge smoothed.
void put_speck(std::span<float> paint, int side, Point middle, float radius, float alpha)
{
    const int left = std::max(0, static_cast<int>(std::floor(middle.x - radius - 1.0F)));
    const int right = std::min(side - 1, static_cast<int>(std::ceil(middle.x + radius + 1.0F)));
    const int top = std::max(0, static_cast<int>(std::floor(middle.y - radius - 1.0F)));
    const int bottom = std::min(side - 1, static_cast<int>(std::ceil(middle.y + radius + 1.0F)));
    const float full = std::min(1.0F, radius * 2.0F); // (one smaller than a pixel: less of it)
    for (int y = top; y <= bottom; ++y) {
        for (int x = left; x <= right; ++x) {
            const float away = std::hypot(static_cast<float>(x) + 0.5F - middle.x, static_cast<float>(y) + 0.5F - middle.y);
            float& had = core::at(paint, place_of(x, y, side));
            had += (1.0F - had) * std::clamp(radius + 0.5F - away, 0.0F, full) * alpha;
        }
    }
}

// The solid core over the whole dab.
void put_core(std::span<float> paint, int side, std::span<const Stop> stops)
{
    constexpr std::size_t kSteps = 1024;
    std::array<float, kSteps + 1> ramp{}; // (by the distance squared, which needs no root)
    for (std::size_t i = 0; i < ramp.size(); ++i) {
        core::at(ramp, i) = core_paint(stops, std::sqrt(static_cast<float>(i) / static_cast<float>(kSteps)));
    }
    const float middle = static_cast<float>(side) / 2.0F;
    const float per_step = static_cast<float>(kSteps) / (middle * middle);
    std::size_t place = 0;
    for (int y = 0; y < side; ++y) {
        const float down = static_cast<float>(y) + 0.5F - middle;
        for (int x = 0; x < side; ++x) {
            const float along = static_cast<float>(x) + 0.5F - middle;
            const float step = std::min(((along * along) + (down * down)) * per_step, static_cast<float>(kSteps));
            core::at(paint, place++) = core::at(ramp, static_cast<std::size_t>(step));
        }
    }
}

} // namespace

float Random::operator()()
{
    state_ += 0x6D2B79F5U;
    uint32_t mix = (state_ ^ (state_ >> 15U)) * (1U | state_);
    mix = (mix + ((mix ^ (mix >> 7U)) * (61U | mix))) ^ mix;
    constexpr double kRange = 4294967296.0;
    return std::min(static_cast<float>((mix ^ (mix >> 14U)) / kRange), std::nextafter(1.0F, 0.0F));
}

Layer::Layer(int wide, int high) : width(wide), height(high), pixels(static_cast<std::size_t>(wide) * static_cast<std::size_t>(high)) {}

std::span<uint32_t> Layer::row(int y) { return std::span(pixels).subspan(place_of(0, y, width), static_cast<std::size_t>(width)); }

std::span<const uint32_t> Layer::row(int y) const
{
    return std::span(pixels).subspan(place_of(0, y, width), static_cast<std::size_t>(width));
}

uint32_t shade(uint32_t rgb, float factor)
{
    uint32_t out = 0;
    for (const uint32_t shift : {16U, 8U, 0U}) {
        const auto channel = static_cast<float>((rgb >> shift) & 0xFFU);
        out |= static_cast<uint32_t>(std::clamp(std::lround(channel * factor), 0L, 255L)) << shift;
    }
    return out;
}

Shape::Shape(std::vector<Point> corners) : corners_(std::move(corners))
{
    if (!corners_.empty()) {
        const auto [high, low] = std::ranges::minmax_element(corners_, {}, &Point::y);
        top_ = high->y;
        bottom_ = low->y;
    }
}

bool Shape::cover(int y, std::span<uint8_t> row, int* first, int* last) const
{
    if (corners_.empty() || static_cast<float>(y) >= bottom_ || static_cast<float>(y) + 1.0F <= top_) {
        return false;
    }
    const auto width = static_cast<float>(row.size());
    static thread_local std::vector<uint16_t> sums; // (kept from row to row: every fill comes through here)
    float least = width;
    float most = 0.0F;
    struct Run {
        float left;
        float right;
    };
    constexpr std::size_t kMostCrossings = 16;
    std::array<Run, kLines * kMostCrossings / 2> runs{};
    std::size_t run_count = 0;
    for (int part = 0; part < kLines; ++part) {
        const float at = static_cast<float>(y) + ((static_cast<float>(part) + 0.5F) / static_cast<float>(kLines));
        std::array<float, kMostCrossings> crossings{};
        std::size_t count = 0;
        Point from = corners_.back();
        for (const Point& to : corners_) {
            if ((from.y <= at) != (to.y <= at) && count < kMostCrossings) {
                core::at(crossings, count++) = from.x + ((to.x - from.x) * (at - from.y) / (to.y - from.y));
            }
            from = to;
        }
        std::ranges::sort(std::span(crossings).first(count));
        for (std::size_t i = 0; i + 1 < count; i += 2) {
            const Run run{.left = std::clamp(core::at(crossings, i), 0.0F, width), .right = std::clamp(core::at(crossings, i + 1), 0.0F, width)};
            if (run.right > run.left) {
                core::at(runs, run_count++) = run;
                least = std::min(least, run.left);
                most = std::max(most, run.right);
            }
        }
    }
    if (most <= least) {
        return false;
    }
    *first = static_cast<int>(least);
    *last = std::min(static_cast<int>(row.size()), static_cast<int>(most) + 1);
    const auto start = static_cast<std::size_t>(*first);
    const auto much = static_cast<std::size_t>(*last - *first);
    sums.assign(much + 1, 0); // (one past: an edge on the last pixel's right)
    for (const Run& run : std::span(runs).first(run_count)) {
        const auto begin = static_cast<std::size_t>(run.left);
        const auto end = static_cast<std::size_t>(run.right);
        const auto add = [&](std::size_t x, float part) {
            uint16_t& sum = core::at(sums, x - start);
            sum = static_cast<uint16_t>(sum + static_cast<uint16_t>(part * static_cast<float>(kFullLine)));
        };
        if (begin == end) {
            add(begin, run.right - run.left);
            continue;
        }
        add(begin, static_cast<float>(begin + 1) - run.left);
        add(end, run.right - static_cast<float>(end));
        for (uint16_t& sum : std::span(sums).subspan(begin + 1 - start, end - begin - 1)) {
            sum = static_cast<uint16_t>(sum + kFullLine);
        }
    }
    const std::span<uint8_t> touched = row.subspan(start, much);
    std::ranges::transform(touched, std::span(sums).first(much), touched.begin(), [](uint8_t had, uint16_t sum) {
        return std::max(had, static_cast<uint8_t>(std::min<int>(sum, kMostCover)));
    });
    return true;
}

void fill(Layer* layer, Rows rows, const Shape& shape, uint32_t rgb, float alpha)
{
    const int from = std::max(rows.from, static_cast<int>(std::floor(shape.top())));
    const int to = std::min(rows.to, static_cast<int>(std::ceil(shape.bottom())));
    if (from >= to) {
        return;
    }
    const uint32_t colour = kOpaque | rgb;
    const auto part = static_cast<uint32_t>(std::lround(alpha * static_cast<float>(kWhole)));
    static thread_local std::vector<uint8_t> covered; // (all 0 between calls)
    covered.resize(std::max(covered.size(), static_cast<std::size_t>(layer->width)));
    const std::span<uint8_t> row = std::span(covered).first(static_cast<std::size_t>(layer->width));
    for (int y = from; y < to; ++y) {
        int first = 0;
        int last = 0;
        if (!shape.cover(y, row, &first, &last)) {
            continue;
        }
        const auto begin = static_cast<std::size_t>(first);
        const auto much = static_cast<std::size_t>(last - first);
        const std::span<uint32_t> pixels = layer->row(y).subspan(begin, much);
        const std::span<uint8_t> covers = row.subspan(begin, much);
        std::ranges::transform(pixels, covers, pixels.begin(),
                               [colour, part](uint32_t had, uint8_t cover) { return mixed(had, colour, (part_of(cover) * part) >> 8U); });
        std::ranges::fill(covers, uint8_t{0});
    }
}

Dab make_dab(float radius, Cap cap, uint32_t seed, float turned)
{
    const bool fat = cap == Cap::kFat;
    const Specks& specks = fat ? kFatSpecks : kSkinnySpecks;
    Dab dab{.side = std::max(2, static_cast<int>(std::lround(radius * 2.0F))), .paint = {}};
    std::vector<float> paint(place_of(0, dab.side, dab.side));
    put_core(paint, dab.side, fat ? kFatCore : kSkinnyCore);
    Random random(seed);
    const float middle = static_cast<float>(dab.side) / 2.0F;
    const float scale = middle / kDabRadius;
    for (int i = 0; i < specks.count; ++i) {
        const float angle = (random() * kTurn) + turned;
        float spread = random();
        spread += random();
        spread += random();
        const float away = (specks.from + (std::abs((spread / 1.5F) - 1.0F) * specks.reach)) * scale;
        float size = random();
        size *= random();
        const float alpha = 0.35F + (random() * 0.6F);
        put_speck(paint, dab.side, {.x = middle + (std::cos(angle) * away), .y = middle + (std::sin(angle) * away)},
                  (0.4F + (size * specks.sizes)) * scale, alpha);
    }
    dab.paint.resize(paint.size());
    std::ranges::transform(paint, dab.paint.begin(), [](float part) { return static_cast<uint8_t>((std::min(part, 1.0F) * 255.0F) + 0.5F); });
    return dab;
}

void put_dab(Layer* layer, Rows rows, const Stamp& stamp)
{
    const int side = stamp.dab->side;
    const int left = stamp.x - (side / 2);
    const int top = stamp.y - (side / 2);
    const int from_x = std::max(0, -left);
    const int to_x = std::min(side, layer->width - left);
    const int from_y = std::max(0, rows.from - top);
    const int to_y = std::min(side, rows.to - top);
    if (from_x >= to_x) {
        return;
    }
    const uint32_t colour = kOpaque | stamp.rgb;
    const auto much = static_cast<std::size_t>(to_x - from_x);
    for (int y = from_y; y < to_y; ++y) {
        const std::span<const uint8_t> paint = std::span(stamp.dab->paint).subspan(place_of(from_x, y, side), much);
        const std::span<uint32_t> pixels = layer->row(top + y).subspan(static_cast<std::size_t>(left + from_x), much);
        std::ranges::transform(pixels, paint, pixels.begin(), [colour, part = stamp.part](uint32_t had, uint8_t covered) {
            return covered == 0U ? had : mixed(had, colour, (part_of(covered) * part) >> 8U);
        });
    }
}

std::vector<Point> curve(std::span<const Point> through, float step)
{
    std::vector<Point> out;
    for (std::size_t i = 0; i + 1 < through.size(); ++i) {
        const Point b = core::at(through, i);
        const Point c = core::at(through, i + 1);
        const Point a = i > 0 ? core::at(through, i - 1) : b;
        const Point d = i + 2 < through.size() ? core::at(through, i + 2) : c;
        const int pieces = std::max(2, static_cast<int>(std::hypot(c.x - b.x, c.y - b.y) / step));
        for (int piece = 0; piece < pieces; ++piece) {
            const float t = static_cast<float>(piece) / static_cast<float>(pieces);
            const auto along = [t](float before, float from, float to, float after) {
                const float first = (to - before) * t;
                const float second = ((2.0F * before) - (5.0F * from) + (4.0F * to) - after) * t * t;
                const float third = ((3.0F * from) - before - (3.0F * to) + after) * t * t * t;
                return 0.5F * ((2.0F * from) + first + second + third);
            };
            out.push_back({.x = along(a.x, b.x, c.x, d.x), .y = along(a.y, b.y, c.y, d.y)});
        }
    }
    if (!through.empty()) {
        out.push_back(through.back());
    }
    return out;
}

} // namespace spray
