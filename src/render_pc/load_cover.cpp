// NOT ORIGINAL - the loading screen kept over a level's first frames (load_cover.h).
#include "render_pc/load_cover.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <utility>

#include "base/core/no_destroy.h"
#include "base/maths/x87.h"
#include "engine/gfx/engine_parts.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/level_cover.h"
#include "engine/gfx/loading_console.h"
#include "engine/gfx/renderer.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/screen_2d.h"
#include "engine/sys/stopwatch.h"
#include "engine/file/boot_files.h"
#include "engine/net/session_query.h"
#include "platform/board_wipe.h"
#include "platform/board_wipe_scene.h"
#include "platform/boot_splash.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"
#include "platform/screenshot_files.h"
#include "platform/startup_timeline.h"
#include "render_pc/loading_bar.h"
#include "render_pc/loading_console_panel.h"
#include "render_pc/loading_screen.h"
#include "render_pc/rt_light_world.h"
#include "render_pc/scatter_world.h"
#include "render_pc/screenshot_capture.h"

namespace render::load_cover {

namespace {

using Clock = std::chrono::steady_clock;
constexpr double kMillisecondsPerSecond = 1000.0;

// (round BOARDWIPE) The wipe onto the level, once it is ready.
enum class Reveal : uint8_t {
    kNotReady,
    kCovering, // the loading picture still drawn: the paint not everywhere yet
    kUnder,    // the level drawn, the paint over it: its first frames on their way to the screen
    kOpening,
    kPicture, // (one wipe) the loading picture in full view for a moment, once the paint is gone
    kMelting, // ... and fading, the level under it
};
constexpr int kFramesUnder = 3; // (presented one after the other: the first is on the screen by the last)

struct Cover {
    bool shown = false;    // a loading screen with a picture (or black) was shown since the last hide
    bool blank = false;    // it was black
    bool bar = false;      // its loading bar ran (SetLoadingBarTime - 0x004B7400's timer)
    bool covering = false; // the level's first frames: covered until ready
    std::optional<Clock::time_point> asked; // (round BOARDWIPE) the load's first screen: a kept frame, as the change is asked for
    Clock::time_point since;       // the original's hide
    Clock::time_point bar_time;    // the bar's time last moved on
    uint64_t pipelines_before = 0; // the pipelines made when the last frame's cover was drawn (or at the hide)
    uint32_t frames = 0;           // the frames covered
    uint64_t steps_at_hide = 0;    // (round LS2) the simulation's steps (frame_clock's vblanks) at the original's hide
    bool light_noted = false;      // (round LS2) the console told the level's first light is ready
    bool exposure_noted = false;   // ... and the camera's exposure settled
    int levels_shown = 0;          // (since the start)
    bool wiped = false;            // (round BOARDWIPE) a board wipe began for this load
    bool board_ready = false;      // ... the next one's board is painted ahead
    Reveal reveal = Reveal::kNotReady;
    int frames_under = 0;
    Clock::time_point melting_since;
    float opacity = 1.0F; // the loading picture's
    Clock::time_point ready_since;
    const char* why = "";          // (the level counted as ready: what it was, for the log)
    Clock::time_point last_frame;  // (round QUITNET) when the last covered frame was asked about (or the hide)
};

Cover& cover()
{
    static core::NoDestroy<Cover> state;
    return state.get();
}

double seconds_since(Clock::time_point then) { return std::chrono::duration<double>(Clock::now() - then).count(); }

// --- (round BOARDWIPE) the board wipes ---------------------------------------------------------------------------------

// [features] board_wipe: 0 none, 1 any of the boards, 2 and up one of them.
int wipe_setting()
{
    static build_info::LiveInt setting{"features", "board_wipe", 1};
    return setting.get();
}
std::optional<board_wipe::Board> only_board()
{
    constexpr int kFirst = 2;
    const int board = wipe_setting() - kFirst;
    return board >= 0 && board < static_cast<int>(board_wipe::kBoardCount) ? std::optional(static_cast<board_wipe::Board>(board)) : std::nullopt;
}

// The last frame shown, read back from the renderer; nothing in it when it can't be (a format of more than 8 bits).
board_wipe::Picture last_frame()
{
    board_wipe::Picture picture;
    sys::screenshot::TickCycle frame;
    std::string error;
    if (!gfx::screenshot_capture::capture_last_frame(&frame, &error) || sys::screenshot::get_bytes_per_pixel(frame.format) != sizeof(uint32_t)) {
        get_log("board wipe: the last frame can't be read (%s)", error.empty() ? "its format" : error.c_str());
        return picture;
    }
    picture.width = frame.width;
    picture.height = frame.height;
    picture.pixels.resize(static_cast<std::size_t>(frame.width) * static_cast<std::size_t>(frame.height));
    std::memcpy(picture.pixels.data(), frame.bytes.data(), std::min(frame.bytes.size(), std::span(picture.pixels).size_bytes()));
    constexpr uint32_t kOpaque = 0xFF000000U;
    std::ranges::transform(picture.pixels, picture.pixels.begin(), [](uint32_t pixel) { return pixel | kOpaque; });
    return picture;
}

// The next load's board painted ahead, while there is nothing to wait for.
void paint_ahead(Cover* own)
{
    if (!own->board_ready && own->levels_shown > 0 && wipe_setting() != 0 && !boot_splash::up() && board_wipe::over()) {
        own->board_ready = true;
        board_wipe::next(only_board(), level_cover::second_wipe());
    }
}

// One wipe: the loading picture kept until it has been seen, then melted into the level. True: still drawn this frame.
bool melt_step(Cover* own)
{
    if (own->reveal == Reveal::kPicture) {
        if (board_wipe::seconds_gone() >= kPictureSeconds) {
            own->reveal = Reveal::kMelting;
            own->melting_since = Clock::now();
        }
        return true;
    }
    const double gone = std::min(seconds_since(own->melting_since) / kMeltSeconds, 1.0);
    constexpr double kThree = 3.0;
    constexpr double kTwo = 2.0;
    own->opacity = static_cast<float>(1.0 - (gone * gone * (kThree - (kTwo * gone)))); // (slow at both ends)
    return gone < 1.0;
}

// The level is ready: whether the loading picture is still drawn this frame; `done`: nothing is over the level any more.
bool reveal_step(Cover* own, bool* done)
{
    *done = false;
    if (own->wiped && seconds_since(own->ready_since) > kMostWipeSeconds) {
        get_log("board wipe: not over %.0f s after the level was ready - dropped", kMostWipeSeconds);
        board_wipe::drop();
        own->wiped = false;
    }
    if (own->wiped && (own->reveal == Reveal::kPicture || own->reveal == Reveal::kMelting)) {
        *done = !melt_step(own);
        return !*done;
    }
    if (!own->wiped || board_wipe::over()) {
        *done = true;
        return false;
    }
    if (own->reveal == Reveal::kCovering) {
        if (!board_wipe::closed()) {
            return true;
        }
        own->reveal = Reveal::kUnder;
        own->frames_under = 0;
        return false;
    }
    if (own->reveal == Reveal::kUnder && ++own->frames_under >= kFramesUnder) {
        own->reveal = Reveal::kOpening;
        board_wipe::open();
    }
    return false;
}

} // namespace

void picture_coming()
{
    Cover& own = cover();
    // (another picture before the last load's hide: that load's wipe, if any, goes on)
    if (own.shown || own.levels_shown == 0 || wipe_setting() == 0 || boot_splash::up() || !board_wipe::over()) {
        return;
    }
    const Clock::time_point began = Clock::now();
    board_wipe::Picture last = last_frame();
    if (last.pixels.empty()) {
        return;
    }
    if (const std::optional<board_wipe::Board> only = only_board(); !own.board_ready || (only && *only != board_wipe::next_board())) {
        board_wipe::next(only, level_cover::second_wipe());
    }
    const double read = seconds_since(began);
    board_wipe::cover(std::move(last));
    own.board_ready = false;
    own.wiped = true;
    get_log("board wipe: begun - the last frame read in %.1f ms, over the window in %.1f ms", read * kMillisecondsPerSecond,
            (seconds_since(began) - read) * kMillisecondsPerSecond);
}

void screen_shown(bool kept, bool blank, bool dialog)
{
    Cover& own = cover();
    level_cover::note_loading_screen(); // (round HAZE: a load begun - automation's `waitfor level`)
    // (round CUTCOVER) A frame kept while the load's picture is what the screen shows - up, or over the level's first
    // frames until they are ready - keeps that picture: the frame kept IS the loading picture. A cutscene started by the
    // level's load (its read keeps the frame before the level's HideLoadingScreen) is so: the load's cover goes on, the
    // hide covers the cutscene's first frames like the level's, the simulation - the cutscene's clock - held until one is
    // ready, and the board wipe onto the level stays the load's. Before, the frame kept ended the load's picture: the hide
    // covered nothing, nothing opened the wipe (over the window until its own time-out), the cutscene ran on under it.
    if (kept && !dialog && (own.shown || own.covering)) {
        own.shown = true;
        own.covering = false;
        own.reveal = Reveal::kNotReady;
        own.opacity = 1.0F;
        level_cover::set_covered(false); // (until the hide: the load's own frames run as they did)
        return;
    }
    own.covering = false; // (a new loading screen: the last level's first frames are over)
    own.shown = !kept && !dialog;
    own.blank = blank;
    own.reveal = Reveal::kNotReady;
    own.opacity = 1.0F;
    own.asked = own.asked.value_or(Clock::now());
    if (own.wiped) {
        board_wipe::open(); // (round BOARDWIPE: the picture is up under it)
        own.wiped = own.shown;
    }
    if (own.shown && !blank) {
        boot_splash::finish(); // (round FASTBOOT: a loading picture of the game's own - the start-up's animation over)
    }
    level_cover::set_covered(false);
}

void screen_hidden()
{
    Cover& own = cover();
    if (!own.shown) {
        return;
    }
    own.shown = false;
    own.covering = true;
    own.bar = renderer().loading_bar_timer() != 0U; // (asked before hide_loading_screen stops it)
    own.since = Clock::now();
    own.bar_time = own.since;
    own.last_frame = own.since;
    own.pipelines_before = gpu().pipelines_made();
    own.frames = 0;
    own.steps_at_hide = frame_clock::fetch_retrace_count();
    own.light_noted = false;
    own.exposure_noted = false;
    level_cover::set_covered(true); // (the main loop holds the simulation from its next loop - level_cover.h)
}

void loading_frame() { (void)rt_light_world::hold_first_light(true); }

namespace {

// The level is in full view: the simulation goes on, the player has control.
void level_shown(Cover* own)
{
    own->covering = false;
    own->wiped = false;
    level_cover::set_covered(false); // (the simulation's next step on the next loop: the player's first control)
    const uint64_t steps = frame_clock::fetch_retrace_count() - own->steps_at_hide;
    const level_cover::RunCounts runs = level_cover::runs_under_cover();
    get_log("loading screen: the level shown %.0f ms after the original's hide (%.0f of them the board wipe's and the picture's), %u frames covered, %llu simulation "
            "steps under them (run: %llu for a network game, %llu owed the level) - %s; %.0f ms after the load's first screen",
            seconds_since(own->since) * kMillisecondsPerSecond, seconds_since(own->ready_since) * kMillisecondsPerSecond, own->frames - 1,
            static_cast<unsigned long long>(steps), static_cast<unsigned long long>(runs.net_game), static_cast<unsigned long long>(runs.owed), own->why,
            seconds_since(own->asked.value_or(own->since)) * kMillisecondsPerSecond);
    own->asked.reset();
    gfx::loading_console::level_shown();
    boot_splash::level_shown(); // (round FASTBOOT: the start-up's animation fades into the first level shown)
    // (not original: round FEHOME3 - the start-up's timeline: the first level's first frame shown; a second level
    // shown ends the timeline if nothing else did)
    if (own->levels_shown++ == 0) {
        startup_timeline::mark("the level shown (its first ready frame)");
    } else {
        startup_timeline::finish(nullptr);
        fs::boot_files::end(false); // (round FASTBOOT2: a start straight into a level)
    }
}

// Whether the level can be seen: its readiness read from the renderer's own state (load_cover.h), or kMostSeconds gone.
bool level_ready(Cover* own, bool light_held)
{
    const uint64_t made = gpu().pipelines_made();
    // (round HITCH) ... and none still being made ahead for the level (the pipelines its last runs drew)
    const std::size_t pending = gpu().pipelines_pending();
    const bool drew_from_ready = made == own->pipelines_before && pending == 0;
    const bool movie = engine_parts().current_movie() != nullptr;
    // (round LS2) the world shows the level's light: its first light, and the lighting's cut shown (rt_daylight.h
    // cut_settling - the stores still being written for the light the clock published, at most kCutMostSeconds)
    const bool lit = !light_held && !rt::cut_settling();
    // (round LS2) the camera's exposure settled - asked once the light is ready: before it the picture still changes
    const bool exposure = lit && gpu().exposure_settled();
    // (round FASTBOOT) its decals and clutter laid - made on a worker (scatter_world.h)
    const bool laid = scatter_world::settled();
    const bool ready = movie || (drew_from_ready && lit && exposure && laid);
    const double seconds = seconds_since(own->since);
    // (round QUITNET) each covered frame's time and what it waited on - where a level's first frames' time goes
    const double frame_ms = seconds_since(own->last_frame) * kMillisecondsPerSecond;
    own->last_frame = Clock::now();
    const Gpu::PipelineTimes times = gpu().pipeline_times();
    get_log("loading screen: covered frame %u - %.0f ms (%.0f ms since the hide): %llu pipelines made, %zu being made; "
            "the first light %s, the exposure %s (so far, all threads: graphics pipelines %.0f ms, compute %.0f ms, "
            "passes' GLSL compiled %.0f ms)",
            own->frames, frame_ms, seconds * kMillisecondsPerSecond,
            static_cast<unsigned long long>(made - own->pipelines_before), pending, lit ? "ready" : "not ready",
            exposure ? "settled" : "not settled", times.graphics_ms, times.compute_ms, times.glsl_ms);
    if (lit && !own->light_noted) {
        own->light_noted = true;
        gfx::loading_console::get_note("first frames: the first light ready (%.0f ms)", seconds * kMillisecondsPerSecond);
    }
    if (exposure && !own->exposure_noted) {
        own->exposure_noted = true;
        gfx::loading_console::get_note("first frames: the camera's exposure settled (%.0f ms)",
                                       seconds * kMillisecondsPerSecond);
    }
    own->why = "ready";
    if (!ready) {
        own->why = "not ready: the camera's exposure";
        if (!lit) {
            own->why = "not ready: its first light";
        } else if (!drew_from_ready) {
            own->why = "not ready: still making pipelines";
        } else if (!laid) {
            own->why = "not ready: its decals and clutter";
        }
    }
    if (ready || seconds >= kMostSeconds) {
        return true;
    }
    if (!drew_from_ready) {
        gfx::loading_console::get_note("first frames: %llu pipelines made, %zu being made", static_cast<unsigned long long>(made - own->pipelines_before),
                                       pending);
    }
    return false;
}

} // namespace

bool frame_covered()
{
    Cover& own = cover();
    // (every frame: the first light's hold runs its own state - rt_light_world.h)
    const bool light_held = rt_light_world::hold_first_light(false);
    if (!own.covering) {
        own.asked.reset();
        gfx::loading_console::level_shown(); // (a hide with nothing to cover: the console ends with it)
        paint_ahead(&own);
        return false;
    }
    if (own.reveal == Reveal::kNotReady) {
        ++own.frames;
        if (!level_ready(&own, light_held)) {
            return true;
        }
        own.ready_since = Clock::now();
        own.reveal = level_cover::second_wipe() ? Reveal::kCovering : Reveal::kPicture;
        // (nothing waited for in a network game; a movie is a picture of its own, going on already)
        if (own.wiped && (net::in_net_game() || engine_parts().current_movie() != nullptr)) {
            board_wipe::drop();
            own.wiped = false;
        }
    }
    bool done = false;
    const bool picture = reveal_step(&own, &done);
    if (done) {
        level_shown(&own);
    }
    return picture;
}

void draw_cover()
{
    Cover& own = cover();
    WaitForSingleObject(screen_2d().screen_mutex(), INFINITE);
    if (own.blank) {
        gpu().clear(0, nullptr, gpu_value::kClearTarget, 0, 1.0F, 0);
    } else {
        draw_loading_screen_picture(own.opacity);
    }
    // (the bar by the time since it was last drawn, as the loading screen's timer moves it on - 0x004B6FF0)
    const Clock::time_point now = Clock::now();
    const double moved = std::chrono::duration<double>(now - own.bar_time).count();
    own.bar_time = now;
    const bool melting = own.opacity < 1.0F; // (the picture alone)
    if (own.bar && !melting) {
        draw_progress_bar(maths::X87(moved) + screen_2d().elapsed_seconds());
    }
    if (!melting) {
        gfx::loading_console::draw_panel();
    }
    ReleaseMutex(screen_2d().screen_mutex());
    // (the cover's own draws are not the frame's: the next frame is measured from here)
    own.pipelines_before = gpu().pipelines_made();
}

} // namespace render::load_cover
