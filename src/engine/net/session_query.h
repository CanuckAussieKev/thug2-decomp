#pragma once

#include <cstdint>

#include "wire/message_ids.h"

// NOT ORIGINAL - what the engine asks of the online session (game/online's online::Hub, the network manager) without
// knowing it: whether a network game is on, the session's client apps, and the client app through which this
// machine's player of an object talks to the host. The session installs its answers once at start-up (online::install_session_queries, from
// app/startup.cpp where the original set the objects' copy of the network manager's pointer), before any object is
// made. Each answer is the session's own function, called where the original called it: one indirect call in place
// of the original's direct one, no call added. Not installed: no network game, no player.
namespace net {

class Guest;
struct AppHost;
struct NetMessageInfo;

// A streamed message to the host (Guest::send_bulk_to_host's arguments).
struct BulkToHost {
    wire::MessageId msg_id;
    uint16_t size;
    void* data;
    const char* desc;
    wire::MessageGroup group_id;
    bool queue_all_pieces;
    bool borrow_caller_buffer;
};

struct SessionQueries {
    // online::Hub::in_net_game (0x0044E4F0) on the objects' copy of the network manager's pointer.
    bool (*in_net_game)() = nullptr;
    // The player whose object id is `object_id` (0x0053AEA0): whether it is this machine's (0x00543300); then
    // `*app` is its skater's client app (0x005434B0, 0x00532EA0).
    bool (*own_player_client)(uint32_t object_id, Guest** app) = nullptr;
    // online::Hub::in_net_game on the network manager's pointer as it is now (online::online_hub(), 0x007CCE14 - what
    // the interpreter and the terrain sounds read; the objects read their own copy, above).
    bool (*manager_in_net_game)() = nullptr;
    // The network manager's client app `index` (online::Hub::fetch_patron, 0x00532EA0, on online::online_hub()).
    AppHost* (*client_app)(int index) = nullptr;
};

void install_session_queries(const SessionQueries& queries);

// Whether a network game is on (online::Hub::in_net_game).
bool in_net_game();
// Whether the player of object `object_id` is this machine's and its client app is there (NOT ORIGINAL, round
// QUITNET: not with the guest gone); `*app` its client app when it is.
bool own_player_client(uint32_t object_id, Guest** app);
// Whether a network game is on, asked of the network manager as it is now (not installed: no).
bool manager_in_net_game();
// The network manager's client app `index` (not installed: null).
AppHost* client_app(int index);

// NOT ORIGINAL (round QUITNET) - the one way the game's objects, scripts and modules send a message to the host:
// through `guest`, the client app they looked up. The original called through it whatever it was; a guest is gone
// from leaving the server (LeaveServer, the server's "moved on" / "removed you") until the next JoinServer, and a level
// can still run then (its peds, the skater's sounds, its scripts): with no guest the message is dropped (each id logged
// once) - there is no host to tell.
void send_to_host(Guest* guest, NetMessageInfo* desc);
// Its streamed form (Guest::send_bulk_to_host): the same rule.
void send_bulk_to_host(Guest* guest, const BulkToHost& bulk);
// A guest's clock (AppHost::clock) for the callers that pass it on unread (the board's flip): 0 with no guest.
uint32_t guest_clock(const AppHost* guest);

} // namespace net
