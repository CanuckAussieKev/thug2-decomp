#pragma once

#include <string>
#include <vector>
#include <array>

#include "base/core/api.h"
#include "base/core/format.h"

// Opens thug2-decomp.log next to the game exe for this run (thug2-decomp-2.log... when another copy of the game has
// it). The earlier runs' logs are moved down first: thug2-decomp.log -> thug2-decomp.prev.log -> .prev2.log -> .prev3.log
// (the oldest dropped). Others may read the log while it's written.
void log_open();
// A line, as it is: kept for get_log_tail, passed to the listener, written to the log (or the console) with its
// line end.
THUG2_API void log_line(const char* line);
// Every line given so far written to the file (and flushed). The lines go to the file from a thread of its own (the
// drawing thread never waits on the disk); this one waits for it - the end of the process, a crash report's end.
void log_flush();
// NOT ORIGINAL - (round GD) log_flush, then the file's bytes pushed from the system's cache to the disk: what was
// logged survives the machine itself going down after it (a lost GPU device whose driver reset fails ends in a stop
// error). Slow: only for such a report.
void log_flush_to_disk();
// NOT ORIGINAL - after a crash's report (crash_end_process): the whole log, the report at its end, copied to
// <log name>-crash-<date>_<time>.txt beside it (thug2-decomp-crash-2026-11-17_14-05-09.txt), a file no later run
// overwrites (the log itself is kept for 3 runs only: thug2-decomp.prev.log, .prev2, .prev3 - log_open). The copy's
// name is logged first. No allocation.
void log_keep_crash_copy();
// A printf-style line (as log_line); the format is checked against the arguments when it's compiled (text::format).
template <typename... Args>
void get_log(text::FormatFor<Args...> format, Args... args)
{
    // (a stack buffer for the usual line - no allocation: a crash is logged through here - the heap for a longer one)
    constexpr size_t kLineSize = 1024;
    std::array<char, kLineSize> line{};
    const size_t length = text::format_to(line, format, args...);
    if (length >= kLineSize) {
        log_line(text::format(format, args...).c_str());
        return;
    }
    log_line(line.data());
}
// The last `lines` lines logged (at most 32, oldest first; each cut at 319 characters) - kept in memory: the log file
// itself can't be opened again while it's written.
std::vector<std::string> get_log_tail(size_t lines);
// Called with each line logged, on the logging thread, after it's kept for get_log_tail (one listener: the loading console -
// engine/gfx/loading_console.h). It must not wait for locks or log.
void set_log_listener(void (*listener)(const char* line));
// NOT ORIGINAL - (round EDUI) one more listener, as set_log_listener's (the level editor's Log window -
// editor/level_editor_log_panel.h): called with each line after the first; up to four; the same one added twice is
// called once. It must not wait for locks or log.
THUG2_API void add_log_listener(void (*listener)(const char* line));

// Called after a crash (a fatal exception in the game, or any report that ends the process - platform/crash.h)
// has been logged - each of the first few, first
// chance (the code may still handle it). It must not allocate or take locks: the heap may be what broke. One hook:
// the level editor's (its last action and its autosave - editor/level_editor_layout.h).
THUG2_API void set_crash_hook(void (*hook)());
// The log file's Windows handle (INVALID_HANDLE_VALUE without one): the Debug CRT writes its reports there.
void* log_file_handle();

// Full path of `file_name` in the game folder (the folder holding the exe).
THUG2_API std::string game_folder_path(const char* file_name);

// An integer setting from thug2-decomp.ini in the game folder (`fallback` if absent).
THUG2_API int config_int(const char* section, const char* key, int fallback);
// A text setting from thug2-decomp.ini (`fallback` if absent; up to 255 characters).
std::string config_text(const char* section, const char* key, const char* fallback);
// Write an integer setting into thug2-decomp.ini (WritePrivateProfileString). Whether it was written.
THUG2_API bool config_set_int(const char* section, const char* key, int value);
// NOT ORIGINAL - a text setting of any length (a list: the level editor's favourites, recent pieces, keys) - "" if
// absent; and one written (`value` null: the key taken out). The next reads see it.
THUG2_API std::string config_long_text(const char* section, const char* key);
THUG2_API bool config_set_text(const char* section, const char* key, const char* value);
