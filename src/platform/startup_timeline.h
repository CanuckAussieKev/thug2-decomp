#pragma once

#include <cstdint>

// NOT ORIGINAL - (round FEHOME3) the start-up's timeline: each step of the game's start-up logged with its time since
// the process began ("start-up: 4.21 s - the renderer started"), so the order of the start-up's work and where its time
// goes can be read from thug2-decomp.log. Marks after `finish` (the main menu up) log nothing.
// (round FASTBOOT2) Each mark also says what the thread that marks first (the game's main one) did with files since the
// last one, when it was anything to speak of: how many it opened, how long the opens and the reads took it. A slow start
// whose time went into files reads differently from one whose time went into work - the same files take 0.1 s or 10 s,
// by what else uses the disk and what Windows still has of them in memory.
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

// (round FASTBOOT2) A file opened, or bytes read of one, timed from here to its end (fs_win32/win32_disk.cpp, and the
// wait for an overlapped read). Nothing is timed once the start-up is over or on other threads.
enum class FileWork : uint8_t {
    kOpen,
    kRead,
};
class FileTimer {
public:
    explicit FileTimer(FileWork work);
    ~FileTimer();
    FileTimer(const FileTimer&) = delete;
    FileTimer& operator=(const FileTimer&) = delete;
    FileTimer(FileTimer&&) = delete;
    FileTimer& operator=(FileTimer&&) = delete;

private:
    FileWork work_;
    int64_t from_ = 0; // (0: not timed)
};

} // namespace startup_timeline
