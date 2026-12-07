#pragma once

#include <cstdint>
#include <span>

// NOT ORIGINAL (round TPADD) - which global flags a host may change on our machine. The original's cheat messages (0x7F
// toggle cheat, 0x82 the cheats in force) carry a flag's NAME: the client runs client_toggle_cheat, which sets or clears
// whatever global flag the name resolves to - a host could set any flag of the career (levels unlocked, the career
// started...), and a name this game doesn't define set or cleared flag 0. Here a host may change only:
//   - the cheats: the flags THUG2's CHEAT_ON_1 .. CHEAT_ON_23 are (its cheat menu's names are aliases of them), and
//   - THUGPRO's host flags (register TP-R17): the names its hosts broadcast with BroadcastOmnigon - its level options
//     and pro sets (applied by the THUGPRO peer mode, thugpro_peer.h), its host rules and auto-server state (session
//     flags of the overlay's scripts: career.h kSavedGlobalFlags..) and its tag scoring.
// Everything else is dropped and logged once a name.
namespace online::remote_flags {

enum class Kind : uint8_t {
    kLevelOption, // SERVER_LEVEL_CHANGE_0n_ON: the level's <level>_LEVEL_CHANGE_0n (index 1..8)
    kProSet,      // SERVER_PROSETn_GEO_ON (index 0..6), SERVER_G_COMP_GEO_ON (7)
    kHostRule,    // a rule for the session's skaters (no air shuffle / boost plant / butt slap, old school special...)
    kAutoServer,  // the host's auto-server / auto-level state (its break timer, its games counter)
    kTagScoring,  // FLAG_TOGGLE_GRAFF_MODE: the next score challenge / elimiskate scores tags (graffiti), not points
};

struct HostFlag {
    uint32_t name; // the name's checksum (what travels)
    Kind kind;
    int index;
    const char* label;
};

// THUGPRO's host flags (its thugpro_server.q SERVER_LEVEL_FLAGS / SERVER_FLAGS_GLOBAL_FLAGS, its auto-server's and its
// tag scoring's) - the names only; their numbers are script values (the overlay's).
std::span<const HostFlag> thugpro_flags();
const HostFlag* thugpro_flag(uint32_t name);

// Whether a received 0x7F / 0x82 may change flag `name` here.
bool admit(uint32_t name);

// The flags refused so far (for checks).
uint32_t refusal_count();

} // namespace online::remote_flags
