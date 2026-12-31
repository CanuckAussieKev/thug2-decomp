#pragma once

#include <optional>

#include "engine/gfx/gpu_handles.h"
#include "engine/gfx/rt_material_table.h"

// NOT ORIGINAL - material kinds' contract (docs/design/vulkan.md "Per-pixel lighting and material kinds"): what each of
// the game's textures shows - its row of the material table - handed to a backend that lights per pixel. render_pc reads
// a dictionary's kinds (formats/material_kind_format.h) as it loads its textures and attaches each to its texture; the
// backend keeps it with the texture (and lets it go with it). API-neutral: no Vulkan here. Direct3D 9 installs none
// (material_kinds() is null: nothing is read); the Vulkan Gpu installs one with [Graphics] rt_pbr=1.
namespace render::surface {

struct TextureKind {
    rt::MaterialKind kind = rt::MaterialKind::kPainted;
    bool model = false;     // a character model's texture
    bool strands_u = false; // (hair) its strands run along u, else along v
    // (round MATALB) the texture's texels' mean albedo, linear (0: not measured) - what its kind's measured range
    // calibrates (rt_material_table.h material_albedo_scale)
    float mean_albedo = 0.0F;
    // the surface's roughness where it isn't its kind's (the checks' mirrors and rough surfaces; no file holds one)
    std::optional<float> roughness = std::nullopt;
    bool operator==(const TextureKind&) const = default;
};

// The roughness a surface of this kind is lit with, whole.
[[nodiscard]] inline float roughness_of(const TextureKind& texture)
{
    return texture.roughness.value_or(rt::material_values(texture.kind).roughness);
}

class MaterialKinds {
public:
    MaterialKinds() = default;
    virtual ~MaterialKinds() = default;
    MaterialKinds(const MaterialKinds&) = delete;
    MaterialKinds& operator=(const MaterialKinds&) = delete;
    MaterialKinds(MaterialKinds&&) = delete;
    MaterialKinds& operator=(MaterialKinds&&) = delete;
    // `colour`'s kind; a texture given a second one keeps the new one.
    virtual void attach(GpuTexture* colour, const TextureKind& kind) = 0;
};

// The installed backend (null: none - material kinds are not read).
MaterialKinds* material_kinds();
void set_material_kinds(MaterialKinds* kinds);

} // namespace render::surface
