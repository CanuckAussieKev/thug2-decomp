// NOT ORIGINAL - the new front end's style system (ours): the skins' tokens, the style's clock and curves, and the menu
// voice. See new_frontend_style.h.

#include "frontend/new_frontend_style.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include "base/core/checksums.h"
#include "base/core/checked_index.h"
#include "base/maths/trig.h"
#include "engine/script/context.h"
#include "engine/script/param_struct.h"
#include "engine/sound/menu_voice.h"
#include "engine/sound/sound_cfuncs.h"
#include "platform/run_log.h"

namespace frontend::new_frontend::style {
namespace {

// The house's colours (docs/design/frontend/README.md): ground, paper, safety yellow; THPS3's and THPS4's accents are
// their games' colours in the level select's tabs.
constexpr uint32_t kGround = 0xFF0A0A0A;
constexpr uint32_t kPaper = 0xFFF2EFE8;
constexpr uint32_t kHouseYellow = 0xFFF2E205;
constexpr uint32_t kThps3Blue = 0xFF3DB7FF;
constexpr uint32_t kThps3Paper = 0xFFE6EEF4;
constexpr uint32_t kThps4Orange = 0xFFFF6B3D;
constexpr uint32_t kThps4Paper = 0xFFF4ECE4;

// The menu sounds the game keeps loaded in every mode (scripts\game\skater\skater_sfx.qb's FLAG_PERM loads): its menu
// cues, a board grabbed (the clack), a long board scrape, the menus' fly-in.
constexpr const char* kCueMove = "SK6_Menu_Move";
constexpr const char* kCueSelect = "SK6_Menu_Select";
constexpr const char* kCueBack = "SK6_Menu_Back";
constexpr const char* kCuePauseExit = "DE_MenuBack";
constexpr const char* kCueSideways = "MenuUp"; // (generic_menu_scroll_sideways_sound's: a value changed)
constexpr const char* kCueRefuse = "GUI_Buzzer01"; // (generic_menu_buzzer_sound's: a choice refused)
constexpr const char* kBoardClack = "SK6_BoardGrab01";
constexpr const char* kBoardScrape = "SK6_BoardScrapeLong02_11";
constexpr const char* kFlyIn = "SK6_Menu_Fly_In";
// (round T4GOALS3) THUG2's pause menu opening: build_pause_menu_parts plays the fly-in at pitch 103, finish_themed_sub_menu
// DE_PauseFlyIn at pitch 160 (thememenu.qb) - the plays of those cues at those pitches are the pause's opening, nothing
// else of THUG2's plays them so (its skater's DE_PauseFlyIn plays are at 180 / 200).
struct PauseCue {
    const char* cue;
    float pitch;
};
constexpr std::array<PauseCue, 2> kPauseOpenCues = {{{.cue = kFlyIn, .pitch = 103.0F}, {.cue = "DE_PauseFlyIn", .pitch = 160.0F}}};

// The house's voice: a choice is the board's clack, Back a short scrape (pitched up: shorter), the selection moving
// the game's own tick; a screen comes in with the menus' fly-in, quiet. A ported career's source game's own menu sounds
// take their place role by role (read_career_parts); a role its game has no sound for keeps the house's (THPS3 has no
// sideways or open sound) - the user's decision 2026-12-14.
constexpr std::array<Voice, kVoices> kHouseVoices = {{
    {.cue = kCueSelect, .sound = kBoardClack, .volume = 90.0F, .pitch = 105.0F},
    {.cue = kCueBack, .sound = kBoardScrape, .volume = 55.0F, .pitch = 135.0F},
    {.cue = kCuePauseExit, .sound = kBoardScrape, .volume = 55.0F, .pitch = 135.0F},
    {.cue = kCueMove, .sound = nullptr, .volume = 100.0F, .pitch = 100.0F},
}};
constexpr Voice kHouseOpen = {.cue = nullptr, .sound = kFlyIn, .volume = 45.0F, .pitch = 110.0F};

constexpr Skin kHouse = {
    .id = "thug2",
    .accent = kHouseYellow,
    .accent_ink = kGround,
    .sticker = kPaper,
    .sticker_ink = kGround,
    .neon = kHouseYellow,
    .ground = kGround,
    .halftone_ink = kHouseYellow,
    .grain = 0.55F,
    .halftone = 0.30F,
    .noise = 0.05F,
    .wear = 0.28F,
    .slam = 110.0F,
    .stagger = 0.035F,
    .entrance = 0.34F,
    .overshoot = 1.9F,
    .tilt = 3.0F,
    .lift = 0.06F,
    .drift_period = 26.0F,
    .flicker_every = 6.0F,
    .voices = kHouseVoices,
    .open = kHouseOpen,
};

// THPS3: cool and clean - blue on pale paper, less grit, a softer snap.
constexpr Skin kThps3 = {
    .id = "thps3",
    .accent = kThps3Blue,
    .accent_ink = kGround,
    .sticker = kThps3Paper,
    .sticker_ink = kGround,
    .neon = kThps3Blue,
    .ground = 0xFF070A0E,
    .halftone_ink = kThps3Blue,
    .grain = 0.35F,
    .halftone = 0.40F,
    .noise = 0.04F,
    .wear = 0.15F,
    .slam = 90.0F,
    .stagger = 0.03F,
    .entrance = 0.30F,
    .overshoot = 1.4F,
    .tilt = 2.0F,
    .lift = 0.05F,
    .drift_period = 30.0F,
    .flicker_every = 8.0F,
    .voices = kHouseVoices,
    .open = kHouseOpen,
};

// THPS4: hot orange, heavier grit, the hardest slam.
constexpr Skin kThps4 = {
    .id = "thps4",
    .accent = kThps4Orange,
    .accent_ink = kGround,
    .sticker = kThps4Paper,
    .sticker_ink = kGround,
    .neon = kThps4Orange,
    .ground = 0xFF0C0907,
    .halftone_ink = kThps4Orange,
    .grain = 0.65F,
    .halftone = 0.30F,
    .noise = 0.06F,
    .wear = 0.45F,
    .slam = 130.0F,
    .stagger = 0.04F,
    .entrance = 0.36F,
    .overshoot = 2.2F,
    .tilt = 3.5F,
    .lift = 0.07F,
    .drift_period = 22.0F,
    .flicker_every = 5.0F,
    .voices = kHouseVoices,
    .open = kHouseOpen,
};

constexpr std::array<const Skin*, 3> kSkins = {{&kHouse, &kThps3, &kThps4}};

// (round UISKATER) A ported career's menu sound in place of a cue of the game's: `cue` the game's sound, `when_pitch`
// the pitch its script asks (0: any - THUG2's generic_menu_up_or_down_sound plays SK6_Menu_Move at pitch 120 going up,
// 100 going down), the career's sound and its own game's volume and pitch (absolute).
struct CareerVoice {
    uint32_t cue = 0;
    float when_pitch = 0.0F;
    uint32_t sound = 0;
    float volume = 100.0F;
    float pitch = 100.0F;
};
constexpr int kCareerVoices = 8;
constexpr float kUpPitch = 120.0F;

struct StyleState {
    const Skin* skin = &kHouse;
    std::string asked;   // (the id last asked for: an unknown one logged once)
    const script::Struct* entry = nullptr; // (the career entry last read)
    float clock = 0.0F;  // seconds
    bool voice_on = false;
    std::array<CareerVoice, kCareerVoices> career_voices{};
    int career_voice_count = 0;
    CareerVoice career_open{};
    CareerVoice career_pause_open{}; // (round T4GOALS3: its game's pause menu opening, D-98)
    std::array<std::string, 2> career_fonts; // display, body
    std::array<float, 2> career_font_scales{}; // (round FONT2: the largest its game drew each with; 0 not given)
    float career_font_lines = 0.0F;            // (the source game's screen height those are on)
    std::vector<std::string> loaded; // (the career sounds loaded: once each)
};

StyleState& style_state()
{
    static StyleState state;
    return state;
}

// A cheap hash of an integer to 0 - 1 (the flicker's schedule).
float unit_hash(uint32_t value)
{
    value ^= value >> 16U;
    value *= 0x7FEB352DU;
    value ^= value >> 15U;
    value *= 0x846CA68BU;
    value ^= value >> 16U;
    return static_cast<float>(value & 0xFFFFU) / 65535.0F;
}

void voice_menu_sound(sound::VoicedSound* voiced)
{
    // (round T4GOALS3, port decision D-98) A career whose game opened its pause menu with a sound of its own: THUG2's
    // pause opening cues are silent - the career's is played as the pause comes up (play_open). They are played while
    // the pause is still being built (the voice not on yet), so this comes first.
    if (style_state().career_pause_open.sound != 0U) {
        for (const PauseCue& cue : kPauseOpenCues) {
            if (checksums::hash_from_text(cue.cue) == voiced->sound && std::fabs(cue.pitch - voiced->pitch) < 0.5F) {
                voiced->silent = true;
                return;
            }
        }
    }
    if (!style_state().voice_on) {
        return;
    }
    const StyleState& state = style_state();
    for (int i = 0; i < state.career_voice_count; ++i) {
        const CareerVoice& voice = core::at(state.career_voices, i);
        if (voice.cue == voiced->sound && (voice.when_pitch == 0.0F || std::fabs(voice.when_pitch - voiced->pitch) < 0.5F)) {
            voiced->sound = voice.sound;
            voiced->volume = voice.volume;
            voiced->pitch = voice.pitch;
            voiced->absolute = true;
            return;
        }
    }
    for (const Voice& voice : skin().voices) {
        if (voice.cue != nullptr && voice.sound != nullptr && checksums::hash_from_text(voice.cue) == voiced->sound) {
            voiced->sound = checksums::hash_from_text(voice.sound);
            voiced->volume = voice.volume;
            voiced->pitch = voiced->pitch * voice.pitch / 100.0F;
            return;
        }
    }
}

} // namespace

const Skin& house_skin() { return kHouse; }

const Skin* find_skin(std::string_view id)
{
    for (const Skin* candidate : kSkins) {
        if (candidate->id == id) {
            return candidate;
        }
    }
    return nullptr;
}

const Skin& skin() { return *style_state().skin; }

namespace {

// A career sound loaded (once - kept loaded, as the game's own menu sounds) and its name's checksum (the game finds a
// sound by its file name's: the folders left out).
uint32_t career_sound(StyleState& state, const char* file, float load_volume, float load_pitch)
{
    const std::string_view path(file);
    const size_t slash = path.find_last_of("\\/");
    const std::string name(slash == std::string_view::npos ? path : path.substr(slash + 1));
    if (std::find(state.loaded.begin(), state.loaded.end(), path) == state.loaded.end()) {
        script::Struct params;
        params.append_word(0U, file);
        params.push_float("vol", load_volume);
        params.push_float("pitch", load_pitch);
        commands::cfunc_load_sound(&params, script::Context());
        params.get_clear();
        state.loaded.emplace_back(path);
    }
    return checksums::hash_from_text(name.c_str());
}

// The career entry's own parts of the skin (use_skin): its fonts and its sounds - each role's cues (none of a role:
// the skin's voice stays).
void read_career_parts(StyleState& state, script::Struct* entry)
{
    state.career_voice_count = 0;
    state.career_open = {};
    state.career_pause_open = {};
    state.career_fonts = {};
    state.career_font_scales = {};
    state.career_font_lines = 0.0F;
    if (entry == nullptr) {
        return;
    }
    script::Struct* fonts = nullptr;
    if (entry->read_sub_struct("skin_fonts", &fonts, 0)) {
        const char* path = nullptr;
        if (fonts->fetch_text("display", &path, 0)) {
            core::at(state.career_fonts, 0) = path;
        }
        if (fonts->fetch_text("body", &path, 0)) {
            core::at(state.career_fonts, 1) = path;
        }
        fonts->fetch_float("display_scale", &core::at(state.career_font_scales, 0), 0);
        fonts->fetch_float("body_scale", &core::at(state.career_font_scales, 1), 0);
        fonts->fetch_float("screen_lines", &state.career_font_lines, 0);
    }
    script::Struct* sounds = nullptr;
    if (!entry->read_sub_struct("menu_sounds", &sounds, 0)) {
        get_log("new front end: the career's own fonts (%s / %s), no menu sounds of its own",
                core::at(state.career_fonts, 0).empty() ? "-" : core::at(state.career_fonts, 0).c_str(),
                core::at(state.career_fonts, 1).empty() ? "-" : core::at(state.career_fonts, 1).c_str());
        return;
    }
    // (each role: the game's cues it stands for - the pitch the game's script asks, 0 any)
    struct RoleCues {
        const char* role;
        std::array<const char*, 2> cues;
        float when_pitch;
    };
    static constexpr std::array<RoleCues, 6> kRoles = {{
        {.role = "up", .cues = {kCueMove, nullptr}, .when_pitch = kUpPitch},
        {.role = "down", .cues = {kCueMove, nullptr}, .when_pitch = 0.0F},
        {.role = "choose", .cues = {kCueSelect, nullptr}, .when_pitch = 0.0F},
        {.role = "back", .cues = {kCueBack, kCuePauseExit}, .when_pitch = 0.0F},
        {.role = "sideways", .cues = {kCueSideways, nullptr}, .when_pitch = 0.0F},
        {.role = "refuse", .cues = {kCueRefuse, nullptr}, .when_pitch = 0.0F},
    }};
    const auto read_role = [&](const char* role, CareerVoice* out) {
        script::Struct* part = nullptr;
        const char* file = nullptr;
        if (!sounds->read_sub_struct(role, &part, 0) || !part->fetch_text("file", &file, 0)) {
            return false;
        }
        float load_volume = 100.0F;
        float load_pitch = 100.0F;
        part->fetch_float("load_vol", &load_volume, 0);
        part->fetch_float("load_pitch", &load_pitch, 0);
        out->sound = career_sound(state, file, load_volume, load_pitch);
        part->fetch_float("vol", &out->volume, 0);
        part->fetch_float("pitch", &out->pitch, 0);
        return true;
    };
    for (const RoleCues& role : kRoles) {
        CareerVoice voice;
        if (!read_role(role.role, &voice)) {
            continue;
        }
        for (const char* cue : role.cues) {
            if (cue != nullptr && state.career_voice_count < kCareerVoices) {
                voice.cue = checksums::hash_from_text(cue);
                voice.when_pitch = role.when_pitch;
                core::at(state.career_voices, state.career_voice_count++) = voice;
            }
        }
    }
    read_role("open", &state.career_open);
    read_role("pause_open", &state.career_pause_open);
    get_log("new front end: the career's own menu sounds (%d cues%s%s) and fonts (%s / %s)", state.career_voice_count,
            state.career_open.sound != 0U ? ", an open sound" : "",
            state.career_pause_open.sound != 0U ? ", a pause opening sound" : "",
            core::at(state.career_fonts, 0).empty() ? "-" : core::at(state.career_fonts, 0).c_str(),
            core::at(state.career_fonts, 1).empty() ? "-" : core::at(state.career_fonts, 1).c_str());
}

} // namespace

const std::string& skin_font(bool display) { return core::at(style_state().career_fonts, display ? 0 : 1); }

float skin_font_scale(bool display) { return core::at(style_state().career_font_scales, display ? 0 : 1); }

float skin_font_lines() { return style_state().career_font_lines; }

void use_skin(std::string_view id, script::Struct* entry)
{
    StyleState& state = style_state();
    if (entry != state.entry) {
        state.entry = entry;
        read_career_parts(state, entry);
    }
    if (id == state.asked) {
        return;
    }
    state.asked = std::string(id);
    const Skin* found = id.empty() ? &kHouse : find_skin(id);
    if (!found) {
        get_log("new front end: no skin \"%s\" - the house's", state.asked.c_str());
        found = &kHouse;
    }
    if (found != state.skin) {
        get_log("new front end: the %s skin", std::string(found->id).c_str());
    }
    state.skin = found;
}

void advance(float dt) { style_state().clock += std::max(0.0F, dt); }

float now() { return style_state().clock; }

float settle(float fraction, float overshoot)
{
    // (a back-out: 1 + (s + 1)(t - 1)^3 + s(t - 1)^2 - past 1 by about a tenth for s 1.7, and back)
    fraction = std::clamp(fraction, 0.0F, 1.0F);
    const float t = fraction - 1.0F;
    return 1.0F + ((overshoot + 1.0F) * t * t * t) + (overshoot * t * t);
}

float settle(float fraction) { return settle(fraction, skin().overshoot); }

Entrance entrance(float opened, int order)
{
    const Skin& s = skin();
    const float start = static_cast<float>(std::max(0, order)) * s.stagger;
    const float fraction = std::clamp((opened - start) / std::max(0.01F, s.entrance), 0.0F, 1.0F);
    return {.dx = -s.slam * (1.0F - settle(fraction)), .alpha = std::min(1.0F, fraction * 3.0F)};
}

Entrance entrance_right(float opened)
{
    const Skin& s = skin();
    const float start = s.stagger * 4.0F;
    const float fraction = std::clamp((opened - start) / std::max(0.01F, s.entrance), 0.0F, 1.0F);
    return {.dx = s.slam * 0.6F * (1.0F - settle(fraction)), .alpha = std::min(1.0F, fraction * 2.5F)};
}

float drift()
{
    const float period = std::max(1.0F, skin().drift_period);
    return 0.5F - (0.5F * maths::runtime32::cos(now() * 2.0F * maths::kPi / period));
}

float neon()
{
    // (time in slots of flicker_every seconds; in each, at a random moment, a stutter of three quick dips over ~0.25 s)
    const float every = std::max(1.0F, skin().flicker_every);
    const auto slot = static_cast<uint32_t>(now() / every);
    const float at = (now() - (static_cast<float>(slot) * every)) - (unit_hash(slot) * (every - 0.5F));
    if (at < 0.0F || at > 0.25F) {
        return 1.0F;
    }
    const auto dip = static_cast<int>(at / 0.04F);
    return (dip % 2 == 0) ? 0.35F + (0.3F * unit_hash(slot * 7U + static_cast<uint32_t>(dip))) : 1.0F;
}

void install_voice() { sound::set_menu_voice(&voice_menu_sound); }

void set_voice_on(bool on) { style_state().voice_on = on; }

void play_open(bool pause)
{
    const CareerVoice& career = pause && style_state().career_pause_open.sound != 0U ? style_state().career_pause_open
                                                                                     : style_state().career_open;
    if (career.sound != 0U) {
        script::Struct params;
        params.put_name_key(checksums::Name{0U}, career.sound);
        params.push_float("vol", career.volume);
        params.push_float("pitch", career.pitch);
        const bool was_on = style_state().voice_on;
        style_state().voice_on = false; // (its own sound: not voiced again)
        commands::cfunc_play_sound(&params, script::Context());
        style_state().voice_on = was_on;
        params.get_clear();
        return;
    }
    const Voice& open = skin().open;
    if (open.sound == nullptr) {
        return;
    }
    script::Struct params;
    params.put_name_key(checksums::Name{0U}, checksums::hash_from_text(open.sound));
    params.push_float("vol", open.volume);
    params.push_float("pitch", open.pitch);
    commands::cfunc_play_sound(&params, script::Context());
    params.get_clear();
}

} // namespace frontend::new_frontend::style
