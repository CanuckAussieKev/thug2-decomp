#pragma once

// NOT ORIGINAL - the twin session's shared memory (round T1TWIN): our game (the host: devtools/twin.h) and the original
// THUG1 (tools/physrec/recorder's DLL inside it) play the same pad, frame for frame, and write traces in one format
// (tools/physrec/README.md "Twin sessions"). This header is the whole contract between the two processes - plain words,
// no pointers: the same layout in our 64-bit game and in the 32-bit DLL.
//
// The frames: a side's "sim frame" is a main-loop pass whose previous pass updated its local skater (the object id 0,
// not paused) in a level that isn't the front end's. Sim frames come in epochs: an epoch starts after a level load, a
// pause or anything else that stops the skater's updates for kGapPasses passes, and both sides start it together - a
// barrier (each sets `want`, the second to arrive moves `epoch_seq` on; a side that waits longer than its timeout goes
// on alone, and the two meet again at the next gap they share). In an epoch the host publishes frame k's pad (the
// port 0 control bytes as its devices left them) tagged (epoch, k) before running frame k, THUG1 takes exactly that pad
// for its frame k, and the host doesn't run frame k until THUG1 has taken frame k - 1: the games are at most a frame
// apart and every sim frame gets the same pad on both. (Round T1TWIN3) The start is a hard gate: from the pass before a
// skater's update (it exists, isn't paused) neither game runs that update until both are at the barrier - the skater's
// own tick is refused until its side has been let through (GameEntity's skater gate / THUG1's object update hook), so
// frame 0 is the spawn with no velocity on both sides; no timeout while the other is alive. The pad of frame k is the
// merge (merge_pads) of the host's devices and THUG1's own (published each pass while its window has the focus), decided
// once, by the host, so both games get the same bytes. Neither gives up waiting while the other is alive and in the
// epoch's level (round T1TWIN2: a 3 s timeout had let THUG1 run hundreds of frames alone); when the host closes
// (Side::ended) THUG1 closes too. Outside sim frames (menus, pauses) THUG1 gets the host's latest
// pad as it is (real time), unless its own window has the focus.

#include <array>
#include <cstdint>
#include <initializer_list>

namespace devtools::twin {

constexpr uint32_t kMagic = 0x4E495754; // "TWIN"
// (3: Side::input / input_seq - THUG1's own pad, merged into the frames' pads - and Side::gate, round T1TWIN3; 4:
// Side::vblanks / vblanks_seq, round T1TURNMS; 5: Side::global_flags / global_flags_seq, round TWIN6; 6: Side::stats /
// stats_count / stats_seq, round TWINTH5; 7: Side::progress..., round TWINTH22)
#define TWIN_CHANNEL_VERSION 7
constexpr uint32_t kVersion = TWIN_CHANNEL_VERSION; // (2: Side::skater, the shots - round T1TWIN2)
// Stamped into both programs' files (the host's exe, the recorder's DLL) so tools/game/twin.ts can compare them before
// it starts either: the text THUG-TWIN-CHANNEL-VERSION=<n>; (each program logs it, which keeps it linked in).
#define TWIN_STAMP_STR2(x) #x
#define TWIN_STAMP_STR(x) TWIN_STAMP_STR2(x)
inline constexpr const char* kVersionStamp = "THUG-TWIN-CHANNEL-VERSION=" TWIN_STAMP_STR(TWIN_CHANNEL_VERSION) ";";
constexpr uint32_t kRingFrames = 1U << 15; // ~9 minutes of frames at 60 a second
constexpr uint32_t kPadBytes = 24;         // the port's control bytes 0..20 (sio's PS2 format), then kShotByte
// Pad::data[kShotByte]: not 0 - both games take a picture of this frame (the reason, kShot*). The host sets it before
// it publishes the frame; THUG1 reads it with the pad. The picture: what the frame drew (ours: the frame's own
// present; THUG1: its window at the pass's end, after its present) - <shots folder>\e<epoch>_f<frame>_<reason>_<game>.png.
constexpr size_t kShotByte = 21;
constexpr uint8_t kShotNone = 0;
constexpr uint8_t kShotTimer = 1;   // every [twin] shot_seconds of sim frames
constexpr uint8_t kShotApart = 2;   // the skaters further apart than shot_distance (then each doubling of it)
constexpr uint8_t kShotFirst = 3;   // the epoch's first frame
inline const char* shot_reason(uint8_t reason)
{
    return reason == kShotTimer ? "timer" : reason == kShotApart ? "apart" : reason == kShotFirst ? "start" : "shot";
}
constexpr int kGapPasses = 2;              // passes without a skater update that end an epoch
// (version 5) THUG1's global flags as words (its career's bit array, [[0x0076A788] + 0x20] + 0x584 - GetGlobalFlag
// 0x00534DB0 -> 0x00519C50: bit n of word n / 32): 16 words, past global_flags.qb's highest number (461)
constexpr size_t kGlobalFlagWords = 16;
// (version 6) the most stats a side publishes (THPS3 / THPS4 have ten, the physics replayer reads up to 16)
constexpr size_t kStatSlots = 16;
// (version 7) a career's progress (Side::progress): the most goal ids / career words a side publishes
constexpr size_t kProgressSlots = 512;
constexpr uint32_t kProgressNone = 0;
constexpr uint32_t kProgressGoals = 1; // a goal manager's: goal points, the total earned, the ids of the goals won (THPS4)
constexpr uint32_t kProgressWords = 2; // a career's bit words: GoalFlags 32, LevelFlags 32, GlobalFlags 8, the first
                                       // skater's GlobalFlags 8 (THPS3 - the recorder's header `career`, round PHYS21)
constexpr size_t kProgressGoalWords = 32, kProgressLevelWords = 32, kProgressGlobalWords = 8;
constexpr int kHost = 0;                   // side[0]: our game
constexpr int kOriginal = 1;               // side[1]: the original THUG1

// One frame's pad: the control bytes as the game reads them (bytes 2 / 3 the buttons in the PS2 wire order, a bit clear
// while down; 4 / 5 the right stick, 6 / 7 the left; 8..19 the pressures; 20 the extra buttons byte), tagged with the
// epoch and the frame it is for (written after the bytes: a reader takes the bytes once the tag matches).
struct Pad {
    std::array<uint8_t, kPadBytes> data;
    uint32_t epoch;
    uint32_t frame;
};

struct Side {
    uint32_t pid;         // its process (0: none yet)
    uint32_t heartbeat;   // GetTickCount when it last ran a pass or waited
    uint32_t passes;      // main-loop passes so far
    uint32_t epoch;       // the epoch it is in (0: none yet)
    uint32_t sim_frames;  // the epoch's frames it has run (the host: published; THUG1: taken)
    uint32_t in_sim;      // 1 while its passes are sim frames
    uint32_t want;        // 1 while it waits at the barrier
    uint32_t want_seq;    // the epoch_seq it saw when it began waiting
    uint32_t level;       // its level's checksum (the load script's)
    uint32_t waits;       // frames it waited for the other (counted)
    uint32_t unsynced;    // frames it ran without the other's pad / pace (counted)
    // (version 2) its skater at the start of its last sim frame (the frame `skater_frame`): the position's x / y / z as
    // float bits - the host compares them with its own for the live shots (kShotApart)
    uint32_t skater_frame;
    std::array<uint32_t, 3> skater;
    uint32_t ended;       // 1: it is closing (the other then stops its sim frames too: THUG1 closes with the host)
    // (version 3) this side's own devices' pad as the last pass read it (the control bytes, the port's format - bytes 2 / 3
    // a bit clear while down), `input_active` 1 while its devices are in use (THUG1: its window has the focus), input_seq
    // moved on with each read: the host merges it into the next frame's pad (merge_pads)
    uint32_t input_active;
    uint32_t input_seq;
    std::array<uint8_t, kPadBytes> input;
    uint32_t gate;        // 1 while it holds its skater at the start gate (loaded, waiting for the other)
    // (version 4, round T1TURNMS) its vblank count (the ms clock's: count x 1000 / 60, truncated - a ms dropped
    // every third count) as the pass that meets the barrier has it, written before `want`, low / high words;
    // `vblanks_seq` the epoch_seq it waited with. THUG1 writes it; the host puts its own count there at the epoch's
    // frame 0 (twin.cpp align_clock), so a button held n frames reads the same ms in both games (THUG1's first turning
    // frame read 16 ms, ours 17: the counts' phases differed).
    uint32_t vblanks_lo;
    uint32_t vblanks_hi;
    uint32_t vblanks_seq;
    // (version 5, round TWIN6) its profile's global flags (kGlobalFlagWords) as the pass that meets the barrier has
    // them, written before `want`; `global_flags_seq` the epoch_seq it waited with. THUG1 writes them; the host puts
    // them into the ported career's flags at the epoch's frame 0 (twin.cpp copy_flags) - THUG1's profile state
    // (TAP_BUTTONS_EXPLAINED: its bail tip) the same in both games.
    std::array<uint32_t, kGlobalFlagWords> global_flags;
    uint32_t global_flags_seq;
    // (version 6, round TWINTH5) its skater's stats (`stats_count` of them, the stat values the original's physics
    // reads - its save's skater, upgraded or not) as the pass that meets the barrier has them, written before `want`;
    // `stats_seq` the epoch_seq it waited with. THPS3 / THPS4 write them; the host puts them on its skater at the
    // epoch's frame 0 (twin.cpp copy_stats), as the physics replayer puts a recording's (THPS4's hawk: ollie 3, the
    // career's start stats 5 - its jumps 10 lower).
    uint32_t stats_count;
    std::array<uint32_t, kStatSlots> stats; // (float bits)
    uint32_t stats_seq;
    // (version 7, round TWINTH22) its career's progress as the pass that meets the barrier has it - what decides which
    // goal peds, goal objects and pick-ups its level makes: `progress_kind` (kProgressGoals / kProgressWords; none:
    // kProgressNone), `goal_points` / `total_goal_points` (kProgressGoals), `progress_count` words of `progress` (the
    // goals won's ids, or the career's words in kProgressWords' order); `progress_seq` the epoch_seq it waited with + 1
    // (0: none yet), written last. THPS3 / THPS4 write it; with --career the host waits for it at the first barrier the
    // original meets in its level, before ours' level starts, and makes it its career's (twin.cpp - the physics
    // replayer's ported_career::put_replay_progress).
    uint32_t progress_kind;
    int32_t goal_points;
    int32_t total_goal_points;
    uint32_t progress_count;
    std::array<uint32_t, kProgressSlots> progress;
    uint32_t progress_seq;
};

// The frame's pad from two sides' devices (both in the port's format: bytes 2 / 3 the buttons, a bit clear while down;
// 4 / 5 the right stick, 6 / 7 the left, 0x80 the centre; 8..19 the pressures; 20 the extra buttons, a bit set while
// down): buttons pressed on either, each stick from the side that holds it further off the centre (its two axes
// together), pressures the larger, the header (0 / 1) the first's. Pure: decided once a frame, by the host.
inline std::array<uint8_t, kPadBytes> merge_pads(const std::array<uint8_t, kPadBytes>& first,
                                                 const std::array<uint8_t, kPadBytes>& second)
{
    std::array<uint8_t, kPadBytes> out = first;
    out[2] = static_cast<uint8_t>(first[2] & second[2]);
    out[3] = static_cast<uint8_t>(first[3] & second[3]);
    const auto deflection = [](uint8_t x, uint8_t y) {
        const int dx = static_cast<int>(x) - 0x80;
        const int dy = static_cast<int>(y) - 0x80;
        return (dx * dx) + (dy * dy);
    };
    for (size_t stick = 4; stick <= 6; stick += 2) {
        if (deflection(second[stick], second[stick + 1]) > deflection(first[stick], first[stick + 1])) {
            out[stick] = second[stick];
            out[stick + 1] = second[stick + 1];
        }
    }
    for (size_t i = 8; i <= 19; ++i) {
        out[i] = first[i] > second[i] ? first[i] : second[i];
    }
    out[20] = static_cast<uint8_t>(first[20] | second[20]);
    return out;
}

struct Shared {
    uint32_t magic;
    uint32_t version;
    uint32_t seed;     // the session's random seed
    uint32_t rng_mode; // kRngOff / kRngEpoch / kRngFrame / kRngKeyed (below)
    uint32_t epoch_seq;
    uint32_t latest_seq;
    std::array<Side, 2> side;
    Pad latest; // the host's pad of its last pass (menus, pauses: real time)
    std::array<Pad, kRingFrames> ring;
};

// The script commands traced as C lines by default (twin_calls= / [twin] calls= name others: `Name*` a prefix) - the
// goal flow and what shows on screen.
constexpr const char* kDefaultCalls =
    "GoalManager_*,Goal_*,CreateScreenElement,SetScreenElementProps,DestroyScreenElement,RunScriptOnScreenElement,"
    "SpawnScript,KillSpawnedScript,StartGap,EndGap,FirstTimeOnThisRail,Create,Kill,Shatter,PlaySkaterCamAnim,PlayStream,"
    "LaunchPanelMessage";

// The mapping's name: Local\thug-twin-<session> (both sides take the session name from their settings; "default").
constexpr const char* kNamePrefix = "Local\\thug-twin-";

// The random seeding (rng_mode): 0 off; 1 both streams seeded at each epoch's start; 2 seeded at each sim frame's pad
// read; 3 (the default) keyed - every draw in a sim frame comes from a stream of its consumer's own: the script running
// (its name - a called script's while it runs) and the object it runs on (its id; kNoObject for none), or, drawn outside
// any script, the object updating (script 0) - each seeded at its first draw of the epoch from (seed, epoch, script,
// object): a consumer's n-th draw of an epoch gets the same number in both games, on whatever frame it comes. A draw
// one game makes and the other doesn't then moves only its own consumer's numbers: the peds' choices stay the same
// whatever the particles, sounds or engine code around them draw, and a ped that decides a few frames later than its
// twin still decides the same. Outside sim frames (menus,
// pauses, loads) the games' own streams, as they are.
constexpr uint32_t kRngOff = 0;
constexpr uint32_t kRngEpoch = 1;
constexpr uint32_t kRngFrame = 2;
constexpr uint32_t kRngKeyed = 3;
constexpr uint32_t kNoObject = 0xFFFFFFFFU;

inline uint32_t mix_words(uint32_t seed, std::initializer_list<uint32_t> words)
{
    uint32_t h = seed ^ 0x9E3779B9U;
    for (const uint32_t word : words) {
        h ^= word + 0x7F4A7C15U + (h << 6U) + (h >> 2U);
        h *= 0x85EBCA6BU;
        h ^= h >> 13U;
    }
    return h;
}
// The value word of both streams (the add / mul words are the games' seed values) - `epoch` the shared epoch number
// (Shared::epoch_seq: the same in both games for an epoch they started together).
inline uint32_t frame_seed(uint32_t seed, uint32_t epoch, uint32_t frame) { return mix_words(seed, {epoch, frame}); }
inline uint32_t key_seed(uint32_t seed, uint32_t epoch, uint32_t script, uint32_t object)
{
    return mix_words(seed, {epoch, 0xC0D5U, script, object});
}

// The games' seed words (both: THUG1's 0x00403400, ours maths::seed_random).
constexpr uint32_t kSeedMul = 0x12B9B0A1;
constexpr uint32_t kSeedAdd = 0x0AA2FB3F;

} // namespace devtools::twin
