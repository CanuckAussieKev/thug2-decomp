#pragma once

// NOT ORIGINAL - volumetric clouds ([Graphics] rt_clouds with rt_sky; gpu_vulkan's vulkan_rt_clouds draws them): the
// model, and its processor reference - the device's noise and march are these functions in GLSL (vulkan_rt_clouds.cpp
// keeps the two side by side), so the check can march the same rays on both.
//
// The layer: a shell round the planet (rt_sky.h's radii) from kCloudBase to kCloudTop above the ground. What is in it:
//   - the noise, made at start-up (no assets): a 128^3 shape texture (r: Perlin-Worley - Perlin's fractal noise widened
//     by Worley's; g, b, a: Worley's fractal noise at 4, 8 and 16 cells), a 32^3 detail texture (Worley's at 4, 8, 16)
//     and a 256^2 weather map (r: where clouds may be - Perlin's fractal noise; g: their kind - low and flat to tall;
//     b: clumps - Worley's fractal noise at 16 cells), all tiling, from an integer hash: the same bits on the processor
//     and the device;
//   - the density at a point: the cover wc (cloud_cover: the weather's patches clamp((weather.r - (1 - coverage)) x
//     kCoverEdge) - coverage 0: none, about half: scattered patches, 1: overcast - x its clumps, so a patch is a field
//     of separate clouds with sky between them, not a sheet), a height profile for the kind (soft at the base, ending at
//     a height the kind sets), the shape's Perlin-Worley eroded by its Worley fractal, kept above a threshold that falls
//     with the cover (1 - cloud_threshold_share x wc: never below half way short of overcast), x the profile again
//     (rounded tops), then the detail's Worley eroding the edges (billowy below, wispy above);
//   - the light at a point: the sun's (the atmosphere's transmittance at that altitude) through the cloud toward it
//     (kCloudLightSamples steps, growing), Beer's law with a multiple-scattering approximation (Wrenninge's octaves: each
//     a share kOctaveShare of the last, its extinction x kOctaveExtinction, its phase's asymmetry x kOctaveAsymmetry), a
//     phase of two Henyey-Greenstein lobes (forward - the silver lining toward the sun - and back), a powder term (the
//     dark edges of thick cloud facing away from the light), and the sky's light (the atmosphere's: its horizon colour
//     at the base, its zenith's at the top);
//   - the march: from the camera through the layer (none below the horizon: the ground is in the way), `steps` segments
//     to kCloudFar at most, a jittered sample in each; light scattered and transmittance integrated per segment in closed
//     form (Hillaire's energy-conserving step); stops once the transmittance is under kCloudOpaque.
// Units: metres; the game's units are kGameUnitsPerMetre to the metre. Light in the sky table's exposed linear units.
#include <array>
#include <cstdint>
#include <vector>

#include "engine/gfx/rt_sky.h"

namespace render::rt {

inline constexpr uint32_t kCloudShapeSize = 128;
inline constexpr uint32_t kCloudDetailSize = 32;
inline constexpr uint32_t kCloudWeatherSize = 256;
inline constexpr double kCloudBase = 1500.0; // metres above the ground
inline constexpr double kCloudTop = 4000.0;
inline constexpr double kCloudShapeScale = 9000.0; // metres the shape texture covers before it repeats
inline constexpr double kCloudDetailScale = 1100.0;
inline constexpr double kCloudWeatherScale = 42000.0;
inline constexpr double kCloudDensity = 0.05; // extinction per metre at density 1
inline constexpr double kCoverEdge = 2.5;     // how sharply the weather's patches end (x the excess over 1 - coverage)
inline constexpr double kPatchLift = 0.8; // + this x the coverage: a patch thins out over a wider range of the weather
// the clumps inside a patch (the weather's b: Worley's fractal noise, cells about 2.6 km across): none under kClumpLow,
// whole over kClumpHigh - the gaps between clouds at every coverage short of overcast
inline constexpr double kClumpLow = 0.35;
inline constexpr double kClumpHigh = 0.62;
// the shape's threshold falls by this x the cover: kCoverThresholdLeast at no coverage, the most at overcast (x coverage)
inline constexpr double kCoverThresholdLeast = 0.65;
inline constexpr double kCoverThresholdMost = 0.9;
inline constexpr double kDetailErosion = 0.45;  // how much the detail eats the edges
inline constexpr double kCloudFar = 40000.0;    // metres along a ray at most
inline constexpr double kCloudLightStep = 70.0; // the first light step (metres); each next x kCloudLightGrowth
inline constexpr double kCloudLightGrowth = 1.7;
inline constexpr uint32_t kCloudLightSamples = 6;
inline constexpr double kCloudForwardG = 0.8;
inline constexpr double kCloudBackG = -0.3;
inline constexpr double kCloudForwardShare = 0.7;
inline constexpr double kOctaveShare = 0.5;
inline constexpr double kOctaveExtinction = 0.5;
inline constexpr double kOctaveAsymmetry = 0.5;
inline constexpr uint32_t kCloudOctaves = 3;
inline constexpr double kCloudPowderLength = 60.0; // metres: the powder term's depth
inline constexpr double kCloudPowderShare = 0.5;
inline constexpr double kCloudOpaque = 0.01;
inline constexpr double kGameUnitsPerMetre = 39.37;            // (the game's units are inches)
inline constexpr double kCloudDefaultCoverage = 0.5;
inline constexpr uint32_t kCloudDefaultSteps = 64;
inline constexpr double kCloudDefaultJitter = 0.5;

// --- the noise --------------------------------------------------------------------------------------------------------
// A 32-bit integer hash of a lattice point and a seed (the device's is the same operations on uint).
[[nodiscard]] uint32_t cloud_hash(uint32_t x, uint32_t y, uint32_t z, uint32_t seed);
// Worley noise (1 at a feature point, 0 a cell away or more) and Perlin's gradient noise (about -1 - 1) at p (in cells),
// tiling every `period` cells.
using Vec3d = std::array<double, 3>;
struct NoiseLattice {
    int period = 1; // cells before it repeats
    uint32_t seed = 0;
};
[[nodiscard]] double cloud_worley(const Vec3d& point, const NoiseLattice& lattice);
[[nodiscard]] double cloud_perlin(const Vec3d& point, const NoiseLattice& lattice);
// The textures' texels (their 0 - 1 values before the device rounds them to bytes): the shape's (x, y, z of 0 -
// kCloudShapeSize), the detail's, the weather map's (z unused).
[[nodiscard]] std::array<double, 4> cloud_shape_texel(uint32_t x, uint32_t y, uint32_t z);
[[nodiscard]] std::array<double, 4> cloud_detail_texel(uint32_t x, uint32_t y, uint32_t z);
[[nodiscard]] std::array<double, 4> cloud_weather_texel(const std::array<uint32_t, 2>& texel);

// The textures as the device holds them (RGBA bytes, x fastest, then y, then z) and filtered reads (trilinear /
// bilinear, wrapping), as the device's samplers.
struct CloudNoise {
    std::vector<uint8_t> shape;   // kCloudShapeSize^3 x 4
    std::vector<uint8_t> detail;  // kCloudDetailSize^3 x 4
    std::vector<uint8_t> weather; // kCloudWeatherSize^2 x 4
};
[[nodiscard]] std::array<double, 4> sample_volume(const std::vector<uint8_t>& texels, uint32_t size, const Vec3d& uvw);
[[nodiscard]] std::array<double, 4> sample_plane(const std::vector<uint8_t>& texels, uint32_t size,
                                                 const std::array<double, 2>& uv);

// The density (0 - 1) at a point of cloud space (metres: x and z across - the drift and the camera's place included -,
// y the altitude above the ground), with the layer's coverage (0 - 1), its detail or not.
[[nodiscard]] double cloud_density(const CloudNoise& noise, const Vec3d& point, double coverage, bool detail);
// The cover at a point (0 - 1) from the weather map's texel there and the coverage: the weather's patches (r) x its
// clumps (b; taken whole toward overcast: x coverage^4); and the share of the shape's range the cover opens up.
[[nodiscard]] double cloud_cover(const std::array<double, 4>& weather, double coverage);
// The model's amount (what cloud_density, CloudRay and the device take as `coverage`) for a coverage as the settings
// give it (rt_cloud_coverage, or auto: the weather's - weather_cloud_cover): the share of the sky the clouds cover.
// (Round L) Measured from the model itself over the weather map's whole period (cloud_clouded_share: the share of the
// layer's columns whose cloud keeps under kCloudSeenTransmittance of the light straight through - visible cloud, the drawn
// sky check's "covered"), each tenth's amount found by bisection, piecewise linear between: "a quarter of the sky covered"
// (2 oktas) is a quarter of the columns clouded - the vertical cloud fraction; the sky an observer sees is a little more
// covered still (a slant view meets the clouds' sides). Before, a table measured from three places' views (kCloudAmounts:
// 0.25 -> 0.5625) left 44 % of the map's columns clouded at a quarter's cover - its few places sampled the weather's
// patches too sparsely - and a 39-degree sun kept 0.46 of its beam on average.
inline constexpr std::size_t kCloudTenths = 11;
inline constexpr double kCloudSeenTransmittance = 0.9;
[[nodiscard]] double cloud_amount(double coverage);
// (round PERF5) Measures the tenths' amounts cloud_amount reads (~1.5 s of one core, once a run; round FASTBOOT: a thread a tenth) on threads of their own,
// started once: called when the renderer starts, so the first level drawn with a sky doesn't stop for them.
void start_cloud_amounts();
// Waits for that thread (it reads statics the process's exit destroys): called when the renderer's device objects are
// released - at most the ~1.5 s of the measuring if that was just begun. A no-op when it never started or is done.
void finish_cloud_amounts();
// The share of the layer's columns clouded at the model's `amount` (round L - the calibration's measure).
[[nodiscard]] double cloud_clouded_share(double amount);
[[nodiscard]] double cloud_threshold_share(double coverage);

// Where a ray from a camera `camera_altitude` metres up along `direction` (normalised, y up) enters the layer's base and
// leaves its top (metres along it): the layer a shell round the planet - a level ray meets the base about 134 km away,
// and the farther the lower it looks (d^2 / 2R below a flat one). {-1, -1}: never (the ground in the way, or the camera
// above the base: not modelled).
struct CloudSpan {
    double enter = -1.0;
    double leave = -1.0;
};
[[nodiscard]] CloudSpan cloud_layer_span(double camera_altitude, const Vec3d& direction);

// One ray's march.
struct CloudRay {
    double camera_altitude = 0.0;   // metres above the ground
    std::array<double, 2> offset{}; // metres: the camera's place across and the drift
    Vec3d direction{};              // normalised, y up
    Vec3d to_sun{};                 // normalised
    double coverage = kCloudDefaultCoverage;
    double density_scale = 1.0; // x kCloudDensity
    uint32_t steps = kCloudDefaultSteps;
    double jitter = kCloudDefaultJitter;    // where in each segment its sample is (0 - 1)
    std::array<double, 3> sun_light{};      // the sun's light at the layer (exposed linear: its colour after the air)
    std::array<double, 3> ambient_bottom{}; // the sky's light at the layer's base and top
    std::array<double, 3> ambient_top{};
};
struct CloudResult {
    std::array<double, 3> light{}; // scattered toward the camera
    double transmittance = 1.0;
    double distance = -1.0; // metres: the light's weighted distance (-1: no cloud on the way)
    bool marched = false;   // false: the ray never enters the layer (it meets the ground)
};
[[nodiscard]] CloudResult march_clouds(const CloudNoise& noise, const CloudRay& ray);

// The phase of the two lobes at an asymmetry scale (1 for the first octave).
[[nodiscard]] double cloud_phase(double cosine, double asymmetry_scale);

// (added by the low sun's sky) The sky's light on the clouds - CloudRay's ambient_bottom / ambient_top - read from the
// drawn sky itself: rt_sky.h's sky-view table (kSkyViewWidth x kSkyViewHeight, exposed linear), the sky as it is at
// the time of day, so a cloud's shaded side takes the dawn's pale sky at dawn and the deep blue at noon (before, the
// light was the model's at the level's own time, scaled by the time's brightness and tinted by the level's painted sky:
// midday blue on dawn clouds). Their tops: the mean light of the upper hemisphere (the sky); their bases: of the lower
// one (what the table shows down there - the far ground lit by the sun and the sky, through the haze). Each the mean
// over kCloudSkyRows elevations (evenly spaced) x kCloudSkyAzimuths azimuths from the sun's (0 - 180: the table is
// symmetric about the sun's azimuth), each tap the texel holding that direction (no filtering: the device reads the
// same texels), weighted by cos e (its share of the sphere), the weights of each set summing to 1.
inline constexpr uint32_t kCloudSkyRows = 6;
inline constexpr uint32_t kCloudSkyAzimuths = 4;
struct CloudSkyTap {
    uint32_t column = 0;
    uint32_t row = 0;
    double weight = 0.0;
    bool top = false;
};
[[nodiscard]] std::vector<CloudSkyTap> cloud_sky_taps();
struct CloudSkyLight {
    std::array<double, 3> bottom{};
    std::array<double, 3> top{};
};
// The taps' sums over a sky-view table read back (row by row, kSkyViewWidth texels a row, rgb + a; negatives as 0) -
// (round NIGHTSKY) and over the moon's table in the rows after it when the image holds one (gpu_vulkan/vulkan_rt_sky.h:
// rows kSkyViewHeight on, the marker row after both, its first texel's w 1 while drawn).
[[nodiscard]] CloudSkyLight cloud_sky_light(const std::vector<std::array<float, 4>>& table);

// --- (round S - clouds dim the light) the weather's cloud cover, one state ------------------------------------------
// The coverage (rt_cloud_coverage's meaning: the share of the sky the clouds cover, 0 - 1) every reader takes - the sky
// pass's drawn clouds, the clouds' shadow map and the lighting state's light (rt_daylight.h) -: the settings' value
// when given (kSettings), else the weather's (rt_cloud_coverage=auto: weather_cloud_cover for the air - rt_sky.h
// weather()), and at least what the precipitation needs (kSnow: snow.h overcast_share; kRain: the rain's overcast from
// its rain rate). A negative value: that source has none. (Round S2: the level's painted dome is no source - the
// original's sky texture is art, not weather; its reading, 0.2 + 0.7 x its clouds' share, kept 0.35 of BO's noon sun.)
enum class CloudCoverSource : uint8_t { kSettings, kSnow, kRain, kCount };
// (round S2) The weather's typical cloud cover for its air (rt_sky.h Weather - rt_fog_air), in the observers' oktas
// (WMO: the eighths of the sky covered; METAR's FEW 1-2, SCT 3-4, BKN 5-7, OVC 8):
//   - clear (40 km visibility): the clean air behind a front - fair-weather cumulus, FEW: 1 okta;
//   - hazy (10 km): a summer anticyclone's haze - subsidence keeps cloud down, FEW: 2 oktas;
//   - misty (2 km at the ground): a saturated boundary layer - low stratus over it, BKN: 6 oktas.
// Typical values, not a law (visibility doesn't fix the cloud); an explicit rt_cloud_coverage gives any other.
inline constexpr float kOkta = 1.0F / 8.0F;
inline constexpr float kClearAirCover = 1.0F * kOkta;
inline constexpr float kHazyAirCover = 2.0F * kOkta;
inline constexpr float kMistyAirCover = 6.0F * kOkta;
[[nodiscard]] float weather_cloud_cover(Weather weather);
void set_cloud_cover(CloudCoverSource source, float coverage);
[[nodiscard]] float cloud_cover_of(CloudCoverSource source);
[[nodiscard]] float cloud_coverage();

// The layer's light (round S): what the cloud layer of the model above does to the sun's (or the moon's) light and the
// sky's on the ground, from the same weather map, shape noise, coverage and extinction the march and the shadow map
// use - kLayerColumns^2 columns over one period of the weather map, each its vertical optical depth tau through
// kLayerHeights densities (the shape at its nearest texel, no detail), then each column as an independent plane-parallel
// layer (the independent column approximation):
//   - the beam (the direct light per unit of N.L): exp(-tau / mu), mu the light's sine;
//   - what the deck scatters on down: Eddington's two-stream transmittance of a conservatively scattering layer,
//     1 - R, R = (k + (1/2 - 3/4 mu)(1 - exp(-tau / mu))) / (1 + k), k = 3/4 (1 - g) tau, g kCloudDropletG; the
//     sky's diffuse light through it at kDiffuseCosine; the ground (kGroundAlbedo) and the deck's base reflecting to
//     each other (1 / (1 - albedo x the deck's diffuse reflectance));
// averaged over the columns. Overcast (the coverage 1): no beam, the sky's light the deck's grey diffuse light. The
// overcast sky's radiance distribution (brighter overhead) is the drawn clouds' own march; the light on a level surface is
// the mean here. Clear (the coverage 0): beam 1, sun_diffuse 0, sky_kept 1.
inline constexpr uint32_t kLayerColumns = 32; // (round L: 16 sampled the field too coarsely)
inline constexpr uint32_t kLayerHeights = 12;
inline constexpr double kCloudDropletG = 0.85;   // water droplets' asymmetry in the visible (Mie)
inline constexpr double kDiffuseCosine = 0.6;    // (1 / 1.66: the diffusivity factor's mean cosine)
inline constexpr double kLeastLightSine = 0.02;  // (a grazing light's path no longer than through 50 layers)
struct CloudLayerLight {
    double beam = 1.0;        // the direct light kept (per unit of the clear light per N.L)
    double sun_diffuse = 0.0; // the direct light's diffuse light under the deck, on a level surface (per unit per N.L)
    double sky_kept = 1.0;    // the clear sky's light on a level surface kept under the deck
    double mean_depth = 0.0;  // the columns' mean optical depth (the log's, the checks')
};
// `coverage` as cloud_coverage (the columns made at each tenth once, read between), `sine` the light's elevation's sine.
[[nodiscard]] CloudLayerLight cloud_layer_light(double coverage, double sine);
// The columns' vertical optical depths at a coverage (the checks').
[[nodiscard]] std::vector<double> cloud_column_depths(double coverage);

} // namespace render::rt
