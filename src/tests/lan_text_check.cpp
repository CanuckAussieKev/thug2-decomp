// NOT ORIGINAL - thug2_lan_text_check.exe: the LAN test's text parts (game/online/lan_text.h) - the command line's
// words after -host-lan / -join-lan, which addresses a LAN test may use (loopback, private, link-local - never a public
// one), and the game modes' names.
// Exit code: 0 when every check passed, 1 when one failed.

#include <cstdio>
#include <string>
#include <vector>

#include "game/online/lan_text.h"

namespace {

int failures = 0;

void expect(bool condition, const char* what)
{
    if (!condition) {
        std::printf("FAILED: %s\n", what);
        ++failures;
    }
}

using Words = std::vector<std::string>;

Words words_of(const std::string& line, const char* option, std::size_t most, bool* found)
{
    return online::lan_test::option_words(line, option, most, found);
}

bool address_ok(const std::string& text, const char* want_ip, int want_port)
{
    std::string ip;
    int port = 0;
    return online::lan_test::parse_lan_address(text, &ip, &port) && ip == want_ip && port == want_port;
}

bool address_refused(const std::string& text)
{
    std::string ip;
    int port = 0;
    return !online::lan_test::parse_lan_address(text, &ip, &port);
}

} // namespace

int main()
{
    bool found = false;
    expect(words_of("thug2-decomp.exe -host-lan BO netctf -foo", "host-lan", 2, &found) == Words{"BO", "netctf"} && found,
           "-host-lan with a level and a mode");
    expect(words_of("x.exe --host-lan zoo", "host-lan", 2, &found) == Words{"zoo"} && found, "--host-lan with a level");
    expect(words_of("x.exe -host-lan", "host-lan", 2, &found).empty() && found, "-host-lan alone is found");
    expect(words_of("x.exe -host-lan -level BO", "host-lan", 2, &found).empty() && found, "an option ends the words");
    expect(words_of("x.exe -join-lan 127.0.0.1:5153", "join-lan", 1, &found) == Words{"127.0.0.1:5153"} && found,
           "-join-lan with an address");
    expect(words_of("x.exe -host-lan a b c", "host-lan", 2, &found) == Words{"a", "b"}, "at most `most` words");
    words_of("x.exe -host-lan-x BO", "host-lan", 2, &found);
    expect(!found, "a longer option is not -host-lan");
    words_of("C:\\my-host-lan\\x.exe", "host-lan", 2, &found);
    expect(!found, "an option inside a path is not one");
    expect(words_of("x.exe -join-lan \"127.0.0.1\"", "join-lan", 1, &found) == Words{"127.0.0.1"}, "a quoted word");

    expect(address_ok("127.0.0.1", "127.0.0.1", 5153), "loopback, default port");
    expect(address_ok("192.168.1.20:6000", "192.168.1.20", 6000), "192.168 with a port");
    expect(address_ok("10.1.2.3", "10.1.2.3", 5153), "10.x");
    expect(address_ok("172.16.0.5", "172.16.0.5", 5153) && address_ok("172.31.255.1", "172.31.255.1", 5153), "172.16-31");
    expect(address_ok("169.254.3.4", "169.254.3.4", 5153), "link-local");
    expect(address_refused("172.32.0.1") && address_refused("172.15.0.1"), "172 outside 16-31");
    expect(address_refused("8.8.8.8") && address_refused("1.2.3.4:5153") && address_refused("192.169.0.1"), "public addresses");
    expect(address_refused("openspy.net") && address_refused("localhost") && address_refused(""), "names and empty");
    expect(address_refused("127.0.0.1:0") && address_refused("127.0.0.1:70000") && address_refused("127.0.0.1:"),
           "bad ports");
    expect(address_refused("127.0.0") && address_refused("127.0.0.1.5") && address_refused("127.0.0.256") &&
               address_refused("127..0.1") && address_refused("127.0.0.1x"),
           "malformed quads");
    expect(address_refused("255.255.255.255") && address_refused("0.0.0.0"), "broadcast and any");

    expect(online::lan_test::net_mode_name("combomambo") == "netcombomambo", "a mode without net");
    expect(online::lan_test::net_mode_name("NetCTF") == "netctf", "a mode with net, any case");
    expect(online::lan_test::net_mode_name("freeskate").empty() && online::lan_test::net_mode_name("").empty(), "unknown modes");

    std::printf(failures == 0 ? "lan_text_check: ok\n" : "lan_text_check: %d FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
