// NOT ORIGINAL - the start-up's animation: see boot_splash.h.
#include "platform/boot_splash.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <objidl.h>
#include <span>
#include <string>
#include <thread>

// (gdiplus.h names min and max bare; the project builds with NOMINMAX)
namespace Gdiplus {
using std::max;
using std::min;
} // namespace Gdiplus
#include <dwmapi.h>
#include <gdiplus.h>

#include "platform/boot_tape.h"
#include "platform/run_log.h"
#include "platform/startup_timeline.h"

namespace boot_splash {

namespace {

namespace gp = Gdiplus;
using Clock = std::chrono::steady_clock;

constexpr double kFadeSeconds = 0.22;
constexpr double kMostSeconds = 30.0; // (a start-up that never shows anything: the window under it is shown then)
constexpr double kLeastFrameSeconds = 0.012;
constexpr double kTapeFrameSeconds = 0.030; // (the camera at rest: a video tape's 30 a second)

std::atomic<bool>& finishing()
{
    static std::atomic<bool> asked{false};
    return asked;
}

// (round LIVEMENU) kept over the first view until the front end's first menu (keep_until_menu)
std::atomic<bool>& kept_until_menu()
{
    static std::atomic<bool> kept{false};
    return kept;
}

// The picture the window shows: a top-down 32-bit bitmap GDI+ draws into and UpdateLayeredWindow takes.
class Canvas {
public:
    Canvas(int width, int height) : width_(width), height_(height)
    {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        context_ = CreateCompatibleDC(nullptr);
        bitmap_ = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (context_ != nullptr && bitmap_ != nullptr) {
            before_ = SelectObject(context_, bitmap_);
            pixels_ = {static_cast<uint32_t*>(bits), static_cast<std::size_t>(width) * static_cast<std::size_t>(height)};
        }
    }
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;
    Canvas(Canvas&&) = delete;
    Canvas& operator=(Canvas&&) = delete;
    ~Canvas()
    {
        if (before_ != nullptr) {
            SelectObject(context_, before_);
        }
        DeleteObject(bitmap_);
        DeleteDC(context_);
    }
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

// --- the window -------------------------------------------------------------------------------------------------------

// The game window's client area on the screen; false while there is none (minimised).
bool client_area(HWND game, RECT* out)
{
    POINT corner{};
    if (IsWindow(game) == 0 || IsIconic(game) != 0 || IsWindowVisible(game) == 0 || GetClientRect(game, out) == 0 ||
        ClientToScreen(game, &corner) == 0 || out->right <= 0 || out->bottom <= 0) {
        return false;
    }
    OffsetRect(out, corner.x, corner.y);
    return true;
}

HWND make_window(HWND game)
{
    const auto* const name = L"thug2-decomp start-up";
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = &DefWindowProcW;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = name;
    RegisterClassExW(&window_class);
    // (the game's window its owner: it stays right over it, below whatever is over that, and goes with it)
    return CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, name, L"", WS_POPUP, 0, 0, 1,
                           1, game, nullptr, window_class.hInstance, nullptr);
}

// The picture put in the window at `area`, `alpha` of it over what is under.
void show(HWND window, const Canvas& canvas, const RECT& area, BYTE alpha)
{
    const POINT at{.x = area.left, .y = area.top};
    const POINT from{};
    const SIZE size{.cx = canvas.width(), .cy = canvas.height()};
    const BLENDFUNCTION blend{.BlendOp = AC_SRC_OVER, .BlendFlags = 0, .SourceConstantAlpha = alpha, .AlphaFormat = 0};
    UPDATELAYEREDWINDOWINFO update{};
    update.cbSize = sizeof(update);
    update.pptDst = &at;
    update.psize = &size;
    update.hdcSrc = canvas.context();
    update.pptSrc = &from;
    update.pblend = &blend;
    update.dwFlags = ULW_ALPHA;
    UpdateLayeredWindowIndirect(window, &update);
}

void run(HWND game, const std::string& display_font)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); // (the start-up's own threads first)
    gp::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    if (gp::GdiplusStartup(&token, &input, nullptr) != gp::Ok) {
        return;
    }
    HWND window = make_window(game);
    unsigned frames = 0;
    double longest = 0.0;
    const Clock::time_point began = Clock::now();
    const auto seconds = [](Clock::time_point from) { return std::chrono::duration<double>(Clock::now() - from).count(); };
    if (window != nullptr) {
        std::unique_ptr<Canvas> canvas;
        std::unique_ptr<TapeScene> scene;
        double painting = 0.0; // (the room's, and all the frames')
        double drawing = 0.0;
        double least = kLeastFrameSeconds;
        Clock::time_point first = began;
        Clock::time_point last = began;
        Clock::time_point fading;
        bool fade = false;
        for (;;) {
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != 0) {
                DispatchMessageW(&message);
            }
            if (!fade && (finishing().load() || seconds(began) > kMostSeconds)) {
                fade = true;
                fading = Clock::now();
            }
            const double faded = fade ? seconds(fading) / kFadeSeconds : 0.0;
            if (faded >= 1.0) {
                break;
            }
            RECT area{};
            if (client_area(game, &area)) {
                const int width = area.right - area.left;
                const int height = area.bottom - area.top;
                if (!canvas || canvas->width() != width || canvas->height() != height) {
                    const Clock::time_point from = Clock::now();
                    canvas = std::make_unique<Canvas>(width, height);
                    if (!canvas->made()) {
                        break;
                    }
                    scene = std::make_unique<TapeScene>(width, height, display_font);
                    painting += seconds(from);
                }
                if (frames == 0) {
                    first = Clock::now(); // (the animation's time: from its first picture)
                } else {
                    longest = std::max(longest, seconds(last));
                }
                last = Clock::now();
                const auto time = static_cast<float>(seconds(first));
                scene->draw(time, canvas->pixels());
                drawing += seconds(last);
                show(window, *canvas, area, static_cast<BYTE>(255.0 * (1.0 - faded)));
                least = TapeScene::at_rest(time) && !fade ? kTapeFrameSeconds : kLeastFrameSeconds;
                if (frames++ == 0) {
                    // right over the game's window, under anything that is over that
                    HWND above = GetWindow(game, GW_HWNDPREV);
                    SetWindowPos(window, above != nullptr && above != window ? above : HWND_TOP, 0, 0, 0, 0,
                                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
                    startup_timeline::mark("the start-up's animation up (on its thread)");
                }
            }
            // the next composition (a screen's refresh), and no more than ~80 a second - 30 once the camera is at rest
            do {
                if (FAILED(DwmFlush())) {
                    Sleep(10);
                }
            } while (seconds(last) < least);
        }
        DestroyWindow(window);
        get_log("start-up animation: painted in %.0f ms, %.1f ms a frame", painting * 1000.0, frames != 0 ? drawing * 1000.0 / frames : 0.0);
    }
    gp::GdiplusShutdown(token);
    get_log("start-up animation: %u frames in %.2f s, the longest %.0f ms apart", frames, seconds(began), longest * 1000.0);
}

} // namespace

void start(HWND game, const std::string& display_font)
{
    static bool started = false;
    if (started || finishing().load()) {
        return;
    }
    started = true;
    std::thread([game, display_font] { run(game, display_font); }).detach();
}

void finish() { finishing().store(true); }

void keep_until_menu() { kept_until_menu().store(true); }

bool hides_messages() { return kept_until_menu().load() && !finishing().load(); }

void level_shown()
{
    if (!kept_until_menu().load()) {
        finish();
    }
}

} // namespace boot_splash
