#pragma once

#include <span>
#include <vector>

namespace render {
class Geom;
class RenderModel;
}

// NOT ORIGINAL - (round CASSETTE3) geometry drawn only within a centred frame of the view: another game's screen inside
// ours. A ported career's front-end models were laid out for THPS3's 4:3 screen, and its screen's edge cut a cassette
// that stood across it; on a wider view they are cut at that 4:3 frame's edge (port decision D-95d). A tool hands its
// geometries over (each frame it is up), with the frame's width / height; the renderer's view passes draw their
// instances cut at the viewport's centred frame of that shape (Gpu::set_frame_aspect - the backend's scissor: the
// prepass, the shading and the classic draws alike, so both renderers show the same cut picture). The picture's cut
// alone: the geometry stays whole for the game, its shadow texture's caster draw and the rays' secondary scene.
namespace render::view_frame {

// The geometries cut from now on (in place of those handed over before; none: nothing cut) and the frame's width /
// height. They must stay until the frame is drawn, or be taken back first (clear).
void set_geoms(std::span<Geom* const> geoms, float aspect);
// Every geometry of `model` added to `out`.
void geoms_of(RenderModel* model, std::vector<Geom*>* out);
void clear();

// --- the renderer's side ---
std::span<Geom* const> geoms();
[[nodiscard]] float aspect();
// A number that changes whenever the cut geometries are handed over differently (the renderer's own lookup made again
// then).
[[nodiscard]] unsigned serial();

} // namespace render::view_frame
