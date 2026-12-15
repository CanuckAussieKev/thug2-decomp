// Script commands (CFunctions) of the skater: board logos, velocity, bail streams (see skater_misc_cfuncs.h).

#include "game/rider/skater_misc_cfuncs.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <array>

#include "base/core/checksums.h"
#include "engine/memory/slab_bank.h"
#include "base/maths/mat4.h"
#include "base/maths/random.h"
#include "base/maths/vec4.h"
#include "engine/objects/entity.h"
#include "engine/audio/music_api.h"
#include "engine/script/cscript.h"
#include "engine/script/param_struct.h"
#include "game/skate/ported_career.h"
#include "game/skate/profile_manager.h"
#include "game/skate/skate_module.h"
#include "game/rider/rider.h"
#include "game/commands/cag_cfuncs.h"
#include "engine/script/degree_ratio.h"
#include "engine/script/context.h"
#include "base/core/down_cast.h"
#include "base/core/checked_index.h"
#include <gsl/pointers>
#include "base/core/format.h"
#include "platform/run_log.h"

namespace commands {

namespace {
constexpr std::size_t kVoiceNameBytes = 128;
constexpr int kDefaultVoiceCount = 10;
constexpr std::size_t kCustomVoiceBytes = 8;       // "customM" / "customF" with the terminator

using script::Array;
using script::Struct;

constexpr uint32_t kPart = 0xB6F08F39;           // "part"
constexpr uint32_t kPlayer = 0x67E6859A;         // "player"
constexpr uint32_t kTiltDegrees = 0x5582FE27;    // "Skew_Angle"
constexpr uint32_t kVelX = 0x6187906D;           // "vel_x"
constexpr uint32_t kVelY = 0x1680A0FB;           // "vel_y"
constexpr uint32_t kVelZ = 0x8F89F141;           // "vel_z"
constexpr uint32_t kScale = 0x13B9DA7B;          // "scale"
constexpr uint32_t kScaledX = 0xBDED7A76;        // "scaled_x"
constexpr uint32_t kScaledY = 0xCAEA4AE0;        // "scaled_y"
constexpr uint32_t kScaledZ = 0x53E31B5A;        // "scaled_z"
constexpr uint32_t kType = 0x7321A8D6;           // "type"
constexpr uint32_t kStreamCount = 0x58492707;    // (name unknown) PlaySkaterStream: how many streams there are (10)
constexpr uint32_t kLastName = 0x37F745A5;       // "last_name"
constexpr uint32_t kVoice = 0x1804A7C4;          // "voice"
constexpr uint32_t kPlayerVoices = 0xCA1DB456;   // "player_voices"
constexpr uint32_t kId = 0x40C698AF;             // "id"
constexpr uint32_t kStreamName = 0x1A6BE294;     // "play_skater_stream_name"
constexpr uint32_t kIsMale = 0x3F813177;         // "is_male"
constexpr uint32_t kStreamChecksum = 0x0572EA28; // "stream_checksum"
constexpr uint32_t kSkaterPlayBailStream = 0x38A0F1EC; // "skater_play_bail_stream"
// NOT ORIGINAL - (round SKATERUI) a ported career's entry: how its game named a skater's voice
const uint32_t kSkaterVoice = checksums::hash_from_text("skater_voice");
const uint32_t kFirstNameVoice = checksums::hash_from_text("first_name");

// The C runtime's _ftol (0x006236FC): truncated to a 64-bit integer, the low half kept.
int ftol(double value) { return static_cast<int>(static_cast<int64_t>(value)); }


// The matrix turned about Y by `degrees` (the rotation: degrees in radians, rounded to float): m = m * rotation, or
// with `before` m = rotation * m.
void turn_about_y(maths::Mat4& matrix, float degrees, bool before)
{
    auto radians = static_cast<float>(static_cast<double>(degrees) * kDegreeToRadianRatio); // pi / 180
    maths::Mat4 rotation{};
    const maths::Mat4& turn = maths::make_yaw_matrix(rotation, radians);
    if (before) {
        maths::matrix_multiply(&matrix, &turn, &matrix);
    } else {
        maths::matrix_multiply(&matrix, &matrix, &turn);
    }
}

// strcpy (unbounded, as the original's).
void copy_string(char* to, const char* from) { std::memcpy(to, from, std::strlen(from) + 1); }

} // namespace

// 0x005B45F0: ApplyCustomLogoToPart part=<type> player=n: skater n's board element of that type shown (the skater
// isn't checked for null). Always true.
bool cfunc_apply_custom_logo_to_part(script::Struct* params, script::Context /*context*/)
{
    uint32_t part = 0;
    params->read_hash_value(kPart, &part, 1);
    int player = 0;
    params->fetch_int_value(kPlayer, &player, 1);
    core::down_cast<objects::Rider>(modules::Skate::sole()->get_rider_at(player))->show_board_element(part);
    return true;
}

// 0x005B4890: GetSkaterVelocity [Skew_Angle=degrees] [scale=s (1)]: vel_x / vel_y / vel_z, the script's object's
// velocity (truncated), and scaled_x / scaled_y / scaled_z, a direction times `scale`: moving faster than 100 across
// the ground, the horizontal velocity's direction, otherwise the object's facing (its matrix's third row) - turned
// about Y by the skew angle if there is one. False without an object.
bool cfunc_get_skater_velocity(script::Struct* params, script::Context context)
{
    auto* object = core::down_cast<objects::GameEntity>(context.entity().get_pull());
    if (!object) {
        return false;
    }
    maths::Vec4 velocity = object->vel();
    float scale = 1.0F;
    float skew = 0.0F;
    params->fetch_float(kTiltDegrees, &skew, 0);
    context.args()->put_int(checksums::Name{kVelX}, ftol(velocity.x));
    context.args()->put_int(checksums::Name{kVelY}, ftol(velocity.y));
    context.args()->put_int(checksums::Name{kVelZ}, ftol(velocity.z));
    params->fetch_float(kScale, &scale, 0);
    velocity.y = 0.0F;
    // x87: z * z + x * x and its root in double
    const double speed =
        std::sqrt((static_cast<double>(velocity.z) * velocity.z) + (static_cast<double>(velocity.x) * velocity.x));
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
    if (speed > 100.0) {
        velocity.make_unit();
        if (skew == 0.0F) {
            x = velocity.x;
            y = velocity.y;
            z = velocity.z;
        } else {
            maths::Mat4 matrix{};
            matrix.reset_to_identity();
            turn_about_y(matrix, skew, false);
            maths::Vec4 turned{};
            matrix.xform(turned, velocity);
            x = turned.x;
            y = turned.y;
            z = turned.z;
        }
    } else {
        const maths::Vec4& at = core::at(object->basis_frame().row, 2);
        x = at.x;
        y = at.y;
        z = at.z;
        if (skew != 0.0F) {
            maths::Mat4 matrix{};
            matrix = object->basis_frame();
            turn_about_y(matrix, skew, true);
            x = core::at(matrix.row, 2).x;
            y = core::at(matrix.row, 2).y;
            z = core::at(matrix.row, 2).z;
        }
    }
    context.args()->put_int(checksums::Name{kScaledX}, ftol(static_cast<double>(x) * scale));
    context.args()->put_int(checksums::Name{kScaledY}, ftol(static_cast<double>(y) * scale));
    context.args()->put_int(checksums::Name{kScaledZ}, ftol(static_cast<double>(z) * scale));
    return true;
}

// 0x005B4AF0: PlaySkaterStream type="..." [0x58492707=count (10)]: one of the script's skater's voice's streams
// "<voice>_<type><nn>" (nn 01..count, tried in a random order: the first that exists) played through
// skater_play_bail_stream (stream_checksum). The voice is a pro's last name, else the profile's voice's
// play_skater_stream_name in player_voices, else customM / customF by `is_male` (the original leaves the voice
// unset when the profile's voice isn't in the list). Always true.
bool cfunc_play_skater_stream(script::Struct* params, script::Context context)
{
    std::array<char, kVoiceNameBytes> voice{};
    core::at(voice, 0) = 0; // (left as the stack had it in the original when the voice is not found)
    std::array<char, kVoiceNameBytes> stream{};
    std::array<char, kVoiceNameBytes> first_name{};
    auto* skater = core::down_cast<objects::Rider>(context.entity().get_pull());
    const char* type = nullptr;
    params->fetch_text(kType, &type, 1);
    int count = kDefaultVoiceCount;
    params->fetch_int_value(kStreamCount, &count, 0);

    // the stream numbers 1..count, shuffled
    gsl::owner<Array*> order = script::new_array();
    order->configure_size_kind(count, script::QbValueKind::kInteger);
    for (int i = 0; i < count; ++i) {
        order->set_element(i, static_cast<uint32_t>(i + 1));
    }
    for (int i = 0; i < count; ++i) {
        const int other = maths::rnd(count);
        const uint32_t picked = order->fetch_part(other);
        order->set_element(other, order->fetch_part(i));
        order->set_element(i, picked);
    }

    copy_string(first_name.data(), skater->traits().given_name().data()); // (copied; the original didn't use it)
    objects::RiderIdentity* profile = objects::profile_roster()->get_template(skater->traits().label());
    // NOT ORIGINAL - (round SKATERUI) a ported career whose game named the voice by the skater's first name (its entry's
    // skater_voice=first_name - THPS4.exe's PlaySkaterStream, 0x004D5184 in the skater's member switch: the skater's
    // first name, "m" / "f" by its is_male appended when it isn't a pro - Tony_bail01, Customm_bail01): the career's
    // skaters speak with their game's voices, never THUG2's (a THPS4 custom skater played THUG2's CustomM1 bails)
    uint32_t voice_rule = 0;
    if (script::Struct* entry = ported_career::active_entry()) {
        entry->read_hash_value(kSkaterVoice, &voice_rule, 0);
    }
    if (voice_rule == kFirstNameVoice) {
        copy_string(voice.data(), first_name.data());
        const std::size_t length = std::strlen(voice.data());
        if (!skater->traits().pro() && length + 1 < voice.size()) {
            core::at(voice, length) = skater->traits().male() ? 'm' : 'f';
            core::at(voice, length + 1) = 0;
        }
    } else if (skater->traits().pro()) {
        const char* last_name = nullptr;
        profile->details_params()->fetch_text(kLastName, &last_name, 1);
        copy_string(voice.data(), last_name);
    } else {
        uint32_t voice_name = 0;
        if (profile->details_params()->read_hash_value(kVoice, &voice_name, 0)) {
            Array* voices = script::fetch_list(kPlayerVoices);
            const int size = static_cast<int>(voices->extent());
            for (int i = 0; i < size; ++i) {
                auto* entry = voices->struct_at(i);
                uint32_t id = 0;
                entry->read_hash_value(kId, &id, 1);
                if (id == voice_name) {
                    const char* name = nullptr;
                    entry->fetch_text(kStreamName, &name, 1);
                    copy_string(voice.data(), name);
                    break;
                }
            }
        } else {
            int male = 0;
            params->fetch_int_value(kIsMale, &male, 1);
            std::memcpy(voice.data(), male == 1 ? "customM" : "customF", kCustomVoiceBytes);
        }
    }

    bool played = false; // (not original - round SKATERUI2: the career voice's log line)
    for (int i = 0; i < count; ++i) {
        // "%s_%s%02i" (the original's sprintf is unbounded)
        text::format_to(stream, "%s_%s%02i", voice.data(), type, static_cast<int>(order->fetch_part(i)));
        if (!audio::stream_exists(checksums::hash_from_text(stream.data()))) {
            continue;
        }
        gsl::owner<Struct*> stream_params = script::new_struct();
        if (voice_rule == kFirstNameVoice) { // (not original: the career's voice, in the log - round SKATERUI2)
            get_log("ported career voice: %s", stream.data());
            played = true;
        }
        stream_params->put_name_key(checksums::Name{kStreamChecksum}, checksums::hash_from_text(stream.data()));
        script::launch_script(kSkaterPlayBailStream, stream_params, context.entity().get_pull(), false, nullptr);
        if (stream_params) {
            // (delete inlined: the structure pool pair's Free)
            stream_params->get_clear();
            script::struct_pools().dealloc(stream_params);
        }
        break;
    }
    if (voice_rule == kFirstNameVoice && !played) { // (not original - round SKATERUI2)
        get_log("ported career voice: none of %s_%s01..%02i in the streams", voice.data(), type, count);
    }
    script::release_array_storage(order);
    if (order) {
        // (delete inlined: the array pool pair's Free)
        order->get_clear();
        script::array_pools().dealloc(order);
    }
    return true;
}

} // namespace commands
