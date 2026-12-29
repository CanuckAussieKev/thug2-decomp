// NOT ORIGINAL - the local lights' direct light by ReSTIR DI (vulkan_restir_di.h; path tracing plan, stage 4).
#include "gpu_vulkan/vulkan_restir_di.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <numeric>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>
#include <volk.h>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "engine/gfx/gpu_markers.h"
#include "engine/gfx/graphics_options.h"
#include "engine/gfx/rt_brdf.h"
#include "engine/gfx/rt_coverage.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/rt_dev.h"
#include "engine/gfx/rt_display.h"
#include "engine/gfx/rt_light_list.h"
#include "engine/gfx/rt_lights.h"
#include "engine/gfx/rt_path.h"
#include "engine/gfx/rt_scene.h"
#include "gpu_vulkan/gpu_vulkan.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_debug_view.h"
#include "gpu_vulkan/vulkan_denoise.h"
#include "gpu_vulkan/vulkan_frames.h"
#include "gpu_vulkan/vulkan_front_layer.h"
#include "gpu_vulkan/vulkan_layer_tiles.h"
#include "gpu_vulkan/vulkan_light_list.h"
#include "gpu_vulkan/vulkan_memory.h"
#include "gpu_vulkan/vulkan_pass_profile.h"
#include "gpu_vulkan/vulkan_ring.h"
#include "gpu_vulkan/vulkan_rt_glsl.h"
#include "gpu_vulkan/vulkan_rt_lights.h"
#include "gpu_vulkan/vulkan_rt_materials.h"
#include "gpu_vulkan/vulkan_rt_scene.h"
#include "gpu_vulkan/vulkan_surface_light.h"
#include "gpu_vulkan/vulkan_upscale.h"
#include "gpu_vulkan/vulkan_view_matrix.h"
#include "engine/gfx/rt_emission_map.h"
#include "platform/frame_profile.h"
#include "platform/run_log.h"

namespace render::vulkan {

namespace {

constexpr uint64_t kReportPipeline = 0x52450001U;
constexpr uint64_t kReportBuffers = 0x52450002U;
constexpr uint64_t kReportFirst = 0x52450003U;
constexpr uint64_t kReportList = 0x52450004U;
constexpr uint64_t kReportSplat = 0x52450005U; // (round SUBPIX)

// The bindings of set 0 (pushed); set 1 the material table.
constexpr uint32_t kBindingScene = 0;
constexpr uint32_t kBindingGeometry = 1;
constexpr uint32_t kBindingBlock = 2;
constexpr uint32_t kBindingLights = 3;
constexpr uint32_t kBindingEmitters = 4;
constexpr uint32_t kBindingLamps = 5;
constexpr uint32_t kBindingReservoirsA = 6;
constexpr uint32_t kBindingReservoirsB = 7;
constexpr uint32_t kBindingNowAt = 8;
constexpr uint32_t kBindingNowMore = 9;
constexpr uint32_t kBindingBeforeAt = 10;
constexpr uint32_t kBindingBeforeMore = 11;
constexpr uint32_t kBindingDepth = 12;
constexpr uint32_t kBindingLampsOut = 13;
constexpr uint32_t kBindingLampsOnOut = 14;
constexpr uint32_t kBindingSums = 15;
constexpr uint32_t kBindingMembership = 16;
constexpr uint32_t kBindingSlots = 17;
constexpr uint32_t kBindingCounters = 18;
constexpr uint32_t kBindingBounds = 19;
constexpr uint32_t kBindingCells = 20;
constexpr uint32_t kBindingSpecularOut = 21; // (round BR)
constexpr uint32_t kBindingLightPool = 22;   // (round PF) the presampled pool (vulkan_light_list.h kLightPoolSize)
constexpr uint32_t kBindingGridPicks = 23;   // (round DO) the light grid's picks (vulkan_light_list.h kLightGridPicks)
constexpr uint32_t kBindingSplat = 24;       // (round SUBPIX) the emitters' splat: 4 words a pixel (rgb float bits)
constexpr uint32_t kBindingLayer = 25;       // (round SUBPIX) Ray Reconstruction's transparency layer (rgba16f)
constexpr uint32_t kBindingMotion = 26;      // (round U1 LAYERS) the view's motion (vulkan_motion.h: rgba16f)
constexpr uint32_t kBindingVisible = 27;     // (round LD5) the light grid's visible lights (kVisibleStride words a cell)
constexpr uint32_t kBindingPieces = 28;      // (round PIECES) the entries' pieces (kPieceFloats a entry)
constexpr uint32_t kBindingCount = 29;
constexpr uint32_t kMaterialSet = 1;

constexpr uint32_t kGroupSide = 8;
constexpr uint32_t kScanGroup = 64;
constexpr uint32_t kMostGroupsX = 65535;
constexpr uint32_t kListCapacity = 65536; // emitting triangles a realtime list holds at most (read back: 1 MB)
constexpr VkDeviceSize kUniformAlignment = 256;
constexpr std::size_t kMatrixSide = 4;
constexpr double kSingular = 1e-300;

// The estimator's settings (fixed - no per-level values): the initial candidates a pixel, the spatial neighbours, the
// reservoirs' sample count kept at most (x the candidates), the neighbours' radius (pixels), the tests a reused surface
// passes - its normal within acos 0.9, its plane within this share of the distance.
// (round PERF) 8 initial candidates - RTXDI's default (8 local light samples a pixel). 16 cost twice the candidates'
// light evaluations for no measurable gain under the reuse (BO at night, the bank, 60 frames held, 1280 x 720 drawn:
// each pixel's temporal deviation 0.49 -> 0.46 of 255, the specks the same, the mean 48.9 -> 49.1) - the candidates
// and temporal pass 4.1 - 4.9 -> 2.9 ms. The history's cap is in candidates (kHistoryCap x them): the same 20 frames.
// (round BUDGET) 16: with the prepared records and presampled points (light_point_at) a candidate is a few loads and the
// geometry term, and with one spatial neighbour (below) the 8 left the check's lamp drawn in 1 texel in 64 over its
// per-frame error bound (1.69 of the mean; 16: 1.31 - 2 neighbours and their rays had it at 1.15).
// (round DI2) 8 again, with a second spatial neighbour (below) - RTXDI's defaults (8 local light samples, ReGIR; 1 - 2
// spatial samples): a candidate costs its light point and target (~0.05 ms at 2560 x 1440 each), a neighbour only its
// reservoir, surface and target (Z by the targets: no ray) - the spatial reuse's two neighbours give each pixel more of
// the samples the 8 candidates no longer draw.
constexpr uint32_t kInitialCandidates = 8;
// (round BUDGET) One spatial neighbour - RTXDI's default (numSpatialSamples 1): with the shading's one ray and Z by the
// targets (no ray a neighbour) the pass is one light ray a pixel. (Round DI2) Two, with 8 initial candidates (above).
constexpr uint32_t kSpatialNeighbours = 2;
constexpr uint32_t kMostSpatial = 4;
// (round U1 LAYERS) The temporal reuse's history: at most 2 x a frame's candidates (RTXDI's maxHistoryLength - its default
// 20 - set to 2) - (round RR1) where our denoiser is behind the layer; 20 where it isn't (vulkan_restir_di.h
// restir_di_history: the game's views by it; the check's passes keep this one).
// With our denoiser's 64-frame history behind it, a reservoir kept for 20 frames (and shared with its
// spatial neighbours) is an error correlated over 20 frames and a patch of pixels: the denoiser can't average it out and
// shows it as patches drifting with the camera held. Measured (BA's net and floor, the camera held, native ours, 100
// frames; 64 x 64 blocks' temporal std): the net 0.105 - 0.123 -> 0.048 (as layer 1 the old front layer's cap - 8 x its 2
// candidates - gave 0.047), the opaque floor 0.148 - 0.239 -> 0.104 - 0.112. Unbiased either way (RIS's weights).
constexpr uint32_t kHistoryCap = kRestirHistoryDenoised;
constexpr float kSpatialRadius = 24.0F;
constexpr float kNormalAgreement = 0.9F;
constexpr float kPlaneShare = 0.02F;
// (round PT4c) The light grid round the camera (kGridBody): cells across x and z, up y, a cell's side (world units -
// about 3 m), each cell's slots and the list's candidates each slot is resampled from. 32 x 16 x 32 cells of 128 reach
// about 2000 units from the camera each way across, 1000 up and down; a point beyond takes the list by power.
constexpr uint32_t kGridAcross = 32;
constexpr uint32_t kGridUp = 16;
constexpr float kGridSide = 128.0F;
// (round MV) 512 slots a cell - RTXDI's ReGIR default (lightsPerCell 512). A cell's slots are made again each frame and
// shared by every pixel of the cell (128 units): the error of the draw - how many slots the cell's main lamps got this
// frame - is the same over the whole region and lasts as long as the reservoirs keep it. With 64 that shared error was
// the largest broad error of the picture while the camera moved (BO at night, p1: the lamps' blotches 2.2 - 3.8 of 255
// in display luma against the converged picture, the light grid off 1.5 - 2.7, 512 slots 1.2 - 1.9); its size falls with
// the square root of the slots. Cost: the grid's build +0.6 ms at 1280 x 720 (ReSTIR DI 2.8 -> 3.4 ms).
constexpr uint32_t kGridSlots = 512;
// (round NOISE2) A cell's slots are made by one workgroup of kCellGroup invocations (kGridBody PASS_CELLS: the cell's own
// CDF over the list, drawn by systematic resampling), each kGridSlots / kCellGroup slots.
constexpr uint32_t kCellGroup = 128; // (256: +5 %, 64: +10 % - TR and NO at night)
// (a round of the cell's CDF in shared memory: 4 KB - 16 KB cost the pass a third more: fewer groups an SM holds at once)
constexpr uint32_t kCellCache = 1024;
// (the blocks a round of the cell's CDF is scanned in - one a subgroup: a subgroup 8 wide or more)
constexpr uint32_t kCellBlocks = 32;
static_assert(kCellGroup / 8 <= kCellBlocks);
static_assert(kGridSlots % kCellGroup == 0 && kGridSlots % kLightGridPicks == 0);
static_assert(kGridSlots < (1U << 12U) && kListCapacity < (1U << 19U)); // (a slot's word: slot_entry, slot_held)
// (round BUDGET) vec4s an entry in the bounds buffer: its bounds (2), its prepared record (3 - light_point_at) and its
// presampled points (RTXDI's presampled light samples: each drawn uniformly on the triangle and its emission found there
// once a frame - a candidate takes one, no texel read per pixel). (Round NOISE) 64, stratified 8 x 8 (PASS_BOUNDS): the
// pass costs the entries x the points (BA: 890 x 64 emission reads a frame), the candidates' cost is unchanged.
constexpr VkDeviceSize kPresampledSide = 8;
constexpr VkDeviceSize kPresampled = kPresampledSide * kPresampledSide;
constexpr VkDeviceSize kRecordStride = 5 + kPresampled;
// (round PERF3) The grid makes only the cells read lately (kGridBody PASS_CELLS): every reader marks the cell it reads
// (its state word - vulkan_light_list.cpp light_grid_slot), and a cell is made while it was marked within kGridKeepFrames
// grid frames. All 16384 cells' 512 slots were made every frame (BO at night: 2.5 ms) for the few hundred to few thousand
// any pixel, secondary vertex or froxel reads. The picks' buffer: two header picks, the cells' picks, then a state word
// (uvec4) a cell.
constexpr uint32_t kGridCells = kGridAcross * kGridUp * kGridAcross;
constexpr uint32_t kGridHeaderPicks = 2;
constexpr uint32_t kGridStateWord = 2 * (kGridHeaderPicks + (kGridCells * kLightGridPicks));
constexpr uint32_t kGridKeepFrames = 16;
// (round LD5) The light grid's visible lights - UE5 MegaLights' visible-light hash (Narkowicz and Costa, "MegaLights:
// stochastic direct lighting in Unreal Engine 5", SIGGRAPH 2025 Advances in Real-Time Rendering), kept a cell of the grid
// here instead of a screen tile: what the shading's one light ray (PASS_SPATIAL) found of each pixel's light in the last
// kVisibleKeep frames, a cell. Two uses, both unbiased (kRestirBody visible_*):
//   - membership hashes of kVisibleBits bits (a bit an entry by its hash - false positives only), a frame each in a ring
//     of kVisibleKeep: the lights a ray reached (seen) and the lights a ray was blocked from (hidden), and how many rays
//     did each. The resampling target is the unshadowed light's x its expected visibility from the cell: 1 for a light
//     seen lately, kHiddenWeight for one hidden lately and seen by no ray of the cell (MegaLights' guide by history: a
//     light hidden lately is sampled less), and for a light nothing is known of the share of the cell's rays that reached
//     their light (at least kHiddenWeight) - in the open (the check's 32 lamps standing still) about 1: a dim lamp only
//     rarely chosen isn't weighed down while it lights the cell (weighed down as a hidden one, its samples rarer and
//     heavier: x 50 the per-frame error); in a cellar lit through a gap about kHiddenWeight: the hundreds of lights no ray
//     has tried yet don't outweigh the one seen. Any target over 0 wherever the light can bring something keeps RIS
//     unbiased (the contribution weight is 1 / the sample's density, not the target's);
//   - a guide table of the kVisibleSlots seen lights that brought the most lately (PASS_CELLS: last frame's table, each
//     light's light halved, and an inbox of kVisibleInbox slots - by a hash of the light - where the shading's rays leave
//     their brightest find of the frame): the lights a pixel finds rarely and then brightly, the spikes, first. Its density
//     the cell's own weights over its lights (cell_weight - not what they brought: a density that follows the estimates it
//     makes feeds back on itself: the check's 32 lamps standing still x 5.5 the per-frame error). kGuidedCandidates of a
//     pixel's initial candidates are drawn from it, the rest from the cell's slots as before; each candidate weighed by the
//     balance heuristic over both (Veach and Guibas 1995's multiple importance sampling of a fixed count from each
//     technique - generalised RIS's MIS weights, Lin et al. 2022), so the share drawn from the table is a defensive mixture
//     (Hesterberg 1995): the cell's own density everywhere, the seen lights' added.
// A light seen through a small opening (Barcelona's cistern: far emitters through one gap among the level's 931) is found
// by a candidate a few times in a thousand per pixel without them, and when found loses the reservoir to the occluded
// lights' larger unshadowed targets: the pixels' light came in rare spikes that the reuse held for frames. The table finds
// it; the hidden lights' smaller targets let it keep the reservoir. Measured (out/round-ld5.md): the cistern's `lamps`
// view, world frozen, 300 frames - each pixel's deviation under Ray Reconstruction 1.76 -> 0.89, natively 0.90 -> 0.50.
// kHiddenWeight and kGuidedCandidates by the check's hole in a roof (vulkan_restir_check): 1/8 left the lit floor's
// variation x 0.39 of the unguided, 1/32 x 0.21, 1/128 x 0.10.
constexpr uint32_t kVisibleKeep = 8;
constexpr uint32_t kVisibleBits = 512;
constexpr uint32_t kVisibleSlots = 16;
constexpr uint32_t kVisibleInbox = 32; // (this frame's finds a cell, by a hash of their key - kVisibleGlsl visible_record)
constexpr uint32_t kGuidedCandidates = 2;
constexpr std::size_t kPieceFloats = 4; // (round PIECES)
constexpr float kHiddenWeight = 0.0078125F;
// (round PICKS) Independent light samples in place of the reuse: a pixel takes N samples a frame, each resampled from its own
// candidates and shaded by its own ray, and nothing from its neighbours or its last frames - an error lives one frame, so what
// averages after this pass (Ray Reconstruction) can average it. What makes few samples enough is where they are drawn: half
// the candidates from the cell's table of the lights its rays reached (above) - learning the lights' visibility from the
// samples themselves, as the published online methods do (Donikian et al. 2006, "Accurate direct illumination using iterative
// adaptive sampling"; Vevoda et al. 2018, "Bayesian online regression for adaptive direct illumination sampling"; MegaLights).
// 0: the reuse (ReSTIR DI), as before.
constexpr uint32_t kIndependentSamples = 0;
// (round FRESH) ... where Ray Reconstruction cleans the picture: it gathers over the frames itself, and samples that share
// nothing with their neighbours or the frame before are the noise it is made for - reused ones err together over a region
// and for many frames, which it keeps as light coming and going (blocks of 220 flickering, camera still: Training 11 -> 1,
// Barcelona at night 26-36 -> 12, the Foundry 34-45 -> 10; no dearer). Our own denoiser needs the reuse.
constexpr uint32_t kReconstructedSamples = 1;
constexpr uint32_t kMostIndependentSamples = 8;
// (a cell's words - kVisibleGlsl: the seen mask, the hidden-and-not-seen mask, its guide table's count, its weights' sum,
// the share of its rays that reached their light and that share the frame before, the hidden mask as it was the frame
// before; the ring a frame the seen and the hidden masks and the rays that reached and were blocked, and the ring's frames
// kVisibleKeep; the inbox 2 a slot - key + 1, what it brought -; the guide table 4 an entry - key + 1, its density in the
// table, the running sum, what it brought)
constexpr uint32_t kVisibleMaskWords = kVisibleBits / 32;
constexpr uint32_t kVisibleRing = (3 * kVisibleMaskWords) + 4;
constexpr uint32_t kVisibleShift = 23; // (a key's bit: the top 9 bits of its hash - kVisibleBits)
constexpr uint32_t kVisibleRingFrame = (2 * kVisibleMaskWords) + 2; // (a frame's seen and hidden masks, its rays' counts)
constexpr uint32_t kVisibleRingFrames = kVisibleRing + (kVisibleRingFrame * kVisibleKeep);
constexpr uint32_t kVisibleInboxAt = kVisibleRingFrames + kVisibleKeep;
constexpr uint32_t kVisibleGuide = kVisibleInboxAt + (2 * kVisibleInbox);
constexpr uint32_t kVisibleMap = kVisibleGuide + (4 * kVisibleSlots); // (the table's lights by a hash: 2 words a slot)
constexpr uint32_t kVisibleMapSlots = 2 * kVisibleSlots;
constexpr uint32_t kVisibleStride = kVisibleMap + (2 * kVisibleMapSlots);
static_assert((1U << (32 - kVisibleShift)) == kVisibleBits && kVisibleSlots + kVisibleInbox <= kCellGroup &&
              kGuidedCandidates < kInitialCandidates);
// Flags (the block's counts.w)
constexpr uint32_t kFlagTemporal = 1U;
constexpr uint32_t kFlagSpatial = 2U;
constexpr uint32_t kFlagAccumulate = 4U;
constexpr uint32_t kFlagPermute = 8U;  // (round PT4d) restir_denoiser_glsl
constexpr uint32_t kFlagBoiling = 16U;
// (round FA - vulkan_debug_view.h) a debug view without the lamps' diffuse / specular: none written into the inputs
constexpr uint32_t kFlagNoDiffuse = 32U;
constexpr uint32_t kFlagNoSpecular = 64U;
// (round PERF6) With frame_profile on: what the passes did each frame (the shaders' di_counts, after the not-finite count
// and its spare words), read back with the pass's time - a burst of slow passes is logged with them (collect_timing).
constexpr uint32_t kFlagCount = 128U;
// (round U2) the layer's surfaces are the triangles at its depth (depth_triangle - layer 1: glass, water, nets with their
// materials; round U1 LAYERS took the depth's own surface, a white diffuser)
constexpr uint32_t kFlagLayerDepth = 256U;
// (round LD5) the visible lights guide the candidates and targets (kVisibleKeep; off only in the check's comparison)
constexpr uint32_t kFlagGuide = 512U;
// (round FLICK1 - rt_dev.h di_own_points) each candidate's point on its triangle the pixel's own, not one of the frame's
// presampled points every pixel shares (its emission still a presampled point's)
constexpr uint32_t kFlagOwnPoints = 1024U;
constexpr uint32_t kFlagKeptEmission = 4096U; // (rt_dev.h di_kept_emission)
constexpr uint32_t kFlagUnshadowed = 8192U; // (rt_dev.h di_unshadowed)
constexpr uint32_t kFlagHiddenEmptied = 32768U; // (rt_dev.h di_hidden 1)
constexpr uint32_t kFlagHiddenReset = 65536U;   // (di_hidden 2)
constexpr uint32_t kFlagRayParallel = 2048U; // (rt_dev.h di_ray_parallel)
struct CountName {
    const char* define; // DI_COUNT_<define> in the shaders
    const char* text;   // in the log
};
constexpr std::array<CountName, 14> kCountNames{{{"PIXELS", "pixels"},
                                                 {"OUTSIDE", "outside the grid"},
                                                 {"UNMADE", "in unmade cells"},
                                                 {"CANDIDATES", "candidates"},
                                                 {"SPATIAL_RAYS", "spatial rays"},
                                                 {"LONG_RAYS", "long rays"},
                                                 {"HISTORY", "with history"},
                                                 {"NEIGHBOURS", "neighbours taken"},
                                                 {"CELLS", "cells made"},
                                                 {"CAMERA_CANDIDATES", "camera-ray candidates"},
                                                 {"THROUGH_CANDIDATES", "seen-through candidates"},
                                                 {"BLOCKED_CANDIDATES", "blocking candidates"},
                                                 {"SPATIAL_THROUGH", "spatial seen-through candidates"},
                                                 {"SPATIAL_BLOCKED", "spatial blocking candidates"}}};
constexpr uint32_t kDiCounts = 16; // (kCountNames, then a spare word)
static_assert(kCountNames.size() <= kDiCounts);
constexpr VkDeviceSize kCountersBytes = (4 + kDiCounts) * sizeof(uint32_t);


constexpr uint32_t kTimingSlots = 16;
constexpr uint32_t kTimingReport = 600;
constexpr uint32_t kCheckTimingReport = 64;

using Matrix = std::array<std::array<double, kMatrixSide>, kMatrixSide>;

// The block every shader of the passes reads (std140).
struct RestirBlock {
    std::array<float, 16> to_world{};      // (pixel x, pixel y, depth, 1) -> world, column-major
    std::array<float, 16> prev_to_pixel{}; // world -> last frame's (pixel x, pixel y, depth, w), column-major
    std::array<float, 4> eye{};            // xyz the camera; w the frame's pre-exposure (the inputs' unit)
    std::array<float, 4> prev_eye{};
    std::array<int32_t, 4> rect{};         // the view: x, y, width, height (target pixels)
    std::array<uint32_t, 4> counts{};      // x the list's entries, y lamps, z the frame's number, w flags
    std::array<uint32_t, 4> params{};      // x initial candidates, y spatial neighbours, z M's cap, w the seed
    std::array<float, 4> tune{};           // x spatial radius, y least normal agreement, z most plane share, w the guided candidates
    std::array<float, 4> force{};          // x roughness, y F0, z the albedo's scale (the check's material); w the independent samples
    std::array<uint32_t, 4> instances{};   // xy the instances' device address, z instances, w triangles
    std::array<uint32_t, 4> list{};        // x the scan's capacity
    std::array<float, 4> grid{};           // (round PT4c) the light grid: xyz its corner, w a cell's side
    std::array<uint32_t, 4> grid_cells{};  // its cells across x, y, z; w its slots a cell (0: no grid - the list alone)
    std::array<uint32_t, 4> shared{};      // (round OM) xy the shared primary surface's address, z 1: written here
    std::array<uint32_t, 4> grid_shift{};  // (round PERF3) xyz the light grid's cells' shift on each axis (light_grid_slot)
    // (round BAKEALB - ray cones) the raster's sampling of the view's pixels: x its level bias (the upscaler's), y its
    // anisotropy (1: none) - the traced primary's passes at the raster's mips
    std::array<float, 4> cone{};
    // (round U1 LAYERS) xy the layer's tile list (vulkan_layer_tiles.h), z the layer (0 opaque, 1 the front layer)
    std::array<uint32_t, 4> tiles{};
    // (round U1 LAYERS - the skater's temporal reuse by the view's motion) the last view's (pixel, depth, 1) -> world, its
    // forward (w 1: the view's motion bound - vulkan_motion.h)
    std::array<float, 16> prev_to_world{};
    std::array<float, 4> prev_forward{};
};
static_assert(sizeof(RestirBlock) == (3 * 64) + (16 * 16));

// --- the shaders -------------------------------------------------------------------------------------------------------

// Declared by every shader after the libraries (vulkan_rt_scene.h's tables and hit_surface, rt_path.h, the lamp model).
constexpr const char* kCommon = R"(
layout(std140, set = 0, binding = 2) uniform RestirBlock {
    mat4 to_world;
    mat4 prev_to_pixel;
    vec4 eye;
    vec4 prev_eye;
    ivec4 rect;
    uvec4 counts;
    uvec4 params;
    vec4 tune;
    vec4 force;
    uvec4 instances;
    uvec4 list;
    vec4 grid;
    uvec4 grid_cells;
    uvec4 surfaces;
    uvec4 grid_shift;
    vec4 cone;
    uvec4 tiles;
    mat4 prev_to_world;
    vec4 prev_forward;
} pass;
struct LightEntry {
    float threshold;
    uint alias;
    float pdf;
    uint payload;
};
layout(std430, set = 0, binding = 3) readonly buffer Lights { LightEntry light_entries[]; };
layout(std430, set = 0, binding = 4) buffer Emitters {
    uint emitter_count;
    uint emitter_spare;
    uint emitter_unused;
    uint emitter_pad;
    uvec4 emitter_entries[]; // instance, primitive, power (float bits), -
};
layout(std430, set = 0, binding = 5) readonly buffer Lamps { LightRecord lamps[]; };
layout(std430, set = 0, binding = 16) readonly buffer Membership { uint membership[]; };
layout(std430, set = 0, binding = 17) buffer Slots { uint slots[]; };
// (round PT4c) the light grid: each entry's bounds (light_bounds below), each cell's slots (the entry + 1 - 0: none -,
// the slot's unbiased contribution weight)
layout(std430, set = 0, binding = 19) buffer Bounds { vec4 bounds[]; };
// (round BUDGET) an entry's vec4s: its centre and radius, its kind's numbers (PASS_CELLS) - (round NOISE2) at 2e, 2e + 1 -,
// and its record (record_at): (a triangle) its world corners (light_point_at) and PRESAMPLED points on it drawn this frame,
// each its kept uv (x's bits) and its emission there (yzw) - RTXDI's presampled light samples
const uint PRESAMPLED = PRESAMPLED_POINTS; // (kPresampled)
const uint PRESAMPLED_SIDE = PRESAMPLED_POINTS_SIDE; // (round NOISE: the strata on each side)
const uint RECORD_STRIDE = 3u + PRESAMPLED;
// (round NOISE2) the entries' centres and kinds' numbers first, two vec4s an entry, packed (every cell of the light grid
// reads them all: each a cache line of its own with the records between them cost the grid's pass most of its time);
// the records (corners, presampled points) after them
uint record_at(uint e) { return 2u * pass.counts.x + RECORD_STRIDE * e; }
layout(std430, set = 0, binding = 20) buffer Cells { uvec2 cells[]; };
// (round LEANPICK) a slot's first word: its entry + 1 (0: none), and over it how many of the cell's slots the entry's piece
// of a lamp holds (PASS_CELLS counts them once a slot - each candidate did, two searches of the cell's slots)
const uint SLOT_HELD_SHIFT = 20u;
uint slot_entry(uint word) { return word & ((1u << SLOT_HELD_SHIFT) - 1u); }
uint slot_held(uint word) { return word >> SLOT_HELD_SHIFT; }
// (round PIECES) an entry's piece of a lamp - its entries follow one another in the list: the first, the one past the last
// (float bits), the sum of the list's pdfs over the piece's entries up to and with this one, that of the whole piece
layout(std430, set = 0, binding = 28) readonly buffer Pieces { vec4 pieces[]; };
const uvec2 sky_alias[1] = uvec2[1](uvec2(0u)); // (the light list's sky isn't sampled here)
#define LIST_INSTANCE_ADDRESS pass.instances.xy
#define LIST_INSTANCES pass.instances.z
#define LIST_TRIANGLES pass.instances.w
#define LIST_CAPACITY pass.list.x
)";

// (round LD5) The light grid's visible lights (kVisibleKeep): a cell's words, the hashes, the membership test and the
// target's factor - read by the candidates and the reuse, written by the shading's light ray (PASS_SPATIAL) and the cells
// pass (PASS_CELLS: the mask and the guide table).
constexpr const char* kVisibleGlsl = R"(
layout(std430, set = 0, binding = VISIBLE_BINDING) buffer Visible { uint visible_words[]; };
uint visible_base(uint cell) { return cell * VISIBLE_STRIDE; }
// (round LD5) What the record names - a light's key - is its entry. A key a triangle's part (its presampled points'
// strata) was tried: 64 x the keys hashed into the masks filled them - a seen light's untried parts then shared bits with
// the hidden lights' and were weighed down with them (BA's cistern: the input's mean 0.55 x, its spread up).
// (a key's bit in the masks and its inbox slot: two hashes - Fibonacci hashing's multipliers)
uint visible_bit(uint key) { return (key * 0x9E3779B1u) >> VISIBLE_SHIFT; }
uint visible_slot(uint key) { return ((key * 0x85EBCA77u) >> 16u) % VISIBLE_INBOX; }
// (a mask: its VISIBLE_WORDS words from `at`)
bool visible_marked(uint at, uint key)
{
    uint bit = visible_bit(key);
    return (visible_words[at + (bit >> 5u)] & (1u << (bit & 31u))) != 0u;
}
const uint VISIBLE_SEEN = 0u;                         // (the cell's masks: the keys seen lately ...)
const uint VISIBLE_HIDDEN = VISIBLE_WORDS;            // (... and those hidden lately and not seen)
const uint VISIBLE_COUNT = 2u * VISIBLE_WORDS;        // (its guide table's entries)
const uint VISIBLE_TOTAL = VISIBLE_COUNT + 1u;        // (the cell's weights' sum this frame - its slots' W's numerator)
const uint VISIBLE_SHARE = VISIBLE_COUNT + 2u;        // (the share of the cell's rays that reached their light lately)
const uint VISIBLE_SHARE_BEFORE = VISIBLE_COUNT + 3u; // (... as it was the frame before)
const uint VISIBLE_HIDDEN_BEFORE = VISIBLE_COUNT + 4u; // (the hidden mask as it was the frame before: last frame's targets')
// (a ring frame's words: the seen mask, the hidden mask, the rays that reached, those blocked)
const uint VISIBLE_FRAME = 2u * VISIBLE_WORDS + 2u;
const uint VISIBLE_REACHED = 2u * VISIBLE_WORDS;
// (round LD5: the cells pass's and the candidates') A cell's box for its weights: the cell widened by half a cell each way
// (its index on each axis less the grid's shift, modulo the cells across)
void cell_box(uint cell, out vec3 low, out vec3 high)
{
    uvec3 c = uvec3(cell % pass.grid_cells.x, cell / (pass.grid_cells.x * pass.grid_cells.z),
                    (cell / pass.grid_cells.x) % pass.grid_cells.z);
    c = (c + pass.grid_cells.xyz - pass.grid_shift.xyz) % pass.grid_cells.xyz;
    low = pass.grid.xyz + (vec3(c) - 0.5) * pass.grid.w;
    high = low + 2.0 * pass.grid.w;
}
// (round NOISE2) How much of the cell's light entry `e` is expected to bring - the cell's sampling weight (ReGIR's target
// for the cell; the slots' distribution is this over its sum). It needs to be above 0 wherever a point of the box can get
// light from the entry (the estimate stays unbiased: the slots' weight is 1 / their probability), and close to the
// light's share there for the estimate to be good. A light tree's cluster importance (Conty Estevez and Kulla 2018,
// "Importance sampling of many lights with adaptive tree splitting"): the light's power over the squared distance from
// the box's centre plus a cell's side squared (the box's points spread round it) - in the light's unit at the receiver
// (light_point's `light`: a triangle's L A / (pi d^2) face-on, a lamp's colour x its falloff). Before, the most the entry
// could bring to
// the box's nearest point: a tiny bright triangle inside or next to the box (a sign's letter, a lit window's pane) then
// weighed its full radiance, as much as a street lamp lighting the whole cell - with the cells drawn by that weight, the
// cell's slots went to the letters and the lamp lighting the street got a few.
float cell_weight(uint e, vec3 low, vec3 high)
{
    vec4 place = bounds[2u * e];
    vec4 numbers = bounds[2u * e + 1u];
    uint kind = uint(numbers.w + 0.5);
    if (kind == 0u) {
        return 0.0;
    }
    vec3 centre = 0.5 * (low + high);
    float side = 0.5 * (high.x - low.x); // (the box is two cells wide)
    float d = max(length(place.xyz - centre) - place.w, 0.0);
    float d2 = d * d + side * side;
    if (kind == 1u) {
        return numbers.x / d2;
    }
    // a lamp: none where its reach ends before the box's nearest point (the lamp model's window: it brings nothing there)
    float core = numbers.y;
    float reach = numbers.z;
    float nearest = max(length(place.xyz - clamp(place.xyz, low, high)) - place.w, 0.0);
    if (!(core > 0.0) || !(reach > 0.0) || !(nearest < reach)) {
        return 0.0;
    }
    float x = nearest / reach;
    float window = 1.0 - x * x * x * x;
    float falloff = kind == 3u ? core / sqrt(d2 + core * core) : core * core / (core * core + d2);
    return numbers.x * falloff * window * window;
}

)";

// The two passes (PASS_TEMPORAL: the surface, the initial candidates, the temporal reuse; PASS_SPATIAL: the spatial
// reuse and the result). CHECK: the check's variant - the surface from camera rays, the result accumulated.
constexpr const char* kRestirBody = R"(
layout(local_size_x = 8, local_size_y = 8) in;
layout(std430, set = 0, binding = 6) buffer ReservoirsA { uvec4 res_a[]; };
layout(std430, set = 0, binding = 7) buffer ReservoirsB { uvec4 res_b[]; };
layout(std430, set = 0, binding = 8) buffer SurfacesNow { vec4 now_at[]; };
layout(std430, set = 0, binding = 9) buffer SurfacesNowMore { uvec4 now_more[]; };
layout(std430, set = 0, binding = 10) readonly buffer SurfacesBefore { vec4 before_at[]; };
layout(std430, set = 0, binding = 11) readonly buffer SurfacesBeforeMore { uvec4 before_more[]; };
#ifdef CHECK
layout(std430, set = 0, binding = 15) buffer Sums { vec4 sums[]; };
#else
layout(set = 0, binding = 12, r32f) uniform readonly image2D u_depth;
layout(set = 0, binding = 13, rgba16f) uniform writeonly image2D o_lamps;
layout(set = 0, binding = 14, rgba16f) uniform writeonly image2D o_lamps_on;
// (round BR) the lights' specular over the surface's specular albedo E - the view's specular input (vulkan_surface_light.h
// SurfaceInputs::specular, 0 where nothing wrote; ReSTIR GI adds its environment's to it after)
layout(set = 0, binding = 21, rgba16f) uniform writeonly image2D o_specular;
#endif
layout(std430, set = 0, binding = 18) buffer Counters { uint bad_samples; uint counter_spare[3]; uint di_counts[DI_COUNTS]; };

const uint FLAG_TEMPORAL = 1u;
const uint FLAG_SPATIAL = 2u;
const uint FLAG_ACCUMULATE = 4u;
const uint FLAG_PERMUTE = 8u;
const uint FLAG_BOILING = 16u;
const uint FLAG_NO_DIFFUSE = 32u;
const uint FLAG_NO_SPECULAR = 64u;
const uint FLAG_COUNT = 128u; // (round PERF6) the frame's counts kept (frame_profile - di_counts below)
const uint FLAG_LAYER_DEPTH = 256u; // (round U2) layer 1: the triangle at the layer's depth (primary)
const uint FLAG_GUIDE = 512u; // (round LD5) the visible lights guide the candidates and targets
const uint FLAG_KEPT_EMISSION = 4096u; // (round FLICK1 - rt_dev.h di_kept_emission)
const uint FLAG_RAY_PARALLEL = 2048u; // (round FLICK1 - rt_dev.h di_ray_parallel) the light ray as it was
const uint FLAG_UNSHADOWED = 8192u; // (round FLICK1 - rt_dev.h di_unshadowed)
const uint FLAG_HIDDEN_EMPTIED = 32768u; // (round FLICK1 - rt_dev.h di_hidden 1)
const uint FLAG_HIDDEN_RESET = 65536u;   // (di_hidden 2)
const uint FLAG_OWN_POINTS = 1024u; // (round FLICK1) a candidate's point the pixel's own
const uint MOST_SPATIAL = 4u;
// (round PERF6) What the passes did this frame, with frame_profile on (read with the pass's time - collect_timing): each
// invocation's own counts summed over its subgroup, one atomic a subgroup. The counts take no random numbers and change
// no sample.
uint g_miss_outside = 0u; // (the pixel's candidates from the whole list: its point outside the grid ...)
uint g_miss_unmade = 0u;  // (... or its cell not made this frame)
uint g_candidates = 0u;
uint g_rays = 0u;
uint g_long_rays = 0u;    // (rays longer than the grid's half width - far lights)
uint g_history = 0u;
uint g_pixel = 0u; // (round BUDGET: a pixel whose candidates were drawn)
void count_one(uint which, uint n)
{
    uint sum = subgroupAdd(n);
    if (subgroupElect() && sum != 0u) {
        atomicAdd(di_counts[which], sum);
    }
}
void count_ray(float reach)
{
    ++g_rays;
    if (reach > 0.5 * float(pass.grid_cells.x) * pass.grid.w) {
        ++g_long_rays;
    }
}
const uint LIGHT_RAYS = 15u;     // world, objects, alpha-tested, drawn apart (round PG) - the reference's light rays

float ray_offset(vec3 p) { return 0.02 + 2.0e-5 * max(abs(p.x), max(abs(p.y), abs(p.z))); }
vec3 world_at(vec2 pixel, float depth)
{
    vec4 w = pass.to_world * vec4(pixel, depth, 1.0);
    return w.xyz / w.w;
}
vec2 oct_wrap(vec2 v) { return (1.0 - abs(v.yx)) * vec2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0); }
vec2 oct_encode(vec3 n)
{
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    return n.z >= 0.0 ? n.xy : oct_wrap(n.xy);
}
vec3 oct_decode(vec2 e)
{
    vec3 n = vec3(e.x, e.y, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0) {
        n.xy = oct_wrap(n.xy);
    }
    return normalize(n);
}

// A pixel's surface: where it is, its shading normal (toward the eye) and its triangle's, whether it is an object's,
// its albedo (linear) - (round BR) and its material's F0 and roughness (its lights' specular is this pass's too);
// (round RR4) its smooth surface's height over the triangle there (rt_brdf.h smooth_lift - where a light ray toward a
// direction below the triangle's plane starts), kept with `valid` in one number: 1 + the height, 0 no surface.
struct Surface {
    vec3 at;
    vec3 n;
    vec3 ng;
    vec3 albedo;
    vec3 f0;
    float rough;
    bool valid;
    bool object;
    float lift;
};
Surface no_surface()
{
    return Surface(vec3(0.0), vec3(0.0, 1.0, 0.0), vec3(0.0, 1.0, 0.0), vec3(0.0), vec3(0.0), 1.0, false, false, 0.0);
}
void put_surface(uint i, Surface s)
{
    now_at[i] = vec4(s.at, s.valid ? 1.0 + s.lift : 0.0);
    now_more[i] = uvec4(packSnorm2x16(oct_encode(s.n)), packSnorm2x16(oct_encode(s.ng)),
                        packUnorm4x8(vec4(sqrt(clamp(s.albedo, 0.0, 1.0)), clamp(s.rough, 0.0, 1.0))),
                        (s.object ? 1u : 0u) | (packUnorm4x8(vec4(sqrt(clamp(s.f0, 0.0, 1.0)), 0.0)) << 8));
}
Surface surface_of(vec4 at, uvec4 more)
{
    Surface s;
    s.at = at.xyz;
    s.valid = at.w > 0.5;
    s.lift = max(at.w - 1.0, 0.0);
    s.n = oct_decode(unpackSnorm2x16(more.x));
    s.ng = oct_decode(unpackSnorm2x16(more.y));
    vec4 a = unpackUnorm4x8(more.z);
    s.albedo = a.rgb * a.rgb;
    s.rough = a.a;
    vec3 f = unpackUnorm4x8(more.w >> 8).rgb;
    s.f0 = f * f;
    s.object = (more.w & 1u) != 0u;
    return s;
}

// Whether `other` is the same surface as `s` near enough to share its light (its normal within acos tune.y, its plane
// within tune.z of the distance from the eye).
bool alike(Surface s, Surface other)
{
    if (!other.valid || dot(s.n, other.n) < pass.tune.y) {
        return false;
    }
    float distance = length(s.at - pass.eye.xyz);
    return abs(dot(other.at - s.at, s.ng)) <= pass.tune.z * distance && abs(dot(s.at - other.at, other.ng)) <= pass.tune.z * distance;
}

#ifndef CHECK
// (round PT4d) The depth's own surface at pixel `p` (its point `here`, seen along `dir`): where the drawn surface isn't the
// one the rays find - its outline drawn smoothed by the tessellation, a skinned body's, grass and litter drawn without a
// ray-traced copy - the point from the depth, its normal from the nearer neighbours' depths (facing the eye), a diffuse
// material (the inputs carry the light a white diffuser gets: the shading puts it on the surface's own material; no
// albedo for the lit-already colours' input). Before, such pixels got no lamps here - and none from the lamps pass (one
// owner) - and ReSTIR GI left the light store's environment there: the outline of every such surface flickered with the
// jitter between lit and not (Ray Reconstruction's halos round the skater, the archways, the grass).
vec3 depth_point(ivec2 q, out bool drawn)
{
    q = clamp(q, pass.rect.xy, pass.rect.xy + pass.rect.zw - 1);
    float d = imageLoad(u_depth, q).r;
    drawn = d < 1.0;
    return world_at(vec2(q) + 0.5, d);
}
Surface depth_surface(ivec2 p, vec3 here, vec3 dir)
{
    float best[2] = float[2](1.0e30, 1.0e30);
    vec3 step[2] = vec3[2](vec3(0.0), vec3(0.0));
    for (int k = 0; k < 4; ++k) {
        ivec2 o = k == 0 ? ivec2(1, 0) : (k == 1 ? ivec2(-1, 0) : (k == 2 ? ivec2(0, 1) : ivec2(0, -1)));
        bool drawn;
        vec3 q = depth_point(p + o, drawn);
        vec3 v = (q - here) * float(o.x + o.y); // (toward +x / +y)
        float apart = abs(dot(q - here, dir));
        int axis = k < 2 ? 0 : 1;
        if (drawn && apart < best[axis]) {
            best[axis] = apart;
            step[axis] = v;
        }
    }
    vec3 n = cross(step[0], step[1]);
    n = dot(n, n) > 0.0 ? normalize(n) : -dir;
    if (dot(n, dir) > 0.0) {
        n = -n;
    }
    // (round BR) a diffuser alone - F0 0: no specular. Its material isn't known (the shading's own would be put back on the
    // specular over a guessed one's E: the skater pale, his outline white).
    return Surface(here, n, n, vec3(0.0), vec3(0.0), 1.0, true, false, 0.0);
}
#endif

// (round OM - vulkan_restir_di.h SharedPrimary) The view's primary surface for ReSTIR GI: 5 x vec4 a pixel - at + valid,
// shading normal + roughness, triangle normal + flags (1 object, 2 metal), albedo, F0 - the material as the hit surface
// has it (not the check's). (Round NOBIAS3) The albedo row's w: which surface it is (kSharedPrimary*). (Round RR4) The
// first row's w: 0 no surface, else 1 + the smooth surface's height over the triangle (Surface's lift).
const float PRIMARY_NONE = 0.0;
const float PRIMARY_TRACED = 1.0;
const float PRIMARY_DEPTH = 2.0;
// (round U1 LAYERS) a pixel's rows: the five above, then where its point was the frame before (xyz; w 1: moved by the
// view's motion - PASS_PRIMARY); (round RR4) then which triangle it is - its instance and primitive (their bits) and the
// point's barycentrics on it (a traced surface's: PRIMARY_TRACED)
// (SHARED_ROWS: vulkan_restir_di.h kSharedSurfaceRows)
layout(buffer_reference, buffer_reference_align = 16, scalar) writeonly buffer SharedSurfaces { vec4 rows[]; };
// (round ALBEDO - `pt frames ... inputs`' di_material) the traced primary's material id + 1 (0: none) in the F0 row's w
uint g_primary_material = 0u;
uvec2 g_primary_triangle = uvec2(0u); // (round RR4) the traced primary's instance and primitive, its barycentrics
vec2 g_primary_bary = vec2(0.0);
Surface shared_primary(ivec2 p, Surface s, bool metal, vec3 f0, float rough, float kind)
{
    if (pass.surfaces.z != 0u) {
        ivec2 local = p - pass.rect.xy;
        uint at = (uint(local.y) * uint(pass.rect.z) + uint(local.x)) * SHARED_ROWS;
        SharedSurfaces rows = SharedSurfaces(pass.surfaces.xy);
        uint flags = (s.object ? 1u : 0u) | (metal ? 2u : 0u);
        rows.rows[at] = vec4(s.at, s.valid ? 1.0 + s.lift : 0.0);
        rows.rows[at + 1u] = vec4(s.n, rough);
        rows.rows[at + 2u] = vec4(s.ng, uintBitsToFloat(flags));
        rows.rows[at + 3u] = vec4(s.albedo, kind);
        rows.rows[at + 4u] = vec4(f0, float(g_primary_material));
        rows.rows[at + 6u] = vec4(uintBitsToFloat(g_primary_triangle.x), uintBitsToFloat(g_primary_triangle.y), g_primary_bary);
    }
    return s;
}

// The pixel's surface: the check's camera ray through its centre; the game's the prepass's depth there, its triangle the
// one a camera ray meets at that point (round CW: the one the prepass kept - trace_drawn, a blended layer too) -
// (round PT4d) where none does, the depth's own surface (depth_surface). (Round OM: written for ReSTIR GI as it is found.)
Surface primary(ivec2 p)
{
    vec2 centre = vec2(p) + 0.5;
    vec3 eye = pass.eye.xyz;
    vec3 dir;
    float reach;
    float expected = -1.0;
#ifdef CHECK
    dir = normalize(world_at(centre, 1.0) - eye);
    reach = 1.0e6;
#else
    float d = imageLoad(u_depth, p).r;
    if (!(d < 1.0)) {
        return shared_primary(p, no_surface(), false, vec3(0.0), 1.0, PRIMARY_NONE);
    }
    vec3 here = world_at(centre, d);
    expected = length(here - eye);
    if (!(expected > 0.0)) {
        return shared_primary(p, no_surface(), false, vec3(0.0), 1.0, PRIMARY_NONE);
    }
    dir = (here - eye) / expected;
    reach = expected * 1.05 + 1.0;
    // (round U2) layer 1: the triangle at the layer's own depth (depth_triangle - the see-through surface the raster drew
    // there, not the camera ray's drawn rule), its material read as layer 0's is: glass and water with their F0 and
    // roughness (hit_surface_at's in-place material), so ReSTIR GI's specular sample there is their reflection. Before
    // (round U1), the depth's own surface - a white diffuser, no specular.
    bool layer_depth = (pass.counts.w & FLAG_LAYER_DEPTH) != 0u;
#endif
    uint instance;
    uint primitive;
    uint id;
    vec2 bary;
    float t;
    mat4x3 to_world;
    HitSurface h;
    // (round BAKEALB - ray cones) the pixel's footprint: its neighbours' rays (the check's camera rays: none - the most
    // detailed levels), sampled as the raster samples the pixel
    HitCone cone = no_cone();
#ifndef CHECK
    cone.origin = eye;
    cone.dx = world_at(centre + vec2(1.0, 0.0), d) - eye;
    cone.dy = world_at(centre + vec2(0.0, 1.0), d) - eye;
    cone.bias = pass.cone.x;
    cone.most_anisotropy = max(pass.cone.y, 1.0);
#endif
#ifndef CHECK
    ray_drawn_least = coverage_least(uvec2(p), pass.cone.z); // (round SKIN: the prepass's threshold here)
    ray_drawn_from = pass.cone.w > 0.5 ? drawn_near(expected) : 0.0; // (round NEARRAY)
#endif
    // camera_surface's steps (vulkan_rt_scene.h), with the fallback below, as one loop over the surfaces whose hit is
    // read: (round GPU) hit_surface_at - the material at the raster's mips, the pass's bulk - inlined once, not three
    // times (camera_surface's hit and its layer's, the fallback's): the pass's code and registers were set by the copies.
    // The same surfaces, read with the same arguments, in the same order.
    // (round PANES - vulkan_rt_scene.h depth_triangle) where the rays' drawn rule decides otherwise than the raster did (a
    // pane's border at the coverage threshold, a cut-out's texel edge), the triangle the depth's point lies on - the
    // surface the raster drew there, its material known. Before, such a pixel took the depth's own surface: a normal
    // from its neighbours' depths, another surface's on a strip one or two pixels wide (Training's glass box: its frames'
    // strips lit by the sky through the hall's roof, ReSTIR GI's irradiance there x 10 000).
    const uint READ_HIT = 0u;      // camera_surface's hit (trace_drawn_layered's, at the depth's distance)
    const uint READ_LAYER = 1u;    // ... the blended world layer lying on it
    const uint READ_FALLBACK = 2u; // the depth's own triangle (depth_triangle)
    const uint READ_DONE = 3u;
    bool layered;
    uint li;
    uint lp;
    uint lid;
    vec2 lb;
    mat4x3 lw;
    bool found = false;
    uint reading = READ_HIT;
    layered = false;
#ifdef CHECK
    bool layer_depth = false;
#endif
    if (layer_depth ||
        !trace_drawn_layered(eye, dir, reach, expected, instance, primitive, id, bary, t, to_world, layered, li, lp, lid, lb,
                             lw) ||
        (expected >= 0.0 && abs(t - expected) > 1.0 + 0.02 * expected)) {
        reading = READ_FALLBACK;
    }
    while (reading != READ_DONE) {
#ifdef CHECK
        if (reading == READ_FALLBACK) {
            break;
        }
#else
        if (reading == READ_FALLBACK &&
            !depth_triangle(layer_depth ? RAY_LAYER_ONE : RAY_DRAWN, eye, dir, expected, instance, primitive, id, bary, t,
                            to_world)) {
            break;
        }
#endif
        bool is_layer = reading == READ_LAYER;
        HitSurface read;
        bool got = hit_surface_at(is_layer ? li : instance, is_layer ? lp : primitive, is_layer ? lid : id,
                                  is_layer ? lb : bary, is_layer ? lw : to_world, dir, cone, read) && !read.hidden;
        if (is_layer) {
            if (got && !read.cut_out) {
                float a = clamp(read.alpha, 0.0, 1.0);
                h.base_colour = mix(h.base_colour, read.base_colour, a);
                h.material.albedo = mix(h.material.albedo, read.material.albedo, a);
                h.material.f0 = mix(h.material.f0, read.material.f0, a);
                h.material.roughness = mix(h.material.roughness, read.material.roughness, a);
            }
            reading = READ_DONE;
        } else if (got) {
            h = read;
            found = true;
            reading = reading == READ_HIT && layered ? READ_LAYER : READ_DONE;
        } else {
            reading = reading == READ_HIT ? READ_FALLBACK : READ_DONE;
        }
    }
    if (!found) {
#ifdef CHECK
        return shared_primary(p, no_surface(), false, vec3(0.0), 1.0, PRIMARY_NONE);
#else
        return shared_primary(p, depth_surface(p, here, dir), false, vec3(0.0), 1.0, PRIMARY_DEPTH);
#endif
    }
    Surface s;
    s.at = h.position;
    s.ng = h.normal;
    s.lift = h.lift;
    s.n = dot(h.shading_normal, -dir) > 0.0 ? h.shading_normal : h.normal;
    // (round U2) where the surface carries a body's waves (water_surface_normal: its instance's water row), its shading
    // normal is their facet there - every ray's water (water_surface_facet): GI's specular sample follows the waves
    vec3 waves;
    if (water_surface_normal(instance, h.position, waves)) {
        s.n = water_surface_facet(instance, h.position, h.normal, dir);
    }
    s.albedo = h.base_colour;
    // (the albedo, the material's F0 and roughness as the surface has them: a check's material is put on them by who
    // reads the rows - primary_found, ReSTIR GI's shared_surface)
    s.f0 = h.material.f0;
    s.rough = h.material.roughness;
    s.object = (geometry_record(instance).instance_flags & HIT_INSTANCE_OBJECT) != 0u;
    s.valid = true;
    g_primary_material = id + 1u;
    g_primary_triangle = uvec2(instance, primitive);
    g_primary_bary = bary;
    return shared_primary(p, s, h.kind == HIT_KIND_METAL, h.material.f0, h.material.roughness, PRIMARY_TRACED);
}

// (round PERF6) The pixel's surface as PASS_PRIMARY found it, from the shared rows it wrote (full precision: the same
// numbers primary() returned - the check's material put back on it as primary() does).
layout(buffer_reference, buffer_reference_align = 16, scalar) readonly buffer SharedRows { vec4 rows[]; };
Surface primary_found(ivec2 local)
{
    uint at = (uint(local.y) * uint(pass.rect.z) + uint(local.x)) * SHARED_ROWS;
    SharedRows rows = SharedRows(pass.surfaces.xy);
    vec4 a = rows.rows[at];
    vec4 n = rows.rows[at + 1u];
    vec4 ng = rows.rows[at + 2u];
    Surface s;
    s.at = a.xyz;
    s.valid = a.w > 0.5;
    s.lift = max(a.w - 1.0, 0.0);
    s.n = n.xyz;
    s.rough = n.w;
    s.ng = ng.xyz;
    s.object = (floatBitsToUint(ng.w) & 1u) != 0u;
    s.albedo = rows.rows[at + 3u].rgb;
    s.f0 = rows.rows[at + 4u].rgb;
#ifdef CHECK
    if (s.valid) {
        s.f0 = vec3(pass.force.y);
        s.rough = pass.force.x;
    }
#endif
    return s;
}
// (round U1 LAYERS) Where the pixel's point was the frame before (PASS_PRIMARY's sixth row: the view's motion where a
// draw moved it - the skater -, else the point itself).
vec3 primary_then(ivec2 local, vec3 at)
{
    SharedRows rows = SharedRows(pass.surfaces.xy);
    vec4 then = rows.rows[(uint(local.y) * uint(pass.rect.z) + uint(local.x)) * SHARED_ROWS + 5u];
    return then.w > 0.5 ? then.xyz : at;
}

#ifdef PASS_PRIMARY
#ifndef CHECK
// (round U1 LAYERS - the denoiser's point_then, vulkan_denoise.cpp) Where the pixel's point was the frame before, by the
// view's motion where a draw wrote it and it isn't the camera's own (a moving object - the skater): its point on that
// pixel's ray in the last view at the depth it had then. False: the world's - the camera's reprojection of the point.
layout(set = 0, binding = 26, rgba16f) uniform readonly image2D u_motion;
const float MOTION_NONE = 999.0;
const float MOTION_OWN = 0.5; // (pixels: the motion's halves keep a few hundredths at a frame's moves)
bool point_then(ivec2 p, vec3 at, out vec3 then)
{
    then = at;
    if (!(pass.prev_forward.w > 0.5)) {
        return false;
    }
    vec4 m = imageLoad(u_motion, p);
    if (!(m.x < MOTION_NONE) || !(m.w > 0.0)) {
        return false;
    }
    vec2 px = vec2(p) + 0.5 + m.xy * vec2(pass.rect.zw);
    vec4 clip = pass.prev_to_pixel * vec4(at, 1.0);
    if (clip.w > 0.0 && distance(px, clip.xy / clip.w) <= MOTION_OWN) {
        return false;
    }
    vec4 a = pass.prev_to_world * vec4(px, 0.5, 1.0);
    vec3 ray = a.xyz / a.w - pass.prev_eye.xyz;
    float along = abs(dot(ray, pass.prev_forward.xyz));
    if (!(along > 0.0)) {
        return false;
    }
    then = pass.prev_eye.xyz + ray * (m.w / along);
    return true;
}
#endif
// (round PERF6) The pixels' primary surfaces - the camera rays and their hit surfaces - in a pass of their own (wavefront
// style, as ReSTIR GI's samples, round PERF5): the temporal pass then holds the light points and light rays alone.
// (Round U1 LAYERS) Over the layer's tiles (vulkan_layer_tiles.h); and where the point was the frame before - the shared
// rows' sixth - for both ReSTIRs' temporal reuse.
void main()
{
    ivec2 local;
    if (!layer_pixel(pass.tiles.xy, local) || any(greaterThanEqual(local, pass.rect.zw))) {
        return;
    }
    Surface s = primary(pass.rect.xy + local);
    if (pass.surfaces.z != 0u) {
        vec3 then = s.at;
        bool moved = false;
#ifndef CHECK
        moved = s.valid && point_then(pass.rect.xy + local, s.at, then);
#endif
        SharedSurfaces rows = SharedSurfaces(pass.surfaces.xy);
        rows.rows[(uint(local.y) * uint(pass.rect.z) + uint(local.x)) * SHARED_ROWS + 5u] = vec4(then, moved ? 1.0 : 0.0);
    }
    if ((pass.counts.w & FLAG_COUNT) != 0u) {
        count_one(DI_COUNT_CAMERA_CANDIDATES, g_ray_candidates[0]);
    }
}
#endif

// A light sample - the list's entry `e` and a point on it (`uv`: uniform on an emitting triangle; an analytic lamp's own
// point) - seen from a surface: the light a white diffuser there would get from it unshadowed (`light`: the emission at
// that point - a triangle's lamp texels, its store's emission there), the target (its luminance: what the sample brings,
// visibility aside), the way to it and how far to trace, and its pdf in the list's measure (a lamp: its pick; a triangle:
// its pick / its area - a density over its area, as `light` is).
// (round PT4b) The target was a triangle's mean radiance (its listed power / 2 pi A) x the geometry, the exact emission
// only for the shading: on a lamp drawn in a texture (light on its lamp texels alone - often 1 texel in 10 or 100) a
// sample between the texels kept its weight and brought nothing, one on them brought 1 / their share of the mean - and
// the reuse kept and spread both for frames (M up to 20 x the candidates): black and white blotches with hard edges
// that Ray Reconstruction takes for the picture (Boston's walls blown white, the speckled pools). The target is now the
// sample's own emission: RIS resamples toward what a sample brings, a sample's weight is what it is worth.
struct LightPoint {
    vec3 light;
    float target;
    vec3 dir;
    float reach;
    float pdf;
    vec3 emitted; // (round BUDGET) a triangle's emission at the point (what a reservoir keeps of it)
};
// (round WS) The target: the luminance of what the sample brings through the surface's whole BRDF - a white diffuser's
// lobe (`light` itself) and the material's specular lobe toward the eye (RTXDI's target for a light sample: the
// surface's BRDF x the light, unshadowed). Before, the diffuse lobe's alone: the lights' specular (the same sample
// through the specular lobe - put_result) on a smooth surface came from samples drawn for the diffuse, a lamp landing in
// the narrow lobe by chance then worth many times its share (round BR's finding for GI). Diffuse and specular stay
// unbiased (any target that is > 0 wherever the light is); the specular lobe is now sampled where it is bright.
// (round ONEPASS) What of the target is the surface's alone, whatever the light: worked out once for its candidates.
struct Lobe {
    vec3 v;
    float nv;
    float a;
    vec3 compensation;
    bool shiny;
};
Lobe lobe_of(Surface s)
{
    Lobe b = Lobe(vec3(0.0), 0.0, 0.0, vec3(0.0), max(s.f0.r, max(s.f0.g, s.f0.b)) > 0.0);
    if (b.shiny) {
        b.v = normalize(pass.eye.xyz - s.at);
        b.nv = max(dot(s.n, b.v), 1.0e-4);
        b.a = brdf_alpha(s.rough);
        b.compensation = brdf_compensation(s.f0, brdf_dfg(b.nv, s.rough));
    }
    return b;
}
float lobe_target(Lobe b, Surface s, vec3 dir, vec3 light)
{
    float diffuse = path_luma(light);
    if (!b.shiny) {
        return diffuse;
    }
    float facing = dot(s.n, dir);
    vec3 specular = brdf_specular(s.f0, b.a, b.compensation, b.nv, s.n, b.v, dir) * (light / max(facing, 1.0e-4));
    float both = diffuse + path_luma(max(specular, vec3(0.0)));
    return isnan(both) || isinf(both) ? diffuse : both;
}
float light_target(Surface s, vec3 dir, vec3 light) { return lobe_target(lobe_of(s), s, dir, light); }
// The point's light, way, reach and pdf, its target left out (light_point: with it) - true where it brings any light.
bool light_lit(uint e, vec2 uv, Surface s, out LightPoint lp)
{
    lp = LightPoint(vec3(0.0), 0.0, vec3(0.0, 1.0, 0.0), 0.0, 0.0, vec3(0.0));
    if (e >= pass.counts.x) {
        return false;
    }
    LightEntry entry = light_entries[e];
    uint kind = light_kind(entry.payload);
    uint index = light_index(entry.payload);
    if (kind == LIGHT_TRIANGLE) {
        uvec4 listed = emitter_entries[index];
        HitVertices tri;
        if (!hit_vertices(listed.x, listed.y, tri)) {
            return false;
        }
        mat4x3 to_world = instance_transform(listed.x);
        vec3 a = to_world * vec4(tri.position[0], 1.0);
        vec3 b = to_world * vec4(tri.position[1], 1.0);
        vec3 c = to_world * vec4(tri.position[2], 1.0);
        vec3 across = cross(b - a, c - a);
        float twice = length(across);
        if (!(twice > 0.0)) {
            return false;
        }
        float area = 0.5 * twice;
        vec3 bc = path_triangle_point(uv.x, uv.y);
        vec3 y = a * bc.x + b * bc.y + c * bc.z;
        vec3 to = y - s.at;
        float d2 = dot(to, to);
        float d = sqrt(d2);
        if (!(d > 0.0)) {
            return false;
        }
        vec3 dir = to / d;
        float cos_here = dot(s.n, dir);
        float cos_there = emitter_cos(emitter_faces(listed.x, listed.y), across, -dir); // (round EMIT; LD3: its light's)
        if (!(cos_here > 0.0) || !(cos_there > 0.0)) {
            return false;
        }
        float g = cos_here * cos_there / (PATH_PI * d2);
        vec3 emitted;
        if (!hit_emission_of(listed.x, listed.y, instance_material(listed.x), bc.yz, tri, emitted)) { // (round PERF2: its corners read once)
            return false;
        }
        lp.emitted = max(emitted, vec3(0.0));
        lp.light = lp.emitted * g;
        lp.dir = dir;
        lp.reach = max(d * 0.999 - ray_offset(y), 0.0);
        lp.pdf = entry.pdf / area;
        return path_luma(lp.light) > 0.0;
    }
    if (kind == LIGHT_LAMP) {
        LightRecord light = lamps[index];
        vec3 from;
        float g = lamp_geometry(light, s.at, s.n, from);
        if (!(g > 0.0)) {
            return false;
        }
        vec3 to = from - s.at;
        float d = length(to);
        vec3 dir = to / max(d, 1.0e-6);
        if (!(dot(s.n, dir) > 1.0e-4)) {
            return false;
        }
        lp.light = max(light.colour.rgb, vec3(0.0)) * g;
        lp.dir = dir;
        lp.reach = max(d - light.at.w, 0.0);
        lp.pdf = entry.pdf;
        return path_luma(lp.light) > 0.0;
    }
    return false;
}
bool light_point(uint e, vec2 uv, Surface s, out LightPoint lp)
{
    if (!light_lit(e, uv, s, lp)) {
        return false;
    }
    lp.target = light_target(s, lp.dir, lp.light);
    return lp.target > 0.0;
}
// (round BUDGET) The same light point from the entry's prepared record (PASS_BOUNDS, once a frame - RTXDI's "prepare
// lights": its corners in the world) and the emission at the point as it was found (`emitted`: a presampled point's, or
// what a reservoir kept of its sample): no corners, transform, store or texel read. The point, direction, reach,
// geometry term and pdf are light_point's exactly. Every resampling target (the candidates, the temporal and spatial
// reuse) is evaluated with it; the chosen sample's light is light_point's own where it is shaded (PASS_SPATIAL), once a
// pixel. A lamp's is light_point's (no texel).
bool light_lit_at(uint e, vec2 uv, vec3 emitted, Surface s, out LightPoint lp)
{
    lp = LightPoint(vec3(0.0), 0.0, vec3(0.0, 1.0, 0.0), 0.0, 0.0, vec3(0.0));
    if (e >= pass.counts.x) {
        return false;
    }
    LightEntry entry = light_entries[e];
    if (light_kind(entry.payload) != LIGHT_TRIANGLE) {
        return light_lit(e, uv, s, lp);
    }
    vec3 a = bounds[record_at(e)].xyz;
    vec3 b = bounds[record_at(e) + 1u].xyz;
    vec3 c = bounds[record_at(e) + 2u].xyz;
    vec3 across = cross(b - a, c - a);
    float twice = length(across);
    if (!(twice > 0.0)) {
        return false;
    }
    vec3 bc = path_triangle_point(uv.x, uv.y);
    vec3 y = a * bc.x + b * bc.y + c * bc.z;
    vec3 to = y - s.at;
    float d2 = dot(to, to);
    float d = sqrt(d2);
    if (!(d > 0.0)) {
        return false;
    }
    vec3 dir = to / d;
    float cos_here = dot(s.n, dir);
    // (round EMIT: the triangle's faces - emitter_faces, round LD3: its light's - in its record's first word w)
    float cos_there = emitter_cos(bounds[record_at(e)].w, across, -dir);
    if (!(cos_here > 0.0) || !(cos_there > 0.0)) {
        return false;
    }
    lp.emitted = max(emitted, vec3(0.0));
    lp.light = lp.emitted * (cos_here * cos_there / (PATH_PI * d2));
    lp.dir = dir;
    lp.reach = max(d * 0.999 - ray_offset(y), 0.0);
    lp.pdf = entry.pdf / (0.5 * twice);
    return path_luma(lp.light) > 0.0;
}
bool light_point_at(uint e, vec2 uv, vec3 emitted, Surface s, out LightPoint lp)
{
    if (!light_lit_at(e, uv, emitted, s, lp)) {
        return false;
    }
    lp.target = light_target(s, lp.dir, lp.light);
    return lp.target > 0.0;
}

// (round LEANPICK) light_point for a candidate at the pixel's own point: the triangle from its prepared record, and its
// emission read there only where the surface and the triangle face each other - and not at all on a triangle that glows
// evenly (its record's second word w: every presampled point's emission the same to 1 / 64), whose presampled emission
// stands for it. The target alone: the chosen sample's light is light_point's own, read at its point (PASS_INDEPENDENT).
bool light_lit_own(uint e, vec2 uv, Surface s, out LightPoint lp)
{
    if (e >= pass.counts.x || light_kind(light_entries[e].payload) != LIGHT_TRIANGLE) {
        return light_lit(e, uv, s, lp);
    }
    if (bounds[record_at(e) + 1u].w > 0.0) {
        return light_lit_at(e, uv, bounds[record_at(e) + 3u].yzw, s, lp);
    }
    // (round NEARGLOW) A textured one's: half the emission found this frame in the point's own cell of the triangle's 8 x 8
    // (PASS_BOUNDS' presampled points: no texel read for a candidate), half the triangle's mean (its listed power's L). The
    // target only has to be over 0 wherever the light is, and what the sample brings is its point's own texel
    // (PASS_INDEPENDENT) over this target's odds: unbiased, the sample's weight at most 2 x its texel over the mean.
    uvec2 cell = min(uvec2(uv * float(PRESAMPLED_SIDE)), uvec2(PRESAMPLED_SIDE - 1u));
    vec3 near = bounds[record_at(e) + 3u + cell.y * PRESAMPLED_SIDE + cell.x].yzw;
    return light_lit_at(e, uv, 0.5 * (near + vec3(bounds[2u * e + 1u].y * PATH_PI)), s, lp);
}

// What of the light gets from it to the surface (the one light ray - vulkan_rt_scene.h ray_light). (Round RR4) A light
// counts where it is in front of the shading normal (light_point: before, in front of the triangle too - a lamp low
// behind a smooth mesh's triangle lit it triangle by triangle); whether it gets there is this ray's, which toward a
// light below the triangle's plane starts on the smooth surface (rt_brdf.h smooth_lift, brdf_ray_toward): a rounded
// body's own triangles don't stop it, a hollow's and a flat surface's do.
vec3 seen_ray(Surface s, LightPoint lp)
{
    // (round FLICK1) The ray ends at the light's point - `reach` along lp.dir from the surface's point, where the sample
    // is measured from - wherever it starts: off the surface by the rays' offset, and on the smooth surface where that
    // applies. Before, the offset start kept the point's direction and length: the ray ran parallel to the true one and
    // ended the offset beyond the light's own plane wherever that plane was nearer than about 1000 offsets (20 units)
    // - through the lamp's own triangle, the lamp hiding itself. A wall 5 units from a fitting had 1 - 37 % of its
    // light, from the few points near the fitting's edge whose ray missed it (the check's near case).
    vec3 start = s.at + s.ng * ray_offset(s.at);
    vec3 to = s.at + lp.dir * lp.reach - start;
    float reach = length(to);
    vec3 dir = reach > 0.0 ? to / reach : lp.dir;
    if ((pass.counts.w & FLAG_RAY_PARALLEL) != 0u) {
        dir = lp.dir;
        reach = lp.reach;
    }
    vec3 from = brdf_ray_toward(start, s.ng, s.lift, dir, reach);
    return ray_light_leaving(LIGHT_RAYS, from, s.ng, dir, reach);
}
// (round FLICK1 - rt_dev.h di_unshadowed) the shading's answer: every light point seen when asked (the held sample's
// visibility taken out, to tell it from its weight's walk)
vec3 seen(Surface s, LightPoint lp)
{
    return (pass.counts.w & FLAG_UNSHADOWED) != 0u ? vec3(1.0) : seen_ray(s, lp);
}
bool seen_at_all(vec3 through) { return max(through.r, max(through.g, through.b)) > 0.0; }

// (round PT4c) The light grid's cell holding a point (NO_CELL outside it or with no grid).
const uint NO_CELL = 0xFFFFFFFFu;
uint grid_cell_of(vec3 p)
{
    if (pass.grid_cells.w == 0u) {
        return NO_CELL;
    }
    vec3 at = floor((p - pass.grid.xyz) / pass.grid.w);
    if (any(lessThan(at, vec3(0.0))) || any(greaterThanEqual(at, vec3(pass.grid_cells.xyz)))) {
        g_miss_outside = 1u;
        return NO_CELL;
    }
    // (round PERF3 - vulkan_light_list.cpp light_grid_slot) the cell by its place in the world; one made this frame (else
    // the list by power, as outside the grid), marked as wanted
    uvec3 c = (uvec3(at) + pass.grid_shift.xyz) % pass.grid_cells.xyz;
    uint cell = (c.y * pass.grid_cells.z + c.z) * pass.grid_cells.x + c.x;
    uvec4 state = grid_words[GRID_STATE_WORD + cell];
    if (state.y != pass.counts.z) {
        grid_words[GRID_STATE_WORD + cell].y = pass.counts.z;
    }
    g_miss_unmade = state.x == pass.counts.z ? 0u : 1u;
    return state.x == pass.counts.z ? cell : NO_CELL;
}
// (round LD5) The cell holding a point if it was made this frame - read only (no mark, no count): the shading's cell
uint grid_cell_made(vec3 p)
{
    if (pass.grid_cells.w == 0u) {
        return NO_CELL;
    }
    vec3 at = floor((p - pass.grid.xyz) / pass.grid.w);
    if (any(lessThan(at, vec3(0.0))) || any(greaterThanEqual(at, vec3(pass.grid_cells.xyz)))) {
        return NO_CELL;
    }
    uvec3 c = (uvec3(at) + pass.grid_shift.xyz) % pass.grid_cells.xyz;
    uint cell = (c.y * pass.grid_cells.z + c.z) * pass.grid_cells.x + c.x;
    return grid_words[GRID_STATE_WORD + cell].x == pass.counts.z ? cell : NO_CELL;
}

// (round LD5 - kVisibleKeep) A pixel's resampling target is the unshadowed light's x its expected visibility from its
// point's cell: HIDDEN_WEIGHT for a light the cell's rays were blocked from lately and reached from none (MegaLights' guide
// by history), 1 for one reached, the share of the cell's rays that reached their light for one not tried: one function of
// the light for every resampling step of the pixel this frame (g_visible_cell, set once a pass). A neighbour's or last frame's target is
// its own cell's record (visible_factor_in) - last frame's as it was then (visible_factor_before).
uint g_visible_cell = NO_CELL; // (NO_CELL: no guide)
void visible_use(uint cell)
{
    g_visible_cell = (pass.counts.w & FLAG_GUIDE) != 0u ? cell : NO_CELL;
}
float visible_factor_in(uint cell, uint key)
{
    if (cell == NO_CELL) {
        return 1.0;
    }
    uint b = visible_base(cell);
    if (visible_marked(b + VISIBLE_HIDDEN, key)) {
        return HIDDEN_WEIGHT;
    }
    return visible_marked(b + VISIBLE_SEEN, key) ? 1.0 : max(HIDDEN_WEIGHT, uintBitsToFloat(visible_words[b + VISIBLE_SHARE]));
}
float visible_factor(uint key) { return visible_factor_in(g_visible_cell, key); }
// (the factor by the cell's record as it was the frame before - the cells pass keeps it: last frame's targets)
float visible_factor_before(uint cell, uint key)
{
    if (cell == NO_CELL) {
        return 1.0;
    }
    uint b = visible_base(cell);
    if (visible_marked(b + VISIBLE_HIDDEN_BEFORE, key)) {
        return HIDDEN_WEIGHT;
    }
    return visible_marked(b + VISIBLE_SEEN, key) ? 1.0 : max(HIDDEN_WEIGHT, uintBitsToFloat(visible_words[b + VISIBLE_SHARE_BEFORE]));
}
#if defined(PASS_SPATIAL) || defined(PASS_INDEPENDENT)
// What the pixel's ray found of its light, put in its cell's record for this frame: its bit in this frame's seen or hidden
// mask of the ring (the reads first: most pixels of a cell find what another already put there), the ray counted, and a
// light it reached with what it brought in the inbox
void visible_record(uint cell, uint key, bool seen, float brought)
{
    uint b = visible_base(cell);
    uint frame = pass.counts.z;
    uint bit = visible_bit(key);
    uint ring = b + VISIBLE_RING + VISIBLE_FRAME * (frame % VISIBLE_KEEP);
    uint word = ring + (seen ? 0u : VISIBLE_WORDS) + (bit >> 5u);
    uint flag = 1u << (bit & 31u);
    if ((visible_words[word] & flag) == 0u) {
        atomicOr(visible_words[word], flag);
    }
    // the rays counted (a subgroup's at once where its pixels share the cell)
    uint reached = seen ? 1u : 0u;
    if (subgroupAllEqual(cell)) {
        uint reached_all = subgroupAdd(reached);
        uint blocked_all = subgroupAdd(1u - reached);
        if (subgroupElect()) {
            if (reached_all != 0u) {
                atomicAdd(visible_words[ring + VISIBLE_REACHED], reached_all);
            }
            if (blocked_all != 0u) {
                atomicAdd(visible_words[ring + VISIBLE_REACHED + 1u], blocked_all);
            }
        }
    } else {
        atomicAdd(visible_words[ring + VISIBLE_REACHED + 1u - reached], 1u);
    }
    if (!seen) {
        return;
    }
    // its inbox slot keeps this frame's brightest find (the cells pass takes it into the table): the lights a pixel finds
    // rarely and then brightly - the spikes - first (a race between pixels leaves one of them, perhaps one's key with the
    // other's light: a hint, no weight depends on it)
    if (!(brought > 0.0)) {
        return;
    }
    uint slot = b + VISIBLE_INBOX_AT + 2u * visible_slot(key);
    if (brought > uintBitsToFloat(visible_words[slot + 1u])) {
        visible_words[slot] = key + 1u;
        visible_words[slot + 1u] = floatBitsToUint(brought);
    }
}
#endif

// A reservoir: its sample (the list's entry + 1 - 0: none -, the point on it), its weight W (the unbiased contribution
// weight: 1 / the sample's effective pdf) and its sample count M.
struct Reservoir {
    uint entry;
    vec2 uv;
    float W;
    float M;
    vec3 light; // (round BUDGET) the emission at its point as it was found (light_point_at)
};
// (round BUDGET: two words a pixel - the second the emission)
Reservoir reservoir_of(uvec4 v, uvec4 more)
{
    return Reservoir(v.x, unpackUnorm2x16(v.y), uintBitsToFloat(v.z), uintBitsToFloat(v.w), uintBitsToFloat(more.xyz));
}
uvec4 words_of(Reservoir r) { return uvec4(r.entry, packUnorm2x16(r.uv), floatBitsToUint(r.W), floatBitsToUint(r.M)); }
uvec4 more_words_of(Reservoir r) { return uvec4(floatBitsToUint(r.light), 0u); }
Reservoir no_reservoir(float m) { return Reservoir(0u, vec2(0.0), 0.0, m, vec3(0.0)); }
// (a point's numbers as the reservoir keeps them: what it is drawn with is what it is found again with)
vec2 kept_uv(vec2 uv) { return round(clamp(uv, 0.0, 1.0) * 65535.0) / 65535.0; }
float good(float x) { return isnan(x) || isinf(x) ? 0.0 : x; }

#if defined(PASS_TEMPORAL) || defined(PASS_INDEPENDENT)
// (round BUDGET) The pixel's initial candidates (round PERF6's PASS_CANDIDATES, now in the temporal pass again - neither
// traces a ray: the picks no longer go through memory): `kept` the pick's entry + 1, point, the weights' sum and its
// target, `rng` the pixel's random state after them, `kept_light` the pick's emission.
// (round DICE) The share of a cell's slots an entry really has this frame. The slots are one systematic draw in the list's
// order, so an entry's are one run: its ends by binary search. A slot's own weight (the cell's total over the entry's) is
// the share the draw has on average - read by every pixel of the cell, a frame whose draw gave a light one slot more than
// its share lit the whole cell that much too bright. With the real share, and one candidate always from the list by power
// (its pdf exact, no light missing from it), a frame's draw decides how well its lights are picked, not how bright they
// are (Veach and Guibas 1995's balance heuristic over the techniques).
uint cell_slots_before(uint cell, uint name)
{
    uint low = 0u;
    uint high = pass.grid_cells.w;
    while (low < high) {
        uint middle = (low + high) / 2u;
        if (slot_entry(cells[cell * pass.grid_cells.w + middle].x) < name) {
            low = middle + 1u;
        } else {
            high = middle;
        }
    }
    return low;
}
// (round PIECES) What is counted is the entry's piece of a lamp, not the triangle: a list of 2,459 triangles leaves most out
// of 512 slots each frame, and one left out is found by the pick by power alone, as rarely as its power is small - bright
// when it is (Training: the patches' swing 2.5 x). A pixel takes the slot's piece and draws its own triangle in it by power:
// the entry's density is its piece's real share x its part of the piece.
float cell_real_share(uint cell, uint e)
{
    vec4 piece = pieces[e];
    if (!(piece.w > 0.0)) {
        return 0.0;
    }
    // (round ONEPASS: the piece's slots are one run, and each says how long it is - slot_held)
    uint first = cell_slots_before(cell, floatBitsToUint(piece.x) + 1u);
    uint word = first < pass.grid_cells.w ? cells[cell * pass.grid_cells.w + first].x : 0u;
    uint held = slot_entry(word) > floatBitsToUint(piece.x) && slot_entry(word) <= floatBitsToUint(piece.y) ? slot_held(word) : 0u;
    return float(held) / float(pass.grid_cells.w) * light_entries[e].pdf / piece.w;
}
// (round LEANPICK) the same from the slot the entry was drawn from: its piece's slots counted already (slot_held)
float slot_real_share(uint held, uint e)
{
    float whole = pieces[e].w;
    return whole > 0.0 ? float(held) / float(pass.grid_cells.w) * light_entries[e].pdf / whole : 0.0;
}
// A triangle of the piece entry `e` is in, by power.
uint piece_pick(uint e, float u)
{
    vec4 piece = pieces[e];
    uint low = floatBitsToUint(piece.x);
    uint high = floatBitsToUint(piece.y) - 1u;
    float at = u * piece.w;
    while (low < high) {
        uint middle = (low + high) / 2u;
        if (pieces[middle].z > at) {
            high = middle;
        } else {
            low = middle + 1u;
        }
    }
    return light_entries[low].pdf > 0.0 ? low : e;
}
// (round PICKS) `turn`: which of the pixel's independent samples (kIndependentSamples) - each its own random sequence.
void initial_candidates(ivec2 local, uint turn, Surface s, out uvec4 kept, out uint rng_after, out vec3 kept_light)
{
    uint rng = path_sequence_start(uint(local.x), uint(local.y), pass.counts.z, pass.params.w + turn * 0x632BE5ABu);
    // 1. the initial candidates, resampled toward the target - (round PT4c) from the pixel's cell of the light grid (its
    // point moved by up to half a cell first: no cell edges in the picture), each slot a light with its unbiased
    // contribution weight; outside the grid from the whole list by power
    uint count = pass.counts.x;
    uint cell = grid_cell_of(s.at + (vec3(path_next(rng), path_next(rng), path_next(rng)) - 0.5) * pass.grid.w);
    uint candidates = pass.params.x;
    uint picked = 0u;
    vec2 picked_uv = vec2(0.0);
    vec3 picked_light = vec3(0.0);
    float wsum = 0.0;
    float chosen = 0.0;
    // (round LD5 - kVisibleKeep) the visible lights of the cell holding the pixel's point (not moved: what its own
    // neighbourhood's rays found): the target's factor, and GUIDED_CANDIDATES of the candidates drawn from its guide table
    // where it has one (the rest as before - the slots of the moved point's cell, or the list by power); every candidate
    // then weighed by the balance heuristic over both: candidates / (the others' count x their density + the table's count
    // x the table's), each density of the entry (a triangle's point is drawn alike by both: its area cancels)
    uint here = grid_cell_made(s.at);
    visible_use(here);
    uint guide = here != NO_CELL ? visible_base(here) + VISIBLE_GUIDE : 0u;
    uint guide_count = g_visible_cell != NO_CELL ? visible_words[visible_base(here) + VISIBLE_COUNT] : 0u;
    uint guided = guide_count > 0u ? min(uint(pass.tune.w), candidates - 1u) : 0u;
    // (the slots' cell's box and weights' sum - an entry's density there its weight over the sum, as the slots' W says)
    vec3 low = vec3(0.0);
    vec3 high = vec3(0.0);
    float cell_total = 0.0;
    if (guided > 0u && cell != NO_CELL) {
        cell_box(cell, low, high);
        cell_total = uintBitsToFloat(visible_words[visible_base(cell) + VISIBLE_TOTAL]);
    }
    // (round DICE) independent samples: the last candidate from the list by power, every density the technique's real one
#ifdef PASS_INDEPENDENT
    bool apart = pass.force.w > 0.0;
#else
    const bool apart = false;
#endif
    Lobe lobe = lobe_of(s); // (round ONEPASS)
    uint by_power = !apart ? 0u : (cell == NO_CELL ? candidates - guided : min(1u, candidates - guided));
    for (uint k = 0u; k < candidates; ++k) {
        float u = path_next(rng);
        vec2 uv = kept_uv(vec2(path_next(rng), path_next(rng)));
        float pick = path_next(rng);
        bool evaluate = false;
        uint e = 0u;
        uint held = 0u; // (round LEANPICK) its piece's slots in the cell, where a slot drew it
        float slot_weight = 1.0; // (x the list's pdf of the entry: the slot's weight over the list's)
        float cell_density = 0.0;  // (round LD5) the entry's density in the cell's slots (1 / their W) ...
        float guide_density = 0.0; // ... and in the guide table
        bool reached = k < guided; // (round ONEPASS: in the cell's seen mask - the table's lights all are: their factor is 1)
        if (count != 0u) {
            if (k < guided) {
                // the table's entry whose running sum passes u
                uint j = 0u;
                for (uint past = guide_count - 1u; j < past;) {
                    uint middle = (j + past) / 2u;
                    if (uintBitsToFloat(visible_words[guide + 4u * middle + 2u]) <= u) {
                        j = middle + 1u;
                    } else {
                        past = middle;
                    }
                }
                uint named = visible_words[guide + 4u * j];
                if (named != 0u && named <= count) {
                    e = named - 1u;
                    if (!apart) { // (round ONEPASS: the real share is asked for below)
                        cell_density = cell != NO_CELL ? (cell_total > 0.0 ? cell_weight(e, low, high) / cell_total : 0.0)
                                                       : light_entries[e].pdf;
                    }
                    guide_density = uintBitsToFloat(visible_words[guide + 4u * j + 1u]);
                    evaluate = true;
                }
            } else if (cell != NO_CELL && k < candidates - by_power) {
                uvec2 slot = cells[cell * pass.grid_cells.w + min(uint(u * float(pass.grid_cells.w)), pass.grid_cells.w - 1u)];
                if (slot.x != 0u) {
                    e = slot_entry(slot.x) - 1u;
                    held = slot_held(slot.x);
                    if (apart) {
                        e = piece_pick(e, path_next(rng));
                    }
                    slot_weight = uintBitsToFloat(slot.y) * light_entries[e].pdf;
                    evaluate = true;
                    cell_density = 1.0 / uintBitsToFloat(slot.y);
                }
            } else {
                e = light_pick(u, count);
                evaluate = true;
                cell_density = light_entries[e].pdf;
            }
            if (guided > 0u && k >= guided && evaluate) {
                reached = visible_marked(visible_base(here) + VISIBLE_SEEN, e);
            }
            if (reached && k >= guided) {
                // (the table's map: open addressing from the light's hash - a light not there meets an empty slot)
                uint map = visible_base(here) + VISIBLE_MAP;
                for (uint j = 0u, at = visible_slot(e) % VISIBLE_MAP_SLOTS; j < VISIBLE_MAP_SLOTS; ++j, at = (at + 1u) % VISIBLE_MAP_SLOTS) {
                    uint named = visible_words[map + 2u * at];
                    if (named == e + 1u) {
                        guide_density = uintBitsToFloat(visible_words[guide + 4u * visible_words[map + 2u * at + 1u] + 1u]);
                    }
                    if (named == 0u || named == e + 1u) {
                        break;
                    }
                }
            }
        }
        // (round BUDGET) a triangle's point one of its presampled ones (PASS_BOUNDS: each drawn uniformly on it, as the
        // point here was - the same pdf), its emission found there once for every pixel
        vec3 emitted = vec3(0.0);
        if (!apart && evaluate && e < count && light_kind(light_entries[e].payload) == LIGHT_TRIANGLE) {
            vec4 presampled = bounds[record_at(e) + 3u + min(uint(uv.x * float(PRESAMPLED)), PRESAMPLED - 1u)];
            if ((pass.counts.w & FLAG_OWN_POINTS) == 0u) {
                uv = unpackUnorm2x16(floatBitsToUint(presampled.x));
            }
            emitted = presampled.yzw;
        }
        LightPoint lp;
        // (round DICE) an independent sample's point is the pixel's own, its emission read there (no point shared)
        bool got = evaluate && (apart ? light_lit_own(e, uv, s, lp) : light_lit_at(e, uv, emitted, s, lp));
        g_candidates += got ? 1u : 0u;
        if (got && lp.pdf > 0.0) {
            float target = lobe_target(lobe, s, lp.dir, lp.light) * (reached ? 1.0 : visible_factor(e));
            // (round LD5 - with a guide table: the balance heuristic's weight, candidates / the sum over both techniques
            // of count x density, in place of the one technique's 1 / density; the list's pdf over lp.pdf is the triangle's
            // area, the point's density on it the same for both)
            float drawn = 0.0;
            if (apart) {
                float share = held != 0u ? slot_real_share(held, e) : (cell != NO_CELL ? cell_real_share(cell, e) : 0.0);
                drawn = float(candidates - guided - by_power) * share + float(guided) * guide_density +
                        float(by_power) * light_entries[e].pdf;
            }
            float w = apart ? good(target / lp.pdf * light_entries[e].pdf * float(candidates) / max(drawn, 1.0e-30))
                      : guided == 0u ? good(target / lp.pdf * slot_weight)
                                   : good(target / lp.pdf * light_entries[e].pdf * float(candidates) /
                                          (float(candidates - guided) * cell_density + float(guided) * guide_density));
            wsum += w;
            if (w > 0.0 && pick * wsum < w) {
                picked = e + 1u;
                picked_uv = uv;
                picked_light = lp.emitted;
                chosen = target;
            }
        }
    }
    kept = uvec4(picked, packUnorm2x16(picked_uv), floatBitsToUint(wsum), floatBitsToUint(chosen));
    rng_after = rng;
    kept_light = picked_light;
    g_pixel = 1u;
}
#endif

#ifdef PASS_TEMPORAL
// The pixel's reservoir after the initial candidates (initial_candidates' pick) and the temporal reuse; `weight` its sample's
// contribution (target x W - what the boiling filter compares).
Reservoir temporal_reservoir(ivec2 local, uint i, Surface s, out float weight)
{
    weight = 0.0;
    float cap = float(pass.params.z);
    if (!s.valid) {
        return no_reservoir(0.0);
    }
    uvec4 kept;
    uint rng;
    vec3 kept_light;
    initial_candidates(local, 0u, s, kept, rng, kept_light);
    uint candidates = pass.params.x;
    Reservoir r = Reservoir(kept.x, unpackUnorm2x16(kept.y), 0.0, float(candidates), kept_light);
    float wsum = uintBitsToFloat(kept.z);
    float chosen = uintBitsToFloat(kept.w);
    r.W = r.entry > 0u && chosen > 0.0 ? good(wsum / (r.M * chosen)) : 0.0;
    float kept_target = chosen;
    // (round BUDGET) No light ray in this pass: RTXDI's temporal resampling with its basic bias correction - the
    // initial candidates unshadowed (their pick's visibility is the shading's one ray, PASS_SPATIAL, which also drops a
    // sample its surface doesn't see from the reservoir it keeps - the history read here), the history's sample weighed
    // by its target here, Z by the targets alone. Every target from the prepared records (light_point_at).
    // 2. the reservoir this point had last frame - (round PT4d) a neighbour's in its 4 x 4 block by the frame's permutation
    bool has_then = false;
    if ((pass.counts.w & FLAG_TEMPORAL) != 0u) {
        // (round U1 LAYERS) the point where it was the frame before - moved by the view's motion where a draw moved it
        // (the skater: its reservoirs reused as it moves - before, every moving pixel started afresh), else itself
        Surface s_then = s;
        s_then.at = pass.surfaces.z != 0u ? primary_then(local, s.at) : s.at;
        vec4 q = pass.prev_to_pixel * vec4(s_then.at, 1.0);
        if (q.w > 0.0) {
            ivec2 before = ivec2(floor(q.xy / q.w)) - pass.rect.xy;
            if ((pass.counts.w & FLAG_PERMUTE) != 0u) {
                before = restir_permuted(before, pass.counts.z);
            }
            if (all(greaterThanEqual(before, ivec2(0))) && all(lessThan(before, pass.rect.zw))) {
                uint j = uint(before.y * pass.rect.z + before.x);
                Surface then = surface_of(before_at[j], before_more[j]);
                has_then = alike(s_then, then);
                if (has_then) {
                    Reservoir h = reservoir_of(res_b[2u * j], res_b[2u * j + 1u]);
                    h.M = min(h.M, cap);
                    LightPoint lp;
                    float t_h = h.entry > 0u && h.W > 0.0 && light_point_at(h.entry - 1u, h.uv, h.light, s, lp)
                                    ? lp.target * visible_factor(h.entry - 1u) // (round LD5: the candidates' target)
                                    : 0.0;
                    // Each sample's MIS weight over the two reservoirs (generalised RIS, Lin et al. 2022): RTXDI's basic
                    // bias correction - its count M over the counts of the reservoirs whose target is over 0 there (1 / Z) -,
                    // but (round LD5) where the visible lights' factor of its light differs between last frame's record of
                    // last frame's surface's cell and this one's (a light hidden then and seen now) the balance heuristic
                    // over the two targets: that reservoir's sample was drawn by the smaller target and 1 / Z would take it
                    // back 1 / HIDDEN_WEIGHT too heavy. Either is a partition of 1 for each light: unbiased.
                    uint then_cell = (pass.counts.w & FLAG_GUIDE) != 0u ? grid_cell_made(then.at) : NO_CELL;
                    float w_r = 0.0;
                    if (r.entry > 0u && chosen > 0.0) {
                        uint e = r.entry - 1u;
                        bool reach = light_point_at(e, r.uv, r.light, then, lp);
                        float before = visible_factor_before(then_cell, e);
                        float share = before == visible_factor(e) ? r.M / (r.M + (reach ? h.M : 0.0))
                                                                  : r.M * chosen / (r.M * chosen + (reach ? h.M * lp.target * before : 0.0));
                        w_r = good(share * chosen * r.W);
                    }
                    float w_h = 0.0;
                    if (t_h > 0.0) {
                        uint e = h.entry - 1u;
                        float before = visible_factor_before(then_cell, e);
                        float share = h.M / (r.M + h.M);
                        if (before != visible_factor(e)) {
                            float then_h = light_point_at(e, h.uv, h.light, then, lp) ? lp.target * before : 0.0;
                            share = h.M * then_h / (r.M * t_h + h.M * then_h);
                        }
                        w_h = good(share * t_h * h.W);
                    }
                    float total = w_r + w_h;
                    Reservoir out_r = no_reservoir(r.M + h.M);
                    if (total > 0.0) {
                        float target = 0.0;
                        if (path_next(rng) * total < w_h) {
                            out_r.entry = h.entry;
                            out_r.uv = h.uv;
                            out_r.light = h.light;
                            target = t_h;
                        } else {
                            out_r.entry = r.entry;
                            out_r.uv = r.uv;
                            out_r.light = r.light;
                            target = chosen;
                        }
                        out_r.W = target > 0.0 ? good(total / target) : 0.0;
                        kept_target = target;
                    }
                    r = out_r;
                }
            }
        }
    }
    g_history = has_then ? 1u : 0u;
    weight = r.entry > 0u && r.W > 0.0 ? good(kept_target * r.W) : 0.0;
    return r;
}
void main()
{
    ivec2 local;
    bool inside = layer_pixel(pass.tiles.xy, local) && all(lessThan(local, pass.rect.zw));
    uint i = uint(local.y * pass.rect.z + local.x);
    float weight = 0.0;
    Reservoir r = no_reservoir(0.0);
    if (inside) {
        // (round PERF6) the pixel's surface as the view's primary pass found it - (round RR4) kept here for this frame's
        // spatial pass and the next frame's history (the primary pass is the view's, not this light's: it writes its rows
        // alone)
        Surface s = primary_found(local);
        put_surface(i, s);
        r = temporal_reservoir(local, i, s, weight);
    }
    if ((pass.counts.w & FLAG_COUNT) != 0u) { // (round PERF6)
        count_one(DI_COUNT_PIXELS, g_pixel); // (round BUDGET: the candidates' counts - their pass is this one)
        count_one(DI_COUNT_OUTSIDE, g_miss_outside);
        count_one(DI_COUNT_UNMADE, g_miss_unmade);
        count_one(DI_COUNT_CANDIDATES, g_candidates);
        count_one(DI_COUNT_HISTORY, g_history);
        count_one(DI_COUNT_THROUGH_CANDIDATES, g_ray_candidates[1]);
        count_one(DI_COUNT_BLOCKED_CANDIDATES, g_ray_candidates[2]);
    }
    // (round PT4d) the boiling filter - every invocation of the group takes part (no early return above)
    if ((pass.counts.w & FLAG_BOILING) != 0u && restir_boiling(weight)) {
        r = no_reservoir(0.0);
    }
    if (inside) {
        res_a[2u * i] = words_of(r);
        res_a[2u * i + 1u] = more_words_of(r);
    }
}
#endif

#if defined(PASS_SPATIAL) || defined(PASS_INDEPENDENT)
// One light sample as the pixel's light: `exact` its light point, `through` what its ray let past, `W` its contribution weight.
void shade_sample(Surface s, LightPoint exact, vec3 through, float W, out vec3 lamps, out vec3 specular, out vec3 full)
{
    lamps = exact.light * through * W;
    full = vec3(0.0);
    // (round BR) the light's specular reflection: the same sample through the material's specular lobe, over
    // its specular albedo E (the shading puts its own E back - ReSTIR GI's convention). The lights' specular
    // is this pass's as their diffuse light is: sampled on the light, not found by a reflected ray (an
    // emitter's small bright face met by chance - ReSTIR GI's sparkle under Ray Reconstruction).
    vec3 v = normalize(pass.eye.xyz - s.at);
    float facing = max(dot(s.n, exact.dir), 1.0e-4);
    vec3 incoming = exact.light / facing * through * W;
    vec3 e = brdf_specular_albedo(s.f0, max(dot(s.n, v), 1.0e-4), s.rough);
    // (round U2) not in a lobe its own ray owns (path_lobe_owns_emission: ReSTIR GI's specular sample meets
    // the lamp there)
    specular = max(s.f0.r, max(s.f0.g, s.f0.b)) <= 0.0 || path_lobe_owns_emission(s.rough)
                   ? vec3(0.0)
                   : brdf_direct(brdf_material(vec3(0.0), s.f0, s.rough), s.n, v, exact.dir, incoming) /
                         max(e, vec3(1.0e-4));
#ifdef CHECK
    // (the check: the diffuse light on the material plus the specular as the shading takes it - E x it)
    BrdfMaterial m = brdf_material(s.albedo * pass.force.z, vec3(pass.force.y), pass.force.x);
    full = brdf_direct(m, s.n, v, exact.dir, incoming) -
           brdf_direct(brdf_material(vec3(0.0), s.f0, s.rough), s.n, v, exact.dir, incoming) + e * specular;
#endif
}
void put_result(ivec2 p, uint i, vec3 lamps, vec3 on_albedo, vec3 specular, vec3 full)
{
#ifdef CHECK
    if ((pass.counts.w & FLAG_ACCUMULATE) != 0u) {
        sums[i] += vec4(full, 1.0);
        sums[uint(pass.rect.z * pass.rect.w) + i] = vec4(full, path_luma(lamps)); // (w: the lamps' light alone)
    }
#else
    // (round FA - the debug views: a term left out writes nothing into the frame)
    bool diffuse_on = (pass.counts.w & FLAG_NO_DIFFUSE) == 0u;
    imageStore(o_lamps, p, vec4(diffuse_on ? lamps : vec3(0.0), 0.0));
    imageStore(o_lamps_on, p, vec4(diffuse_on ? on_albedo : vec3(0.0), 0.0));
    imageStore(o_specular, p, vec4((pass.counts.w & FLAG_NO_SPECULAR) == 0u ? specular : vec3(0.0), 1.0));
#endif
}
#endif
#ifdef PASS_INDEPENDENT
// (round PICKS - kIndependentSamples) The pixel's independent samples: each its own candidates, light and ray, nothing taken
// from another pixel or frame but what the cell has learned of its lights; the pixel's light their mean. (Round ONEPASS)
// The whole of it in one pass: nothing is reused, so no surface or reservoir is kept (two passes made for the reuse did it
// - the pick written, read back and worked out again, the neighbours' arrays held for none).
void main()
{
    ivec2 local;
    if (!layer_pixel(pass.tiles.xy, local) || any(greaterThanEqual(local, pass.rect.zw))) {
        return;
    }
    ivec2 p = pass.rect.xy + local;
    uint i = uint(local.y * pass.rect.z + local.x);
    Surface s = primary_found(local);
    vec3 lamps = vec3(0.0);
    vec3 specular = vec3(0.0);
    vec3 full = vec3(0.0);
    if (s.valid) {
        uint here = grid_cell_made(s.at);
        // (what a ray found goes in the cell's record from one pixel of each 2 x 2, in turn over 4 frames)
        bool records = here != NO_CELL && (pass.counts.w & FLAG_GUIDE) != 0u &&
                       (uint(local.x) & 1u) + 2u * (uint(local.y) & 1u) == pass.counts.z % 4u;
        uint samples = max(uint(abs(pass.force.w)), 1u);
        for (uint k = 0u; k < samples; ++k) {
            uvec4 kept;
            uint unused;
            vec3 kept_light;
            initial_candidates(local, k, s, kept, unused, kept_light);
            float target = uintBitsToFloat(kept.w);
            LightPoint point;
            if (kept.x == 0u || !(target > 0.0) || !light_lit(kept.x - 1u, unpackUnorm2x16(kept.y), s, point)) {
                continue;
            }
            vec3 through = seen(s, point);
            count_ray(point.reach);
            bool got = seen_at_all(through);
            vec3 lamps_k = vec3(0.0);
            if (got) {
                vec3 specular_k;
                vec3 full_k;
                shade_sample(s, point, through, good(uintBitsToFloat(kept.z) / (float(pass.params.x) * target)), lamps_k,
                             specular_k, full_k);
                lamps += lamps_k;
                specular += specular_k;
                full += full_k;
            }
            if (records) {
                float brought = path_luma(lamps_k);
                visible_record(here, kept.x - 1u, got, isnan(brought) || isinf(brought) ? 0.0 : brought);
            }
        }
        lamps /= float(samples);
        specular /= float(samples);
        full /= float(samples);
        if (any(isnan(lamps)) || any(isinf(lamps)) || any(isnan(specular)) || any(isinf(specular)) || any(isnan(full)) ||
            any(isinf(full))) {
            atomicAdd(bad_samples, 1u);
            lamps = vec3(0.0);
            specular = vec3(0.0);
            full = vec3(0.0);
        }
    }
    if ((pass.counts.w & FLAG_COUNT) != 0u) { // (round PERF6)
        count_one(DI_COUNT_PIXELS, g_pixel);
        count_one(DI_COUNT_OUTSIDE, g_miss_outside);
        count_one(DI_COUNT_UNMADE, g_miss_unmade);
        count_one(DI_COUNT_CANDIDATES, g_candidates);
        count_one(DI_COUNT_SPATIAL_RAYS, g_rays);
        count_one(DI_COUNT_LONG_RAYS, g_long_rays);
        count_one(DI_COUNT_SPATIAL_THROUGH, g_ray_candidates[1]);
        count_one(DI_COUNT_SPATIAL_BLOCKED, g_ray_candidates[2]);
    }
    vec3 exposed = min(lamps * pass.eye.w, vec3(65504.0));
    put_result(p, i, exposed, min(exposed * s.albedo, vec3(65504.0)), min(specular * pass.eye.w, vec3(65504.0)), full);
}
#endif
#ifdef PASS_SPATIAL
void main()
{
    ivec2 local;
    if (!layer_pixel(pass.tiles.xy, local) || any(greaterThanEqual(local, pass.rect.zw))) {
        return;
    }
    ivec2 p = pass.rect.xy + local;
    uint i = uint(local.y * pass.rect.z + local.x);
    Surface s = surface_of(now_at[i], now_more[i]);
    float cap = float(pass.params.z);
    if (!s.valid) {
        res_b[2u * i] = uvec4(0u, 0u, 0u, floatBitsToUint(0.0));
        res_b[2u * i + 1u] = uvec4(0u);
        put_result(p, i, vec3(0.0), vec3(0.0), vec3(0.0), vec3(0.0));
        return;
    }
    uint rng = path_sequence_start(uint(local.x), uint(local.y), pass.counts.z ^ 0x9E3779B9u, pass.params.w + 1u);
    // (round LD5) the cell of the pixel's point: its visible lights shape this step's target, and its record takes the light
    // the pixel's ray finds
    uint here = grid_cell_made(s.at);
    visible_use(here);
    // the pixel's reservoir and its neighbours' that are the same surface
    Reservoir taken[MOST_SPATIAL + 1u];
    Surface where[MOST_SPATIAL + 1u];
    uint cell_at[MOST_SPATIAL + 1u]; // (round LD5: each surface's cell - its visible lights)
    uint n = 1u;
    taken[0] = reservoir_of(res_a[2u * i], res_a[2u * i + 1u]);
    where[0] = s;
    cell_at[0] = g_visible_cell;
    if ((pass.counts.w & FLAG_SPATIAL) != 0u) {
        // (round NOISE) RTXDI's disocclusion boost: a pixel without history (its reservoir no more than this frame's
        // candidates - newly revealed, beside a moving skater) takes MOST_SPATIAL neighbours, not one: its first frames
        // otherwise show one pixel's 16 candidates, the bright specks Ray Reconstruction keeps as stars for a moment
        uint neighbours = taken[0].M <= float(pass.params.x) ? MOST_SPATIAL : min(pass.params.y, MOST_SPATIAL);
        for (uint k = 0u; k < neighbours; ++k) {
            float angle = 2.0 * PATH_PI * path_next(rng);
            float radius = pass.tune.x * sqrt(path_next(rng));
            ivec2 q = local + ivec2(round(vec2(cos(angle), sin(angle)) * radius));
            if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, pass.rect.zw)) || q == local) {
                continue;
            }
            uint j = uint(q.y * pass.rect.z + q.x);
            Surface other = surface_of(now_at[j], now_more[j]);
            if (!alike(s, other)) {
                continue;
            }
            taken[n] = reservoir_of(res_a[2u * j], res_a[2u * j + 1u]);
            taken[n].M = min(taken[n].M, cap);
            where[n] = other;
            cell_at[n] = (pass.counts.w & FLAG_GUIDE) != 0u ? grid_cell_made(other.at) : NO_CELL;
            ++n;
        }
    }
    // resampled toward this pixel's target - (round LD5) where every taken surface is in one cell the targets are one
    // function of the light (the same record's factor) and the weights RTXDI's 1 / Z as before; else the balance heuristic
    bool one_cell = true;
    for (uint j = 1u; j < n; ++j) {
        one_cell = one_cell && cell_at[j] == cell_at[0];
    }
    float total = 0.0;
    float m_sum = 0.0;
    uint chosen = 0xFFFFFFFFu;
    float target = 0.0;
    LightPoint chosen_point;
    for (uint k = 0u; k < n; ++k) {
        m_sum += taken[k].M;
        LightPoint lp;
        if (taken[k].entry == 0u || !(taken[k].W > 0.0) || !light_point_at(taken[k].entry - 1u, taken[k].uv, taken[k].light, s, lp)) {
            continue;
        }
        uint e = taken[k].entry - 1u;
        float t = lp.target * visible_factor(e);
        // (round LD5) Across cells: pairwise MIS (Bitterli 2022; generalised RIS's MIS weights, Lin et al. 2022) - the
        // pixel's reservoir the canonical one, each neighbour paired with it by the balance heuristic over the two targets
        // (M x target, each target by its own cell's visible lights, as its reservoir was resampled by; the canonical's
        // count shared out over the pairs). A partition of 1 for every light: unbiased; no ray (the targets unshadowed,
        // as the reservoirs keep their samples); a light point a neighbour for its own sample and one for the canonical
        // sample's (the full balance heuristic took one for every pair: +0.3 ms at BA). 1 / Z takes every surface's
        // target alike: a neighbour's sample of a light hidden in its cell and seen in this one came back
        // 1 / HIDDEN_WEIGHT too heavy - the spikes the guide was to take away. Within one cell (the targets one function
        // of the light) the old weights.
        float w = 0.0;
        if (one_cell) {
            w = good(t * taken[k].W * taken[k].M);
        } else {
            float pairs = float(n - 1u);
            float canonical = taken[0].M * t / pairs;
            float m = 0.0;
            if (k == 0u) {
                for (uint j = 1u; j < n; ++j) {
                    LightPoint there;
                    float other = light_point_at(e, taken[k].uv, taken[k].light, where[j], there)
                                      ? taken[j].M * there.target * visible_factor_in(cell_at[j], e)
                                      : 0.0;
                    m += canonical + other > 0.0 ? canonical / (canonical + other) : 0.0;
                }
            } else {
                LightPoint there;
                float own = light_point_at(e, taken[k].uv, taken[k].light, where[k], there)
                                ? taken[k].M * there.target * visible_factor_in(cell_at[k], e)
                                : 0.0;
                m = own + canonical > 0.0 ? own / (own + canonical) : 0.0;
            }
            w = good(m / pairs * t * taken[k].W);
        }
        total += w;
        if (w > 0.0 && path_next(rng) * total < w) {
            chosen = k;
            target = t;
            chosen_point = lp;
        }
    }
    Reservoir r = no_reservoir(min(m_sum, cap));
    bool tried = false;   // (round LD5) the pixel's ray traced toward its chosen light ...
    bool reached = false; // ... and reached it
    vec3 lamps = vec3(0.0);
    vec3 specular = vec3(0.0);
    vec3 full = vec3(0.0);
    if (chosen != 0xFFFFFFFFu) {
        // (round LD5: the balance heuristic above - was round BUDGET's Z by the targets alone) The one light ray of the
        // pixel: the chosen sample seen from here, shaded with what gets through.
        // (round NOISE) The reservoir keeps its sample whether it is seen or not (RTXDI's discardInvisibleSamples off -
        // its default): its weight is the unshadowed target's, the one the reuse resamples by, and only so is the
        // estimate unbiased. Dropping a sample this surface doesn't see (its W 0) while keeping its M - round BUDGET's
        // visibility reuse - told the next frames that the reservoir's M candidates had brought nothing: the pixel's light
        // fell to this frame's candidates over the whole history (16 of up to 320) and climbed back over the history's
        // length. Wherever the candidates often meet an occluded light (emitters beyond a wall, lamps round a corner) the
        // light sat 25 - 40 % low and whole lights came and went over seconds (Barcelona's fountain: ReSTIR DI 0.59 of the
        // reference's local direct light, kept 0.77 - its opaque surfaces 0.66 - 0.86 -> 0.93 - 0.98). Reset to M 0
        // instead it was ~1.5 x too bright (the history then holds only seen samples).
        LightPoint exact;
        bool shown = light_point(taken[chosen].entry - 1u, taken[chosen].uv, s, exact); // (its own light: the texel's)
        if (shown && (pass.counts.w & FLAG_KEPT_EMISSION) != 0u) {
            exact.light = chosen_point.light;
            exact.emitted = chosen_point.emitted;
        }
        vec3 through = shown ? seen(s, chosen_point) : vec3(0.0);
        tried = shown;
        reached = seen_at_all(through);
        count_ray(chosen_point.reach);
        if (shown) {
            r.entry = taken[chosen].entry;
            r.uv = taken[chosen].uv;
            r.light = exact.emitted; // (its emission now: a lamp switched off is dropped by its target)
            // (one cell: RTXDI's 1 / Z - the samples of every reservoir whose surface has the chosen light's target over
            // 0 there; else the balance heuristic's weights are whole)
            float z = 1.0;
            if (one_cell) {
                z = 0.0;
                for (uint k = 0u; k < n; ++k) {
                    LightPoint toward;
                    if (k == chosen || k == 0u ||
                        light_point_at(taken[chosen].entry - 1u, taken[chosen].uv, taken[chosen].light, where[k], toward)) {
                        z += taken[k].M;
                    }
                }
            }
            r.W = z > 0.0 && target > 0.0 ? good(total / (z * target)) : 0.0;
        }
        if (seen_at_all(through)) {
            if (r.W > 0.0) {
                shade_sample(s, exact, through, r.W, lamps, specular, full);
            }
        }
    }
    // (round LD5) what the ray found of the chosen light, and what it brought (the pixel's light from it), in the cell's record
    // (one pixel of each 2 x 2, in turn over 4 frames: a cell holds hundreds - the record's writes a quarter)
    uint turn = (uint(local.x) & 1u) + 2u * (uint(local.y) & 1u);
    if (tried && here != NO_CELL && (pass.counts.w & FLAG_GUIDE) != 0u && turn == pass.counts.z % 4u) {
        float brought = path_luma(lamps);
        visible_record(here, r.entry - 1u, reached, isnan(brought) || isinf(brought) ? 0.0 : brought);
    }
    if (any(isnan(lamps)) || any(isinf(lamps)) || any(isnan(specular)) || any(isinf(specular)) || any(isnan(full)) ||
        any(isinf(full))) {
        atomicAdd(bad_samples, 1u);
        lamps = vec3(0.0);
        specular = vec3(0.0);
        full = vec3(0.0);
        r.W = 0.0;
    }
    // (round FLICK1 - rt_dev.h di_hidden, a diagnosis: both forms are biased, as round NOISE found) what becomes of a kept
    // sample the ray found hidden: 1 emptied with its M kept, 2 emptied and its M with it
    if (tried && !reached && (pass.counts.w & FLAG_HIDDEN_EMPTIED) != 0u) {
        r = no_reservoir(r.M);
    }
    if (tried && !reached && (pass.counts.w & FLAG_HIDDEN_RESET) != 0u) {
        r = no_reservoir(0.0);
    }
    res_b[2u * i] = words_of(r);
    // (round FLICK1 - di_probe reads it; nothing else does) the spare word: 2 the ray reached the kept sample, 1 it didn't
    uvec4 more = more_words_of(r);
    more.w = tried ? (reached ? 2u : 1u) : 0u;
    res_b[2u * i + 1u] = more;
    if ((pass.counts.w & FLAG_COUNT) != 0u) { // (round PERF6)
        count_one(DI_COUNT_SPATIAL_RAYS, g_rays);
        count_one(DI_COUNT_LONG_RAYS, g_long_rays);
        count_one(DI_COUNT_NEIGHBOURS, n - 1u);
        count_one(DI_COUNT_SPATIAL_THROUGH, g_ray_candidates[1]);
        count_one(DI_COUNT_SPATIAL_BLOCKED, g_ray_candidates[2]);
    }
    vec3 exposed = min(lamps * pass.eye.w, vec3(65504.0));
    put_result(p, i, exposed, min(exposed * s.albedo, vec3(65504.0)), min(specular * pass.eye.w, vec3(65504.0)), full);
}
#endif
)";

// (round PT4c) The light grid (ReGIR - Boksansky et al. 2021, "Rendering many lights with grid-based reservoirs", Ray
// Tracing Gems II ch. 23): the initial candidates of a pixel come from its cell's slots instead of the whole list by
// power. Without it a level's far lamps took nearly every candidate (Boston at night: 58 lamps and 242 emitting
// triangles over the whole level, a courtyard's few found by 1 candidate in tens - the reservoirs then held a nearby
// light for frames and lost it again: the slow boiling Ray Reconstruction keeps as picture).
//   PASS_BOUNDS: each entry's bounds (one invocation an entry): bounds[2e] = its centre and radius, bounds[2e + 1] its
//     kind's numbers - a triangle (1): (round NOISE2) its power / 2 pi^2 (the light at a distance d face-on: x / d^2, in
//     light_point's unit) and power / 2 pi A (its mean radiance); a lamp (2 a point or panel, 3 a line): its colour's
//     luminance, its core, its reach (the lamp model - lamp_geometry with every cosine 1).
//   PASS_CELLS: each cell's slots (one workgroup a cell): (round NOISE2) every entry's weight for the cell's box widened
//     by half a cell (a pixel's point is moved by up to half a cell before its cell is found - cell_weight) summed into
//     the cell's CDF, the slots drawn from it by systematic resampling, each kept with its unbiased contribution weight
//     W = the weights' sum / its weight (round PT4c to NOISE: RIS over 8 picks by power a slot toward the most the entry
//     could bring to the box, W = sum w / (candidates x bound) - each slot drawn on its own). The weight is above 0
//     wherever a pixel of the cell can get light from the entry (the lamp's reach, any triangle with power), so a pixel's
//     candidates from the slots (weight = its target x W) cover every light it can see: unbiased (RIS with candidates of
//     their own contribution weights - generalised RIS, Lin et al. 2022).
constexpr const char* kGridBody = R"(
#ifdef PASS_BOUNDS
layout(local_size_x = 64) in;
void main()
{
    uint e = gl_GlobalInvocationID.x;
    if (e >= pass.counts.x) {
        return;
    }
    LightEntry entry = light_entries[e];
    uint kind = light_kind(entry.payload);
    uint index = light_index(entry.payload);
    vec4 place = vec4(0.0);
    vec4 numbers = vec4(0.0);
    vec4 record[3] = vec4[3](vec4(0.0), vec4(0.0), vec4(0.0));
    if (kind == LIGHT_TRIANGLE) {
        uvec4 listed = emitter_entries[index];
        HitVertices tri;
        if (hit_vertices(listed.x, listed.y, tri)) {
            mat4x3 to_world = instance_transform(listed.x);
            vec3 a = to_world * vec4(tri.position[0], 1.0);
            vec3 b = to_world * vec4(tri.position[1], 1.0);
            vec3 c = to_world * vec4(tri.position[2], 1.0);
            vec3 centre = (a + b + c) / 3.0;
            float area = 0.5 * length(cross(b - a, c - a));
            float flux = uintBitsToFloat(listed.z);
            if (area > 0.0 && flux > 0.0) {
                place = vec4(centre, sqrt(max(dot(a - centre, a - centre), max(dot(b - centre, b - centre), dot(c - centre, c - centre)))));
                // (round NOISE2) in the light's own unit - a white diffuser's radiance, light_point's `light` (the
                // triangle's L A cos cos / pi d^2; a lamp's colour x lamp_geometry): the listed power is 2 pi A L, so at
                // most L A / (pi d^2) = power / (2 pi^2 d^2) face-on, and L (= power / (2 pi A)) next to it. Before, both
                // were pi x that while a lamp's numbers were in its own unit: the cells weighed the lamps at a third of
                // the triangles (cell_weight)
                // (round EMIT: the listed power is sides x pi A L - emitter_faces, round LD3: its light's)
                float faces = emitter_faces(listed.x, listed.y);
                float sides = emitter_face_count(faces);
                numbers = vec4(flux / (sides * PATH_PI * PATH_PI), flux / (sides * PATH_PI * area), 0.0, 1.0);
                // (round BUDGET) the record light_point_at reads: the corners in the world - and the frame's presampled
                // points on it, each drawn uniformly (as a candidate's point was) and its emission found there (hit_surface's
                // `emitted`, light_point's): every pixel's candidates on the triangle take one of them
                record[0] = vec4(a, faces);
                record[1] = vec4(b, 0.0);
                record[2] = vec4(c, 0.0);
                // (seeded by the triangle itself, not its place in the list: the scan lists them in any order)
                uint rng = path_sequence_start(listed.x, listed.y, pass.counts.z, pass.params.w ^ 0x51ED270Bu);
                uint material_id = instance_material(listed.x);
                // (round NOISE) stratified: point k in its own cell of a PRESAMPLED_SIDE x PRESAMPLED_SIDE grid over the unit
                // square (path_triangle_point keeps areas: equal parts of the triangle), at random within it. A candidate
                // takes a point at random, so each is still uniform on the triangle, but the frame's set covers the
                // triangle evenly: its share of a lamp drawn in a few texels no longer swings with the draw (16 points
                // drawn independently caught 0 - 4 of a lamp covering a tenth of its triangle - every pixel's light from
                // it rose and fell together for as long as the reservoirs kept the samples)
                vec3 least = vec3(1.0e30); // (round LEANPICK: whether it glows evenly - light_point_own)
                vec3 most = vec3(0.0);
                for (uint k = 0u; k < PRESAMPLED; ++k) {
                    vec2 cell = vec2(float(k % PRESAMPLED_SIDE), float(k / PRESAMPLED_SIDE));
                    vec2 uv = round(clamp((cell + vec2(path_next(rng), path_next(rng))) / float(PRESAMPLED_SIDE), 0.0, 1.0) *
                                    65535.0) / 65535.0;
                    vec3 bc = path_triangle_point(uv.x, uv.y);
                    vec3 emitted;
                    if (!hit_emission_of(listed.x, listed.y, material_id, bc.yz, tri, emitted)) {
                        emitted = vec3(0.0);
                    }
                    bounds[record_at(e) + 3u + k] = vec4(uintBitsToFloat(packUnorm2x16(uv)), max(emitted, vec3(0.0)));
                    least = min(least, max(emitted, vec3(0.0)));
                    most = max(most, emitted);
                }
                record[1].w = path_luma(most) > 0.0 && all(lessThanEqual(most - least, most / 64.0)) ? 1.0 : 0.0;
            }
        }
    } else if (kind == LIGHT_LAMP) {
        LightRecord light = lamps[index];
        uint shape = uint(light.more.z + 0.5);
        bool line = shape == 2u && light.shape.w > 0.0;
        place = vec4(light.at.xyz, line ? light.shape.w : 0.0);
        numbers = vec4(path_luma(max(light.colour.rgb, vec3(0.0))), light.more.y, light.colour.w, line ? 3.0 : 2.0);
    }
    bounds[2u * e] = place;
    bounds[2u * e + 1u] = numbers;
    bounds[record_at(e)] = record[0];
    bounds[record_at(e) + 1u] = record[1];
    bounds[record_at(e) + 2u] = record[2];
}
#endif

#ifdef PASS_CELLS
layout(local_size_x = CELL_GROUP) in;
layout(std430, set = 0, binding = 18) buffer Counters { uint bad_samples; uint counter_spare[3]; uint di_counts[DI_COUNTS]; };
const uint FLAG_COUNT = 128u;
// (round NOISE2) One workgroup a cell. The cell's slots are drawn from the cell's own distribution - every entry's weight
// over their sum (cell_weight; the cell's exact CDF, as a many-lights light grid samples each cell's lights - UE5's
// MegaLights) - by systematic resampling: one random offset for the cell, slot k the entry under (k + offset) / slots of
// the CDF. A pixel takes a slot at random, so each candidate is still a pick by weight / sum (unbiased), but a light owns
// floor or ceil of its share of the slots, not a random number of them. Before, every slot was RIS over 8 picks of the
// whole list by power, drawn anew each frame: a light's slots in a cell swung from frame to frame by their binomial
// spread (a lamp with 4 of 512: +-50 %), every pixel of the cell (128 units, and the neighbours its jitter reaches) took
// its candidates from the same slots, and the temporal reuse held each frame's swing for ~20 frames: the lamps' slow
// breathing in every level (Training's lamps view: cells wandering 7 - 8 % (median) / 13 - 15 % (most) over 2.5 s in Ray
// Reconstruction's input).
// The CDF is made CELL_CACHE entries at a time in shared memory: each subgroup the prefix sums of its own block of them
// (subgroup scans, no barrier between), the blocks' offsets after - three barriers a round, not one a chunk (the pass is
// latency-bound: thousands of short-lived groups). A list longer than CELL_CACHE takes its total first, then a round each
// CELL_CACHE entries.
shared float g_prefix[CELL_CACHE];
shared float g_block[CELL_BLOCKS + 1u];
shared uint g_wanted;
shared uint g_names[CELL_GROUP * SLOTS_EACH]; // (round LEANPICK) the cell's slots' entries + 1, in the list's order
shared uvec2 g_visible[VISIBLE_SLOTS + VISIBLE_INBOX]; // (round LD5) the table's and the inbox's lights: key + 1, what it brought
shared uint g_masks[2u * VISIBLE_WORDS + 2u]; // (the seen and hidden masks over the ring, then its counts' sums)
shared float g_weights[VISIBLE_SLOTS];         // (the table lights' cell weights)
shared uint g_map[VISIBLE_MAP_SLOTS + 1u];       // (the table's map: light + 1 a slot - one longer: its own array type)
shared uint g_map_place[VISIBLE_MAP_SLOTS + 1u]; // (... and its place in the table)
// The cell's slots before the first of entry `name` - 1 or a later one (cell_slots_before, over this cell's own).
uint names_before(uint name)
{
    uint low = 0u;
    uint high = CELL_GROUP * SLOTS_EACH;
    while (low < high) {
        uint middle = (low + high) / 2u;
        if (g_names[middle] < name) {
            low = middle + 1u;
        } else {
            high = middle;
        }
    }
    return low;
}
void main()
{
    uint slots = pass.grid_cells.w;
    uint cells_total = pass.grid_cells.x * pass.grid_cells.y * pass.grid_cells.z;
    uint cell = gl_WorkGroupID.x;
    uint t = gl_LocalInvocationID.x;
    if (cell >= cells_total || slots == 0u) {
        return;
    }
    // (round PERF3) the header; then only a cell read within GRID_KEEP_FRAMES (its state word's y - light_grid_slot) is
    // made (pass.list.z: every cell - the check's); x the frame it was made in, 0 for one not made
    if (cell == 0u && t == 0u) {
        light_pool[0] = uvec4(floatBitsToUint(pass.grid));
        light_pool[1] = uvec4(pass.grid_cells.xyz, LIGHT_GRID_PICKS);
        light_pool[2] = uvec4(pass.counts.z, pass.grid_shift.xyz);
        light_pool[3] = uvec4(0u);
    }
    if (t == 0u) {
        uint wanted = light_pool[GRID_STATE_WORD + cell].y;
        g_wanted = pass.list.z != 0u || (wanted != 0u && pass.counts.z - wanted <= GRID_KEEP_FRAMES) ? 1u : 0u;
        light_pool[GRID_STATE_WORD + cell].x = g_wanted != 0u ? pass.counts.z : 0u;
        if (g_wanted != 0u && (pass.counts.w & FLAG_COUNT) != 0u) {
            atomicAdd(di_counts[DI_COUNT_CELLS], 1u); // (round PERF6)
        }
    }
    barrier();
    if (g_wanted == 0u) {
        return;
    }
    // (the cell's place: its index on each axis less the shift, modulo the cells across)
    vec3 low;
    vec3 high;
    cell_box(cell, low, high);
    uint count = pass.counts.x;
    uint rounds = (count + CELL_CACHE - 1u) / CELL_CACHE;
    uint blocks = min(gl_NumSubgroups, CELL_BLOCKS);
    // (a long list: its total first - summed in another order than the rounds' prefix sums, so a point the rounding puts
    // past their end leaves its slot empty: a weight 0, a bias of the order of the float's precision)
    float total = 0.0;
    if (rounds > 1u) {
        float own = 0.0;
        for (uint e = t; e < count; e += CELL_GROUP) {
            own += cell_weight(e, low, high);
        }
        float part = subgroupAdd(own);
        if (subgroupElect() && gl_SubgroupID < CELL_BLOCKS) {
            g_block[gl_SubgroupID] = part;
        }
        barrier();
        for (uint b = 0u; b < blocks; ++b) {
            total += g_block[b];
        }
        barrier();
    }
    uint rng = path_sequence_start(cell % 4096u, cell / 4096u, pass.counts.z, pass.params.w + 7u);
    float offset = path_next(rng);
    // (the readers' picks: every stride-th slot from a random first one - pick j's point on the CDF then uniform over
    // [j, j + 1) / LIGHT_GRID_PICKS, the picks a systematic draw of the whole CDF; slots 0, stride, 2 stride... alone would
    // be the CDF's first 1 / slots of each of those parts)
    uint stride = slots / LIGHT_GRID_PICKS;
    uint first_pick = min(uint(path_next(rng) * float(stride)), stride - 1u);
    uvec2 found[SLOTS_EACH];
    for (uint s = 0u; s < SLOTS_EACH; ++s) {
        found[s] = uvec2(0u, floatBitsToUint(0.0));
    }
    float before = 0.0;
    for (uint r = 0u; r < rounds; ++r) {
        uint first = r * CELL_CACHE;
        uint here = min(count - first, CELL_CACHE);
        // the round's entries in `blocks` blocks of `size` (a multiple of the subgroup's width), each subgroup scanning its
        // own: g_prefix[i] the inclusive prefix sum within the block, g_block[b] the block's sum
        uint size = ((here + blocks - 1u) / blocks + gl_SubgroupSize - 1u) / gl_SubgroupSize * gl_SubgroupSize;
        if (gl_SubgroupID < blocks) {
            float run = 0.0;
            uint start = gl_SubgroupID * size;
            for (uint i = start + gl_SubgroupInvocationID; i < start + size; i += gl_SubgroupSize) {
                float w = i < here ? cell_weight(first + i, low, high) : 0.0;
                float inclusive = run + subgroupInclusiveAdd(w);
                if (i < CELL_CACHE) {
                    g_prefix[i] = inclusive;
                }
                run += subgroupAdd(w); // (the last lane's inclusive sum but for the rounding)
            }
            if (subgroupElect()) {
                g_block[gl_SubgroupID] = run;
            }
        }
        barrier();
        // the blocks' offsets (one order of summing for the offsets and the round's total)
        if (t == 0u) {
            float sum = 0.0;
            for (uint b = 0u; b < blocks; ++b) {
                float part = g_block[b];
                g_block[b] = sum;
                sum += part;
            }
            g_block[CELL_BLOCKS] = sum;
        }
        barrier();
        float round_sum = g_block[CELL_BLOCKS];
        if (rounds == 1u) {
            total = round_sum;
        }
        // each invocation's slots in this round: the block whose part holds the point, then the entry in it
        for (uint s = 0u; s < SLOTS_EACH && total > 0.0; ++s) {
            uint k = t + s * CELL_GROUP;
            float at = (float(k) + offset) / float(slots) * total - before;
            if (found[s].x != 0u || at < 0.0 || !(at < round_sum)) {
                continue;
            }
            uint b = 0u;
            while (b + 1u < blocks && g_block[b + 1u] <= at) {
                ++b;
            }
            float inside = at - g_block[b];
            uint lo = b * size;
            uint hi = min((b + 1u) * size, here);
            if (lo >= hi) {
                continue;
            }
            hi -= 1u;
            while (lo < hi) {
                uint mid = (lo + hi) / 2u;
                if (g_prefix[mid] > inside) {
                    hi = mid;
                } else {
                    lo = mid + 1u;
                }
            }
            float w = cell_weight(first + lo, low, high);
            if (w > 0.0) {
                found[s] = uvec2(first + lo + 1u, floatBitsToUint(total / w));
            }
        }
        before += round_sum;
        barrier();
    }
    for (uint s = 0u; s < SLOTS_EACH; ++s) {
        g_names[t + s * CELL_GROUP] = found[s].x;
    }
    barrier();
    for (uint s = 0u; s < SLOTS_EACH; ++s) {
        uint k = t + s * CELL_GROUP;
        uint held = 0u;
        if (found[s].x != 0u) {
            vec4 piece = pieces[found[s].x - 1u];
            held = piece.w > 0.0 ? names_before(floatBitsToUint(piece.y) + 1u) - names_before(floatBitsToUint(piece.x) + 1u) : 0u;
        }
        cells[cell * slots + k] = uvec2(found[s].x | (held << SLOT_HELD_SHIFT), found[s].y);
        // (round DO) every stride-th slot with a point, for the list's readers at any surface (vulkan_light_list.h
        // light_grid_reader_glsl) - from first_pick on: a systematic draw of the same CDF; the pick's pdf the slot's - its
        // list pdf over (W x the entry's), so light / pdf is the slot's contribution weight's estimate (a triangle's per
        // unit of its area)
        if (k % stride == first_pick) {
            uint point_rng = path_sequence_start(k, cell, pass.counts.z, pass.params.w + 11u);
            vec2 uv = vec2(path_next(point_rng), path_next(point_rng));
            LightPick p = no_light_pick();
            if (found[s].x > 0u) {
                uint picked = found[s].x - 1u;
                float W = uintBitsToFloat(found[s].y);
                p = light_pick_at(picked, count, uv);
                float scale = W * light_entries[picked].pdf;
                p.pdf = scale > 0.0 && p.pdf > 0.0 ? p.pdf / scale : 0.0;
            }
            light_pool_write(2u + cell * LIGHT_GRID_PICKS + k / stride, p);
        }
    }
    // (round LD5 - kVisibleKeep) The cell's guide table for this frame's candidates: last frame's table (what each light
    // brought halved - a light no ray finds again fades out in a few frames) and the inbox's finds (last frame's: the
    // light a pixel's ray reached and what it brought), a light in both at the more of the two; the VISIBLE_SLOTS that
    // brought the most kept (each candidate's rank among them, one invocation a candidate), each with a cell weight over
    // 0 (a light the cell's slots could draw: the table's lights are the others' too), the inbox emptied. Then (one
    // invocation) the masks, this frame's ring slot emptied for the shading's records, and the table's densities: each
    // light at its share of the cell's weights over the table's lights.
    uint vb = visible_base(cell);
    uint kept_count = visible_words[vb + VISIBLE_COUNT];
    if (t < VISIBLE_SLOTS + VISIBLE_INBOX) {
        uint named = 0u;
        float brought = 0.0;
        if (t < VISIBLE_SLOTS) {
            uint at = vb + VISIBLE_GUIDE + 4u * t;
            named = t < kept_count ? visible_words[at] : 0u;
            brought = 0.5 * uintBitsToFloat(visible_words[at + 3u]);
        } else {
            uint at = vb + VISIBLE_INBOX_AT + 2u * (t - VISIBLE_SLOTS);
            named = visible_words[at];
            brought = uintBitsToFloat(visible_words[at + 1u]);
            visible_words[at] = 0u;
            visible_words[at + 1u] = 0u;
        }
        bool usable = named != 0u && named <= count && brought > 0.0 && !isinf(brought) && total > 0.0 &&
                      cell_weight(named - 1u, low, high) > 0.0;
        g_visible[t] = uvec2(usable ? named : 0u, floatBitsToUint(usable ? brought : 0.0));
    }
    barrier();
    // (a light in last frame's table found again: its inbox slot's find taken into its table entry)
    if (t < VISIBLE_SLOTS && g_visible[t].x != 0u) {
        uint inbox = VISIBLE_SLOTS + visible_slot(g_visible[t].x - 1u);
        if (g_visible[inbox].x == g_visible[t].x) {
            g_visible[t].y = floatBitsToUint(max(uintBitsToFloat(g_visible[t].y), uintBitsToFloat(g_visible[inbox].y)));
        }
    }
    barrier();
    if (t >= VISIBLE_SLOTS && t < VISIBLE_SLOTS + VISIBLE_INBOX && g_visible[t].x != 0u) {
        for (uint j = 0u; j < VISIBLE_SLOTS; ++j) {
            if (g_visible[j].x == g_visible[t].x) {
                g_visible[t].x = 0u;
                break;
            }
        }
    }
    barrier();
    uint rank = VISIBLE_SLOTS;
    uvec2 mine = uvec2(0u);
    if (t < VISIBLE_SLOTS + VISIBLE_INBOX && g_visible[t].x != 0u) {
        mine = g_visible[t];
        float b_t = uintBitsToFloat(mine.y);
        rank = 0u;
        for (uint u = 0u; u < VISIBLE_SLOTS + VISIBLE_INBOX && rank < VISIBLE_SLOTS; ++u) {
            float b_u = uintBitsToFloat(g_visible[u].y);
            rank += g_visible[u].x != 0u && (b_u > b_t || (b_u == b_t && u < t)) ? 1u : 0u;
        }
    }
    barrier();
    if (t < VISIBLE_SLOTS) {
        g_visible[t] = uvec2(0u);
    }
    barrier();
    if (rank < VISIBLE_SLOTS) {
        g_visible[rank] = mine;
    }
    if (t < VISIBLE_MAP_SLOTS) {
        g_map[t] = 0u;
    }
    barrier();
    // (the table's lights by a hash for the candidates' lookups - open addressing; its slot the light's place in the table)
    if (t < VISIBLE_SLOTS && g_visible[t].x != 0u) {
        uint at = visible_slot(g_visible[t].x - 1u) % VISIBLE_MAP_SLOTS;
        while (atomicCompSwap(g_map[at], 0u, g_visible[t].x) != 0u) {
            at = (at + 1u) % VISIBLE_MAP_SLOTS;
        }
        g_map_place[at] = t;
    }
    barrier();
    if (t < VISIBLE_MAP_SLOTS) {
        visible_words[vb + VISIBLE_MAP + 2u * t] = g_map[t];
        visible_words[vb + VISIBLE_MAP + 2u * t + 1u] = g_map_place[t];
    }
    // (one invocation a mask word, a table light, a ring count: the masks over the ring's last frames, this frame's ring
    // slot emptied for the shading's records)
    uint frame = pass.counts.z;
    if (t < 2u * VISIBLE_WORDS + 2u) {
        uint mask = 0u;
        float tally = 0.0;
        for (uint r = 0u; r < VISIBLE_KEEP; ++r) {
            uint age = frame - visible_words[vb + VISIBLE_RING_FRAMES + r];
            if (age >= 1u && age < VISIBLE_KEEP) {
                uint word = visible_words[vb + VISIBLE_RING + VISIBLE_FRAME * r + t];
                mask |= word;
                tally += float(word);
            }
        }
        g_masks[t] = t < 2u * VISIBLE_WORDS ? mask : floatBitsToUint(tally);
        visible_words[vb + VISIBLE_RING + VISIBLE_FRAME * (frame % VISIBLE_KEEP) + t] = 0u;
    }
    // (the table's lights: each its cell weight, its bit in the seen mask)
    float weight = 0.0;
    if (t < VISIBLE_SLOTS && g_visible[t].x != 0u) {
        weight = cell_weight(g_visible[t].x - 1u, low, high);
        g_weights[t] = weight;
    } else if (t < VISIBLE_SLOTS) {
        g_weights[t] = 0.0;
    }
    barrier();
    if (t < VISIBLE_SLOTS && g_visible[t].x != 0u) {
        uint bit = visible_bit(g_visible[t].x - 1u);
        atomicOr(g_masks[bit >> 5u], 1u << (bit & 31u));
    }
    barrier();
    if (t < VISIBLE_WORDS) {
        visible_words[vb + VISIBLE_HIDDEN_BEFORE + t] = visible_words[vb + VISIBLE_HIDDEN + t];
        visible_words[vb + VISIBLE_SEEN + t] = g_masks[t];
        visible_words[vb + VISIBLE_HIDDEN + t] = g_masks[VISIBLE_WORDS + t] & ~g_masks[t];
    }
    if (t == 0u) {
        uint b = vb;
        visible_words[b + VISIBLE_RING_FRAMES + frame % VISIBLE_KEEP] = frame;
        float reached = uintBitsToFloat(g_masks[2u * VISIBLE_WORDS]);
        float blocked = uintBitsToFloat(g_masks[2u * VISIBLE_WORDS + 1u]);
        float sum = 0.0;
        for (uint j = 0u; j < VISIBLE_SLOTS; ++j) {
            sum += g_weights[j];
        }
        // (the brightest first, ranked: the table's entries in order, none between; each kept with what it brought)
        uint n = 0u;
        float run = 0.0;
        for (uint j = 0u; j < VISIBLE_SLOTS && sum > 0.0; ++j) {
            uint named = g_visible[j].x;
            if (named == 0u) {
                continue;
            }
            float share = g_weights[j] / sum;
            run += share;
            uint at = b + VISIBLE_GUIDE + 4u * n;
            visible_words[at] = named;
            visible_words[at + 1u] = floatBitsToUint(share);
            visible_words[at + 2u] = floatBitsToUint(run);
            visible_words[at + 3u] = g_visible[j].y;
            ++n;
        }
        visible_words[b + VISIBLE_COUNT] = n;
        visible_words[b + VISIBLE_TOTAL] = floatBitsToUint(total);
        visible_words[b + VISIBLE_SHARE_BEFORE] = visible_words[b + VISIBLE_SHARE];
        visible_words[b + VISIBLE_SHARE] = floatBitsToUint(reached + blocked > 0.0 ? reached / (reached + blocked) : 1.0);
    }
}
#endif
)";

// (round PF) The presampled pool's pass (one invocation a slot): a pick of the local group by power and a uniform point
// on a triangle - local_light_at's - kept for the passes that resample many candidates (vulkan_light_list.h
// light_pool_read).
constexpr const char* kSplatBody = R"(
// (round SUBPIX - emitters smaller than a pixel: engine/gfx/rt_emission_map.h emission_splat_share) PASS_SPLAT: one
// invocation a listed emitting triangle. Its share of the directly seen emission (by its drawn area in the view's pixels,
// its corners projected with the view's jittered projection - the raster's own) is splatted: its flux toward the camera -
// its mean radiance (the emission map at the level of its lattice cells, ten points - the light list's scan's) x its
// drawn area, in pixels - spread over the pixel footprint round its projected centre with a Gaussian of half a pixel
// (each pixel's share of it, normalised over the 3 x 3 pixels it covers: the whole flux lands), where a ray from the eye
// reaches its centre (the camera's solid surfaces and cut-outs block it; see-through ones are the transparency layer's
// own, drawn over it after). The draws keep the rest (ff_shaders.cpp emission_kept). The stars' technique (round NIGHTSKY):
// a point Ray Reconstruction keeps - every frame at its true place, its energy conserved.
// PASS_SPLAT_ADD: the splat added into Ray Reconstruction's transparency layer (alpha kept: it covers nothing).
#ifdef PASS_SPLAT
layout(local_size_x = 64) in;
layout(std430, set = 0, binding = 24) buffer Splat { uint splat[]; };
const uint SPLAT_SURFACES = 7u;     // (an instance the camera's rays see as a surface: the world, objects, cut-outs ...)
const uint SPLAT_NOT_DRAWN = 200u;  // (... not a seen-through, light-adding or drawn-apart one - kMaskNoShadow,
                                    // kMaskAddsLight, kMaskDrawnApart: their draws keep their emission)
void splat_add(ivec2 p, vec3 v)
{
    if (p.x < 0 || p.y < 0 || p.x >= pass.rect.z || p.y >= pass.rect.w) {
        return;
    }
    uint at = (uint(p.y) * uint(pass.rect.z) + uint(p.x)) * 4u;
    for (uint c = 0u; c < 3u; ++c) {
        float add = v[c];
        if (!(add > 0.0)) {
            continue;
        }
        uint old = splat[at + c];
        for (uint tries = 0u; tries < 64u; ++tries) {
            uint was = atomicCompSwap(splat[at + c], old, floatBitsToUint(uintBitsToFloat(old) + add));
            if (was == old) {
                break;
            }
            old = was;
        }
    }
}
void main()
{
    uint e = gl_GlobalInvocationID.x;
    if (e >= min(emitter_count, LIST_CAPACITY)) {
        return;
    }
    uvec4 entry = emitter_entries[e];
    uint instance = entry.x;
    uint primitive = entry.y;
    if (instance >= LIST_INSTANCES) {
        return;
    }
    ListInstanceWords iw = ListInstanceWords(LIST_INSTANCE_ADDRESS);
    uint mask = floatBitsToUint(iw.words[instance * 16u + 12u]) >> 24;
    if ((mask & SPLAT_SURFACES) == 0u || (mask & SPLAT_NOT_DRAWN) != 0u) {
        return;
    }
    HitVertices v;
    if (!hit_vertices(instance, primitive, v)) {
        return;
    }
    uint id = instance_material(instance);
    mat4x3 to_world = instance_transform(instance);
    vec3 a = to_world * vec4(v.position[0], 1.0);
    vec3 b = to_world * vec4(v.position[1], 1.0);
    vec3 c = to_world * vec4(v.position[2], 1.0);
    mat4 to_pixel = inverse(pass.to_world);
    vec4 qa = to_pixel * vec4(a, 1.0);
    vec4 qb = to_pixel * vec4(b, 1.0);
    vec4 qc = to_pixel * vec4(c, 1.0);
    if (!(qa.w > 0.0) || !(qb.w > 0.0) || !(qc.w > 0.0)) {
        return; // (a corner behind the eye: no small triangle)
    }
    vec2 pa = qa.xy / qa.w;
    vec2 pb = qb.xy / qb.w;
    vec2 pc = qc.xy / qc.w;
    vec2 e1 = pb - pa;
    vec2 e2 = pc - pa;
    float drawn = 0.5 * abs(e1.x * e2.y - e1.y * e2.x);
    float share = emission_splat_share(drawn);
    if (!(share > 0.0)) {
        return;
    }
    vec3 centre = (a + b + c) * (1.0 / 3.0);
    vec4 qm = to_pixel * vec4(centre, 1.0);
    vec2 at = qm.xy / qm.w - vec2(pass.rect.xy);
    float depth = qm.z / qm.w;
    if (!(depth >= 0.0 && depth <= 1.0) || at.x < -1.0 || at.y < -1.0 || at.x > float(pass.rect.z) + 1.0 ||
        at.y > float(pass.rect.w) + 1.0) {
        return;
    }
    vec3 to_eye = pass.eye.xyz - centre;
    float distance = length(to_eye);
    if (!(distance > 0.0)) {
        return;
    }
    vec3 dir = to_eye / distance;
    // (an emitter seen from a face it doesn't send from shows nothing - emitter_faces, round LD3: its light's)
    if (!(emitter_cos(emitter_faces(instance, primitive), cross(b - a, c - a), dir) > 0.0)) {
        return;
    }
    // (the eye sees its centre: the camera's surfaces and cut-outs before it)
    float reach = distance - ray_offset(centre);
    if (reach > 0.0 && ray_blocked(LIGHT_RAYS | RAY_EYE_SIGHT, pass.eye.xyz, -dir, reach)) {
        return;
    }
    // its mean radiance: the lattice's points, the emission map at a cell's level (the scan's - vulkan_light_list.cpp)
    const float n = float(TRIANGLE_LATTICE);
    float lod = 0.0;
    uint slot = geometry_record(instance).emission_slot;
    if (slot == 0u) {
        return;
    }
    vec2 size = vec2(textureSize(sampler2D(material_textures[nonuniformEXT(slot)], material_samplers[0]), 0));
    vec2 du = v.uv[1] - v.uv[0];
    vec2 dv = v.uv[2] - v.uv[0];
    float texels = 0.5 * abs(du.x * dv.y - du.y * dv.x) * size.x * size.y / (n * n);
    lod = texels > 1.0 ? 0.5 * log2(texels) : 0.0;
    vec3 sum = vec3(0.0);
    for (uint i = 0u; i < TRIANGLE_LATTICE; ++i) {
        for (uint j = 0u; i + j < TRIANGLE_LATTICE; ++j) {
            for (uint turned = 0u; turned < (i + j + 1u < TRIANGLE_LATTICE ? 2u : 1u); ++turned) {
                float k = turned == 0u ? 1.0 / 3.0 : 2.0 / 3.0;
                vec3 emitted;
                if (hit_emission_lod_of(instance, primitive, id, vec2((float(i) + k) / n, (float(j) + k) / n), v, lod,
                                        emitted)) {
                    sum += max(emitted, vec3(0.0));
                }
            }
        }
    }
    // (in the frame's unit; its flux toward the eye: the radiance x the solid angle - its drawn pixels)
    vec3 flux = sum / (n * n) * pass.eye.w * drawn * share;
    if (!(max(flux.r, max(flux.g, flux.b)) > 0.0) || any(isinf(flux)) || any(isnan(flux))) {
        return;
    }
    // spread over the pixels round its place: a Gaussian of half a pixel, each pixel's share by its centre, normalised
    // over the 3 x 3 (the whole flux lands - the stars' point, round NIGHTSKY)
    ivec2 middle = ivec2(floor(at));
    float weights[9];
    float total = 0.0;
    for (int k = 0; k < 9; ++k) {
        vec2 d = vec2(middle + ivec2(k % 3 - 1, k / 3 - 1)) + 0.5 - at;
        weights[k] = exp(-dot(d, d) * 2.0); // (sigma 0.5: exp(-r^2 / (2 sigma^2)))
        total += weights[k];
    }
    for (int k = 0; k < 9; ++k) {
        splat_add(middle + ivec2(k % 3 - 1, k / 3 - 1), min(flux * (weights[k] / total), vec3(65504.0)));
    }
}
#endif
#ifdef PASS_SPLAT_ADD
layout(local_size_x = 8, local_size_y = 8) in;
layout(std430, set = 0, binding = 24) readonly buffer Splat { uint splat[]; };
layout(set = 0, binding = 25, rgba16f) uniform image2D u_layer;
void main()
{
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= pass.rect.z || p.y >= pass.rect.w) {
        return;
    }
    uint at = (uint(p.y) * uint(pass.rect.z) + uint(p.x)) * 4u;
    vec3 v = vec3(uintBitsToFloat(splat[at]), uintBitsToFloat(splat[at + 1u]), uintBitsToFloat(splat[at + 2u]));
    if (!(max(v.r, max(v.g, v.b)) > 0.0)) {
        return;
    }
    ivec2 q = p + pass.rect.xy;
    vec4 layer = imageLoad(u_layer, q);
    imageStore(u_layer, q, vec4(min(layer.rgb + v, vec3(65504.0)), layer.a));
}
#endif
)";

constexpr const char* kPoolBody = R"(
layout(local_size_x = 64) in;
void main()
{
    uint i = gl_GlobalInvocationID.x;
    if (i >= LIGHT_POOL_SIZE) {
        return;
    }
    uint rng = path_sequence_start(i % 4096u, i / 4096u, pass.counts.z, pass.params.w);
    float u = path_next(rng);
    vec2 uv = vec2(path_next(rng), path_next(rng));
    uint count = pass.counts.x;
    light_pool_write(i, count == 0u ? no_light_pick() : light_pick_at(light_pick(u, count), count, uv));
}
)";

enum class Shader : uint8_t { kScan, kPrimary, kTemporal, kSpatial, kIndependent, kBounds, kCells, kPool, kSplat, kSplatAdd, kProbe };

// (round RETHINK0 - engine/gfx/rt_dev.h ray_probe) The ray test pass: after a layer's spatial pass, each pixel's surface
// and final reservoir read, the reservoir written to the other buffer (dead until the next frame's temporal pass), and
// one ray toward the reservoir's light in PROBE_MODE's way - what a ray costs here, a part at a time (the profile's
// "an experiment's test pass"; its rays and those stopped counted in the counters' spare words). It changes no light.
constexpr uint32_t kProbeModes = 6;
constexpr const char* kProbeBody = R"(
void main()
{
    ivec2 local;
    if (!layer_pixel(pass.tiles.xy, local) || any(greaterThanEqual(local, pass.rect.zw))) {
        return;
    }
    uint i = uint(local.y * pass.rect.z + local.x);
    Surface s = surface_of(now_at[i], now_more[i]);
    uvec4 kept = res_b[2u * i];
    uvec4 kept_more = res_b[2u * i + 1u];
    Reservoir r = reservoir_of(kept, kept_more);
    uint rays = 0u;
    uint stopped = 0u;
#if PROBE_MODE >= 2
    LightPoint lp;
    if (s.valid && r.entry != 0u && light_point(r.entry - 1u, r.uv, s, lp)) {
        vec3 origin = s.at + s.ng * ray_offset(s.at);
        uint mask = LIGHT_RAYS;
        rays = 1u;
#if PROBE_MODE == 2
        stopped = lp.reach * (origin.x + float(mask)) == 12345.0 ? 1u : 0u;
#elif PROBE_MODE == 3
        rayQueryEXT query;
        rayQueryInitializeEXT(query, u_scene, gl_RayFlagsOpaqueEXT | gl_RayFlagsTerminateOnFirstHitEXT,
                              mask & ~RAY_SEEN_THROUGH & 0xFFu, origin, 0.0, lp.dir, lp.reach);
        while (rayQueryProceedEXT(query)) {
        }
        stopped = rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionNoneEXT ? 1u : 0u;
#elif PROBE_MODE == 4
        stopped = ray_blocked(mask & ~RAY_SEEN_THROUGH, origin, lp.dir, lp.reach) ? 1u : 0u;
#elif PROBE_MODE == 5
        stopped = seen_at_all(seen_ray(s, lp)) ? 0u : 1u;
#else
        stopped = seen_at_all(seen_through(mask, origin, lp.dir, lp.reach)) ? 0u : 1u;
#endif
    }
#endif
    res_a[2u * i] = kept;
    res_a[2u * i + 1u] = kept_more;
    uint all_rays = subgroupAdd(rays);
    uint all_stopped = subgroupAdd(stopped);
    if (subgroupElect()) {
        if (all_rays != 0u) {
            atomicAdd(counter_spare[1], all_rays);
        }
        if (all_stopped != 0u) {
            atomicAdd(counter_spare[2], all_stopped);
        }
    }
}
)";

// (round LD5) The visible lights' numbers for the shaders (kVisibleKeep).
std::string visible_defines()
{
    const auto line = [](const char* name, uint32_t value) {
        return "#define " + std::string(name) + " " + std::to_string(value) + "u\n";
    };
    return line("VISIBLE_BINDING", kBindingVisible) + line("VISIBLE_STRIDE", kVisibleStride) +
           line("VISIBLE_SLOTS", kVisibleSlots) + line("VISIBLE_INBOX", kVisibleInbox) + line("VISIBLE_KEEP", kVisibleKeep) + line("VISIBLE_RING", kVisibleRing) +
           line("VISIBLE_RING_FRAMES", kVisibleRingFrames) + line("VISIBLE_INBOX_AT", kVisibleInboxAt) +
           line("VISIBLE_GUIDE", kVisibleGuide) + line("VISIBLE_MAP", kVisibleMap) +
           line("VISIBLE_MAP_SLOTS", kVisibleMapSlots) +
           line("VISIBLE_WORDS", kVisibleMaskWords) + line("VISIBLE_SHIFT", kVisibleShift) +
           "const float HIDDEN_WEIGHT = " + text::format("%.9g", static_cast<double>(kHiddenWeight)) + ";\n";
}

// `probe_mode`: Shader::kProbe's PROBE_MODE.
std::string shader_source(Shader which, bool check, uint32_t probe_mode = 0)
{
    std::string source = "#version 460\n#extension GL_EXT_ray_query : require\n";
    // (round PERF6) the frame's counts (kCountNames)
    source += "#extension GL_KHR_shader_subgroup_basic : require\n#extension GL_KHR_shader_subgroup_arithmetic : require\n";
    source += "#define DI_COUNTS " + std::to_string(kDiCounts) + "u\n";
    source += "#define SHARED_ROWS " + std::to_string(kSharedSurfaceRows) + "u\n";
    source += "#define PRESAMPLED_POINTS " + std::to_string(kPresampled) + "u\n"; // (round BUDGET)
    source += "#define PRESAMPLED_POINTS_SIDE " + std::to_string(kPresampledSide) + "u\n"; // (round NOISE)
    for (std::size_t k = 0; k < kCountNames.size(); ++k) {
        source += "#define DI_COUNT_" + std::string(core::at(kCountNames, k).define) + " " + std::to_string(k) + "u\n";
    }
    // (the candidates the rays meet - vulkan_rt_scene.cpp RAY_CANDIDATE_SEEN: camera rays, seen-through tests, blocking tests)
    source += "uint g_ray_candidates[3] = uint[3](0u, 0u, 0u);\n#define RAY_CANDIDATE_SEEN(kind) ++g_ray_candidates[kind]\n";
    if (check) {
        source += "#define CHECK\n";
    }
    switch (which) {
    case Shader::kPrimary: source += "#define PASS_PRIMARY\n"; break; // (round PERF6)
    case Shader::kTemporal: source += "#define PASS_TEMPORAL\n"; break;
    case Shader::kSpatial: source += "#define PASS_SPATIAL\n"; break;
    case Shader::kIndependent: source += "#define PASS_INDEPENDENT\n"; break; // (round ONEPASS)
    case Shader::kBounds: source += "#define PASS_BOUNDS\n"; break;
    case Shader::kCells: source += "#define PASS_CELLS\n"; break;
    case Shader::kSplat: source += "#define PASS_SPLAT\n"; break; // (round SUBPIX)
    case Shader::kSplatAdd: source += "#define PASS_SPLAT_ADD\n"; break;
    case Shader::kScan: break;
    case Shader::kPool: break;
    case Shader::kProbe: source += "#define PROBE_MODE " + std::to_string(probe_mode) + "\n"; break;
    }
    source += "layout(set = 0, binding = 0) uniform accelerationStructureEXT u_scene;\n";
    source += "#define THUG2_MATERIAL_SET 1\n";
    source += material_glsl();
    source += "#define THUG2_GEOMETRY_SET 0\n#define THUG2_GEOMETRY_BINDING 1\n";
    source += scene_geometry_glsl();
    source += cutout_rays_glsl();
    source += rt::kDisplayTransferGlsl;
    source += rt::brdf::brdf_glsl();
    source += hit_surface_glsl();
    source += rt::path::kPathGlsl;
    if (which == Shader::kTemporal) {
        source += restir_denoiser_glsl();
    }
    source += rt_lamp_glsl();
    source += "const uint SKY_WIDTH = 1u;\nconst uint SKY_HEIGHT = 1u;\n";
    source += "const uint TRIANGLE_LATTICE = " + std::to_string(rt::lights::kTriangleLattice) + "u;\n";
    source += kCommon;
    source += light_instances_glsl();
    source += rt::lights::kLightListGlsl;
    if (which == Shader::kPool) {
        source += "#define LIGHT_POOL_SIZE " + std::to_string(kLightPoolSize) + "u\n#define LIGHT_POOL_WRITE\n";
        source += "layout(std430, set = 0, binding = " + std::to_string(kBindingLightPool) +
                  ") writeonly buffer LightPool { uvec4 light_pool[]; };\n";
        source += local_light_glsl();
        source += kPoolBody;
    } else if (which == Shader::kScan) {
        source += emitter_scan_glsl();
    } else if (which == Shader::kSplat || which == Shader::kSplatAdd) {
        // (round SUBPIX) the camera's light rays' mask (kRestirBody's LIGHT_RAYS) and the split's share
        source += "const uint LIGHT_RAYS = 15u;\nfloat ray_offset(vec3 p) { return 0.02 + 2.0e-5 * max(abs(p.x), max(abs(p.y), "
                  "abs(p.z))); }\n";
        source += rt::emission_splat_glsl();
        source += kSplatBody;
    } else if (which == Shader::kBounds || which == Shader::kCells) {
        if (which == Shader::kCells) {
            // (round DO) the grid's picks for the list's other readers (vulkan_light_list.h kLightGridPicks) - the pool's
            // words
            source += "#define LIGHT_POOL_SIZE 1u\n#define LIGHT_POOL_WRITE\n#define LIGHT_GRID_PICKS " +
                      std::to_string(kLightGridPicks) + "u\n#define GRID_STATE_WORD " + std::to_string(kGridStateWord) +
                      "u\n#define GRID_KEEP_FRAMES " + std::to_string(kGridKeepFrames) + "u\n#define CELL_GROUP " +
                      std::to_string(kCellGroup) + "u\n#define SLOTS_EACH " + std::to_string(kGridSlots / kCellGroup) + "u\n#define CELL_CACHE " + std::to_string(kCellCache) + "u\n#define CELL_BLOCKS " + std::to_string(kCellBlocks) + "u\n";
            source += "layout(std430, set = 0, binding = " + std::to_string(kBindingGridPicks) +
                      ") buffer LightPool { uvec4 light_pool[]; };\n";
            source += local_light_glsl();
            source += visible_defines();
            source += kVisibleGlsl;
        }
        source += kGridBody;
    } else {
        // (round PERF3) the grid's cells' state words (grid_cell_of)
        source += "#define GRID_STATE_WORD " + std::to_string(kGridStateWord) + "u\nlayout(std430, set = 0, binding = " +
                  std::to_string(kBindingGridPicks) + ") buffer GridWords { uvec4 grid_words[]; };\n";
        source += "#extension GL_EXT_buffer_reference : require\n#extension GL_EXT_buffer_reference_uvec2 : require\n#extension GL_EXT_scalar_block_layout : require\n";
        source += "#extension GL_KHR_shader_subgroup_vote : require\n"; // (round LD5: visible_record's counts)
        source += layer_tiles_glsl(); // (round U1 LAYERS: the passes over a layer's tiles)
        source += visible_defines();  // (round LD5)
        source += kVisibleGlsl;
        source += kRestirBody;
        if (which == Shader::kProbe) {
            source += kProbeBody;
        }
    }
    return source;
}

// (round RETHINK0 - rt_dev.h di_shade_ray 0) The spatial pass with its light ray not traced: the chosen light taken as
// seen (an experiment's pipeline: the pass's cost without its ray; the picture is then unshadowed).
std::string source_without_ray(bool independent)
{
    std::string source = shader_source(independent ? Shader::kIndependent : Shader::kSpatial, false);
    const std::string traced = independent ? "vec3 through = seen(s, point);"
                                           : "vec3 through = shown ? seen(s, chosen_point) : vec3(0.0);";
    const std::size_t at = source.find(traced);
    if (at == std::string::npos) {
        return {};
    }
    source.replace(at, traced.size(), independent ? "vec3 through = vec3(1.0);" : "vec3 through = shown ? vec3(1.0) : vec3(0.0);");
    return source;
}

// --- the matrices --------------------------------------------------------------------------------------------------------

Matrix multiply(const Matrix& a, const Matrix& b)
{
    Matrix out{};
    for (std::size_t row = 0; row < kMatrixSide; ++row) {
        for (std::size_t column = 0; column < kMatrixSide; ++column) {
            double sum = 0.0;
            for (std::size_t k = 0; k < kMatrixSide; ++k) {
                sum += core::at(core::at(a, row), k) * core::at(core::at(b, k), column);
            }
            core::at(core::at(out, row), column) = sum;
        }
    }
    return out;
}

// Gauss-Jordan with partial pivoting; false when singular.
bool invert(Matrix m, Matrix* inverse)
{
    Matrix out{};
    for (std::size_t i = 0; i < kMatrixSide; ++i) {
        core::at(core::at(out, i), i) = 1.0;
    }
    for (std::size_t column = 0; column < kMatrixSide; ++column) {
        std::size_t pivot = column;
        for (std::size_t row = column + 1; row < kMatrixSide; ++row) {
            if (std::abs(core::at(core::at(m, row), column)) > std::abs(core::at(core::at(m, pivot), column))) {
                pivot = row;
            }
        }
        if (std::abs(core::at(core::at(m, pivot), column)) < kSingular) {
            return false;
        }
        std::swap(core::at(m, pivot), core::at(m, column));
        std::swap(core::at(out, pivot), core::at(out, column));
        const double scale = 1.0 / core::at(core::at(m, column), column);
        for (std::size_t k = 0; k < kMatrixSide; ++k) {
            core::at(core::at(m, column), k) *= scale;
            core::at(core::at(out, column), k) *= scale;
        }
        for (std::size_t row = 0; row < kMatrixSide; ++row) {
            if (row == column) {
                continue;
            }
            const double factor = core::at(core::at(m, row), column);
            for (std::size_t k = 0; k < kMatrixSide; ++k) {
                core::at(core::at(m, row), k) -= factor * core::at(core::at(m, column), k);
                core::at(core::at(out, row), k) -= factor * core::at(core::at(out, column), k);
            }
        }
    }
    *inverse = out;
    return true;
}

// (pixel x, pixel y, depth, 1) -> world (column vectors) for the view (the shadows' and the lamps' passes' mapping).
// (round PIX) the one mapping every pass whose shaders take pixel p's point at p + 0.5 reads (vulkan_view_matrix.h)
bool pixel_to_world(const rt::ViewDrawn& view, Matrix* out) { return view_matrix::pixel_to_world(view, out); }

std::array<float, 16> column_major(const Matrix& m)
{
    std::array<float, 16> out{};
    for (std::size_t column = 0; column < kMatrixSide; ++column) {
        for (std::size_t row = 0; row < kMatrixSide; ++row) {
            core::at(out, (column * kMatrixSide) + row) = static_cast<float>(core::at(core::at(m, row), column));
        }
    }
    return out;
}

// --- the state ---------------------------------------------------------------------------------------------------------

struct Timing {
    VkQueryPool pool = VK_NULL_HANDLE;
    bool unavailable = false;
    double period_ns = 1.0;
    std::array<uint64_t, kTimingSlots> pending{};
    double sum_ms = 0.0;
    uint32_t measured = 0;
    // (round PERF6) with frame_profile on: each slot's counts (read_back's), what the processor did that frame, and the
    // usual time and counts (an average over the last ~32 passes) a slow pass is logged against
    DeviceBuffer counts;
    std::array<bool, kTimingSlots> counted{};
    struct HostFacts {
        uint64_t lists = 0;   // lists adopted so far
        uint64_t tables = 0;  // alias tables made so far
        bool scanning = false; // a scan in flight
        bool history = false;  // the temporal reuse on
        uint32_t entries = 0;
    };
    std::array<HostFacts, kTimingSlots> facts{};
    double usual_ms = 0.0;
    std::array<double, kDiCounts> usual_counts{};
    uint32_t followed = 0;
    uint32_t slow_logged = 0;
    uint64_t tables = 0;
};

// (round U1 LAYERS) A layer's per-pixel state: its reservoirs (this frame's after the temporal pass, after the spatial
// pass - the next frame's history), its surfaces this frame and the last ([now], [before] in turn) and its primary
// surfaces shared with ReSTIR GI (kSharedSurfaceBytes a pixel).
struct DiLayer {
    DeviceBuffer reservoirs_a;
    DeviceBuffer reservoirs_b;
    std::array<DeviceBuffer, 2> at{};
    std::array<DeviceBuffer, 2> more{};
    DeviceBuffer shared;
    bool history = false;       // last frame's reservoirs and surfaces are this view's
    uint64_t history_layout = 0;
    bool history_check = false; // (made by the check's variant)
};

// (round RR4 - vulkan_restir_di.h view_primary_surfaces) The view the primary surfaces were last found for: its frame, its
// own rectangle and camera, the variant - and what was found: the rectangle inside its images, each layer's rows.
struct PrimaryView {
    uint64_t serial = 0; // (0: none found)
    bool check = false;
    std::array<uint32_t, 4> asked{};
    std::array<float, 3> eye{};
    std::array<float, 16> to_world{};
    std::array<int32_t, 4> rect{};
    std::array<uint64_t, 2> address{}; // (a layer's rows' device address; 0: the view has no such layer)
};

// (round KEEPLIT) Which instance a place of the record is, whatever its place: its mesh and which of that mesh's instances
// it is, in the record's order.
struct Named {
    uint64_t mesh = 0;
    uint32_t turn = 0;
    bool operator==(const Named&) const = default;
};
struct NamedHash {
    std::size_t operator()(const Named& name) const { return static_cast<std::size_t>(((name.mesh * 0x9E3779B97F4A7C15ULL) ^ (name.mesh >> 29U) ^ name.turn) * 0xBF58476D1CE4E5B9ULL); }
};
struct RestirState {
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout material_layout = VK_NULL_HANDLE;
    VkPipeline scan = VK_NULL_HANDLE;
    std::array<VkPipeline, 2> primary{};  // (round PERF6) the game's, the check's
    std::array<VkPipeline, 2> temporal{}; // the game's, the check's
    std::array<VkPipeline, 2> spatial{};
    std::array<VkPipeline, 2> independent{}; // (round ONEPASS) the independent samples' one pass, in place of the two
    // (round RETHINK0) the experiments' pipelines, made when first asked for (rt_dev.h)
    std::array<VkPipeline, kProbeModes + 1> probe{};
    std::array<VkPipeline, 2> without_ray{}; // (the spatial pass's, the independent samples')
    float dev_restart = 0.0F;
    VkPipeline bounds_pass = VK_NULL_HANDLE; // (round PT4c) the light grid's
    VkPipeline cells_pass = VK_NULL_HANDLE;
    VkPipeline pool_pass = VK_NULL_HANDLE; // (round PF) the presampled pool's
    // (round SUBPIX) the emitters' splat: its passes, its buffer (4 words a pixel of the view) and what it was made for -
    // the submission, the view's rectangle and its block (the layer's pass reads them)
    VkPipeline splat_pass = VK_NULL_HANDLE;
    VkPipeline splat_add_pass = VK_NULL_HANDLE;
    DeviceBuffer splat;
    uint64_t splat_serial = 0;
    std::array<int32_t, 4> splat_rect{};
    RingSpan splat_block{};
    DeviceBuffer light_pool;
    uint64_t pool_serial = 0;    // the submission its picks were last made in
    uint64_t pool_table = 0;     // ... from this table
    uint32_t pool_seed = 0;
    DeviceBuffer bounds;
    DeviceBuffer cells;
    DeviceBuffer grid_picks;     // (round DO) the grid's picks for the list's other readers
    DeviceBuffer visible;        // (round LD5) the grid's visible lights (kVisibleStride words a cell)
    uint64_t visible_layout = 0; // ... the entries they name (layout_key); emptied when it changes or the history is forgotten
    bool visible_empty = false;
    uint64_t grid_serial = 0;    // the submission the grid (and its picks) were last made in
    uint64_t grid_table = 0;     // ... and the table they were made from
    bool failed = false;
    // the emitting triangles: the list in use and the one a scan fills, read back without a wait
    std::array<DeviceBuffer, 2> emitters{};
    int list_now = -1;
    DeviceBuffer membership;     // (the scan's own)
    DeviceBuffer membership_now; // (round KEEPLIT) the list in use's: each instance's run of its slots
    std::array<bool, 2> renamed{}; // (... whose emitters and slots rename_list wrote)
    // per triangle its place in a list + 1: one for each list buffer, so a scan in flight fills the idle one's while the
    // list in use keeps its own (each names its own list's places)
    std::array<DeviceBuffer, 2> slots{};
    DeviceBuffer read_back;
    uint64_t list_key = 0;    // the world, its emission and the lamps' surfaces the list in use was scanned from
    uint64_t scan_key = 0;    // ... and the scan in flight's
    // which triangles the list names (the world's instances): its places hold while this does; the emission the
    // triangles carry changes under them (the relit store's first light, written over frames) without changing it
    uint64_t list_structure = 0;
    uint64_t scan_structure = 0;
    uint64_t scan_serial = 0; // its submission (0: none in flight)
    uint32_t list_drops = 0;  // (round FLICK1) the list's drops and scans logged so far (kListDropsLogged at most)
    int scan_buffer = 0;
    std::vector<float> triangle_powers;
    std::vector<uint32_t> triangle_pieces; // (round PIECES) the piece of a lamp each belongs to
    // (round KEEPLIT) the listed triangles by their instances' names, and the instances the list's (the scan's) places are
    std::vector<Named> triangle_names;
    std::vector<uint32_t> triangle_primitives;
    std::vector<Named> list_names;
    std::vector<uint32_t> list_triangles;
    std::vector<uint32_t> list_firsts;
    std::vector<Named> scan_names;
    std::vector<uint32_t> scan_triangles;
    std::vector<uint32_t> scan_firsts;
    uint64_t power_changes = 0; // (times rename_list took a power away)
    uint64_t power_key = 0;     // (what the lamps are and send - the same after a scan that finds them unchanged)
    uint32_t piece_count = 0;
    // (round FLICK1 - rt_dev.h di_probe) the probe: a window of layer 0's kept reservoirs copied each frame, logged at the end
    DeviceBuffer dev_probe;
    float dev_probe_asked = 0.0F;
    uint32_t dev_probe_frames = 0; // (the series' length; 0: none going on)
    uint32_t dev_probe_taken = 0;
    uint64_t dev_probe_serial = 0; // (the last copy's frame)
    std::array<uint32_t, 2> dev_probe_at{};
    uint32_t candidates = 0;
    uint64_t lists = 0;
    // the alias table and the lamps (made again when their power changes)
    DeviceBuffer lights;
    DeviceBuffer pieces; // (round PIECES - pieces_of)
    DeviceBuffer lamps;
    uint64_t table_key = 0;
    uint32_t entries = 0;
    uint32_t lamp_count = 0;
    double power = 0.0; // (the table's total: 0 - every lamp off, nothing emitting - nothing to light)
    uint64_t layout_key = 0; // which light an entry is (the list's triangles, the lamps' count): history across it only
    std::vector<rt::Emitter> local_lamps; // (the lamps the records were made from - restir_local_lights)
    // per pixel - (round U1 LAYERS) a layer each (DiLayer: 0 the opaque surfaces, 1 the front layer)
    uint32_t width = 0;
    uint32_t height = 0;
    std::array<DiLayer, 2> layers{};
    DeviceBuffer sums;
    DeviceBuffer counters;
    uint64_t frames = 0;
    // (round RR4) the view whose primary surfaces were found last, the camera they were found with (now_*) and the one
    // before it (prev_*: what this view's passes reproject into - the primary pass's own and the light's after it)
    PrimaryView primary_view;
    uint64_t primary_passes = 0;
    std::array<float, 16> now_to_pixel{};
    std::array<float, 16> now_to_world{};
    std::array<float, 3> now_forward{};
    std::array<float, 3> now_eye{};
    std::array<float, 16> prev_to_pixel{};
    std::array<float, 16> prev_to_world{}; // (round U1 LAYERS - the view's motion: the last view's pixels to the world)
    std::array<float, 3> prev_forward{};
    std::array<float, 3> prev_eye{};
    bool accumulate = true; // (the check's: this frame's estimate added to the sums)
    bool restart = false;
    // the view
    bool lit_view = false;
    uint64_t passes = 0;
    Timing timing;
    double last_ms = 0.0;
    uint32_t timed_width = 0;
    uint32_t timed_height = 0;
    RestirOverrides overrides;
};

RestirState& restir_state()
{
    static RestirState made;
    return made;
}

bool first_report(Backend& state, uint64_t what) { return state.reported.insert(what).second; }

class RestirListener final : public rt::ViewListener {
public:
    // (before the lamps pass, which draws nothing where this lit the view - after the inputs are begun)
    [[nodiscard]] int order() const override { return rt::ViewOrder::kLights - 1; }
    void opaque_drawn(const rt::ViewDrawn& view) override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        if (state.device_made && state.draws_made) {
            record_restir_di_pass(state, view);
        }
    }
};

RestirListener& listener()
{
    static RestirListener instance;
    return instance;
}

VkPipeline make_compute(VkDevice device, VkPipelineLayout layout, const std::string& source, std::string* error)
{
    const CompiledShader compiled = compile_rt_glsl(RtShaderStage::kCompute, source);
    if (!compiled.ok) {
        *error = compiled.log;
        return VK_NULL_HANDLE;
    }
    const VkShaderModuleCreateInfo module_info{.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                               .pNext = nullptr,
                                               .flags = 0,
                                               .codeSize = compiled.spirv.size() * sizeof(uint32_t),
                                               .pCode = compiled.spirv.data()};
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &module_info, nullptr, &module) != VK_SUCCESS) {
        *error = "vkCreateShaderModule failed";
        return VK_NULL_HANDLE;
    }
    const VkComputePipelineCreateInfo info{.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                                           .pNext = nullptr,
                                           .flags = pipeline_statistics_flags(), // (round PERF3)
                                           .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                                     .pNext = nullptr,
                                                     .flags = 0,
                                                     .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                                                     .module = module,
                                                     .pName = "main",
                                                     .pSpecializationInfo = nullptr},
                                           .layout = layout,
                                           .basePipelineHandle = VK_NULL_HANDLE,
                                           .basePipelineIndex = -1};
    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult made = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
    vkDestroyShaderModule(device, module, nullptr);
    log_pipeline_statistics(device, pipeline, source); // (round PERF3: with frame_profile)
    if (made != VK_SUCCESS) {
        *error = "vkCreateComputePipelines failed";
        return VK_NULL_HANDLE;
    }
    return pipeline;
}

// The layouts and the emitters' scan (the local lights' upkeep - restir_local_lights - needs no more).
bool ensure_scan(Backend& state, std::string* error)
{
    RestirState& own = restir_state();
    const VkDevice device = state.context.device();
    if (own.set_layout == VK_NULL_HANDLE) {
        std::array<VkDescriptorSetLayoutBinding, kBindingCount> bindings{};
        for (uint32_t binding = 0; binding < kBindingCount; ++binding) {
            VkDescriptorType type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            if (binding == kBindingScene) {
                type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
            } else if (binding == kBindingBlock) {
                type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            } else if (binding == kBindingDepth || binding == kBindingLampsOut || binding == kBindingLampsOnOut ||
                       binding == kBindingSpecularOut || binding == kBindingLayer || binding == kBindingMotion) {
                type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            }
            core::at(bindings, binding) = {.binding = binding,
                                           .descriptorType = type,
                                           .descriptorCount = 1,
                                           .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
                                           .pImmutableSamplers = nullptr};
        }
        const VkDescriptorSetLayoutCreateInfo set_info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                       .pNext = nullptr,
                                                       .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                                       .bindingCount = static_cast<uint32_t>(bindings.size()),
                                                       .pBindings = bindings.data()};
        if (vkCreateDescriptorSetLayout(device, &set_info, nullptr, &own.set_layout) != VK_SUCCESS) {
            own.set_layout = VK_NULL_HANDLE;
            *error = "vkCreateDescriptorSetLayout failed";
            return false;
        }
        own.material_layout = state.materials.layout();
        const std::array<VkDescriptorSetLayout, 2> sets{own.set_layout, own.material_layout};
        const VkPipelineLayoutCreateInfo layout_info{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                     .pNext = nullptr,
                                                     .flags = 0,
                                                     .setLayoutCount = static_cast<uint32_t>(sets.size()),
                                                     .pSetLayouts = sets.data(),
                                                     .pushConstantRangeCount = 0,
                                                     .pPushConstantRanges = nullptr};
        if (vkCreatePipelineLayout(device, &layout_info, nullptr, &own.layout) != VK_SUCCESS) {
            own.layout = VK_NULL_HANDLE;
            *error = "vkCreatePipelineLayout failed";
            return false;
        }
    }
    if (own.scan == VK_NULL_HANDLE) {
        own.scan = make_compute(device, own.layout, shader_source(Shader::kScan, false), error);
    }
    if (own.scan != VK_NULL_HANDLE && own.pool_pass == VK_NULL_HANDLE) {
        own.pool_pass = make_compute(device, own.layout, shader_source(Shader::kPool, false), error);
    }
    return own.scan != VK_NULL_HANDLE && own.pool_pass != VK_NULL_HANDLE;
}

bool ensure_pipelines(Backend& state, bool check, std::string* error)
{
    RestirState& own = restir_state();
    const VkDevice device = state.context.device();
    if (!ensure_scan(state, error)) {
        return false;
    }
    for (auto [pipeline, which] : {std::pair{&own.bounds_pass, Shader::kBounds}, std::pair{&own.cells_pass, Shader::kCells},
                                   std::pair{&own.splat_pass, Shader::kSplat}, std::pair{&own.splat_add_pass, Shader::kSplatAdd}}) {
        if (*pipeline == VK_NULL_HANDLE) {
            *pipeline = make_compute(device, own.layout, shader_source(which, false), error);
            if (*pipeline == VK_NULL_HANDLE) {
                return false;
            }
        }
    }
    const std::size_t variant = check ? 1U : 0U;
    if (core::at(own.temporal, variant) == VK_NULL_HANDLE) {
        core::at(own.temporal, variant) = make_compute(device, own.layout, shader_source(Shader::kTemporal, check), error);
        if (core::at(own.temporal, variant) == VK_NULL_HANDLE) {
            return false;
        }
    }
    if (core::at(own.spatial, variant) == VK_NULL_HANDLE) {
        core::at(own.spatial, variant) = make_compute(device, own.layout, shader_source(Shader::kSpatial, check), error);
        if (core::at(own.spatial, variant) == VK_NULL_HANDLE) {
            return false;
        }
    }
    if (core::at(own.independent, variant) == VK_NULL_HANDLE) {
        core::at(own.independent, variant) = make_compute(device, own.layout, shader_source(Shader::kIndependent, check), error);
    }
    return core::at(own.independent, variant) != VK_NULL_HANDLE;
}

// (round RR4) The primary surfaces' pass alone (the view's, whether or not a lamp is lit by ReSTIR there): the layout and
// its variant - the game's or the check's.
bool ensure_primary_pipeline(Backend& state, bool check, std::string* error)
{
    RestirState& own = restir_state();
    if (!ensure_scan(state, error)) {
        return false;
    }
    VkPipeline& pipeline = core::at(own.primary, check ? 1U : 0U);
    if (pipeline == VK_NULL_HANDLE) {
        pipeline = make_compute(state.context.device(), own.layout, shader_source(Shader::kPrimary, check), error);
    }
    return pipeline != VK_NULL_HANDLE;
}

bool ensure_buffer(Backend& state, DeviceBuffer* buffer, VkDeviceSize bytes, VkBufferUsageFlags usage, BufferPlace place)
{
    if (buffer->buffer != VK_NULL_HANDLE && buffer->bytes >= bytes) {
        return true;
    }
    retire_buffer(state, buffer);
    return state.memory.create_buffer(bytes, usage, place, buffer);
}

// A buffer the processor writes once and the device reads (made again; an earlier frame may still read the old one).
// (`usage`: more than a storage buffer's - round VEIL: the lamps' records read through their device address too)
bool upload_buffer(Backend& state, DeviceBuffer* buffer, const void* data, std::size_t bytes, VkBufferUsageFlags usage = 0)
{
    retire_buffer(state, buffer);
    if (!state.memory.create_buffer(std::max<VkDeviceSize>(bytes, 16), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | usage,
                                    BufferPlace::kUpload, buffer) ||
        buffer->mapped == nullptr) {
        return false;
    }
    if (bytes > 0) {
        std::memcpy(buffer->mapped, data, bytes);
    }
    state.memory.flush(*buffer, 0, VK_WHOLE_SIZE);
    return true;
}

// (round BIND) the list's buffers the forward pass reads by address (vulkan_surface_light.cpp write_forward_lights)
constexpr VkBufferUsageFlags kAddressed = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

void barrier(VkCommandBuffer commands, VkPipelineStageFlags from, VkAccessFlags from_access, VkPipelineStageFlags to,
             VkAccessFlags to_access)
{
    const VkMemoryBarrier memory{
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .pNext = nullptr, .srcAccessMask = from_access, .dstAccessMask = to_access};
    vkCmdPipelineBarrier(commands, from, to, 0, 1, &memory, 0, nullptr, 0, nullptr);
}

constexpr uint64_t kFnvBasis = 1469598103934665603ULL;
constexpr uint64_t kFnvPrime = 1099511628211ULL;
uint64_t mix(uint64_t key, uint64_t value) { return (key ^ value) * kFnvPrime; }

// The world the emitters' list names triangles of: its instances (world ones come first in the frame record - their
// places are the list's): which triangles a list's places name. world_key_of adds the emission the world's light store
// holds (round PX) and the cut: what the powers were measured from - a list of an older emission keeps its triangles.
uint64_t world_structure_of(const rt::FrameRecord& record)
{
    uint64_t key = kFnvBasis;
    uint32_t place = 0;
    for (const rt::Instance& instance : record.instances) {
        if ((instance.flags & rt::kWorld) != 0U) {
            key = mix(mix(mix(mix(key, place), instance.mesh), instance.material), instance.flags);
        }
        ++place;
    }
    return key;
}

uint64_t world_key_of(uint64_t structure, const SceneLighting& lighting)
{
    return mix(mix(structure, lighting.cut), lighting.store_emission);
}

std::vector<Named> names_of(const rt::FrameRecord& record)
{
    std::unordered_map<uint64_t, uint32_t> turns;
    std::vector<Named> names;
    names.reserve(record.instances.size());
    for (const rt::Instance& instance : record.instances) {
        names.push_back({.mesh = static_cast<uint64_t>(instance.mesh), .turn = turns[static_cast<uint64_t>(instance.mesh)]++});
    }
    return names;
}

// (round KEEPLIT) An emitter of the list whose instance is gone: a triangle no mesh has (hit_vertices finds none).
constexpr uint32_t kNoPrimitive = 0x3FFFFFFFU;

// The scan of the frame's world recorded (its list into the buffer not in use, read back into read_back).
bool record_scan(Backend& state, RestirState& own, VkCommandBuffer commands, const SceneView& scene, uint64_t key,
                 uint64_t structure)
{
    std::vector<uint32_t> triangles;
    scene_instance_triangles(state, &triangles);
    std::vector<uint32_t> firsts(triangles.size() + 1, 0);
    uint64_t total = 0;
    for (std::size_t i = 0; i < triangles.size(); ++i) {
        core::at(firsts, i) = static_cast<uint32_t>(total);
        total += core::at(triangles, i);
    }
    total = std::min<uint64_t>(total, 0x3FFFFFFFULL);
    firsts.back() = static_cast<uint32_t>(total);
    const int into = own.list_now == 0 ? 1 : 0;
    DeviceBuffer& list = core::at(own.emitters, static_cast<std::size_t>(into));
    DeviceBuffer& slots = core::at(own.slots, static_cast<std::size_t>(into));
    // (round BIND: the list and the triangles' places read by the forward pass through their addresses too)
    const VkBufferUsageFlags storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                       VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    const VkDeviceSize list_bytes =
        (kEmitterHeaderWords + (static_cast<VkDeviceSize>(kEmitterEntryWords) * kListCapacity)) * sizeof(uint32_t);
    if (core::at(own.renamed, static_cast<std::size_t>(into))) {
        // (round KEEPLIT: rename_list's buffers are the processor's and only as long as their list)
        retire_buffer(state, &list);
        retire_buffer(state, &slots);
        core::at(own.renamed, static_cast<std::size_t>(into)) = false;
    }
    if (!ensure_buffer(state, &list, list_bytes, storage, BufferPlace::kDevice) ||
        !ensure_buffer(state, &slots, std::max<VkDeviceSize>(total, 1) * sizeof(uint32_t), storage,
                       BufferPlace::kDevice) ||
        !upload_buffer(state, &own.membership, firsts.data(), firsts.size() * sizeof(uint32_t), kAddressed) ||
        !ensure_buffer(state, &own.read_back, list_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, BufferPlace::kReadBack)) {
        return false;
    }
    vkCmdFillBuffer(commands, list.buffer, 0, kEmitterHeaderWords * sizeof(uint32_t), 0);
    vkCmdFillBuffer(commands, slots.buffer, 0, VK_WHOLE_SIZE, 0);
    barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    RestirBlock block;
    block.instances = {static_cast<uint32_t>(scene.instances_address & 0xFFFFFFFFULL),
                       static_cast<uint32_t>(scene.instances_address >> 32U), static_cast<uint32_t>(triangles.size()),
                       static_cast<uint32_t>(total)};
    block.list = {kListCapacity, 0U, 0U, 0U};
    std::array<uint8_t, sizeof(RestirBlock)> bytes{};
    std::memcpy(bytes.data(), &block, sizeof(block));
    const std::optional<RingSpan> span = state.ring.copy(bytes, kUniformAlignment);
    if (!span) {
        return false;
    }
    const VkWriteDescriptorSetAccelerationStructureKHR scene_info{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .pNext = nullptr,
        .accelerationStructureCount = 1,
        .pAccelerationStructures = &scene.tlas};
    const VkDescriptorBufferInfo geometry_info{.buffer = scene.geometry, .offset = 0, .range = scene.geometry_bytes};
    const VkDescriptorBufferInfo block_info{.buffer = span->buffer, .offset = span->offset, .range = sizeof(RestirBlock)};
    const VkDescriptorBufferInfo list_info{.buffer = list.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
    const VkDescriptorBufferInfo membership_info{.buffer = own.membership.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
    const VkDescriptorBufferInfo slots_info{.buffer = slots.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
    std::array<VkWriteDescriptorSet, 6> writes{};
    const auto write = [&writes](std::size_t at, uint32_t binding, VkDescriptorType type, const VkDescriptorBufferInfo* info,
                                 const void* next) {
        VkWriteDescriptorSet& one = core::at(writes, at);
        one.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        one.pNext = next;
        one.dstBinding = binding;
        one.descriptorCount = 1;
        one.descriptorType = type;
        one.pBufferInfo = info;
    };
    write(0, kBindingScene, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, nullptr, &scene_info);
    write(1, kBindingGeometry, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &geometry_info, nullptr);
    write(2, kBindingBlock, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &block_info, nullptr);
    write(3, kBindingEmitters, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &list_info, nullptr);
    write(4, kBindingMembership, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &membership_info, nullptr);
    write(5, kBindingSlots, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &slots_info, nullptr);
    const VkDescriptorSet material_set = state.materials.descriptor_set();
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, kMaterialSet, 1, &material_set, 0,
                            nullptr);
    vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, 0, static_cast<uint32_t>(writes.size()),
                              writes.data());
    if (total > 0) {
        const FrameStep step(state.frames, commands, gpu_markers::section::kDiGrid); // (round PF)
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.scan);
        const auto groups = static_cast<uint32_t>((total + kScanGroup - 1) / kScanGroup);
        const uint32_t groups_x = std::min(groups, kMostGroupsX);
        vkCmdDispatch(commands, groups_x, (groups + groups_x - 1) / groups_x, 1);
    }
    barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_READ_BIT);
    const VkBufferCopy region{.srcOffset = 0, .dstOffset = 0, .size = list_bytes};
    vkCmdCopyBuffer(commands, list.buffer, own.read_back.buffer, 1, &region);
    barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_HOST_READ_BIT);
    own.scan_key = key;
    own.scan_structure = structure;
    own.scan_names = names_of(rt::frame_record());
    own.scan_triangles = std::move(triangles);
    own.scan_firsts = std::move(firsts);
    own.scan_serial = state.frames.serial();
    own.scan_buffer = into;
    return true;
}

// (Round FLICK1 - rt_dev.h di_probe) The probe's series read: kProbeSide x kProbeSide pixels' kept reservoirs (after the
// shading's ray dropped a hidden sample), a frame after another. What the log says of them: how often a pixel holds a
// sample at all, how long it holds the same light and how long it holds none, and a few pixels' whole series ('.': none;
// a letter a light, the next letter at each new one; a capital where the shading's ray found it hidden).
constexpr uint32_t kProbeSide = 8;
constexpr uint32_t kProbeMostFrames = 512;
constexpr VkDeviceSize kProbeCellBytes = 32;
void log_di_probe(const RestirState& own)
{
    const auto* words = static_cast<const uint32_t*>(own.dev_probe.mapped);
    const uint32_t frames = own.dev_probe_taken;
    if (words == nullptr || frames == 0) {
        return;
    }
    constexpr std::size_t kCellWords = kProbeCellBytes / sizeof(uint32_t);
    constexpr std::size_t kPixels = static_cast<std::size_t>(kProbeSide) * kProbeSide;
    const std::span<const uint32_t> all(words, static_cast<std::size_t>(frames) * kPixels * kCellWords);
    const auto word = [&](uint32_t frame, std::size_t pixel, std::size_t k) {
        return core::at(all, (((static_cast<std::size_t>(frame) * kPixels) + pixel) * kCellWords) + k);
    };
    uint64_t holding = 0;
    uint64_t held_runs = 0;
    uint64_t empty_runs = 0;
    uint64_t empty_frames = 0;
    uint64_t long_held = 0; // (frames in runs of the same light of 8 frames and more)
    uint64_t long_empty = 0;
    uint64_t point_same = 0; // (frames holding the very point of the frame before)
    uint64_t hidden = 0;     // (frames whose held sample the shading's ray found hidden)
    uint64_t dark_runs = 0;  // (runs of frames with no seen sample: none held, or a hidden one)
    uint64_t dark_frames = 0;
    uint64_t long_dark = 0;
    double weight_sum = 0.0;
    double count_sum = 0.0;
    for (std::size_t pixel = 0; pixel < kPixels; ++pixel) {
        uint32_t run = 0;
        uint32_t before = 0xFFFFFFFFU;
        const auto close = [&] {
            if (run == 0) {
                return;
            }
            (before == 0 ? empty_runs : held_runs) += 1;
            if (run >= 8) {
                (before == 0 ? long_empty : long_held) += run;
            }
        };
        uint32_t dark = 0;
        const auto close_dark = [&] {
            dark_runs += dark > 0 ? 1U : 0U;
            long_dark += dark >= 8 ? dark : 0U;
            dark = 0;
        };
        for (uint32_t frame = 0; frame < frames; ++frame) {
            const uint32_t entry = word(frame, pixel, 0);
            const bool lit = entry != 0 && word(frame, pixel, 7) == 2;
            hidden += entry != 0 && word(frame, pixel, 7) == 1 ? 1U : 0U;
            if (lit) {
                close_dark();
            } else {
                ++dark;
                ++dark_frames;
            }
            holding += entry != 0 ? 1U : 0U;
            empty_frames += entry == 0 ? 1U : 0U;
            if (entry != 0) {
                weight_sum += static_cast<double>(std::bit_cast<float>(word(frame, pixel, 2)));
                point_same += frame > 0 && entry == word(frame - 1, pixel, 0) && word(frame, pixel, 1) == word(frame - 1, pixel, 1) ? 1U : 0U;
            }
            count_sum += static_cast<double>(std::bit_cast<float>(word(frame, pixel, 3)));
            if (entry != before) {
                close();
                run = 0;
                before = entry;
            }
            ++run;
        }
        close();
        close_dark();
    }
    const double total = static_cast<double>(frames) * static_cast<double>(kPixels);
    get_log("restir di probe: %ux%u pixels from %u,%u over %u frames: a sample held in %.1f %% of the pixel-frames (the very point of the "
            "frame before in %.1f %%), M %.1f on average; the same light held %.1f frames on average (%.0f %% of the held frames in "
            "runs of 8+), none held %.1f frames on average (%.0f %% of the empty frames in runs of 8+)",
            kProbeSide, kProbeSide, std::get<0>(own.dev_probe_at), std::get<1>(own.dev_probe_at), frames, 100.0 * static_cast<double>(holding) / total,
            100.0 * static_cast<double>(point_same) / total, count_sum / total,
            static_cast<double>(holding) / static_cast<double>(std::max<uint64_t>(held_runs, 1)),
            100.0 * static_cast<double>(long_held) / static_cast<double>(std::max<uint64_t>(holding, 1)),
            static_cast<double>(empty_frames) / static_cast<double>(std::max<uint64_t>(empty_runs, 1)),
            100.0 * static_cast<double>(long_empty) / static_cast<double>(std::max<uint64_t>(empty_frames, 1)));
    get_log("restir di probe: the held sample hidden in %.1f %% of the pixel-frames; no seen sample (none, or a hidden one) in %.1f %%, "
            "in runs of %.1f frames on average, %.0f %% of those frames in runs of 8+",
            100.0 * static_cast<double>(hidden) / total, 100.0 * static_cast<double>(dark_frames) / total,
            static_cast<double>(dark_frames) / static_cast<double>(std::max<uint64_t>(dark_runs, 1)),
            100.0 * static_cast<double>(long_dark) / static_cast<double>(std::max<uint64_t>(dark_frames, 1)));
    for (const std::size_t pixel : {std::size_t{0}, std::size_t{27}, std::size_t{36}, std::size_t{63}}) {
        std::string line;
        std::string weights;
        uint32_t letter = 0;
        uint32_t before = 0;
        const uint32_t shown = std::min(frames, 160U);
        for (uint32_t frame = 0; frame < shown; ++frame) {
            const uint32_t entry = word(frame, pixel, 0);
            if (entry == 0) {
                line += '.';
            } else {
                letter += entry != before && before != 0 ? 1U : 0U;
                line += static_cast<char>((word(frame, pixel, 7) == 1 ? 'A' : 'a') + static_cast<char>(letter % 26U));
                before = entry;
            }
            if (frame < 48) {
                weights += text::format(" %.3g/%.0f", static_cast<double>(std::bit_cast<float>(word(frame, pixel, 2))),
                                        static_cast<double>(std::bit_cast<float>(word(frame, pixel, 3))));
            }
        }
        get_log("restir di probe: pixel %zu,%zu: %s", pixel % kProbeSide, pixel / kProbeSide, line.c_str());
        get_log("restir di probe: pixel %zu,%zu W/M:%s", pixel % kProbeSide, pixel / kProbeSide, weights.c_str());
    }
}

// A finished scan's list taken into use (its submission has run): the triangles' powers read.
void adopt_scan(Backend& state, RestirState& own)
{
    vmaInvalidateAllocation(state.memory.allocator(), own.read_back.allocation, 0, VK_WHOLE_SIZE);
    const auto* words = static_cast<const uint32_t*>(own.read_back.mapped);
    if (words == nullptr) {
        own.scan_serial = 0;
        return;
    }
    const std::span<const uint32_t> all(words, (kEmitterHeaderWords + (static_cast<std::size_t>(kEmitterEntryWords) * kListCapacity)));
    const uint32_t listed = std::min(core::at(all, 0), kListCapacity);
    own.candidates = core::at(all, 1);
    own.triangle_powers.resize(listed);
    own.triangle_pieces.resize(listed);
    own.triangle_names.resize(listed);
    own.triangle_primitives.resize(listed);
    for (std::size_t i = 0; i < listed; ++i) {
        core::at(own.triangle_powers, i) =
            std::bit_cast<float>(core::at(all, kEmitterHeaderWords + (i * kEmitterEntryWords) + 2));
        // (round KEEPLIT: the instance by its name, not its place - the piece the same whatever comes and goes before it)
        const uint32_t place = core::at(all, kEmitterHeaderWords + (i * kEmitterEntryWords));
        const Named name = place < own.scan_names.size() ? core::at(own.scan_names, place) : Named{};
        core::at(own.triangle_names, i) = name;
        core::at(own.triangle_primitives, i) = core::at(all, kEmitterHeaderWords + (i * kEmitterEntryWords) + 1);
        core::at(own.triangle_pieces, i) = static_cast<uint32_t>(
            NamedHash{}(name) ^ (core::at(all, kEmitterHeaderWords + (i * kEmitterEntryWords) + 3) * 0x9E3779B1ULL));
    }
    own.list_now = own.scan_buffer;
    own.list_key = own.scan_key;
    own.list_structure = own.scan_structure;
    own.list_names = std::move(own.scan_names);
    own.list_triangles = std::move(own.scan_triangles);
    own.list_firsts = std::move(own.scan_firsts);
    upload_buffer(state, &own.membership_now, own.list_firsts.data(), own.list_firsts.size() * sizeof(uint32_t), kAddressed);
    own.scan_serial = 0;
    own.table_key = 0; // (made again with the new triangles)
    ++own.lists;
    if (core::at(all, 0) > kListCapacity && first_report(state, kReportList)) {
        get_log("restir: the level has %u emitting triangles - the list holds the first %u", core::at(all, 0), kListCapacity);
    }
}

// (round PIECES) Each entry's piece (the shaders' `pieces`): the triangles of one piece follow one another in `entries`;
// every other entry is a piece of its own. `count`: the triangles' pieces.
std::vector<std::array<float, kPieceFloats>> pieces_of(std::span<const rt::lights::AliasEntry> entries,
                                                       std::span<const uint32_t> triangle_pieces, uint32_t* count)
{
    const auto same = [&](std::size_t a, std::size_t b) {
        const uint32_t p = core::at(entries, a).payload;
        const uint32_t q = core::at(entries, b).payload;
        return rt::lights::kind_of(p) == rt::lights::LightKind::kTriangle &&
               rt::lights::kind_of(q) == rt::lights::LightKind::kTriangle &&
               core::at(triangle_pieces, rt::lights::index_of(p)) == core::at(triangle_pieces, rt::lights::index_of(q));
    };
    std::vector<std::array<float, kPieceFloats>> out(entries.size());
    *count = 0;
    for (std::size_t first = 0; first < entries.size();) {
        std::size_t end = first;
        float sum = 0.0F;
        for (; end < entries.size() && (end == first || same(first, end)); ++end) {
            sum += core::at(entries, end).pdf;
            core::at(core::at(out, end), 2) = sum;
        }
        for (std::size_t i = first; i < end; ++i) {
            core::at(core::at(out, i), 0) = std::bit_cast<float>(static_cast<uint32_t>(first));
            core::at(core::at(out, i), 1) = std::bit_cast<float>(static_cast<uint32_t>(end));
            core::at(core::at(out, i), 3) = sum;
        }
        *count += rt::lights::kind_of(core::at(entries, first).payload) == rt::lights::LightKind::kTriangle ? 1U : 0U;
        first = end;
    }
    return out;
}

// (round KEEPLIT) The list in use named for this frame's record: the world's instances changed (an object came, went or was
// drawn another way), so its places name others - each of its triangles' instances found again by its name. Before, the
// list was dropped until a scan of the new world had come back, 2 - 12 frames in which no lamp's surface lit anything:
// every object that came or went switched the whole level's light off and on (the Foundry: dozens of times a minute).
// A triangle whose instance is gone (or whose mesh now has other triangles) keeps its place in the list, its power 0;
// what is new waits for the next scan. False: a buffer couldn't be made.
bool rename_list(Backend& state, RestirState& own, const rt::FrameRecord& record, uint64_t structure)
{
    std::vector<uint32_t> triangles;
    scene_instance_triangles(state, &triangles);
    const std::vector<Named> names = names_of(record);
    std::unordered_map<Named, uint32_t, NamedHash> before; // (where each instance was)
    before.reserve(own.list_names.size());
    for (std::size_t i = 0; i < own.list_names.size(); ++i) {
        before.emplace(core::at(own.list_names, i), static_cast<uint32_t>(i));
    }
    // each instance's run in the list's `slots` (each reader's bounds: firsts[instance + 1] - firsts[instance]) - the runs are
    // in the scan's order, so the slots are laid again in this record's
    std::vector<uint32_t> firsts(triangles.size() + 1, 0);
    std::unordered_map<Named, uint32_t, NamedHash> places;
    places.reserve(names.size());
    uint64_t total = 0;
    for (std::size_t i = 0; i < triangles.size(); ++i) {
        core::at(firsts, i) = static_cast<uint32_t>(total);
        total += core::at(triangles, i);
        const auto was = i < names.size() ? before.find(core::at(names, i)) : before.end();
        if (was != before.end() && was->second < own.list_triangles.size() &&
            core::at(own.list_triangles, was->second) == core::at(triangles, i)) {
            places.emplace(core::at(names, i), static_cast<uint32_t>(i));
        }
    }
    total = std::min<uint64_t>(total, kNoPrimitive);
    firsts.back() = static_cast<uint32_t>(total);
    const std::size_t listed = own.triangle_powers.size();
    std::vector<uint32_t> entries(kEmitterHeaderWords + (listed * kEmitterEntryWords), 0U);
    core::at(entries, 0) = static_cast<uint32_t>(listed);
    core::at(entries, 1) = own.candidates;
    std::vector<uint32_t> slots(static_cast<std::size_t>(std::max<uint64_t>(total, 1)), 0U);
    std::size_t gone = 0;
    for (std::size_t i = 0; i < listed; ++i) {
        const auto place = places.find(core::at(own.triangle_names, i));
        const std::size_t at = kEmitterHeaderWords + (i * kEmitterEntryWords);
        const uint32_t primitive = core::at(own.triangle_primitives, i);
        if (place == places.end()) {
            gone += core::at(own.triangle_powers, i) > 0.0F ? 1U : 0U;
            core::at(own.triangle_powers, i) = 0.0F;
            core::at(entries, at + 1) = kNoPrimitive;
            continue;
        }
        core::at(entries, at) = place->second;
        core::at(entries, at + 1) = primitive;
        core::at(entries, at + 2) = std::bit_cast<uint32_t>(core::at(own.triangle_powers, i));
        const std::size_t slot = static_cast<std::size_t>(core::at(firsts, place->second)) + primitive;
        if (slot < slots.size()) {
            core::at(slots, slot) = static_cast<uint32_t>(i) + 1U;
        }
    }
    const auto now = static_cast<std::size_t>(own.list_now);
    if (!upload_buffer(state, &core::at(own.emitters, now), entries.data(), entries.size() * sizeof(uint32_t), kAddressed) ||
        !upload_buffer(state, &core::at(own.slots, now), slots.data(), slots.size() * sizeof(uint32_t), kAddressed) ||
        !upload_buffer(state, &own.membership_now, firsts.data(), firsts.size() * sizeof(uint32_t), kAddressed)) {
        return false;
    }
    core::at(own.renamed, now) = true;
    own.list_names = names;
    own.list_triangles = std::move(triangles);
    own.list_firsts = std::move(firsts);
    own.list_structure = structure;
    if (gone > 0) {
        own.table_key = 0; // (their power gone from the table)
        ++own.power_changes;
    }
    return true;
}

// The alias table over the list's triangles and the lamps (the local group, by power - rt_light_list.h) and the lamps'
// records, uploaded when they change.
bool update_table(Backend& state, RestirState& own, const std::vector<rt::Emitter>& lamps)
{
    uint64_t key = mix(mix(kFnvBasis, own.lists), own.power_changes);
    std::vector<float> records;
    records.reserve(std::max<std::size_t>(lamps.size(), 1) * kLampRecordFloats);
    for (const rt::Emitter& lamp : lamps) {
        const std::array<float, kLampRecordFloats> record = lamp_record(lamp);
        for (const float value : record) {
            key = mix(key, std::bit_cast<uint32_t>(value));
        }
        records.insert(records.end(), record.begin(), record.end());
    }
    key = mix(key, lamps.size());
    if (key == own.table_key && own.lights.buffer != VK_NULL_HANDLE && own.lamps.buffer != VK_NULL_HANDLE) {
        return true;
    }
    rt::lights::LightSet set;
    // (round PIECES) the triangles in the order of their pieces: a piece's entries follow one another
    std::vector<uint32_t> order(own.list_now >= 0 ? own.triangle_powers.size() : 0);
    std::iota(order.begin(), order.end(), 0U);
    // ((round KEEPLIT) and in one order whatever order the scan listed them in: the same triangles are the same entries)
    const auto rank = [&own](uint32_t i) {
        const Named& name = core::at(own.triangle_names, i);
        return std::tuple(core::at(own.triangle_pieces, i), name.mesh, name.turn, core::at(own.triangle_primitives, i));
    };
    std::ranges::sort(order, {}, rank);
    set.triangle_powers.reserve(order.size());
    for (const uint32_t i : order) {
        set.triangle_powers.push_back(core::at(own.triangle_powers, i));
    }
    set.lamps = lamps;
    rt::lights::LightList list = rt::lights::build_light_list(set, rt::lights::LightWeights::kPower);
    for (std::size_t i = 0; i < order.size(); ++i) {
        core::at(list.table.entries, rt::lights::kFirstTriangleEntry + i).payload =
            rt::lights::payload_of(rt::lights::LightKind::kTriangle, core::at(order, i));
    }
    const std::vector<std::array<float, kPieceFloats>> pieces = pieces_of(list.table.entries, own.triangle_pieces, &own.piece_count);
    if (!upload_buffer(state, &own.lights, list.table.entries.data(),
                       list.table.entries.size() * sizeof(rt::lights::AliasEntry)) ||
        !upload_buffer(state, &own.pieces, pieces.data(), pieces.size() * sizeof(pieces.front())) ||
        !upload_buffer(state, &own.lamps, records.data(), records.size() * sizeof(float),
                       VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT)) {
        return false;
    }
    own.entries = static_cast<uint32_t>(list.table.entries.size());
    own.power = list.table.total;
    own.lamp_count = static_cast<uint32_t>(lamps.size());
    own.table_key = key;
    // (round KEEPLIT) what the entries are: by the triangles themselves, not by which scan listed them - a scan that finds
    // the same lamps keeps every reservoir, record and cell that names one
    uint64_t layout = kFnvBasis;
    for (const uint32_t i : order) {
        const Named& name = core::at(own.triangle_names, i);
        layout = mix(mix(mix(layout, name.mesh), name.turn), core::at(own.triangle_primitives, i));
    }
    own.layout_key = mix(mix(layout, order.size()), lamps.size());
    uint64_t powers = own.layout_key; // (... and what each sends)
    for (const uint32_t i : order) {
        powers = mix(powers, std::bit_cast<uint32_t>(core::at(own.triangle_powers, i)));
    }
    for (const float value : records) {
        powers = mix(powers, std::bit_cast<uint32_t>(value));
    }
    own.power_key = powers;
    ++own.timing.tables;
    return true;
}

bool ensure_timing(Backend& state, RestirState& own)
{
    Timing& timing = own.timing;
    if (timing.pool != VK_NULL_HANDLE || timing.unavailable) {
        return timing.pool != VK_NULL_HANDLE;
    }
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(state.context.physical_device(), &properties);
    const VkQueryPoolCreateInfo info{.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                                     .pNext = nullptr,
                                     .flags = 0,
                                     .queryType = VK_QUERY_TYPE_TIMESTAMP,
                                     .queryCount = kTimingSlots * 2,
                                     .pipelineStatistics = 0};
    if (properties.limits.timestampComputeAndGraphics != VK_TRUE ||
        vkCreateQueryPool(state.context.device(), &info, nullptr, &timing.pool) != VK_SUCCESS) {
        timing.pool = VK_NULL_HANDLE;
        timing.unavailable = true;
        return false;
    }
    timing.period_ns = static_cast<double>(properties.limits.timestampPeriod);
    timing.pending = {};
    return true;
}

// (round PERF6) A counted pass's numbers against the usual: a pass much slower than usual is logged with its counts and
// what the processor did that frame ("restir slow pass: ..."); every kTimingReport passes the usual counts.
void note_counts(Backend& state, RestirState& own, uint32_t slot, uint64_t serial, double ms)
{
    Timing& timing = own.timing;
    if (timing.counts.mapped == nullptr) {
        return;
    }
    vmaInvalidateAllocation(state.memory.allocator(), timing.counts.allocation, 0, VK_WHOLE_SIZE);
    std::array<uint32_t, kDiCounts> counts{};
    const std::span<const uint8_t> all(static_cast<const uint8_t*>(timing.counts.mapped),
                                       static_cast<std::size_t>(kTimingSlots * kCountersBytes));
    std::memcpy(counts.data(), all.subspan((slot * kCountersBytes) + (4 * sizeof(uint32_t)), sizeof(counts)).data(),
                sizeof(counts));
    const Timing::HostFacts& facts = core::at(timing.facts, slot);
    constexpr double kSlowShare = 1.4;
    constexpr double kSlowMs = 1.0;
    constexpr double kFollow = 1.0 / 32.0;
    constexpr uint32_t kSettle = 60;
    constexpr uint32_t kMostLogged = 200;
    if (timing.followed >= kSettle && ms > timing.usual_ms * kSlowShare && ms > timing.usual_ms + kSlowMs &&
        timing.slow_logged < kMostLogged) {
        ++timing.slow_logged;
        std::string text;
        for (std::size_t k = 0; k < kCountNames.size(); ++k) {
            text += text::format("%s%s %u (%.0f)", k == 0 ? "" : ", ", core::at(kCountNames, k).text, core::at(counts, k),
                                 core::at(timing.usual_counts, k));
        }
        get_log("restir slow pass (submission %llu): %.2f ms (usual %.2f) - %s; lists %llu, tables %llu, entries %u%s%s",
                static_cast<unsigned long long>(serial), ms, timing.usual_ms, text.c_str(),
                static_cast<unsigned long long>(facts.lists), static_cast<unsigned long long>(facts.tables), facts.entries,
                facts.scanning ? ", a scan in flight" : "", facts.history ? "" : ", no history");
    }
    ++timing.followed;
    timing.usual_ms = timing.usual_ms > 0.0 ? timing.usual_ms + ((ms - timing.usual_ms) * kFollow) : ms;
    for (std::size_t k = 0; k < kDiCounts; ++k) {
        double& usual = core::at(timing.usual_counts, k);
        usual = timing.followed == 1 ? core::at(counts, k) : usual + ((core::at(counts, k) - usual) * kFollow);
    }
    if (timing.followed % kTimingReport == 0) {
        std::string text;
        for (std::size_t k = 0; k < kCountNames.size(); ++k) {
            text += text::format("%s%s %.0f", k == 0 ? "" : ", ", core::at(kCountNames, k).text, core::at(timing.usual_counts, k));
        }
        get_log("restir counts a pass (usual, %.2f ms): %s", timing.usual_ms, text.c_str());
        if (rt::dev::on(rt::dev::Key::kRayProbe)) { // (round RETHINK0: the ray test pass's own, this pass's)
            std::array<uint32_t, 4> head{};
            std::memcpy(head.data(), all.subspan(slot * kCountersBytes, sizeof(head)).data(), sizeof(head));
            get_log("restir ray test pass (mode %u): %u rays, %u stopped", rt::dev::count(rt::dev::Key::kRayProbe, 0),
                    core::at(head, 2), core::at(head, 3));
        }
    }
}

// A slot's last pair read back when its frame has run; every kTimingReport passes the mean logged.
void collect_timing(Backend& state, RestirState& own, uint32_t slot, bool check)
{
    Timing& timing = own.timing;
    const uint64_t written = core::at(timing.pending, slot);
    core::at(timing.pending, slot) = 0;
    if (written == 0 || state.frames.completed() < written) {
        return;
    }
    std::array<uint64_t, 2> ticks{};
    if (vkGetQueryPoolResults(state.context.device(), timing.pool, slot * 2, 2, sizeof(ticks), ticks.data(),
                              sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS ||
        ticks.back() < ticks.front()) {
        return;
    }
    constexpr double kNsPerMs = 1e6;
    const double ms = static_cast<double>(ticks.back() - ticks.front()) * timing.period_ns / kNsPerMs;
    timing.sum_ms += ms;
    if (core::at(timing.counted, slot)) {
        core::at(timing.counted, slot) = false;
        note_counts(state, own, slot, written, ms);
    }
    if (++timing.measured >= (check ? kCheckTimingReport : kTimingReport)) {
        own.last_ms = timing.sum_ms / timing.measured;
        if (!check) {
            get_log("restir: %.3f ms a frame on the device over the last %u (%ux%u; %u emitting triangles in %u pieces of %u "
                    "emitting at a corner, %u lamps)",
                    own.last_ms, timing.measured, own.timed_width, own.timed_height,
                    static_cast<uint32_t>(own.triangle_powers.size()), own.piece_count, own.candidates, own.lamp_count);
        }
        timing.sum_ms = 0.0;
        timing.measured = 0;
    }
}

// (round FA) The debug view's terms as the pass's flags (none in the check).
uint32_t debug_flags(bool check)
{
    const uint32_t terms = check ? debug_term::kAll : debug_terms();
    return ((terms & debug_term::kLampsDiffuse) == 0U ? kFlagNoDiffuse : 0U) |
           ((terms & debug_term::kLampsSpecular) == 0U ? kFlagNoSpecular : 0U);
}

// Whether this view's lamps are ReSTIR's: rt_lights on, the direct light restir (or auto with Ray Reconstruction to
// denoise it), and the view lit per surface.
bool wanted(Backend& state)
{
    const RtLightSettings& settings = rt_light_settings_locked();
    if (!settings.on) {
        return false;
    }
    // (round GRIT: ReSTIR with or without Ray Reconstruction - one lighting path; round LD2: the lamps pass's tier gone)
    return surface_inputs(state) != nullptr;
}

constexpr uint32_t kListDropsLogged = 400;

// The local lights kept up for this frame (see restir_local_lights): a finished scan taken into use, a new one recorded when
// the world or its lamps' own surfaces changed, the alias table and the lamps' records made again when their power
// changed. False: the scan's pipeline or the table couldn't be made.
bool keep_local_lights(Backend& state, RestirState& own, VkCommandBuffer commands, const SceneView& scene,
                       const SceneLighting& lighting)
{
    std::string error;
    if (own.failed || !ensure_scan(state, &error)) {
        if (!own.failed) {
            own.failed = true;
            if (first_report(state, kReportPipeline)) {
                get_log("restir: the emitters' scan couldn't be made (%s) - the lamps pass lights the lamps",
                        error.c_str());
            }
        }
        return false;
    }
    if (own.material_layout != state.materials.layout()) {
        return false;
    }
    const rt::FrameRecord& record = rt::frame_record();
    // (round NOBIAS3) the scan's places are the built instances' triangles (scene_instance_triangles) and its emission is
    // read through the instances' light streams: both are what the TLAS and its geometry table hold now, not only what
    // the record asks for - a mesh built or a stream given after the scan is scanned again
    const uint64_t structure = mix(world_structure_of(record), scene.live_key);
    const uint64_t world_key = mix(world_key_of(structure, lighting), scene.light_key);
    // the emitters' list: a finished scan taken into use; a new one when the world or its lamps' surfaces changed. A scan
    // of the same triangles under an older emission is taken in (its powers a little old until the next scan's): the list
    // never empties while only the emission under its triangles changes - the relit store's first light is written over
    // seconds, and a gap of a scan's frames without a list took every emitting surface's light (BO's street lamps) away.
    const uint64_t scanned_at = own.scan_serial;
    if (own.scan_serial != 0 && state.frames.completed() >= own.scan_serial) {
        adopt_scan(state, own); // (round KEEPLIT: of an older world too - renamed below)
        if (own.list_drops < kListDropsLogged) {
            ++own.list_drops;
            get_log("restir: submission %llu: a scan taken into use (%zu emitting triangles, recorded at submission %llu)",
                    static_cast<unsigned long long>(state.frames.serial()), own.triangle_powers.size(),
                    static_cast<unsigned long long>(scanned_at));
        }
    }
    if (own.list_now >= 0 && own.list_structure != structure) {
        const bool kept = !rt::dev::on(rt::dev::Key::kDiDropList) && rename_list(state, own, record, structure);
        if (own.list_drops < kListDropsLogged) {
            ++own.list_drops;
            get_log("restir: submission %llu: the world's instances changed (%zu in the record): the emitters' list %s",
                    static_cast<unsigned long long>(state.frames.serial()), record.instances.size(),
                    kept ? "kept, its instances named again" : "dropped");
        }
        if (!kept) {
            own.list_now = -1;
            own.triangle_powers.clear();
            own.table_key = 0;
        }
    }
    if (own.scan_serial == 0 && own.list_key != world_key) {
        barrier(commands, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
        if (!record_scan(state, own, commands, scene, world_key, structure)) {
            if (first_report(state, kReportBuffers)) {
                get_log("restir: the emitters' list couldn't be made - the lamps alone");
            }
            own.list_key = world_key; // (not again every frame)
        }
    }
    if (!update_table(state, own, lighting.lamps)) {
        return false;
    }
    const std::array<uint32_t, 4> empty_list{};
    if (own.list_now < 0 && core::at(own.emitters, 0).buffer == VK_NULL_HANDLE &&
        !upload_buffer(state, &core::at(own.emitters, 0), empty_list.data(), sizeof(empty_list), kAddressed)) {
        return false;
    }
    if (own.membership_now.buffer == VK_NULL_HANDLE &&
        !upload_buffer(state, &own.membership_now, empty_list.data(), sizeof(empty_list), kAddressed)) {
        return false;
    }
    if (core::at(own.slots, 0).buffer == VK_NULL_HANDLE &&
        !upload_buffer(state, &core::at(own.slots, 0), empty_list.data(), sizeof(empty_list), kAddressed)) {
        return false;
    }
    own.local_lamps = lighting.lamps;
    return true;
}

} // namespace

namespace {

// (round PF) The presampled pool made for this submission's passes (once a submission, again when the table changes):
// the earlier readers waited for, the picks made, the readers after it wait for them. False: no buffer.
constexpr uint32_t kPoolSeedStep = 0x9E3779B9U; // (each pool's own random sequence: the golden ratio's step)
bool keep_light_pool(Backend& state, RestirState& own, VkCommandBuffer commands, const SceneView& scene,
                     const DeviceBuffer& list)
{
    constexpr VkDeviceSize kBytes = VkDeviceSize{kLightPoolSize} * kLightPoolWords * sizeof(uint32_t);
    // (round OM: ReSTIR GI reads it through its address)
    if (!ensure_buffer(state, &own.light_pool, kBytes,
                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, BufferPlace::kDevice)) {
        return false;
    }
    if (own.entries == 0 || (own.pool_serial == state.frames.serial() && own.pool_table == own.table_key)) {
        return true;
    }
    RestirBlock block;
    block.instances = {static_cast<uint32_t>(scene.instances_address & 0xFFFFFFFFULL),
                       static_cast<uint32_t>(scene.instances_address >> 32U), 0U, 0U};
    block.counts = {own.entries, own.lamp_count, light_sequence_frame(state), 0U};
    block.params = {0U, 0U, 0U, ++own.pool_seed * kPoolSeedStep};
    std::array<uint8_t, sizeof(RestirBlock)> bytes{};
    std::memcpy(bytes.data(), &block, sizeof(block));
    const std::optional<RingSpan> span = state.ring.copy(bytes, kUniformAlignment);
    if (!span) {
        return true; // (the pool as it was)
    }
    const VkWriteDescriptorSetAccelerationStructureKHR scene_info{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .pNext = nullptr,
        .accelerationStructureCount = 1,
        .pAccelerationStructures = &scene.tlas};
    const auto whole = [](const DeviceBuffer& buffer) {
        return VkDescriptorBufferInfo{.buffer = buffer.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
    };
    const VkDescriptorBufferInfo geometry_info{.buffer = scene.geometry, .offset = 0, .range = scene.geometry_bytes};
    const VkDescriptorBufferInfo block_info{.buffer = span->buffer, .offset = span->offset, .range = sizeof(RestirBlock)};
    const std::array<VkDescriptorBufferInfo, 6> buffers{whole(own.lights), whole(list),       whole(own.lamps),
                                                        whole(own.membership_now), whole(core::at(own.slots, static_cast<std::size_t>(std::max(own.list_now, 0)))),
                                                        whole(own.light_pool)};
    const std::array<uint32_t, 6> buffer_bindings{kBindingLights,     kBindingEmitters, kBindingLamps,
                                                  kBindingMembership, kBindingSlots,    kBindingLightPool};
    std::array<VkWriteDescriptorSet, 9> writes{};
    const auto write = [&writes](std::size_t at, uint32_t binding, VkDescriptorType type, const VkDescriptorBufferInfo* info,
                                 const void* next) {
        VkWriteDescriptorSet& one = core::at(writes, at);
        one.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        one.pNext = next;
        one.dstBinding = binding;
        one.descriptorCount = 1;
        one.descriptorType = type;
        one.pBufferInfo = info;
    };
    write(0, kBindingScene, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, nullptr, &scene_info);
    write(1, kBindingGeometry, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &geometry_info, nullptr);
    write(2, kBindingBlock, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &block_info, nullptr);
    for (std::size_t i = 0; i < buffers.size(); ++i) {
        write(3 + i, core::at(buffer_bindings, i), VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &core::at(buffers, i), nullptr);
    }
    const FrameStep step(state.frames, commands, gpu_markers::section::kLightPool);
    // (the last submission's readers of the pool, and the scan's list / the scene's build, before the picks)
    barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    const VkDescriptorSet material_set = state.materials.descriptor_set();
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, kMaterialSet, 1, &material_set, 0,
                            nullptr);
    vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, 0, static_cast<uint32_t>(writes.size()),
                              writes.data());
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.pool_pass);
    vkCmdDispatch(commands, (kLightPoolSize + kScanGroup - 1) / kScanGroup, 1, 1);
    barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT);
    own.pool_serial = state.frames.serial();
    own.pool_table = own.table_key;
    return true;
}

} // namespace

std::size_t restir_listed_triangles_locked(const Backend& state)
{
    static_cast<void>(state);
    const RestirState& own = restir_state();
    return own.list_now >= 0 ? own.triangle_powers.size() : 0;
}

bool restir_local_lights(Backend& state, VkCommandBuffer commands, const SceneLighting& lighting, RestirLocalLights* out)
{
    RestirState& own = restir_state();
    const SceneView scene = current_scene(state);
    if (scene.tlas == VK_NULL_HANDLE || scene.geometry == VK_NULL_HANDLE || scene.instances_address == 0 ||
        !state.materials.ready() || state.materials.descriptor_set() == VK_NULL_HANDLE ||
        !keep_local_lights(state, own, commands, scene, lighting)) {
        return false;
    }
    const DeviceBuffer& list = core::at(own.emitters, static_cast<std::size_t>(std::max(own.list_now, 0)));
    if (!keep_light_pool(state, own, commands, scene, list)) {
        return false;
    }
    out->light_pool = own.light_pool.buffer;
    // (round DO) the grid's picks when ReSTIR DI made them this frame from this table (else the readers take the pool)
    out->grid_picks = own.grid_serial == state.frames.serial() && own.grid_table == own.table_key ? own.grid_picks.buffer
                                                                                                    : VK_NULL_HANDLE;
    out->emitters = list.buffer;
    out->lamps = own.lamps.buffer;
    out->membership = own.membership_now.buffer;
    out->slots = core::at(own.slots, static_cast<std::size_t>(std::max(own.list_now, 0))).buffer;
    out->table = own.lights.buffer;
    out->entries = own.entries;
    out->triangle_powers = own.list_now >= 0 ? own.triangle_powers : std::vector<float>{};
    out->lamp_list = own.local_lamps;
    out->key = own.table_key;
    out->layout_key = own.layout_key;
    out->power_key = own.power_key;
    return true;
}

ForwardLocalLights restir_forward_local_lights(const Backend& state)
{
    const RestirState& own = restir_state();
    ForwardLocalLights out;
    const uint64_t serial = state.frames.serial();
    if (own.entries == 0 || own.light_pool.buffer == VK_NULL_HANDLE || own.lamps.buffer == VK_NULL_HANDLE ||
        own.pool_serial != serial || own.pool_table != own.table_key) {
        return out; // (no pool made this frame from this table: nothing to sample)
    }
    const auto address = [&state](VkBuffer buffer) {
        const VkBufferDeviceAddressInfo info{.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .pNext = nullptr, .buffer = buffer};
        return vkGetBufferDeviceAddress(state.context.device(), &info);
    };
    const VkDeviceAddress pool = address(own.light_pool.buffer);
    out.pool = {static_cast<uint32_t>(pool & 0xFFFFFFFFULL), static_cast<uint32_t>(pool >> 32U), 1U, std::bit_cast<uint32_t>(1.0F)};
    if (own.grid_serial == serial && own.grid_table == own.table_key && own.grid_picks.buffer != VK_NULL_HANDLE) {
        const VkDeviceAddress grid = address(own.grid_picks.buffer);
        out.grid = {static_cast<uint32_t>(grid & 0xFFFFFFFFULL), static_cast<uint32_t>(grid >> 32U), 1U, 0U};
    }
    const VkDeviceAddress lamps = address(own.lamps.buffer);
    out.lamps = {static_cast<uint32_t>(lamps & 0xFFFFFFFFULL), static_cast<uint32_t>(lamps >> 32U), 1U, own.lamp_count};
    return out;
}

std::string_view restir_denoiser_glsl()
{
    // (round PT4d) ReSTIR's output as a denoiser's input. Ray Reconstruction (like every temporal denoiser) averages noise
    // that changes from frame to frame; ReSTIR's reuse holds a sample in a pixel's history for up to its 20 frames and
    // hands it to the neighbours - the error is correlated over frames and over patches, and the denoiser keeps it as
    // picture (Boston's courtyard: RR left 3-5 of display std where the lamps pass, noiseless, had 0.4). NVIDIA's RTXDI
    // has two settings for exactly this, on in its denoised configurations; both followed here as RTXDI defines them.
    static constexpr std::string_view kSource = R"(
// Permutation sampling (RTXDI's temporal resampling, enablePermutationSampling): the reservoir taken from last frame is
// another pixel's of the same 4 x 4 block - the block's pixels mirrored in x and y after an offset that changes every frame
// (the same for every pixel). A pixel's history is then no single chain carried for frames but a different neighbour's
// each frame: its error changes from frame to frame, the noise a temporal denoiser averages. Bias: none beyond the reuse's
// own - the neighbour's surface passes the same tests and its sample is taken with the same correction (its own surface's
// target and ray).
ivec2 restir_permuted(ivec2 before, uint frame)
{
    uint bits = path_pcg(frame * 0x9E3779B9u + 0x7F4A7C15u);
    ivec2 offset = ivec2(int(bits & 3u), int((bits >> 2u) & 3u));
    return ((before + offset) ^ ivec2(3)) - offset;
}
// The boiling filter (RTXDI's, its default strength 0.2): a reservoir whose contribution (its target x W) is over
// 10 / 0.2 - 9 = 41 x the mean of the group's (8 x 8 pixels) non-zero contributions is dropped. Such a sample - found by
// chance, its weight dwarfing its neighbours' - is kept by the temporal reuse and spread by the spatial reuse for frames:
// a bright patch that grows and fades (the "boiling"). Bias: the dropped outliers' energy (darker where a rare very bright
// light is the true answer) - RTXDI's stated trade.
const float RESTIR_BOILING_STRENGTH = @STRENGTH@;
shared float restir_boil_weight[64];
shared uint restir_boil_count[64];
bool restir_boiling(float weight)
{
    uint t = gl_LocalInvocationIndex;
    restir_boil_weight[t] = weight > 0.0 ? weight : 0.0;
    restir_boil_count[t] = weight > 0.0 ? 1u : 0u;
    memoryBarrierShared();
    barrier();
    for (uint stride = 32u; stride > 0u; stride >>= 1u) {
        if (t < stride) {
            restir_boil_weight[t] += restir_boil_weight[t + stride];
            restir_boil_count[t] += restir_boil_count[t + stride];
        }
        memoryBarrierShared();
        barrier();
    }
    float mean = restir_boil_weight[0] / float(max(restir_boil_count[0], 1u));
    return weight > mean * (10.0 / RESTIR_BOILING_STRENGTH - 9.0);
}
)";
    static const std::string text = [] {
        std::string made(kSource);
        const std::string name = "@STRENGTH@";
        made.replace(made.find(name), name.size(), std::to_string(kRestirBoilingStrength));
        return made;
    }();
    return text;
}

void set_restir_overrides(const RestirOverrides& overrides)
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    restir_state().overrides = overrides;
}

void forget_restir_history()
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    forget_restir_history_locked();
}

void forget_restir_history_locked()
{
    for (DiLayer& layer : restir_state().layers) {
        layer.history = false;
    }
    restir_state().visible_empty = false; // (round LD5: the visible lights are history too)
}

void restart_restir_sequence_locked()
{
    forget_restir_history_locked();
    RestirState& own = restir_state();
    own.frames = 0;
    own.pool_seed = 0;
    own.pool_serial = 0; // (the pool made again at the next frame, from the sequence's start)
}

void set_restir_accumulate(bool on)
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    restir_state().accumulate = on;
}

void restart_restir_accumulation()
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    restir_state().restart = true;
}

bool read_restir_accumulation(Backend& state, RestirAccumulation* out)
{
    *out = RestirAccumulation{};
    RestirState& own = restir_state();
    if (own.sums.buffer == VK_NULL_HANDLE || own.width == 0 || own.height == 0 || !finish_work(state)) {
        return false;
    }
    const std::size_t pixels = static_cast<std::size_t>(own.width) * own.height;
    std::vector<uint8_t> bytes;
    if (!state.memory.read_buffer(own.sums, 0, pixels * 2 * 4 * sizeof(float), &bytes) ||
        bytes.size() < pixels * 2 * 4 * sizeof(float)) {
        return false;
    }
    out->width = own.width;
    out->height = own.height;
    out->mean.resize(pixels);
    out->last.resize(pixels);
    out->last_light.resize(pixels);
    float frames = 0.0F;
    for (std::size_t i = 0; i < pixels; ++i) {
        std::array<float, 4> sum{};
        std::array<float, 4> last{};
        std::memcpy(sum.data(), &core::at(bytes, i * sizeof(sum)), sizeof(sum));
        std::memcpy(last.data(), &core::at(bytes, (pixels + i) * sizeof(last)), sizeof(last));
        const float count = std::max(core::at(sum, 3), 1.0F);
        frames = std::max(frames, core::at(sum, 3));
        core::at(out->mean, i) = {core::at(sum, 0) / count, core::at(sum, 1) / count, core::at(sum, 2) / count};
        core::at(out->last, i) = {core::at(last, 0), core::at(last, 1), core::at(last, 2)};
        core::at(out->last_light, i) = core::at(last, 3);
    }
    out->frames = static_cast<uint32_t>(frames);
    std::vector<uint8_t> counters;
    if (state.memory.read_buffer(own.counters, 0, sizeof(uint32_t), &counters) && counters.size() >= sizeof(uint32_t)) {
        std::memcpy(&out->not_finite, counters.data(), sizeof(uint32_t));
    }
    return true;
}

bool read_restir_primary(Backend& state, RestirPrimaryReadback* out)
{
    *out = RestirPrimaryReadback{};
    RestirState& own = restir_state();
    const DeviceBuffer& shared = core::at(own.layers, 0).shared;
    const auto width = static_cast<uint32_t>(core::at(own.primary_view.rect, 2));
    const auto height = static_cast<uint32_t>(core::at(own.primary_view.rect, 3));
    if (shared.buffer == VK_NULL_HANDLE || core::at(own.primary_view.address, 0) == 0 || width == 0 || height == 0 ||
        !finish_work(state)) {
        return false;
    }
    const std::size_t pixels = static_cast<std::size_t>(width) * height;
    constexpr std::size_t kRowFloats = kSharedSurfaceBytes / sizeof(float);
    constexpr std::size_t kAlbedoRow = 3; // (at, normal, triangle normal, albedo + kind, F0)
    std::vector<uint8_t> bytes;
    if (!state.memory.read_buffer(shared, 0, pixels * kSharedSurfaceBytes, &bytes) ||
        bytes.size() < pixels * kSharedSurfaceBytes) {
        return false;
    }
    out->width = width;
    out->height = height;
    constexpr std::size_t kMaterialFloat = (4 * 4) + 3; // (the F0 row's w)
    out->albedo_kind.resize(pixels);
    out->material.resize(pixels);
    for (std::size_t i = 0; i < pixels; ++i) {
        std::memcpy(core::at(out->albedo_kind, i).data(),
                    &core::at(bytes, ((i * kRowFloats) + (kAlbedoRow * 4)) * sizeof(float)), 4 * sizeof(float));
        std::memcpy(&core::at(out->material, i), &core::at(bytes, ((i * kRowFloats) + kMaterialFloat) * sizeof(float)),
                    sizeof(float));
    }
    return true;
}

RestirStats restir_stats()
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    const RestirState& own = restir_state();
    return RestirStats{.passes = own.passes,
                       .lighting = own.lit_view,
                       .listed = static_cast<uint32_t>(own.triangle_powers.size()),
                       .candidates = own.candidates,
                       .lamps = own.lamp_count,
                       .lists = own.lists,
                       .list_ready = own.list_now >= 0,
                       .gpu_ms = own.last_ms,
                       .gpu_width = own.timed_width,
                       .gpu_height = own.timed_height};
}

bool restir_lit_view(const Backend& /*state*/) { return restir_state().lit_view; }

namespace {
constexpr uint64_t kReportPrimary = 0x52450006U; // (round RR4)

// (round PERF6) Whether the frame's counts are kept (frame_profile on): read back with the pass's time.
bool counting_frame(Backend& state, RestirState& own, bool check)
{
    return !check && frame_profile::on() && ensure_timing(state, own) &&
           ensure_buffer(state, &own.timing.counts, kTimingSlots * kCountersBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                         BufferPlace::kReadBack);
}

// The view's rectangle inside an image of its target's size.
std::array<uint32_t, 4> rect_inside(const rt::ViewDrawn& view, const Image* sized)
{
    std::array<uint32_t, 4> rect = view.rect;
    if (sized != nullptr) {
        const Extent extent{.width = sized->extent.width, .height = sized->extent.height};
        core::at(rect, 0) = std::min(core::at(rect, 0), extent.width);
        core::at(rect, 1) = std::min(core::at(rect, 1), extent.height);
        core::at(rect, 2) = std::min(core::at(rect, 2), extent.width - core::at(rect, 0));
        core::at(rect, 3) = std::min(core::at(rect, 3), extent.height - core::at(rect, 1));
    }
    return rect;
}

// (round U1 LAYERS - the skater's temporal reuse) The view's motion, where a draw wrote it this frame at the inputs' size
// (layer 0's surfaces: the prepass's draws write it - vulkan_motion.h); null: none.
Image* view_motion(Backend& state, const SurfaceInputs* inputs, bool check)
{
    const MotionVectors& motion = state.motion;
    return !check && inputs != nullptr && motion.active && motion.frame == state.frame &&
                   motion.image.image != VK_NULL_HANDLE && motion.image.extent.width == inputs->depth->extent.width &&
                   motion.image.extent.height == inputs->depth->extent.height
               ? &state.motion.image
               : nullptr;
}

// (round RR4 - vulkan_restir_di.h view_primary_surfaces) The view's primary surfaces found - once: a second call for the
// same view in the same frame finds them made. Each layer the view has (layer 0: a view lit per surface, or the check's;
// layer 1: its front layer) gets its rows from the primary pass, recorded here; the camera this view was found with
// becomes the next one's "before". False: none (no ray tracing, no scene, no inputs, or the pass couldn't be made).
bool find_primary_surfaces(Backend& state, RestirState& own, const rt::ViewDrawn& view, bool check)
{
    PrimaryView& found = own.primary_view;
    const uint64_t serial = state.frames.serial();
    Matrix to_world{};
    if (!pixel_to_world(view, &to_world)) {
        return false;
    }
    const std::array<float, 16> columns = column_major(to_world);
    if (found.serial == serial && found.check == check && found.asked == view.rect && found.eye == view.camera.position &&
        found.to_world == columns) {
        return true;
    }
    found = PrimaryView{};
    LayerOne one;
    const bool layer_one = !check && front_layer_one(state, &one);
    const SurfaceInputs* const inputs = check ? nullptr : surface_inputs(state);
    const bool layer_zero = check || (inputs != nullptr && inputs->depth != nullptr && inputs->lamps != nullptr);
    if (own.failed || (!layer_zero && !layer_one) || !ray_tracing_running(state) || rt::ray_tracing() == nullptr) {
        return false;
    }
    const SceneView scene = current_scene(state);
    if (scene.tlas == VK_NULL_HANDLE || scene.geometry == VK_NULL_HANDLE || scene.instances_address == 0 ||
        !state.materials.ready() || state.materials.descriptor_set() == VK_NULL_HANDLE) {
        return false;
    }
    std::string error;
    if (!ensure_primary_pipeline(state, check, &error)) {
        own.failed = true;
        if (first_report(state, kReportPrimary)) {
            get_log("restir: the primary surfaces' pass couldn't be made (%s) - nothing lit by rays", error.c_str());
        }
        return false;
    }
    if (own.material_layout != state.materials.layout()) {
        return false;
    }
    const Image* const sized = inputs != nullptr ? inputs->depth : (layer_one ? one.inputs.depth : nullptr);
    const std::array<uint32_t, 4> rect = rect_inside(view, sized);
    const uint32_t width = core::at(rect, 2);
    const uint32_t height = core::at(rect, 3);
    if (width == 0 || height == 0) {
        return false;
    }
    const std::size_t pixels = static_cast<std::size_t>(width) * height;
    const VkBufferUsageFlags storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                       VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    const std::array<bool, 2> has{layer_zero, layer_one};
    std::array<LayerTiles, 2> tiles{};
    bool made = ensure_buffer(state, &own.counters, kCountersBytes, storage, BufferPlace::kDevice) &&
                (!layer_zero || all_tiles(state, width, height, &core::at(tiles, 0)));
    if (layer_one) {
        core::at(tiles, 1) = one.tiles;
    }
    for (std::size_t k = 0; k < own.layers.size() && made; ++k) {
        if (core::at(has, k)) {
            made = ensure_buffer(state, &core::at(own.layers, k).shared, pixels * kSharedSurfaceBytes,
                                 storage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, BufferPlace::kDevice);
        }
    }
    if (!made) {
        if (first_report(state, kReportBuffers)) {
            get_log("restir: the primary surfaces (%ux%u) couldn't be made - nothing lit by rays", width, height);
        }
        return false;
    }
    const bool counting = counting_frame(state, own, check);
    Image* const motion_image = view_motion(state, inputs, check);

    // the camera before this one: the last view found
    own.prev_to_pixel = own.now_to_pixel;
    own.prev_to_world = own.now_to_world;
    own.prev_eye = own.now_eye;
    own.prev_forward = own.now_forward;
    Matrix to_pixel{};
    if (invert(to_world, &to_pixel)) {
        own.now_to_pixel = column_major(to_pixel);
    }
    own.now_to_world = columns;
    own.now_eye = view.camera.position;
    // (the view's forward: its matrix's third column - a point's depth in the view, the clip w the motion's draws wrote)
    for (std::size_t axis = 0; axis < 3; ++axis) {
        core::at(own.now_forward, axis) = core::at(core::at(view.camera.view, axis), 2);
    }

    RestirBlock block;
    block.to_world = columns;
    block.prev_to_pixel = own.prev_to_pixel;
    block.prev_to_world = own.prev_to_world;
    block.eye = {core::at(view.camera.position, 0), core::at(view.camera.position, 1), core::at(view.camera.position, 2),
                 rt::frame_pre_exposure()};
    block.prev_eye = {core::at(own.prev_eye, 0), core::at(own.prev_eye, 1), core::at(own.prev_eye, 2), 0.0F};
    block.rect = {static_cast<int32_t>(core::at(rect, 0)), static_cast<int32_t>(core::at(rect, 1)),
                  static_cast<int32_t>(width), static_cast<int32_t>(height)};
    // (round BAKEALB - ray cones: the raster's level bias and anisotropy, as vulkan_draws.cpp samples the game's textures)
    block.cone = {upscale_texture_lod_bias(),
                  static_cast<float>(std::max(1, graphics_options::device_anisotropy(
                                                     graphics_options::get_pull().anisotropy, state.sampler_limits.anisotropy,
                                                     static_cast<uint32_t>(state.sampler_limits.max_anisotropy)))),
                  // (round SKIN - rt_coverage.h) the seed of a blended surface's threshold at a pixel ((round RR2) -1: a half)
                  check ? -1.0F : rt::coverage_seed(serial, state.motion.active && state.motion.resolve),
                  // (round NEARRAY) 1: the camera rays start near the depth's surface (0: at the eye - the comparison)
                  rt::dev::on(rt::dev::Key::kPrimaryNear) ? 1.0F : 0.0F};
    block.instances = {static_cast<uint32_t>(scene.instances_address & 0xFFFFFFFFULL),
                       static_cast<uint32_t>(scene.instances_address >> 32U), scene.instances, 0U};

    VkCommandBuffer commands = outside_pass(state);
    if (counting) {
        // (the frame's counts start here: this pass's - the camera rays' candidates - are the first of them)
        vkCmdFillBuffer(commands, own.counters.buffer, 4 * sizeof(uint32_t), kDiCounts * sizeof(uint32_t), 0);
    }
    barrier(commands,
            VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
            VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
    std::vector<Image*> images_used;
    const std::array<const SurfaceInputs*, 2> layer_inputs_of{inputs, layer_one ? &one.inputs : nullptr};
    for (const SurfaceInputs* layer_inputs : layer_inputs_of) {
        if (layer_inputs != nullptr) {
            images_used.push_back(layer_inputs->depth);
        }
    }
    // (the view's motion where it has one; else - and for layer 1 - the layer's lamps input in its place: an image of
    // its format, never read - prev_forward.w 0)
    for (std::size_t k = 0; k < layer_inputs_of.size(); ++k) {
        const SurfaceInputs* const layer_inputs = core::at(layer_inputs_of, k);
        if (layer_inputs != nullptr && layer_inputs->lamps != nullptr && (k != 0 || motion_image == nullptr)) {
            images_used.push_back(layer_inputs->lamps);
        }
    }
    if (motion_image != nullptr) {
        images_used.push_back(motion_image);
    }
    for (Image* image : images_used) {
        Memory::transition(commands, image, VK_IMAGE_LAYOUT_GENERAL, true);
    }
    const VkWriteDescriptorSetAccelerationStructureKHR scene_info{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .pNext = nullptr,
        .accelerationStructureCount = 1,
        .pAccelerationStructures = &scene.tlas};
    const VkDescriptorSet material_set = state.materials.descriptor_set();
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, kMaterialSet, 1, &material_set, 0, nullptr);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, core::at(own.primary, check ? 1U : 0U));
    for (std::size_t k = 0; k < own.layers.size(); ++k) {
        if (!core::at(has, k)) {
            continue;
        }
        const SurfaceInputs* const layer_inputs = core::at(layer_inputs_of, k);
        const VkBufferDeviceAddressInfo address_info{.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
                                                     .pNext = nullptr,
                                                     .buffer = core::at(own.layers, k).shared.buffer};
        const VkDeviceAddress address = vkGetBufferDeviceAddress(state.context.device(), &address_info);
        RestirBlock layer_block = block;
        layer_block.counts = {0U, 0U, 0U, (k == 1 ? kFlagLayerDepth : 0U) | (counting && k == 0 ? kFlagCount : 0U)};
        layer_block.tiles = {static_cast<uint32_t>(core::at(tiles, k).address & 0xFFFFFFFFULL),
                             static_cast<uint32_t>(core::at(tiles, k).address >> 32U), static_cast<uint32_t>(k), 0U};
        core::at(layer_block.prev_forward, 3) = k == 0 && motion_image != nullptr ? 1.0F : 0.0F;
        layer_block.shared = {static_cast<uint32_t>(address & 0xFFFFFFFFULL), static_cast<uint32_t>(address >> 32U), 1U, 0U};
        std::array<uint8_t, sizeof(RestirBlock)> block_bytes{};
        std::memcpy(block_bytes.data(), &layer_block, sizeof(layer_block));
        const std::optional<RingSpan> block_span = state.ring.copy(block_bytes, kUniformAlignment);
        if (!block_span) {
            state.bound = BoundState{};
            return false;
        }
        // what the pass reads: the scene and its tables, its block, the layer's depth and the view's motion (the game's),
        // the counters
        const VkDescriptorBufferInfo geometry_info{.buffer = scene.geometry, .offset = 0, .range = scene.geometry_bytes};
        const VkDescriptorBufferInfo block_info{
            .buffer = block_span->buffer, .offset = block_span->offset, .range = sizeof(RestirBlock)};
        const VkDescriptorBufferInfo counters_info{.buffer = own.counters.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
        std::array<VkDescriptorImageInfo, 2> image_infos{};
        std::vector<VkWriteDescriptorSet> writes;
        const auto add = [&writes](uint32_t binding, VkDescriptorType type, const VkDescriptorBufferInfo* buffer,
                                   const VkDescriptorImageInfo* image, const void* next) {
            VkWriteDescriptorSet one_write{};
            one_write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            one_write.pNext = next;
            one_write.dstBinding = binding;
            one_write.descriptorCount = 1;
            one_write.descriptorType = type;
            one_write.pBufferInfo = buffer;
            one_write.pImageInfo = image;
            writes.push_back(one_write);
        };
        add(kBindingScene, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, nullptr, nullptr, &scene_info);
        add(kBindingGeometry, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &geometry_info, nullptr, nullptr);
        add(kBindingBlock, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &block_info, nullptr, nullptr);
        add(kBindingCounters, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &counters_info, nullptr, nullptr);
        if (layer_inputs != nullptr) {
            core::at(image_infos, 0) = {.sampler = VK_NULL_HANDLE, .imageView = layer_inputs->depth->view,
                                        .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
            core::at(image_infos, 1) = {.sampler = VK_NULL_HANDLE,
                                        .imageView = k == 0 && motion_image != nullptr ? motion_image->view
                                                                                       : layer_inputs->lamps->view,
                                        .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
            add(kBindingDepth, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, nullptr, &core::at(image_infos, 0), nullptr);
            add(kBindingMotion, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, nullptr, &core::at(image_infos, 1), nullptr);
        }
        vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, 0,
                                  static_cast<uint32_t>(writes.size()), writes.data());
        {
            // (round PERF6) the primary surfaces in their own pass (the camera rays)
            const FrameStep step(state.frames, commands, gpu_markers::section::of_layer(gpu_markers::section::kDiPrimary, k));
            dispatch_layer(commands, core::at(tiles, k));
        }
        core::at(found.address, k) = address;
    }
    barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
    state.bound = BoundState{};
    for (Image* image : images_used) {
        image->used = serial;
    }
    found.serial = serial;
    found.check = check;
    found.asked = view.rect;
    found.eye = view.camera.position;
    found.to_world = columns;
    found.rect = block.rect;
    if (++own.primary_passes == 1) {
        get_log("restir: the view's primary surfaces found once a frame - %ux%u, read by every pass that needs the surface "
                "under a pixel",
                width, height);
    }
    return true;
}
} // namespace

SharedPrimary view_primary_surfaces(Backend& state, const rt::ViewDrawn& view, uint32_t layer, bool check)
{
    RestirState& own = restir_state();
    if (!find_primary_surfaces(state, own, view, check) || core::at(own.primary_view.address, layer) == 0) {
        return SharedPrimary{};
    }
    const PrimaryView& found = own.primary_view;
    return SharedPrimary{.address = core::at(found.address, layer),
                         .serial = found.serial,
                         .rect = found.rect,
                         .to_world = found.to_world,
                         .eye = found.eye,
                         .check = found.check};
}

uint64_t view_primary_passes() { return restir_state().primary_passes; }

bool record_restir_di_pass(Backend& state, const rt::ViewDrawn& view)
{
    RestirState& own = restir_state();
    own.lit_view = false;
    const bool check = own.overrides.on;
    // (round RETHINK0 - rt_dev.h restart) an experiment's fresh start: the frames after it the same on every run
    if (const float asked = rt::dev::value(rt::dev::Key::kRestart); !check && asked != own.dev_restart) {
        own.dev_restart = asked;
        restart_light_sequence_locked(state);
    }
    // (round U1 LAYERS) the layers it lights: layer 0 where the direct light is ReSTIR's (else the lamps pass lights the
    // opaque surfaces - tier B), layer 1 wherever the view has one (vulkan_front_layer.h - ReSTIR is its only light)
    LayerOne one;
    const bool layer_one = !check && front_layer_one(state, &one);
    const bool layer_zero = check || wanted(state);
    if (!layer_one) {
        core::at(own.layers, 1).history = false;
    }
    if (own.failed || (!layer_zero && !layer_one) || !ray_tracing_running(state) || rt::ray_tracing() == nullptr) {
        return false;
    }
    const SceneView scene = current_scene(state);
    if (scene.tlas == VK_NULL_HANDLE || scene.geometry == VK_NULL_HANDLE || scene.instances_address == 0 ||
        !state.materials.ready() || state.materials.descriptor_set() == VK_NULL_HANDLE) {
        return false;
    }
    std::string error;
    if (!ensure_pipelines(state, check, &error)) {
        own.failed = true;
        if (first_report(state, kReportPipeline)) {
            get_log("restir: the passes couldn't be made (%s) - the lamps pass lights the lamps", error.c_str());
        }
        return false;
    }
    if (own.material_layout != state.materials.layout()) {
        return false;
    }
    // (round RR4) the view's primary surfaces - found by whichever pass asked first this frame (the sun's, by day)
    if (!find_primary_surfaces(state, own, view, check)) {
        return false;
    }
    const PrimaryView& primary = own.primary_view;
    if ((layer_zero && core::at(primary.address, 0) == 0) || (layer_one && core::at(primary.address, 1) == 0)) {
        return false;
    }
    // the view's rectangle and its images (each layer's inputs: layer 0's the view's, layer 1's the front layer's)
    const SurfaceInputs* const inputs = check || !layer_zero ? nullptr : surface_inputs(state);
    if (layer_zero && !check &&
        (inputs == nullptr || inputs->depth == nullptr || inputs->lamps == nullptr || inputs->lamps_on == nullptr ||
         inputs->specular == nullptr)) {
        return false;
    }
    const std::array<uint32_t, 4> rect =
        rect_inside(view, inputs != nullptr ? inputs->lamps : (layer_one ? one.inputs.lamps : nullptr));
    if (primary.rect != std::array<int32_t, 4>{static_cast<int32_t>(core::at(rect, 0)), static_cast<int32_t>(core::at(rect, 1)),
                                               static_cast<int32_t>(core::at(rect, 2)), static_cast<int32_t>(core::at(rect, 3))}) {
        return false; // (the inputs' images are all the target's size: never)
    }
    const uint32_t width = core::at(rect, 2);
    const uint32_t height = core::at(rect, 3);
    Matrix to_world{};
    if (width == 0 || height == 0 || !pixel_to_world(view, &to_world)) {
        return false;
    }
    Matrix to_pixel{};
    const bool invertible = invert(to_world, &to_pixel);

    // the lighting: the game's (lamps kept in their places while they switch), or the check's
    SceneLighting lighting;
    if (check) {
        lighting.lamps = rt::path::analytic_lamps(own.overrides.lamps, own.overrides.lamps_surfaced);
        lighting.store_emission = rt::store_emission(); // (the world's emission as the game's frame reads it)
    } else {
        lighting = scene_lighting(false, true);
    }
    VkCommandBuffer commands = outside_pass(state);
    if (!keep_local_lights(state, own, commands, scene, lighting)) {
        return false;
    }
    // (no lamp on and nothing emitting - by day: the inputs were begun with no lamps; nothing to trace. (Round U1 LAYERS)
    // The primary surfaces are still found: they are ReSTIR GI's too, and where the view's motion puts each point.)
    const bool lights = check || own.power > 0.0;
    if (lights) {
        // (round VEIL) the presampled pool made each frame ReSTIR DI runs, as its grid is: the forward pass's see-through
        // fragments take their local lights from them whether or not ReSTIR GI runs (GI then finds it made this frame)
        static_cast<void>(keep_light_pool(state, own, commands, scene,
                                          core::at(own.emitters, static_cast<std::size_t>(std::max(own.list_now, 0)))));
    }
    // the per-pixel buffers (a new size: no history)
    const std::size_t pixels = static_cast<std::size_t>(width) * height;
    const VkBufferUsageFlags storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                       VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (own.width != width || own.height != height) {
        for (DiLayer& layer : own.layers) {
            layer.history = false;
        }
        own.width = width;
        own.height = height;
        own.restart = true;
    }
    bool made = ensure_buffer(state, &own.counters, kCountersBytes, storage, BufferPlace::kDevice) &&
                (!check || ensure_buffer(state, &own.sums, pixels * 2 * 16, storage, BufferPlace::kDevice)) &&
                ensure_buffer(state, &own.bounds, std::max<VkDeviceSize>(own.entries, 1) * kRecordStride * 16, storage,
                              BufferPlace::kDevice) &&
                ensure_buffer(state, &own.cells,
                              static_cast<VkDeviceSize>(kGridAcross) * kGridUp * kGridAcross * kGridSlots * 2 * sizeof(uint32_t),
                              storage, BufferPlace::kDevice) &&
                // (round DO: read by the list's other readers through its address - its header, then the picks)
                // (round PERF3: two header picks, and a state word a cell after the picks - kGridStateWord)
                ensure_buffer(state, &own.grid_picks,
                              ((static_cast<VkDeviceSize>(kGridStateWord) + kGridCells) * 4 * sizeof(uint32_t)),
                              storage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, BufferPlace::kDevice);
    // (round LD5) the visible lights: emptied when made, when the entries change names and when the history is forgotten
    if (made && own.visible.buffer == VK_NULL_HANDLE) {
        own.visible_empty = false;
    }
    made = made && ensure_buffer(state, &own.visible, static_cast<VkDeviceSize>(kGridCells) * kVisibleStride * sizeof(uint32_t),
                                 storage, BufferPlace::kDevice);
    const std::array<bool, 2> lit{layer_zero, layer_one};
    for (std::size_t k = 0; k < own.layers.size() && made; ++k) {
        if (!core::at(lit, k)) {
            continue;
        }
        DiLayer& layer = core::at(own.layers, k);
        // (round BUDGET: a reservoir two words - the second its sample's emission)
        made = ensure_buffer(state, &layer.reservoirs_a, pixels * 32, storage, BufferPlace::kDevice) &&
               ensure_buffer(state, &layer.reservoirs_b, pixels * 32, storage, BufferPlace::kDevice);
        for (std::size_t h = 0; h < 2 && made; ++h) {
            made = ensure_buffer(state, &core::at(layer.at, h), pixels * 16, storage, BufferPlace::kDevice) &&
                   ensure_buffer(state, &core::at(layer.more, h), pixels * 16, storage, BufferPlace::kDevice);
        }
    }
    // (round U1 LAYERS) the layers' tile lists: layer 0 every tile of the view, layer 1 the front layer's
    std::array<LayerTiles, 2> tiles{};
    made = made && (!layer_zero || all_tiles(state, width, height, &core::at(tiles, 0)));
    if (layer_one) {
        core::at(tiles, 1) = one.tiles;
    }
    // (round SUBPIX) the emitters' splat - Ray Reconstruction's view, its draws splitting their small emitters (the
    // fragment barycentrics: ff_shaders.cpp emission_kept), the list in use
    const bool splatting = made && lights && !check && inputs != nullptr && ray_reconstruction_active() &&
                           state.context.fragment_barycentrics_enabled() && own.list_now >= 0 &&
                           !own.triangle_powers.empty() &&
                           ensure_buffer(state, &own.splat, pixels * 4 * sizeof(uint32_t), storage, BufferPlace::kDevice);
    if (!made) {
        if (first_report(state, kReportBuffers)) {
            get_log("restir: the reservoirs (%ux%u) couldn't be made - the lamps pass lights the lamps", width, height);
        }
        for (DiLayer& layer : own.layers) {
            layer.history = false;
        }
        return false;
    }

    // (round PERF6) the frame's counts with frame_profile on, read back with the pass's time
    const bool counting = counting_frame(state, own, check);
    Image* const motion_image = view_motion(state, inputs, check);

    // the block (each layer's from it)
    ++own.frames;
    const std::size_t now = own.frames & 1U;
    const std::size_t before = now ^ 1U;
    RestirBlock block;
    block.to_world = column_major(to_world);
    block.prev_to_pixel = own.prev_to_pixel;
    block.prev_to_world = own.prev_to_world;
    block.eye = {core::at(view.camera.position, 0), core::at(view.camera.position, 1), core::at(view.camera.position, 2),
                 rt::frame_pre_exposure()};
    block.prev_eye = {core::at(own.prev_eye, 0), core::at(own.prev_eye, 1), core::at(own.prev_eye, 2), 0.0F};
    block.rect = {static_cast<int32_t>(core::at(rect, 0)), static_cast<int32_t>(core::at(rect, 1)),
                  static_cast<int32_t>(width), static_cast<int32_t>(height)};
    // (round RETHINK0 - the game's passes: an experiment's numbers, rt_dev.h; without one each is the pass's own)
    namespace dev = rt::dev;
    const uint32_t candidates = check ? (own.overrides.candidates > 0 ? own.overrides.candidates : kInitialCandidates)
                                      : std::clamp(dev::count(dev::Key::kDiCandidates, kInitialCandidates), 1U, 64U);
    const uint32_t spatial_asked = check ? (own.overrides.spatial != 0xFFU ? own.overrides.spatial : kSpatialNeighbours)
                                   : dev::count(dev::Key::kDiSpatial, kSpatialNeighbours);
    const uint32_t seed = check ? own.overrides.seed : 0x2545F491U;
    // (round PICKS) the independent samples a pixel (0: the reuse), and the candidates each draws from the visible lights' table
    const uint32_t samples_usual = ray_reconstruction_active() ? kReconstructedSamples : kIndependentSamples;
    const uint32_t samples = std::min(check ? own.overrides.samples : dev::count(dev::Key::kDiSamples, samples_usual),
                                      kMostIndependentSamples);
    const uint32_t guided_usual = samples > 0 ? candidates / 2 : kGuidedCandidates;
    const uint32_t guided = check ? guided_usual : dev::count(dev::Key::kDiGuided, guided_usual);
    // (round RR1) a layer's history by what cleans its light after this pass (restir_di_history) - each layer's below
    const auto history_cap = [&state, check](std::size_t layer) {
        return check ? kHistoryCap
                     : std::max(dev::count(dev::Key::kDiHistory,
                                           restir_di_history(denoiser_takes_view(state, static_cast<uint32_t>(layer)))),
                                1U);
    };
    const uint32_t spatial = samples > 0 ? 0U : spatial_asked;
    block.params = {candidates, std::min(spatial, kMostSpatial), history_cap(0) * candidates, seed};
    block.tune = {kSpatialRadius, kNormalAgreement, kPlaneShare, static_cast<float>(guided)};
    block.force = {own.overrides.roughness, own.overrides.f0, own.overrides.albedo_scale,
                   // (round DICE - rt_dev.h di_real_odds: below 0 the shared picks as before it, the proof's other side)
                   static_cast<float>(samples) * (check || dev::on(dev::Key::kDiRealOdds) ? 1.0F : -1.0F)};
    // (round BAKEALB - ray cones: the raster's level bias and anisotropy, as vulkan_draws.cpp samples the game's textures)
    block.cone = {upscale_texture_lod_bias(),
                  static_cast<float>(std::max(1, graphics_options::device_anisotropy(
                                                     graphics_options::get_pull().anisotropy, state.sampler_limits.anisotropy,
                                                     static_cast<uint32_t>(state.sampler_limits.max_anisotropy)))),
                  // (round SKIN - rt_coverage.h) the seed of a blended surface's threshold at a pixel ((round RR2) -1: a half)
                  check ? -1.0F : rt::coverage_seed(state.frames.serial(), state.motion.active && state.motion.resolve), 0.0F};
    block.instances = {static_cast<uint32_t>(scene.instances_address & 0xFFFFFFFFULL),
                       static_cast<uint32_t>(scene.instances_address >> 32U), scene.instances, 0U};
    block.list = {kListCapacity, 0U, 0U, 0U};
    // (round PT4c) the light grid round the camera, its corner on a cell's boundary (cells keep their place in the world
    // while the camera moves within one)
    const bool grid = lights && (check ? own.overrides.grid : dev::on(dev::Key::kDiGrid)) && own.entries > 0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const uint32_t across = axis == 1 ? kGridUp : kGridAcross;
        const float corner = std::floor(core::at(view.camera.position, axis) / kGridSide) - static_cast<float>(across / 2);
        core::at(block.grid, axis) = corner * kGridSide;
        // (round PERF3) the cells by their place in the world: an axis's index is the world cell's modulo the cells
        // across - the corner's cell modulo them is the shift (light_grid_slot)
        const auto wrapped = static_cast<int64_t>(corner) % static_cast<int64_t>(across);
        core::at(block.grid_shift, axis) = static_cast<uint32_t>(wrapped < 0 ? wrapped + across : wrapped);
    }
    core::at(block.list, 2) = check ? 1U : 0U; // (round PERF3: the check makes every cell)
    core::at(block.grid, 3) = kGridSide;
    block.grid_cells = {kGridAcross, kGridUp, kGridAcross, grid ? kGridSlots : 0U};
    block.prev_forward = {core::at(own.prev_forward, 0), core::at(own.prev_forward, 1), core::at(own.prev_forward, 2), 0.0F};

    // the passes
    const bool timed = ensure_timing(state, own);
    const auto slot = static_cast<uint32_t>(own.passes % kTimingSlots);
    if (timed) {
        collect_timing(state, own, slot, check);
        vkCmdResetQueryPool(commands, own.timing.pool, slot * 2, 2);
        vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, own.timing.pool, slot * 2);
    }
    if (own.restart) {
        if (check) {
            vkCmdFillBuffer(commands, own.sums.buffer, 0, VK_WHOLE_SIZE, 0);
        }
        vkCmdFillBuffer(commands, own.counters.buffer, 0, VK_WHOLE_SIZE, 0);
        own.restart = false;
    }
    if (!check && rt::dev::on(rt::dev::Key::kRayProbe)) { // (round RETHINK0: the ray test pass's counts, each frame's own)
        vkCmdFillBuffer(commands, own.counters.buffer, sizeof(uint32_t), 3 * sizeof(uint32_t), 0);
    }
    if (splatting) {
        vkCmdFillBuffer(commands, own.splat.buffer, 0, VK_WHOLE_SIZE, 0); // (round SUBPIX)
    }
    if (!own.visible_empty || own.visible_layout != own.layout_key) {
        vkCmdFillBuffer(commands, own.visible.buffer, 0, VK_WHOLE_SIZE, 0); // (round LD5)
        own.visible_empty = true;
        own.visible_layout = own.layout_key;
    }
    if (layer_one) {
        // (round U1 LAYERS) layer 1's surfaces this frame none but its tiles' (the passes run over those alone; a
        // neighbour or a history pixel in another tile is no surface - not an older frame's)
        vkCmdFillBuffer(commands, core::at(core::at(own.layers, 1).at, now).buffer, 0, VK_WHOLE_SIZE, 0);
    }
    barrier(commands,
            VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
            VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
    std::vector<Image*> images_used;
    const std::array<const SurfaceInputs*, 2> layer_inputs_of{inputs, layer_one ? &one.inputs : nullptr};
    for (const SurfaceInputs* layer_inputs : layer_inputs_of) {
        if (layer_inputs != nullptr) {
            for (Image* image : {layer_inputs->depth, layer_inputs->lamps, layer_inputs->lamps_on, layer_inputs->specular}) {
                images_used.push_back(image);
            }
        }
    }
    if (motion_image != nullptr) {
        images_used.push_back(motion_image);
    }
    for (Image* image : images_used) {
        Memory::transition(commands, image, VK_IMAGE_LAYOUT_GENERAL, true);
    }
    const VkWriteDescriptorSetAccelerationStructureKHR scene_info{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .pNext = nullptr,
        .accelerationStructureCount = 1,
        .pAccelerationStructures = &scene.tlas};
    const auto whole = [](const DeviceBuffer& buffer) {
        return VkDescriptorBufferInfo{.buffer = buffer.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
    };
    const DeviceBuffer& list = core::at(own.emitters, static_cast<std::size_t>(std::max(own.list_now, 0)));
    const VkDescriptorSet material_set = state.materials.descriptor_set();
    const std::size_t variant = check ? 1U : 0U;
    const VkDescriptorBufferInfo splat_info = whole(own.splat);
    // A layer's bindings pushed (its block, buffers and images).
    const auto bind = [&](const RingSpan& block_span, const DiLayer& layer, const SurfaceInputs* layer_inputs, bool motion) {
        const std::array<VkDescriptorBufferInfo, 18> buffers{
            VkDescriptorBufferInfo{.buffer = scene.geometry, .offset = 0, .range = scene.geometry_bytes},
            VkDescriptorBufferInfo{.buffer = block_span.buffer, .offset = block_span.offset, .range = sizeof(RestirBlock)},
            whole(own.lights),
            whole(list),
            whole(own.lamps),
            whole(layer.reservoirs_a),
            whole(layer.reservoirs_b),
            whole(core::at(layer.at, now)),
            whole(core::at(layer.more, now)),
            whole(core::at(layer.at, before)),
            whole(core::at(layer.more, before)),
            whole(check ? own.sums : own.counters),
            whole(own.counters),
            whole(own.bounds),
            whole(own.cells),
            whole(own.grid_picks),
            whole(own.visible),
            whole(own.pieces)};
        constexpr std::array<uint32_t, 18> kBufferBindings{kBindingGeometry,    kBindingBlock,      kBindingLights,
                                                           kBindingEmitters,    kBindingLamps,      kBindingReservoirsA,
                                                           kBindingReservoirsB, kBindingNowAt,      kBindingNowMore,
                                                           kBindingBeforeAt,    kBindingBeforeMore, kBindingSums,
                                                           kBindingCounters,    kBindingBounds,     kBindingCells,
                                                           kBindingGridPicks,   kBindingVisible,    kBindingPieces};
        std::array<VkDescriptorImageInfo, 5> images{};
        if (layer_inputs != nullptr) {
            const auto info = [](const Image* image) {
                return VkDescriptorImageInfo{.sampler = VK_NULL_HANDLE, .imageView = image->view,
                                             .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
            };
            // (no motion: the lamps input in its place - an image of its format, never read: prev_forward.w 0)
            images = {info(layer_inputs->depth), info(layer_inputs->lamps), info(layer_inputs->lamps_on),
                      info(layer_inputs->specular), info(motion && motion_image != nullptr ? motion_image : layer_inputs->lamps)};
        }
        std::vector<VkWriteDescriptorSet> writes;
        const auto add = [&writes](uint32_t binding, VkDescriptorType type, const VkDescriptorBufferInfo* buffer,
                                   const VkDescriptorImageInfo* image, const void* next) {
            VkWriteDescriptorSet one_write{};
            one_write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            one_write.pNext = next;
            one_write.dstBinding = binding;
            one_write.descriptorCount = 1;
            one_write.descriptorType = type;
            one_write.pBufferInfo = buffer;
            one_write.pImageInfo = image;
            writes.push_back(one_write);
        };
        add(kBindingScene, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, nullptr, nullptr, &scene_info);
        if (splatting) {
            add(kBindingSplat, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &splat_info, nullptr, nullptr); // (round SUBPIX)
        }
        for (std::size_t k = 0; k < buffers.size(); ++k) {
            add(core::at(kBufferBindings, k),
                core::at(kBufferBindings, k) == kBindingBlock ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                              : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                &core::at(buffers, k), nullptr, nullptr);
        }
        if (layer_inputs != nullptr) {
            add(kBindingDepth, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, nullptr, &core::at(images, 0), nullptr);
            add(kBindingLampsOut, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, nullptr, &core::at(images, 1), nullptr);
            add(kBindingLampsOnOut, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, nullptr, &core::at(images, 2), nullptr);
            add(kBindingSpecularOut, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, nullptr, &core::at(images, 3), nullptr);
            add(kBindingMotion, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, nullptr, &core::at(images, 4), nullptr);
        }
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, kMaterialSet, 1, &material_set, 0,
                                nullptr);
        vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, 0,
                                  static_cast<uint32_t>(writes.size()), writes.data());
    };
    // (round RETHINK0) the experiments' pipelines (rt_dev.h): the spatial pass without its ray, the ray test pass
    VkPipeline spatial_pipeline = core::at(samples > 0 ? own.independent : own.spatial, variant); // (round ONEPASS)
    VkPipeline probe_pipeline = VK_NULL_HANDLE;
    if (!check) {
        std::string why;
        if (!dev::on(dev::Key::kDiShadeRay)) {
            VkPipeline& without = core::at(own.without_ray, samples > 0 ? 1U : 0U);
            if (without == VK_NULL_HANDLE) {
                if (const std::string source = source_without_ray(samples > 0); !source.empty()) {
                    without = make_compute(state.context.device(), own.layout, source, &why);
                }
            }
            spatial_pipeline = without != VK_NULL_HANDLE ? without : spatial_pipeline;
        }
        // (the test pass reads the reuse's reservoirs: the independent samples keep none)
        if (const uint32_t mode = std::min(dev::count(dev::Key::kRayProbe, 0), kProbeModes); mode != 0 && samples == 0) {
            VkPipeline& probe = core::at(own.probe, mode);
            if (probe == VK_NULL_HANDLE) {
                probe = make_compute(state.context.device(), own.layout, shader_source(Shader::kProbe, false, mode), &why);
                if (probe == VK_NULL_HANDLE) {
                    get_log("restir: the ray test pass (mode %u) couldn't be made: %s", mode, why.c_str());
                    dev::set(dev::Key::kRayProbe, 0.0F);
                }
            }
            probe_pipeline = probe;
        }
    }
    const auto step_barrier = [commands](bool last) {
        barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                last ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                last ? VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT
                     : VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    };
    if (lights && own.entries > 0) {
        // (round PT4c) the light grid: the entries' bounds - (round BUDGET) and their prepared records, which every pass
        // reads, grid or not -, then every cell's slots - once a frame, for both layers
        RestirBlock grid_block = block;
        grid_block.counts = {own.entries, own.lamp_count, static_cast<uint32_t>(own.frames), debug_flags(check)};
        std::array<uint8_t, sizeof(RestirBlock)> grid_bytes{};
        std::memcpy(grid_bytes.data(), &grid_block, sizeof(grid_block));
        const std::optional<RingSpan> grid_span = state.ring.copy(grid_bytes, kUniformAlignment);
        if (!grid_span) {
            return false;
        }
        bind(*grid_span, core::at(own.layers, layer_zero ? 0U : 1U), nullptr, false);
        const FrameStep step(state.frames, commands, gpu_markers::section::kDiGrid); // (round PF)
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.bounds_pass);
        vkCmdDispatch(commands, (own.entries + kScanGroup - 1) / kScanGroup, 1, 1);
        step_barrier(false);
        if (grid) {
            // (round NOISE2) one workgroup a cell
            static_assert(kGridCells <= kMostGroupsX);
            vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.cells_pass);
            vkCmdDispatch(commands, kGridCells, 1, 1);
            step_barrier(false);
            own.grid_serial = state.frames.serial(); // (round DO: the grid's picks this frame's, of this table)
            own.grid_table = own.table_key;
        }
    }
    bool history_used = false;
    for (std::size_t k = 0; k < own.layers.size(); ++k) {
        if (!core::at(lit, k)) {
            continue;
        }
        DiLayer& layer = core::at(own.layers, k);
        const SurfaceInputs* const layer_inputs = k == 0 ? inputs : &one.inputs;
        const bool history = samples == 0 && layer.history && invertible && layer.history_layout == own.layout_key &&
                             layer.history_check == check &&
                             (check ? own.overrides.temporal : dev::on(dev::Key::kDiTemporal));
        history_used = history_used || history;
        // (round FA - the debug views: layer 1 is the `front` term's)
        const uint32_t terms = k == 1 && (debug_terms() & debug_term::kFront) == 0U ? kFlagNoDiffuse | kFlagNoSpecular : 0U;
        const uint32_t flags = (history ? kFlagTemporal : 0U) | (spatial > 0 ? kFlagSpatial : 0U) |
                               (check && own.accumulate ? kFlagAccumulate : 0U) |
                               ((check ? own.overrides.permutation : dev::on(dev::Key::kDiPermute)) ? kFlagPermute : 0U) |
                               ((check ? own.overrides.boiling_filter : dev::on(dev::Key::kDiBoiling)) && samples == 0 ? kFlagBoiling : 0U) |
                               debug_flags(check) | terms | (counting && k == 0 ? kFlagCount : 0U) |
                               (k == 1 ? kFlagLayerDepth : 0U) |
                               ((check ? own.overrides.guide : dev::on(dev::Key::kDiGuide)) ? kFlagGuide : 0U) |
                               (!check && dev::on(dev::Key::kDiOwnPoints) ? kFlagOwnPoints : 0U) |
                               (!check && dev::on(dev::Key::kDiRayParallel) ? kFlagRayParallel : 0U) |
                               (!check && dev::on(dev::Key::kDiKeptEmission) ? kFlagKeptEmission : 0U) |
                               (!check && dev::on(dev::Key::kDiUnshadowed) ? kFlagUnshadowed : 0U) |
                               (!check && dev::count(dev::Key::kDiHidden, 0) == 1 ? kFlagHiddenEmptied : 0U) |
                               (!check && dev::count(dev::Key::kDiHidden, 0) == 2 ? kFlagHiddenReset : 0U);
        RestirBlock layer_block = block;
        layer_block.counts = {own.entries, own.lamp_count, static_cast<uint32_t>(own.frames), flags};
        // (each layer its own random sequences: a pixel's two layers draw apart)
        core::at(layer_block.params, 3) = seed ^ (k == 0 ? 0U : 0x4C415931U);
        core::at(layer_block.params, 2) = history_cap(k) * candidates; // (round RR1)
        layer_block.tiles = {static_cast<uint32_t>(core::at(tiles, k).address & 0xFFFFFFFFULL),
                             static_cast<uint32_t>(core::at(tiles, k).address >> 32U), static_cast<uint32_t>(k), 0U};
        core::at(layer_block.prev_forward, 3) = k == 0 && motion_image != nullptr ? 1.0F : 0.0F;
        const uint64_t shared_address = core::at(primary.address, k);
        layer_block.shared = {static_cast<uint32_t>(shared_address & 0xFFFFFFFFULL),
                              static_cast<uint32_t>(shared_address >> 32U), 1U, 0U};
        std::array<uint8_t, sizeof(RestirBlock)> block_bytes{};
        std::memcpy(block_bytes.data(), &layer_block, sizeof(layer_block));
        const std::optional<RingSpan> block_span = state.ring.copy(block_bytes, kUniformAlignment);
        if (!block_span) {
            return false;
        }
        bind(*block_span, layer, layer_inputs, k == 0);
        const LayerTiles& layer_tiles = core::at(tiles, k);
        // (round PERF6: the primary surfaces are found in their own pass - round RR4: the view's, find_primary_surfaces;
        // here the candidates and the reuse)
        if (lights) {
            if (samples == 0) {
                const FrameStep step(state.frames, commands,
                                     gpu_markers::section::of_layer(gpu_markers::section::kDiTemporal, k)); // (round PF)
                vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, core::at(own.temporal, variant));
                dispatch_layer(commands, layer_tiles);
                step_barrier(false);
            }
            {
                const FrameStep step(state.frames, commands,
                                     gpu_markers::section::of_layer(gpu_markers::section::kDiSpatial, k));
                vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, spatial_pipeline);
                dispatch_layer(commands, layer_tiles);
                step_barrier(true);
            }
            if (probe_pipeline != VK_NULL_HANDLE) { // (round RETHINK0: the ray test pass)
                const FrameStep step(state.frames, commands,
                                     gpu_markers::section::of_layer(gpu_markers::section::kDevProbe, k));
                vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, probe_pipeline);
                dispatch_layer(commands, layer_tiles);
                step_barrier(true);
            }
        }
        // this frame's surfaces and reservoirs are the next's history (where its reservoirs were made: lights to reuse)
        layer.history = lights && samples == 0; // (round ONEPASS: independent samples keep nothing)
        layer.history_layout = own.layout_key;
        layer.history_check = check;
        if (k == 0) {
            own.splat_rect = layer_block.rect;
            own.splat_block = *block_span;
        }
    }
    own.splat_serial = 0;
    if (splatting && layer_zero) {
        // (round SUBPIX) the listed emitters' small share splatted (kSplatBody); added into the transparency layer when the
        // view's transparencies are drawn (restir_splat_into_layer) - with layer 0's bindings (pushed last for it when
        // layer 1 isn't lit; again otherwise)
        if (layer_one) {
            bind(own.splat_block, core::at(own.layers, 0), inputs, true);
        }
        const FrameStep step(state.frames, commands, gpu_markers::section::kDiSpatial);
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.splat_pass);
        vkCmdDispatch(commands, (static_cast<uint32_t>(own.triangle_powers.size()) + kScanGroup - 1) / kScanGroup, 1, 1);
        barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        own.splat_serial = state.frames.serial();
        if (first_report(state, kReportSplat)) {
            get_log("restir: the listed emitters drawn over a few pixels or fewer splatted into Ray Reconstruction's "
                    "transparency layer (%zu listed; whole up to %.0f drawn pixels, none from %.0f)",
                    own.triangle_powers.size(), static_cast<double>(rt::kSplatWholeAtMost),
                    static_cast<double>(rt::kSplatNoneAtLeast));
        }
    } else if (!check && inputs != nullptr && ray_reconstruction_active() && !state.context.fragment_barycentrics_enabled() &&
               first_report(state, kReportSplat)) {
        get_log("restir: no fragment barycentrics on this device - small emitters are not splatted");
    }
    if (timed) {
        vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, own.timing.pool, (slot * 2) + 1);
        core::at(own.timing.pending, slot) = state.frames.serial();
        own.timed_width = width;
        own.timed_height = height;
    }
    if (timed && counting) { // (round PERF6: after the spatial pass's barrier)
        const VkBufferCopy region{.srcOffset = 0, .dstOffset = slot * kCountersBytes, .size = kCountersBytes};
        vkCmdCopyBuffer(commands, own.counters.buffer, own.timing.counts.buffer, 1, &region);
        barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                VK_ACCESS_HOST_READ_BIT);
        core::at(own.timing.counted, slot) = true;
        core::at(own.timing.facts, slot) = {.lists = own.lists,
                                            .tables = own.timing.tables,
                                            .scanning = own.scan_serial != 0,
                                            .history = history_used,
                                            .entries = own.entries};
    }
    state.bound = BoundState{};
    const uint64_t serial = state.frames.serial();
    for (Image* image : images_used) {
        image->used = serial;
    }
    // (round FLICK1 - rt_dev.h di_probe) the probe: layer 0's kept reservoirs in a window copied each frame of the series
    if (!check && layer_zero && lights && samples == 0) {
        constexpr uint64_t kProbeWait = 8;
        const float asked = dev::value(dev::Key::kDiProbe);
        if (own.dev_probe_frames != 0 && own.dev_probe_taken == own.dev_probe_frames) {
            if (serial >= own.dev_probe_serial + kProbeWait) {
                vmaInvalidateAllocation(state.memory.allocator(), own.dev_probe.allocation, 0, VK_WHOLE_SIZE);
                log_di_probe(own);
                own.dev_probe_frames = 0;
            }
        } else if (own.dev_probe_frames == 0 && asked != own.dev_probe_asked && width >= kProbeSide && height >= kProbeSide &&
                   ensure_buffer(state, &own.dev_probe, VkDeviceSize{kProbeMostFrames} * kProbeSide * kProbeSide * kProbeCellBytes,
                                 VK_BUFFER_USAGE_TRANSFER_DST_BIT, BufferPlace::kReadBack)) {
            own.dev_probe_asked = asked;
            own.dev_probe_frames = std::clamp(static_cast<uint32_t>(std::max(asked, 0.0F)), 0U, kProbeMostFrames);
            own.dev_probe_taken = 0;
            own.dev_probe_at = {std::min(static_cast<uint32_t>(std::max(dev::value(dev::Key::kDiProbeX), 0.0F)), width - kProbeSide),
                                std::min(static_cast<uint32_t>(std::max(dev::value(dev::Key::kDiProbeY), 0.0F)), height - kProbeSide)};
        }
        if (own.dev_probe_frames != 0 && own.dev_probe_taken < own.dev_probe_frames) {
            std::array<VkBufferCopy, kProbeSide> rows{};
            for (uint32_t row = 0; row < kProbeSide; ++row) {
                core::at(rows, row) = VkBufferCopy{
                    .srcOffset = ((VkDeviceSize{std::get<1>(own.dev_probe_at) + row} * width) + std::get<0>(own.dev_probe_at)) * kProbeCellBytes,
                    .dstOffset = ((VkDeviceSize{own.dev_probe_taken} * kProbeSide * kProbeSide) + (VkDeviceSize{row} * kProbeSide)) * kProbeCellBytes,
                    .size = VkDeviceSize{kProbeSide} * kProbeCellBytes};
            }
            vkCmdCopyBuffer(commands, core::at(own.layers, 0).reservoirs_b.buffer, own.dev_probe.buffer, kProbeSide, rows.data());
            barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                    VK_ACCESS_HOST_READ_BIT);
            ++own.dev_probe_taken;
            own.dev_probe_serial = serial;
        }
    }
    ++own.passes;
    own.lit_view = !check && layer_zero;
    if (own.passes == 1 && first_report(state, kReportFirst)) {
        get_log("restir: lamps by ReSTIR DI - %ux%u, %u candidates a pixel, %u spatial neighbours; %u lamps, the emitting "
                "triangles %s",
                width, height, candidates, spatial, own.lamp_count, own.list_now >= 0 ? "listed" : "being scanned");
    }
    return true;
}

bool restir_splat_pending(const Backend& state)
{
    const RestirState& own = restir_state();
    return own.splat_serial != 0 && own.splat_serial == state.frames.serial() && own.splat_add_pass != VK_NULL_HANDLE;
}

bool restir_splat_into_layer(Backend& state, Image* layer)
{
    RestirState& own = restir_state();
    if (!restir_splat_pending(state) || layer == nullptr || layer->format != VK_FORMAT_R16G16B16A16_SFLOAT) {
        return false;
    }
    VkCommandBuffer commands = outside_pass(state);
    Memory::transition(commands, layer, VK_IMAGE_LAYOUT_GENERAL);
    const VkDescriptorBufferInfo block{.buffer = own.splat_block.buffer, .offset = own.splat_block.offset, .range = sizeof(RestirBlock)};
    const VkDescriptorBufferInfo splat{.buffer = own.splat.buffer, .offset = 0, .range = VK_WHOLE_SIZE};
    const VkDescriptorImageInfo image{.sampler = VK_NULL_HANDLE, .imageView = layer->view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    std::array<VkWriteDescriptorSet, 3> writes{};
    for (VkWriteDescriptorSet& write : writes) {
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.descriptorCount = 1;
    }
    std::get<0>(writes).dstBinding = kBindingBlock;
    std::get<0>(writes).descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    std::get<0>(writes).pBufferInfo = &block;
    std::get<1>(writes).dstBinding = kBindingSplat;
    std::get<1>(writes).descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    std::get<1>(writes).pBufferInfo = &splat;
    std::get<2>(writes).dstBinding = kBindingLayer;
    std::get<2>(writes).descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    std::get<2>(writes).pImageInfo = &image;
    barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.splat_add_pass);
    vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, 0, static_cast<uint32_t>(writes.size()),
                              writes.data());
    const auto width = static_cast<uint32_t>(std::get<2>(own.splat_rect));
    const auto height = static_cast<uint32_t>(std::get<3>(own.splat_rect));
    vkCmdDispatch(commands, (width + kGroupSide - 1) / kGroupSide, (height + kGroupSide - 1) / kGroupSide, 1);
    barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT);
    state.bound = BoundState{};
    layer->used = state.frames.serial();
    own.splat_serial = 0; // (added once)
    return true;
}

void install_restir_di() { rt::add_view_listener(&listener()); }

void uninstall_restir_di() { rt::remove_view_listener(&listener()); }

void release_restir_di(Backend& state)
{
    RestirState& own = restir_state();
    const VkDevice device = state.context.device();
    for (std::array<VkPipeline, 2>* set : {&own.primary, &own.temporal, &own.spatial, &own.independent, &own.without_ray}) {
        for (VkPipeline& pipeline : *set) {
            if (pipeline != VK_NULL_HANDLE) {
                vkDestroyPipeline(device, pipeline, nullptr);
                pipeline = VK_NULL_HANDLE;
            }
        }
    }
    for (VkPipeline& pipeline : own.probe) {
        if (pipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(device, pipeline, nullptr);
            pipeline = VK_NULL_HANDLE;
        }
    }
    for (VkPipeline pipeline : {own.scan, own.bounds_pass, own.cells_pass, own.pool_pass, own.splat_pass, own.splat_add_pass}) {
        if (pipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(device, pipeline, nullptr);
        }
    }
    if (own.layout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, own.layout, nullptr);
    }
    if (own.set_layout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device, own.set_layout, nullptr);
    }
    if (own.timing.pool != VK_NULL_HANDLE) {
        vkDestroyQueryPool(device, own.timing.pool, nullptr);
    }
    for (DeviceBuffer* buffer : {&core::at(own.emitters, 0), &core::at(own.emitters, 1), &own.membership, &own.membership_now, &core::at(own.slots, 0),
                                 &core::at(own.slots, 1),
                                 &own.read_back, &own.lights, &own.pieces, &own.lamps,
                                 &own.sums, &own.counters, &own.bounds, &own.cells, &own.grid_picks, &own.visible, &own.light_pool, &own.timing.counts, &own.splat}) {
        state.memory.destroy_buffer(buffer);
    }
    for (DiLayer& layer : own.layers) {
        for (DeviceBuffer* buffer : {&layer.reservoirs_a, &layer.reservoirs_b, &core::at(layer.at, 0), &core::at(layer.at, 1),
                                     &core::at(layer.more, 0), &core::at(layer.more, 1), &layer.shared}) {
            state.memory.destroy_buffer(buffer);
        }
    }
    const RestirOverrides overrides = own.overrides;
    own = RestirState{};
    own.overrides = overrides;
}

} // namespace render::vulkan
