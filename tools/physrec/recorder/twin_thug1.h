#pragma once

// The twin session's THUG1 side (round T1TWIN - tools/physrec/README.md "Twin sessions"): inside the original THUG1
// (THUGPM.exe), loaded by physrec_inject --at-entry with the recorder. It takes the host's pad (our game,
// src/devtools/twin.h) frame for frame through the shared memory of src/devtools/twin_channel.h, seeds the random streams
// as the host does and writes the trace (script starts, the script commands of the trace list, the random draws, the
// skater's position) in the host's format. physrec_hook.cpp calls it from its THUG1 hooks.

#include <cstdint>
#include <string>

namespace twin_thug1 {

using LogFn = void (*)(const char* format, ...);

// The [twin] section of the recorder's ini (on=1 to take part): the shared memory opened, the trace started, the hooks
// that are the twin's own put in (the random functions, the script start, the script commands' table - before the game
// registers its commands: the DLL is loaded at the entry point). False: off or not installed (logged).
bool install(const std::string& ini_path, const std::string& out_dir, LogFn log);
bool on();

// Port 0's control data (the device's +0x1C, 0x21 bytes) after the game's own read - each main-loop pass: the pass's
// sim-frame decision, the barrier, the host's pad put in (true: the data was replaced), the random streams seeded, the
// frame's trace line.
bool pad_polled(uint8_t* data);
// (round T1TWIN3) The start gate: whether the skater's update of this pass may run (false until the pass was let
// through - both games loaded, at the barrier, the host's pad in), and the control bytes' neutral state before the
// device's read (the merged pad isn't read back as this side's own).
bool skater_may_update();
void neutralize(uint8_t* data);
// The local skater's object (id 0) is about to update / has updated (the composite object update, not paused).
void skater_updating(uintptr_t object);
// Any composite object's update begins (true) / ends (false): the object drawing when no script runs (keyed streams).
void object_update(uintptr_t object, bool begins);
// The main loop's pass ended.
void pass_end();
// While the game is held waiting: its window's messages (the game's pump).
using PumpFn = void(__cdecl*)();
void set_pump(PumpFn pump);
// (round T1TWIN4) THUG1's process ends on its own (its window closed, the game quit): the trace ended with a "# ended"
// line and this side marked ended, so the host ends its session at the same frame instead of playing on alone.
void process_ends();

} // namespace twin_thug1
