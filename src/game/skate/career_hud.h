#pragma once

#include <cstdint>

#include "engine/script/param_struct.h"

namespace script {
class Context;
} // namespace script

namespace frontend {
class ImageWidget;
class UiWidget;
} // namespace frontend

// NOT ORIGINAL (round CAREERHUD) - a ported career's HUD in its source game's look. The converter's pipeline
// (thug2-content-pipeline menu_level/ported_career_hud.ts) writes each source game's HUD profile into the career's
// ported_careers entry as `hud`:
//   scripts={<THUG2 HUD script>=<its own> ...}  the profile's versions of THUG2's panelstuff.qb HUD scripts
//                       (create_panel_stuff, the trick string's, the balance meter's): each THUG2 one starts with
//                       `if PortedCareer_HudScript name=<itself> { <hud_script> <...> return }` in the overlay.
//                       They make the same screen elements by the same ids, in the source game's layout, pictures and
//                       fonts; the engine keeps driving them by id as for THUG2's.
//   balance_meter_info={...}                    the balance / manual meter's positions and arrow track (THUG2's
//                       global's form - PointTally::setup_balance_meter reads it in place of the global).
//   special_bar_colors=[...] special_bar_interpolator_rate=<f>   the special bar's colours (THPS4: its globals).
//   end_circles={offset=(x, y) rgba=[r g b a] ramp=[r g b a] scale=(base, add)}   (THPS3) the meter's parts drawn
//                       about its middle in the meter's own frame - its bar (the_balance_meter), the arrow on the
//                       track, a circle at each end ((-x, y), (x, y)) coloured rgba + v * ramp and sized base + v * add,
//                       v the lean towards its side (0 - 1). THPS3.exe 0x00459CA0.
//   special_segments={id=<checksum> segments=<n> fill=<f> rgba=[..] special_rgba=[..] special_ramp=[..]
//                       pulse_frames=<n> pulse_step=<f>}   (THPS3) the special meter as lit segments (elements id + 0
//                       ... id + n - 1): floor(fullness * n + fill) lit in rgba, or while the special is on a wave of
//                       special_rgba + trunc(t * special_ramp) running along them. The wave (round CAREERHUD2, as
//                       THPS3.exe 0x00458600 at 0x00458B42 - 0x00458C9B): a counter c of pulse_frames frames, moved on
//                       every frame the meter is drawn; the first lit segment's t is min(c, pulse_frames - 1 - c) *
//                       pulse_step, each next one's pulse_step further, turned back down past 1. The_special_bar_sprite
//                       is then the meter's end, not scaled.
//   pot_countdown_frames=<n>   (round CAREERHUD2) the frames from a landed combo to the trick string's countdown (the
//                       pot counted into the score: trick_text_countdown) - THPS3's text_duration; THUG2's 150 without.
//   stance_textures=[5 textures] stance_words=[5 textures]   the stance panel's picture (and, with words, its
//                       child's) for each of RiderStanceDisplay's stances (nollie, fakie, switch, pressure flipped,
//                       pressure); `none` hides the panel. (THPS3.exe 0x004A8620 and THPS4.exe 0x004C8ED0 pick the
//                       icon the same way: switch (the stance flipped from the skater's own) and nollie as two bits -
//                       switch alone its switch icon, nollie alone the nollie icon, both the fakie icon, neither none:
//                       THUG2's stances 2, 0 and 1; neither game had pressure.)
// THUG2's own modes, and careers without a `hud`, keep THUG2's HUD: every function below then gives THUG2's.
namespace modules::career_hud {

// The active ported career's HUD profile (its entry's hud), null without one.
[[nodiscard]] script::Struct* profile();
// The balance meter's info: the profile's balance_meter_info, else THUG2's global.
[[nodiscard]] script::Struct* balance_meter_info();
// The special bar's colours and their flashing's rate: the profile's, else THUG2's globals.
[[nodiscard]] script::Array* special_bar_colors();
[[nodiscard]] float special_bar_rate();
// Every skater's score re-reads the meter's positions and the special bar's colours: a career began or ended.
void refresh();
// (end_circles) The meter's parts placed after PointTally::place_balance_gauge placed THUG2's: the arrow at `offset`
// (the arrow track's point, x signed by the lean's side) in the meter's frame, the circles at the ends. False (THUG2's
// placement stands) without end_circles.
bool place_meter_parts(frontend::ImageWidget* meter, float lean, float offset_x, float offset_y, bool manual);
// (special_segments) The special meter drawn as segments: `fullness` 0 - 1. False (THUG2's bar) without them.
bool show_special_segments(float fullness, bool special_on);
// The frames from a landed combo to its countdown: the profile's pot_countdown_frames, else `thug2_frames`.
[[nodiscard]] int pot_countdown_frames(int thug2_frames);
// The stance panel's picture (and its word's) for stance `stance` (0 - 4): false without a profile's stances.
// `texture` 0: hidden.
bool stance_textures(int stance, uint32_t* texture, uint32_t* word);

// PortedCareer_HudScript name=<name> - condition: the active career's HUD has its own script in place of THUG2's
// `name`: given as hud_script.
bool cfunc_hud_script(script::Struct* params, script::Context context);

} // namespace modules::career_hud
