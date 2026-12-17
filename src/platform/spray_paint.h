#pragma once

// NOT ORIGINAL - (round BOARDWIPE) spray paint on a picture in memory: what the board wipes (platform/board_wipe_scene.h)
// are drawn with. A dab is what a can leaves in a moment: a solid core, its edge made of specks, strays further out; a
// stroke is dabs along a curve. Shapes are filled polygons, their edges smoothed. No window, no renderer, no GDI+: the same
// picture on any thread and in a check program.
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace spray {

struct Point {
    float x = 0.0F;
    float y = 0.0F;
};

constexpr uint32_t kOpaque = 0xFF000000U;
constexpr uint32_t kWhole = 256U; // (parts of a pixel are out of this many)

// A run of numbers from 0 up to 1, the same for the same seed (mulberry32).
class Random {
public:
    explicit Random(uint32_t seed) : state_(seed) {}
    float operator()();

private:
    uint32_t state_;
};

// A picture, its colours already multiplied by their alpha (0xAARRGGBB).
struct Layer {
    Layer() = default;
    Layer(int wide, int high);
    [[nodiscard]] std::span<uint32_t> row(int y);
    [[nodiscard]] std::span<const uint32_t> row(int y) const;

    int width = 0;
    int height = 0;
    std::vector<uint32_t> pixels;
};

// `part` of `top`, the rest `under` (worked out together: a channel never gets past 255).
[[nodiscard]] constexpr uint32_t mixed(uint32_t under, uint32_t top, uint32_t part)
{
    constexpr uint32_t kPair = 0x00FF00FFU; // (two channels at a time)
    constexpr uint32_t kHalf = 0x00800080U;
    const uint32_t rest = kWhole - part;
    const uint32_t low = ((((under & kPair) * rest) + ((top & kPair) * part) + kHalf) >> 8U) & kPair;
    const uint32_t high = ((((under >> 8U) & kPair) * rest) + (((top >> 8U) & kPair) * part) + kHalf) & ~kPair;
    return low | high;
}
[[nodiscard]] constexpr uint32_t scaled(uint32_t pixel, uint32_t part) { return mixed(0U, pixel, part); }
// An alpha or a cover (0..255) as a part.
[[nodiscard]] constexpr uint32_t part_of(uint32_t alpha) { return alpha + (alpha >> 7U); }
// `top` (multiplied by its alpha) over `under`.
[[nodiscard]] constexpr uint32_t over(uint32_t under, uint32_t top) { return top + scaled(under, kWhole - part_of(top >> 24U)); }
// A colour (0xRRGGBB) lighter or darker by a factor.
[[nodiscard]] uint32_t shade(uint32_t rgb, float factor);

// The rows [from, to) of a picture: what one thread paints.
struct Rows {
    int from = 0;
    int to = 0;
};

// A polygon in a picture's pixels.
class Shape {
public:
    Shape() = default;
    explicit Shape(std::vector<Point> corners);
    // How much of each pixel of row `y` the shape covers, put in `row` (0..255) where that is more than what is there;
    // only [first, last) of it touched. False: nothing of the row.
    bool cover(int y, std::span<uint8_t> row, int* first, int* last) const;
    [[nodiscard]] float top() const { return top_; }
    [[nodiscard]] float bottom() const { return bottom_; }

private:
    std::vector<Point> corners_;
    float top_ = 0.0F;
    float bottom_ = 0.0F;
};
void fill(Layer* layer, Rows rows, const Shape& shape, uint32_t rgb, float alpha);

// A can's dab, `radius` pixels from its middle to its furthest strays: how much paint each pixel gets.
struct Dab {
    int side = 0;
    std::vector<uint8_t> paint;
};
enum class Cap : uint8_t { kFat, kSkinny };
// `turned`: the same dab another way round (radians).
[[nodiscard]] Dab make_dab(float radius, Cap cap, uint32_t seed, float turned);

// A dab put on: where its middle is, its colour (0xRRGGBB) and which part of it.
struct Stamp {
    const Dab* dab = nullptr;
    int x = 0;
    int y = 0;
    uint32_t rgb = 0;
    uint32_t part = kWhole;
};
void put_dab(Layer* layer, Rows rows, const Stamp& stamp);

// The points of a curve through `through` (Catmull-Rom), about `step` apart.
[[nodiscard]] std::vector<Point> curve(std::span<const Point> through, float step);

} // namespace spray
