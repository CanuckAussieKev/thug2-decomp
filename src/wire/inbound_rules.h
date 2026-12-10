#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "wire/message_ids.h"

// NOT ORIGINAL - what a received game message must be before its handlers run: one rule a message id (and receiver:
// the server, a client or both), checked at one place (online::guards::check_received_message, installed in the
// dispatcher, NetLink::Router::dispatch_msg - every path a message arrives by goes through it: a packet, a
// compressed or sequenced wrapper, a stream).
//
// Another player's game sends these, and we treat it as one that may send anything: a message is dropped unless it
// is long enough for every byte its handlers read (and no longer than the most they take, where they copy it into
// room of a fixed size), its parts fit (a text ends inside it, a count of names has those names, a structure's bytes
// are whole - formats/struct_buffer_format.h, the object updates' bit stream is all there) and the values its
// handlers use as an index or look up are ones they can use (a team 0..3, a skater in the game, a script that
// exists...). A valid message passes untouched (a few THUGPRO values are rewritten to THUG2's, TP-R8) and is
// handled exactly as the original handled it.
//
// The table holds the facts; check_message applies them, with the game's lookups passed in (so that the network
// fuzz check, src/tests/netin_check.cpp, runs the same code with lookups of its own).
namespace online::inbound {

// Who receives the message: the server (the host's server side), a client (every player, the host included), both.
enum class Receiver : uint8_t { kBoth, kServer, kClient };

// How a field is stored.
enum class Width : uint8_t {
    kU8,
    kI8,
    kId7, // a byte's low seven bits (an object id; the top bit a flag)
    kU16,
    kU32,
    kI32,
    kF32, // (FIX-DATA) a float: lo / hi are floats' bits (frange), and it must be finite
};

// What a field must be.
enum class Check : uint8_t {
    kRange,        // lo..hi (as read: signed for kI8 / kI32)
    kSkater,       // a skater in the game, by its object id
    kPlayer,       // a player's skater, by its object id
    kPlayerOrNone, // the same, or negative (none)
    kAnimation,    // a loaded skater animation; else `replacement` is played (TP-R8)
    kStructure,    // a special item's details structure (NOT ORIGINAL - round FIX-TEXT: Class GameObject, Type
                   // SpecialItem - not any global structure); else dropped
    kGameMode,     // a game mode in mode_info; else `replacement` (TP-R8)
    kLevel,        // a network level (a listed level's load script - round FIX-TEXT, D-2); else the server is left (TP-R8)
    kScript,       // a script exists; else dropped
    kGoal,         // a goal exists; else dropped
    kSoundTable,   // a terrain sound table exists; else dropped
    // (FIX-DATA) a skater the sender may speak for: on the server, the sender's own (a client's messages about its
    // skater are relayed to every player - one naming another player's skater is dropped); on a client, any skater
    // in the game (the host relays every player's)
    kSendersSkater,
};

struct FieldRule {
    uint16_t at = 0;
    Width width = Width::kU8;
    Check check = Check::kRange;
    int32_t lo = 0;
    int32_t hi = 0;
    uint32_t replacement = 0;
};

// How the message's variable part is checked.
enum class Shape : uint8_t {
    kPlain,              // the sizes and fields only
    kText,               // a text from `part_at` ending (NUL) inside the message
    kStructure,          // a script structure's bytes from `part_at` (formats/struct_buffer_format.h)
    kNames,              // a u32 count at `count_at`, then that many u32 names from `part_at`, at most `part_limit`
    kClientObjectUpdate, // a client's object update (wire/object_updates.h) all inside the message
    kServerObjectUpdate, // the host's object updates
    // (FIX-DATA - wire/inbound_data.h)
    kFace,        // a face from `part_at` (formats/face_skin_format.h: the image a CAS face's, the points inside it...)
    kParkMapData, // a park map (formats/park_map_format.h: its pieces' names and cells, the floor, the area...)
};

// What must be so besides the bytes (the game's state).
enum Needs : uint8_t {
    kNeedsNothing = 0,
    kNeedsSenderPlayer = 1, // the sender is a player of the game (the server's handlers look it up)
    kNeedsLocalPlayer = 2,  // we have a player (a client's handlers change it)
    kNeedsSenderSkater = 4, // the sender is a player with a skater (the server's handlers use it; an observer has none)
    kNeedsSenderHost = 8,   // (FIX-DATA) the sender is the player who chooses the game (the host options' sender)
};

constexpr size_t kMaxFields = 4;
// A skater's special item slots (PickupItemHandler::kItems: net_guards.cpp checks they agree).
constexpr int32_t kSpecialItemSlots = 2;

struct MessageRule {
    MessageId id = MessageId::kNone;
    Receiver receiver = Receiver::kBoth;
    uint16_t min_size = 0;
    uint16_t max_size = 0; // 0: no limit
    Shape shape = Shape::kPlain;
    uint16_t part_at = 0;
    uint16_t count_at = 0;
    uint16_t part_limit = 0;
    uint8_t needs = kNeedsNothing;
    uint8_t field_count = 0;
    std::array<FieldRule, kMaxFields> fields{};
    // (FIX-DATA - wire/inbound_data.h) a run of floats, each finite and within kWorldLimit
    uint16_t floats_at = 0;
    uint8_t float_count = 0;
};

// The rules (one a message id and receiver; ids without one aren't checked here - the transport's own messages,
// which its handlers check, and those whose handlers read nothing or read through bounded readers only).
std::span<const MessageRule> rules();
// The rule for a message received by the server (`to_server`) or a client; null if none.
const MessageRule* find_rule(MessageId id, bool to_server);

// What check_message looks up in the game (the network fuzz check passes its own).
struct Lookups {
    void* user = nullptr;
    bool (*skater_exists)(void* user, int32_t id) = nullptr;
    bool (*player_exists)(void* user, int32_t id) = nullptr;
    bool (*sender_is_player)(void* user) = nullptr;
    bool (*sender_has_skater)(void* user) = nullptr;
    bool (*local_player_exists)(void* user) = nullptr;
    bool (*animation_loaded)(void* user, uint32_t name) = nullptr;
    bool (*structure_exists)(void* user, uint32_t name) = nullptr;
    bool (*game_mode_exists)(void* user, uint32_t name) = nullptr;
    bool (*script_exists)(void* user, uint32_t name) = nullptr;
    bool (*level_exists)(void* user, uint32_t name) = nullptr; // a level it may name (guards::level_allowed)
    bool (*goal_exists)(void* user, uint32_t name) = nullptr;
    bool (*sound_table_exists)(void* user, uint32_t table) = nullptr;
    uint32_t short_names = 0;  // the structures' name lists' lengths (formats/struct_buffer_format.h)
    uint32_t medium_names = 0;
    // (FIX-DATA)
    bool (*senders_skater)(void* user, int32_t id) = nullptr; // Check::kSendersSkater
    bool (*sender_is_host)(void* user) = nullptr;             // kNeedsSenderHost
    uint32_t park_piece_names = 0; // the park editor's piece names (Ed_Save_Map) a map's pieces index
};

enum class Action : uint8_t { kPass, kDrop, kLeaveServer };

enum class Reason : uint8_t {
    kNone,
    kTooShort,
    kTooLong,
    kBadText,
    kBadStructure,
    kBadNames,
    kBadObjectUpdate,
    kNoSender,
    kNoSenderSkater,
    kNoLocalPlayer,
    kOutOfRange,
    kNoSkater,
    kNoPlayer,
    kNoStructure,
    kNoScript,
    kNoGoal,
    kNoSoundTable,
    kNoLevel,
    kRewroteAnimation, // (passed, changed)
    kRewroteGameMode,
    // (FIX-DATA)
    kNotFinite,
    kNotSendersSkater,
    kNotHost,
    kBadFace,
    kBadParkMap,
};
const char* reason_text(Reason reason);

struct Verdict {
    Action action = Action::kPass;
    Reason reason = Reason::kNone; // why dropped / left, or what was rewritten (the last)
    uint32_t value = 0;            // the value or size concerned
};

// The message checked against `rule` (null: passed); rewritten fields are changed in `body`.
Verdict check_message(const MessageRule* rule, std::span<uint8_t> body, const Lookups& lookups);

// The bits an object update stream takes (wire/object_updates.h) as its readers walk it within `body`; -1 when it
// runs past `body`'s end.
int object_update_bits(std::span<const uint8_t> body, bool from_client);

} // namespace online::inbound
