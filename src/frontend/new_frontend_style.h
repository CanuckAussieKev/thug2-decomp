#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

// NOT ORIGINAL - the new front end's style system (round GAMEUI): one set of tokens every screen draws with - the
// colours, the surfaces' texture (grip-tape grain, halftone wash, noise), the display face's wear, the motion curves
// (the screen's slam in, the rows' stagger, the selection's snap and bounce, the idle drift and the neon's flicker)
// and the menu sounds. A set of tokens is a skin; the house skin is THUG2's, and a ported career's entry names its own
// (the overlay's ported_careers entry `skin` - data, never a per-screen branch). Nothing here draws: the paint code
// (new_frontend_draw_*) reads the tokens; new_frontend.cpp picks the skin and runs the clock.
namespace script {
class Struct;
}

namespace frontend::new_frontend::style {

// A menu sound: the game's menu sound name it voices (its PlaySound checksum's name) and the skin's sound for it.
struct Voice {
    const char* cue = nullptr;   // the game's sound ("SK6_Menu_Select")
    const char* sound = nullptr; // the skin's (a sound the game keeps loaded - FLAG_PERM - in every mode)
    float volume = 100.0F;       // percent of the volume the script asked for
    float pitch = 100.0F;        // percent
};
constexpr int kVoices = 4;

struct Skin {
    std::string_view id; // "thug2", "thps3", "thps4" (the career entry's `skin`)
    // Colours (ARGB): the accent (the selected row's tape, the cuts, the wipe), the ink on it; the stickers' paper and
    // ink; the neon (the kicker over the big name); the ground; the halftone's ink.
    uint32_t accent;
    uint32_t accent_ink;
    uint32_t sticker;
    uint32_t sticker_ink;
    uint32_t neon;
    uint32_t ground;
    uint32_t halftone_ink;
    // Surfaces (0 - 1): the grip-tape grain over the column, the halftone wash behind the panels, the noise over the
    // whole screen; the display face's wear (the specks and scratches baked into its glyphs - 0: clean).
    float grain;
    float halftone;
    float noise;
    float wear;
    // Motion: the screen's slam (design px it comes from, the left), the rows' stagger (s between two), the entrance's
    // length (s), the overshoot of every snap (a back-out curve's s; 0: none); the selected row's tilt (degrees) and
    // its growth (a fraction of its size); the idle drift's period (s) and the neon's flicker (how often, s).
    float slam;
    float stagger;
    float entrance;
    float overshoot;
    float tilt;
    float lift;
    float drift_period;
    float flicker_every;
    std::array<Voice, kVoices> voices; // (a cue without one: the game's sound)
    Voice open; // a screen coming up (no cue: played by the front end itself)
};

// The skins (the house first).
[[nodiscard]] const Skin& house_skin();
[[nodiscard]] const Skin* find_skin(std::string_view id);
// The skin in use, and the one asked for (empty or unknown: the house's - an unknown id logged once). `entry`: the
// ported career's entry naming it (null: none) - its own parts of the skin, its game's (round UISKATER; the overlay's
// ported_careers, thug2-content-pipeline career_skin.ts): `skin_fonts` {display= body=} its game's menu fonts (bitmap
// fonts, data paths) and `menu_sounds` {<role>={file= vol= pitch= load_vol= load_pitch=}} its game's menu sounds -
// up / down (the highlight moving), choose, back, sideways (a value changed), open (a screen coming up). The sounds are
// loaded once (kept loaded); a role the entry hasn't keeps the skin's voice.
[[nodiscard]] const Skin& skin();
void use_skin(std::string_view id, script::Struct* entry = nullptr);
// The career's bitmap font for the display face (`display`) or the body ("": none - the skin's own faces).
[[nodiscard]] const std::string& skin_font(bool display);
// (round FONT2) The largest scale the career's game drew that font with (the entry's skin_fonts display_scale /
// body_scale; 0: not given) and the height of the screen it placed it on (screen_lines; 0: not given).
[[nodiscard]] float skin_font_scale(bool display);
[[nodiscard]] float skin_font_lines();

// The style's clock: seconds since the front end first drew (advance once a frame).
void advance(float dt);
[[nodiscard]] float now();

// Curves. settle: 0 - 1 with the skin's overshoot (a back-out: past 1 and back), for snaps; ease_in_out: a smooth step.
[[nodiscard]] float settle(float fraction);
[[nodiscard]] float settle(float fraction, float overshoot);

// A part of a screen coming in: `opened` seconds since the screen came up, `order` its place in the stagger (0 the
// header; rows 1...). Its slide (design px from the left - negative: still coming) and its opacity.
struct Entrance {
    float dx;
    float alpha;
};
[[nodiscard]] Entrance entrance(float opened, int order);
// The right side's words come the other way, a beat later.
[[nodiscard]] Entrance entrance_right(float opened);

// Idle life: the drift's 0 - 1 - 0 phase (the art's pan, the textures' slide) and the neon's brightness now (1 mostly,
// a short stutter now and then - never off long enough to cost reading).
[[nodiscard]] float drift();
[[nodiscard]] float neon();

// The menu voice (engine/sound/menu_voice.h) for the skin in use: set once. `on`: whether the menus are ours now (the
// voice leaves every sound alone otherwise - a level's own use of a menu sound).
void install_voice();
void set_voice_on(bool on);
// A screen came up: the skin's open sound - for a level's pause menu (`pause`) in a career whose game opened its pause
// with a sound of its own, that one (the entry's menu_sounds pause_open; THUG2's pause opening cues silent then -
// round T4GOALS3, port decision D-98).
void play_open(bool pause);

} // namespace frontend::new_frontend::style
