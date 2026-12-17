// NOT ORIGINAL - a level's first frames under the loading screen (level_cover.h).
#include "engine/gfx/level_cover.h"

#include <array>
#include <atomic>

#include "engine/gfx/day_clock.h"
#include "engine/net/session_query.h"
#include "platform/board_wipe.h"
#include "platform/platform_config.h"

namespace render::level_cover {

namespace {
// (read by the device's meter as it records - the drawing thread's - and set by the frame's end: atomic)
std::atomic<bool>& covered_flag()
{
    static std::atomic<bool> flag{false};
    return flag;
}
// (round INTROCOVER) the loops under the cover the simulation ran, by why (net_game, owed) - load_cover's log line
std::array<std::atomic<uint64_t>, 2>& run_counts()
{
    static std::array<std::atomic<uint64_t>, 2> counts{};
    return counts;
}
std::atomic<uint64_t>& screens_count()
{
    static std::atomic<uint64_t> count{0};
    return count;
}
} // namespace

void set_covered(bool covered)
{
    if (covered) {
        for (std::atomic<uint64_t>& count : run_counts()) {
            count.store(0);
        }
    }
    covered_flag().store(covered);
}

RunCounts runs_under_cover() { return {.net_game = run_counts()[0].load(), .owed = run_counts()[1].load()}; }

void note_loading_screen() { screens_count().fetch_add(1); }

uint64_t loading_screens() { return screens_count().load(); }

void note_last_stage()
{
    if (!net::in_net_game()) {
        // [features] board_wipe_twice=1 (the default): the loading picture always seen between two wipes, however quick the load
        static build_info::LiveInt twice{"features", "board_wipe_twice", 1};
        board_wipe::last_stage(twice.on());
    }
}

bool covered() { return covered_flag().load(); }

bool holds_simulation()
{
    if (!covered()) {
        return false; // (asked once a loop: nothing more read while nothing is covered)
    }
    const Facts facts{.covered = true, .net_game = net::in_net_game(), .owed = !day_clock::light_ready()};
    if (facts.net_game) {
        run_counts()[0].fetch_add(1);
    } else if (facts.owed) {
        run_counts()[1].fetch_add(1);
    }
    return holds(facts);
}

} // namespace render::level_cover
