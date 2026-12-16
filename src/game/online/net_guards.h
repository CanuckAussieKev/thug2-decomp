#pragma once

#include <cstdint>

// NOT ORIGINAL - every received game message checked before its handlers run (the dispatcher calls this first:
// NetLink::Router::dispatch_msg, ours - a message in a packet, a compressed or sequenced one, a stream, all go
// through it). The rules are data, one a message id: wire/inbound_rules.h (sizes, parts, fields), applied here with
// the game's lookups. Another player's game - THUG2's, THUGPRO's (Morten1337's THUG2 mod), or one that sends
// anything at all - must never make ours read or write outside its memory, or crash: a message its handlers can't
// take whole is dropped (logged once a player, message and reason), and the session goes on.
//
// THUGPRO's own values (register: thug2-thugpro-compat/thugpro/README.md "Run time", TP-R8) are rules there too, as
// THUGPRO's DLL handles them in its DispatchMessage hook (the special item and animation checks are its
// "BUGFIX(MORTEN)"s - idea from Morten1337's thugpro_proxy, written here in our own way):
//   - 0x29 a skater's primary animation: one that isn't loaded is played as `default` (THUGPRO's choice).
//   - 0x77 a special item made: dropped when its details structure doesn't exist (THUGPRO checks 0x78 too, whose
//     details THUG2 never filled: not here - the destroy handler doesn't read them).
//   - 0x33 the start info / 0x34 the game info: a game mode not in mode_info (THUGPRO's race, gold) is played as
//     free skate (netlobby) - THUG2's apply_match_style would leave the game mode empty.
//   - 0x33 the start info / 0x46 a change of level: a level whose load script doesn't exist (THUGPRO's own levels)
//     leaves the server as "the server moved on" does (THUG2 would run a load that can't happen).
namespace net {
struct InboundMsgCtx;
}

namespace online::guards {

// -1: dispatch the message as usual (it may have been changed in place); otherwise the dispatch's result, nothing run.
int check_received_message(net::InboundMsgCtx* context);

// What the checks look things up with (the game's; a test can swap them).
struct Lookups {
    bool (*animation_loaded_)(uint32_t animation);     // the skater animation set's (THPS6_human) animation is cached
    bool (*structure_exists_)(uint32_t name);          // a special item's details structure (round FIX-TEXT)
    bool (*game_mode_exists_)(uint32_t mode);          // in mode_info
    bool (*script_exists_)(uint32_t name);             // a global script
    bool (*level_exists_)(uint32_t name);              // a network level (Hub::is_network_level, round FIX-TEXT)
    int (*leave_server_)(net::InboundMsgCtx* context); // the "server moved on" path; its handler result
};
const Lookups& game_lookups();
void set_lookups(const Lookups& lookups);

// The level a 0x33 / 0x46 names may be loaded: from our own server (the link to the server in this process - single
// play, or our own client when we host) any level script, as the original - it's our own ChangeLevel, Load_MainMenu
// on every quit; from another game's server only a network level (round C4QUIT: held to the network levels, every
// quit to the main menu "left the server" - the "moved on" notice, again on its OK -, and a level with peds crashed).
// A level our own server names that isn't a script (a ChangeLevel without its level=) is dropped, never answered by
// leaving the server (round QUITNET: that took the guests away while the level ran on - net::send_to_host).
bool level_allowed(uint32_t name, bool from_own_server);

} // namespace online::guards
