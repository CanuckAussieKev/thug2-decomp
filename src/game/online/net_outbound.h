#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "wire/outbound_rules.h"

// NOT ORIGINAL - the outbound network check in the game: we never send another player's game a message it can't
// handle (register: thug2-thugpro-compat/thugpro/README.md "Run time", TP-R15; the rules themselves, pure:
// wire/outbound_rules.h). One choke point: AppHost::put_on_outbox (engine/net/net_app.h, set_outbound_check) hands
// every message that names a value, is compressed, or has a layout of its own to `send`, one receiving connection at
// a time, and only what `send` queues goes out. Per connection:
//   - who it is: our own machine's connection, ours; as host, the level gate's record of the player
//     (game/online/level_gate.h: ours once it announced itself, THUGPRO's by its connection trailer, else THUG2's);
//     as a client, the host - ours when its join proceed carries our tail, THUGPRO's in the THUGPRO peer mode on the
//     internet (its lobby), THUG2's outside that mode, not known yet before the proceed (or on a LAN in the mode);
//   - THUGPRO's additions where its game reads them: server info (155) before each start info and the level's name
//     after change level (70) - TP-R3 / TP-R5 - to THUGPRO's players only (server info to ours too in the mode);
//   - chat (76) in the receiver's layout (TP-R2: THUGPRO's with the machine id first, THUG2's without);
//   - every field that names a value checked against what that game has (outbound_rules.h): our levels (the level
//     gate's table), our animations (read from the overlay: assets::anim_is_ours), the overlay's own structures and
//     scripts (its net_values.txt: special items such as THAW's BMX, Anteara Mod's) never reach a THUG2 or THUGPRO
//     player - replaced or not sent;
//   - the skater appearance in player create (34) and the join request (80) to a THUG2 player made of THUG2's parts
//     only (THUGPRO's parts added by TP-R10, the overlay's own) - appearance_guard with that view of the lists;
//   - compression each game expands (TP-R11: LZSS for THUG2's, LZHAM for THUGPRO's, plain to a game not known yet).
// Each change or withheld message is logged once per message, receiver and value.
namespace net {
struct AppHost;
struct Conn;
struct NetMessageInfo;
} // namespace net

namespace online::outbound {

// At start-up (transport_hooks.cpp).
void install();

// AppHost::put_on_outbox's check (net_app.h OutboundCheck).
bool wanted(net::AppHost* app, const net::NetMessageInfo* desc);
void send(net::AppHost* app, net::Conn* conn, const net::NetMessageInfo* desc);

// Who the game at the other end of `conn` (one of `app`'s) is.
Peer peer_of(net::AppHost* app, net::Conn* conn);

// --- our client ---
// A join proceed from the host (gamenet_join.cpp): what the host is.
void note_join_proceed(const uint8_t* body, uint32_t size, bool off_machine);
// A new join (the connection request): not known again.
void forget_host();
Peer host_peer();

// --- relays ---
// While the host passes on a message another player sent (skate_net_relay.cpp handle_relay): that player's
// connection (its chat is in its own game's layout).
class RelayOrigin {
public:
    explicit RelayOrigin(net::Conn* conn);
    ~RelayOrigin();
    RelayOrigin(const RelayOrigin&) = delete;
    RelayOrigin& operator=(const RelayOrigin&) = delete;

private:
    net::Conn* previous_;
};

// --- the pieces (exposed for the tests) ---

// The overlay's net_values.txt, read once (empty without one); tests may set another.
const ValueTable& own_values();
void set_values_override(const ValueTable* table);

// One message for one receiver, as `send` makes it: the bytes it goes with (`out`) - THUGPRO's additions, the chat
// layout, the checked fields and the appearance -, or false when it isn't sent. `origin`: the peer whose message is
// being relayed (ours when it's our own).
struct Prepared {
    std::vector<uint8_t> bytes;
    Verdict verdict;
};
bool prepare(MessageId id, std::span<const uint8_t> body, const Receiver& to, Peer origin, bool hosting, Prepared* out);

// The appearance at `offset` in `bytes` (a player create or a join request) made of parts `to`'s game has; true when
// it changed.
bool fix_appearance(std::vector<uint8_t>& bytes, size_t offset, Peer to);

} // namespace online::outbound
