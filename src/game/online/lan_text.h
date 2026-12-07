#pragma once

#include <cstddef>
#include <string>
#include <vector>

// NOT ORIGINAL - the pure text parts of the LAN test (game/online/lan_test.h): the command line's words, a LAN address,
// a game mode's name. Nothing of the game in them (src/tests/lan_text_check.cpp tests them).
namespace online::lan_test {

// The words after `-<option>` / `--<option>` in a command line, up to `most` of them, stopping at the next word that
// starts with '-' or at the end (pure; a quoted word keeps what is inside the quotes). Empty if the option is absent;
// `found` says whether it was there at all.
std::vector<std::string> option_words(const std::string& line, const char* option, std::size_t most, bool* found);

// An address a LAN test may use (pure): "a.b.c.d" or "a.b.c.d:port" with a loopback / private / link-local IPv4
// address and a port 1-65535 (0 / absent: `port` = 5153). `ip` gets the address alone.
bool parse_lan_address(const std::string& text, std::string* ip, int* port);

// A game mode as the host options name them ("combomambo", "netctf"...): the net game type's name, "" if unknown.
std::string net_mode_name(const std::string& text);

} // namespace online::lan_test
