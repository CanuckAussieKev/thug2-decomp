#pragma once

// NOT ORIGINAL - (round FASTBOOT, shared since round BOARDWIPE) a window of our own right over the game's, showing a
// picture from memory: the start-up's animation (platform/boot_splash.h) and the board wipes (platform/board_wipe.h).
// Clicks and keys go through to the game's window; the one who makes it draws it on a thread of its own, so neither the
// renderer (blocked or not there yet) nor the game's thread holds it up.
#include <cstddef>
#include <cstdint>
#include <span>
#include <windows.h>

namespace layered_window {

// The picture: a top-down 32-bit bitmap, drawn into as pixels or by GDI.
class Canvas {
public:
    Canvas(int width, int height);
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;
    Canvas(Canvas&&) = delete;
    Canvas& operator=(Canvas&&) = delete;
    ~Canvas();
    [[nodiscard]] bool made() const { return !pixels_.empty(); }
    [[nodiscard]] HDC context() const { return context_; }
    [[nodiscard]] std::span<uint32_t> pixels() const { return pixels_; }
    [[nodiscard]] int width() const { return width_; }
    [[nodiscard]] int height() const { return height_; }

private:
    int width_;
    int height_;
    HDC context_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ before_ = nullptr;
    std::span<uint32_t> pixels_;
};

// The game window's client area on the screen; false while there is none (minimised).
[[nodiscard]] bool client_area(HWND game, RECT* out);
// The window, not shown yet; null when it can't be made. The calling thread's: it handles its messages and destroys it.
[[nodiscard]] HWND make(HWND game, const wchar_t* name);
// Shown: right over the game's window, under anything that is over that; never activated.
void put_over(HWND window, HWND game);
enum class Alpha : uint8_t {
    kWhole, // the picture is opaque: `alpha` is all there is
    kPixel, // each pixel has its own too, its colour already multiplied by it
};
// The picture put in the window at `area`, `alpha` of it over what is under.
void show(HWND window, const Canvas& canvas, const RECT& area, BYTE alpha, Alpha kind);

} // namespace layered_window
