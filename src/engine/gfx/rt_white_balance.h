#pragma once

#include <array>

// NOT ORIGINAL - round U0b LIGHT COLOUR: the camera's auto white balance (docs/design/vulkan.md "Round U0b LIGHT
// COLOUR"). Round L's camera had a fixed daylight (D65) white balance; the user chose auto (2026-12-03). A camera's AWB,
// as camera image pipelines and 2026 games' physical cameras do it:
//   - what it balances to: the colour of the light falling on the scene - not the picture's average (grey world), which
//     would take an authored colour's cast away with the light's (Barcelona's green signs and net). The renderer knows
//     that light: each visible surface's incident diffuse light (the light a white diffuser there gets - the lighting's
//     own, before any albedo: the sun's per N.L x its traced visibility, and the lamps input - ReSTIR DI's lamps, ReSTIR
//     GI's sky and bounce, denoised), summed over the view with the exposure meter's centre weight. Summed as light, so
//     each part counts by its luminance (a bright pool more than a dim corner);
//   - on the Planckian locus: the sum's correlated colour temperature (McCamy's), its distance from the locus dropped -
//     the black-body prior of a camera's AWB (its illuminant estimate held to the locus of plausible lights). A white lamp
//     or daylight is balanced; a green sign's light (Duv 0.06) moves the estimate along the locus only by its CCT, so a
//     coloured light stays coloured;
//   - within a camera's working range, kAwbLeastKelvin - kAwbMostKelvin: past it the camera leaves the cast - a low-
//     pressure sodium street (1 700 K) stays orange, as on a camera;
//   - (round FOUNLOOK) only light a white illuminant could be votes: a sample whose light is warmer than the range's warm
//     end (kAwbLeastKelvin - a glow: molten metal, fire, a sodium lamp) is left out of the sum, as a camera's AWB counts
//     only the pixels inside its illuminant window (the "white point detection" zone of an image processor's AWB) - a
//     bright glow in a daylit hall stays its own orange instead of pulling the whole picture's white toward it (THPS3's
//     Foundry: the molten pool set the hall's white to ~3 500 K and the daylit walls went blue). The cool side has no
//     such cut: skylight is a white illuminant at any temperature (past kAwbMostKelvin the range leaves the cast). Where
//     nothing votes (a street lit by sodium alone) the sum of all of it is the estimate, as before;
//   - over time as a camera's: exponential in mired (the reciprocal temperature - equal steps look equal), kAwbSeconds
//     to 1 - 1/e of the way; a new view, a lighting cut or a camera cut starts at its target (as the exposure). Read
//     from the denoised light, so a still camera's estimate is still: no pumping;
//   - the correction: CIE CAT16's chromatic adaptation (CIE 2022 / Li et al. 2017: the CAM16 cone space, von Kries
//     scaling, full adaptation - a camera adapts fully; D < 1 is a viewer's incomplete adaptation) from the black body at
//     the adapted temperature to the display's white D65, in linear Rec. 709, on the exposed light before the tone curve.
// Off (`rt_white_balance=0`): the fixed daylight white (D65 - identity), as round L. Also identity while the camera is set
// by hand (the path tracer's reference: both pictures compared pixel by pixel) or not metered (rt_exposure_adapt=0).
// Where no visible surface has the lighting's inputs (the original renderer's look; a view lit by the passes tier, whose
// ambient is the light store's) the estimate holds still.
namespace render::rt {

inline constexpr float kAwbLeastKelvin = 2700.0F; // (a camera's AWB range: ~2 700 - 10 000 K; tungsten light to shade)
inline constexpr float kAwbMostKelvin = 10000.0F;
inline constexpr float kAwbSeconds = 2.0F; // (slower than the exposure: a passing light doesn't tint the picture)
inline constexpr float kAwbDisplayKelvin = 6504.0F; // (D65's correlated colour temperature: the start, and "daylight")

using AwbRgb = std::array<float, 3>;
using AwbMatrix = std::array<std::array<float, 3>, 3>; // rows: out = M x in (linear Rec. 709)

// A light's (linear Rec. 709, any scale) correlated colour temperature (McCamy's); 0 when it has none (black, or McCamy's
// outside 1 000 - 25 000 K).
[[nodiscard]] float awb_kelvin(const AwbRgb& light);
// An illuminant's target temperature: its CCT held to the camera's range; 0 when it has none.
[[nodiscard]] float awb_target_kelvin(const AwbRgb& illuminant);
// (round FOUNLOOK) Whether a sample's light votes in the estimate: it has a CCT no warmer than kAwbLeastKelvin.
[[nodiscard]] bool awb_votes(const AwbRgb& light);
// The estimate from the sums of the voting samples' light and of all of it: the voters' target, else (none voted) all's.
[[nodiscard]] float awb_estimate_kelvin(const AwbRgb& voted, const AwbRgb& all);
// The adapted temperature `seconds` after `now` (K) toward `target` (K), exponential in mired.
[[nodiscard]] float awb_adapt(float now, float target, float seconds);
// CAT16 from the black body at `kelvin` (Kim et al.'s Planckian locus in xy) to D65, as a linear Rec. 709 matrix.
[[nodiscard]] AwbMatrix awb_matrix(float kelvin);
[[nodiscard]] AwbRgb awb_apply(const AwbMatrix& matrix, const AwbRgb& colour);

// The GLSL twins (awb_kelvin, awb_target_kelvin, awb_votes, awb_estimate_kelvin, awb_adapt, awb_matrix as awb_rgb_matrix), with AWB_LEAST_KELVIN,
// AWB_MOST_KELVIN and AWB_SECONDS defined before it.
extern const char* const kWhiteBalanceGlsl;

} // namespace render::rt
