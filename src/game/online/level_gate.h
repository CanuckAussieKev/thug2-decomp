#pragma once

#include <cstdint>
#include <string>

#include "wire/level_gate.h"

// NOT ORIGINAL - the online level gate in the game: a host of ours plays a level online only when every player in its
// session can play it (register: thug2-thugpro-compat/thugpro/README.md, TP-R14; the data and the decision itself:
// wire/level_gate.h). One decision - wire's can_play, through `joiner_verdict` / `session_refusal` - read by every path
// that puts a level in front of the session:
//   - the join (the host's join request handler, 80): a player who can't play the session's level is refused - ours
//     with our own reasons (kRefusedLevelMissing / kRefusedLevelDifferent, shown in words by our client), a THUG2 or
//     THUGPRO player with THUG2's "wrong version" (their game hasn't the level). A player joining while such a level
//     is up is refused rather than the level changed for it: the others are playing that level, and a level change
//     pulls all of them out of their game for one player;
//   - the network level select (gamemenu_levelselect.qb's NetLevelGate - the content pipeline's level_select.ts -, and
//     the new front end's over it): a level not everyone can play is listed locked, with why;
//   - the changes of level: ChangeLevel as host, and a first-come-first-served host's change-level request, refused
//     for such a level (ChangeLevel keeps the session's level).
// What each player has (wire/level_gate.h): ours announce it (message 200, sent only to a host of ours: one whose join
// proceed carries our tail); THUGPRO's are known by THUGPRO's connection trailer (TP-R12); anyone else is THUG2's. Our
// client in a THUGPRO or THUG2 host's session sends nothing new (TP-R8 still guards what it receives).
namespace net {
struct InboundMsgCtx;
class Guest;
} // namespace net
namespace script {
class Struct;
class Context;
} // namespace script

namespace online::level_gate {

// Our refusal reasons (after THUGPRO's 31-37, TP-R13), sent only to our own clients.
constexpr int8_t kRefusedLevelMissing = 40;
constexpr int8_t kRefusedLevelDifferent = 41;

// The overlay's level table (thug2-decomp-data\net_levels.txt), read once; empty without one (nothing gated).
const LevelTable& own_table();
void set_table_override(const LevelTable* table); // (tests; null: the overlay's again)

// --- the host ---
// A new hosting session: every player's record dropped.
void reset_session();
// A connection request (3) accepted onto connection `handle`: the player is THUGPRO's when THUGPRO's trailer says so
// (not our release type), else THUG2's - until it announces itself.
void note_connection(int handle, const void* request, uint32_t size);
// Message 200 (the server's lobby handlers).
int on_announcement_msg(net::InboundMsgCtx* context);
// What the player on connection `handle` has (THUG2's when nothing is known).
const PeerLevels& peer_levels(int handle);

// Whether the player on `handle` can play `level` - kPlayable, else why. `reason`: the refusal reason to send it.
Verdict joiner_verdict(int handle, uint32_t level, int8_t* reason);
// Whether every remote player in the session we host (joining or in) can play `level`: empty when they can (or we
// aren't hosting a network game), else the words why (the first player who can't).
std::string session_refusal(uint32_t level);

// --- our client ---
// A join proceed (`body`, `size`) from a host of ours: our levels announced to it (ordered, before the join request).
void announce_if_ours(net::Guest* client, const uint8_t* body, uint32_t size, bool off_machine);

// THUG2's refused-reason text for our reasons (made when first needed; 0 for any other reason).
uint32_t refused_reason_text(int reason);

// NetLevelGate level=<load script>: false (and net_gate_reason="<why>" in the caller's parameters) when the session
// we host can't play the level; true otherwise.
bool cfunc_net_level_gate(script::Struct* params, script::Context context);
void register_script_functions();

} // namespace online::level_gate
