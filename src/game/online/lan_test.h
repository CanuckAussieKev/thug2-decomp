#pragma once

#include <string>

#include "game/online/lan_text.h"

namespace ext {
class Extension;
}

// NOT ORIGINAL - host or join a LAN network game without the menus (ours, for testing network fixes between two local
// instances; not the game's and not PartyMod's).
//
//   thug2-decomp.exe -host-lan [<level> [<mode>]]     host a LAN game (also --host-lan)
//   thug2-decomp.exe -join-lan <address[:port]>       join the LAN game at that address (default port 5153)
//   thug2-decomp.ini [network] host_lan=1 | <level> [<mode>]      join_lan=<address[:port]>   (the command line wins)
//
// Once the main menu is up, what the menus do runs: the network mode set to LAN, the game's network preferences taken
// up, the game mode set to net, then - host: the level and the game mode written into the network preferences and
// chosen_host_game (the host options' Ready - the server started, the local player joined, the level loaded);
// join: net_chosen_join_server with the address (what choosing a server in the LAN list runs). The same, once, by
// the automation channel's host_lan / join_lan commands (devtools/automation.h), which add lan_chat <text> and
// lan_level <level> [edited | <copy key>] and the condition `waitfor lan`.
//
// -lan-loopback (or [network] lan_loopback=1) makes every socket bind 127.0.0.1 only: two copies on one PC reach each other,
// nothing else can reach them, and Windows has no firewall question to ask. The test script passes it by default. It
// also skips the start-up GameSpy availability check (round LANFIX: the game looks up <game>.available.<domain> and
// sends it a datagram at every start - and once it answers, the CD-key SDK opens a socket of its own on every
// address), so a loopback test sends nothing off this PC.
//
// LAN only, never the internet: the network mode is LAN (not internet), the GameSpy reporting is switched off before
// anything starts, and an address must be a loopback, private (10.x, 172.16-31.x, 192.168.x) or link-local one - the
// default is 127.0.0.1, which keeps everything on this machine. Anything else is refused and logged. The chat and
// level-change commands refuse in any game but a LAN one.
namespace online::lan_test {

// Host a LAN game now (the main menu up): `level` (with or without Load_; "" - the network preferences' own) and `mode`
// ("" - likewise). False, and why, if it can't be done (no menu, an unknown level or mode, already in a game).
bool host_game(const std::string& level, const std::string& mode, std::string* why);
// Join the LAN game at `address` now (the main menu up).
bool join_game(const std::string& address, std::string* why);
// A chat line from the local player to the others (a LAN game only).
bool chat(const std::string& text, std::string* why);
// The host asks for the level (a LAN game only): the level change the host options' level item makes. (round EDMAKE4)
// `copy`: "" - the level as shipped; "edited" - its level editor copy, the level's first; a key in hex - that copy:
// chosen as the level select's EDITED LEVELS entry chooses it (level_select_change_level edited_layout=<key>, whose
// LevelEditor_PickLevel makes it the LAN session's level).
bool change_level(const std::string& level, const std::string& copy, std::string* why);

// Whether -lan-loopback / [network] lan_loopback=1 was asked for (read from the command line and the ini; usable
// before anything else has started - WinMain asks it before the availability check).
bool loopback_requested();

// A LAN network game is on and its level is up (the lobby's or a level's, the skater there).
bool game_up();
// The players in the LAN game (the local ones too; 0 when none is on).
int player_count();
// A network game is on and it is a LAN one (not internet).
bool in_lan_game();

// The chat line a game received, for the log of a LAN test (chat.cpp calls it).
void note_chat_line(const char* line);

// The extension that starts -host-lan / -join-lan once the main menu is up (app/extensions.cpp).
ext::Extension& extension();

} // namespace online::lan_test
