#pragma once

// NOT ORIGINAL - [debug] jump_log (thug2-decomp.ini, default 0): the log lines (prefix "jump-log:", with the main
// loop's frame) that follow the jump button from the controller to the ollie, to find where a press that crouches the
// skater does not become a jump on release. This is the engine's half (it knows nothing of the skater): the lines'
// writer, the event gate in the pad input, the event handlers' run, and - for a short window after a release - each
// script started on the skater and each command its scripts run (what took over). The skater's half is
// game/rider/jump_log.h. With the switch off every call returns at once (one cached test) and no line is written.
// (round FLOATGOAL) While it's on, every command that starts, stops or pauses a sound, a stream or the music is logged
// too, and every StartGap / EndGap, on whichever object a script runs it ("jump-log: f=<frame> sound Obj_PlayStream parademusic on <object> in
// <script>"), and whether an object's stream started (stream_component.cpp) - a muted test game can't be listened to.
// (round T1NJGOALS) Also each broadcast event and the scripts listening for it (tracker.cpp - a goal stage waiting for
// one), and what became of a goal's voice line (game/goals/goal_ped.cpp).

#include <cstdint>
#include <string>


namespace objects::jump_log {

// The switch (read again after the settings file is written).
bool on();
// The name of a checksum, as the scripts spell it (0x%08X when unknown).
std::string name_of(uint32_t checksum);
// One line: "jump-log: f=<frame> <text>".
void line(const std::string& text);
// The events that matter: the jump button's press / release and "Ollied" (and the jump the skater announces).
bool is_jump_event(uint32_t type);
// The jump button's pad events (the pad input posts them to the skater).
constexpr uint32_t kJumpDownEvent = 0x42717176;
constexpr uint32_t kJumpUpEvent = 0xBBBEF674;

// A release happened on the object `ident`: for the next kWindowFrames frames its scripts' starts and commands are
// logged (at most kWindowLines lines). `why` names what opened it.
void open_window(uint32_t ident, const char* why);
// Whether the window is open on the object `ident` (round PHYS5: the skater's half adds its own lines while it is).
bool watching(uint32_t ident);
// Once a frame: follows the switch (the script observer on / off) and closes the window when it has run out.
void tick();

} // namespace objects::jump_log
