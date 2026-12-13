// NOT ORIGINAL (round CAREERHUD) - a ported career's HUD in its source game's look: see career_hud.h.

#include "game/skate/career_hud.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "base/core/checksums.h"
#include "base/core/down_cast.h"
#include "engine/script/context.h"
#include "engine/script/param_struct.h"
#include "engine/ui/screen_element.h"
#include "engine/ui/screen_element_manager.h"
#include "engine/ui/sprite_element.h"
#include "game/rider/rider.h"
#include "game/skate/career_rules.h"
#include "game/skate/point_tally.h"
#include "game/skate/ported_career.h"
#include "game/skate/skate_module.h"
#include "platform/run_log.h"

namespace modules::career_hud {

namespace {

uint32_t name_hash(const char* name) { return checksums::hash_from_text(name); }

const uint32_t kHud = name_hash("hud");
const uint32_t kGame = name_hash("game");
const uint32_t kScripts = name_hash("scripts");
const uint32_t kName = name_hash("name"); // (`script` is a word NeverScript keeps)
const uint32_t kHudScript = name_hash("hud_script");
const uint32_t kBalanceMeterInfo = name_hash("balance_meter_info");
const uint32_t kSpecialBarColors = name_hash("special_bar_colors");
const uint32_t kSpecialBarRate = name_hash("special_bar_interpolator_rate");
const uint32_t kEndCircles = name_hash("end_circles");
const uint32_t kOffset = name_hash("offset");
const uint32_t kRgba = name_hash("rgba");
const uint32_t kRamp = name_hash("ramp");
const uint32_t kScale = name_hash("scale");
const uint32_t kSpecialSegments = name_hash("special_segments");
const uint32_t kId = name_hash("id");
const uint32_t kSegments = name_hash("segments");
const uint32_t kFill = name_hash("fill");
const uint32_t kSpecialRgba = name_hash("special_rgba");
const uint32_t kSpecialRamp = name_hash("special_ramp");
const uint32_t kPulseFrames = name_hash("pulse_frames");
const uint32_t kPulseStep = name_hash("pulse_step");
const uint32_t kStanceTextures = name_hash("stance_textures");
const uint32_t kStanceWords = name_hash("stance_words");
const uint32_t kNone = name_hash("none");
const uint32_t kPotCountdownFrames = name_hash("pot_countdown_frames");
const uint32_t kTagTurnedOn = name_hash("tag_turned_on");

constexpr int kChannels = 4;

// A sub structure of the profile (null: none).
script::Struct* profile_part(uint32_t name)
{
    script::Struct* hud = profile();
    script::Struct* part = nullptr;
    return hud != nullptr && hud->read_sub_struct(name, &part, 0) ? part : nullptr;
}

// An [r g b a] of a structure (zeros when missing).
std::array<double, kChannels> channels(script::Struct* from, uint32_t name)
{
    std::array<double, kChannels> out{};
    script::Array* list = nullptr;
    if (from->fetch_list(name, &list, 0) && list != nullptr && list->extent() >= kChannels) {
        for (uint32_t i = 0; i < kChannels; ++i) {
            out.at(i) = static_cast<int>(list->fetch_part(i));
        }
    }
    return out;
}

// An rgba as the screen elements take it (r in the low byte), each channel clamped to 0 - 255.
uint32_t packed(const std::array<double, kChannels>& rgba)
{
    std::array<uint8_t, kChannels> bytes{};
    for (std::size_t i = 0; i < kChannels; ++i) {
        bytes.at(i) = static_cast<uint8_t>(std::clamp(std::lround(rgba.at(i)), 0L, 255L));
    }
    uint32_t out = 0;
    std::memcpy(&out, bytes.data(), sizeof(out));
    return out;
}

frontend::UiWidget* element(uint32_t id)
{
    frontend::ElementPtr found;
    return frontend::UiTree::fetch_part(&found, id, 0)->get_pull();
}

// The position in the meter's frame (the screen elements' child layout: the parent's top left plus the child's
// position scaled and turned by the parent - screen_element.cpp get_rotated) that puts a part at `at` from the meter's
// middle, `at` in the meter's own (turned) frame, at the meter's scale.
void place_part(const frontend::ImageWidget* meter, frontend::ImageWidget* part, double x, double y, bool manual)
{
    const double sx = meter->shown().scale_x_;
    const double sy = meter->shown().scale_y_;
    const double half_w = static_cast<double>(meter->span()) * sx * 0.5;
    const double half_h = static_cast<double>(meter->level_y()) * sy * 0.5;
    // the middle in the meter's frame: its half size turned back by the meter's turn (none, or a quarter for a manual)
    const double mid_x = manual ? -half_h : half_w;
    const double mid_y = manual ? half_w : half_h;
    part->change_location(static_cast<float>((mid_x + x) / sx), static_cast<float>((mid_y + y) / sy), true);
}

} // namespace

script::Struct* profile()
{
    if (ported_career::rules::on(ported_career::rules::thug2_hud())) {
        return nullptr; // (round CAREERRULES: the player chose THUG2's HUD in the career's rules)
    }
    script::Struct* entry = ported_career::active_entry();
    script::Struct* hud = nullptr;
    return entry != nullptr && entry->read_sub_struct(kHud, &hud, 0) ? hud : nullptr;
}

script::Struct* balance_meter_info()
{
    script::Struct* info = profile_part(kBalanceMeterInfo);
    return info != nullptr ? info : script::read_sub_struct(kBalanceMeterInfo);
}

script::Array* special_bar_colors()
{
    script::Struct* hud = profile();
    script::Array* colors = nullptr;
    if (hud != nullptr && hud->fetch_list(kSpecialBarColors, &colors, 0) && colors != nullptr) {
        return colors;
    }
    return script::fetch_list(kSpecialBarColors);
}

float special_bar_rate()
{
    script::Struct* hud = profile();
    float rate = 0.0F;
    if (hud != nullptr && hud->fetch_float(kSpecialBarRate, &rate, 0)) {
        return rate;
    }
    return script::fetch_float(kSpecialBarRate);
}

void refresh()
{
    script::Struct* hud = profile();
    uint32_t game = 0;
    if (hud != nullptr) {
        hud->read_hash_value(kGame, &game, 0);
    }
    if (hud != nullptr) {
        get_log("career HUD: the career's game's (%08x), countdown %d frames", game, pot_countdown_frames(0));
    } else {
        get_log("career HUD: THUG2's");
    }
    Skate* skate = Skate::sole();
    for (int i = 0; skate != nullptr && i < skate->count_riders(); ++i) {
        auto* rider = core::down_cast<objects::Rider>(skate->get_rider_at(i));
        if (rider != nullptr && rider->get_points_total() != nullptr) {
            rider->get_points_total()->refresh_balance_meter();
            rider->get_points_total()->set_special_bar_colors();
        }
    }
}

bool place_meter_parts(frontend::ImageWidget* meter, float lean, float offset_x, float offset_y, bool manual)
{
    script::Struct* circles = profile_part(kEndCircles);
    if (circles == nullptr || meter == nullptr) {
        return false;
    }
    auto* arrow = core::down_cast<frontend::ImageWidget>(meter->eldest().get_pull());
    if (arrow == nullptr) {
        return false;
    }
    place_part(meter, arrow, offset_x, offset_y, manual);
    script::Pair offset;
    script::Pair scale;
    circles->fetch_pair(kOffset, &offset, false);
    circles->fetch_pair(kScale, &scale, false);
    const std::array<double, kChannels> rgba = channels(circles, kRgba);
    const std::array<double, kChannels> ramp = channels(circles, kRamp);
    int turned_on = 0;
    meter->read_int_tag(kTagTurnedOn, &turned_on);
    const double sx = meter->shown().scale_x_;
    const double sy = meter->shown().scale_y_;
    // the circles: the left end's, then the right end's - each fuller the more the skater leans its way
    auto* circle = core::down_cast<frontend::ImageWidget>(arrow->following().get_pull());
    for (int side = 0; side < 2 && circle != nullptr; ++side) {
        const double toward = side == 0 ? -static_cast<double>(lean) : static_cast<double>(lean);
        const double v = (1.0 + toward) * 0.5;
        place_part(meter, circle, side == 0 ? -offset.x() : offset.x(), offset.y(), manual);
        const double size = scale.x() + (v * scale.y());
        circle->change_scale(static_cast<float>(size / sx), static_cast<float>(size / sy), false, true);
        std::array<double, kChannels> shown{};
        for (std::size_t c = 0; c < kChannels; ++c) {
            shown.at(c) = rgba.at(c) + (v * ramp.at(c));
        }
        if (turned_on == 0) {
            shown.at(3) = 0.0;
        }
        circle->change_rgba(packed(shown), true);
        circle = core::down_cast<frontend::ImageWidget>(circle->following().get_pull());
    }
    return true;
}

bool show_special_segments(float fullness, bool special_on)
{
    script::Struct* segments = profile_part(kSpecialSegments);
    if (segments == nullptr) {
        return false;
    }
    uint32_t id = 0;
    int count = 0;
    float fill = 0.0F;
    int pulse_frames = 1;
    float pulse_step = 0.0F;
    segments->read_hash_value(kId, &id, 0);
    segments->fetch_int_value(kSegments, &count, 0);
    segments->fetch_float(kFill, &fill, 0);
    segments->fetch_int_value(kPulseFrames, &pulse_frames, 0);
    segments->fetch_float(kPulseStep, &pulse_step, 0);
    pulse_frames = std::max(pulse_frames, 2);
    const std::array<double, kChannels> rgba = channels(segments, kRgba);
    const std::array<double, kChannels> special = channels(segments, kSpecialRgba);
    const std::array<double, kChannels> ramp = channels(segments, kSpecialRamp);
    // The wave's counter (one HUD, one skater: careers are single player), as THPS3.exe 0x00458B5B - 0x00458BA7: read,
    // then moved on, back to 0 past the last frame - every frame the meter is drawn, the special on or not.
    static int counter = 0;
    const int at = counter;
    counter = counter + 1 >= pulse_frames ? 0 : counter + 1;
    // the first segment's t, and the step to the next (floats, as THPS3's)
    float t = static_cast<float>(std::min(at, pulse_frames - 1 - at)) * pulse_step;
    float step = pulse_step;
    const int lit = static_cast<int>((static_cast<double>(fullness) * count) + static_cast<double>(fill));
    for (int i = 0; i < count; ++i) {
        auto* segment = core::down_cast<frontend::ImageWidget>(element(id + static_cast<uint32_t>(i)));
        std::array<double, kChannels> shown = rgba;
        if (i >= lit) {
            shown.at(3) = 0.0;
        } else if (special_on) {
            // each channel its colour plus the ramp's share truncated (THPS3's ftol, each a byte)
            for (std::size_t c = 0; c < kChannels; ++c) {
                const auto share = static_cast<int>(static_cast<double>(t) * ramp.at(c));
                shown.at(c) = static_cast<uint8_t>(static_cast<int>(special.at(c)) + share);
            }
        }
        if (i < lit) {
            // the next segment's t: a step further, turned back past 1 (0x00458C65 - 0x00458C90)
            t += step;
            if (t > 1.0F) {
                step = -step;
                t += step;
            }
        }
        if (segment != nullptr) {
            segment->change_rgba(packed(shown), true);
        }
    }
    return true;
}

int pot_countdown_frames(int thug2_frames)
{
    script::Struct* hud = profile();
    int frames = 0;
    if (hud != nullptr && hud->fetch_int_value(kPotCountdownFrames, &frames, 0) && frames > 0) {
        return frames;
    }
    return thug2_frames;
}

bool stance_textures(int stance, uint32_t* texture, uint32_t* word)
{
    script::Struct* hud = profile();
    script::Array* textures = nullptr;
    if (hud == nullptr || !hud->fetch_list(kStanceTextures, &textures, 0) || textures == nullptr ||
        stance < 0 || static_cast<uint32_t>(stance) >= textures->extent()) {
        return false;
    }
    *texture = textures->fetch_part(static_cast<uint32_t>(stance));
    if (*texture == kNone) {
        *texture = 0;
    }
    script::Array* words = nullptr;
    *word = 0;
    if (hud->fetch_list(kStanceWords, &words, 0) && words != nullptr && static_cast<uint32_t>(stance) < words->extent()) {
        *word = words->fetch_part(static_cast<uint32_t>(stance));
        if (*word == kNone) {
            *word = 0;
        }
    }
    return true;
}

bool cfunc_hud_script(script::Struct* params, script::Context context)
{
    uint32_t script = 0;
    params->read_hash_value(kName, &script, 0);
    script::Struct* scripts = profile_part(kScripts);
    uint32_t own = 0;
    if (script == 0U || scripts == nullptr || !scripts->read_hash_value(script, &own, 0) || own == 0U) {
        return false;
    }
    context.args()->put_name_key(checksums::Name{kHudScript}, own);
    return true;
}

} // namespace modules::career_hud
