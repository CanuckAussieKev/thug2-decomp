#pragma once

#include <cstdint>
#include <string>

namespace ext {
class Extension;
}

// NOT ORIGINAL - the lamp inventory ([debug] lamp_inventory=1, round LAMPS): which of a level's 3D objects are lamps,
// by one rule from the evidence the relit data and the game hold - no per-object or per-level list.
//
// A lamp is its fixture's object(s), its emitting surface and its light. For each of the relit data's lamps
// (engine/gfx/relit_data.h lamp_list - what the bake found: glows, self-lit and textured surfaces, pools and the level's
// light nodes, a node and its head made one by relit_adopt_game_lights):
//   - its emitting surface: the world triangles whose corners are all its emitting vertices (the data's: the surface the
//     bake confirmed - drawn with the lamp's light), else the candidate triangles it was found from (the data's emissive
//     triangles: a light card's, a self-lit or lamp-texel surface the bake didn't confirm);
//   - the objects that surface is on (the sector, the material and its first texture, a light card or not);
//   - its light: the authored light node it is (name, place, colour, reach, how bright the game has it now), the bake's
//     verdict (rt_relit.h RelitLampSource), its fixture, colour, colour temperature and flux;
//   - the surface's shape measured from its triangles (a tube - long and thin -, flat - a disc, a panel or a card - or
//     a bulb - compact), its size and area, and how far the light sits from it.
// The classes: a lamp (a surface and a light), a glow with no light (a surface the rule gives no light: no fixture's
// size, unconfirmed, never on), a light with no fixture (a light node no surface was found for), a dark light (a node
// the game never turns on). Confidence: one point each for an authored light node, a surface the bake confirmed (half
// for a candidate surface alone) and the bake's own measure of its light; a light further from its surface than its own
// size takes one away - 2.5 or more high, 1.5 medium, less low. Flags for the cases the rule may misread: a sign, neon
// or lit window by its fixture, a large surface (a window, a screen, the sky), a light card the only surface, the light
// away from its surface.
//
// Output, once a level's data is matched (each new world): thug2-decomp-lamps\<scene, 8 hex>.json beside the exe (the
// table: tools/game/lamp_inventory.ts) and a log line; and the debug view drawn over the frame - over photo mode's
// clean picture too, so the user can fly to each lamp: each lamp's surface outlined (green high, yellow medium, orange
// low; magenta a glow with no light), a light with no fixture a red cross in a circle, a dark light a grey one, a light
// away from its surface a cyan line from the surface to it; the near ones labelled with their number, fixture and
// confidence. The lights themselves are not changed (step 2 of the round).
namespace render::lamp_inventory {

ext::Extension& extension();

// The inventory's summary for the screenshot sidecar and the log ("" before one is made).
[[nodiscard]] std::string summary();

} // namespace render::lamp_inventory
