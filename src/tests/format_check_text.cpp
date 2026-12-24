// NOT ORIGINAL - received-text cases: see format_check_text.h.

#include "tests/format_check_text.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>

#include "base/core/format.h"
#include "base/core/str.h"
#include "wire/gamenet_messages.h"
#include "wire/received_text.h"
#include "formats/byte_stream.h"

namespace format_check_text {

namespace {

namespace rt = wire::received_text;

int& failures()
{
    static int failures{0};
    return failures;
}

void check(bool condition, const std::string& what)
{
    if (!condition) {
        ++failures();
        text::print("  FAIL %s\n", what.c_str());
    }
}

// `in` normalised in a field of its length + 1 (or `field` bytes, with no end inside when `field` == in.size()).
std::string made(const std::string& in, rt::Limits limits, size_t field = 0)
{
    std::string buffer = in;
    buffer.resize(field == 0 ? in.size() + 1 : field, '\0');
    rt::normalise(std::span<char>(buffer), limits);
    return {buffer.c_str()};
}

void expect(const std::string& in, rt::Limits limits, const std::string& out, const char* what)
{
    const std::string got = made(in, limits);
    check(got == out, std::string("received text: ") + what + " - \"" + in + "\" -> \"" + got + "\", wanted \"" + out + "\"");
    check(rt::is_normal(got.c_str(), limits), std::string("received text: ") + what + " - normalising is idempotent");
}

void check_rules()
{
    // What a player types is left as it was.
    for (const char* plain : {"", "rider", "nice line gg", "\\c3Red\\c0 team", "press \\m0 to go", "a\\_b",
                              "50\\\\50", "two\\nlines", "\\s1 \\b2", "caf\xE9"}) {
        expect(plain, rt::kMessage, plain, "plain text kept");
    }
    // RT-A-02: "\m" with nothing after it (and every code cut short, unknown, or a lone backslash) is drawn, not read.
    expect("Bob\\m", rt::kName, "Bob/m", "a trailing \\m");
    expect("Bob\\c", rt::kName, "Bob/c", "a trailing \\c");
    expect("Bob\\", rt::kName, "Bob/", "a trailing backslash");
    expect("\\cX \\mZ \\u12 \\L", rt::kName, "/cX /mZ /u12 /L", "invalid codes");
    expect("\\M1\\C2\\S3\\BV", rt::kName, "\\M1\\C2\\S3\\BV", "capital codes with digits kept");
    // Control bytes become spaces.
    expect(std::string("a\tb\x01" "c\x7F"), rt::kName, "a b c ", "control bytes");
    // RT-A-03: a word of 64 bytes at most.
    const std::string long_word(150, 'W');
    const std::string got = made(long_word, rt::kMessage);
    check(got.size() == 150 && got.find(std::string(rt::kMaxWord + 1, 'W')) == std::string::npos &&
              got.substr(0, rt::kMaxWord) == std::string(rt::kMaxWord, 'W') && got[rt::kMaxWord] == ' ',
          "received text: a long word broken at 64 bytes");
    // RT-A-04: at most 8 lines; one line in a name.
    std::string many;
    for (int i = 0; i < 40; ++i) {
        many += "x\\n";
    }
    const std::string lines = made(many, rt::kMessage);
    size_t breaks = 0;
    for (size_t at = lines.find("\\n"); at != std::string::npos; at = lines.find("\\n", at + 2)) {
        ++breaks;
    }
    check(breaks == rt::kMaxMessageLines - 1 && lines.size() == many.size(), "received text: 8 lines at most");
    expect("a\\nb", rt::kName, "a  b", "a name has one line");
    // The field: ended inside it when it has no end; cut at max_length; never longer than it was.
    check(made("ABCDEFGH", rt::kName, 8) == "ABCDEFG", "received text: a field without its end ended inside it");
    rt::Limits cut = rt::kMessage;
    cut.max_length = 4;
    check(made("abc\\c1", cut) == "abc/", "received text: a code cut by the length is drawn");
    check(made("abcdefgh", cut) == "abcd", "received text: cut at max_length");
    std::array<char, 1> empty{'x'};
    check(rt::normalise(std::span<char>(empty), rt::kName) == 0 && empty[0] == '\0', "received text: a 1-byte field");
}

// Every text a message carries is normalised as it is read (wire/gamenet_messages.cpp).
void check_readers()
{
    std::array<uint8_t, online::kChatSize> bytes{};
    bytes[0] = 1;
    std::memcpy(bytes.data() + 1, "Bob\\mBob\\mBob\\mX", 16); // (16 bytes: no end in the name)
    const std::string text = std::string(120, 'Q') + "\\m";
    std::memcpy(bytes.data() + 1 + online::kChatNameSize, text.data(), text.size());
    util::ByteReader reader(bytes.data(), 1 + online::kChatNameSize + text.size() + 1);
    online::Chat chat;
    check(online::read_chat(reader, &chat) && rt::is_normal(chat.name.data(), rt::kName) &&
              rt::is_normal(chat.text.data(), rt::kMessage) && std::string(chat.text.data()).ends_with("/m"),
          "received text: a chat's name and text normalised as read");
    // The same chat in THUGPRO's layout (its machine id first): the same rule, whatever the sender's game.
    std::array<uint8_t, online::thugpro::kChatMessageSize> tp{};
    tp[4] = 1;
    std::memcpy(tp.data() + 5, "Bob\\m", 5);
    const std::string tp_text = std::string(100, 'Q') + "\\m";
    std::memcpy(tp.data() + 5 + online::kChatNameSize, tp_text.data(), tp_text.size());
    util::ByteReader tp_reader(tp.data(), 5 + online::kChatNameSize + tp_text.size() + 1);
    online::thugpro::ChatMessage tp_chat;
    check(online::thugpro::read_chat_message(tp_reader, &tp_chat) && std::strcmp(tp_chat.name.data(), "Bob/m") == 0 &&
              rt::is_normal(tp_chat.text.data(), rt::kMessage) && std::string(tp_chat.text.data()).ends_with("/m"),
          "received text: a THUGPRO-layout chat normalised as read");
    std::array<uint8_t, 64> arrived{};
    std::memcpy(arrived.data() + 32, "Sk8\\", 4);
    util::ByteReader arrived_reader(arrived.data(), arrived.size());
    online::PlayerArrived player;
    check(online::read_player_arrived(arrived_reader, &player) && std::strcmp(player.name.data(), "Sk8/") == 0,
          "received text: a player's name normalised as read");
}

// (round EDUI) The platform's paths are UTF-8 - a text that isn't is taken as the system's code page
// (platform/utf8_text.h): text::is_utf8 tells them apart.
void check_utf8()
{
    check(text::is_utf8(""), "an empty text is UTF-8");
    check(text::is_utf8("C:\\Games\\THUG2\\Game"), "ASCII is UTF-8");
    check(text::is_utf8("C:\\Users\\J\xC3\xB6rg"), "a two-byte letter");
    check(text::is_utf8("\xE6\x97\xA5\xE6\x9C\xAC"), "three-byte letters");
    check(text::is_utf8("\xF0\x9F\x9B\xB9"), "a four-byte one");
    check(!text::is_utf8("C:\\Users\\J\xF6rg"), "the code page's \xF6 alone isn't");
    check(!text::is_utf8("\xC3"), "cut short");
    check(!text::is_utf8("\xC0\xAF"), "an overlong form");
    check(!text::is_utf8("\xE0\x80\xAF"), "an overlong three-byte form");
    check(!text::is_utf8("\xED\xA0\x80"), "a surrogate");
    check(!text::is_utf8("\xF4\x90\x80\x80"), "past U+10FFFF");
    check(!text::is_utf8("\x80"), "a stray continuation byte");
}

} // namespace

int run()
{
    text::print("received text\n");
    check_rules();
    check_readers();
    check_utf8();
    return failures();
}

} // namespace format_check_text
