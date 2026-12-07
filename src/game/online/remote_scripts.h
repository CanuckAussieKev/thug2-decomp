#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "engine/script/fwd.h"
#include "wire/play_messages.h"

// NOT ORIGINAL - which scripts another player may start on our machine (round NETSEC). The original runs any script, C
// function or member function a run-script (0x48) or spawn-script (0x49) message names, with the parameters the peer
// built, on the object it names - and its server passes either on to every player. Here each is admitted only when the
// original's (or THUGPRO's) protocol sends it; everything else is dropped and logged, never run and never relayed. What an
// admitted script then runs is gated too (engine/script/net_origin.h).
//
// The rules, all data:
//   0x49 (spawn a script, no parameters): what the game sends it for - a node's TriggerScript when the node is NetEnabled
//        (the trigger component, 0x00434A60; our level editor's triggers the same), and an EndGap's gapscript= when the
//        EndGap is NetEnabled (0x00512770) - so the message's node must be a node of the level loaded now, and its script
//        that node's NetEnabled TriggerScript or a NetEnabled EndGap's gapscript in it (the level's own declaration:
//        declared_calls.h). The game sends no object with it (always "none"); the script must be a script.
//   0x48 (run a script with parameters): THUG2 never sends it (every caller of 0x00475790 passes replicate = 0) - none
//        admitted from THUG2 peers. THUGPRO's release sends it from its host for a few scripts of its own (its scripting
//        cfuncs: its server messages, its autoserver's counters, two game-mode settings - TP-R16 in the THUGPRO compat
//        register): in the THUGPRO peer mode only those, from the host, with no object and only their parameters
//        (names, kinds, string lengths). THUG2 has none of those scripts but create_console_message: the others aren't
//        found and do nothing.
//   As host, a client's 0x48 is never relayed (only a host sends it - THUGPRO's host relays none either), a 0x49 only
//   when admitted.
namespace online::remote_scripts {

// A parameter a 0x48 script takes: its name (0: an unnamed flag), the kinds it may be (QbValueKind bits), and for a
// string its most characters, for an array its most elements. NOT ORIGINAL (round FIX-TEXT, RT-A-09): a number's range
// (`lo` < `hi`; an integer array's elements too) and an unnamed flag's names (`flags`: the ones the script reads).
// A string parameter is a received text: made safe to show as it is admitted (wire/received_text.h).
struct Param {
    uint32_t name;
    uint32_t kinds;
    uint32_t most;
    float lo = 0.0F;
    float hi = 0.0F;
    std::span<const uint32_t> flags{};
};
struct RunRule {
    uint32_t script;
    const char* label;
    std::span<const Param> params;
};
// The 0x48 rules (THUGPRO peer mode only).
std::span<const RunRule> run_rules();

// Whether a received 0x49 may run here (and, as host, be passed on).
bool admit_spawn(const SpawnScript& message);
// Whether a received 0x48, its parameters `params` (decoded from the message), may run here: only in the THUGPRO peer
// mode, from the host (`from_host`).
bool admit_run(const RunScript& message, const script::Struct* params, bool from_host);

// NOT ORIGINAL (round FIX-TEXT, RT-A-08) - how many admitted 0x49s a sender may start: a budget per sender
// (`sender`: its connection, any key), refilled with time (`now_ms`: a millisecond clock). A player's own triggers and
// gaps fire a few a second at most; one that sends more is griefing (each runs a level script on every machine) - the
// rest are dropped, logged once. As host each client has its own budget (kClientSpawns); as client the host relays
// every player's, so the host's budget is the session's (kSessionSpawns).
struct SpawnBudget {
    double per_second;
    double burst;
};
constexpr SpawnBudget kClientSpawns{.per_second = 8.0, .burst = 16.0};
constexpr SpawnBudget kSessionSpawns{.per_second = 64.0, .burst = 128.0};
bool within_spawn_budget(uintptr_t sender, uint32_t now_ms, SpawnBudget budget);
// The same on the game's clock.
bool within_spawn_budget(uintptr_t sender, SpawnBudget budget);
// Every sender's budget forgotten (a new session).
void forget_spawn_budgets();

// The messages refused so far (for checks).
uint32_t refusal_count();

} // namespace online::remote_scripts
