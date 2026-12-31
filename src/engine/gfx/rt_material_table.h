#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "base/core/checked_index.h"
#include "engine/gfx/rt_brdf.h"

// NOT ORIGINAL - round M: the material table (docs/design/vulkan.md "One light model: the BRDF and the material table").
// A surface's light model needs its albedo, F0 and roughness (rt_brdf.h) and its normal; the weather rounds need how much
// light and air a sheet of it lets through. The normal is the mesh's own; the albedo is the texture's colour. Everything
// else comes from the surface's KIND - what it is made of - here: one value for the whole material, the real material's,
// with where each comes from. Nothing in it is tuned to a look. Which kind a texture shows is worked out offline
// (tools/material_kinds) and read beside the textures (material_kinds.h).
//
// Each value's source, by its kind (the `source` text names the publication or measurement):
//   - "scan": the mean roughness measured over a CC0 photogrammetry scan of the material (Poly Haven, 2026-11-17, its 1K
//     roughness map; p10 - p90 in the comment);
//   - "index": F0 from the refractive index, ((n - 1) / (n + 1))^2;
//   - "measured": a measured value from the cited paper or standard;
//   - "geometry": derived from the object's dimensions (stated);
//   - "unmeasured": no measured source found - a typical value for the kind, listed in round M's record for a measurement
//     to replace.
namespace render::rt {

enum class MaterialKind : uint8_t {
    kPainted = 0, // painted or unclassified surfaces
    kAsphalt,
    kConcreteSmooth,
    kConcreteRough,
    kBrick,
    kStone, // rock, cobbles, stone blocks
    kMetal, // street steel and iron (galvanised, painted over or bare)
    kWood,
    kGround, // dirt, sand
    kGrass,  // grass, leaves, plants
    kTile,   // glazed ceramic tiles, polished floors
    kPlaster,
    kGravel,
    kGlass,
    kWater,
    kSkin,
    kCloth,
    kDenim,
    kLeather,
    kRubber,
    kHair,
    // (added for the reflections) a clear lacquer over a finish - car paint's clear coat, varnish: what a surface the game
    // draws with an environment map (its shine) and whose texture has no known kind is taken to be
    kLacquer,
    kChainLink, // (round W) a chain-link fence's woven wire
    kGrating,   // (round W) a bar grating (walkways, drains, vents)
    kSnow,       // (round W) fresh snow
    kSnowPacked, // (round W) snow packed by wheels and feet
    kCount,
};
inline constexpr std::size_t kMaterialKindCount = static_cast<std::size_t>(MaterialKind::kCount);

struct MaterialValues {
    std::string_view name;
    float index = 1.5F;                  // the dielectric's refractive index (0: a metal - metal_f0)
    brdf::Rgb metal_f0{};                // (metals) F0 per channel
    // perceptual. The streets' kinds (asphalt to gravel): the mean over the textures of the game's levels that show the
    // kind, as they were drawn when each texel had its own - so a street keeps the gloss it had; the scan named in
    // `source` is one real sample's, for comparison
    float roughness = 0.5F;
    std::array<float, 2> albedo{};       // the range real samples' diffuse albedo falls in (reference, not shading input)
    brdf::Rgb scatter_mm{};              // the diffuse mean free path per channel (subsurface scattering), mm
    brdf::Rgb sheen{};                   // the sheen's colour (fibres at grazing angles)
    float sheen_roughness = 0.0F;
    float light_transmission = 0.0F;     // the share of light a sheet of it lets through (cut-outs: their texture's alpha)
    float air_transmission = 0.0F;       // the share of its area open to air (cut-outs: their texture's alpha)
    std::string_view source;
};

// Jensen, Marschner, Levoy, Hanrahan 2001, "A Practical Model for Subsurface Light Transport" - skin1's measured
// coefficients (mm^-1): sigma_s' (0.74, 0.88, 1.01), sigma_a (0.032, 0.17, 0.48); the diffuse mean free path
// 1 / sigma_tr, sigma_tr = sqrt(3 sigma_a (sigma_a + sigma_s')): (3.67, 1.37, 0.68) mm.
inline constexpr brdf::Rgb kSkinScatterMm{3.67F, 1.37F, 0.68F};

inline constexpr std::array<MaterialValues, kMaterialKindCount> kMaterialTable{{
    {.name = "painted",
     .index = 1.5F,
     .roughness = 0.72F,
     .albedo = {0.05F, 0.85F},
     .source = "index: binders (acrylic, alkyd) n ~1.5; roughness unmeasured; albedo: paints span black to white"},
    {.name = "asphalt",
     .index = 1.6F,
     .roughness = 0.87F,
     .albedo = {0.04F, 0.18F},
     .source = "scan: asphalt_02 roughness 0.770 (p10 0.69, p90 0.84); index: bitumen n ~1.6; albedo: LBNL Heat Island "
               "Group (fresh 0.04-0.05, aged 0.1-0.18)"},
    {.name = "concrete_smooth",
     .index = 1.5F,
     .roughness = 0.77F,
     .albedo = {0.25F, 0.45F},
     .source = "scan: concrete_floor_02 roughness 0.517 (p10 0.49, p90 0.55); albedo: LBNL (Portland cement concrete "
               "0.25-0.45)"},
    {.name = "concrete_rough",
     .index = 1.5F,
     .roughness = 0.85F,
     .albedo = {0.2F, 0.4F},
     .source = "scan: granular_concrete roughness 0.754 (p10 0.75, p90 0.76); albedo: LBNL"},
    {.name = "brick",
     .index = 1.5F,
     .roughness = 0.82F,
     .albedo = {0.2F, 0.4F},
     .source = "scan: brick_wall_02 roughness 0.789 (p10 0.76, p90 0.81); albedo: Oke 1987, Boundary Layer Climates "
               "(brick 0.2-0.4)"},
    {.name = "stone",
     .index = 1.55F,
     .roughness = 0.78F,
     .albedo = {0.15F, 0.4F},
     .source = "scan: rock_04 roughness 0.956 (p10 0.90, p90 1.0); index: quartz / calcite n 1.55"},
    {.name = "metal",
     .index = 0.0F,
     .metal_f0 = {0.56F, 0.57F, 0.58F},
     .roughness = 0.54F,
     .albedo = {0.0F, 0.0F},
     .source = "measured: iron F0 (0.56, 0.57, 0.58) (Hoffman 2013, SIGGRAPH Physically Based Shading course; "
               "Real-Time Rendering 4th ed. table 9.2); scan: metal_plate roughness 0.589 (p10 0.49, p90 0.70)"},
    {.name = "wood",
     .index = 1.53F,
     .roughness = 0.67F,
     .albedo = {0.1F, 0.5F},
     .source = "scan: fine_grained_wood roughness 0.891 (p10 0.87, p90 0.91); index: cellulose n 1.53"},
    {.name = "ground",
     .index = 1.5F,
     .roughness = 0.92F,
     .albedo = {0.1F, 0.4F},
     .source = "scan: dirt roughness 0.944 (p10 0.93, p90 0.96); albedo: Oke 1987 (dry soil 0.2-0.35, dark soil 0.1, "
               "sand 0.4)"},
    {.name = "grass",
     .index = 1.45F,
     .roughness = 0.78F,
     .albedo = {0.15F, 0.26F},
     .light_transmission = 0.1F,
     .air_transmission = 0.0F,
     .source = "scan: sparse_grass roughness 0.943 (p10 0.92, p90 0.96); index: leaf cuticle n ~1.45; albedo: Oke 1987 "
               "(grass 0.16-0.26); light transmission: a leaf's in the visible ~0.1 (Gates et al. 1965, Applied Optics 4)"},
    {.name = "tile",
     .index = 1.5F,
     .roughness = 0.46F,
     .albedo = {0.3F, 0.8F},
     .source = "scan: interior_tiles roughness 0.696 (p10 0.67, p90 0.72); index: glaze (silicate glass) n ~1.5"},
    {.name = "plaster",
     .index = 1.5F,
     .roughness = 0.74F,
     .albedo = {0.4F, 0.85F},
     .source = "scan: plastered_wall roughness 0.912 (p10 0.91, p90 0.92); index: gypsum / lime n ~1.52"},
    {.name = "gravel",
     .index = 1.55F,
     .roughness = 0.88F,
     .albedo = {0.15F, 0.35F},
     .source = "scan: gravel_floor roughness 0.506 (p10 0.46, p90 0.55)"},
    {.name = "glass",
     .index = 1.52F,
     .roughness = 0.0F,
     .albedo = {0.0F, 0.0F},
     .light_transmission = 0.89F,
     .air_transmission = 0.0F,
     .source = "index: soda-lime float glass n 1.52; roughness: a polished float surface (nm-scale: the numerical floor); "
               "light transmission: 4 mm clear float glass's visible transmittance ~0.89 (EN 410)"},
    {.name = "water",
     .index = 1.333F,
     .roughness = 0.0F,
     .albedo = {0.0F, 0.0F},
     .light_transmission = 1.0F,
     .air_transmission = 0.0F,
     .source = "index: water n 1.333 (IAPWS); a calm surface (the wind's waves are the water's own model)"},
    {.name = "skin",
     .index = 1.4F,
     .roughness = 0.55F,
     .albedo = {0.1F, 0.6F},
     .scatter_mm = kSkinScatterMm,
     .source = "index: skin n 1.4 (Tuchin, Tissue Optics); scatter: Jensen et al. 2001 skin1 (above); roughness "
               "unmeasured"},
    {.name = "cloth",
     .index = 1.53F,
     .roughness = 0.88F,
     .albedo = {0.03F, 0.85F},
     .sheen = {0.04F, 0.04F, 0.04F},
     .sheen_roughness = 0.6F,
     .source = "index: cellulose / polyester n 1.53-1.57 (the fibres' reflectance, the sheen's colour (0.04)); "
               "roughness and the sheen's roughness unmeasured"},
    {.name = "denim",
     .index = 1.53F,
     .roughness = 0.85F,
     .albedo = {0.03F, 0.6F},
     .sheen = {0.04F, 0.04F, 0.04F},
     .sheen_roughness = 0.75F,
     .source = "index: cotton (cellulose) n 1.53 (the sheen's colour); roughness unmeasured"},
    {.name = "leather",
     .index = 1.5F,
     .roughness = 0.45F,
     .albedo = {0.03F, 0.5F},
     .source = "index: a finished leather's lacquer n ~1.5; roughness unmeasured"},
    {.name = "rubber",
     .index = 1.52F,
     .roughness = 0.75F,
     .albedo = {0.02F, 0.5F},
     .source = "index: natural rubber n 1.52; roughness unmeasured"},
    {.name = "hair",
     .index = brdf::kHairIndex,
     .roughness = 0.42F,
     .albedo = {0.02F, 0.6F},
     .source = "index: keratin n 1.55, cuticle tilt -5 to -10 degrees (Marschner et al. 2003); roughness unmeasured"},
    {.name = "lacquer",
     .index = 1.5F,
     .roughness = 0.25F,
     .albedo = {0.02F, 0.9F},
     .source = "index: acrylic / polyurethane clear coats and varnishes n ~1.5; roughness unmeasured: a glossy finish's "
               "lobe of GGX alpha 0.0625 (about 0.06 rad), the earlier clear coat's - for a measurement to replace"},
    // (round W - the air's transport) screens: what a sheet of them lets through is their open area
    {.name = "chain_link",
     .index = 0.0F,
     .metal_f0 = {0.56F, 0.57F, 0.58F},
     .roughness = 0.59F,
     .albedo = {0.0F, 0.0F},
     .light_transmission = 0.86F,
     .air_transmission = 0.86F,
     .source = "geometry: ASTM F668 / CLFMI standard fence fabric - 2 in (50.8 mm) mesh of 9 gauge (3.76 mm) galvanised "
               "wire: open area (1 - 3.76 / 50.8)^2 = 0.857 for light and air alike; F0 as street steel, roughness the metal plate's scan"},
    {.name = "grating",
     .index = 0.0F,
     .metal_f0 = {0.56F, 0.57F, 0.58F},
     .roughness = 0.59F,
     .albedo = {0.0F, 0.0F},
     .light_transmission = 0.79F,
     .air_transmission = 0.79F,
     .source = "geometry: NAAMM MBG 531 welded bar grating 19-W-4 - 3/16 in bars at 1-3/16 in centres, cross bars 1/4 in "
               "at 4 in: open area (1 - 4.76 / 30.2) x (1 - 6.35 / 101.6) = 0.79; F0 as street steel, roughness the metal plate's scan"},
    // (round W) snow lit through the one light model: ice grains (their facets the specular, the light scattered among
    // them the diffuse)
    {.name = "snow",
     .index = 1.31F,
     .roughness = 0.9F,
     .albedo = {0.8F, 0.92F},
     .source = "measured: fresh snow's visible albedo 0.8 - 0.92 (Warren 1982, Reviews of Geophysics 20, 'Optical "
               "properties of snow'); index: ice n 1.31 (Warren and Brandt 2008); roughness unmeasured - fresh snow reflects "
               "nearly as a diffuser, its grains' facets in every direction"},
    {.name = "snow_packed",
     .index = 1.31F,
     .roughness = 0.6F,
     .albedo = {0.6F, 0.8F},
     .source = "measured: old and compacted snow's albedo 0.6 - 0.8 (Warren 1982 - the grains grown and pressed together); "
               "index: ice n 1.31; roughness unmeasured - a pressed surface is smoother than powder"},
}};

[[nodiscard]] inline const MaterialValues& material_values(MaterialKind kind)
{
    return core::at(kMaterialTable, static_cast<std::size_t>(kind));
}
// A kind's F0 per channel: a metal's measured F0, a dielectric's from its index.
[[nodiscard]] inline brdf::Rgb material_f0(MaterialKind kind)
{
    const MaterialValues& values = material_values(kind);
    if (values.index <= 0.0F) {
        return values.metal_f0;
    }
    const float f0 = brdf::f0_of_index(values.index);
    return {f0, f0, f0};
}
[[nodiscard]] inline bool material_is_metal(MaterialKind kind) { return material_values(kind).index <= 0.0F; }
// (round W) A kind's typical albedo: the middle of its range (where a surface has no texture to say - the snow).
[[nodiscard]] inline float material_albedo(MaterialKind kind)
{
    const MaterialValues& values = material_values(kind);
    return 0.5F * (values.albedo[0] + values.albedo[1]);
}

// (round MATALB - a surface's reflectance from its texture and material alone) The factor a texture's colour takes to be
// its kind's albedo: a texture whose texels' mean albedo `mean` (linear luminance, material_kind_format.h's mean_albedo -
// tools/material_kinds measures it) lies within the measured range of its kind (`albedo` above) is the albedo as painted
// (1); one outside it is brought to the range's nearest end, its texels' spread kept. Base-colour validation against measured
// ranges as PBR pipelines do it (Lagarde & de Rousiers 2014, "Moving Frostbite to Physically Based Rendering", the
// albedo range check; Substance's PBR Validate, Unreal's base-colour view) - here applied, not only shown. 1 where the
// mean isn't known or the kind has no diffuse range (metals, glass, water: their colour is
// F0 or their own model). The original's vertex colours never enter an albedo: they are the original's light.
[[nodiscard]] inline float material_albedo_scale(MaterialKind kind, float mean)
{
    const std::array<float, 2>& range = material_values(kind).albedo;
    if (!(mean > 0.0F) || !(std::get<1>(range) > 0.0F)) {
        return 1.0F;
    }
    const float held = mean < std::get<0>(range) ? std::get<0>(range) : (mean > std::get<1>(range) ? std::get<1>(range) : mean);
    return held / mean;
}

// (round W) The kind a collision face's terrain says it is made of - the game's terrain names (its terrain table,
// TERRAIN_*: what the skater's wheels sound like on it - so what it is made of). A terrain not listed: painted / solid.
// The air's transport (air_volume.h) reads each face's air_transmission by it: a chain-link fence and a grating let air
// through, plexiglass (glass) and everything else none.
[[nodiscard]] inline MaterialKind kind_of_terrain(std::string_view terrain)
{
    struct Named {
        std::string_view name;
        MaterialKind kind;
    };
    static constexpr std::array<Named, 22> kNames{{
        {"TERRAIN_CONCSMOOTH", MaterialKind::kConcreteSmooth}, {"TERRAIN_CONCROUGH", MaterialKind::kConcreteRough},
        {"TERRAIN_WETCONC", MaterialKind::kConcreteSmooth},    {"TERRAIN_SIDEWALK", MaterialKind::kConcreteRough},
        {"TERRAIN_METALSMOOTH", MaterialKind::kMetal},         {"TERRAIN_METALROUGH", MaterialKind::kMetal},
        {"TERRAIN_METALCORRUGATED", MaterialKind::kMetal},     {"TERRAIN_METALTIN", MaterialKind::kMetal},
        {"TERRAIN_METALFUTURE", MaterialKind::kMetal},         {"TERRAIN_METALGRATING", MaterialKind::kGrating},
        {"TERRAIN_CHAINLINK", MaterialKind::kChainLink},       {"TERRAIN_WOOD", MaterialKind::kWood},
        {"TERRAIN_WOODPIER", MaterialKind::kWood},             {"TERRAIN_BRICK", MaterialKind::kBrick},
        {"TERRAIN_TILE", MaterialKind::kTile},                 {"TERRAIN_ASPHALT", MaterialKind::kAsphalt},
        {"TERRAIN_ROCK", MaterialKind::kStone},                {"TERRAIN_GRAVEL", MaterialKind::kGravel},
        {"TERRAIN_GRASS", MaterialKind::kGrass},               {"TERRAIN_DIRT", MaterialKind::kGround},
        {"TERRAIN_WATER", MaterialKind::kWater},               {"TERRAIN_PLEXIGLASS", MaterialKind::kGlass},
    }};
    for (const Named& named : kNames) {
        if (named.name == terrain) {
            return named.kind;
        }
    }
    return MaterialKind::kPainted;
}

} // namespace render::rt
