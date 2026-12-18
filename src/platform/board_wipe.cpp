// NOT ORIGINAL - the board wipes round a level's load: see board_wipe.h.
#include "platform/board_wipe.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <dwmapi.h>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <span>
#include <thread>
#include <utility>
#include <vector>
#include <windows.h>

#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"
#include "platform/board_wipe_scene.h"
#include "platform/layered_window.h"
#include "platform/run_log.h"

namespace board_wipe {

namespace {

using Clock = std::chrono::steady_clock;

constexpr double kDropSeconds = 0.14;
constexpr double kMostStepSeconds = 0.05;   // (a frame held up longer: the wipe goes on from where it was seen)
constexpr double kLeastFrameSeconds = 0.006; // (no more than some 160 a second)
constexpr std::chrono::milliseconds kMostWait{100}; // (the game's, for the first frame)
constexpr std::array<const char*, kBoardCount> kNames{"the original", "the kickflip", "the one that rides away"};

double seconds_since(Clock::time_point then) { return std::chrono::duration<double>(Clock::now() - then).count(); }

enum class Stage : uint8_t { kNone, kCovering, kClosed, kOpening };

// What the game's thread asks and the wipe's thread answers.
struct Orders {
    std::mutex mutex;
    std::condition_variable asked;    // (the wipe's thread waits)
    std::condition_variable answered; // (the game's)
    HWND game = nullptr;
    Board board = Board::kOriginal;
    std::optional<Board> last_shown;
    std::optional<Board> then; // the second wipe's board when it is to be another (Mix it up)
    bool paint_ahead = false; // the board wanted ready
    bool begun = false;       // a wipe began for this load
    bool nearly_over = false; // ... and the load's last stage has
    bool start = false;       // ... and its thread hasn't taken it up yet
    bool first_up = false;    // its first frame is on the screen
    bool open = false;
    bool again = false; // cover once more when it has opened
    bool drop = false;
    Stage stage = Stage::kNone;
    std::optional<Clock::time_point> gone; // when the last one went
    Picture last; // what the first frames show under the paint
};

Orders& orders()
{
    static core::NoDestroy<Orders> state;
    return state.get();
}

uint32_t any_number() { return std::random_device{}(); }

// One of the boards other than `board`, at random.
Board another_than(Board board)
{
    return static_cast<Board>((static_cast<std::size_t>(board) + 1 + (any_number() % (kBoardCount - 1))) % kBoardCount);
}

// The picture at the window's size (the same, as a rule: the renderer draws at it).
std::vector<uint32_t> fitted(Picture picture, int width, int height)
{
    if (picture.pixels.empty() || (picture.width == width && picture.height == height)) {
        return std::move(picture.pixels);
    }
    std::vector<uint32_t> out;
    out.reserve(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
    for (int y = 0; y < height; ++y) {
        const auto row = static_cast<std::size_t>(y * picture.height / height) * static_cast<std::size_t>(picture.width);
        for (int x = 0; x < width; ++x) {
            out.push_back(core::at(picture.pixels, row + static_cast<std::size_t>(x * picture.width / width)));
        }
    }
    return out;
}

// The wipe's thread: the board painted ahead, then - from the first frame of a load's wipe until it is gone - its window.
class Player {
public:
    [[noreturn]] void run()
    {
        Orders& shared = orders();
        for (;;) {
            bool play_now = false;
            {
                std::unique_lock lock(shared.mutex);
                shared.asked.wait(lock, [&shared] { return shared.start || shared.paint_ahead; });
                play_now = shared.start;
                shared.start = false;
                shared.paint_ahead = false;
                board_ = shared.board;
                if (play_now) {
                    then_ = std::exchange(shared.then, std::nullopt);
                }
                game_ = shared.game;
                last_ = std::exchange(shared.last, {});
            }
            if (play_now) {
                play();
            } else {
                RECT area{};
                if (layered_window::client_area(game_, &area)) {
                    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); // (the game is being played)
                    fit(area, true);
                    scene_->rest();
                    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
                }
            }
        }
    }

private:
    // The scene and the window's picture made for the window's size, if they aren't. True: anew.
    bool fit(const RECT& area, bool alone)
    {
        const int width = area.right - area.left;
        const int height = area.bottom - area.top;
        if (scene_ != nullptr && scene_->board() == board_ && scene_->width() == width && scene_->height() == height) {
            return false;
        }
        scene_ = std::make_unique<Scene>(board_, width, height, alone);
        return true;
    }

    // Where the wipe is now, by its time and what is asked; false: gone.
    bool go_on()
    {
        Orders& shared = orders();
        const std::scoped_lock lock(shared.mutex);
        if (shared.drop && dropped_ < 0.0) {
            dropped_ = time_;
        }
        if (dropped_ >= 0.0 && time_ - dropped_ >= kDropSeconds) {
            return false;
        }
        if (shared.stage == Stage::kClosed && (shared.open || time_ - cover_seconds(board_) > kMostClosedSeconds)) {
            if (!shared.open) {
                get_log("board wipe: nothing to open onto for %.0f s - opened", kMostClosedSeconds);
            }
            shared.open = false;
            shared.stage = Stage::kOpening;
            opening_ = time_;
        }
        if (shared.stage == Stage::kOpening && time_ - opening_ >= open_seconds(board_)) {
            if (!shared.again) {
                return false;
            }
            shared.again = false;
            shared.stage = Stage::kCovering;
            switch_board_ = then_.has_value();
            begin();
        }
        return true;
    }

    void begin()
    {
        time_ = 0.0;
        opening_ = -1.0;
        seed_ = any_number();
        begun_ = false;
        ++wipes_;
    }

    void draw(HWND window)
    {
        RECT area{};
        if (window == nullptr || !layered_window::client_area(game_, &area)) {
            Sleep(10); // (minimised: the wipe goes on unseen)
            return;
        }
        if (std::exchange(switch_board_, false)) {
            take_then();
        }
        const bool anew = fit(area, false);
        paint_then_ahead();
        if (canvas_ == nullptr || canvas_->width() != scene_->width() || canvas_->height() != scene_->height()) {
            canvas_ = std::make_unique<layered_window::Canvas>(scene_->width(), scene_->height());
            behind_ = fitted(std::exchange(last_, {}), scene_->width(), scene_->height());
        }
        if (!canvas_->made()) {
            Sleep(10);
            return;
        }
        const bool from_the_start = anew || !begun_; // (another size: painted again, up to where it was)
        if (from_the_start) {
            scene_->begin(seed_);
            begun_ = true;
        }
        if (time_ >= cover_seconds(board_)) {
            behind_ = {};
        }
        const Clock::time_point from = Clock::now();
        if (from_the_start || opening_ >= 0.0 || dropped_ >= 0.0 || !scene_->still(time_)) {
            scene_->draw(time_, opening_ >= 0.0 ? time_ - opening_ : -1.0, behind_, canvas_->pixels());
            const double kept = dropped_ >= 0.0 ? std::clamp(1.0 - ((time_ - dropped_) / kDropSeconds), 0.0, 1.0) : 1.0;
            layered_window::show(window, *canvas_, area, static_cast<BYTE>(255.0 * kept), layered_window::Alpha::kPixel);
        }
        drawing_ += seconds_since(from);
        if (frames_++ == 0) {
            layered_window::put_over(window, game_);
        }
    }

    // A frame is on the screen: what the game's thread waits for.
    void answer()
    {
        Orders& shared = orders();
        {
            const std::scoped_lock lock(shared.mutex);
            if (shared.stage == Stage::kCovering && shown_ >= cover_seconds(board_)) {
                shared.stage = Stage::kClosed;
            } else if (shared.first_up) {
                return;
            }
            shared.first_up = true;
        }
        shared.answered.notify_all();
    }

    void play()
    {
        HWND window = layered_window::make(game_, L"thug2-decomp board wipe");
        dropped_ = -1.0;
        frames_ = 0;
        wipes_ = 0;
        drawing_ = 0.0;
        first_ = board_;
        begin();
        const Clock::time_point began = Clock::now();
        Clock::time_point last = began;
        double longest = 0.0;
        while (go_on()) {
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != 0) {
                DispatchMessageW(&message);
            }
            draw(window);
            shown_ = time_;
            do {
                if (FAILED(DwmFlush())) {
                    Sleep(10);
                }
            } while (seconds_since(last) < kLeastFrameSeconds);
            answer();
            const double took = frames_ == 1 ? kLeastFrameSeconds : seconds_since(last); // (the first: the window's making)
            last = Clock::now();
            longest = std::max(longest, took);
            time_ += std::min(took, kMostStepSeconds);
        }
        if (window != nullptr) {
            DestroyWindow(window);
        }
        canvas_.reset();
        behind_ = {};
        last_ = {};
        const double seconds = seconds_since(began);
        const bool took_then = then_.has_value();
        if (took_then) { // (no second wipe in this one: it comes as a wipe of its own, with this board, painted)
            take_then();
        }
        if (first_ != board_) {
            get_log("board wipe: %s first, then %s", core::at(kNames, first_), core::at(kNames, board_));
        }
        get_log("board wipe: %s, %u times in %.2f s at %d x %d - %.0f frames a second, %.1f ms to draw one, the longest %.0f ms apart",
                core::at(kNames, board_), wipes_, seconds, scene_ != nullptr ? scene_->width() : 0, scene_ != nullptr ? scene_->height() : 0,
                frames_ / seconds, frames_ != 0 ? drawing_ * 1000.0 / frames_ : 0.0, longest * 1000.0);
        Orders& shared = orders();
        {
            const std::scoped_lock lock(shared.mutex);
            shared.stage = Stage::kNone;
            shared.gone = Clock::now();
            shared.open = false;
            shared.again = false;
            shared.drop = false;
            shared.first_up = true;
            shared.last_shown = board_;
            if (took_then) {
                shared.board = board_;
            }
        }
        shared.answered.notify_all();
    }

    // (Mix it up) The second wipe's board painted on another thread while the first one plays: it takes no time to begin.
    void paint_then_ahead()
    {
        if (then_ && *then_ != board_ && !then_scene_.valid() && scene_ != nullptr) {
            then_scene_ = std::async(std::launch::async, [board = *then_, width = scene_->width(), height = scene_->height()] {
                return std::make_unique<Scene>(board, width, height, true);
            });
        }
    }
    // The second wipe's board from now on (its scene too when it was painted for this size).
    void take_then()
    {
        if (!then_) {
            return;
        }
        board_ = *std::exchange(then_, std::nullopt);
        if (then_scene_.valid()) {
            std::unique_ptr<Scene> painted = then_scene_.get();
            if (scene_ == nullptr || (painted->width() == scene_->width() && painted->height() == scene_->height())) {
                scene_ = std::move(painted);
            }
        }
    }

    HWND game_ = nullptr;
    Board board_ = Board::kOriginal;
    Board first_ = Board::kOriginal;
    std::optional<Board> then_;
    std::future<std::unique_ptr<Scene>> then_scene_;
    bool switch_board_ = false;
    Picture last_;
    std::unique_ptr<Scene> scene_;
    std::unique_ptr<layered_window::Canvas> canvas_;
    std::vector<uint32_t> behind_;
    uint32_t seed_ = 0;
    double time_ = 0.0;     // (of the wipe that is on, from its first frame)
    double shown_ = 0.0;    // (the time of the frame on the screen)
    double opening_ = -1.0; // (when it began to open; below 0: it hasn't)
    double dropped_ = -1.0;
    bool begun_ = false;
    unsigned frames_ = 0;
    unsigned wipes_ = 0;
    double drawing_ = 0.0;
};

void start_locked(Orders* shared)
{
    shared->start = true;
    shared->first_up = false;
    shared->open = false;
    shared->again = false;
    shared->drop = false;
    shared->stage = Stage::kCovering;
    shared->asked.notify_one();
}

} // namespace

void enable(HWND game)
{
    Orders& shared = orders();
    {
        const std::scoped_lock lock(shared.mutex);
        if (shared.game != nullptr) {
            return;
        }
        shared.game = game;
    }
    std::thread([] {
        static core::NoDestroy<Player> player;
        player.get().run();
    }).detach();
}

void next(std::optional<Board> only, bool twice)
{
    Orders& shared = orders();
    const std::scoped_lock lock(shared.mutex);
    if (shared.game == nullptr) {
        return;
    }
    if (only) {
        shared.board = *only;
    } else if (shared.last_shown) {
        // (one of the others)
        shared.board = another_than(*shared.last_shown);
    } else {
        shared.board = static_cast<Board>(any_number() % kBoardCount);
    }
    // NOT ORIGINAL (round MIXWIPE): with any of the boards, the wipe off the loading picture is another one than the wipe
    // onto it
    shared.then = only || !twice ? std::nullopt : std::optional(another_than(shared.board));
    shared.begun = false;
    shared.paint_ahead = true;
    shared.asked.notify_one();
}

Board next_board()
{
    Orders& shared = orders();
    const std::scoped_lock lock(shared.mutex);
    return shared.board;
}

void cover(Picture last)
{
    Orders& shared = orders();
    std::unique_lock lock(shared.mutex);
    if (shared.game == nullptr || shared.stage != Stage::kNone) {
        return;
    }
    shared.begun = true;
    shared.nearly_over = false;
    shared.last = std::move(last);
    start_locked(&shared);
    shared.answered.wait_for(lock, kMostWait, [&shared] { return shared.first_up; });
}

void last_stage()
{
    Orders& shared = orders();
    const std::scoped_lock lock(shared.mutex);
    if (!shared.begun || shared.drop || std::exchange(shared.nearly_over, true)) {
        return;
    }
    if (shared.stage == Stage::kNone) {
        start_locked(&shared);
    } else {
        shared.again = true;
    }
}

void open()
{
    Orders& shared = orders();
    const std::scoped_lock lock(shared.mutex);
    shared.open = shared.stage != Stage::kNone;
}

void drop()
{
    Orders& shared = orders();
    const std::scoped_lock lock(shared.mutex);
    shared.drop = shared.stage != Stage::kNone;
}

bool closed()
{
    Orders& shared = orders();
    const std::scoped_lock lock(shared.mutex);
    return shared.stage == Stage::kClosed && !shared.open;
}

bool over()
{
    Orders& shared = orders();
    const std::scoped_lock lock(shared.mutex);
    return shared.stage == Stage::kNone;
}

double seconds_gone()
{
    Orders& shared = orders();
    const std::scoped_lock lock(shared.mutex);
    return shared.stage == Stage::kNone && shared.gone ? seconds_since(*shared.gone) : 0.0;
}

} // namespace board_wipe
