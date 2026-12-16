#pragma once

// NOT ORIGINAL - (round FEHOME3) the start-up's timeline: each step of the game's start-up logged with its time since
// the process began ("start-up: 4.21 s - the renderer started"), so the order of the start-up's work and where its time
// goes can be read from thug2-decomp.log. Marks after `finish` (the main menu up) log nothing.
namespace startup_timeline {

// Seconds since the process was created (the system's own creation time, not since WinMain).
double seconds_since_launch();
// "start-up: <seconds> s - <what>" logged, unless the start-up is over.
void mark(const char* what);
// The same, "<what> <detail>".
void mark(const char* what, const char* detail);
// The start-up over (logged with its time; null: not logged); later marks log nothing.
void finish(const char* what);
// Whether `finish` has been called.
bool finished();

} // namespace startup_timeline
