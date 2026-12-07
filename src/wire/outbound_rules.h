#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <unordered_set>

#include "wire/message_ids.h"

// NOT ORIGINAL - what we may send to another player's game, pure (no game): the rules of the outbound network check.
// The game's side (the choke point every message we queue passes, who each connection is, what each value is):
// game/online/net_outbound.h. Register: thug2-thugpro-compat/thugpro/README.md "Run time", TP-R15.
//
// We can't change THUG2's or THUGPRO's code, so the guarantee is that every message we send is one their receiver
// handles. Their receivers trust what they get: THUG2's handlers look a name up and use the answer unchecked
// (a special item's details structure - 0x0056D810 -, an animation - 0x0056A450 -, a game mode, a level's load script:
// a crash or a load that can't happen); THUGPRO keeps those handlers and guards only two of them (its dispatcher hook
// - Net/Dispatcher.cpp in Morten1337's thugpro_proxy - maps an animation that isn't loaded to `default` and drops a
// special item whose details don't exist; its change level / player info handlers check the load script - GameNet/
// Manager.cpp). So each message's fields that name a value are checked against what the receiving player's game has:
//
//   - a THUG2 player has THUG2's own values only: its levels (the level gate's table, wire/level_gate.h), its 13
//     network game modes, its animations and scripts - not ours (the overlay's net_values.txt names the script values
//     only we have; an animation read from the overlay is ours);
//   - a THUGPRO player has THUG2's and THUGPRO's own (its levels: TP-R14) - never ours;
//   - our player has what we have (its own guards, game/online/net_guards.h, catch the rest);
//   - a player we don't know yet (our client before the host's join proceed says what it is): as a THUG2 player.
//
// A value the receiver hasn't is replaced by one it has (an animation by `default`, a game mode by free skate) or the
// message isn't sent to that player (a level, a special item, a script) - per field, by the table in
// outbound_rules.cpp. A message too short for its fields isn't sent (it can only be a malformed one we'd relay).
// Ids: a THUG2 player's dispatcher has a handler list for every id below 255 and skips an id without handlers by its
// length (0x0045A830), but only ids it knows are sent - THUG2's up to 0x9A, THUGPRO's up to 159 (its GameMsg.h), ours
// (200, the level announcement) only to ours.
namespace online::outbound {

enum class Peer : uint8_t {
    kThug2,
    kThugpro,
    kOurs,
    kUnknown, // (a remote game not known yet: treated as THUG2's)
};
const char* peer_name(Peer peer);

// What a field names.
enum class Domain : uint8_t {
    kLevel,     // a level's load script
    kAnimation, // a skater animation (THPS6_human's set)
    kDetails,   // a special item's details structure
    kScript,    // a script (run on the receiver's game)
    kGameMode,  // a network game mode
    kFlag,      // NOT ORIGINAL (round TPADD): a global flag's name (a cheat, THUGPRO's host flags - remote_flags.h)
};
const char* domain_name(Domain domain);

enum class Action : uint8_t {
    kWithhold, // the message isn't sent to that player
    kReplace,  // the field gets `replacement`
};

struct FieldRule {
    uint16_t offset = 0;
    Domain domain = Domain::kLevel;
    Action action = Action::kWithhold;
    uint32_t replacement = 0;
};

constexpr size_t kMaxFields = 2;
struct MessageRule {
    MessageId id = MessageId::kNone;
    uint16_t min_size = 0; // (the receiver reads this much)
    std::array<FieldRule, kMaxFields> fields{};
    uint8_t field_count = 0;
    const char* receiver = ""; // the receiving handler, for the logs and the record
};
std::span<const MessageRule> message_rules();
const MessageRule* rule_for(MessageId id);

constexpr uint32_t kDefaultAnimation = 0x1CA1FF20; // default
constexpr uint32_t kNetLobby = 0x1C471C60;         // netlobby (free skate)
constexpr uint32_t kCreatedPark = 0xB664035D;      // load_sk5ed_gameplay

// THUG2's network game modes (its gamemode.qb mode_info: netlobby ... netscavengerhunt).
bool thug2_game_mode(uint32_t mode);

// Whether `peer`'s game knows message `id` at all.
bool receiver_knows(Peer peer, MessageId id);

// The receiving player: who it is and whether its game has a value.
class Receiver {
public:
    virtual ~Receiver() = default;
    [[nodiscard]] virtual Peer peer() const = 0;
    // Only asked for THUG2's, THUGPRO's and unknown players (ours have what we have).
    [[nodiscard]] virtual bool has(Domain domain, uint32_t value) const = 0;
    // Whether its chat is in THUGPRO's layout (chat_layout_thugpro: ours only in the THUGPRO peer mode).
    [[nodiscard]] virtual bool chat_layout_thugpro() const { return peer() == Peer::kThugpro; }
};

enum class Outcome : uint8_t { kSend, kChanged, kWithheld };
struct Verdict {
    Outcome outcome = Outcome::kSend;
    const char* why = "";
    uint32_t value = 0; // (the value that wasn't there)
};
// Message `id` with `body` (changed in place when a field is replaced) for `to`.
Verdict check_message(MessageId id, std::span<uint8_t> body, const Receiver& to);
// NOT ORIGINAL (round FIX-TEXT, RT-D D-1) - a chat (76) in the receiver's layout made safe for it in place, whatever it
// is and whoever sent it: the name ended inside its 16 bytes, the text ended inside the message and cut to what the
// receiver's game sends itself (THUG2: 130 characters, THUGPRO: 127), its escape codes, words and lines as any
// received text's (wire/received_text.h). THUG2's receiver (0x00532050) sprintfs "\c%d%s\c0 : %s" with the name
// and the text into 256 bytes on its stack, and shows the line through the text widgets that overflow on a trailing
// "\m", a 100-byte word or 31 lines: what we relay can't do that to it. Withheld only when too short to be a chat.
Verdict check_chat(std::span<uint8_t> body, bool thugpro_layout);

// --- the encodings each game reads ---

constexpr uint8_t kNoCompression = 0;
constexpr uint8_t kLzss = 2;  // THUG2's
constexpr uint8_t kLzham = 3; // THUGPRO's (TP-R11)
// The largest message sent as it is to a game whose compression we don't know (it fits a packet, 0x512 bytes, with
// the packet's and the sequenced lane's headers).
constexpr size_t kPlainMessageLimit = 1024;
// The compression a message asking for `asked` goes to `peer` with (`size`: its length; `peer_mode`: ours speaks
// THUGPRO's protocol). THUG2 expands only RLE / LZSS (0x0045ABF0: any other method's buffer is read as it is) and
// THUGPRO only LZHAM (its patch over that method test, 0x0045AC89 - Net/Encoding.cpp): each gets its own; ours
// expands all three; a game not known yet gets the message plain when it fits a packet.
uint8_t compression_for(Peer peer, uint8_t asked, size_t size, bool peer_mode);

// Chat (76): THUG2's layout (the object id, the name, the text) or THUGPRO's (the sender's machine id first:
// gamenet_messages.h). Our chat goes in THUGPRO's layout in the peer mode, a THUG2 player's in THUG2's.
bool chat_layout_thugpro(Peer peer, bool peer_mode);
// `in` (THUGPRO's layout when `from_thugpro`) in the layout `to_thugpro` into `out` (`machine_id` put first when one
// is added). Returns its length; 0 when `in` is too short to be either.
size_t convert_chat(std::span<const uint8_t> in, bool from_thugpro, bool to_thugpro, uint32_t machine_id,
                    std::span<uint8_t> out);

// --- the overlay's table of the values only we have (net_values.txt, the content pipeline's menu_level/net_values.ts)

class ValueTable {
public:
    // "<checksum> <kind>" a line (kind name / part; '#' a comment). A line it can't read is counted in `bad`.
    static ValueTable parse(std::string_view text, int* bad = nullptr);
    void add_name(uint32_t name) { names_.insert(name); }
    void add_part(uint32_t part) { parts_.insert(part); }
    [[nodiscard]] bool ours_name(uint32_t name) const { return names_.contains(name); }
    [[nodiscard]] bool ours_part(uint32_t part) const { return parts_.contains(part); }
    [[nodiscard]] size_t name_count() const { return names_.size(); }
    [[nodiscard]] size_t part_count() const { return parts_.size(); }

private:
    std::unordered_set<uint32_t> names_;
    std::unordered_set<uint32_t> parts_;
};

} // namespace online::outbound
