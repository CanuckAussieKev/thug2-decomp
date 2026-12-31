#pragma once

namespace ext {
class Extension;
}

// NOT ORIGINAL - the Lights mode (round LD3, docs/design/lights-data.md section 4) - engine/gfx/lights_mode.h is how the
// level editor (View > Lights, L) and photo mode (L) open it; this is the one implementation.
//
// What it shows: every surface of the level's light file outlined and tinted in its light's colour, over everything
// (visible through what stands in front); a light that is off now in grey; the surface the pointer is on (the camera ray's hit - `rt
// probe`'s trace) outlined yellow, with its light or NO LIGHT and the draft's note; the selection white; the copies of the
// selected fixture cyan (SAME LAMP EVERYWHERE). Near lights are labelled with their id.
//
// What it edits (the panel, LIGHTS): the selected surface's light - GLOWS (off: untagged - the light taken out of the
// file; on for a surface without one: a new light, a bulb, lighting its surroundings at once), COLOUR (a black body's
// Kelvin, or a picked colour), BRIGHTNESS (lumens on a log slider; BULB 800, TUBE 2 500, STREET LIGHT 12 000, HIGH BAY
// 25 000, FLOOD 60 000; the luminance it gives beside it), LIGHTS UP (down / up / both - the light file's faces, its own
// whatever the material: front / back / both on an upright surface), SHAPE (LIT PARTS - the texture's lamp texels - or
// WHOLE), ON (ALWAYS, AT NIGHT, WITH THE LEVEL - its light node); SAME LAMP EVERYWHERE finds every copy of the fixture
// (its shape - light_file.h same_light_shape) and APPLY TO ALL gives them this light. The list of the level's lights
// (brightest first, stale ones red) jumps to one. SAVE writes thug2-decomp-lights\<scene>.json (the light file's writer:
// a stable order, a readable diff); UNDO takes back one edit. Each edit goes through the emission writer as a reading
// does (rt_light_world.h edit_light_file): the touched stores are rewritten at once, no reload; `lights reload` (the
// console) reads the saved file again.
//
// Photo mode's: its own ImGui frame over the clean picture - the cursor shown, the camera looking while the right
// button is held - left out of screenshots (engine/ext/extension.h picture_wanted).
namespace render::lights_mode {

ext::Extension& extension();

} // namespace render::lights_mode
