#pragma once

// NOT ORIGINAL - (round FASTBOOT) the start-up's animation: from the game's window being made until the game has
// something live to show (the first level's picture, or - with a first view - the front end's first menu over it): a
// video tape put in and played (platform/boot_tape.h). A window of its own over the game's - clicks and keys go through to the
// game's -, drawn by GDI+ on a thread of its own: nothing of the renderer is needed (either one, before its device
// exists), the boot scripts' loading doesn't hold it up, and the start-up never waits for it. It fades out over whatever
// is under it then, so the renderer's first pictures (black, while the first view's frames are made ready) aren't seen.
// Original behaviour: the window black until the start-up loading screen.
#include <string>
#include <windows.h>

namespace boot_splash {

// Up over `game` (once a run), on its thread; `display_font`: the name's face, a file (missing: Windows' own).
void start(HWND game, const std::string& display_font);
// Faded out and gone, on its thread - the game has a picture of its own to show. Nothing when it isn't up.
void finish();
// (round LIVEMENU) The start-up has a first view (game/skate/resident_front_end.h): a still picture of the level the
// menus open over, with the rest of the start-up loading behind it. The animation stays over that picture, over the
// level's first frames and over the start-up's passing messages, until the player has a menu to use (finish).
void keep_until_menu();
// The first level's picture is ready: finish(), unless the animation is kept until the menu.
void level_shown();
// (round BOARDWIPE) Whether it has been put up and not yet asked to go.
[[nodiscard]] bool up();
// Whether the animation is over the start-up's passing messages (kept until the menu, and still up).
[[nodiscard]] bool hides_messages();

} // namespace boot_splash
