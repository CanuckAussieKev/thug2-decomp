// NOT ORIGINAL - what we may send to another player's game. See outbound_rules.h.

#include "wire/outbound_rules.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <system_error>
#include <vector>

#include "wire/gamenet_messages.h"
#include "wire/play_messages.h"
#include "wire/received_text.h"
#include "wire/skater_messages.h"

namespace online::outbound {

namespace {

constexpr uint8_t kThug2LastId = 0x9A;    // (message_ids.h: THUG2's last, the graffiti parts)
constexpr uint8_t kThugproLastId = 159;   // (THUGPRO's GameMsg.h: MSG_ID_TP_CHANGE_MODS_ALLOWED)
constexpr uint8_t kDispatcherLists = 255; // (the dispatcher's handler lists: ids 0-254, net_lists.h)

// Each field: where it is, what it names, and what happens when the receiver hasn't it. The receivers are THUG2's
// handlers (the reference build's addresses; THUGPRO keeps them, guarding what its column says).
constexpr FieldRule field(uint32_t offset, Domain domain, Action action, uint32_t replacement = 0)
{
    return {.offset = static_cast<uint16_t>(offset), .domain = domain, .action = action, .replacement = replacement};
}
constexpr MessageRule rule(MessageId id, size_t min_size, const char* receiver, FieldRule first)
{
    return {.id = id,
            .min_size = static_cast<uint16_t>(min_size),
            .fields = {first, FieldRule{}},
            .field_count = 1,
            .receiver = receiver};
}
constexpr MessageRule rule(MessageId id, size_t min_size, const char* receiver, FieldRule first, FieldRule second)
{
    return {.id = id,
            .min_size = static_cast<uint16_t>(min_size),
            .fields = {first, second},
            .field_count = 2,
            .receiver = receiver};
}

constexpr std::array kRules = {
    // 0x29 play anim: THUG2 0x0056A450 plays the cache's entry for THPS6_human + the name unchecked; THUGPRO maps a
    // name not loaded to `default` (Dispatcher.cpp) - so do we, for both.
    rule(MessageId::kPlayAnim, kPlayAnimSize, "play anim 0x0056A450",
         field(kPlayAnimAnimAt, Domain::kAnimation, Action::kReplace, kDefaultAnimation)),
    // 0x77 create special item: THUG2 0x0056D810 builds the item from the details structure unchecked; THUGPRO drops
    // it when the structure doesn't exist. (0x78 destroy carries no name: its params are 0.)
    rule(MessageId::kCreateSpecialItem, kSpecialItemSize, "create special item 0x0056D810",
         field(kSpecialItemParamsAt, Domain::kDetails, Action::kWithhold)),
    // 0x33 session brief (a joining player): SkateNet::on_run_start_msg 0x005313C0 loads the level and starts the
    // mode it names. (The level gate refuses a joiner without the level first: this is the last line.)
    rule(MessageId::kSessionBrief, kSessionBriefSize, "session brief 0x005313C0",
         field(kSessionBriefLevelAt, Domain::kLevel, Action::kWithhold),
         field(kSessionBriefGameTypeAt, Domain::kGameMode, Action::kReplace, kNetLobby)),
    // 0x34 start game: handle_start_game 0x005311F0 looks the mode up in mode_info.
    rule(MessageId::kStartGame, kStartGameSize, "start game 0x005311F0",
         field(kStartGameTypeAt, Domain::kGameMode, Action::kReplace, kNetLobby)),
    // 0x46 change level: 0x00569560 runs the load script; THUGPRO leaves with its missing-level dialog.
    rule(MessageId::kLevelSwitch, kLevelSwitchSize, "change level 0x00569560",
         field(kLevelSwitchLevelAt, Domain::kLevel, Action::kWithhold)),
    // 0x53 player info ack request (a joining player): the level (THUGPRO checks it, THUG2 keeps it for the load).
    rule(MessageId::kJoinAccepted, 4, "player info ack request", field(0, Domain::kLevel, Action::kWithhold)),
    // 0x60 / 0x62 a first-come-first-served client's requests to its host (handle_host_options): the mode, the level.
    rule(MessageId::kStartRequest, kStartRequestSize, "start request (host options)",
         field(0, Domain::kGameMode, Action::kWithhold)),
    rule(MessageId::kChangeLevelRequest, 4, "change level request (host options)",
         field(0, Domain::kLevel, Action::kWithhold)),
    // 0x48 run script / 0x49 spawn script: the receiver runs the name (a C function too). An unknown name stops at once
    // (0x00475420), but a name the receiver defines differently runs its own - only names it has are sent. (THUGPRO
    // also runs only 14 scripts by 0x48 - Dispatcher.cpp's list.)
    rule(MessageId::kRunScript, kRunScriptHeaderSize, "run script (SkateNet::on_remote_script_msg)",
         field(0, Domain::kScript, Action::kWithhold)),
    rule(MessageId::kSpawnScript, kSpawnScriptSize, "spawn script (SkateNet::handle_run_script_now)",
         field(0, Domain::kScript, Action::kWithhold)),
    // 0x7F toggle cheat: the receiver's client_toggle_cheat sets the global flag the name resolves to - THUG2's
    // original set or cleared flag 0 for a name it hasn't (THUGPRO's host flags, our own): only names it has are sent.
    rule(MessageId::kToggleCheat, kToggleCheatSize, "toggle cheat 0x0056C7E0", field(0, Domain::kFlag, Action::kWithhold)),
};

constexpr std::array<uint32_t, 13> kThug2GameModes = {
    0x1C471C60, // netlobby
    0x30C2FFA3, // nettrickattack
    0x1498240A, // netscorechallenge
    0xC50AFFD0, // netcombomambo
    0xF9D5D933, // netslap
    0x6EF8FDA0, // netking
    0x5E2EA50C, // netgraffiti
    0xEC200EAA, // netgoalattack
    0x6C5FF266, // netctf
    0xBFF33600, // netfirefight
    0x10F84276, // netelimiskate
    0xB239668F, // nethorse
    0xFC13B531, // netscavengerhunt
};

uint32_t read_u32(std::span<const uint8_t> body, size_t at)
{
    uint32_t value = 0;
    std::memcpy(&value, body.subspan(at, sizeof(value)).data(), sizeof(value));
    return value;
}
void write_u32(std::span<uint8_t> body, size_t at, uint32_t value)
{
    std::memcpy(body.subspan(at, sizeof(value)).data(), &value, sizeof(value));
}

constexpr int kHexBase = 16;
bool is_blank(char ch) { return ch == ' ' || ch == '\t' || ch == '\r'; }
std::string_view next_word(std::string_view& line)
{
    size_t start = 0;
    while (start < line.size() && is_blank(line[start])) {
        ++start;
    }
    size_t end = start;
    while (end < line.size() && !is_blank(line[end])) {
        ++end;
    }
    const std::string_view word = line.substr(start, end - start);
    line.remove_prefix(end);
    return word;
}
bool read_hex(std::string_view word, uint32_t* out)
{
    if (word.size() > 2 && word[0] == '0' && (word[1] == 'x' || word[1] == 'X')) {
        word.remove_prefix(2);
    }
    uint32_t value = 0;
    const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), value, kHexBase);
    if (word.empty() || error != std::errc{} || end != word.data() + word.size()) {
        return false;
    }
    *out = value;
    return true;
}

} // namespace

const char* peer_name(Peer peer)
{
    switch (peer) {
    case Peer::kThug2:
        return "THUG2";
    case Peer::kThugpro:
        return "THUGPRO";
    case Peer::kOurs:
        return "ours";
    default:
        return "not known yet";
    }
}

const char* domain_name(Domain domain)
{
    switch (domain) {
    case Domain::kLevel:
        return "level";
    case Domain::kAnimation:
        return "animation";
    case Domain::kDetails:
        return "special item";
    case Domain::kScript:
        return "script";
    case Domain::kFlag:
        return "flag";
    default:
        return "game mode";
    }
}

std::span<const MessageRule> message_rules() { return kRules; }

const MessageRule* rule_for(MessageId id)
{
    const auto found = std::ranges::find_if(kRules, [id](const MessageRule& entry) { return entry.id == id; });
    return found == kRules.end() ? nullptr : &*found;
}

bool thug2_game_mode(uint32_t mode) { return std::ranges::find(kThug2GameModes, mode) != kThug2GameModes.end(); }

bool receiver_knows(Peer peer, MessageId id)
{
    const auto value = static_cast<uint8_t>(id);
    switch (peer) {
    case Peer::kOurs:
        return value < kDispatcherLists;
    case Peer::kThugpro:
        return value <= kThugproLastId;
    default:
        return value <= kThug2LastId;
    }
}

Verdict check_message(MessageId id, std::span<uint8_t> body, const Receiver& to)
{
    if (!receiver_knows(to.peer(), id)) {
        return {.outcome = Outcome::kWithheld, .why = "a message its game hasn't", .value = static_cast<uint8_t>(id)};
    }
    if (id == MessageId::kChat) {
        return check_chat(body, to.chat_layout_thugpro());
    }
    if (to.peer() == Peer::kOurs) {
        return {};
    }
    const MessageRule* found = rule_for(id);
    if (!found) {
        return {};
    }
    if (body.size() < found->min_size) {
        return {.outcome = Outcome::kWithheld,
                .why = "too short for what its game reads",
                .value = static_cast<uint32_t>(body.size())};
    }
    Verdict verdict;
    for (size_t i = 0; i < found->field_count; ++i) {
        const FieldRule& rule = found->fields.at(i);
        const uint32_t value = read_u32(body, rule.offset);
        if (to.has(rule.domain, value)) {
            continue;
        }
        if (rule.action == Action::kWithhold) {
            return {.outcome = Outcome::kWithheld, .why = domain_name(rule.domain), .value = value};
        }
        write_u32(body, rule.offset, rule.replacement);
        verdict = {.outcome = Outcome::kChanged, .why = domain_name(rule.domain), .value = value};
    }
    return verdict;
}

uint8_t compression_for(Peer peer, uint8_t asked, size_t size, bool peer_mode)
{
    if (asked == kNoCompression) {
        return kNoCompression;
    }
    switch (peer) {
    case Peer::kThug2:
        return kLzss;
    case Peer::kThugpro:
        return kLzham;
    case Peer::kOurs:
        return asked;
    default:
        if (size <= kPlainMessageLimit) {
            return kNoCompression;
        }
        return peer_mode ? kLzham : kLzss;
    }
}

bool chat_layout_thugpro(Peer peer, bool peer_mode)
{
    switch (peer) {
    case Peer::kThugpro:
        return true;
    case Peer::kOurs:
        return peer_mode;
    default:
        return false;
    }
}

Verdict check_chat(std::span<uint8_t> body, bool thugpro_layout)
{
    constexpr size_t kMachineIdSize = 4;
    const size_t header = (thugpro_layout ? kMachineIdSize : 0) + 1; // (the machine id, the object id)
    if (body.size() < header + kChatNameSize + 1) {
        return {.outcome = Outcome::kWithheld, .why = "chat too short to read", .value = static_cast<uint32_t>(body.size())};
    }
    const std::vector<uint8_t> before(body.begin(), body.end());
    wire::received_text::normalise(body.subspan(header, kChatNameSize), wire::received_text::kName);
    wire::received_text::Limits text = wire::received_text::kMessage;
    text.max_length = (thugpro_layout ? thugpro::kChatMessageTextSize : kChatTextSize) - 1;
    wire::received_text::normalise(body.subspan(header + kChatNameSize), text);
    if (std::ranges::equal(before, body)) {
        return {};
    }
    return {.outcome = Outcome::kChanged, .why = "chat text made safe", .value = 0};
}

size_t convert_chat(std::span<const uint8_t> in, bool from_thugpro, bool to_thugpro, uint32_t machine_id,
                    std::span<uint8_t> out)
{
    constexpr size_t kMachineIdSize = 4;
    constexpr size_t kThug2Header = 1 + kChatNameSize; // the object id, the name
    const size_t skip = from_thugpro ? kMachineIdSize : 0;
    if (in.size() < skip + kThug2Header + 1) {
        return 0;
    }
    // The text, ended inside the message and cut to THUGPRO's 127 characters (both games' buffers hold 128).
    const std::span<const uint8_t> thug2 = in.subspan(skip);
    size_t length = kThug2Header;
    while (length < thug2.size() && thug2[length] != 0 && length - kThug2Header < thugpro::kChatMessageTextSize - 1) {
        ++length;
    }
    const size_t prefix = to_thugpro ? kMachineIdSize : 0;
    if (out.size() < prefix + length + 1) {
        return 0;
    }
    if (to_thugpro) {
        std::memcpy(out.data(), from_thugpro ? in.data() : reinterpret_cast<const uint8_t*>(&machine_id),
                    kMachineIdSize);
    }
    std::memcpy(out.subspan(prefix).data(), thug2.data(), length);
    out[prefix + length] = 0;
    out[prefix + kThug2Header - 1] = 0; // (the name ended inside its field)
    return prefix + length + 1;
}

ValueTable ValueTable::parse(std::string_view text, int* bad)
{
    ValueTable table;
    int unread = 0;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view rest = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        const std::string_view first = next_word(rest);
        if (first.empty() || first[0] == '#') {
            continue;
        }
        uint32_t value = 0;
        const std::string_view kind = next_word(rest);
        if (!read_hex(first, &value) || (kind != "name" && kind != "part")) {
            ++unread;
            continue;
        }
        if (kind == "name") {
            table.add_name(value);
        } else {
            table.add_part(value);
        }
    }
    if (bad) {
        *bad = unread;
    }
    return table;
}

} // namespace online::outbound
