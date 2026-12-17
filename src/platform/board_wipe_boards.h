#pragma once

// NOT ORIGINAL - (round BOARDWIPE) the board wipes' boards: their shapes, and the pictures of their two sides - clean and
// with the paint that got on them (platform/board_wipe_scene.h puts them on the wall). Lengths are board_wipe_scene.h's
// units, round the board's middle.
#include <cstdint>
#include <vector>

#include "platform/spray_paint.h"

namespace board_wipe {

using Outlined = std::vector<spray::Point>;

[[nodiscard]] Outlined box(spray::Point corner, spray::Point size);
[[nodiscard]] Outlined round_box(spray::Point corner, spray::Point size, float radius);
// A line with round ends.
[[nodiscard]] Outlined line(spray::Point from, spray::Point to, float width);

enum class DeckShape : uint8_t {
    kRound,    // ends like half a circle
    kPopsicle, // nose and tail alike, a little fuller at the nose
};
[[nodiscard]] Outlined deck_outline(DeckShape shape);

enum class Side : uint8_t { kGrip, kUnderside };

// A side of a board, `scale` pixels a unit, the deck in the picture's middle; `paint` (0xRRGGBB): the colour it is
// sprayed round with, on it when `sprayed`.
[[nodiscard]] spray::Layer paint_side(DeckShape shape, Side side, uint32_t paint, bool sprayed, float scale);

} // namespace board_wipe
