#pragma once

#include <cstdint>

// NOT ORIGINAL - the client's reading of the host's clock stamps (message 9, one in each of the host's packets,
// counting up by one a packet), round FIX-LINK (the red team's RT-C-06). The original took any stamp up to 5000 ahead
// as the newest at once: one forged packet with stamp + 4999 made every real packet after it "late" for ~5000 packets
// (minutes) - and late packets skip every handler not registered to run late (animations, sparks, sounds, level
// switch...). Here a stamp moves the newest by at most kAheadLimit; one further ahead is taken only when kConfirmRun
// stamps in a row agree (each a few past the one before - real traffic after a long loss does that at once), and a
// run of kConfirmRun late stamps in a row, each just past the one before, is the real clock behind a forged newest: it
// becomes the newest. A forger now spoils at most about one real packet per forged packet, never minutes of them.
// (Between our own games the session seal - wire/link_seal.h - keeps forged packets out altogether.)
namespace net::stamps {

constexpr uint32_t kAheadLimit = 64;   // stamps a real host's packet can be ahead after ordinary loss
constexpr uint32_t kWindow = 5000;     // the original's: stamps further apart than this have wrapped around
constexpr uint8_t kConfirmRun = 8;     // stamps in a row that confirm a jump
constexpr uint16_t kRunStep = 8;       // ... each at most this far past the one before

// A run of stamps that didn't fit (per connection).
struct Run {
    uint16_t last = 0;
    uint8_t count = 0;
    uint8_t kind = 0; // 0 none, 1 far ahead, 2 late
};

enum class Result : uint8_t {
    kFresh,    // the newest now (`skipped`: stamps jumped over)
    kRepeat,   // the newest again (the original drops the rest of the packet)
    kLate,     // older than the newest (the packet's messages are late)
    kFarAhead, // too far ahead to be taken alone: not late, not the newest
};
struct Outcome {
    Result result = Result::kFresh;
    uint32_t skipped = 0;
};

// `stamp` read against the connection's newest stamp (0: none yet) and its run.
Outcome track(uint32_t& newest, Run& run, uint16_t stamp);

} // namespace net::stamps
