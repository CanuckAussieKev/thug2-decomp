#pragma once

#include <cstdint>
#include <optional>

#include "engine/gfx/material_kinds.h"
#include "engine/gfx/rt_material_table.h"
#include "gpu_vulkan/ff_key.h"
#include "gpu_vulkan/ff_uniforms.h"
#include "gpu_vulkan/gpu_vulkan.h"

// NOT ORIGINAL - per-pixel lighting and material kinds on the Vulkan Gpu ([Graphics] rt_pbr;
// docs/design/vulkan.md "Per-pixel lighting and material kinds"). With it on:
//   - the textures' material kinds (formats/material_kind_format.h) are taken: this installs engine/gfx/
//     material_kinds.h's MaterialKinds, render_pc attaches each texture's kind as its dictionary loads, and it is kept
//     until the texture is let go of. A kind picks a row of the material table (rt_material_table.h): one roughness, one
//     F0, one metalness for the whole material - no per-texel maps, the texture itself is untouched;
//   - a draw whose program ends with the vertex colour (ff_key.h kSurface*: kMaterial, kTextureVertexX4,
//     kTextureConstantAlpha) is lit per pixel when its first texture has a kind (the world, objects), or - without one,
//     as a painted surface - when it is lit by lights and has normals (objects: Direct3D 9's vertex lighting per pixel).
//     The normal is the mesh's own, smoothed where its vertices share one. ff_shaders.cpp writes the shaders (its
//     "per-pixel lighting" comment has the formulas); SurfaceUniforms (ff_uniforms.h) is their block.
//   - a character model's skin, cloth, denim and hair, lit by the draw's lights, are shaded as those (ff_key.h
//     kMaterialSkin / kMaterialCloth / kMaterialHair) with the table's constants.
// With it off nothing here runs: no kinds are read and every key's surface bits stay 0 - the shaders are the same as
// without this file.
//
// The ray-traced effects (reflections, GI) read the same kinds: material_kind_of() makes the material table's record
// (vulkan_rt_materials.h).
namespace render {
struct GpuStateBlock;
} // namespace render

namespace render::vulkan {

struct Texture;
struct Backend;

// (RtPbrSettings, set_rt_pbr_settings: gpu_vulkan.h)

// A draw's per-pixel lighting: the key's surface and material bits, and its material.
struct SurfaceDraw {
    uint8_t flags = 0;    // FragmentKey::surface
    uint8_t material = 0; // FragmentKey::material
    // (round M) the material's kind (rt_material_table.h: its F0, roughness, scatter, sheen) and, for hair, whether its
    // strands run along u; traced: a surface of a known kind the reflections pass may trace (not a model's)
    rt::MaterialKind kind = rt::MaterialKind::kPainted;
    float roughness = rt::material_values(rt::MaterialKind::kPainted).roughness;
    bool strands_u = false;
    bool traced = false;
    // (round MATALB) the factor its texture's colour takes to be its kind's albedo (rt_material_table.h
    // material_albedo_scale: the texture's mean albedo held in the kind's measured range; 1 where it isn't known)
    float albedo_scale = 1.0F;
};
// What `block`'s draw with `key` gets (all 0 with rt_pbr off): call with the backend's lock held.
[[nodiscard]] SurfaceDraw surface_draw(const GpuStateBlock& block, const ShaderKey& key);
// The draw's SurfaceUniforms (`vertex` is its VertexUniforms: the lights in camera space; `frame` the frame's serial:
// the sun is looked up once a frame). The draw thread only.
void fill_surface_uniforms(const GpuStateBlock& block, const VertexUniforms& vertex, const SurfaceDraw& draw, uint64_t frame,
                           SurfaceUniforms* uniforms);
// `colour`'s material kind; none without one or with rt_pbr off.
[[nodiscard]] std::optional<surface::TextureKind> material_kind_of(const Texture* colour);
// `colour` is being destroyed: its kind forgotten.
void forget_material_kind(const Texture* colour);
// The kinds attached since the device was made (the log; checks).
[[nodiscard]] uint64_t material_kinds_attached();

} // namespace render::vulkan
