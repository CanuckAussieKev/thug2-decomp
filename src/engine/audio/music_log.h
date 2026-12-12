#pragma once

#include <cstdint>

namespace script {
class Context;
} // namespace script

// NOT ORIGINAL - [debug] music_log=1 (default 0): the music's pause state over time in thug2-decomp.log - each
// PauseMusic / PauseStream a script runs (its value, the scripts it runs in, the state before and after) and each track
// the player starts. What a "music missing" report needs: which script left the music paused, and when.
namespace audio::music_log {

// The switch ([debug] music_log, read again as it changes).
bool on();

// A script's PauseMusic (`music` true) or PauseStream: `value` its argument, `before` / `after` the halted flag.
void pause_command(bool music, int value, script::Context context, bool before, bool after);

// A track the player starts (play_track: the name it was given).
void track_started(const char* name);

} // namespace audio::music_log
