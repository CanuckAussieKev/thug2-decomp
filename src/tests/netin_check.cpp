// NOT ORIGINAL - thug2_netin_check.exe: the received network messages' checks fuzzed offline (no sockets, no game).
//
// Another player's game may send anything. Every received game message goes through one check before its handlers
// (wire/inbound_rules.h, applied by online::guards::check_received_message); a compressed message's stream is
// expanded by net::expand_compressed (engine/net/net_expand.h); script structures from the network are checked by
// formats/struct_buffer_format.h before they are read. This program feeds those exactly the code the game runs:
//   1. the rule table's own consistency (every field inside the size it requires, ...);
//   2. for EVERY message id (0 - 255) and both receivers: valid messages built from the rules (replays: they must
//      pass, unchanged but for THUGPRO's rewrites), then random, truncated, oversized and field-mutated ones - and for
//      each message the rules accept, the handlers' own readers run over it (the wire readers, the object updates'
//      bit reader as the handlers use it, a model of the structure reader) and must stay inside it;
//   3. the decompressors (run-length, LZSS, LZHAM) on random, mutated and valid streams: true only for a stream
//      that expands to exactly the size given, and never a byte read or written outside;
//   4. the structure checker against a model of the game's structure reader;
//   5. one case for each finding of the receive-path audit (unit cases) - and of round FIX-DATA's (numbers, faces,
//      park maps, who may send them: wire/inbound_data.h).
// Built with AddressSanitizer when THUG2_NETIN_ASAN is on (MSVC /fsanitize=address, x64): any read or write outside
// a buffer stops the run. Usage: thug2_netin_check [messages] [seed]; prints the counts; exit 0 when all held.

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/util/bitstream.h"
#include "engine/net/net_expand.h"
#include "engine/net/net_lzham.h"
#include "formats/byte_stream.h"
#include "formats/face_skin_format.h"
#include "formats/image_format.h"
#include "formats/park_map_format.h"
#include "formats/struct_buffer_format.h"
#include "wire/gamenet_messages.h"
#include "wire/inbound_data.h"
#include "wire/inbound_rules.h"
#include "wire/object_updates.h"
#include "wire/play_messages.h"
#include "wire/skater_messages.h"
#include "tests/no_error_dialogs.h"

namespace {

using online::MessageId;
namespace inbound = online::inbound;
namespace sbf = struct_buffer_format;

int g_failures = 0;
void fail(const std::string& what)
{
    if (g_failures < 50) {
        std::printf("FAIL: %s\n", what.c_str());
    }
    ++g_failures;
}
void expect(bool held, const std::string& what)
{
    if (!held) {
        fail(what);
    }
}

// --- a small fixed-seed generator (the runs repeat) ---
struct Random {
    uint64_t state;
    uint32_t next()
    {
        state ^= state << 13U;
        state ^= state >> 7U;
        state ^= state << 17U;
        return static_cast<uint32_t>(state >> 16U);
    }
    uint32_t below(uint32_t n) { return n == 0 ? 0 : next() % n; }
    uint8_t byte() { return static_cast<uint8_t>(next()); }
};

// --- the fake game the rules look things up in ---
constexpr uint32_t kAnim = 0x11111111;
constexpr uint32_t kDefaultAnim = 0x1CA1FF20;
constexpr uint32_t kStruct = 0x22222222;
constexpr uint32_t kMode = 0x33333333;
constexpr uint32_t kNetLobby = 0x1C471C60;
constexpr uint32_t kScript = 0x44444444;
constexpr uint32_t kGoal = 0x55555555;
constexpr uint32_t kShortNames = 10;
constexpr uint32_t kMediumNames = 300;

constexpr uint32_t kPieceNames = 100;
constexpr int32_t kSendersOwnSkater = 1;

struct FakeGame {
    bool sender_player = true;
    bool sender_skater = true;
    bool local_player = true;
    bool sender_host = true; // (FIX-DATA) the sender chooses the game
    bool to_server = false;  // (set by whoever checks a message: kSendersSkater depends on it)
};
bool fake_skater(void* /*user*/, int32_t id) { return id >= 0 && id <= 3; }
bool fake_player(void* /*user*/, int32_t id) { return id >= 0 && id <= 2; }
bool fake_sender(void* user) { return static_cast<FakeGame*>(user)->sender_player; }
bool fake_sender_skater(void* user) { return static_cast<FakeGame*>(user)->sender_skater; }
bool fake_local(void* user) { return static_cast<FakeGame*>(user)->local_player; }
bool fake_anim(void* /*user*/, uint32_t name) { return name == kAnim || name == kDefaultAnim; }
bool fake_struct(void* /*user*/, uint32_t name) { return name == kStruct; }
bool fake_mode(void* /*user*/, uint32_t name) { return name == kMode || name == kNetLobby; }
bool fake_script(void* /*user*/, uint32_t name) { return name == kScript; }
bool fake_goal(void* /*user*/, uint32_t name) { return name == kGoal; }
bool fake_table(void* /*user*/, uint32_t table) { return table <= 5; }
// (FIX-DATA) on the server the sender's own skater (1), on a client any skater
bool fake_senders_skater(void* user, int32_t id)
{
    return static_cast<FakeGame*>(user)->to_server ? id == kSendersOwnSkater : fake_skater(user, id);
}
bool fake_sender_host(void* user) { return static_cast<FakeGame*>(user)->sender_host; }

inbound::Lookups fake_lookups(FakeGame* game)
{
    return {.user = game,
            .skater_exists = fake_skater,
            .player_exists = fake_player,
            .sender_is_player = fake_sender,
            .sender_has_skater = fake_sender_skater,
            .local_player_exists = fake_local,
            .animation_loaded = fake_anim,
            .structure_exists = fake_struct,
            .game_mode_exists = fake_mode,
            .script_exists = fake_script,
            .level_exists = fake_script,
            .goal_exists = fake_goal,
            .sound_table_exists = fake_table,
            .short_names = kShortNames,
            .medium_names = kMediumNames,
            .senders_skater = fake_senders_skater,
            .sender_is_host = fake_sender_host,
            .park_piece_names = kPieceNames};
}

size_t width_bytes(inbound::Width width)
{
    switch (width) {
    case inbound::Width::kU16:
        return 2;
    case inbound::Width::kU32:
    case inbound::Width::kI32:
    case inbound::Width::kF32:
        return 4;
    default:
        return 1;
    }
}
uint32_t read_le(std::span<const uint8_t> bytes, size_t at, size_t count)
{
    uint32_t value = 0;
    for (size_t i = count; i-- > 0;) {
        value = (value << 8U) | bytes[at + i];
    }
    return value;
}
void write_le(std::span<uint8_t> bytes, size_t at, size_t count, uint32_t value)
{
    for (size_t i = 0; i < count; ++i) {
        bytes[at + i] = static_cast<uint8_t>(value >> (8U * i));
    }
}
int64_t value_of(std::span<const uint8_t> body, const inbound::FieldRule& field)
{
    const uint32_t raw = read_le(body, field.at, width_bytes(field.width));
    switch (field.width) {
    case inbound::Width::kI8:
        return static_cast<int8_t>(raw);
    case inbound::Width::kId7:
        return raw & 0x7FU;
    case inbound::Width::kI32:
        return static_cast<int32_t>(raw);
    default:
        return raw;
    }
}

// A value the field accepts (for the valid messages), and the raw bits that give it.
uint32_t valid_value(const inbound::FieldRule& field)
{
    switch (field.check) {
    case inbound::Check::kRange:
        return static_cast<uint32_t>(field.lo);
    case inbound::Check::kSkater:
    case inbound::Check::kPlayer:
    case inbound::Check::kPlayerOrNone:
    case inbound::Check::kSendersSkater:
        return 1;
    case inbound::Check::kAnimation:
        return kAnim;
    case inbound::Check::kStructure:
        return kStruct;
    case inbound::Check::kGameMode:
        return kMode;
    case inbound::Check::kLevel:
    case inbound::Check::kScript:
        return kScript;
    case inbound::Check::kGoal:
        return kGoal;
    case inbound::Check::kSoundTable:
        return 2;
    }
    return 0;
}

// --- a model of the game's structure reader (engine/script/struct_buffer.cpp decode_structure / decode_array, as it
// reads: a bounded reader whose reads past the end give zeros) - what it would index and make ---
struct DecodeModel {
    util::ByteReader reader;
    uint32_t containers = 0;
    uint32_t pairs = 0;
    uint32_t vectors = 0;
    uint32_t elements_past_end = 0;
    bool bad_name = false;
    bool unknown_array = false;
    int depth = 0;
    int deepest = 0;

    void name(uint8_t type)
    {
        if ((type & sbf::kShortNameFlag) != 0) {
            const uint8_t index = reader.u8();
            bad_name = bad_name || (reader.ok() && index >= kShortNames);
        } else if ((type & sbf::kMediumNameFlag) != 0) {
            const uint16_t index = reader.u16();
            bad_name = bad_name || (reader.ok() && index >= kMediumNames);
        } else {
            reader.u32();
        }
    }
    void structure()
    {
        deepest = std::max(deepest, ++depth);
        if (depth > 64) { // (the model's own stop: a checked buffer never gets near it)
            --depth;
            return;
        }
        for (uint8_t type = reader.u8(); type != 0; type = reader.u8()) {
            name(type);
            if (!reader.ok()) {
                break;
            }
            switch (static_cast<sbf::StoredType>(type & sbf::kTypeBits)) {
            case sbf::StoredType::kInteger:
            case sbf::StoredType::kFloat:
            case sbf::StoredType::kName:
                reader.u32();
                break;
            case sbf::StoredType::kString:
            case sbf::StoredType::kInlineText:
                reader.c_string();
                break;
            case sbf::StoredType::kPair:
                ++pairs;
                reader.u32();
                reader.u32();
                break;
            case sbf::StoredType::kVector:
                ++vectors;
                reader.u32();
                reader.u32();
                reader.u32();
                break;
            case sbf::StoredType::kStruct:
                ++containers;
                structure();
                break;
            case sbf::StoredType::kArray:
                ++containers;
                array();
                break;
            case sbf::StoredType::kSignedByte:
            case sbf::StoredType::kUnsignedByte:
                reader.u8();
                break;
            case sbf::StoredType::kSignedShort:
            case sbf::StoredType::kUnsignedShort:
                reader.u16();
                break;
            default:
                break;
            }
        }
        --depth;
    }
    void array()
    {
        deepest = std::max(deepest, ++depth);
        const uint8_t kind = reader.u8();
        const uint32_t count = reader.u16();
        if (depth > 64) {
            --depth;
            return;
        }
        for (uint32_t i = 0; i < count; ++i) {
            if (reader.remaining() == 0 || !reader.ok()) {
                ++elements_past_end;
                if (elements_past_end > 4) {
                    break; // (enough to know; the game would make the rest too)
                }
            }
            switch (static_cast<sbf::StoredType>(kind)) {
            case sbf::StoredType::kInteger:
            case sbf::StoredType::kName:
            case sbf::StoredType::kFloat:
                reader.u32();
                break;
            case sbf::StoredType::kString:
            case sbf::StoredType::kInlineText:
                reader.c_string();
                break;
            case sbf::StoredType::kPair:
                ++pairs;
                reader.u32();
                reader.u32();
                break;
            case sbf::StoredType::kVector:
                ++vectors;
                reader.u32();
                reader.u32();
                reader.u32();
                break;
            case sbf::StoredType::kStruct:
                ++containers;
                structure();
                break;
            case sbf::StoredType::kArray:
                ++containers;
                array();
                break;
            default:
                unknown_array = true;
                i = count;
                break;
            }
        }
        --depth;
    }
};

// A random structure written in the format (mostly well formed: names, values, nesting).
void random_structure(Random& random, std::vector<uint8_t>& out, int depth)
{
    const uint32_t components = random.below(6);
    for (uint32_t c = 0; c < components; ++c) {
        static constexpr std::array<uint8_t, 15> kTypes = {1, 2, 3, 4, 5, 6, 10, 12, 13, 0x0E, 0x0F, 0x10, 0x11, 0x12, 0x13};
        uint8_t type = kTypes[random.below(static_cast<uint32_t>(kTypes.size()))];
        if (depth > 3 && (type == 10 || type == 12)) {
            type = 1;
        }
        const uint32_t naming = random.below(3);
        out.push_back(static_cast<uint8_t>(type | (naming == 0 ? sbf::kShortNameFlag : naming == 1 ? sbf::kMediumNameFlag : 0)));
        if (naming == 0) {
            out.push_back(static_cast<uint8_t>(random.below(kShortNames + 2)));
        } else if (naming == 1) {
            const auto index = static_cast<uint16_t>(random.below(kMediumNames + 2));
            out.push_back(static_cast<uint8_t>(index));
            out.push_back(static_cast<uint8_t>(index >> 8U));
        } else {
            for (int i = 0; i < 4; ++i) {
                out.push_back(random.byte());
            }
        }
        auto bytes = [&](int count) {
            for (int i = 0; i < count; ++i) {
                out.push_back(random.byte());
            }
        };
        switch (type) {
        case 1:
        case 2:
        case 13:
            bytes(4);
            break;
        case 3:
        case 4:
            bytes(static_cast<int>(random.below(6)));
            out.push_back(0);
            break;
        case 5:
            bytes(8);
            break;
        case 6:
            bytes(12);
            break;
        case 10:
            random_structure(random, out, depth + 1);
            break;
        case 12: {
            static constexpr std::array<uint8_t, 8> kKinds = {1, 2, 3, 5, 6, 10, 12, 13};
            const uint8_t kind = kKinds[random.below(static_cast<uint32_t>(kKinds.size()))];
            const uint32_t count = random.below(4);
            out.push_back(kind);
            out.push_back(static_cast<uint8_t>(count));
            out.push_back(0);
            for (uint32_t i = 0; i < count; ++i) {
                switch (kind) {
                case 3:
                    bytes(static_cast<int>(random.below(4)));
                    out.push_back(0);
                    break;
                case 5:
                    bytes(8);
                    break;
                case 6:
                    bytes(12);
                    break;
                case 10:
                    random_structure(random, out, depth + 1);
                    break;
                case 12:
                    out.push_back(1);
                    out.push_back(0);
                    out.push_back(0);
                    break;
                default:
                    bytes(4);
                    break;
                }
            }
            break;
        }
        case 0x0E:
        case 0x10:
            bytes(1);
            break;
        case 0x0F:
        case 0x11:
            bytes(2);
            break;
        default:
            break;
        }
    }
    out.push_back(0);
}

void mutate(Random& random, std::vector<uint8_t>& bytes)
{
    const uint32_t kind = random.below(5);
    if (bytes.empty() || kind == 0) {
        bytes.push_back(random.byte());
        return;
    }
    switch (kind) {
    case 1:
        bytes[random.below(static_cast<uint32_t>(bytes.size()))] = random.byte();
        break;
    case 2:
        bytes[random.below(static_cast<uint32_t>(bytes.size()))] ^= static_cast<uint8_t>(1U << random.below(8));
        break;
    case 3:
        bytes.resize(random.below(static_cast<uint32_t>(bytes.size())));
        break;
    default: {
        static constexpr std::array<uint8_t, 6> kEdges = {0x00, 0x01, 0x7F, 0x80, 0xFE, 0xFF};
        bytes[random.below(static_cast<uint32_t>(bytes.size()))] = kEdges[random.below(static_cast<uint32_t>(kEdges.size()))];
        break;
    }
    }
}

// The structure checker on one buffer, held against the reader's model.
uint64_t g_structures = 0;
void check_structure(std::span<const uint8_t> bytes, const char* where)
{
    ++g_structures;
    const sbf::CheckLimits limits{.short_names = kShortNames, .medium_names = kMediumNames};
    // (a copy of exactly the buffer's size: any read past it is outside the heap block, which ASan reports)
    std::vector<uint8_t> copy(bytes.begin(), bytes.end());
    size_t used = 0;
    const sbf::CheckResult result = sbf::check_struct_buffer(copy, limits, &used);
    expect(used <= copy.size(), std::string(where) + ": structure check went past the end");
    if (result != sbf::CheckResult::kOk) {
        return;
    }
    DecodeModel model{.reader = util::ByteReader(copy.data(), copy.size())};
    model.structure();
    expect(!model.bad_name, std::string(where) + ": accepted structure indexes a name past its list");
    expect(!model.unknown_array, std::string(where) + ": accepted structure has an array of an unknown kind");
    expect(model.elements_past_end == 0, std::string(where) + ": accepted structure makes array elements past its end");
    expect(model.containers <= limits.max_containers && model.pairs <= limits.max_pairs &&
               model.vectors <= limits.max_vectors,
           std::string(where) + ": accepted structure makes more than the limits");
    expect(model.deepest <= static_cast<int>(limits.max_depth) + 2, std::string(where) + ": accepted structure too deep");
}

// --- the messages ---

// The handlers' own readers of an accepted message (they must find all they read inside it).
void run_readers(MessageId id, bool to_server, std::span<const uint8_t> body, const inbound::MessageRule& rule)
{
    util::ByteReader reader(body.data(), body.size());
    bool read = true;
    const std::string where = "message 0x" + std::to_string(static_cast<int>(id)) + (to_server ? " (server)" : " (client)");
    switch (id) {
    case MessageId::kPlayAnim: {
        online::PlayAnimMessage message;
        read = online::read_play_anim(reader, &message);
        break;
    }
    case MessageId::kBoardRotated:
    case MessageId::kWobbleTarget:
    case MessageId::kFlip:
    case MessageId::kWobbleDetails:
    case MessageId::kLoopType: {
        online::PairMessage message;
        read = online::read_pair(reader, &message);
        break;
    }
    case MessageId::kHideGeom: {
        online::HideGeomMessage message;
        read = online::read_hide_geom(reader, &message);
        break;
    }
    case MessageId::kAnimSpeed: {
        online::AnimSpeedMessage message;
        read = online::read_anim_speed(reader, &message);
        break;
    }
    case MessageId::kSpinModel: {
        online::SpinModelMessage message;
        read = online::read_spin_model(reader, &message);
        break;
    }
    case MessageId::kCreateSpecialItem:
    case MessageId::kDestroySpecialItem: {
        online::SpecialItemMessage message;
        read = online::read_special_item(reader, &message);
        break;
    }
    case MessageId::kBoardVehicle: {
        online::BoardVehicle message;
        read = online::read_board_vehicle(reader, &message);
        break;
    }
    case MessageId::kTerrainSound:
    case MessageId::kTerrainSoundB: {
        online::TerrainSound message;
        read = online::read_terrain_sound(reader, &message);
        break;
    }
    case MessageId::kHit: {
        online::Hit message;
        read = online::read_hit(reader, &message);
        break;
    }
    case MessageId::kRanInto: {
        online::RanInto message;
        read = online::read_ran_into(reader, &message);
        break;
    }
    case MessageId::kRunScript: {
        online::RunScript message;
        read = online::read_run_script(reader, &message);
        check_structure(body.subspan(online::kRunScriptHeaderSize), "0x48 parameters");
        break;
    }
    case MessageId::kSpawnScript: {
        online::SpawnScript message;
        read = online::read_spawn_script(reader, &message);
        break;
    }
    case MessageId::kSessionBrief: {
        online::SessionBrief message;
        read = online::read_session_brief(reader, &message);
        break;
    }
    case MessageId::kStartGame: {
        online::StartGame message;
        read = online::read_start_game(reader, &message);
        break;
    }
    case MessageId::kLevelSwitch:
    case MessageId::kRequestGameData: {
        online::LevelSwitch message;
        read = online::read_level_switch(reader, &message);
        break;
    }
    case MessageId::kPlayerArrived: {
        online::PlayerArrived message;
        read = online::read_player_arrived(reader, &message);
        check_structure(body.subspan(online::kPlayerArrivedHeaderSize), "0x22 appearance");
        break;
    }
    case MessageId::kJoinRequest: {
        online::JoinRequestHeader message{};
        read = online::read_join_request(reader, &message);
        check_structure(body.subspan(online::kJoinInfoHeaderSize), "0x50 appearance");
        break;
    }
    case MessageId::kGoalCompleted:
    case MessageId::kGoalStarted: {
        online::GoalMessage message;
        read = online::read_goal_message(reader, &message);
        break;
    }
    case MessageId::kTrickObjects: {
        auto message = std::make_unique<online::TrickObjectsMessage>();
        read = online::read_trick_objects(reader, message.get());
        break;
    }
    case MessageId::kObservedTrickObjects: {
        auto message = std::make_unique<online::TrickObjectsMessage>();
        read = online::read_observed_trick_objects(reader, message.get());
        break;
    }
    case MessageId::kTagStolen: {
        online::TagStolenMessage message;
        read = online::read_tag_stolen(reader, &message);
        break;
    }
    case MessageId::kLandedScore:
    case MessageId::kBestCombo: {
        online::PointsMessage message;
        read = online::read_points(reader, &message);
        break;
    }
    case MessageId::kPlaceTag: {
        online::PlaceTag message;
        read = online::read_place_tag(reader, &message);
        break;
    }
    case MessageId::kHuntPlacements:
        if (!to_server) {
            online::HuntPlacements message;
            read = online::read_hunt_placements(reader, &message);
        }
        break;
    case MessageId::kObjectUpdates: {
        // (as the handlers read it: a bit stream over the message, PackedBitBuffer - its words read within a copy
        // of exactly the message's size rounded to a word, as the game's padded copy allows)
        std::vector<uint8_t> copy(body.begin(), body.end());
        copy.resize((copy.size() + 3) & ~size_t{3});
        const int bits = inbound::object_update_bits(body, to_server);
        expect(bits >= 0 && static_cast<size_t>(bits) <= body.size() * 8, where + ": object update past its end");
        util::PackedBitBuffer stream;
        stream.change_intake_contents(copy.data(), static_cast<int>(copy.size()));
        if (to_server) {
            stream.read_bits(online::kObjectUpdateClockBits);
        } else {
            stream.read_bits(8);
        }
        break;
    }
    default:
        break;
    }
    expect(read, where + ": accepted, but its reader runs past its end (size " + std::to_string(body.size()) + ")");
    (void)rule;
}

// What every accepted message must be (held independently of check_message's own code).
void check_accepted(const inbound::MessageRule& rule, bool to_server, std::span<const uint8_t> body, const FakeGame& game)
{
    const std::string where = "message 0x" + std::to_string(static_cast<int>(rule.id)) + (to_server ? " (server)" : " (client)");
    expect(body.size() >= rule.min_size, where + ": accepted below its minimum size");
    expect(rule.max_size == 0 || body.size() <= rule.max_size, where + ": accepted above its maximum size");
    for (size_t i = 0; i < rule.field_count; ++i) {
        const inbound::FieldRule& field = rule.fields[i];
        const int64_t value = value_of(body, field);
        switch (field.check) {
        case inbound::Check::kRange:
            if (field.width == inbound::Width::kF32) {
                const auto number = std::bit_cast<float>(static_cast<uint32_t>(value));
                expect(std::isfinite(number) && number >= std::bit_cast<float>(field.lo) &&
                           number <= std::bit_cast<float>(field.hi),
                       where + ": accepted a number out of range");
                break;
            }
            expect(value >= field.lo && value <= field.hi, where + ": accepted a value out of range");
            break;
        case inbound::Check::kSendersSkater:
            expect(to_server ? value == kSendersOwnSkater : (value >= 0 && value <= 3),
                   where + ": accepted a skater the sender doesn't speak for");
            break;
        case inbound::Check::kSkater:
            expect(value >= 0 && value <= 3, where + ": accepted no skater");
            break;
        case inbound::Check::kPlayer:
            expect(value >= 0 && value <= 2, where + ": accepted no player");
            break;
        case inbound::Check::kPlayerOrNone:
            expect(value < 0 || value <= 2, where + ": accepted no player");
            break;
        case inbound::Check::kAnimation:
            expect(value == kAnim || value == kDefaultAnim, where + ": an animation left unloaded");
            break;
        case inbound::Check::kGameMode:
            expect(value == kMode || value == kNetLobby, where + ": a game mode left unknown");
            break;
        case inbound::Check::kStructure:
            expect(value == kStruct, where + ": accepted no structure");
            break;
        case inbound::Check::kLevel:
        case inbound::Check::kScript:
            expect(value == kScript, where + ": accepted no script");
            break;
        case inbound::Check::kGoal:
            expect(value == kGoal, where + ": accepted no goal");
            break;
        case inbound::Check::kSoundTable:
            expect(value >= 0 && value <= 5, where + ": accepted no sound table");
            break;
        }
    }
    if ((rule.needs & inbound::kNeedsSenderPlayer) != 0) {
        expect(game.sender_player, where + ": accepted from no player");
    }
    if ((rule.needs & inbound::kNeedsSenderSkater) != 0) {
        expect(game.sender_skater, where + ": accepted from no skater");
    }
    if ((rule.needs & inbound::kNeedsLocalPlayer) != 0) {
        expect(game.local_player, where + ": accepted without our player");
    }
    if ((rule.needs & inbound::kNeedsSenderHost) != 0) {
        expect(game.sender_host, where + ": accepted from a player who doesn't choose the game");
    }
    for (size_t i = 0; i < rule.float_count; ++i) {
        const auto number = std::bit_cast<float>(read_le(body, rule.floats_at + (i * 4), 4));
        expect(std::isfinite(number) && std::fabs(number) <= inbound::kWorldLimit, where + ": accepted a wild number");
    }
    switch (rule.shape) {
    case inbound::Shape::kText:
        expect(std::memchr(body.subspan(rule.part_at).data(), 0, body.size() - rule.part_at) != nullptr,
               where + ": accepted a text without its end");
        break;
    case inbound::Shape::kStructure:
        check_structure(body.subspan(rule.part_at), where.c_str());
        break;
    case inbound::Shape::kNames: {
        const uint32_t count = read_le(body, rule.count_at, 4);
        expect(count <= rule.part_limit && count <= (body.size() - rule.part_at) / 4, where + ": accepted more names than it holds");
        break;
    }
    case inbound::Shape::kFace:
        expect(face_skin_format::face_problem(body.subspan(rule.part_at)) == face_skin_format::Problem::kNone,
               where + ": accepted a face that isn't a CAS face");
        break;
    case inbound::Shape::kParkMapData:
        expect(park_editing::park_map_problem(body, kPieceNames) == park_editing::ParkMapProblem::kNone,
               where + ": accepted a park map the editor can't build");
        break;
    default:
        break;
    }
}

// (FIX-DATA) A CAS face as the game sends it (formats/face_skin_format.h): a 128 x 128 8-bit image, the stock points,
// the default overlay's name.
std::vector<uint8_t> valid_face()
{
    std::vector<uint8_t> face(face_skin_format::kOverlayNameAt, 0);
    util::ByteWriter writer(face.data(), face.size());
    writer.u32(2); // (id)
    writer.u32(8);
    writer.u32(face_skin_format::kFaceSide);
    writer.u32(face_skin_format::kFaceSide);
    writer.u32(face_skin_format::kFaceFormat);
    writer.u32(0);
    writer.u16(face_skin_format::kFaceSide);
    writer.u16(face_skin_format::kFaceSide);
    writer.u32(image_format::kPaletteCapacity);
    writer.seek(face_skin_format::kPointsAt);
    for (const int32_t value : {51, 61, 84, 61, 67, 84, 67, 99}) { // (casutils' original_model_face_points)
        writer.i32(value);
    }
    for (const char c : std::string_view("faces\\CS_NSN_Head_wht_alpha")) {
        face.push_back(static_cast<uint8_t>(c));
    }
    face.push_back(0);
    return face;
}

// (FIX-DATA) A park map the editor builds: an empty current-version park.
std::vector<uint8_t> valid_park_map()
{
    std::vector<uint8_t> map(park_editing::kParkMapBytes, 0);
    write_le(map, park_editing::kVersionOffset, 2, park_editing::kParkMapVersion);
    map[park_editing::kAreaWidthOffset] = 16;
    map[park_editing::kAreaLengthOffset] = 16;
    return map;
}

// A valid message of the rule (the "replay").
std::vector<uint8_t> valid_message(const inbound::MessageRule& rule, bool to_server)
{
    std::vector<uint8_t> body(std::max<size_t>(rule.min_size, rule.part_at), 0);
    for (size_t i = 0; i < rule.field_count; ++i) {
        const inbound::FieldRule& field = rule.fields[i];
        write_le(body, field.at, width_bytes(field.width), valid_value(field));
    }
    switch (rule.shape) {
    case inbound::Shape::kText:
        if (body.size() == rule.part_at) {
            body.push_back(0);
        }
        body.back() = 0;
        break;
    case inbound::Shape::kStructure:
        body.push_back(0x81); // (an integer named by short name 1, then the end)
        body.push_back(1);
        for (int i = 0; i < 4; ++i) {
            body.push_back(7);
        }
        body.push_back(0);
        break;
    case inbound::Shape::kNames:
        write_le(body, rule.count_at, 4, 2);
        body.resize(body.size() + 8, 0xAB);
        break;
    case inbound::Shape::kClientObjectUpdate:
    case inbound::Shape::kServerObjectUpdate:
        body.assign(to_server ? 6 : 1, 0); // (a clock and no fields / no skaters)
        break;
    case inbound::Shape::kFace: {
        body.resize(rule.part_at);
        const std::vector<uint8_t> face = valid_face();
        body.insert(body.end(), face.begin(), face.end());
        break;
    }
    case inbound::Shape::kParkMapData:
        body = valid_park_map();
        break;
    default:
        break;
    }
    if (rule.max_size != 0 && body.size() > rule.max_size) {
        body.resize(rule.max_size);
    }
    return body;
}

uint64_t g_messages = 0;
uint64_t g_accepted = 0;
uint64_t g_replays = 0;

// One message through the check as the game's dispatcher does it (a copy of exactly its size: ASan sees any read
// past it), and its readers when accepted.
void feed(MessageId id, bool to_server, const std::vector<uint8_t>& bytes, FakeGame& game)
{
    ++g_messages;
    const inbound::MessageRule* rule = inbound::find_rule(id, to_server);
    std::vector<uint8_t> body(bytes);
    game.to_server = to_server;
    const inbound::Lookups lookups = fake_lookups(&game);
    const inbound::Verdict verdict = inbound::check_message(rule, body, lookups);
    if (!rule) {
        expect(verdict.action == inbound::Action::kPass && body == bytes, "a message without a rule changed or dropped");
        return;
    }
    if (verdict.action != inbound::Action::kPass) {
        return;
    }
    ++g_accepted;
    check_accepted(*rule, to_server, body, game);
    run_readers(id, to_server, body, *rule);
}

void fuzz_messages(Random& random, uint64_t total)
{
    // replays of valid messages first (they must pass, unchanged)
    for (const inbound::MessageRule& rule : inbound::rules()) {
        for (const bool to_server : {false, true}) {
            if (inbound::find_rule(rule.id, to_server) != &rule) {
                continue;
            }
            FakeGame game{.to_server = to_server};
            const std::vector<uint8_t> valid = valid_message(rule, to_server);
            std::vector<uint8_t> body(valid);
            const inbound::Lookups lookups = fake_lookups(&game);
            const inbound::Verdict verdict = inbound::check_message(&rule, body, lookups);
            ++g_replays;
            const std::string where = "replay 0x" + std::to_string(static_cast<int>(rule.id));
            expect(verdict.action == inbound::Action::kPass && verdict.reason == inbound::Reason::kNone,
                   where + ": a valid message was not passed (" + inbound::reason_text(verdict.reason) + ")");
            expect(body == valid, where + ": a valid message was changed");
            run_readers(rule.id, to_server, body, rule);
        }
    }
    // then everything else, for every id and both receivers
    uint64_t done = 0;
    while (done < total) {
        for (uint32_t raw = 0; raw < 256 && done < total; ++raw) {
            const auto id = static_cast<MessageId>(raw);
            for (const bool to_server : {false, true}) {
                FakeGame game{.sender_player = random.below(8) != 0,
                              .sender_skater = random.below(8) != 0,
                              .local_player = random.below(8) != 0,
                              .sender_host = random.below(8) != 0};
                game.sender_skater = game.sender_skater && game.sender_player;
                const inbound::MessageRule* rule = inbound::find_rule(id, to_server);
                std::vector<uint8_t> bytes;
                const uint32_t how = random.below(4);
                if (rule && how != 0) {
                    bytes = valid_message(*rule, to_server);
                    if (how == 1) { // truncated
                        bytes.resize(random.below(static_cast<uint32_t>(bytes.size()) + 1));
                    } else if (how == 2) { // oversized
                        const uint32_t extra = random.below(64) + (random.below(8) == 0 ? 0x4400U : 0U);
                        for (uint32_t i = 0; i < extra; ++i) {
                            bytes.push_back(random.byte());
                        }
                    } else { // fields and bytes mutated
                        for (uint32_t m = random.below(4) + 1; m > 0; --m) {
                            if (rule->field_count != 0 && random.below(2) == 0) {
                                const inbound::FieldRule& field = rule->fields[random.below(rule->field_count)];
                                static constexpr std::array<uint32_t, 10> kEdges = {
                                    0, 1, 3, 4, 7, 8, 0x7F, 0x80, 0xFF, 0xFFFFFFFFU};
                                if (field.at + width_bytes(field.width) <= bytes.size()) {
                                    write_le(bytes, field.at, width_bytes(field.width), kEdges[random.below(static_cast<uint32_t>(kEdges.size()))]);
                                }
                            } else {
                                mutate(random, bytes);
                            }
                        }
                    }
                } else {
                    // random bytes, any size up to past the biggest stream piece
                    const uint32_t size = random.below(8) == 0 ? random.below(0x1400) : random.below(96);
                    bytes.resize(size);
                    for (uint8_t& byte : bytes) {
                        byte = random.byte();
                    }
                }
                feed(id, to_server, bytes, game);
                ++done;
            }
        }
    }
}

// --- the decompressors ---
uint64_t g_streams = 0;
uint64_t g_expanded = 0;

void expand_one(uint8_t method, const std::vector<uint8_t>& stream, size_t size)
{
    ++g_streams;
    // (exactly sized copies: ASan reports a byte read or written outside them)
    std::vector<uint8_t> in(stream);
    std::vector<uint8_t> out(size);
    if (net::expand_compressed(method, in, out)) {
        ++g_expanded;
    }
}

std::vector<uint8_t> rle_stream(Random& random, size_t* size)
{
    std::vector<uint8_t> stream;
    *size = 0;
    for (uint32_t parts = random.below(8) + 1; parts > 0; --parts) {
        if (random.below(2) == 0) {
            const uint32_t count = random.below(0x80);
            stream.push_back(static_cast<uint8_t>(count));
            for (uint32_t i = 0; i <= count; ++i) {
                stream.push_back(random.byte());
            }
            *size += count + 1;
        } else {
            const uint32_t count = random.below(0x80);
            stream.push_back(static_cast<uint8_t>(0x80 | count));
            stream.push_back(random.byte());
            *size += count + 2;
        }
    }
    return stream;
}

std::vector<uint8_t> lzss_stream(Random& random, size_t* size)
{
    std::vector<uint8_t> stream;
    *size = 0;
    for (uint32_t groups = random.below(6) + 1; groups > 0; --groups) {
        const uint8_t flags = random.byte();
        stream.push_back(flags);
        for (int bit = 0; bit < 8; ++bit) {
            if ((flags >> bit & 1U) != 0U) {
                stream.push_back(random.byte());
                *size += 1;
            } else {
                stream.push_back(random.byte());
                const uint8_t second = random.byte();
                stream.push_back(second);
                *size += (second & 0x0FU) + 3;
            }
        }
    }
    return stream;
}

void fuzz_streams(Random& random, uint64_t total)
{
    for (uint64_t n = 0; n < total; ++n) {
        const uint32_t method = random.below(5); // (0 and 4: unknown methods)
        size_t size = 0;
        std::vector<uint8_t> stream;
        if (method == 1) {
            stream = rle_stream(random, &size);
        } else if (method == 2) {
            stream = lzss_stream(random, &size);
        } else if (method == 3 && random.below(4) == 0) {
            std::vector<uint8_t> plain(random.below(600) + 1);
            for (uint8_t& byte : plain) {
                byte = static_cast<uint8_t>(random.below(4) == 0 ? random.byte() : 'a');
            }
            stream.resize(plain.size() + 256);
            const size_t packed = net::lzham::compress(plain.data(), plain.size(), stream.data(), stream.size());
            stream.resize(packed);
            size = plain.size();
            if (packed != 0) { // a valid stream expands to the same bytes
                std::vector<uint8_t> out(size);
                expect(net::expand_compressed(net::lzham::kMethod, stream, out) && out == plain,
                       "LZHAM: a valid stream didn't expand to its data");
            }
        } else {
            stream.resize(random.below(200));
            for (uint8_t& byte : stream) {
                byte = random.byte();
            }
            size = random.below(0x600);
        }
        const uint32_t how = random.below(4);
        if (how == 1) {
            mutate(random, stream);
        } else if (how == 2) {
            size = random.below(static_cast<uint32_t>(size) + 2);
        } else if (how == 3) {
            size += random.below(8);
        }
        expand_one(static_cast<uint8_t>(method), stream, size);
    }
    // valid run-length and LZSS streams expand exactly (a replay of each kind)
    for (int n = 0; n < 1000; ++n) {
        size_t size = 0;
        const std::vector<uint8_t> rle = rle_stream(random, &size);
        std::vector<uint8_t> out(size);
        expect(net::expand_compressed(1, rle, out), "run-length: a valid stream didn't expand");
        const std::vector<uint8_t> lzss = lzss_stream(random, &size);
        out.assign(size, 0);
        expect(net::expand_compressed(2, lzss, out), "LZSS: a valid stream didn't expand");
    }
}

void fuzz_structures(Random& random, uint64_t total)
{
    for (uint64_t n = 0; n < total; ++n) {
        std::vector<uint8_t> bytes;
        if (random.below(4) == 0) {
            bytes.resize(random.below(64));
            for (uint8_t& byte : bytes) {
                byte = random.byte();
            }
        } else {
            random_structure(random, bytes, 0);
            for (uint32_t m = random.below(3); m > 0; --m) {
                mutate(random, bytes);
            }
        }
        check_structure(bytes, "structure");
    }
}

// --- one case for each finding ---

inbound::Verdict run_case(MessageId id, bool to_server, std::vector<uint8_t>& body, FakeGame game = {})
{
    game.to_server = to_server;
    const inbound::Lookups lookups = fake_lookups(&game);
    return inbound::check_message(inbound::find_rule(id, to_server), body, lookups);
}

void finding(const char* name, MessageId id, bool to_server, std::vector<uint8_t> body, inbound::Action action,
             FakeGame game = {})
{
    const inbound::Verdict verdict = run_case(id, to_server, body, game);
    expect(verdict.action == action, std::string("finding '") + name + "': " + inbound::reason_text(verdict.reason));
}

std::vector<uint8_t> valid(MessageId id, bool to_server)
{
    const inbound::MessageRule* rule = inbound::find_rule(id, to_server);
    return rule ? valid_message(*rule, to_server) : std::vector<uint8_t>{};
}
std::vector<uint8_t> with(std::vector<uint8_t> body, size_t at, size_t count, uint32_t value)
{
    write_le(body, at, count, value);
    return body;
}

void unit_cases()
{
    using enum inbound::Action;
    // a skater's messages naming an object that isn't a skater (read as one: a wrong cast)
    finding("0x29 names no skater", MessageId::kPlayAnim, false, with(valid(MessageId::kPlayAnim, false), 1, 1, 9), kDrop);
    finding("0x37 sparks of no skater", MessageId::kSparksOn, false, {0x40}, kDrop);
    finding("0x2C flip of no skater", MessageId::kFlip, false, {0x7F, 1}, kDrop);
    // THUGPRO's values (TP-R8)
    {
        std::vector<uint8_t> body = with(valid(MessageId::kPlayAnim, false), 2, 4, 0xDEADBEEF);
        const inbound::Verdict verdict = run_case(MessageId::kPlayAnim, false, body);
        expect(verdict.action == kPass && read_le(body, 2, 4) == kDefaultAnim, "finding '0x29 unknown animation played as default'");
    }
    finding("0x77 unknown item details", MessageId::kCreateSpecialItem, false,
            with(valid(MessageId::kCreateSpecialItem, false), 0, 4, 0xBAD), kDrop);
    finding("0x78 destroy with params 0 (THUG2's) passes", MessageId::kDestroySpecialItem, false,
            with(valid(MessageId::kDestroySpecialItem, false), 0, 4, 0), kPass);
    finding("0x78 slot 2 (two slots: core::at past them)", MessageId::kDestroySpecialItem, false,
            with(valid(MessageId::kDestroySpecialItem, false), 9, 1, 2), kDrop);
    finding("0x77 slot -1", MessageId::kCreateSpecialItem, false,
            with(valid(MessageId::kCreateSpecialItem, false), 9, 1, 0xFF), kDrop);
    finding("0x33 unknown level leaves", MessageId::kSessionBrief, false,
            with(valid(MessageId::kSessionBrief, false), online::kSessionBriefLevelAt, 4, 0xBAD), kLeaveServer);
    {
        std::vector<uint8_t> body = with(valid(MessageId::kStartGame, false), 0, 4, 0xBAD);
        run_case(MessageId::kStartGame, false, body);
        expect(read_le(body, 0, 4) == kNetLobby, "finding '0x34 unknown game mode played as free skate'");
    }
    // teams: four at most, arrays of four indexed by them
    finding("0x33 five teams", MessageId::kSessionBrief, false, with(valid(MessageId::kSessionBrief, false), 0x14, 4, 5), kDrop);
    finding("0x34 teams -1", MessageId::kStartGame, false, with(valid(MessageId::kStartGame, false), 0x18, 4, 0xFFFFFFFF), kDrop);
    finding("0x69 nine teams", MessageId::kTeamCount, false, {9}, kDrop);
    finding("0x66 negative teams", MessageId::kTeamCountRequest, true, {0xFF}, kDrop);
    finding("0x67 team 4", MessageId::kJoinTeamRequest, true, {1, 4}, kDrop);
    finding("0x68 team -1", MessageId::kTeamChange, false, {1, 0xFF}, kDrop);
    finding("0x68 team 3 passes", MessageId::kTeamChange, false, {1, 3}, kPass);
    finding("0x71 flag of team 7", MessageId::kTookFlag, false, {1, 7}, kDrop);
    finding("0x71 without our player", MessageId::kTookFlag, false, {1, 1}, kDrop, {.local_player = false});
    finding("0x22 team 200", MessageId::kPlayerArrived, false, with(valid(MessageId::kPlayerArrived, false), 0x19, 1, 200), kDrop);
    // sizes the handlers read past
    finding("0x80 four bytes (written at 4..7)", MessageId::kCheatsCheck, false, {1, 2, 3, 4}, kDrop);
    finding("0x81 short", MessageId::kDigest, true, {1, 2, 3}, kDrop);
    finding("0x25 empty", MessageId::kReadyQuery, false, {}, kDrop);
    finding("0x7B empty", MessageId::kKeepAlive, false, {}, kDrop);
    finding("0x47 empty", MessageId::kJoinRefused, false, {}, kDrop);
    finding("0x8D short", MessageId::kEliminated, false, {1}, kDrop);
    finding("0x8D none (-1) passes", MessageId::kEliminated, false, {0xFF, 0xFF, 0xFF, 0xFF}, kPass);
    finding("0x7C text without its end", MessageId::kStatsChallenge, false, {'a', 'b', 'c'}, kDrop);
    finding("0x7D from no player", MessageId::kCdKeyAnswer, true, {'a', 0}, kDrop, {.sender_player = false});
    // objects of no player: a null player / skater read
    finding("0x3B names no player", MessageId::kTrickObjects, true, with(valid(MessageId::kTrickObjects, true), 0x0C, 4, 9), kDrop);
    finding("0x3B from an observer", MessageId::kTrickObjects, true, valid(MessageId::kTrickObjects, true), kDrop,
            {.sender_skater = false});
    finding("0x3B 0x201 names", MessageId::kTrickObjects, false, with(valid(MessageId::kTrickObjects, false), 0x14, 4, 0x201), kDrop);
    finding("0x3B more names than it holds", MessageId::kTrickObjects, false,
            with(valid(MessageId::kTrickObjects, false), 0x14, 4, 3), kDrop);
    finding("0x4B thief no player", MessageId::kTagStolen, false, with(valid(MessageId::kTagStolen, false), 4, 4, 8), kDrop);
    finding("0x99 tag of no player", MessageId::kPlaceTag, false, with(valid(MessageId::kPlaceTag, false), 0, 1, 7), kDrop);
    finding("0x84 hit by no player", MessageId::kHit, false, with(valid(MessageId::kHit, false), 0, 1, 6), kDrop);
    // (round LANFIX) 0x96 only names whom the next graffiti messages are for (their handlers look the player up): a
    // joiner gets it before it has the players' skaters - it passes; 0x9A for one not there is the handler's to skip
    finding("0x96 graffiti for a player not here yet passes", MessageId::kGraffitiPlayer, false, {7}, kPass);
    finding("0x96 empty", MessageId::kGraffitiPlayer, false, {}, kDrop);
    finding("0x43 driving bit ignored for the id", MessageId::kRanInto, false, with(valid(MessageId::kRanInto, false), 0, 1, 0x81), kPass);
    finding("0x6E goal of no player", MessageId::kGoalCompleted, false, with(valid(MessageId::kGoalCompleted, false), 0, 1, 5), kDrop);
    finding("0x6E unknown goal", MessageId::kGoalCompleted, false, with(valid(MessageId::kGoalCompleted, false), 4, 4, 0xBAD), kDrop);
    finding("0x6F report from an observer", MessageId::kGoalStarted, true, valid(MessageId::kGoalStarted, true), kDrop,
            {.sender_skater = false});
    finding("0x90 from no player", MessageId::kHuntItemPickedUp, true, {1, 0, 0, 0}, kDrop, {.sender_player = false, .sender_skater = false});
    finding("0x8F six placements", MessageId::kHuntPlacements, false, with(valid(MessageId::kHuntPlacements, false), 4, 4, 6), kDrop);
    finding("0x7E face from no skater", MessageId::kFaceTexture, true, {1, 2, 3}, kDrop, {.sender_skater = false});
    finding("0x7E face too big", MessageId::kFaceTexture, true, std::vector<uint8_t>(0x4499, 1), kDrop);
    finding("0x35 unknown sound table", MessageId::kTerrainSound, false, with(valid(MessageId::kTerrainSound, false), 6, 1, 200), kDrop);
    // scripts by name
    finding("0x49 unknown script", MessageId::kSpawnScript, false, with(valid(MessageId::kSpawnScript, false), 0, 4, 0xBAD), kDrop);
    finding("0x48 unknown script", MessageId::kRunScript, true, with(valid(MessageId::kRunScript, true), 0, 4, 0xBAD), kDrop);
    {
        std::vector<uint8_t> body = valid(MessageId::kRunScript, false);
        body[online::kRunScriptHeaderSize + 1] = kShortNames; // (the short name index one past its list)
        finding("0x48 parameters naming past the short names", MessageId::kRunScript, false, body, kDrop);
    }
    {
        std::vector<uint8_t> body = valid(MessageId::kRunScript, false);
        body.resize(online::kRunScriptHeaderSize);
        for (const uint8_t byte : {0x8C, 1, 6, 0xFF, 0xFF}) { // an array of 65535 vectors in five bytes
            body.push_back(byte);
        }
        finding("0x48 parameters: 65535 vectors in five bytes", MessageId::kRunScript, false, body, kDrop);
    }
    finding("0x48 parameters too long", MessageId::kRunScript, false,
            std::vector<uint8_t>(online::kRunScriptHeaderSize + online::kRunScriptParamsSize + 1, 0), kDrop);
    // object updates cut short (the handlers read a fixed 0x400-byte window)
    finding("0x23 host's update: eight skaters in one byte", MessageId::kObjectUpdates, false, {0xFF}, kDrop);
    finding("0x23 client's update: no clock", MessageId::kObjectUpdates, true, {1, 2}, kDrop);
    finding("0x23 client's update: fields past its end", MessageId::kObjectUpdates, true, {0, 0, 0, 0, 0xFF, 0x01}, kDrop);
    // the decompressors
    {
        std::vector<uint8_t> out(4);
        expect(!net::expand_compressed(1, std::vector<uint8_t>{0x7F, 1}, out), "finding 'RLE literal past the stream'");
        expect(!net::expand_compressed(1, std::vector<uint8_t>{0xFF, 1}, out), "finding 'RLE run past the output'");
        expect(!net::expand_compressed(2, std::vector<uint8_t>{0x00, 0x10}, out), "finding 'LZSS reference cut short'");
        expect(!net::expand_compressed(2, std::vector<uint8_t>{0x00, 0x00, 0x0F}, out), "finding 'LZSS bomb (18 bytes into 4)'");
        expect(!net::expand_compressed(3, std::vector<uint8_t>{1, 2, 3, 4, 5}, out), "finding 'LZHAM garbage'");
        expect(!net::expand_compressed(9, std::vector<uint8_t>{1, 2}, out), "finding 'unknown method'");
    }
}

// --- round FIX-DATA: numbers, faces, park maps, who may send them (wire/inbound_data.h) ---
uint32_t float_bits(float value) { return std::bit_cast<uint32_t>(value); }

// (FIX-DATA, the user's rule of 2026-12-07) A hostile input is refused whoever sends it: the checks take no peer kind
// (vanilla THUG2, THUGPRO, ours, a modified copy of ours - check_message is never told), so each hostile body is sent
// to both receivers that have a rule for it (from a client to the server, from the server - the host - to a client) and
// with the sender in each role (the player who chooses the game or not, a player with or without a skater).
void hostile(const char* name, MessageId id, const std::vector<uint8_t>& server_body)
{
    for (const bool to_server : {true, false}) {
        const inbound::MessageRule* rule = inbound::find_rule(id, to_server);
        if (rule == nullptr) {
            continue;
        }
        std::vector<uint8_t> body = server_body;
        if (!to_server && rule->shape == inbound::Shape::kFace) {
            body.insert(body.begin(), rule->part_at, uint8_t{1}); // (the client's copy: after the player's id)
        }
        for (const bool host : {true, false}) {
            for (const bool skater : {true, false}) {
                finding(name, id, to_server, body, inbound::Action::kDrop,
                        {.sender_skater = skater, .sender_host = host});
            }
        }
    }
}

void fix_data_cases()
{
    using enum inbound::Action;
    const float kInf = INFINITY;
    const float kNan = NAN;
    // RT-B-04: 0x41 animation speed - finite, within 0x29's own range (|speed| < 16)
    const std::vector<uint8_t> speed = valid(MessageId::kAnimSpeed, false);
    hostile("0x41 speed 1e20 (next_time never ends)", MessageId::kAnimSpeed, with(speed, 0, 4, float_bits(1e20F)));
    hostile("0x41 speed inf", MessageId::kAnimSpeed, with(speed, 0, 4, float_bits(kInf)));
    hostile("0x41 speed NaN", MessageId::kAnimSpeed, with(speed, 0, 4, float_bits(kNan)));
    hostile("0x41 speed -16.5", MessageId::kAnimSpeed, with(speed, 0, 4, float_bits(-16.5F)));
    finding("0x41 speed 1.25 passes", MessageId::kAnimSpeed, false, with(speed, 0, 4, float_bits(1.25F)), kPass);
    finding("0x41 speed -0.5 (a ladder down) passes", MessageId::kAnimSpeed, true, with(speed, 0, 4, float_bits(-0.5F)), kPass);
    // RT-B-02: 0x76 spin model - sine power and period as the scripts send them
    const std::vector<uint8_t> spin = valid(MessageId::kSpinModel, false);
    hostile("0x76 sine power INT_MAX (2^31 squarings a draw)", MessageId::kSpinModel, with(spin, 4, 4, 0x7FFFFFFF));
    hostile("0x76 sine power 33", MessageId::kSpinModel, with(spin, 4, 4, 33));
    finding("0x76 sine power 1 (Create-a-Trick's) passes", MessageId::kSpinModel, false, with(spin, 4, 4, 1), kPass);
    hostile("0x76 period -1", MessageId::kSpinModel, with(spin, 0, 4, 0xFFFFFFFF));
    hostile("0x76 period INT_MAX (24 days)", MessageId::kSpinModel, with(spin, 0, 4, 0x7FFFFFFF));
    finding("0x76 period 750 ms passes", MessageId::kSpinModel, false, with(spin, 0, 4, 750), kPass);
    // RT-B-07: a relayed skater message names the sender's own skater (server); a client takes any skater
    finding("0x76 about another player's skater (server)", MessageId::kSpinModel, true, with(spin, 12, 1, 2), kDrop);
    finding("0x76 about its own skater (server) passes", MessageId::kSpinModel, true, with(spin, 12, 1, 1), kPass);
    finding("0x76 relayed about skater 2 (client) passes", MessageId::kSpinModel, false, with(spin, 12, 1, 2), kPass);
    finding("0x29 plays on another player's skater (server)", MessageId::kPlayAnim, true,
            with(valid(MessageId::kPlayAnim, true), 1, 1, 3), kDrop);
    finding("0x77 item on another player's skater (server)", MessageId::kCreateSpecialItem, true,
            with(valid(MessageId::kCreateSpecialItem, true), 8, 1, 0), kDrop);
    finding("0x3E hides another player's geometry (server)", MessageId::kHideGeom, true,
            with(valid(MessageId::kHideGeom, true), 4, 1, 2), kDrop);
    // RT-B-01 / -03 / face points: 0x7E a CAS face
    const std::vector<uint8_t> face = valid(MessageId::kFaceTexture, true);
    finding("0x7E a CAS face passes (server)", MessageId::kFaceTexture, true, face, kPass);
    finding("0x7E a CAS face passes (client, after the id)", MessageId::kFaceTexture, false,
            valid(MessageId::kFaceTexture, false), kPass);
    hostile("0x7E format 0x80 (128 bits a texel)", MessageId::kFaceTexture, with(face, 0x10, 4, 0x80));
    hostile("0x7E format 0 (32-bit: not a face)", MessageId::kFaceTexture, with(face, 0x10, 4, 0));
    hostile("0x7E 3 x 1 texture", MessageId::kFaceTexture, with(with(face, 8, 4, 3), 12, 4, 1));
    hostile("0x7E image larger than its texture", MessageId::kFaceTexture, with(face, 0x18, 2, 256));
    hostile("0x7E all-zero image (no texture made)", MessageId::kFaceTexture, [&] { std::vector<uint8_t> body = face; std::fill_n(body.begin(), 0x20, uint8_t{0}); return body; }());
    hostile("0x7E an HD UI marker", MessageId::kFaceTexture, with(face, 0x14, 4, 0x48440004));
    const size_t points = face_skin_format::kPointsAt;
    hostile("0x7E nose x 200 (past the image)", MessageId::kFaceTexture, with(face, points + 0x10, 4, 200));
    hostile("0x7E left eye y -1", MessageId::kFaceTexture, with(face, points + 4, 4, 0xFFFFFFFF));
    hostile("0x7E has-colour 2 (not a bool)", MessageId::kFaceTexture, with(face, points + 0x20, 1, 2));
    hostile("0x7E colour NaN", MessageId::kFaceTexture, with(with(face, points + 0x20, 1, 1), points + 0x24, 4, float_bits(kNan)));
    hostile("0x7E colour 1e9", MessageId::kFaceTexture, with(with(face, points + 0x20, 1, 1), points + 0x28, 4, float_bits(1e9F)));
    finding("0x7E colour 30 / 0.5 / 0.5 passes", MessageId::kFaceTexture, true,
            with(with(with(with(face, points + 0x20, 1, 1), points + 0x24, 4, float_bits(30.0F)), points + 0x28, 4,
                           float_bits(0.5F)), points + 0x2C, 4, float_bits(0.5F)), kPass);
    auto with_overlay = [&](std::string_view name) {
        std::vector<uint8_t> body(face.begin(), face.begin() + static_cast<std::ptrdiff_t>(face_skin_format::kOverlayNameAt));
        body.insert(body.end(), name.begin(), name.end());
        body.push_back(0);
        return body;
    };
    hostile("0x7E overlay ..\\..\\x (out of images\\)", MessageId::kFaceTexture, with_overlay("..\\..\\x"));
    hostile("0x7E overlay ../x", MessageId::kFaceTexture, with_overlay("../x"));
    hostile("0x7E overlay C:\\x", MessageId::kFaceTexture, with_overlay("C:\\x"));
    hostile("0x7E overlay \\\\host\\share", MessageId::kFaceTexture, with_overlay("\\\\host\\share"));
    finding("0x7E overlay faces\\CS_NSN_Head_Blk_alpha passes", MessageId::kFaceTexture, true,
            with_overlay("faces\\CS_NSN_Head_Blk_alpha"), kPass);
    {
        std::vector<uint8_t> body(face.begin(), face.begin() + static_cast<std::ptrdiff_t>(face_skin_format::kOverlayNameAt));
        body.resize(body.size() + face_skin_format::kOverlayNameSize, 'a'); // (no NUL inside the field)
        hostile("0x7E overlay name without its end", MessageId::kFaceTexture, body);
    }
    // RT-B-05: 0x6C park map / 0x88 rails - from the player who chooses the game, a map the editor builds
    const std::vector<uint8_t> map = valid(MessageId::kParkMap, true);
    finding("0x6C a park map passes (server)", MessageId::kParkMap, true, map, kPass);
    finding("0x6C a park map passes (client)", MessageId::kParkMap, false, valid(MessageId::kParkMap, false), kPass);
    finding("0x6C from a player who doesn't choose the game", MessageId::kParkMap, true, map, kDrop, {.sender_host = false});
    finding("0x88 rails from a player who doesn't choose the game", MessageId::kRailsData, true,
            std::vector<uint8_t>(4402, 0), kDrop, {.sender_host = false});
    finding("0x88 rails from the player who does passes", MessageId::kRailsData, true, std::vector<uint8_t>(4402, 0), kPass);
    hostile("0x6C short map", MessageId::kParkMap, std::vector<uint8_t>(100, 0));
    hostile("0x6C area past the floor", MessageId::kParkMap, with(map, park_editing::kAreaXOffset, 1, 50));
    hostile("0x6C floor height 20", MessageId::kParkMap, with(map, park_editing::kParkMapHeaderSize + 7, 1, 20));
    hostile("0x6C 4000 pieces (past the map)", MessageId::kParkMap, with(map, park_editing::kPieceCountOffset, 2, 4000));
    {
        const size_t piece = park_editing::kParkMapRecordsStart;
        const std::vector<uint8_t> one = with(map, park_editing::kPieceCountOffset, 2, 1);
        hostile("0x6C a piece naming past Ed_Save_Map", MessageId::kParkMap,
                with(one, piece, 4, (5U << 18U) | (5U << 10U) | 999U));
        hostile("0x6C a piece at x 60 (past the floor)", MessageId::kParkMap,
                with(one, piece, 4, (5U << 18U) | (60U << 10U) | 3U));
        finding("0x6C a piece at (5, 5) passes", MessageId::kParkMap, false, with(one, piece, 4, (5U << 18U) | (5U << 10U) | 3U), kPass);
        const std::vector<uint8_t> gap = with(map, park_editing::kGapCountOffset, 2, 1);
        hostile("0x6C a gap end at z 200", MessageId::kParkMap, with(gap, piece + 4, 1, 200));
    }
    // numbers in positions, velocities, pushes
    hostile("0x83 projectile position NaN", MessageId::kProjectile, with(valid(MessageId::kProjectile, true), 4, 4, float_bits(kNan)));
    hostile("0x83 projectile velocity 1e30 (relayed)", MessageId::kProjectile, with(valid(MessageId::kProjectile, false), 0x14, 4, float_bits(1e30F)));
    hostile("0x83 projectile scale inf", MessageId::kProjectile, with(valid(MessageId::kProjectile, true), 0x30, 4, float_bits(kInf)));
    finding("0x83 projectile at (1200, 40, -3000) passes", MessageId::kProjectile, true,
            with(with(valid(MessageId::kProjectile, true), 4, 4, float_bits(1200.0F)), 0xC, 4, float_bits(-3000.0F)), kPass);
    finding("0x43 push inf", MessageId::kRanInto, false, with(valid(MessageId::kRanInto, false), 8, 4, float_bits(kInf)), kDrop);
    hostile("0x99 tag end NaN", MessageId::kPlaceTag, with(valid(MessageId::kPlaceTag, false), 0x14, 4, float_bits(kNan)));
    hostile("0x99 tag start 1e30 (to the server)", MessageId::kPlaceTag, with(valid(MessageId::kPlaceTag, true), 4, 4, float_bits(1e30F)));
    finding("0x8F placement NaN", MessageId::kHuntPlacements, true,
            with(valid(MessageId::kHuntPlacements, true), 0, 4, float_bits(kNan)), kDrop);
    finding("0x8F placements: the fifth's w inf", MessageId::kHuntPlacements, false,
            with(valid(MessageId::kHuntPlacements, false), 8 + (19 * 4), 4, float_bits(kInf)), kDrop);
}

// --- the table's own consistency ---
void table_checks()
{
    for (const inbound::MessageRule& rule : inbound::rules()) {
        const std::string where = "rule 0x" + std::to_string(static_cast<int>(rule.id));
        expect(rule.max_size == 0 || rule.max_size >= rule.min_size, where + ": maximum below minimum");
        expect(rule.field_count <= inbound::kMaxFields, where + ": too many fields");
        for (size_t i = 0; i < rule.field_count; ++i) {
            expect(rule.fields[i].at + width_bytes(rule.fields[i].width) <= rule.min_size, where + ": a field past the minimum size");
        }
        if (rule.shape == inbound::Shape::kNames) {
            expect(rule.count_at + 4U <= rule.min_size && rule.part_at <= rule.min_size, where + ": names' count past the minimum size");
        }
        if (rule.shape == inbound::Shape::kStructure || rule.shape == inbound::Shape::kText ||
            rule.shape == inbound::Shape::kFace) {
            expect(rule.part_at <= rule.min_size, where + ": its part starts past the minimum size");
        }
        expect(rule.floats_at + (size_t{rule.float_count} * 4) <= rule.min_size, where + ": its floats past the minimum size");
        // one rule a message and receiver
        for (const bool to_server : {false, true}) {
            if (rule.receiver == inbound::Receiver::kBoth ||
                (rule.receiver == inbound::Receiver::kServer) == to_server) {
                expect(inbound::find_rule(rule.id, to_server) == &rule, where + ": shadowed by another rule");
            }
        }
    }
}

} // namespace

int main(int argc, char** argv)
{
    tests::no_error_dialogs();
    const uint64_t messages = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 4000000;
    const uint64_t seed = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 0x7468756732ULL;
    Random random{.state = seed | 1U};
    table_checks();
    unit_cases();
    fix_data_cases();
    fuzz_messages(random, messages);
    fuzz_streams(random, messages / 16);
    fuzz_structures(random, messages / 8);
#if defined(__SANITIZE_ADDRESS__)
    const char* sanitizer = "AddressSanitizer on";
#else
    const char* sanitizer = "no sanitizer";
#endif
    std::printf("netin check (%s, seed %llu): %zu rules; %llu messages over ids 0-255 x server / client (%llu accepted, "
                "their readers run), %llu replays of valid messages; %llu compressed streams (%llu expanded); %llu "
                "structures; %d failures\n",
                sanitizer, static_cast<unsigned long long>(seed), inbound::rules().size(),
                static_cast<unsigned long long>(g_messages), static_cast<unsigned long long>(g_accepted),
                static_cast<unsigned long long>(g_replays), static_cast<unsigned long long>(g_streams),
                static_cast<unsigned long long>(g_expanded), static_cast<unsigned long long>(g_structures), g_failures);
    return g_failures == 0 ? 0 : 1;
}
