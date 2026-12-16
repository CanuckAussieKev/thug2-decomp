// NOT ORIGINAL - (round FEHOME3) the start-up's timeline: see startup_timeline.h.

#include "platform/startup_timeline.h"

#include <windows.h>

#include <atomic>
#include <cstdint>

#include "platform/run_log.h"

namespace startup_timeline {

namespace {

std::atomic<bool>& over()
{
    static std::atomic<bool> done{false};
    return done;
}

uint64_t as_ticks(const FILETIME& time)
{
    return (static_cast<uint64_t>(time.dwHighDateTime) << 32U) | time.dwLowDateTime;
}

} // namespace

double seconds_since_launch()
{
    constexpr double kTicksPerSecond = 1.0e7; // FILETIME: 100 ns
    FILETIME created{};
    FILETIME exited{};
    FILETIME kernel{};
    FILETIME user{};
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user) == 0) {
        return 0.0;
    }
    FILETIME now{};
    GetSystemTimePreciseAsFileTime(&now);
    const uint64_t from = as_ticks(created);
    const uint64_t to = as_ticks(now);
    return to > from ? static_cast<double>(to - from) / kTicksPerSecond : 0.0;
}

void mark(const char* what)
{
    if (!over().load()) {
        get_log("start-up: %.2f s - %s", seconds_since_launch(), what);
    }
}

void mark(const char* what, const char* detail)
{
    if (!over().load()) {
        get_log("start-up: %.2f s - %s %s", seconds_since_launch(), what, detail != nullptr ? detail : "");
    }
}

void finish(const char* what)
{
    if (!over().exchange(true) && what != nullptr) {
        get_log("start-up: %.2f s - %s (the start-up over)", seconds_since_launch(), what);
    }
}

bool finished() { return over().load(); }

} // namespace startup_timeline
