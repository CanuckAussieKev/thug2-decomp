#pragma once

// NOT ORIGINAL - [debug] jump_log (thug2-decomp.ini, default 0): the log lines (prefix "jump-log:", with the main
// loop's frame) that follow the jump button from the controller to the ollie, to find where a press that crouches the
// skater does not become a jump on release. This is the engine's half (it knows nothing of the skater): the lines'
// writer, the event gate in the pad input, the event handlers' run, and - for a short window after a release - each
// script started on the skater and each command its scripts run (what took over). The skater's half is
// game/rider/jump_log.h. With the switch off every call returns at once (one cached test) and no line is written.

#include <cstdint>
#include <string>

#include "base/core/api.h"

namespace objects::jump_log {

// The switch (read again after the settings file is written).
THUG2_API bool on();
// The name of a checksum, as the scripts spell it (0x%08X when unknown).
THUG2_API std::string name_of(uint32_t checksum);
// One line: "jump-log: f=<frame> <text>".
THUG2_API void line(const std::string& text);
// The events that matter: the jump button's press / release and "Ollied" (and the jump the skater announces).
THUG2_API bool is_jump_event(uint32_t type);
// The jump button's pad events (the pad input posts them to the skater).
constexpr uint32_t kJumpDownEvent = 0x42717176;
constexpr uint32_t kJumpUpEvent = 0xBBBEF674;

// A release happened on the object `ident`: for the next kWindowFrames frames its scripts' starts and commands are
// logged (at most kWindowLines lines). `why` names what opened it.
THUG2_API void open_window(uint32_t ident, const char* why);
// Once a frame: follows the switch (the script observer on / off) and closes the window when it has run out.
THUG2_API void tick();

} // namespace objects::jump_log
