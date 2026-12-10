#pragma once

// NOT ORIGINAL - (round GLAZING) the level's openings for light as its light file names them (engine/gfx/light_file.h
// `glazing` and `seals`, docs/design/lights-data.md): painted windows made glass and light-only seals.
//
// Glazing: a painted window - a wall texture with its panes drawn on it (THPS3's Foundry: its clerestories, 9 blue panes in
// a frame, on an opaque material) - is drawn with a glazed copy of its texture, its glass texels' alpha 0, and an alpha
// test that cuts them (the material's alpha reference at least kGlazedAlphaRef). It is the cut-out path every consumer
// already takes - the draws' alpha test, the rays' (cutout_kept), the opacity micromaps (baked again from the new texture)
// - so the sky is seen through the panes and the sun's and the sky's light come in: thin glass counted as an opening for
// light (UE5 Lumen, RTX Remix: translucent glass doesn't block the sky light). The material is glazed the first time the
// rays meet it (before its first read for them: its instances are cut-outs from the start) and glazed again or put back
// when the file's glazing changes (a reading, an edit); its own texture is kept and put back - the game's material changed
// only while the level is lit by its file. Only with ray tracing (rt_record calls it).
//
// Seals: each seal's polygon a mesh of its own in the rays (rt::kLightOnly - vulkan_rt_scene.h kMaskLightOnly): opaque and
// black for every light ray (the sun's, the sky's, the lamps', the bounce light's, the path tracer's), never a camera ray's
// or a reflection's, never drawn, no collision - UE5's shadow-only proxy.
#include <cstdint>

namespace render {

struct MaterialRef;
namespace rt {
class RayTracing;
}

namespace rt_openings {

// The least alpha reference a glazed material is drawn with (its glass texels' alpha 0, the rest 255: any between cuts
// the same, filtered edges at half).
inline constexpr uint8_t kGlazedAlphaRef = 128;

// Each frame before the record (rt_record): the level file's openings looked at once (rt_light_world.h openings_now).
void begin_frame();
// `material` glazed as the level's light file says now (or put back when it no longer says so) - rt_record, before the
// material's id is taken for a mesh it records. Cheap when the level's file glazes nothing and nothing is glazed.
void glaze(MaterialRef* material);
// A material destroyed: what was kept for it forgotten (its glazed texture released when no other material draws with it).
void material_released(const MaterialRef* material);
// The level file's seals put in the frame record (an instance each frame of the mesh made from them - made again when
// they change).
void record_seals(rt::RayTracing& rt);
// A device reset or the meshes forgotten (rt_record forget_meshes): the seals' mesh and buffer released (made again).
void forget_meshes(rt::RayTracing& rt);

} // namespace rt_openings
} // namespace render
