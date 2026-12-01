#pragma once

// NOT ORIGINAL - frame rates above 60 without touching the game ([Graphics] max_fps, present_mode). The game's simulation
// runs in ticks of 1/60 s on the wall clock, as it always has (frame_loop::Hub::get_main_loop: the logic tasks, the
// clock's vblank count - one per tick, so frame_length stays what it was -, the effects' tick in render::engine's
// render_frame). Between two ticks the main loop draws render-only frames: the world drawn again with every instance's
// transform, its bone palette and the cameras blended between the tick before and this one (render_pc/frame_interp.h),
// by alpha = the time since this tick was due / the tick's length. So what is shown lags the simulation by up to one tick
// (1/60 s) - the price of interpolation - and is never a guess (no extrapolation: nothing is drawn where the game didn't
// put it). A render-only frame runs no task, counts no vblank, asks for no input and leaves the game's random sequence
// as it found it.
//
//   max_fps=0          (the default) the original: one frame per tick, drawn as the tick left it - nothing here runs.
//   max_fps=N          up to N frames a second (60 - 1000): each tick's share of them (N / 60, the fraction carried to
//                      the next tick) spread evenly across the tick.
//   max_fps=uncapped   (or -1) as many as fit before the next tick is due.
//   present_mode=vsync (the default: FIFO, presents wait for the display - the original's), mailbox (the newest frame
//                      shown at the display's refresh, nothing waits) or immediate (shown at once, may tear) - each only
//                      where the device offers it, else vsync. With vsync the display's refresh caps the rate too.
//
// Frame generation (DLSS Frame Generation, FSR 3 - [Graphics] frame_generation, gpu_vulkan/vulkan_framegen.h) works on
// top of this: every presented frame - a tick's and each render-only one - is a drawn frame to it, and it shows its made
// frames between them (frames shown = the frames drawn here x its multiplier). The main loop's latency markers
// (GpuContext::latency_marker) time both kinds of frame for Reflex.
#include <cstdint>

namespace frame_pacing {

inline constexpr int kOriginal = 0;  // max_fps=0: one frame a tick
inline constexpr int kUncapped = -1; // max_fps=uncapped
inline constexpr int kTicksPerSecond = 60;
inline constexpr int kLowestCap = 60;
inline constexpr int kHighestCap = 1000;

enum class PresentMode : uint8_t { kVsync, kMailbox, kImmediate };

// [Graphics] max_fps as written: "" / "0" / anything unreadable -> 0 (the original); "uncapped" / "unlimited" / "-1" (any
// negative) -> kUncapped; N -> N clamped to 60 - 1000.
int parse_max_fps(const char* text);
// [Graphics] present_mode: "mailbox", "immediate" (any case); anything else vsync.
PresentMode parse_present_mode(const char* text);
const char* present_mode_name(PresentMode mode);

// The frames to draw in a tick (its own frame and the render-only ones after it, at least 1) for a cap, the fraction
// of a frame left over carried from tick to tick (`carry`, 0 - 1, updated) so that the frames a second come out at the
// cap. Uncapped: a large number (as many as fit - the caller stops at the next tick).
int frames_this_tick(int max_fps, double* carry);
inline constexpr int kUncappedFrames = 1000;

// When a tick's frame `index` (1 .. frames - 1; 0 is the tick's own) is due: evenly across the tick, from the time the
// tick was due (`tick_time`, `tick_length` performance-counter ticks).
uint64_t frame_due(uint64_t tick_time, uint64_t tick_length, int index, int frames);
// Whether a render-only frame may start at `now`: before the next tick is due (`next_tick`), and - while the renderer
// can reach the cap - ending by then by its smoothed `cost`. (Round PERF4) A renderer slower than the cap (its cost at
// least the cap's frame interval, `cap_interval` - the device the limit) starts its frames whenever the next tick isn't
// due yet: they come back to back at the device's own rate, each blended by its own start, so the motion shown advances
// as evenly as the frames are shown (the main loop waits for no frame's share of a tick then either). Before, a frame
// slower than a tick never fitted: frames were drawn only on the ticks (their own, a late one skipped) and after waits
// for a tick - shown every ~23 ms at 40 fps with the motion advancing 13 - 33 ms: the judder of "a stuttery 40 fps".
bool frame_fits(uint64_t now, uint64_t cost, uint64_t next_tick, uint64_t cap_interval);
// (round PERF4) The cap's frame interval in counter ticks (`frequency` a second): 1 / max_fps; 0 uncapped.
uint64_t cap_interval(int max_fps, uint64_t frequency);
// The smoothed cost after a render-only frame that took `took`: a quarter of the new time, which counts as at most one
// tick (`tick_length`) - a hitch (a texture load, the window moved) mustn't stop the frames for long. (Round PERF4) A
// frame of a whole tick or more makes it exactly a tick: the renderer is slower than the ticks now (frame_fits) - a
// smoothed cost only ever came near a tick, and its frames stayed out.
uint64_t cost_after_frame(uint64_t cost, uint64_t took, uint64_t tick_length);
// The smoothed cost after a tick whose frames it refused: an eighth less, so the frames are tried again - the estimate
// only learns from frames drawn, and without this a cost once too high would keep every frame out for good.
uint64_t cost_after_refusal(uint64_t cost);
// The blend between the tick before and this one for a frame drawn at `now`: the time since this tick was due over the
// tick's length, 0 - 1.
float blend_alpha(uint64_t now, uint64_t tick_time, uint64_t tick_length);
// (round EQUAL - the interpolation delay of a fixed-step loop's interpolated rendering: the shown time held a steady
// distance behind the clock, as Fiedler's "Fix Your Timestep" renders a step behind and networked games keep an
// interpolation buffer - Source's cl_interp) A frame can show only the time between the tick before and this one. While
// the device keeps up, every frame is drawn inside its tick and shows the time it is drawn at (blend_alpha's). A device
// slower than the ticks draws each tick's frame after its tick is over - by a lateness that steps with the ticks the
// loop skips to catch up -, and blend_alpha then shows each frame at its tick's end: the motion advancing 16.7 or 33.3
// ms between frames shown ~25 ms apart (BA at 2560x1440: 6.5 - 7.9 ms off the frames' spacing, median), a judder in
// what is shown. Here the time shown is the time drawn less a delay (`delay`, counter ticks, kept between frames): a
// frame past its tick's end raises it by a share of how far past (kDelayFollow), one before its tick's start lowers it
// so (not below 0) - it settles where the frames' lateness fits a tick, and the time shown advances with the frames. A
// frame drawn inside its tick with no delay moves nothing: while the device keeps up the frames are blend_alpha's
// exactly. The price is the delay - what is shown lags by it (up to about a tick) - while the device is slower than the
// ticks.
struct ShownDelay {
    double ticks = 0.0; // the delay in performance-counter ticks
};
inline constexpr double kDelayFollow = 0.25;
float shown_alpha(uint64_t now, uint64_t tick_time, uint64_t tick_length, ShownDelay* delay);
// The milliseconds the frame shows (the clock's time, frame_clock::get_time, is this tick's): `now_ms` less the part of a
// tick it is behind (1 - alpha ticks).
uint32_t shown_time_ms(uint32_t now_ms, float alpha);

} // namespace frame_pacing
