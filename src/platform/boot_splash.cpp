// NOT ORIGINAL - the start-up's animation: see boot_splash.h.
#include "platform/boot_splash.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <objidl.h>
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
#include "platform/layered_window.h"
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

std::atomic<bool>& started()
{
    static std::atomic<bool> begun{false};
    return begun;
}

// (round LIVEMENU) kept over the first view until the front end's first menu (keep_until_menu)
std::atomic<bool>& kept_until_menu()
{
    static std::atomic<bool> kept{false};
    return kept;
}

void run(HWND game, const std::string& display_font)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); // (the start-up's own threads first)
    gp::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    if (gp::GdiplusStartup(&token, &input, nullptr) != gp::Ok) {
        return;
    }
    HWND window = layered_window::make(game, L"thug2-decomp start-up");
    unsigned frames = 0;
    double longest = 0.0;
    const Clock::time_point began = Clock::now();
    const auto seconds = [](Clock::time_point from) { return std::chrono::duration<double>(Clock::now() - from).count(); };
    if (window != nullptr) {
        std::unique_ptr<layered_window::Canvas> canvas;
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
            if (layered_window::client_area(game, &area)) {
                const int width = area.right - area.left;
                const int height = area.bottom - area.top;
                if (!canvas || canvas->width() != width || canvas->height() != height) {
                    const Clock::time_point from = Clock::now();
                    canvas = std::make_unique<layered_window::Canvas>(width, height);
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
                layered_window::show(window, *canvas, area, static_cast<BYTE>(255.0 * (1.0 - faded)), layered_window::Alpha::kWhole);
                least = TapeScene::at_rest(time) && !fade ? kTapeFrameSeconds : kLeastFrameSeconds;
                if (frames++ == 0) {
                    layered_window::put_over(window, game);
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
    if (finishing().load() || started().exchange(true)) {
        return;
    }
    std::thread([game, display_font] { run(game, display_font); }).detach();
}

void finish() { finishing().store(true); }

void keep_until_menu() { kept_until_menu().store(true); }

bool up() { return started().load() && !finishing().load(); }

bool hides_messages() { return kept_until_menu().load() && !finishing().load(); }

void level_shown()
{
    if (!kept_until_menu().load()) {
        finish();
    }
}

} // namespace boot_splash
