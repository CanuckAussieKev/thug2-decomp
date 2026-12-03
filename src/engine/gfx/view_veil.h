#pragma once

#include <span>

namespace render {
class Geom;
class RenderModel;
}

// NOT ORIGINAL - geometry left out of the frame's picture (photo mode: the skater - devtools/photo_mode.h): a tool
// hands it over once a frame, before the frame is drawn, and the renderer then draws the frame as if it weren't there -
// not in the raster passes, not in its shadows (the shadow texture's caster draw), not in the ray-traced scene (no
// reflection, shadow or bounce light of it; render_pc/pc_instance.h instance_drawn is the one test every draw and the
// ray tracing's record read). Nothing of the geometry or its object changes: the model stays shown to the game, its
// scripts and its simulation - the veil is the picture's alone, and gone when it isn't handed over again.
namespace render::view_veil {

// The geometries veiled from now on (in place of those handed over before; none: nothing veiled). They must stay until
// the frame is drawn - the tool hands them over each frame.
void set_geoms(std::span<Geom* const> geoms);
// Every geometry of `model` added to them.
void add_model(RenderModel* model);
void clear();

// --- the renderer's side ---
std::span<Geom* const> geoms();
// A number that changes whenever the veiled geometries are handed over (the renderer's own lookup made again then).
[[nodiscard]] unsigned serial();

} // namespace render::view_veil
