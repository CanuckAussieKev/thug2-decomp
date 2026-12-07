// The LAN test's text parts (game/online/lan_text.h).

#include "game/online/lan_text.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdlib>
#include <string>
#include <vector>

namespace online::lan_test {

namespace {

constexpr int kDefaultLanPort = 5153;  // the LAN lobby's / server's port (gamenet_join.cpp kHostPort)
constexpr int kMaxOctet = 255;
constexpr int kMaxPort = 65535;
constexpr int kQuadCount = 4;
constexpr int kLinkLocalFirst = 169;
constexpr int kLinkLocalSecond = 254;
constexpr int kPrivate172First = 172;
constexpr int kPrivate172Lowest = 16;
constexpr int kPrivate172Highest = 31;
constexpr int kPrivate192First = 192;
constexpr int kPrivate192Second = 168;
constexpr int kLoopbackFirst = 127;
constexpr int kPrivate10First = 10;

std::string lower(std::string text)
{
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

// The host options' game types (the net_game_type_info array's names).
constexpr auto kNetModes = std::to_array<const char*>({"netcombomambo", "nettrickattack", "netscorechallenge", "netgraffiti",
                                                       "netslap", "netctf", "netking", "netelimiskate", "netfirefight",
                                                       "netscavengerhunt", "netgoalattack", "nethorse"});
} // namespace

std::vector<std::string> option_words(const std::string& line, const char* option, std::size_t most, bool* found)
{
    std::vector<std::string> words;
    *found = false;
    const std::string name = option;
    for (const std::string& form : {"--" + name, "-" + name}) {
        for (std::size_t at = line.find(form); at != std::string::npos; at = line.find(form, at + 1)) {
            const std::size_t end = at + form.size();
            if (at > 0 && line[at - 1] != ' ' && line[at - 1] != '\t' && line[at - 1] != '"') {
                continue; // (a word of its own)
            }
            if (end < line.size() && line[end] != ' ' && line[end] != '\t') {
                continue; // (not a longer option)
            }
            *found = true;
            std::size_t next = end;
            while (words.size() < most) {
                next = line.find_first_not_of(" \t", next);
                if (next == std::string::npos || line[next] == '-') {
                    break;
                }
                std::size_t stop = 0;
                if (line[next] == '"') {
                    const std::size_t close = line.find('"', next + 1);
                    words.push_back(line.substr(next + 1, close == std::string::npos ? std::string::npos : close - next - 1));
                    stop = close == std::string::npos ? line.size() : close + 1;
                } else {
                    stop = line.find_first_of(" \t\"", next);
                    words.push_back(line.substr(next, stop == std::string::npos ? std::string::npos : stop - next));
                    if (stop == std::string::npos) {
                        stop = line.size();
                    }
                }
                next = stop;
            }
            return words;
        }
    }
    return words;
}

bool parse_lan_address(const std::string& text, std::string* ip, int* port)
{
    std::string address = text;
    int number = kDefaultLanPort;
    if (const std::size_t colon = address.find(':'); colon != std::string::npos) {
        const std::string port_text = address.substr(colon + 1);
        address.resize(colon);
        if (port_text.empty() || port_text.size() > 5 ||
            !std::ranges::all_of(port_text, [](unsigned char c) { return std::isdigit(c) != 0; })) {
            return false;
        }
        number = std::atoi(port_text.c_str());
        if (number < 1 || number > kMaxPort) {
            return false;
        }
    }
    std::array<int, kQuadCount> quad{};
    std::size_t at = 0;
    for (std::size_t i = 0; i < quad.size(); ++i) {
        const std::size_t end = address.find('.', at);
        const std::string part = address.substr(at, end == std::string::npos ? std::string::npos : end - at);
        if (part.empty() || part.size() > 3 ||
            !std::ranges::all_of(part, [](unsigned char c) { return std::isdigit(c) != 0; })) {
            return false;
        }
        quad[i] = std::atoi(part.c_str());
        if (quad[i] > kMaxOctet || (i + 1 < quad.size()) != (end != std::string::npos)) {
            return false;
        }
        at = end == std::string::npos ? address.size() : end + 1;
    }
    const bool local = quad[0] == kLoopbackFirst || quad[0] == kPrivate10First ||
                       (quad[0] == kPrivate172First && quad[1] >= kPrivate172Lowest && quad[1] <= kPrivate172Highest) ||
                       (quad[0] == kPrivate192First && quad[1] == kPrivate192Second) ||
                       (quad[0] == kLinkLocalFirst && quad[1] == kLinkLocalSecond);
    if (!local) {
        return false;
    }
    if (ip != nullptr) {
        *ip = address;
    }
    if (port != nullptr) {
        *port = number;
    }
    return true;
}

std::string net_mode_name(const std::string& text)
{
    const std::string wanted = lower(text);
    for (const char* mode : kNetModes) {
        if (wanted == mode || "net" + wanted == mode) {
            return mode;
        }
    }
    return {};
}

} // namespace online::lan_test
