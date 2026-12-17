#pragma once

#include <cstdint>

// NOT ORIGINAL - (round LS2) a level's first frames under the loading screen (render_pc/load_cover.h keeps it up over
// them until the level is ready to be seen): what the rest of the engine reads of it.
//
// The player gets control on the first frame shown, not before: while the cover is up the main loop holds the
// simulation (engine/sys/mlp.cpp - the loop's held pace, as the demo viewer's pause: no clock counted, no input read, no
// task run, no simulation step of the renderer's - only the frame drawn again, as a render-only frame draws it). The
// original's state at its own hide moment (HideLoadingScreen) is where the simulation waits: its next step runs on the
// loop after the level is shown - the same steps in the same order, only later in wall-clock time.
//
// The one exception is what the simulation itself still owes the level at that moment: the time of day's clock
// (day_clock.h) sets the level's state on the step of the hide, and the level's own scripts for it
// (tod_manager_state_transition: night geometry with collision, trigger boxes, fake lights) are run to their end there
// and then (tod_manager.h TodSet::kLoaded). Only a transition that doesn't end that way (a level's own transition script
// waiting on time) is owed: the simulation runs, under the cover, until it has ended (day_clock.h light_ready), and is
// held from there. Normally nothing is owed: held from the hide.
//
// (round INTROCOVER) The original's own transition is not owed: load_level's TODManager_SetTODInstant spawns one on every
// load (the front end's too), and the original runs it over the level's first frames, seen - 242 of them for an older
// level's fake lights (tod_manager_update_fakelights). Counted as owed, it ran 225-243 steps under the cover on every
// such load, and a level's first 4 s - its intro camera (College's career intro) - went by unseen.
//
// Not in a network game: the other players' simulations run on (their updates, the session's clocks and time-outs), so
// ours does too - the cover still hides the frames that aren't ready.
//
// No input while covered (engine/ext/extension.h game_input_blocked): the steps that do run under the cover - the time
// of day's owed ones, a network game's - read no key or controller, as a player who hasn't touched them yet.
namespace render::level_cover {

// render_pc/load_cover's: the level's first frames covered (from the original's hide until the first ready frame).
void set_covered(bool covered);
// Whether the frame being drawn is covered: a view not shown yet - the camera's eye starts at its target on every one of
// them (gpu_vulkan/vulkan_hdr.cpp's meter), as at a cut.
[[nodiscard]] bool covered();
// (round HAZE) The loading screens shown since the start (render_pc/load_cover's screen_shown notes each): a level's
// load is under one, so a level asked for has loaded once this has grown and the cover is down - devtools/automation's
// `waitfor level` after a `level` (the same level asked for again was "there" before its load had even begun).
void note_loading_screen();
[[nodiscard]] uint64_t loading_screens();
// (round BOARDWIPE) The load's last stage has begun - the level's collision is being read, the last of its files, or its
// load script has ended: the board wipe onto the level starts to cover the loading picture (platform/board_wipe.h), so
// that what is left of the load goes by under it. Only with second_wipe on, and not in a network game: nothing there waits
// for a wipe.
void note_last_stage();
// [features] board_wipe_twice: a second wipe from the loading picture onto the level. Off (the default) the picture melts
// into it (render_pc/load_cover.h).
[[nodiscard]] bool second_wipe();
// Whether the main loop holds this loop's simulation (asked once a loop, at its start): covered, not a network game,
// and nothing owed by the simulation (above).
[[nodiscard]] bool holds_simulation();
// (round INTROCOVER) The loops since the cover went up (set_covered(true)) that holds_simulation let run, by why: a
// network game, or the simulation owed the level (day_clock.h light_ready) - load_cover's log line.
struct RunCounts {
    uint64_t net_game = 0;
    uint64_t owed = 0;
};
[[nodiscard]] RunCounts runs_under_cover();

// The rule alone (the check's): whether a loop with these facts is held.
struct Facts {
    bool covered = false;
    bool net_game = false;
    bool owed = false; // the level's own time-of-day scripts still running (day_clock.h light_ready false)
};
[[nodiscard]] constexpr bool holds(const Facts& facts) { return facts.covered && !facts.net_game && !facts.owed; }

} // namespace render::level_cover
