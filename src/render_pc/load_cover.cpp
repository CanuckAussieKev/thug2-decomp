// NOT ORIGINAL - the loading screen kept over a level's first frames (load_cover.h).
#include "render_pc/load_cover.h"

#include <windows.h>

#include <chrono>
#include <cstdint>

#include "base/core/no_destroy.h"
#include "engine/gfx/engine_parts.h"
#include "engine/gfx/gpu.h"
#include "engine/gfx/level_cover.h"
#include "engine/gfx/loading_console.h"
#include "engine/gfx/renderer.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/screen_2d.h"
#include "engine/sys/stopwatch.h"
#include "engine/file/boot_files.h"
#include "platform/boot_splash.h"
#include "platform/run_log.h"
#include "platform/startup_timeline.h"
#include "render_pc/loading_bar.h"
#include "render_pc/loading_console_panel.h"
#include "render_pc/loading_screen.h"
#include "render_pc/rt_light_world.h"
#include "render_pc/scatter_world.h"

namespace render::load_cover {

namespace {

using Clock = std::chrono::steady_clock;
constexpr double kMillisecondsPerSecond = 1000.0;

struct Cover {
    bool shown = false;    // a loading screen with a picture (or black) was shown since the last hide
    bool blank = false;    // it was black
    bool bar = false;      // its loading bar ran (SetLoadingBarTime - 0x004B7400's timer)
    bool covering = false; // the level's first frames: covered until ready
    Clock::time_point since;       // the original's hide
    Clock::time_point bar_time;    // the bar's time last moved on
    uint64_t pipelines_before = 0; // the pipelines made when the last frame's cover was drawn (or at the hide)
    uint32_t frames = 0;           // the frames covered
    uint64_t steps_at_hide = 0;    // (round LS2) the simulation's steps (frame_clock's vblanks) at the original's hide
    bool light_noted = false;      // (round LS2) the console told the level's first light is ready
    bool exposure_noted = false;   // ... and the camera's exposure settled
    Clock::time_point last_frame;  // (round QUITNET) when the last covered frame was asked about (or the hide)
};

Cover& cover()
{
    static core::NoDestroy<Cover> state;
    return state.get();
}

double seconds_since(Clock::time_point then) { return std::chrono::duration<double>(Clock::now() - then).count(); }

} // namespace

void screen_shown(bool kept, bool blank, bool dialog)
{
    Cover& own = cover();
    level_cover::note_loading_screen(); // (round HAZE: a load begun - automation's `waitfor level`)
    own.covering = false; // (a new loading screen: the last level's first frames are over)
    own.shown = !kept && !dialog;
    own.blank = blank;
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

bool frame_covered()
{
    Cover& own = cover();
    // (every frame: the first light's hold runs its own state - rt_light_world.h)
    const bool light_held = rt_light_world::hold_first_light(false);
    if (!own.covering) {
        gfx::loading_console::level_shown(); // (a hide with nothing to cover: the console ends with it)
        return false;
    }
    ++own.frames;
    const uint64_t made = gpu().pipelines_made();
    // (round HITCH) ... and none still being made ahead for the level (the pipelines its last runs drew)
    const std::size_t pending = gpu().pipelines_pending();
    const bool drew_from_ready = made == own.pipelines_before && pending == 0;
    const bool movie = engine_parts().current_movie() != nullptr;
    // (round LS2) the world shows the level's light: its first light, and the lighting's cut shown (rt_daylight.h
    // cut_settling - the stores still being written for the light the clock published, at most kCutMostSeconds)
    const bool lit = !light_held && !rt::cut_settling();
    // (round LS2) the camera's exposure settled - asked once the light is ready: before it the picture still changes
    const bool exposure = lit && gpu().exposure_settled();
    // (round FASTBOOT) its decals and clutter laid - made on a worker (scatter_world.h)
    const bool laid = scatter_world::settled();
    const bool ready = movie || (drew_from_ready && lit && exposure && laid);
    const double seconds = seconds_since(own.since);
    // (round QUITNET) each covered frame's time and what it waited on - where a level's first frames' time goes
    const double frame_ms = seconds_since(own.last_frame) * kMillisecondsPerSecond;
    own.last_frame = Clock::now();
    const Gpu::PipelineTimes times = gpu().pipeline_times();
    get_log("loading screen: covered frame %u - %.0f ms (%.0f ms since the hide): %llu pipelines made, %zu being made; "
            "the first light %s, the exposure %s (so far, all threads: graphics pipelines %.0f ms, compute %.0f ms, "
            "passes' GLSL compiled %.0f ms)",
            own.frames, frame_ms, seconds * kMillisecondsPerSecond,
            static_cast<unsigned long long>(made - own.pipelines_before), pending, lit ? "ready" : "not ready",
            exposure ? "settled" : "not settled", times.graphics_ms, times.compute_ms, times.glsl_ms);
    if (lit && !own.light_noted) {
        own.light_noted = true;
        gfx::loading_console::get_note("first frames: the first light ready (%.0f ms)", seconds * kMillisecondsPerSecond);
    }
    if (exposure && !own.exposure_noted) {
        own.exposure_noted = true;
        gfx::loading_console::get_note("first frames: the camera's exposure settled (%.0f ms)",
                                       seconds * kMillisecondsPerSecond);
    }
    if (ready || seconds >= kMostSeconds) {
        own.covering = false;
        level_cover::set_covered(false); // (the simulation's next step on the next loop: the player's first control)
        const uint64_t steps = frame_clock::fetch_retrace_count() - own.steps_at_hide;
        const char* why = "not ready: the camera's exposure";
        if (!lit) {
            why = "not ready: its first light";
        } else if (!drew_from_ready) {
            why = "not ready: still making pipelines";
        } else if (!laid) {
            why = "not ready: its decals and clutter";
        }
        const level_cover::RunCounts runs = level_cover::runs_under_cover();
        get_log("loading screen: the level shown %.0f ms after the original's hide, %u frames covered, %llu simulation "
                "steps under them (run: %llu for a network game, %llu owed the level) - %s",
                seconds * kMillisecondsPerSecond, own.frames - 1, static_cast<unsigned long long>(steps),
                static_cast<unsigned long long>(runs.net_game), static_cast<unsigned long long>(runs.owed),
                ready ? "ready" : why);
        gfx::loading_console::level_shown();
        boot_splash::level_shown(); // (round FASTBOOT: the start-up's animation fades into the first level shown)
        // (not original: round FEHOME3 - the start-up's timeline: the first level's first frame shown; a second level
        // shown ends the timeline if nothing else did)
        static int levels_shown = 0;
        if (levels_shown++ == 0) {
            startup_timeline::mark("the level shown (its first ready frame)");
        } else {
            startup_timeline::finish(nullptr);
            fs::boot_files::end(false); // (round FASTBOOT2: a start straight into a level)
        }
        return false;
    }
    if (!drew_from_ready) {
        gfx::loading_console::get_note("first frames: %llu pipelines made, %zu being made", static_cast<unsigned long long>(made - own.pipelines_before),
                                       pending);
    }
    return true;
}

void draw_cover()
{
    Cover& own = cover();
    WaitForSingleObject(screen_2d().screen_mutex(), INFINITE);
    if (own.blank) {
        gpu().clear(0, nullptr, gpu_value::kClearTarget, 0, 1.0F, 0);
    } else {
        draw_loading_screen_picture();
    }
    // (the bar by the time since it was last drawn, as the loading screen's timer moves it on - 0x004B6FF0)
    const Clock::time_point now = Clock::now();
    const double moved = std::chrono::duration<double>(now - own.bar_time).count();
    own.bar_time = now;
    if (own.bar) {
        draw_progress_bar(moved + screen_2d().elapsed_seconds());
    }
    gfx::loading_console::draw_panel();
    ReleaseMutex(screen_2d().screen_mutex());
    // (the cover's own draws are not the frame's: the next frame is measured from here)
    own.pipelines_before = gpu().pipelines_made();
}

} // namespace render::load_cover
