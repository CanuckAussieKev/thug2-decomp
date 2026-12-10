#pragma once

// NOT ORIGINAL - (round VCOLOUR) Whether an object model's vertex colour is its material's colour: the one rule the
// raster's per-pixel material (gpu_vulkan ff_key.h kSurfaceOwnColour - the program run with the vertex colour, not the
// game's neutral 0.5) and the rays' (rt_scene.h kOwnColour on the instance - vulkan_rt_scene.cpp hit_own_colour) both
// follow, decided once a material by render_pc's ray-tracing record (rt_record.h own_colour).
//
// One albedo definition (round ALBEDO / MATALB) keeps the vertex colour out of the albedo: on the world it is the
// original's bake - light. But some object models are painted by their vertex colours over a texture that carries no
// colour of its own - THUG2's C-O-M-B-O letters (yellow and green vertex colours over an 8x8 white texture), its
// S-K-A-T-E letters, the cars' tyres and trim (black vertex colours over 8x8 / 16x16 swatches), the menu's 3D models.
// Without the vertex colour such a model has no colour: it drew white. The rule (the user's, 2026-12-10): for objects
// only - never a world mesh -, and only where the first pass's texture is plain near-white or very small, the vertex
// colour is clearly the object's paint, not baked shading over a painted texture.
//
// The thresholds come from a survey of every object model THUG2 and the ports load (tools/vertex_colour_survey.ts - its
// constants are these; the numbers in docs/design/vulkan.md "Own colours"): the letters' and the menu models' textures
// are 8x8 flat white (luma 0.99, spread 0.00); the vehicles' paint swatches 8x8 - 16x16. The next plain textures up are
// 32x32 - 64x64 painted maps (the hats, the skaters' hands - mean luma 0.4 - 0.85), which keep their vertex colours out.
//
//   plain: the texels' mean luma (display-referred, 0 - 1) at least kPlainLeastLuma and its standard deviation at most
//          kPlainMostSpread - or no texture at all (untextured: white);
//   tiny:  at most kTinyMostTexels texels (16 x 16).
//
// (round VCOLOUR2, the user's "most authentic to the source material") ... or, whatever its texture, where the vertex
// colour is one colour over the whole material - every vertex of every mesh of the material the same colour, each channel
// within kConstantMostRange bytes: a colour that doesn't vary carries no shading, so it is the material's paint (the PT
// Cruiser's body: a 0.71 grey texture under vertex colour 0.06 - black in the original). Varying (baked) vertex colours
// stay out. The survey: 6,437 of the object models' materials carry one colour exactly (range 0), a handful 1 - 6 bytes
// (the black paint of the police cars, the Lada, the pickup, the hearse), none 7, and the next ones up (8 bytes and more)
// two-tone shading (the Javits bus, the Mini, the zoo tram) - left alone.
//   constant: ConstantColour over the material's meshes' vertex colours (rt_surface_class.h vertex_colours_in).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "base/core/checked_index.h"
#include "engine/gfx/rt_surface_class.h"
#include "engine/gfx/texel_decode.h"

namespace render::rt {

inline constexpr float kPlainLeastLuma = 0.9F;
inline constexpr float kPlainMostSpread = 0.04F;
inline constexpr uint32_t kTinyMostTexels = 16U * 16U;
inline constexpr uint8_t kConstantMostRange = 6; // (round VCOLOUR2) bytes, a channel's most less its least

// A first pass's texture as the rule reads it.
struct OwnColourTexture {
    bool textured = false; // false: untextured (white)
    bool decoded = false;  // its first level read (texel_decode.h); false: not known - not plain
    uint32_t width = 0;
    uint32_t height = 0;
    float mean_luma = 0.0F; // display-referred, 0 - 1
    float spread = 0.0F;    // the luma's standard deviation
};

// The rule on a texture: untextured, plain near-white, or tiny.
[[nodiscard]] inline bool texture_leaves_colour_to_vertices(const OwnColourTexture& texture)
{
    if (!texture.textured) {
        return true;
    }
    const uint64_t texels = uint64_t{texture.width} * texture.height;
    if (texels != 0U && texels <= kTinyMostTexels) {
        return true;
    }
    return texture.decoded && texture.mean_luma >= kPlainLeastLuma && texture.spread <= kPlainMostSpread;
}

// A decoded first level's numbers (its size and its texels' luma: Rec. 709 weights on the display-referred bytes).
[[nodiscard]] inline OwnColourTexture own_colour_texture(uint32_t width, uint32_t height, const texel::Image& image)
{
    OwnColourTexture out{.textured = true, .width = width, .height = height};
    if (image.empty()) {
        return out;
    }
    constexpr double kByte = 1.0 / 255.0;
    constexpr double kRed = 0.2126;
    constexpr double kGreen = 0.7152;
    constexpr double kBlue = 0.0722;
    double sum = 0.0;
    double squares = 0.0;
    for (const auto& texel : image.texels) {
        const double luma = ((kRed * std::get<0>(texel)) + (kGreen * std::get<1>(texel)) + (kBlue * std::get<2>(texel))) * kByte;
        sum += luma;
        squares += luma * luma;
    }
    const auto count = static_cast<double>(image.texels.size());
    const double mean = sum / count;
    const double variance = (squares / count) - (mean * mean);
    out.decoded = true;
    out.mean_luma = static_cast<float>(mean);
    out.spread = static_cast<float>(variance > 0.0 ? std::sqrt(variance) : 0.0);
    return out;
}

// (round VCOLOUR2) A material's vertex colours over its meshes, gathered a mesh at a time (add: each mesh's
// vertex_colours_in once): constant when some mesh has colours and every channel's most less its least, over all of
// them, is at most kConstantMostRange.
struct ConstantColour {
    bool known = false;
    std::array<uint8_t, 3> least{UINT8_MAX, UINT8_MAX, UINT8_MAX}; // (B, G, R - the colour word's order)
    std::array<uint8_t, 3> most{};

    void add(const VertexColours& colours)
    {
        if (!colours.known) {
            return; // (no colours: Direct3D's white - nothing to gather)
        }
        known = true;
        for (std::size_t channel = 0; channel < least.size(); ++channel) {
            core::at(least, channel) = std::min(core::at(least, channel), core::at(colours.least_channel, channel));
            core::at(most, channel) = std::max(core::at(most, channel), core::at(colours.most_channel, channel));
        }
    }

    [[nodiscard]] uint8_t range() const
    {
        if (!known) {
            return UINT8_MAX;
        }
        uint8_t widest = 0;
        for (std::size_t channel = 0; channel < least.size(); ++channel) {
            widest = std::max(widest, static_cast<uint8_t>(core::at(most, channel) - core::at(least, channel)));
        }
        return widest;
    }

    [[nodiscard]] bool constant() const { return known && range() <= kConstantMostRange; }
};

} // namespace render::rt
