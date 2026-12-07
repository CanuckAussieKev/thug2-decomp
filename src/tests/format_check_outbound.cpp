// NOT ORIGINAL - thug2_format_check's outbound network check cases. See format_check_outbound.h.

#include "tests/format_check_outbound.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/core/format.h"
#include "wire/gamenet_messages.h"
#include "wire/message_ids.h"
#include "wire/outbound_rules.h"
#include "wire/received_text.h"

namespace format_check_outbound {

namespace {

using online::MessageId;
using online::outbound::Domain;
using online::outbound::Outcome;
using online::outbound::Peer;
using online::outbound::Verdict;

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

// Made-up values: the check only asks the receiver whether it has them.
constexpr uint32_t kTheirs = 0x11111111; // every game has it
constexpr uint32_t kOursOnly = 0x22222222;
constexpr uint32_t kThugproOnly = 0x33333333;
constexpr uint32_t kNetCtf = 0x6C5FF266;
constexpr uint32_t kOurMode = 0x44444444;

constexpr std::array kPeers = {Peer::kThug2, Peer::kThugpro, Peer::kOurs, Peer::kUnknown};

// A receiving game with a set of values (game modes: THUG2's list, as the game's receiver answers).
class FakeReceiver final : public online::outbound::Receiver {
public:
    explicit FakeReceiver(Peer peer) : peer_(peer) {}
    [[nodiscard]] Peer peer() const override { return peer_; }
    [[nodiscard]] bool has(Domain domain, uint32_t value) const override
    {
        if (domain == Domain::kGameMode) {
            return online::outbound::thug2_game_mode(value);
        }
        if (domain == Domain::kAnimation && value == online::outbound::kDefaultAnimation) {
            return true; // (every game's skater has `default` - the replacement)
        }
        return value == kTheirs || (peer_ == Peer::kThugpro && value == kThugproOnly);
    }

private:
    Peer peer_;
};

std::vector<uint8_t> body_with(size_t size, uint32_t offset, uint32_t value)
{
    std::vector<uint8_t> body(size, 0);
    std::memcpy(body.data() + offset, &value, sizeof(value));
    return body;
}
uint32_t value_at(std::span<const uint8_t> body, uint32_t offset)
{
    uint32_t value = 0;
    std::memcpy(&value, body.data() + offset, sizeof(value));
    return value;
}

std::string name_of(MessageId id, Peer peer)
{
    return text::format("message 0x%02X to %s", static_cast<unsigned>(id), online::outbound::peer_name(peer));
}

// The table itself: each field inside the size its receiver reads.
void check_table()
{
    std::set<uint8_t> ids;
    for (const auto& rule : online::outbound::message_rules()) {
        check(ids.insert(static_cast<uint8_t>(rule.id)).second, name_of(rule.id, Peer::kThug2) + ": one rule");
        check(rule.field_count >= 1 && rule.field_count <= online::outbound::kMaxFields,
              name_of(rule.id, Peer::kThug2) + ": fields");
        for (size_t i = 0; i < rule.field_count; ++i) {
            check(rule.fields.at(i).offset + sizeof(uint32_t) <= rule.min_size,
                  name_of(rule.id, Peer::kThug2) + ": field inside the message");
        }
        check(online::outbound::receiver_knows(Peer::kThug2, rule.id), name_of(rule.id, Peer::kThug2) + ": THUG2's id");
    }
    check(online::outbound::thug2_game_mode(online::outbound::kNetLobby) &&
              online::outbound::thug2_game_mode(kNetCtf) && !online::outbound::thug2_game_mode(kOurMode),
          "THUG2's game modes");
}

// Each rule: a value the receiver has goes as it is; one it hasn't is replaced or the message isn't sent; ours get all.
void check_rules()
{
    for (const auto& rule : online::outbound::message_rules()) {
        for (size_t i = 0; i < rule.field_count; ++i) {
            const auto& field = rule.fields.at(i);
            const uint32_t foreign = field.domain == Domain::kGameMode ? kOurMode : kOursOnly;
            for (const Peer peer : kPeers) {
                const FakeReceiver to(peer);
                const std::string what = name_of(rule.id, peer) + " field " + std::to_string(i);
                // (the other field a value every game has)
                std::vector<uint8_t> body(rule.min_size, 0);
                for (size_t j = 0; j < rule.field_count; ++j) {
                    const auto& other = rule.fields.at(j);
                    const uint32_t fill = other.domain == Domain::kGameMode ? kNetCtf : kTheirs;
                    std::memcpy(body.data() + other.offset, &fill, sizeof(fill));
                }
                std::vector<uint8_t> fine = body;
                check(online::outbound::check_message(rule.id, fine, to).outcome == Outcome::kSend && fine == body,
                      what + ": a value it has");
                std::memcpy(body.data() + field.offset, &foreign, sizeof(foreign));
                std::vector<uint8_t> sent = body;
                const Verdict verdict = online::outbound::check_message(rule.id, sent, to);
                if (peer == Peer::kOurs) {
                    check(verdict.outcome == Outcome::kSend && sent == body, what + ": ours get it as it is");
                } else if (field.action == online::outbound::Action::kWithhold) {
                    check(verdict.outcome == Outcome::kWithheld && verdict.value == foreign, what + ": not sent");
                } else {
                    check(verdict.outcome == Outcome::kChanged && value_at(sent, field.offset) == field.replacement,
                          what + ": replaced");
                }
            }
            // A THUGPRO value: THUGPRO's players have it, THUG2's don't.
            if (field.domain != Domain::kGameMode) {
                std::vector<uint8_t> tp(rule.min_size, 0);
                for (size_t j = 0; j < rule.field_count; ++j) {
                    const auto& other = rule.fields.at(j);
                    const uint32_t fill = other.domain == Domain::kGameMode ? kNetCtf : kTheirs;
                    std::memcpy(tp.data() + other.offset, &fill, sizeof(fill));
                }
                std::memcpy(tp.data() + field.offset, &kThugproOnly, sizeof(kThugproOnly));
                std::vector<uint8_t> to_tp = tp;
                std::vector<uint8_t> to_thug2 = tp;
                check(online::outbound::check_message(rule.id, to_tp, FakeReceiver(Peer::kThugpro)).outcome ==
                          Outcome::kSend,
                      name_of(rule.id, Peer::kThugpro) + ": THUGPRO's own value");
                check(online::outbound::check_message(rule.id, to_thug2, FakeReceiver(Peer::kThug2)).outcome !=
                          Outcome::kSend,
                      name_of(rule.id, Peer::kThug2) + ": THUGPRO's value isn't THUG2's");
            }
        }
        // Too short for its fields: not sent (to a THUG2 or THUGPRO game).
        std::vector<uint8_t> shorter(rule.min_size - 1U, 0);
        check(online::outbound::check_message(rule.id, shorter, FakeReceiver(Peer::kThug2)).outcome ==
                  Outcome::kWithheld,
              name_of(rule.id, Peer::kThug2) + ": too short");
    }
    // The session brief: a level ours only isn't sent even with THUG2's mode; a mode ours only becomes free skate.
    std::vector<uint8_t> brief = body_with(online::kSessionBriefSize, online::kSessionBriefLevelAt, kTheirs);
    std::memcpy(brief.data() + online::kSessionBriefGameTypeAt, &kOurMode, sizeof(kOurMode));
    check(online::outbound::check_message(MessageId::kSessionBrief, brief, FakeReceiver(Peer::kThug2)).outcome ==
                  Outcome::kChanged &&
              value_at(brief, online::kSessionBriefGameTypeAt) == online::outbound::kNetLobby,
          "session brief: our mode -> netlobby");
}

// The ids each game knows.
void check_ids()
{
    const auto knows = [](Peer peer, unsigned id) {
        return online::outbound::receiver_knows(peer, static_cast<MessageId>(id));
    };
    check(knows(Peer::kThug2, 0x9A) && !knows(Peer::kThug2, 0x9B) && !knows(Peer::kThug2, 155), "THUG2's ids");
    check(knows(Peer::kThugpro, 155) && knows(Peer::kThugpro, 159) && !knows(Peer::kThugpro, 160), "THUGPRO's ids");
    check(knows(Peer::kOurs, 200) && !knows(Peer::kThug2, 200) && !knows(Peer::kThugpro, 200) &&
              !knows(Peer::kUnknown, 200),
          "our announcement (200) to ours only");
    check(!knows(Peer::kOurs, 255), "255 to no one (the dispatcher's lists: 0-254)");
    check(!knows(Peer::kUnknown, 155) && knows(Peer::kUnknown, 0x9A), "a game not known yet: THUG2's ids");
}

// Generated traffic: every id, each kind of receiver, a body of values ours only and THUGPRO's only at every 4-byte
// place - what goes out names nothing the receiver hasn't (checked again, it goes as it is).
void check_traffic()
{
    int messages = 0;
    for (unsigned id = 0; id < 256; ++id) {
        const auto message = static_cast<MessageId>(id);
        const auto* rule = online::outbound::rule_for(message);
        for (const Peer peer : kPeers) {
            const FakeReceiver to(peer);
            for (const uint32_t value : {kOursOnly, kThugproOnly, kOurMode, kTheirs}) {
                const size_t size = rule ? rule->min_size : 16U;
                std::vector<uint8_t> body(size, 0);
                for (size_t at = 0; at + sizeof(value) <= size; at += sizeof(value)) {
                    std::memcpy(body.data() + at, &value, sizeof(value));
                }
                ++messages;
                const Verdict verdict = online::outbound::check_message(message, body, to);
                if (verdict.outcome == Outcome::kWithheld) {
                    continue;
                }
                check(online::outbound::receiver_knows(peer, message), name_of(message, peer) + ": an id it knows");
                if (peer == Peer::kOurs || !rule) {
                    continue;
                }
                for (size_t i = 0; i < rule->field_count; ++i) {
                    const auto& field = rule->fields.at(i);
                    check(to.has(field.domain, value_at(body, field.offset)),
                          name_of(message, peer) + ": every value one it has");
                }
                std::vector<uint8_t> again = body;
                check(online::outbound::check_message(message, again, to).outcome == Outcome::kSend && again == body,
                      name_of(message, peer) + ": checked again, as it is");
            }
        }
    }
    text::print("  %d generated messages\n", messages);
}

void check_compression()
{
    using online::outbound::compression_for;
    using online::outbound::kLzham;
    using online::outbound::kLzss;
    using online::outbound::kNoCompression;
    for (const bool mode : {false, true}) {
        check(compression_for(Peer::kThug2, kLzss, 4000, mode) == kLzss &&
                  compression_for(Peer::kThug2, kLzham, 4000, mode) == kLzss,
              "THUG2: LZSS only");
        check(compression_for(Peer::kThugpro, kLzss, 4000, mode) == kLzham &&
                  compression_for(Peer::kThugpro, kLzham, 4000, mode) == kLzham,
              "THUGPRO: LZHAM only");
        check(compression_for(Peer::kOurs, kLzss, 4000, mode) == kLzss &&
                  compression_for(Peer::kOurs, kLzham, 4000, mode) == kLzham,
              "ours: as asked");
        for (const Peer peer : kPeers) {
            check(compression_for(peer, kNoCompression, 4000, mode) == kNoCompression, "plain stays plain");
        }
        check(compression_for(Peer::kUnknown, kLzham, 300, mode) == kNoCompression,
              "not known yet: plain when it fits");
    }
    check(compression_for(Peer::kUnknown, kLzss, 4000, false) == kLzss &&
              compression_for(Peer::kUnknown, kLzss, 4000, true) == kLzham,
          "not known yet, too big: the mode's");
    check(!online::outbound::chat_layout_thugpro(Peer::kThug2, true) &&
              online::outbound::chat_layout_thugpro(Peer::kThugpro, false) &&
              online::outbound::chat_layout_thugpro(Peer::kOurs, true) &&
              !online::outbound::chat_layout_thugpro(Peer::kOurs, false) &&
              !online::outbound::chat_layout_thugpro(Peer::kUnknown, true),
          "chat layouts");
}

void check_chat()
{
    // THUG2's layout: the object id, the name (16), the text.
    std::vector<uint8_t> thug2(1 + online::kChatNameSize, 0);
    thug2[0] = 3;
    std::memcpy(thug2.data() + 1, "rider", 5);
    const std::string text = "hello";
    thug2.insert(thug2.end(), text.begin(), text.end());
    thug2.push_back(0);
    std::array<uint8_t, online::thugpro::kChatMessageSize> tp{};
    const size_t tp_size = online::outbound::convert_chat(thug2, false, true, 0xCAFEF00D, tp);
    check(tp_size == thug2.size() + 4 && value_at(tp, 0) == 0xCAFEF00D && tp[4] == 3 &&
              std::memcmp(tp.data() + 5, "rider", 5) == 0 &&
              std::memcmp(tp.data() + 4 + 1 + online::kChatNameSize, "hello", 6) == 0,
          "chat: THUG2's -> THUGPRO's");
    std::array<uint8_t, online::thugpro::kChatMessageSize> back{};
    const size_t back_size = online::outbound::convert_chat(std::span(tp).first(tp_size), true, false, 0, back);
    check(back_size == thug2.size() && std::memcmp(back.data(), thug2.data(), thug2.size()) == 0,
          "chat: THUGPRO's -> THUG2's");
    // A name filling its field and a text past 127 characters: ended inside each.
    std::vector<uint8_t> long_chat(1 + online::kChatNameSize, 'n');
    long_chat.insert(long_chat.end(), 300, 't');
    std::array<uint8_t, online::thugpro::kChatMessageSize> cut{};
    const size_t cut_size = online::outbound::convert_chat(long_chat, false, true, 1, cut);
    check(cut_size == online::thugpro::kChatMessageSize && cut[4 + online::kChatNameSize] == 0 &&
              cut[cut_size - 1] == 0 && cut[cut_size - 2] == 't',
          "chat: name and text ended inside the message");
    check(online::outbound::convert_chat(std::span(thug2).first(5), false, true, 1, cut) == 0, "chat: too short");
}

// Round RT-D, finding D-1 (fixed in round FIX-TEXT): a chat a THUG2-layout client sends to our host, with its name
// filling all 16 bytes (no NUL) and a long text, used to be relayed to THUG2-layout receivers as it was - THUG2's
// receiver (0x00532050) sprintfs "\c%d%s\c0 : %s" with the name (running on into the text) and the text into 256 bytes
// on its stack. Now the outbound check makes every chat safe for its receiver (check_chat): the name ends inside its
// field, the text inside THUG2's 130 characters, and the line THUG2 would write fits its 256 bytes. The same for the
// receiver-side text widgets' traps (a trailing "\m", a 100-byte word, 31 line breaks) and THUGPRO's layout.
void check_chat_relayed_safe()
{
    std::vector<uint8_t> hostile(1 + online::kChatNameSize, 'N'); // (object id 'N', a name without its NUL)
    hostile.insert(hostile.end(), 600, 'T');
    hostile.push_back(0);
    const FakeReceiver thug2(Peer::kThug2);
    std::vector<uint8_t> sent = hostile;
    const Verdict verdict = online::outbound::check_message(MessageId::kChat, sent, thug2);
    check(verdict.outcome == Outcome::kChanged && sent != hostile,
          "RT-D D-1: an unterminated, oversized THUG2-layout chat is made safe for a THUG2 player");
    // What THUG2's receiver writes: "\c" + id + 2 (up to 4 characters) + the name + "\c0 : " + the text + NUL.
    const size_t name_run = strnlen(reinterpret_cast<const char*>(sent.data() + 1), online::kChatNameSize);
    const size_t text_run = std::strlen(reinterpret_cast<const char*>(sent.data() + 1 + online::kChatNameSize));
    const size_t written = 2 + 4 + name_run + 6 + text_run + 1;
    check(name_run < online::kChatNameSize && text_run < online::kChatTextSize && written <= 256,
          "RT-D D-1: THUG2's receiver writes inside its 256-byte line");
    // The widgets' traps, in THUGPRO's layout too: a trailing "\m", a long word, many line breaks.
    for (const Peer peer : {Peer::kThug2, Peer::kThugpro, Peer::kOurs}) {
        const size_t head = peer == Peer::kThugpro ? 5 : 1;
        std::vector<uint8_t> chat(head + online::kChatNameSize, 0);
        std::memcpy(chat.data() + head, "Bob\\m", 5);
        std::string text(70, 'W');
        for (int i = 0; i < 20; ++i) {
            text += "\\n";
        }
        text += "end\\m";
        chat.insert(chat.end(), text.begin(), text.end());
        chat.push_back(0);
        const FakeReceiver to(peer);
        online::outbound::check_message(MessageId::kChat, chat, to);
        const char* name = reinterpret_cast<const char*>(chat.data() + head);
        const char* line = reinterpret_cast<const char*>(chat.data() + head + online::kChatNameSize);
        check(std::strcmp(name, "Bob/m") == 0, std::string("chat to ") + online::outbound::peer_name(peer) +
                                                   ": a name ending \\m made inert");
        check(wire::received_text::is_normal(line, wire::received_text::kMessage) &&
                  std::string_view(line).find(std::string(wire::received_text::kMaxWord + 1, 'W')) ==
                      std::string_view::npos &&
                  std::string_view(line).ends_with("/m"),
              std::string("chat to ") + online::outbound::peer_name(peer) + ": the text made safe");
    }
    // A chat a player types passes as it is.
    std::vector<uint8_t> plain(1 + online::kChatNameSize, 0);
    std::memcpy(plain.data() + 1, "rider", 5);
    const std::string words = "nice line \\c3 gg";
    plain.insert(plain.end(), words.begin(), words.end());
    plain.push_back(0);
    std::vector<uint8_t> same = plain;
    check(online::outbound::check_message(MessageId::kChat, same, thug2).outcome == Outcome::kSend && same == plain,
          "chat: a plain chat goes as it is");
}

void check_table_file()
{
    int bad = -1;
    const auto table = online::outbound::ValueTable::parse("# made by the pipeline\r\n"
                                                           "0x0000ABCD name\n"
                                                           "  0xFFFF0001\tpart  \n"
                                                           "\n"
                                                           "0xZZ name\n"
                                                           "0x1234 colour\n"
                                                           "12AB name",
                                                           &bad);
    check(table.ours_name(0xABCD) && table.ours_part(0xFFFF0001) && table.ours_name(0x12AB) && !table.ours_part(0xABCD),
          "net_values.txt: names and parts");
    check(bad == 2 && table.name_count() == 2 && table.part_count() == 1, "net_values.txt: lines it can't read");
    check(online::outbound::ValueTable::parse("").name_count() == 0, "net_values.txt: empty");
}

} // namespace

int run()
{
    text::print("outbound network check (TP-R15)\n");
    check_table();
    check_rules();
    check_ids();
    check_traffic();
    check_compression();
    check_chat();
    check_chat_relayed_safe();
    check_table_file();
    return failures();
}

} // namespace format_check_outbound
