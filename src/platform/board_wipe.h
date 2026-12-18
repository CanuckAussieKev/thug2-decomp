#pragma once

// NOT ORIGINAL - (round BOARDWIPE) the board wipes round a level's load: a board goes on the last picture and is sprayed
// round until the paint covers it; the board comes off and the next picture is in the gap it leaves
// (platform/board_wipe_scene.h). render_pc/load_cover.h says when: once from the menu onto the loading picture, once from
// that onto the level - the same board both times, another one for the next load.
// Original behaviour: the pictures changed from one frame to the next.
//
// A window of its own over the game's (platform/layered_window.h), drawn on a thread of its own: the game's thread is
// busy loading (or waiting for the renderer) all the while, and neither waits for the other - the game only waits for
// the wipe's first frame, a copy of the picture that is up, before it puts the next one under it. What the wipe opens
// onto is what the game's window shows by itself: the loading picture with its bar and console, the level.
//
// Never stuck: a window that is minimised or resized, or a thread that can't have one, only isn't drawn - the wipe goes
// on by time; covered for kMostClosedSeconds without being opened, it opens over whatever is there.
#include <cstdint>
#include <optional>
#include <vector>
#include <windows.h>

#include "platform/board_wipe_scene.h"

namespace board_wipe {

inline constexpr double kMostClosedSeconds = 15.0;

// Wipes can be over `game` from now on (not asked: every call below does nothing, `over` is true).
void enable(HWND game);

// The next load's board: `only`, or any but the last one shown. Painted ahead, on the wipe's thread - a load doesn't
// wait for it. The last load's wipes are done with. `twice`: the load wipes off its picture too - without `only`, by
// another board than the one it wipes on with (round MIXWIPE).
void next(std::optional<Board> only, bool twice);
[[nodiscard]] Board next_board();

// What is on the screen: opaque 0xAARRGGBB pixels, top row first.
struct Picture {
    int width = 0;
    int height = 0;
    std::vector<uint32_t> pixels;
};
// A load's first wipe: from `last`, which is over the game's window when this returns. It opens when asked (open).
void cover(Picture last);
// A load's second wipe, its last stage begun (the first call of a load counts): what is up is covered - once the first wipe
// has opened onto it, if that is still on. Nothing when no wipe has begun for this load.
void last_stage();
// The next picture is up under the wipe: it opens as soon as the paint covers everything.
void open();
// Out of the way at once (a fade).
void drop();

// The paint covers everything, and nobody has asked it to open.
[[nodiscard]] bool closed();
// No wipe is up.
[[nodiscard]] bool over();
// How long ago the last one went (0: one is up, or none ever was).
[[nodiscard]] double seconds_gone();

} // namespace board_wipe
