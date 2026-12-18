// NOT ORIGINAL - thug2_board_wipe_check.exe: the board wipes' pictures (platform/board_wipe_scene.h) without the game or a
// window - every board at several shapes of window: the picture untouched at the start, all of it covered when the
// covering time is up (however few frames it took), nothing left when the opening time is up, colours never above their
// alpha on the way, the board the same the second time. `--pictures <folder> [<width> <height>]`: a row of stills of
// each board written there as PNG files. `--times [<width> <height>]`: how long a frame takes. `--played`: the wipes
// themselves (platform/board_wipe.h) over a window of the check's own, behind every other: opened when asked and not
// before, covering again, dropped, the window resized and minimised on the way, one nobody opens. Exit code 0 when
// every check passes.

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>
#include <windows.h>

#include "base/core/checked_index.h"
#include "platform/board_wipe.h"
#include "platform/board_wipe_scene.h"
#include "platform/screenshot_files.h"
#include "platform/spray_paint.h"
#include "tests/no_error_dialogs.h"

namespace {

using board_wipe::Board;

struct Size {
    int width;
    int height;
    [[nodiscard]] std::size_t pixels() const { return static_cast<std::size_t>(width) * static_cast<std::size_t>(height); }
};

constexpr std::array<const char*, board_wipe::kBoardCount> kNames{"original", "kickflip", "rides_away"};
constexpr uint32_t kSeed = 7;

int& failures()
{
    static int count = 0;
    return count;
}

void check(bool good, const std::string& what)
{
    if (!good) {
        ++failures();
        std::printf("FAILED: %s\n", what.c_str());
    }
}

bool all(std::span<const uint32_t> pixels, uint32_t from, uint32_t to)
{
    return std::ranges::all_of(pixels, [from, to](uint32_t pixel) { return (pixel >> 24U) >= from && (pixel >> 24U) <= to; });
}

bool within_alpha(std::span<const uint32_t> pixels)
{
    return std::ranges::all_of(pixels, [](uint32_t pixel) {
        const uint32_t alpha = pixel >> 24U;
        return ((pixel >> 16U) & 0xFFU) <= alpha && ((pixel >> 8U) & 0xFFU) <= alpha && (pixel & 0xFFU) <= alpha;
    });
}

// A whole wipe, `rate` frames a second.
void check_wipe(Board board, Size size, double rate)
{
    const std::string name = std::format("{} at {} x {}, {} frames a second", core::at(kNames, board), size.width, size.height, rate);
    board_wipe::Scene scene(board, size.width, size.height);
    std::vector<uint32_t> pixels(size.pixels());
    const double covered = board_wipe::cover_seconds(board);
    const double opened = board_wipe::open_seconds(board);
    for (int time = 0; time < 2; ++time) { // (the same scene again: as good as new)
        scene.begin(kSeed);
        scene.draw(0.0, -1.0, {}, pixels);
        check(all(pixels, 0, 0), name + ": something on the picture before the wipe");
        bool good = true;
        for (double at = 1.0 / rate; at < covered; at += 1.0 / rate) {
            scene.draw(at, -1.0, {}, pixels);
            good = good && within_alpha(pixels);
        }
        scene.draw(covered, -1.0, {}, pixels);
        check(all(pixels, 255, 255), name + ": the picture seen through the paint");
        scene.draw(covered + 1.0, -1.0, {}, pixels);
        check(all(pixels, 255, 255), name + ": the picture seen through the paint later on");
        for (double at = 1.0 / rate; at < opened; at += 1.0 / rate) {
            scene.draw(covered + 1.0 + at, at, {}, pixels);
            good = good && within_alpha(pixels);
        }
        check(good, name + ": a colour above its alpha");
        scene.draw(covered + 1.0 + opened, opened, {}, pixels);
        check(all(pixels, 0, 0), name + ": something left at the end");
        scene.rest();
    }
    const std::vector<uint32_t> behind(size.pixels(), spray::kOpaque | 0x336699U);
    scene.begin(kSeed);
    scene.draw(0.0, -1.0, behind, pixels);
    check(pixels == behind, name + ": the picture behind changed before the wipe");
    scene.draw(covered / 2.0, -1.0, behind, pixels);
    check(all(pixels, 255, 255), name + ": the window seen through the picture behind");
}

// The last picture, and the next: plain, a shade from side to side.
std::vector<uint32_t> plain(Size size, uint32_t rgb)
{
    std::vector<uint32_t> out(size.pixels());
    for (std::size_t i = 0; i < out.size(); ++i) {
        const auto across = static_cast<float>(i % static_cast<std::size_t>(size.width)) / static_cast<float>(size.width);
        core::at(out, i) = spray::kOpaque | spray::shade(rgb, 0.7F + (across * 0.5F));
    }
    return out;
}

bool write_picture(const std::filesystem::path& file, std::span<const uint32_t> pixels, Size size)
{
    std::vector<uint8_t> rgb;
    rgb.reserve(pixels.size() * 3);
    for (const uint32_t pixel : pixels) {
        for (const uint32_t shift : {16U, 8U, 0U}) {
            rgb.push_back(static_cast<uint8_t>((pixel >> shift) & 0xFFU));
        }
    }
    std::vector<uint8_t> png;
    if (!sys::screenshot::encode_png(rgb.data(), size.width, size.height, &png)) {
        return false;
    }
    std::ofstream out(file, std::ios::binary);
    std::ranges::for_each(png, [&out](uint8_t byte) { out.put(static_cast<char>(byte)); });
    return out.good();
}

// Each board's stills: named by the part of the covering (0..1), or of the opening (1..2), they are at.
void write_stills(const std::filesystem::path& folder, Size size)
{
    const std::vector<uint32_t> last = plain(size, 0x7A5230U);
    const std::vector<uint32_t> next = plain(size, 0x8FB6C8U);
    for (const Board board : {Board::kOriginal, Board::kKickflip, Board::kRidesAway}) {
        board_wipe::Scene scene(board, size.width, size.height);
        std::vector<uint32_t> pixels(size.pixels());
        scene.begin(kSeed);
        const double covered = board_wipe::cover_seconds(board);
        constexpr double kFrame = 1.0 / 60.0;
        constexpr double kHeld = 0.2;
        double time = 0.0;
        for (const double still : {0.12, 0.3, 0.5, 0.7, 1.0, 1.15, 1.3, 1.45, 1.6, 1.8}) {
            const double until = still <= 1.0 ? still * covered : covered + kHeld + ((still - 1.0) * board_wipe::open_seconds(board));
            for (;; time = std::min(until, time + kFrame)) {
                scene.draw(time, time - covered - kHeld, {}, pixels);
                if (time >= until) {
                    break;
                }
            }
            std::vector<uint32_t> picture(size.pixels());
            std::ranges::transform(still > 1.0 ? next : last, pixels, picture.begin(), spray::over);
            const std::filesystem::path file = folder / std::format("{}_{:03}.png", core::at(kNames, board), static_cast<int>((still * 100.0) + 0.5));
            check(write_picture(file, picture, size), "couldn't write " + file.string());
        }
    }
}

double milliseconds_since(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

void show_times(Size size)
{
    const std::vector<uint32_t> behind = plain(size, 0x7A5230U);
    for (const Board board : {Board::kOriginal, Board::kKickflip, Board::kRidesAway}) {
        auto start = std::chrono::steady_clock::now();
        board_wipe::Scene scene(board, size.width, size.height);
        const double made = milliseconds_since(start);
        std::vector<uint32_t> pixels(size.pixels());
        start = std::chrono::steady_clock::now();
        scene.begin(kSeed);
        const double begun = milliseconds_since(start);
        const double covered = board_wipe::cover_seconds(board);
        const double whole = covered + board_wipe::open_seconds(board);
        double total = 0.0;
        double longest = 0.0;
        double longest_at = 0.0;
        int frames = 0;
        int slow = 0;
        for (double time = 0.0; time < whole; time += 1.0 / 60.0) {
            start = std::chrono::steady_clock::now();
            scene.draw(time, time - covered, time < covered ? std::span<const uint32_t>(behind) : std::span<const uint32_t>(), pixels);
            const double took = milliseconds_since(start);
            total += took;
            slow += took > 10.0 ? 1 : 0;
            ++frames;
            if (took > longest) {
                longest = took;
                longest_at = time;
            }
        }
        std::printf("%-10s %d x %d: made in %.1f ms, begun in %.1f, a frame %.2f, the longest %.2f (at %.2f s), %d of %d over 10 ms\n", core::at(kNames, board), size.width,
                    size.height, made, begun, total / frames, longest, longest_at, slow, frames);
    }
}

// --- the wipes over a window -------------------------------------------------------------------------------------------

// Waits (the window's messages handled) until `is`, at most `most` seconds; the seconds it took, below 0: it never was.
double seconds_until(bool (*is)(), double most)
{
    const auto start = std::chrono::steady_clock::now();
    constexpr double kMilliseconds = 1000.0;
    for (;;) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != 0) {
            DispatchMessageW(&message);
        }
        const double seconds = milliseconds_since(start) / kMilliseconds;
        if (is()) {
            return seconds;
        }
        if (seconds > most) {
            return -1.0;
        }
        Sleep(2);
    }
}

bool never() { return false; }

void check_time(double seconds, double from, double to, const std::string& what)
{
    check(seconds >= from && seconds <= to, std::format("{}: {:.2f} s, not {:.2f} to {:.2f}", what, seconds, from, to));
    std::printf("%s: %.2f s\n", what.c_str(), seconds);
}

void check_played()
{
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = &DefWindowProcW;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = L"thug2 board wipe check";
    RegisterClassExW(&window_class);
    constexpr Size kSize{.width = 640, .height = 360};
    HWND window = CreateWindowExW(WS_EX_NOACTIVATE, window_class.lpszClassName, L"", WS_POPUP, 0, 0, kSize.width, kSize.height, nullptr, nullptr,
                                  window_class.hInstance, nullptr);
    constexpr UINT kBehind = SWP_NOACTIVATE | SWP_NOMOVE;
    SetWindowPos(window, HWND_BOTTOM, 0, 0, kSize.width, kSize.height, kBehind | SWP_SHOWWINDOW);
    const auto picture = [kSize] { return board_wipe::Picture{.width = kSize.width, .height = kSize.height, .pixels = plain(kSize, 0x7A5230U)}; };
    constexpr Board kBoard = Board::kOriginal;
    const double covers = board_wipe::cover_seconds(kBoard);
    const double opens = board_wipe::open_seconds(kBoard);
    constexpr double kSlack = 0.25;
    check(board_wipe::over(), "a wipe up before any was asked for");
    board_wipe::enable(window);
    board_wipe::next(kBoard, false);

    board_wipe::last_stage();
    check(board_wipe::over(), "a last stage without a load began a wipe");

    board_wipe::cover(picture());
    check_time(seconds_until(&board_wipe::closed, 3.0), covers - kSlack, covers + kSlack, "covered");
    check_time(seconds_until(&board_wipe::over, 0.5), -1.0, -1.0, "still covered, nobody having opened it");
    board_wipe::open();
    check_time(seconds_until(&board_wipe::over, 3.0), opens - kSlack, opens + kSlack, "opened");

    board_wipe::next(kBoard, false);
    board_wipe::cover(picture());
    board_wipe::open();
    board_wipe::last_stage();
    board_wipe::last_stage();
    check_time(seconds_until(&board_wipe::closed, 5.0), (covers * 2.0) + opens - kSlack, (covers * 2.0) + opens + kSlack, "twice: covered again");
    board_wipe::open();
    check_time(seconds_until(&board_wipe::over, 3.0), opens - kSlack, opens + kSlack, "... opened");

    // (round MIXWIPE: any of the boards, wiping off the picture too - the second wipe by another board, painted while the
    // first plays)
    board_wipe::next(std::nullopt, true);
    board_wipe::cover(picture());
    board_wipe::open();
    board_wipe::last_stage();
    check_time(seconds_until(&board_wipe::closed, 6.0), 0.5, 6.0, "mixed: covered again by the other board");
    board_wipe::open();
    check_time(seconds_until(&board_wipe::over, 3.0), 0.1, 3.0, "... opened");

    board_wipe::next(kBoard, false);
    board_wipe::cover(picture());
    board_wipe::open();
    check_time(seconds_until(&board_wipe::over, 3.0), covers + opens - kSlack, covers + opens + kSlack, "a slow load: opened onto its picture");
    static_cast<void>(seconds_until(&never, 0.2));
    check(board_wipe::seconds_gone() > 0.15, "gone, but not for as long as it was");
    board_wipe::last_stage();
    check(board_wipe::seconds_gone() <= 0.0, "up again, but counted as gone");
    SetWindowPos(window, HWND_BOTTOM, 0, 0, 800, 600, kBehind);
    check_time(seconds_until(&board_wipe::closed, 3.0), covers - kSlack, covers + kSlack, "... covered again at its end, the window resized");
    ShowWindow(window, SW_SHOWMINNOACTIVE);
    board_wipe::open();
    check_time(seconds_until(&board_wipe::over, 3.0), opens - kSlack, opens + kSlack, "... opened, the window minimised");
    ShowWindow(window, SW_SHOWNOACTIVATE);
    SetWindowPos(window, HWND_BOTTOM, 0, 0, kSize.width, kSize.height, kBehind);

    board_wipe::next(kBoard, false);
    board_wipe::cover(picture());
    static_cast<void>(seconds_until(&never, 0.4));
    board_wipe::drop();
    check_time(seconds_until(&board_wipe::over, 3.0), 0.05, 0.14 + kSlack, "dropped half way");

    board_wipe::next(kBoard, false);
    board_wipe::cover(picture());
    check_time(seconds_until(&board_wipe::over, board_wipe::kMostClosedSeconds * 2.0), board_wipe::kMostClosedSeconds,
               board_wipe::kMostClosedSeconds + covers + opens + 1.0, "never opened: gone by itself");
    DestroyWindow(window);
}

int number(std::string_view text, int otherwise)
{
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && value > 0 ? value : otherwise;
}

} // namespace

int main(int argc, char** argv)
{
    tests::no_error_dialogs();
    const std::vector<std::string_view> words(argv, argv + argc);
    const auto size_from = [&words](std::size_t first) {
        return first + 1 < words.size() ? Size{.width = number(core::at(words, first), 1280), .height = number(core::at(words, first + 1), 720)}
                                        : Size{.width = 1280, .height = 720};
    };
    if (words.size() > 2 && core::at(words, 1) == "--pictures") {
        write_stills(std::filesystem::path(core::at(words, 2)), size_from(3));
        return failures() == 0 ? 0 : 1;
    }
    if (words.size() > 1 && core::at(words, 1) == "--times") {
        show_times(size_from(2));
        return 0;
    }
    if (words.size() > 1 && core::at(words, 1) == "--played") {
        check_played();
        std::printf("board wipes, played: %d checks FAILED\n", failures());
        std::fflush(stdout);
        std::quick_exit(failures() == 0 ? 0 : 1); // (the wipe's thread is still there)
    }
    constexpr std::array<Size, 6> kSizes{{{.width = 1280, .height = 720},
                                          {.width = 640, .height = 480},
                                          {.width = 1720, .height = 720},
                                          {.width = 600, .height = 900},
                                          {.width = 317, .height = 201},
                                          {.width = 64, .height = 48}}};
    for (const Board board : {Board::kOriginal, Board::kKickflip, Board::kRidesAway}) {
        for (const Size& size : kSizes) {
            check_wipe(board, size, 60.0);
        }
        check_wipe(board, {.width = 640, .height = 360}, 4.0);
        check_wipe(board, {.width = 640, .height = 360}, 240.0);
    }
    std::printf(failures() == 0 ? "board wipes: all checks passed\n" : "board wipes: %d checks FAILED\n", failures());
    return failures() == 0 ? 0 : 1;
}
