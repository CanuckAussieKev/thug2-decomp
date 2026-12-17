#pragma once

// NOT ORIGINAL - (round FASTBOOT) the start-up's animation: from the game's window being made until the first picture the
// game itself shows, the wordmark slapped on as a sticker and a board rolling and flipping under it, in the new front
// end's look (docs/design/frontend/README.md). A window of its own over the game's - clicks and keys go through to the
// game's -, drawn by GDI+ on a thread of its own: nothing of the renderer is needed (either one, before its device
// exists), the boot scripts' loading doesn't hold it up, and the start-up never waits for it. It fades out over whatever
// is under it then, so the renderer's first pictures (black, while the first view's frames are made ready) aren't seen.
// Original behaviour: the window black until the start-up loading screen.
#include <cstdint>
#include <string>
#include <windows.h>

namespace boot_splash {

// Colours as 0xRRGGBB, fonts as files (a missing one: Windows' own face).
struct Look {
    uint32_t ground = 0x0A0A0A;
    uint32_t paper = 0xF2EFE8;
    uint32_t ink = 0x0A0A0A;
    uint32_t accent = 0xF2E205;
    uint32_t rule = 0x3A3A38;
    std::string display_font;
    std::string mono_font;
};

// Up over `game` (once a run), on its thread.
void start(HWND game, const Look& look);
// Faded out and gone, on its thread - the game has a picture of its own to show. Nothing when it isn't up.
void finish();

} // namespace boot_splash
