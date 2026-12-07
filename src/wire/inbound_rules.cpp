// NOT ORIGINAL - the received game messages' rules. See inbound_rules.h.

#include "wire/inbound_rules.h"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>

#include "base/core/checked_index.h"
#include "formats/face_skin_format.h"
#include "formats/park_map_format.h"
#include "formats/struct_buffer_format.h"
#include "wire/inbound_data.h"
#include "wire/gamenet_messages.h"
#include "wire/object_updates.h"
#include "wire/play_messages.h"
#include "wire/skater_messages.h"

namespace online::inbound {

namespace {

// --- the rules' pieces ---

constexpr FieldRule range(uint16_t at, Width width, int32_t lo, int32_t hi)
{
    return {.at = at, .width = width, .check = Check::kRange, .lo = lo, .hi = hi};
}
constexpr FieldRule is(uint16_t at, Width width, Check check, uint32_t replacement = 0)
{
    return {.at = at, .width = width, .check = check, .replacement = replacement};
}

// The values THUG2's handlers index by (gamenet_manager / score_list: four teams, team counts 0 - 4).
constexpr int32_t kLastTeam = 3;
constexpr int32_t kMostTeams = 4;
constexpr int32_t kMostHuntPlacements = kHuntPlacements;

// The THUGPRO values THUG2 lacks are played as these (TP-R8: THUGPRO's own choices; see net_guards.h).
constexpr uint32_t kDefaultAnim = 0x1CA1FF20; // default
constexpr uint32_t kNetLobby = 0x1C471C60;    // netlobby (free skate)

// Sizes of the messages the formats have no constant for (the handlers' reads).
constexpr uint16_t kWord = 4;
constexpr uint16_t kDigestSize = 8;         // 0x80 / 0x81: two words
constexpr uint16_t kRunScriptMax = kRunScriptHeaderSize + kRunScriptParamsSize;
constexpr uint16_t kJoinRequestMax = kJoinInfoHeaderSize + kAppearanceSize;
constexpr uint16_t kTrickObjectsPlayerAt = 0x0C;
constexpr uint16_t kTrickObjectsCountAt = 0x14;
constexpr uint16_t kObservedTrickObjectsCountAt = 0x08;
constexpr uint16_t kSessionBriefTeamsAt = 0x14;
constexpr uint16_t kStartGameTeamsAt = 0x18;
constexpr uint16_t kPlayerArrivedAppearanceAt = kPlayerArrivedHeaderSize;
constexpr uint16_t kPlayerArrivedTeamAt = 0x19;
constexpr uint16_t kSpinModelObjectAt = 12;
constexpr uint16_t kItemObjectAt = 8;
constexpr uint16_t kItemSlotAt = 9;
constexpr uint16_t kWordObjectAt = 4; // 0x3E / 0x41: a word, then the object id
constexpr uint16_t kTerrainSoundTableAt = 6;
constexpr uint16_t kTagStolenThiefAt = 4;
constexpr uint16_t kTagStolenVictimAt = 8;
constexpr uint16_t kHuntCountAt = 4;
constexpr uint16_t kStatsTextMax = 0x100;
constexpr uint16_t kFaceTextureMax = 0x4498; // (the face the server keeps and streams on: at most 0x4499 with the id)
// (FIX-DATA)
constexpr uint16_t kFaceMin = face_skin_format::kMinFaceBytes;
static_assert(kFaceTextureMax == face_skin_format::kMaxFaceBytes);
constexpr uint16_t kParkMapMin = park_editing::kParkMapBytes;
constexpr uint16_t kSpinPeriodAt = 0;
constexpr uint16_t kSpinPowerAt = 4;
constexpr int32_t kLongestSpinMs = 10000;
constexpr int32_t kMostSinePower = 32;
constexpr float kMostAnimSpeed = 16.0F;
constexpr uint16_t kRanIntoPushAt = 4;
constexpr uint16_t kProjectileMotionAt = 4; // the position and the velocity
constexpr uint8_t kProjectileMotionFloats = 8;
constexpr uint16_t kProjectileScaleAt = 0x30;
constexpr uint16_t kHuntPositionsAt = 8;
constexpr uint16_t kPlaceTagEndsAt = 4;

using enum MessageId;
using enum Receiver;
using enum Width;
using enum Check;

// The table (the layouts: wire/skater_messages.h, play_messages.h, gamenet_messages.h, skate_net_messages.h; the
// handlers: the comments there and docs/thugpro-online.md). Fields are listed in the order they are checked.
constexpr auto kRules = std::to_array<MessageRule>({
    // --- a skater's state, relayed (skate_net_relay.cpp handle_skater_messages, on_sparks_msg, handle_skater_channel):
    // the object id must be a skater's - the handlers read the object as one
    // (FIX-DATA: kSendersSkater - on the server the object must be the sender's own skater: the server relays these
    // to every player, and one naming another player's skater played on it, RT-B-07)
    {.id = kPlayAnim, .min_size = kPlayAnimSize, .field_count = 2,
     .fields = {is(1, kI8, kSendersSkater), is(kPlayAnimAnimAt, kU32, kAnimation, kDefaultAnim)}},
    {.id = kBoardRotated, .min_size = 2, .field_count = 1, .fields = {is(0, kI8, kSendersSkater)}},
    {.id = kWobbleTarget, .min_size = 2, .field_count = 1, .fields = {is(0, kI8, kSendersSkater)}},
    {.id = kFlip, .min_size = 2, .field_count = 1, .fields = {is(0, kI8, kSendersSkater)}},
    {.id = kWobbleDetails, .min_size = 2, .field_count = 1, .fields = {is(1, kI8, kSendersSkater)}},
    {.id = kLoopType, .min_size = 2, .field_count = 1, .fields = {is(0, kI8, kSendersSkater)}},
    {.id = kHideGeom, .min_size = kHideGeomSize, .field_count = 1, .fields = {is(kWordObjectAt, kI8, kSendersSkater)}},
    // (0x41 animation speed, 0x76 spin model: FIX-DATA's block below)
    // (the slot indexes the skater's two item slots; 0x78's params aren't read - THUG2 never filled them, and ours
    // send 0 - so only 0x77's are checked, TP-R8; THUGPRO's own hook checks 0x78's too)
    {.id = kCreateSpecialItem, .min_size = kSpecialItemSize, .field_count = 3,
     .fields = {is(kSpecialItemParamsAt, kU32, kStructure), is(kItemObjectAt, kI8, kSendersSkater),
                range(kItemSlotAt, kI8, 0, kSpecialItemSlots - 1)}},
    {.id = kDestroySpecialItem, .min_size = kSpecialItemSize, .field_count = 2,
     .fields = {is(kItemObjectAt, kI8, kSendersSkater), range(kItemSlotAt, kI8, 0, kSpecialItemSlots - 1)}},
    {.id = kCancelSpins, .min_size = 1, .field_count = 1, .fields = {is(0, kI8, kSendersSkater)}},
    {.id = kSparksOn, .min_size = 1, .field_count = 1, .fields = {is(0, kI8, kSendersSkater)}},
    {.id = kSparksOff, .min_size = 1, .field_count = 1, .fields = {is(0, kI8, kSendersSkater)}},
    {.id = kBoardVehicle, .min_size = kBoardVehicleSize, .field_count = 1, .fields = {is(0, kI8, kSendersSkater)}},
    {.id = kTerrainSound, .min_size = kTerrainSoundSize, .field_count = 1,
     .fields = {is(kTerrainSoundTableAt, kU8, kSoundTable)}},
    {.id = kTerrainSoundB, .min_size = kTerrainSoundSize, .field_count = 1,
     .fields = {is(kTerrainSoundTableAt, kU8, kSoundTable)}},
    // (a skater hit / run into: the other player's skater is read - state_history.cpp)
    {.id = kHit, .min_size = kHitSize, .field_count = 1, .fields = {is(0, kI8, kPlayer)}},
    {.id = kRanInto, .min_size = kRanIntoSize, .field_count = 1, .fields = {is(0, kId7, kPlayer)},
     .floats_at = kRanIntoPushAt, .float_count = 4}, // (FIX-DATA: the push)

    // --- scripts run by name (the client's handle_run_script_now / on_remote_script_msg; the server relays them)
    {.id = kRunScript, .min_size = kRunScriptHeaderSize, .max_size = kRunScriptMax, .shape = Shape::kStructure,
     .part_at = kRunScriptHeaderSize, .field_count = 1, .fields = {is(0, kU32, kScript)}},
    {.id = kSpawnScript, .min_size = kSpawnScriptSize, .field_count = 1, .fields = {is(0, kU32, kScript)}},

    // --- the session (gamenet_*.cpp)
    {.id = kSessionBrief, .receiver = kClient, .min_size = kSessionBriefSize, .field_count = 3,
     .fields = {is(kSessionBriefLevelAt, kU32, kLevel), is(kSessionBriefGameTypeAt, kU32, kGameMode, kNetLobby),
                range(kSessionBriefTeamsAt, kU32, 0, kMostTeams)}},
    {.id = kStartGame, .receiver = kClient, .min_size = kStartGameSize, .field_count = 2,
     .fields = {is(kStartGameTypeAt, kU32, kGameMode, kNetLobby), range(kStartGameTeamsAt, kU32, 0, kMostTeams)}},
    {.id = kLevelSwitch, .receiver = kClient, .min_size = kLevelSwitchSize, .field_count = 1,
     .fields = {is(kLevelSwitchLevelAt, kU32, kLevel)}},
    {.id = kPlayerArrived, .receiver = kClient, .min_size = kPlayerArrivedHeaderSize, .shape = Shape::kStructure,
     .part_at = kPlayerArrivedAppearanceAt, .field_count = 1, .fields = {range(kPlayerArrivedTeamAt, kI8, 0, kLastTeam)}},
    {.id = kJoinRequest, .receiver = kServer, .min_size = kJoinInfoHeaderSize, .max_size = kJoinRequestMax,
     .shape = Shape::kStructure, .part_at = kJoinInfoHeaderSize},
    {.id = kReadyQuery, .min_size = kWord},
    {.id = kReadyResponse, .min_size = kWord},
    {.id = kKeepAlive, .receiver = kClient, .min_size = 1},
    {.id = kJoinRefused, .receiver = kClient, .min_size = 1},
    // (the stats challenge and its answer: texts for the stats service, short - GameSpy's own limits behind them)
    {.id = kStatsChallenge, .receiver = kClient, .min_size = 1, .max_size = kStatsTextMax, .shape = Shape::kText},
    {.id = kCdKeyAnswer, .receiver = kServer, .min_size = 1, .max_size = kStatsTextMax, .shape = Shape::kText,
     .needs = kNeedsSenderPlayer},
    {.id = kCheatsCheck, .receiver = kClient, .min_size = kDigestSize},
    {.id = kDigest, .receiver = kServer, .min_size = kDigestSize, .needs = kNeedsSenderPlayer},
    {.id = kRequestGameData, .receiver = kServer, .min_size = kLevelSwitchSize, .needs = kNeedsSenderPlayer},
    // (0x7E face texture: FIX-DATA's block below)
    {.id = kRiderReady, .receiver = kServer, .needs = kNeedsSenderSkater},
    // (the server's handlers of a player's scores, graffiti and projectiles read its skater)
    {.id = kLandedScore, .receiver = kServer, .min_size = kPointsSize, .needs = kNeedsSenderSkater},
    {.id = kBestCombo, .receiver = kServer, .min_size = kPointsSize, .needs = kNeedsSenderSkater},
    {.id = kProjectile, .receiver = kServer, .min_size = kProjectileSize, .needs = kNeedsSenderSkater,
     .field_count = 1, .fields = {frange(kProjectileScaleAt, -kWorldLimit, kWorldLimit)},
     .floats_at = kProjectileMotionAt, .float_count = kProjectileMotionFloats}, // (FIX-DATA: the numbers)
    {.id = kGraffitiTexture, .receiver = kServer, .needs = kNeedsSenderSkater},
    {.id = kGraffitiPalette, .receiver = kServer, .needs = kNeedsSenderSkater},
    {.id = kObjectUpdates, .receiver = kServer, .shape = Shape::kClientObjectUpdate},
    {.id = kObjectUpdates, .receiver = kClient, .shape = Shape::kServerObjectUpdate},

    // --- teams (four at most: the handlers index arrays of four by them)
    {.id = kTeamCount, .receiver = kClient, .min_size = 1, .field_count = 1, .fields = {range(0, kI8, 0, kMostTeams)}},
    {.id = kTeamCountRequest, .receiver = kServer, .min_size = 1, .field_count = 1,
     .fields = {range(0, kI8, 0, kMostTeams)}},
    {.id = kJoinTeamRequest, .receiver = kServer, .min_size = 2, .field_count = 1,
     .fields = {range(1, kI8, 0, kLastTeam)}},
    {.id = kTeamChange, .receiver = kClient, .min_size = 2, .field_count = 1, .fields = {range(1, kI8, 0, kLastTeam)}},
    // (capture the flag: the player, the flag's team - the handlers change our own player)
    {.id = kTookFlag, .receiver = kClient, .min_size = 2, .needs = kNeedsLocalPlayer, .field_count = 1,
     .fields = {range(1, kI8, 0, kLastTeam)}},
    {.id = kCapturedFlag, .receiver = kClient, .min_size = 2, .needs = kNeedsLocalPlayer, .field_count = 1,
     .fields = {range(1, kI8, 0, kLastTeam)}},
    {.id = kTeamConverted, .receiver = kClient, .min_size = 2, .needs = kNeedsLocalPlayer, .field_count = 1,
     .fields = {range(1, kI8, 0, kLastTeam)}},
    {.id = kTeamTagged, .receiver = kClient, .min_size = 1},
    {.id = kFcfsNotice, .receiver = kClient, .min_size = kWord, .needs = kNeedsLocalPlayer},

    // --- goals and modes
    {.id = kGoalCompleted, .receiver = kClient, .min_size = kGoalMessageSize, .field_count = 2,
     .fields = {is(0, kI8, kPlayer), is(kWord, kU32, kGoal)}},
    {.id = kGoalStarted, .receiver = kClient, .min_size = kGoalMessageSize, .field_count = 2,
     .fields = {is(0, kI8, kPlayer), is(kWord, kU32, kGoal)}},
    {.id = kGoalCompleted, .receiver = kServer, .min_size = kGoalMessageSize, .needs = kNeedsSenderSkater},
    {.id = kGoalStarted, .receiver = kServer, .min_size = kGoalMessageSize, .needs = kNeedsSenderSkater},
    {.id = kEliminated, .receiver = kClient, .min_size = kWord, .field_count = 1, .fields = {is(0, kI32, kPlayerOrNone)}},
    {.id = kHuntItemPickedUp, .receiver = kServer, .min_size = kWord, .needs = kNeedsSenderSkater},
    {.id = kHuntPlacements, .receiver = kClient, .min_size = kHuntPlacementsSize, .field_count = 2,
     .fields = {is(0, kI8, kPlayer), range(kHuntCountAt, kI32, 0, kMostHuntPlacements)},
     .floats_at = kHuntPositionsAt, .float_count = kMostHuntPlacements * 4}, // (FIX-DATA: the positions)
    {.id = kHuntPlacements, .receiver = kServer, .min_size = kHuntPlacementSize, .needs = kNeedsSenderSkater,
     .floats_at = 0, .float_count = 4}, // (FIX-DATA: the position)

    // --- graffiti and scores: the player's object id indexes the per-player tables (eight)
    {.id = kTrickObjects, .receiver = kServer, .min_size = kTrickObjectsHeaderSize, .shape = Shape::kNames,
     .part_at = kTrickObjectsHeaderSize, .count_at = kTrickObjectsCountAt, .part_limit = kMaxTrickObjects,
     .needs = kNeedsSenderSkater, .field_count = 1, .fields = {is(kTrickObjectsPlayerAt, kI32, kPlayer)}},
    {.id = kTrickObjects, .receiver = kClient, .min_size = kTrickObjectsHeaderSize, .shape = Shape::kNames,
     .part_at = kTrickObjectsHeaderSize, .count_at = kTrickObjectsCountAt, .part_limit = kMaxTrickObjects,
     .field_count = 1, .fields = {is(kTrickObjectsPlayerAt, kI32, kPlayer)}},
    {.id = kObservedTrickObjects, .receiver = kClient, .min_size = kObservedTrickObjectsHeaderSize,
     .shape = Shape::kNames, .part_at = kObservedTrickObjectsHeaderSize, .count_at = kObservedTrickObjectsCountAt,
     .part_limit = kMaxTrickObjects},
    {.id = kTagStolen, .receiver = kClient, .min_size = kTagStolenSize, .field_count = 2,
     .fields = {is(kTagStolenThiefAt, kI32, kPlayer), is(kTagStolenVictimAt, kI32, kPlayer)}},
    {.id = kPlaceTag, .receiver = kClient, .min_size = kPlaceTagSize, .field_count = 1,
     .fields = {is(0, kI8, kPlayer)}, .floats_at = kPlaceTagEndsAt, .float_count = 8}, // (FIX-DATA: start, end)
    // (0x96 only names the player the next 0x97 / 0x98 / 0x9A are for - remembered, nothing read through it; those
    // look the player and its skater up and skip one not there. Round LANFIX: no player check here - a host sends
    // every player's tag to a joiner before the joiner has those players' skaters, and dropping it aimed the tag
    // that followed at the previously named player.)
    {.id = kGraffitiPlayer, .receiver = kClient, .min_size = 1},
    {.id = kGraffitiParts, .receiver = kServer, .min_size = kWord, .needs = kNeedsSenderSkater},
    {.id = kGraffitiParts, .receiver = kClient, .min_size = kWord},

    // --- FIX-DATA: numbers, images, park maps and who may send them (wire/inbound_data.h)
    // 0x41 animation speed (BlendChannel::set_speed's): every animation speed the game sends fits 0x29's encoding
    // (x 4096 in 16 bits: below 16); a walker's ladder speed is a ratio near 1. Beyond it AnimTimeline::next_time's
    // wrap loop never ends (RT-B-04).
    {.id = kAnimSpeed, .min_size = kAnimSpeedSize, .field_count = 2,
     .fields = {is(kWordObjectAt, kI8, kSendersSkater), frange(0, -kMostAnimSpeed, kMostAnimSpeed)}},
    // 0x76 spin model (RotateDisplay's): the scripts' SinePower is 0 or 1 (THUG2's, THUGPRO's); objects::bearing
    // squares the sine power - 1 times every draw (2^31 for INT_MAX, RT-B-02) - 32 is already past a float's
    // precision. The period: the longest a sender makes is 3 s (Create-a-Trick's timeline).
    {.id = kSpinModel, .min_size = kSpinModelSize, .field_count = 3,
     .fields = {is(kSpinModelObjectAt, kI8, kSendersSkater), range(kSpinPeriodAt, kI32, 0, kLongestSpinMs),
                range(kSpinPowerAt, kI32, -kMostSinePower, kMostSinePower)}},
    // 0x7E face texture: the face a CAS face (formats/face_skin_format.h - the image's format and sizes, the points
    // inside it, the overlay a name under images\; RT-B-01 / -03 and the face points)
    {.id = kFaceTexture, .receiver = kServer, .min_size = kFaceMin, .max_size = kFaceTextureMax, .shape = Shape::kFace,
     .needs = kNeedsSenderSkater},
    {.id = kFaceTexture, .receiver = kClient, .min_size = kFaceMin + 1, .max_size = kFaceTextureMax + 1,
     .shape = Shape::kFace, .part_at = 1},
    // 0x6C park map / 0x88 rails: the server takes them only from the player who chooses the game (they come before
    // its level change 0x62 for the created park - FCFSRequestChangeLevel), and a map only one the editor can build
    // (RT-B-05); a client takes the map from the server, checked the same.
    {.id = kParkMap, .receiver = kServer, .min_size = kParkMapMin, .shape = Shape::kParkMapData,
     .needs = kNeedsSenderHost},
    {.id = kParkMap, .receiver = kClient, .min_size = kParkMapMin, .shape = Shape::kParkMapData},
    {.id = kRailsData, .receiver = kServer, .needs = kNeedsSenderHost},
    // 0x83 projectile / 0x99 place tag: a client's, relayed by the server (the client side's rows above)
    {.id = kProjectile, .receiver = kClient, .min_size = kProjectileSize, .field_count = 1,
     .fields = {frange(kProjectileScaleAt, -kWorldLimit, kWorldLimit)}, .floats_at = kProjectileMotionAt,
     .float_count = kProjectileMotionFloats},
    {.id = kPlaceTag, .receiver = kServer, .min_size = kPlaceTagSize, .floats_at = kPlaceTagEndsAt, .float_count = 8},
});

// --- reading the fields ---

uint32_t read_le(std::span<const uint8_t> bytes, size_t at, size_t count)
{
    uint32_t value = 0;
    for (size_t i = count; i-- > 0;) {
        value = (value << 8U) | core::at(bytes, at + i);
    }
    return value;
}

size_t width_bytes(Width width)
{
    switch (width) {
    case kU8:
    case kI8:
    case kId7:
        return 1;
    case kU16:
        return 2;
    case kU32:
    case kI32:
    case kF32:
        return 4;
    }
    return 4;
}

// The field as its handlers read it: signed widths sign-extended.
int64_t field_value(std::span<const uint8_t> body, const FieldRule& field)
{
    const uint32_t raw = read_le(body, field.at, width_bytes(field.width));
    switch (field.width) {
    case kI8:
        return static_cast<int8_t>(raw);
    case kId7:
        return static_cast<int64_t>(raw & 0x7FU);
    case kI32:
        return static_cast<int32_t>(raw);
    default:
        return raw;
    }
}

void write_u32(std::span<uint8_t> body, size_t at, uint32_t value)
{
    for (size_t i = 0; i < 4; ++i) {
        core::at(body, at + i) = static_cast<uint8_t>(value >> (8U * i));
    }
}

bool call(bool (*lookup)(void*, uint32_t), void* user, uint32_t value) { return lookup && lookup(user, value); }
bool call_id(bool (*lookup)(void*, int32_t), void* user, int64_t value)
{
    return lookup && value >= INT32_MIN && value <= INT32_MAX && lookup(user, static_cast<int32_t>(value));
}

Verdict drop(Reason reason, uint32_t value) { return {.action = Action::kDrop, .reason = reason, .value = value}; }

// --- the object updates' bit stream (wire/object_updates.h; read as util::PackedBitBuffer does: little-endian
// words, low bits first - the same as bytes, low bits first) ---

class BitWalk {
public:
    explicit BitWalk(std::span<const uint8_t> bytes) : bytes_(bytes) {}
    [[nodiscard]] bool ok() const { return ok_; }
    [[nodiscard]] int used() const { return used_; }
    uint32_t read(int count)
    {
        uint32_t value = 0;
        for (int i = 0; i < count; ++i) {
            const auto bit = static_cast<size_t>(used_);
            if (bit / 8 >= bytes_.size()) {
                ok_ = false;
                return 0;
            }
            value |= ((core::at(bytes_, bit / 8) >> (bit % 8)) & 1U) << i;
            ++used_;
        }
        return value;
    }
    void skip(int count)
    {
        used_ += count;
        if (static_cast<size_t>(used_) > bytes_.size() * 8) {
            ok_ = false;
        }
    }

private:
    std::span<const uint8_t> bytes_;
    int used_ = 0;
    bool ok_ = true;
};

constexpr int kStateBits = 4 + kObjectUpdateValue7cBits + 1 + 1;
constexpr int kSkaterMaskBits = 8;

// One skater's fields after their flags.
void skip_fields(BitWalk& walk)
{
    const uint32_t flags = walk.read(kObjectUpdateFieldBits);
    for (int field = 0; field < kObjectUpdatePoseFields; ++field) {
        if ((flags & (1U << field)) != 0U) {
            walk.skip(kObjectUpdatePoseBits);
        }
    }
    if ((flags & kObjectUpdateHasState) != 0U) {
        walk.skip(kStateBits);
    }
    if ((flags & kObjectUpdateHasControls) != 0U) {
        walk.skip(kObjectUpdateControlsFieldBits);
    }
    if ((flags & kObjectUpdateHasWord) != 0U) {
        walk.skip(kObjectUpdateWordBits);
    }
}

} // namespace

int object_update_bits(std::span<const uint8_t> body, bool from_client)
{
    BitWalk walk(body.first(std::min(body.size(), static_cast<size_t>(kObjectUpdateBytes))));
    if (from_client) {
        walk.skip(kObjectUpdateClockBits);
        skip_fields(walk);
    } else {
        const uint32_t present = walk.read(kSkaterMaskBits);
        for (int skater = 0; skater < kSkaterMaskBits && walk.ok(); ++skater) {
            if ((present & (1U << skater)) != 0U) {
                walk.skip(kObjectUpdateTimeBits);
                skip_fields(walk);
            }
        }
    }
    return walk.ok() ? walk.used() : -1;
}

std::span<const MessageRule> rules() { return kRules; }

const MessageRule* find_rule(MessageId id, bool to_server)
{
    for (const MessageRule& rule : kRules) {
        if (rule.id == id &&
            (rule.receiver == Receiver::kBoth || (rule.receiver == Receiver::kServer) == to_server)) {
            return &rule;
        }
    }
    return nullptr;
}

const char* reason_text(Reason reason)
{
    switch (reason) {
    case Reason::kNone:
        return "fine";
    case Reason::kTooShort:
        return "too short for its handlers, length";
    case Reason::kTooLong:
        return "longer than its handlers take, length";
    case Reason::kBadText:
        return "a text that doesn't end inside it, length";
    case Reason::kBadStructure:
        return "damaged structure data, at";
    case Reason::kBadNames:
        return "more names than it holds, count";
    case Reason::kBadObjectUpdate:
        return "an object update cut short, length";
    case Reason::kNoSender:
        return "from a connection that isn't a player's, length";
    case Reason::kNoSenderSkater:
        return "from a player without a skater, length";
    case Reason::kNoLocalPlayer:
        return "for a player we haven't got, length";
    case Reason::kOutOfRange:
        return "a value out of range:";
    case Reason::kNoSkater:
        return "names no skater in the game:";
    case Reason::kNoPlayer:
        return "names no player in the game:";
    case Reason::kNoStructure:
        return "names a structure that doesn't exist:";
    case Reason::kNoScript:
        return "names a script that doesn't exist:";
    case Reason::kNoGoal:
        return "names a goal that doesn't exist:";
    case Reason::kNoSoundTable:
        return "names a sound table that doesn't exist:";
    case Reason::kNoLevel:
        return "names a level we haven't, leaving the server: load script";
    case Reason::kRewroteAnimation:
        return "names an animation that isn't loaded, played as default:";
    case Reason::kRewroteGameMode:
        return "names a game mode we haven't, played as free skate:";
    case Reason::kNotFinite:
        return "a number that isn't finite, bits";
    case Reason::kNotSendersSkater:
        return "about a skater that isn't the sender's:";
    case Reason::kNotHost:
        return "from a player who doesn't choose the game, length";
    case Reason::kBadFace:
        return "a face that isn't a CAS face (formats/face_skin_format.h problem)";
    case Reason::kBadParkMap:
        return "a park map the editor can't build (park_map_problem)";
    }
    return "?";
}

Verdict check_message(const MessageRule* rule, std::span<uint8_t> body, const Lookups& lookups)
{
    if (!rule) {
        return {};
    }
    const auto size = static_cast<uint32_t>(body.size());
    if (size < rule->min_size) {
        return drop(Reason::kTooShort, size);
    }
    if (rule->max_size != 0 && size > rule->max_size) {
        return drop(Reason::kTooLong, size);
    }
    // (every field lies inside min_size: the table test checks that)
    for (size_t i = 0; i < rule->field_count; ++i) {
        const FieldRule& field = core::at(rule->fields, i);
        if (field.at + width_bytes(field.width) > size) {
            return drop(Reason::kTooShort, size);
        }
    }
    if (rule->floats_at + (size_t{rule->float_count} * 4) > size) { // (FIX-DATA)
        return drop(Reason::kTooShort, size);
    }

    switch (rule->shape) {
    case Shape::kPlain:
        break;
    case Shape::kText: {
        const std::span<const uint8_t> text = body.subspan(std::min<size_t>(rule->part_at, size));
        if (std::memchr(text.data(), 0, text.size()) == nullptr) {
            return drop(Reason::kBadText, size);
        }
        break;
    }
    case Shape::kStructure: {
        const struct_buffer_format::CheckLimits limits{.short_names = lookups.short_names,
                                                       .medium_names = lookups.medium_names};
        size_t used = 0;
        const std::span<const uint8_t> part = body.subspan(std::min<size_t>(rule->part_at, size));
        if (struct_buffer_format::check_struct_buffer(part, limits, &used) != struct_buffer_format::CheckResult::kOk) {
            return drop(Reason::kBadStructure, static_cast<uint32_t>(rule->part_at + used));
        }
        break;
    }
    case Shape::kNames: {
        const uint32_t count = read_le(body, rule->count_at, 4);
        const size_t room = (size - rule->part_at) / 4;
        if (count > rule->part_limit || count > room) {
            return drop(Reason::kBadNames, count);
        }
        break;
    }
    case Shape::kClientObjectUpdate:
    case Shape::kServerObjectUpdate: {
        if (object_update_bits(body, rule->shape == Shape::kClientObjectUpdate) < 0) {
            return drop(Reason::kBadObjectUpdate, size);
        }
        break;
    }
    case Shape::kFace: { // (FIX-DATA)
        uint32_t problem = 0;
        if (const Reason reason = check_face(body, rule->part_at, &problem); reason != Reason::kNone) {
            return drop(reason, problem);
        }
        break;
    }
    case Shape::kParkMapData: { // (FIX-DATA)
        uint32_t problem = 0;
        if (const Reason reason = check_park_map(body, lookups, &problem); reason != Reason::kNone) {
            return drop(reason, problem);
        }
        break;
    }
    }
    if (rule->float_count != 0) { // (FIX-DATA)
        uint32_t bits = 0;
        if (const Reason reason = check_floats(body, rule->floats_at, rule->float_count, &bits);
            reason != Reason::kNone) {
            return drop(reason, bits);
        }
    }

    if ((rule->needs & kNeedsSenderPlayer) != 0 && !(lookups.sender_is_player && lookups.sender_is_player(lookups.user))) {
        return drop(Reason::kNoSender, size);
    }
    if ((rule->needs & kNeedsSenderSkater) != 0 &&
        !(lookups.sender_has_skater && lookups.sender_has_skater(lookups.user))) {
        return drop(Reason::kNoSenderSkater, size);
    }
    if ((rule->needs & kNeedsSenderHost) != 0 && // (FIX-DATA)
        !(lookups.sender_is_host && lookups.sender_is_host(lookups.user))) {
        return drop(Reason::kNotHost, size);
    }
    if ((rule->needs & kNeedsLocalPlayer) != 0 &&
        !(lookups.local_player_exists && lookups.local_player_exists(lookups.user))) {
        return drop(Reason::kNoLocalPlayer, size);
    }

    Verdict verdict;
    for (size_t i = 0; i < rule->field_count; ++i) {
        const FieldRule& field = core::at(rule->fields, i);
        const int64_t value = field_value(body, field);
        const auto word = static_cast<uint32_t>(value);
        void* user = lookups.user;
        switch (field.check) {
        case kRange:
            if (field.width == kF32) { // (FIX-DATA: a float - finite, within its range)
                if (const Reason reason = check_float(field, word); reason != Reason::kNone) {
                    return drop(reason, word);
                }
                break;
            }
            if (value < field.lo || value > field.hi) {
                return drop(Reason::kOutOfRange, word);
            }
            break;
        case kSendersSkater: // (FIX-DATA)
            if (!call_id(lookups.senders_skater, user, value)) {
                return drop(Reason::kNotSendersSkater, word);
            }
            break;
        case kSkater:
            if (!call_id(lookups.skater_exists, user, value)) {
                return drop(Reason::kNoSkater, word);
            }
            break;
        case kPlayerOrNone:
            if (value < 0) {
                break;
            }
            [[fallthrough]];
        case kPlayer:
            if (!call_id(lookups.player_exists, user, value)) {
                return drop(Reason::kNoPlayer, word);
            }
            break;
        case kAnimation:
            if (!call(lookups.animation_loaded, user, word)) {
                write_u32(body, field.at, field.replacement);
                verdict.reason = Reason::kRewroteAnimation;
                verdict.value = word;
            }
            break;
        case kStructure:
            if (!call(lookups.structure_exists, user, word)) {
                return drop(Reason::kNoStructure, word);
            }
            break;
        case kGameMode:
            if (!call(lookups.game_mode_exists, user, word)) {
                write_u32(body, field.at, field.replacement);
                verdict.reason = Reason::kRewroteGameMode;
                verdict.value = word;
            }
            break;
        case kLevel:
            if (!call(lookups.level_exists, user, word)) {
                return {.action = Action::kLeaveServer, .reason = Reason::kNoLevel, .value = word};
            }
            break;
        case kScript:
            if (!call(lookups.script_exists, user, word)) {
                return drop(Reason::kNoScript, word);
            }
            break;
        case kGoal:
            if (!call(lookups.goal_exists, user, word)) {
                return drop(Reason::kNoGoal, word);
            }
            break;
        case kSoundTable:
            if (!call(lookups.sound_table_exists, user, word)) {
                return drop(Reason::kNoSoundTable, word);
            }
            break;
        }
    }
    return verdict;
}

} // namespace online::inbound
