#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "base/maths/x87.h"

namespace maths {

// The game has two independent pseudo-random streams with the same algorithm. Rnd and signed_spread share the
// first; roll_side_stream uses the second, so code that needs repeatable sequences isn't disturbed by other random calls.

// Reset both streams to `seed`.
void seed_random(uint32_t seed);
// Random integer in [0, n) for n > 0, from the first stream.
int rnd(int limit);
// Random integer in [0, n) for n > 0, from the second stream.
int roll_side_stream(int limit);
// Random float in roughly [-range, range), from the first stream.
float signed_spread(float range);
// The same as the x87 leaves it in ST0 (not stored), as the original's x87 callers use it.
X87 plus_or_minus_exact(float range);

// NOT ORIGINAL - both streams' state (add, mul, value each), read and put back as a whole: a demo starts its run from
// the state it was recorded with (devtools/demo.h).
constexpr std::size_t kRandomStreamWords = 6;
using RandomStreams = std::array<uint32_t, kRandomStreamWords>;
RandomStreams random_streams();
void set_random_streams(const RandomStreams& streams);
// NOT ORIGINAL - told every draw (the stream: 0 the first, 1 the second; the limit; the result) while set: the
// simulation trace (devtools/demo.h -demo-trace). Null (the default): nothing told.
using DrawListener = void (*)(int stream, int limit, int result);
void set_draw_listener(DrawListener listener);

// NOT ORIGINAL (round PHYS19) - asked before every draw while set: streams of their own for the code drawing now (its
// draws then come from them and leave the game's as they are, unseen by the draw listener), or null - the game's. A
// ported career's stand-ins for its game's people draw from their own (game/rider/career_physics.cpp: THPS3's random
// streams are drawn only by THPS3's own code).
using StreamRouter = RandomStreams* (*)();
void set_stream_router(StreamRouter router);
// NOT ORIGINAL (round T1TWIN) - asked before the router: a twin session's streams keyed by who draws (the running
// script and its object, or the object ticking - devtools/twin.h), so that a draw one game makes and the other doesn't
// moves no one else's numbers. Unlike the router's, its draws are told to the draw listener. Null: not asked.
void set_keyed_router(StreamRouter router);
// NOT ORIGINAL (round TWINTH28) - told every seed_random (its seed) while set: a twin session's keyed streams start
// again where the game seeds its own (devtools/twin.h - a ported THPS3 career's run start, as THPS3.exe's ReplayInit
// seeded them). Null (the default): nothing told.
using SeedListener = void (*)(uint32_t seed);
void set_seed_listener(SeedListener listener);

// NOT ORIGINAL - both streams as seed_random(seed) would leave them, without touching the game's: streams of one's own
// (the music's - audio/music_player.cpp).
RandomStreams seeded_streams(uint32_t seed);

// NOT ORIGINAL - streams of one's own swapped in for the game's over a scope (`own` drawn from, and left as the scope
// left it), the game's put back after: draws that aren't the game's (engine/script/declared_calls.cpp - a QB
// script's declaration read from its code) never move the game's sequence, nor reach the draw listener.
class OwnStreams {
public:
    explicit OwnStreams(RandomStreams& own);
    ~OwnStreams();
    OwnStreams(const OwnStreams&) = delete;
    OwnStreams& operator=(const OwnStreams&) = delete;
    OwnStreams(OwnStreams&&) = delete;
    OwnStreams& operator=(OwnStreams&&) = delete;

private:
    RandomStreams* own_;
    RandomStreams game_;
    DrawListener listener_;
    StreamRouter router_;
    StreamRouter keyed_;
};

} // namespace maths
