// NOT ORIGINAL - round FL: the front layer (vulkan_front_layer.h; docs/design/vulkan.md "Round FL: the front layer").
#include "gpu_vulkan/vulkan_front_layer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <volk.h>

#include "base/core/checked_index.h"
#include "engine/gfx/gpu_markers.h"
#include "engine/gfx/rt_brdf.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/rt_display.h"
#include "engine/gfx/rt_light_list.h"
#include "engine/gfx/rt_path.h"
#include "engine/gfx/rt_scene.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_debug_view.h"
#include "gpu_vulkan/vulkan_denoise.h"
#include "gpu_vulkan/vulkan_frames.h"
#include "gpu_vulkan/vulkan_light_list.h"
#include "gpu_vulkan/vulkan_memory.h"
#include "gpu_vulkan/vulkan_pass_profile.h"
#include "gpu_vulkan/vulkan_restir_gi.h"
#include "gpu_vulkan/vulkan_ring.h"
#include "gpu_vulkan/vulkan_rt_glsl.h"
#include "gpu_vulkan/vulkan_rt_lights.h"
#include "gpu_vulkan/vulkan_rt_materials.h"
#include "gpu_vulkan/vulkan_rt_scene.h"
#include "gpu_vulkan/vulkan_rt_sky_pass.h"
#include "gpu_vulkan/vulkan_surface_light.h"
#include "gpu_vulkan/vulkan_view_matrix.h"
#include "platform/run_log.h"

namespace render::vulkan {

namespace {

constexpr uint64_t kReportPipeline = 0x464C0001U;
constexpr uint64_t kReportFirst = 0x464C0002U;

// The bindings of set 0 (push descriptors); set 1: the material table.
constexpr uint32_t kBindingScene = 0;
constexpr uint32_t kBindingGeometry = 1;
constexpr uint32_t kBindingBlock = 2;
constexpr uint32_t kBindingOpaque = 3;      // the prepass's depth (R32F)
constexpr uint32_t kBindingDrawn = 4;       // the see-through draws' depth (sampled)
constexpr uint32_t kBindingDepthNow = 5;    // the layer's depth, light and the disc's light written
constexpr uint32_t kBindingLightNow = 6;
constexpr uint32_t kBindingSunNow = 7;
constexpr uint32_t kBindingDepthBefore = 8; // ... the last view's, read (the history)
constexpr uint32_t kBindingLightBefore = 9;
constexpr uint32_t kBindingSunBefore = 10;
constexpr uint32_t kBindingReflectNow = 11;    // (round LW) what the rest surface mirrors, written
constexpr uint32_t kBindingReflectBefore = 12; // ... the last view's, read
constexpr uint32_t kBindingBehindNow = 13;    // (round SHEETS) what the rest surface lets through from behind it, written
constexpr uint32_t kBindingBehindBefore = 14; // ... the last view's, read
constexpr uint32_t kBindingList = 15; // 15 - 22: the light list and the radiance cache (vulkan_light_list.h FrameLightList)
constexpr uint32_t kListBuffers = 8;
constexpr uint32_t kBindingCloudMap = kBindingList + kListBuffers; // the clouds' shadow map on the disc's light
constexpr uint32_t kBindingTail = kBindingCloudMap + 1; // (round GPU) the tail pass's queue (kBody's Tail: binding 24)
static_assert(kBindingTail == 24);
constexpr uint32_t kBindingBounce = kBindingTail + 1; // (round GPU) the bounce pass's queue (kBody's Bounced: binding 25)
static_assert(kBindingBounce == 25);
// (round REUSE) the layer's light reservoirs: this frame's (written), the last view's (read) - kBody's LayerReservoirs
constexpr uint32_t kBindingReservoirsNow = kBindingBounce + 1;
static_assert(kBindingReservoirsNow == 26);
constexpr uint32_t kBindingReservoirsBefore = kBindingReservoirsNow + 1;
constexpr uint32_t kBindingShade = kBindingReservoirsBefore + 1; // (round TAIL) the tail's shade pass's queue (kBody's TailShade)
static_assert(kBindingShade == 28);
// (round SQUARES2) the layer's bounce reservoirs: this frame's (written by the bounce pass, read by its reuse pass), the
// last view's (read) - kBody's BounceReservoirs
constexpr uint32_t kBindingBounceNow = kBindingShade + 1;
static_assert(kBindingBounceNow == 29);
constexpr uint32_t kBindingBounceBefore = kBindingBounceNow + 1;
constexpr uint32_t kBindingCount = kBindingBounceBefore + 1;
static_assert(kBindingCount <= 32, "the device's push descriptors (32 with ray queries)");
constexpr VkDeviceSize kReservoirBytes = 32; // (two uvec4s a pixel of the view)
constexpr VkDeviceSize kQueueHeadBytes = 16;   // (a queue's dispatch and its length, before its entries)
constexpr VkDeviceSize kTailEntryBytes = 8 * 16; // (round TAIL: TAIL_WORDS uvec4s a queued pixel - its entry, its hit records)
constexpr VkDeviceSize kShadeEntryBytes = 4 * 4; // (round TAIL: a tail slot in each of the four shade queues)
constexpr VkDeviceSize kShadeHeadBytes = 4 * 16;   // (round TAIL: the four queues' heads - TAIL_QUEUES)
constexpr VkDeviceSize kBounceEntryBytes = 16; // (one - round SQUARES2: the light samples' sum no longer carried)
constexpr uint32_t kTailGroup = 64;           // (the shader's TAIL_GROUP)
static_assert(kTailGroup == 8 * 8);
constexpr uint32_t kMaterialSet = 1;
constexpr uint32_t kGroupSide = 8;
constexpr VkDeviceSize kUniformAlignment = 256;
constexpr uint32_t kTimingSlots = 8;
constexpr uint32_t kTimingReport = 600;

// The pass's block (std140).
struct FrontBlock {
    std::array<float, 16> to_world{};      // (pixel x, pixel y, depth, 1) -> world, column-major
    std::array<float, 16> prev_to_pixel{}; // world -> the last view's (pixel x, pixel y, depth, w)
    std::array<float, 16> prev_to_world{}; // the last view's (pixel, depth, 1) -> world
    std::array<float, 4> eye{};            // xyz the camera; w the frame's pre-exposure
    std::array<float, 4> prev{};           // x this frame's pre-exposure over the last view's, y 1: history, z its frames
    std::array<int32_t, 4> rect{};         // the view: x, y, width, height (target pixels)
    std::array<uint32_t, 4> counts{};      // x the list's entries, y the frame, z the samples, w 1: the cache is read
    std::array<uint32_t, 4> instances{};   // xy the TLAS instances' device address, z their count, (round PERF) w
                                           // ReSTIR GI's frame count (the cache's writes - LL_CACHE_FRAME)
    std::array<float, 4> sun{};            // toward the disc, w the cosine of its radius (kNoDisc: none)
    std::array<float, 4> sun_radiance{};   // rgb its radiance, w its solid angle
    std::array<float, 4> sky{};            // x 1 / the sky grid's luminance integral; (round FA) y the light kept (0: a debug view without it)
    std::array<float, 4> cache_cells{};    // x the angle a radiance cache cell spans
    std::array<float, 4> cloud_place{};    // (vulkan_rt_sky_pass.h CloudShadowMap)
    std::array<float, 4> cloud_light{};
    std::array<uint32_t, 4> pool{};        // (round SK) FrameLightList::pool - the local lights resampled as GI's
    std::array<uint32_t, 4> grid{};        // (round DO) FrameLightList::grid - inside the light grid, its cells' picks
};
static_assert(sizeof(FrontBlock) == (3 * 64) + (13 * 16), "the shader's block (std140)");

constexpr const char* kBlockGlsl = R"(
layout(std140, set = 0, binding = 2) uniform FrontBlock {
    mat4 to_world;
    mat4 prev_to_pixel;
    mat4 prev_to_world;
    vec4 eye;
    vec4 prev;
    ivec4 rect;
    uvec4 counts;
    uvec4 instances;
    vec4 sun;
    vec4 sun_radiance;
    vec4 sky;
    vec4 cache_cells;
    vec4 cloud_place;
    vec4 cloud_light;
    uvec4 pool;
    uvec4 grid;
} pass;
)";
constexpr const char* kCommon = R"(
struct LightEntry {
    float threshold;
    uint alias;
    float pdf;
    uint payload;
};
layout(std430, set = 0, binding = 15) readonly buffer Lights { LightEntry light_entries[]; };
layout(std430, set = 0, binding = 16) readonly buffer Emitters {
    uint emitter_count;
    uint emitter_spare;
    uint emitter_unused;
    uint emitter_pad;
    uvec4 emitter_entries[];
};
layout(std430, set = 0, binding = 17) readonly buffer Lamps { LightRecord lamps[]; };
layout(std430, set = 0, binding = 18) readonly buffer Membership { uint membership[]; };
layout(std430, set = 0, binding = 19) readonly buffer Slots { uint slots[]; };
layout(std430, set = 0, binding = 20) readonly buffer SkyCells { vec4 sky_cells[]; };
layout(std430, set = 0, binding = 21) readonly buffer SkyAlias { uvec2 sky_alias[]; };
layout(std430, set = 0, binding = 22) buffer Cache { uvec4 cache[]; }; // (round PERF: written - the layer's update paths)
#define LL_CACHE_FRAME pass.instances.w
#define LL_CACHE_EXPOSURE pass.eye.w
#define LIST_INSTANCE_ADDRESS pass.instances.xy
#define LIST_INSTANCES pass.instances.z
#define LL_COUNT pass.counts.x
#define LL_SUN pass.sun
#define LL_SUN_RADIANCE pass.sun_radiance
#define LL_SKY_DIST pass.sky.x
#define LL_REACH 1.0e6
#define LL_CLOUD_PLACE pass.cloud_place
#define LL_CLOUD_LIGHT pass.cloud_light
#define LL_NO_DISC
#define LL_CACHE
#define LL_EYE pass.eye.xyz
#define LL_CACHE_CELLS pass.cache_cells.x
#define LL_CACHE_ON (pass.counts.w != 0u)
)";

// The layer's light: per pixel of the view where the see-through draws' depth is in front of the prepass's (not the
// prepass's own surface - within 1 % of its distance, the shading's light_exact), the point there and its normal from the
// layer's own neighbours (the nearer one on each axis); the disc's visibility by one ray toward a point of its cone, the
// rest of the list by kSamples light_sample draws on a white diffuser + the cache's bounce; both pre-exposed; averaged
// with the point's history (through the last view's camera, its layer's depth there within 2 % of the distance + 1 unit).
constexpr const char* kBody = R"(
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 3, r32f) uniform readonly image2D u_opaque;
layout(set = 0, binding = 4) uniform sampler2D u_drawn;
layout(set = 0, binding = 5, r32f) uniform writeonly image2D o_depth;
// (round STILL) the accumulated light: its slow and fast histories packed (accum_words)
layout(set = 0, binding = 6, rgba32ui) uniform writeonly uimage2D o_accum;
layout(set = 0, binding = 7, rgba16f) uniform writeonly image2D o_sun;
layout(set = 0, binding = 8, r32f) uniform readonly image2D h_depth;
layout(set = 0, binding = 9, rgba32ui) uniform readonly uimage2D h_accum;
layout(set = 0, binding = 10, rgba16f) uniform readonly image2D h_sun;
layout(set = 0, binding = 11, rgba16f) uniform writeonly image2D o_reflect;
layout(set = 0, binding = 12, rgba16f) uniform readonly image2D h_reflect;
layout(set = 0, binding = 13, rgba16f) uniform writeonly image2D o_behind;
layout(set = 0, binding = 14, rgba16f) uniform readonly image2D h_behind;
// (round GPU) the tail pass's queue: its dispatch (x, y, z), its length, then (round TAIL) TAIL_WORDS uvec4s a pixel - its
// entry (queue_tail), then the trace pass's hit records
layout(std430, set = 0, binding = 24) buffer Tail {
    uint tail_groups;
    uint tail_rows;
    uint tail_depth;
    uint tail_count;
    uvec4 tail[];
};
// (round GPU) the bounce pass's queue: the same, then three uvec4s a pixel (queue_bounce)
layout(std430, set = 0, binding = 25) buffer Bounced {
    uint bounce_groups;
    uint bounce_rows;
    uint bounce_depth;
    uint bounce_count;
    uvec4 bounced[];
};
// (round REUSE) the layer's light reservoirs, two uvec4s a pixel of the view (layer_reservoir_words): this frame's,
// written, and the last view's, read
layout(std430, set = 0, binding = 26) buffer LayerReservoirs { uvec4 reservoirs_now[]; }; // (round SQUARES2: read by the reuse pass)
layout(std430, set = 0, binding = 27) readonly buffer LayerReservoirsBefore { uvec4 reservoirs_before[]; };
// (round TAIL) the tail's shade queues (queue_shade): TAIL_QUEUES heads - each its dispatch (x, y, z) and its length; the
// hits of ray 0, 1 and 2 to light, then the pixels to finish - then their entries interleaved (entry i of queue q at
// i x TAIL_QUEUES + q), each a tail slot
const uint TAIL_QUEUES = 4u;
const uint TAIL_FINISH = 3u;
layout(std430, set = 0, binding = 28) buffer TailShade {
    uvec4 shade_heads[TAIL_QUEUES];
    uint shade_slots[];
};
// (round SQUARES2) the layer's bounce reservoirs, two uvec4s a pixel of the view (bounce_reservoir_words): this frame's
// (the bounce pass's temporal reuse writes it, its reuse pass reads the neighbours'), and the last view's
layout(std430, set = 0, binding = 29) buffer BounceReservoirs { uvec4 bounce_now[]; };
layout(std430, set = 0, binding = 30) readonly buffer BounceReservoirsBefore { uvec4 bounce_before[]; };
const uint TAIL_WORDS = 8u; // (round TAIL: a tail pixel's uvec4s - its entry and its hit records)
const uint TAIL_GROUP = 64u; // (local_size_x x local_size_y - the queues' passes)
const uint FRONT_RAYS = 15u; // (the light rays' kinds: the world, the objects, the cut-outs, drawn apart - ReSTIR GI's)
// (round LW) the most frames a reflection's history weighs (a mirror's light moves with the view: shorter than the light's;
// the image's alpha holds the hit's distance, the frames are the layer's own)
const float REFLECT_FRAMES = 8.0;
// (round LW) the rest surface's mirror: where the layer faces up this far (the water's test - water_shader.cpp - and a
// level pane's; a wall's pane keeps the in-place reflections pass's)
const float REFLECT_LEAST_UP = 0.82;
// (round STILL) the disc's visibility's frames (the light's whole history before); (round DENOISE) the fast history and
// the anti-lag are the denoisers' shared temporal stage (vulkan_denoise.h denoise_history_glsl)
const float SUN_FRAMES = 16.0;

vec3 world_at(vec2 pixel, float depth)
{
    vec4 w = pass.to_world * vec4(pixel, depth, 1.0);
    return w.xyz / w.w;
}
vec3 before_world_at(vec2 pixel, float depth)
{
    vec4 w = pass.prev_to_world * vec4(pixel, depth, 1.0);
    return w.xyz / w.w;
}
// Whether pixel q has a front layer, and its depth. `water`: (round POOL) the layer is water's there - a see-through
// surface in front of the opaque one however close (a shallow pool over its bed is water, not an overlay on the bed).
bool in_front(ivec2 q, out float z, bool water)
{
    q = clamp(q, pass.rect.xy, pass.rect.xy + pass.rect.zw - 1);
    z = texelFetch(u_drawn, q, 0).r;
    float opaque = imageLoad(u_opaque, q).r;
    return z < 1.0 && z < opaque && (water || abs(z - opaque) > max(1.0e-6, (1.0 - opaque) * 0.01));
}
bool in_front(ivec2 q, out float z) { return in_front(q, z, false); }
// The layer's point `here` (`dist` from the eye) in the last view's layer: its pixel `qi` there, where the layer's depth
// there is the same point (within 2 % of the distance + 1 unit) - the history's test.
bool history_pixel(vec3 here, float dist, out ivec2 qi)
{
    qi = ivec2(0);
    if (pass.prev.y > 0.5) {
        vec4 q = pass.prev_to_pixel * vec4(here, 1.0);
        if (q.w > 0.0) {
            qi = ivec2(floor(q.xy / q.w));
            if (all(greaterThanEqual(qi, pass.rect.xy)) && all(lessThan(qi, pass.rect.xy + pass.rect.zw))) {
                float hz = imageLoad(h_depth, qi).r;
                return hz < 1.0 && length(before_world_at(vec2(qi) + 0.5, hz) - here) <= 0.02 * dist + 1.0;
            }
        }
    }
    return false;
}
// (round POOL) Whether the see-through surface drawn `dist` along the view's `dir` is water: a ray from the eye over a
// short span round it, every surface met there (the opaque ones too - the bed under a shallow pool) asked its material's
// class (the material table's rt::kReflectWater - the class the rays and the path tracer meet water by). The layer's test
// above leaves out what lies within 1 % of the opaque surface's distance - an overlay lying on its wall is the wall's
// (its own fragments find the inputs' light there) - which left a shallow pool's near part without its layer: its body
// and its traced mirror fell back to the light store's light and the captured sky (Barcelona's fountain pool).
bool water_drawn_at(vec3 eye, vec3 dir, float dist)
{
    float span = 0.005 * dist + 0.5;
    rayQueryEXT query;
    rayQueryInitializeEXT(query, u_scene, gl_RayFlagsNoOpaqueEXT, 0xFFu, eye, max(dist - span, 0.0), dir, dist + span);
    bool water = false;
    while (rayQueryProceedEXT(query)) {
        if (rayQueryGetIntersectionTypeEXT(query, false) == gl_RayQueryCandidateIntersectionTriangleEXT &&
            material(rayQueryGetIntersectionInstanceCustomIndexEXT(query, false)).reflection_class == HIT_CLASS_WATER) {
            water = true;
            rayQueryTerminateEXT(query);
        }
    }
    return water;
}
// The layer's normal at `here` (toward the eye): from its neighbours on the layer, the nearer along the view on each axis.
vec3 front_normal(ivec2 p, vec3 here, vec3 dir, bool water)
{
    float best[2] = float[2](1.0e30, 1.0e30);
    vec3 step[2] = vec3[2](vec3(0.0), vec3(0.0));
    for (int k = 0; k < 4; ++k) {
        ivec2 o = k == 0 ? ivec2(1, 0) : (k == 1 ? ivec2(-1, 0) : (k == 2 ? ivec2(0, 1) : ivec2(0, -1)));
        float zq;
        if (!in_front(p + o, zq, water)) {
            continue;
        }
        vec3 q = world_at(vec2(p + o) + 0.5, zq);
        float apart = abs(dot(q - here, dir));
        int axis = k < 2 ? 0 : 1;
        if (apart < best[axis]) {
            best[axis] = apart;
            step[axis] = (q - here) * float(o.x + o.y);
        }
    }
    vec3 n = cross(step[0], step[1]);
    n = dot(n, n) > 0.0 ? normalize(n) : -dir;
    return dot(n, dir) > 0.0 ? -n : n;
}

)";
constexpr const char* kBodyTail = R"(
#if !defined(PASS_TAIL) && !defined(PASS_TAIL_SHADE) && !defined(PASS_TAIL_FINISH)
// (round STILL) The accumulated light's words (o_accum / h_accum): accum_words / accum_of - (round DENOISE) the
// denoisers' shared temporal stage (vulkan_denoise.h denoise_history_glsl, before kBody)
float good(float x) { return isnan(x) || isinf(x) ? 0.0 : x; }
// (round GPU) A pixel whose rest surface faces up queued for the tail pass (mirror_and_behind): its place, its random
// sequence's state, its history's frames, whether it is water; the tail's dispatch grows a group every TAIL_GROUP.
void queue_tail(ivec2 p, uint rng, float frames, bool water)
{
    uint slot = atomicAdd(tail_count, 1u);
    if (slot % TAIL_GROUP == 0u) {
        atomicAdd(tail_groups, 1u);
    }
    tail[slot * TAIL_WORDS] = uvec4(uint(p.x) | (uint(p.y) << 16), rng, floatBitsToUint(frames), water ? 1u : 0u);
}
// The layer's light at pixel p once its light samples' estimate (`rest`: (round SQUARES2) the reuse pass's, x pi) and its
// bounce are known: the disc's
// visibility and light, the history, the layer's images written, and - where the rest surface faces up - the pixel
// queued for the tail.
void finish_layer(ivec2 p, float z, vec3 here, float dist, vec3 n, vec3 at, bool water, vec3 rest, vec3 bounce,
                  inout uint rng)
{
    rest = rest / PATH_PI + bounce;
    // the disc: its visibility toward a point of its cone (the clouds' shadow with it), its light on a white diffuser
    vec3 sun = vec3(0.0);
    float seen = 0.0;
    if (pass.sun.w < 1.5) {
        float u1 = path_next(rng);
        float u2 = path_next(rng);
        vec3 l = path_to_world(pass.sun.xyz, path_cone_direction(pass.sun.w, u1, u2));
        if (dot(n, l) > 0.0) {
            seen = sun_kept(at) * ray_light_share(FRONT_RAYS, at, l, LL_REACH);
        }
        sun = pass.sun_radiance.rgb * (pass.sun_radiance.w * max(dot(n, pass.sun.xyz), 0.0) * seen / PATH_PI);
    }
    rest = good3(rest * pass.eye.w);
    sun = good3(sun * pass.eye.w);
    // the history: the point through the last view's camera, the same layer there
    // (round STILL) Two histories of the light, as a real-time denoiser's temporal stage keeps them (NRD's ReBLUR and
    // RELAX: a slow history and a fast one beside it): the slow one a running mean of up to pass.prev.z frames - what the
    // draws show -, the fast one of DENOISE_FAST_FRAMES with its luminance's second moment (its noise). Where the slow mean is
    // further from the fast one than the fast one's own noise allows (DENOISE_ANTILAG_SIGMAS of its mean's deviation), the light
    // has changed - a lamp switched, a shadow moved -: the slow history starts again from the fast one (A-SVGF's adaptive
    // history, Schied et al. 2018, with RELAX's fast history for the temporal gradient). Before, one 16-frame moving
    // average: its window too short to average the reservoirs' correlated samples out - a still view's light wandered
    // (BA's scaffold net: soft patches drifting, a bright patch a few frames long where a bright bounce sample was kept).
    float frames = 0.0;
    vec3 rest_before = vec3(0.0);
    vec3 fast_before = vec3(0.0);
    float moment_before = 0.0;
    vec4 sun_before = vec4(0.0);
    ivec2 qi;
    if (history_pixel(here, dist, qi)) {
        vec3 slow_h;
        vec3 fast_h;
        float frames_h;
        float moment_h;
        accum_of(imageLoad(h_accum, qi), slow_h, frames_h, fast_h, moment_h);
        vec4 hs = imageLoad(h_sun, qi);
        frames = clamp(frames_h, 0.0, pass.prev.z - 1.0);
        rest_before = good3(slow_h * pass.prev.x);
        fast_before = good3(fast_h * pass.prev.x);
        moment_before = good(moment_h * pass.prev.x * pass.prev.x);
        sun_before = vec4(good3(hs.rgb * pass.prev.x), clamp(hs.a, 0.0, 1.0));
    }
    // (round DENOISE: the denoisers' shared temporal stage - vulkan_denoise.h denoise_history_glsl)
    vec3 slow_out = rest_before;
    vec3 fast_out = fast_before;
    float moment_out = moment_before;
    history_step(rest, slow_out, frames, fast_out, moment_out);
    // (the disc's visibility keeps its window: a shadow edge moves with what casts it, the ray is one sample)
    float w_sun = 1.0 / (min(frames, SUN_FRAMES - 1.0) + 1.0);
    // (round FA - the debug views: sky.y 0 in a view without the front layer - its light none, its history too)
    vec3 rest_out = slow_out * pass.sky.y;
    vec4 sun_out = mix(sun_before, vec4(sun, seen), w_sun) * vec4(vec3(pass.sky.y), 1.0);
    imageStore(o_depth, p, vec4(z, 0.0, 0.0, 0.0));
    imageStore(o_accum, p, accum_words(rest_out, frames + 1.0, fast_out * pass.sky.y, moment_out * pass.sky.y));
    imageStore(o_sun, p, vec4(min(sun_out.rgb, vec3(65504.0)), sun_out.a));
    vec3 up_n = n.y < 0.0 ? -n : n;
    if (up_n.y >= REFLECT_LEAST_UP) {
        // (round GPU) the rest surface's mirror and its other side: the tail pass's, over the pixels queued here
        queue_tail(p, rng, frames, water);
    } else {
        imageStore(o_reflect, p, vec4(0.0));
        imageStore(o_behind, p, vec4(0.0));
    }
}
#endif

#if !defined(PASS_TAIL) && !defined(PASS_TAIL_SHADE) && !defined(PASS_TAIL_FINISH) && !defined(PASS_BOUNCE) && \
    !defined(PASS_BOUNCE_REUSE)
// (round GPU) A pixel whose bounce is traced queued for the bounce pass: its place, its random sequence's state, whether
// it is water and (round SQUARES) whether its traced bounce goes into its cell (an update tile's), its light samples'
// sum. The bounce pass's dispatch grows a group every TAIL_GROUP.
void queue_bounce(ivec2 p, uint rng, bool water, bool update)
{
    uint slot = atomicAdd(bounce_count, 1u);
    if (slot % TAIL_GROUP == 0u) {
        atomicAdd(bounce_groups, 1u);
    }
    bounced[slot] = uvec4(uint(p.x) | (uint(p.y) << 16), rng, (water ? 1u : 0u) | (update ? 2u : 0u), 0u);
}
#endif

#if !defined(PASS_TAIL) && !defined(PASS_TAIL_SHADE) && !defined(PASS_TAIL_FINISH) && !defined(PASS_BOUNCE)
// (round REUSE) The layer's light reservoir - ReSTIR DI's temporal reuse (Bitterli et al. 2020; RTXDI's, as NVIDIA's
// guides apply it to secondary surfaces) on the layer's points: a sample of the list (not the disc's - the caller's own
// ray) and its weights. The sample is what light_sample drew - a point of a local light (LightPick: a triangle's point by
// value, a lamp by its record) or a direction of the sky - kept so its light can be found again from another point
// (light_sample with ll_sample_traced false: its draw without its ray).
struct LayerReservoir {
    bool sky;       // (a sky direction - `dir`; else `pick`)
    vec3 dir;
    LightPick pick;
    float W;        // the unbiased contribution weight (0: no sample)
    float M;        // the candidates it stands for
};
// Its two words a pixel: x the place (a triangle's point y / a sky direction; a lamp: its record in x), w the pick's pdf
// (a lamp's negative; a sky direction's 0); then the emission (16-bit: r g, b, the red word's sign bit a one-sided
// triangle's), M (16-bit), the normal (octahedral, as the pool's) and W.
void layer_reservoir_words(LayerReservoir r, out uvec4 w0, out uvec4 w1)
{
    bool lamp = !r.sky && r.pick.lamp != LIGHT_PICK_TRIANGLE;
    w0 = r.sky ? uvec4(floatBitsToUint(r.dir), 0u)
               : (lamp ? uvec4(r.pick.lamp, 0u, 0u, floatBitsToUint(-r.pick.pdf))
                       : uvec4(floatBitsToUint(r.pick.y), floatBitsToUint(r.pick.pdf)));
    vec3 e = min(max(r.pick.emitted, vec3(0.0)), vec3(65504.0));
    uint rg = packHalf2x16(e.rg) | (!r.sky && !lamp && r.pick.sides < 1.5 ? 0x8000u : 0u);
    w1 = uvec4(rg, packHalf2x16(vec2(e.b, r.M)), packSnorm2x16(light_pool_oct(r.pick.n)), floatBitsToUint(r.W));
}
LayerReservoir layer_reservoir_of(uvec4 w0, uvec4 w1)
{
    LayerReservoir r;
    r.W = uintBitsToFloat(w1.w);
    vec2 bm = unpackHalf2x16(w1.y);
    r.M = bm.y;
    float pdf = uintBitsToFloat(w0.w);
    r.sky = pdf == 0.0;
    r.dir = uintBitsToFloat(w0.xyz);
    if (pdf < 0.0) {
        r.pick = LightPick(vec3(0.0), vec3(0.0, 1.0, 0.0), vec3(0.0), -pdf, w0.x, 2.0);
    } else {
        vec2 rg = unpackHalf2x16(w1.x & 0xFFFF7FFFu);
        r.pick = LightPick(uintBitsToFloat(w0.xyz), light_pool_unoct(unpackSnorm2x16(w1.z)), vec3(rg, bm.x), pdf,
                           LIGHT_PICK_TRIANGLE, (w1.x & 0x8000u) != 0u ? 1.0 : 2.0);
    }
    return r;
}
// A sample's light at the layer's point `at` facing `n`, unshadowed - its target is this light's luminance x the cosine
// (a white diffuser's integrand): `light`, `dir`, `reach` its ray. 0: none arrives.
float layer_target(LayerReservoir r, vec3 at, vec3 n, out vec3 light, out vec3 dir, out float reach)
{
    light = vec3(0.0);
    dir = vec3(0.0, 1.0, 0.0);
    reach = LL_REACH;
    if (!(r.W > 0.0)) {
        return 0.0;
    }
    if (r.sky) {
        dir = r.dir;
        if (!(dot(dir, n) > 0.0)) {
            return 0.0;
        }
        light = sky_radiance(dir);
    } else {
        LocalLight l;
        if (!light_seen_from(r.pick, at, l) || !(dot(l.dir, n) > 1.0e-4)) {
            return 0.0;
        }
        light = l.light;
        dir = l.dir;
        reach = l.reach;
    }
    return path_luma(light) * dot(n, dir);
}
#endif

#if !defined(PASS_TAIL) && !defined(PASS_TAIL_SHADE) && !defined(PASS_TAIL_FINISH) && !defined(PASS_BOUNCE) && \
    !defined(PASS_BOUNCE_REUSE)
// The layer's light at pixel p (its point `here`, `dist` from the eye, `at` lifted off it facing `n`) from the list but
// the disc, on a white diffuser x pi: this frame's candidates (pass.counts.z light_sample draws, unshadowed - twice that
// where the point has no history) resampled
// toward the target, then with the reservoir the point had in the last view's layer (its M at most RESERVOIR_FRAMES x
// the candidates - its sample's light found again from here), the one sample kept traced (one ray) - a sample the point
// doesn't see dropped from it (W 0 - RTXDI's visibility reuse). Kept for the next frame and (round SQUARES2) for the
// reuse pass, whose spatial reuse makes the pixel's estimate (not this reservoir's alone any more).
const float RESERVOIR_FRAMES = 8.0;
LayerReservoir layer_light(ivec2 p, vec3 here, float dist, vec3 at, vec3 n, inout uint rng, out float weight)
{
    uint candidates = max(pass.counts.z, 1u);
    ivec2 qi;
    bool has_history = pass.prev.w > 0.5 && history_pixel(here, dist, qi);
    // (RTXDI's disocclusion boost: a point newly seen - no reservoir of its own to take up - draws twice the candidates)
    uint drawn = has_history ? candidates : 2u * candidates;
    LayerReservoir r = LayerReservoir(false, vec3(0.0, 1.0, 0.0), no_light_pick(), 0.0, float(drawn));
    float wsum = 0.0;
    float chosen = 0.0;
    vec3 chosen_light = vec3(0.0);
    vec3 chosen_dir = vec3(0.0, 1.0, 0.0);
    float chosen_reach = 0.0;
    ll_sample_traced = false; // (light_sample's draw without its ray: the sample kept in ll_sample)
    // (round SQUARES2) the candidates each point's own (the pool's - RTXDI's presampled light tiles), not the light grid
    // cell's shared picks: a cell's points drew the same few lights each frame, and the layer has no denoiser over its
    // whole picture to average that out - the shared picks, held by the reservoirs and reused between neighbours, lit
    // whole cells alike for frames: blotches with the cells' edges (Barcelona's net: its 16 x 16 blocks' wander 0.91 ->
    // 0.42 of 255 with the pool's)
    ll_cell_candidates = false;
    for (uint k = 0u; k < drawn; ++k) {
        vec3 toward;
        light_sample(at, n, n, FRONT_RAYS, rng, toward);
        if (ll_sample.kind != LL_SAMPLE_SKY && ll_sample.kind != LL_SAMPLE_LOCAL) {
            continue;
        }
        float t = path_luma(ll_sample.light) * max(dot(n, toward), 0.0);
        float w = t / ll_sample.pdf;
        if (!(w > 0.0) || isinf(w)) {
            continue;
        }
        wsum += w;
        if (path_next(rng) * wsum < w) {
            r.sky = ll_sample.kind == LL_SAMPLE_SKY;
            r.dir = toward;
            r.pick = ll_sample.pick;
            chosen = t;
            chosen_light = ll_sample.light;
            chosen_dir = toward;
            chosen_reach = ll_sample.reach;
        }
    }
    ll_sample_traced = true;
    ll_cell_candidates = true;
    float total = wsum;
    float m = r.M;
    if (has_history) {
        ivec2 q = qi - pass.rect.xy;
        uint j = uint(q.y * pass.rect.z + q.x);
        LayerReservoir h = layer_reservoir_of(reservoirs_before[2u * j], reservoirs_before[2u * j + 1u]);
        h.M = min(h.M, RESERVOIR_FRAMES * float(candidates));
        vec3 h_light;
        vec3 h_dir;
        float h_reach;
        float t_h = layer_target(h, at, n, h_light, h_dir, h_reach);
        float w_h = t_h * h.W * h.M;
        m += h.M;
        if (w_h > 0.0 && !isinf(w_h)) {
            total += w_h;
            if (path_next(rng) * total < w_h) {
                r.sky = h.sky;
                r.dir = h.dir;
                r.pick = h.pick;
                chosen = t_h;
                chosen_light = h_light;
                chosen_dir = h_dir;
                chosen_reach = h_reach;
            }
        }
    }
    // (the same point - the history's test: every candidate here could have been one there, so Z is the Ms' sum)
    r.M = min(m, RESERVOIR_FRAMES * float(candidates));
    r.W = chosen > 0.0 ? total / (m * chosen) : 0.0;
    r.W = isnan(r.W) || isinf(r.W) ? 0.0 : r.W;
    if (r.W > 0.0) {
        vec3 through = ray_light_leaving(FRONT_RAYS, at, n, chosen_dir, chosen_reach);
        if (!(max(through.r, max(through.g, through.b)) > 0.0)) {
            r.W = 0.0;
        }
    }
    weight = good(chosen * r.W); // (its contribution - target x W: what the boiling filter compares)
    return r;
}
// The layer pixel's work: false where the pixel has no layer (its images cleared) - else its reservoir `r` (pixel `i`
// of the view) and that reservoir's contribution, written by main after the boiling filter.
bool front_light_pixel(ivec2 local, out uint i, out LayerReservoir r, out float weight)
{
    i = 0u;
    r = LayerReservoir(false, vec3(0.0, 1.0, 0.0), no_light_pick(), 0.0, 0.0);
    weight = 0.0;
    if (any(greaterThanEqual(local, pass.rect.zw))) {
        return false;
    }
    ivec2 p = pass.rect.xy + local;
    float z;
    vec3 eye = pass.eye.xyz;
    vec3 here = vec3(0.0);
    float dist = 0.0;
    bool water = false;
    if (in_front(p, z)) {
        here = world_at(vec2(p) + 0.5, z);
        dist = length(here - eye);
    } else if (in_front(p, z, true)) {
        // (round POOL) within 1 % of the opaque surface: the layer only where it is water
        vec3 at = world_at(vec2(p) + 0.5, z);
        float d = length(at - eye);
        if (d > 0.0 && water_drawn_at(eye, (at - eye) / d, d)) {
            here = at;
            dist = d;
            water = true;
        }
    }
    if (!(dist > 0.0)) {
        imageStore(o_depth, p, vec4(1.0, 0.0, 0.0, 0.0));
        imageStore(o_accum, p, uvec4(0u));
        imageStore(o_sun, p, vec4(0.0));
        imageStore(o_reflect, p, vec4(0.0));
        return false;
    }
    vec3 dir = (here - eye) / dist;
    vec3 n = front_normal(p, here, dir, water);
    vec3 at = here + n * local_light_offset(here);
    uint rng = path_sequence_start(uint(p.x), uint(p.y), pass.counts.y, 0x464C4159u);
    // the rest of the list on a white diffuser (the disc's picks bring nothing: LL_NO_DISC) - (round REUSE) the layer's
    // reservoir (layer_light) - + every further bounce
    i = uint(local.y * pass.rect.z + local.x);
    r = layer_light(p, here, dist, at, n, rng, weight);
    // (round LAYER) the bounce: the radiance cache's where it has a trusted cell there, else traced on (traced_bounce)
    // (round PERF) ... and the traced bounce added to the point's own cell: a miss's (the cell fills - trusted after
    // CACHE_TRUSTED_FRAMES, as an opaque surface's) and every pixel's of one tile in UPDATE_TILES a frame, each tile in
    // turn (SHaRC's update paths - the trusted cells kept current; whole tiles: the work group traces together). Before,
    // no path ever wrote a layer point's cell (the water's surface, the mist: no opaque surface's path ends there), so
    // every layer pixel traced its bounce every frame (Barcelona's fountain at 1707 x 960: ~3 ms of the layer's ~6).
    // (round GPU) A traced bounce is the bounce pass's: the pixel queued with what it has so far.
    // (round SQUARES) Every layer pixel's bounce traced: the cache is no longer read at the layer's point. Its cells are
    // ~kCacheCellPixels across where the camera sees them (powers of 2 with distance), so a trusted cell's one light lit
    // all its pixels - a flat square against its neighbours', stepping each time an update tile fed it (BA's scaffold net
    // and TR's grilles at night: "floating, shimmering squares"; with the layer's bounce traced the squares were gone,
    // the per-pixel noise the denoiser's). SHaRC's rule: the cache is queried where a path's footprint covers a cell -
    // past the first bounce, never at the point the camera sees (traced_bounce ends at the cache by that rule).
    // Compromise (named): one bounce ray a layer pixel a frame, no reuse (round PERF's ~1.5 ms at the fountain, 1707 x
    // 960) - Ray Reconstruction averages it, as the local lights'. The update tiles still add their traced bounce to
    // the point's cell (SHaRC's update paths - the cells the surfaces share with the layer kept as before).
    uint tile_turn = path_sequence_start(gl_WorkGroupID.x, gl_WorkGroupID.y, 0u, 0x46435550u);
    bool update = LL_CACHE_ON && (tile_turn + pass.counts.y) % UPDATE_TILES == 0u;
    queue_bounce(p, rng, water, update);
    return true;
}
void main()
{
    uint i;
    LayerReservoir r;
    float weight;
    bool layer = front_light_pixel(ivec2(gl_GlobalInvocationID.xy), i, r, weight);
    // (round FIREFLY) RTXDI's boiling filter, as the opaque surfaces' ReSTIR DI applies it (restir_boiling - every
    // invocation of the group takes part: no early return above): a reservoir whose contribution dwarfs the group's is
    // dropped before the reuse pass shares it with its neighbours
    if (restir_boiling(weight)) {
        r.W = 0.0;
        r.M = 0.0;
    }
    if (layer) {
        uvec4 w0;
        uvec4 w1;
        layer_reservoir_words(r, w0, w1);
        reservoirs_now[2u * i] = w0;
        reservoirs_now[2u * i + 1u] = w1;
    }
}
#endif

#if defined(PASS_BOUNCE) || defined(PASS_BOUNCE_REUSE)
// (round SQUARES2) The layer's bounce by ReSTIR GI (Ouyang et al. 2021), as the opaque surfaces' is: a pixel's one traced
// bounce - one ray along the white diffuser's cosine lobe, the surface it meets and the light that surface sends back
// (traced_bounce_hit) - is a candidate sample; reservoirs of such samples are reused over the frames (the point's last
// one - its history pixel) and between neighbouring pixels of the layer (the reuse pass), each sample weighed by its
// light toward the point (its luminance x the cosine - a white diffuser's integrand, unshadowed); the one sample kept is
// traced (its visibility) and is the pixel's estimate x its unbiased contribution weight. Before, the layer's bounce was
// the one ray's light alone, kept in the layer's 16-frame average: a ray that met the small, bright part of what lies
// round the point (a wall by a lamp, a lit floor through a grille) brought it at 1 / (its share of the lobe) - single
// bright pixels a few frames long, over every see-through surface at night (BA's scaffold net, TR's grilles: "specks
// all over"). Resampled, a pixel's estimate stands for its reservoir's whole history and its neighbours': the bright
// part's share of every pixel round it, not all of it at one.
struct BounceReservoir {
    vec3 x;  // the sample: the point met
    vec3 ng; // ... its normal toward the side the light was found from (0: no sample)
    vec3 L;  // ... the light it sends back that way (the global unit)
    float W; // the unbiased contribution weight
    float M; // the candidates it stands for
};
// (at most this many frames' candidates - one a frame; RTXDI's GI default history cap is 30, the layer's light history 16)
const float BOUNCE_FRAMES = 16.0;
// The light is stored pre-exposed (x `exposure`, the frame's): in the global unit a night's light is 10^-5 - 10^-7,
// under half floats' normal range - stored so it lost most of its precision or became 0 (a darker bounce at night).
// Read back with the exposure it was written with (the last view's for the history: this frame's / pass.prev.x).
void bounce_reservoir_words(BounceReservoir r, float exposure, out uvec4 w0, out uvec4 w1)
{
    vec3 l = min(max(r.L * exposure, vec3(0.0)), vec3(65504.0));
    w0 = uvec4(floatBitsToUint(r.x), packSnorm2x16(light_pool_oct(dot(r.ng, r.ng) > 0.0 ? r.ng : vec3(0.0, 1.0, 0.0))));
    w1 = uvec4(packHalf2x16(l.rg), packHalf2x16(vec2(l.b, r.M)), floatBitsToUint(r.W), dot(r.ng, r.ng) > 0.0 ? 1u : 0u);
}
BounceReservoir bounce_reservoir_of(uvec4 w0, uvec4 w1, float exposure)
{
    BounceReservoir r;
    r.x = uintBitsToFloat(w0.xyz);
    r.ng = w1.w != 0u ? light_pool_unoct(unpackSnorm2x16(w0.w)) : vec3(0.0);
    vec2 bm = unpackHalf2x16(w1.y);
    r.L = vec3(unpackHalf2x16(w1.x), bm.x) / max(exposure, 1.0e-30);
    r.M = bm.y;
    r.W = w1.w != 0u ? uintBitsToFloat(w1.z) : 0.0;
    r.W = isnan(r.W) || isinf(r.W) ? 0.0 : r.W;
    return r;
}
// A sample's target at the point `at` facing `n`: its light's luminance x the cosine there (0: below the point's side, or
// the sample's surface turned away from it - its light is its other side's). `dir`, `reach` toward it.
float bounce_target(BounceReservoir r, vec3 at, vec3 n, out vec3 dir, out float reach)
{
    dir = n;
    reach = 0.0;
    if (!(dot(r.ng, r.ng) > 0.0)) {
        return 0.0;
    }
    vec3 d = r.x - at;
    reach = length(d);
    if (!(reach > 1.0e-3)) {
        return 0.0;
    }
    dir = d / reach;
    float c = dot(n, dir);
    if (!(c > 1.0e-4) || !(dot(r.ng, -dir) > 0.0)) {
        return 0.0;
    }
    return path_luma(r.L) * c;
}
// The sample's surface element seen from `at` (cos there / d^2): the reconnection's Jacobian is its ratio between the
// receiving and the giving point.
float bounce_solid(BounceReservoir r, vec3 at)
{
    vec3 d = at - r.x;
    float dd = max(dot(d, d), 1.0e-6);
    return max(dot(r.ng, d), 0.0) / (dd * sqrt(dd));
}
// The queued pixel's point found again as the layer's pass found it (the same depths, the same numbers).
void bounce_pixel(ivec2 p, bool water, out float z, out vec3 here, out float dist, out vec3 n, out vec3 at)
{
    z = texelFetch(u_drawn, p, 0).r;
    vec3 eye = pass.eye.xyz;
    here = world_at(vec2(p) + 0.5, z);
    dist = length(here - eye);
    vec3 dir = (here - eye) / dist;
    n = front_normal(p, here, dir, water);
    at = here + n * local_light_offset(here);
}
uint bounce_index(ivec2 p)
{
    ivec2 local = p - pass.rect.xy;
    return uint(local.y * pass.rect.z + local.x);
}
#endif

#ifdef PASS_BOUNCE
// (round GPU) The bounce pass: one thread a queued pixel (the dispatch the queue's length), its point and normal found
// again as the layer's pass found them, its bounce traced (and added to its cell) with the random sequence where the
// layer's pass left it. (Round SQUARES2) The traced bounce is the candidate of the pixel's bounce reservoir, which takes
// the point's last one (the history's pixel - ReSTIR GI's temporal reuse: the same point, no Jacobian); the reservoir is
// written for the reuse pass, which finishes the pixel (its sequence left in the queue's entry).
// The queued pixel's work: its reservoir `r` (pixel `i`), its contribution and its sequence's state, written by main after
// the boiling filter.
void bounce_queued(uint e_at, out uint i, out BounceReservoir r, out float weight, out uint rng_out)
{
    uvec4 e = bounced[e_at];
    ivec2 p = ivec2(int(e.x & 0xFFFFu), int(e.x >> 16));
    uint rng = e.y;
    bool water = (e.z & 1u) != 0u;
    bool update = (e.z & 2u) != 0u;
    float z;
    vec3 here;
    float dist;
    vec3 n;
    vec3 at;
    bounce_pixel(p, water, z, here, dist, n, at);
    r.W = 0.0;
    r.M = 0.0;
    r.L = traced_bounce_hit(at, n, rng, r.x, r.ng);
    if (update) {
        cache_add(here, n, r.L, rng); // (SHaRC's update path: the traced sample itself)
    }
    // the candidate: drawn by the cosine lobe (pdf cos / pi), its weight target / pdf = pi x its luminance
    vec3 toward;
    float reach;
    float chosen = bounce_target(r, at, n, toward, reach);
    float wsum = chosen > 0.0 ? PATH_PI * path_luma(r.L) : 0.0;
    wsum = isnan(wsum) || isinf(wsum) ? 0.0 : wsum;
    chosen = wsum > 0.0 ? chosen : 0.0;
    float m = 1.0;
    ivec2 qi;
    if (pass.prev.w > 0.5 && history_pixel(here, dist, qi)) {
        uint j = bounce_index(qi);
        BounceReservoir h = bounce_reservoir_of(bounce_before[2u * j], bounce_before[2u * j + 1u],
                                                       pass.eye.w / max(pass.prev.x, 1.0e-30));
        h.M = min(h.M, BOUNCE_FRAMES);
        float t_h = bounce_target(h, at, n, toward, reach);
        float w_h = t_h * h.W * h.M;
        m += h.M;
        if (w_h > 0.0 && !isinf(w_h)) {
            wsum += w_h;
            if (path_next(rng) * wsum < w_h) {
                r.x = h.x;
                r.ng = h.ng;
                r.L = h.L;
                chosen = t_h;
            }
        }
    }
    // (the same point - every candidate here could have been one there: Z the Ms' sum)
    r.M = min(m, BOUNCE_FRAMES);
    r.W = chosen > 0.0 ? wsum / (m * chosen) : 0.0;
    r.W = isnan(r.W) || isinf(r.W) ? 0.0 : r.W;
    weight = good(chosen * r.W); // (its contribution - target x W: what the boiling filter compares)
    i = bounce_index(p);
    rng_out = rng;
}
void main()
{
    uint slot = gl_WorkGroupID.x * TAIL_GROUP + gl_LocalInvocationIndex;
    bool queued = slot < bounce_count;
    uint i = 0u;
    BounceReservoir r;
    r.x = vec3(0.0);
    r.ng = vec3(0.0);
    r.L = vec3(0.0);
    r.W = 0.0;
    r.M = 0.0;
    float weight = 0.0;
    uint rng = 0u;
    if (queued) {
        bounce_queued(slot, i, r, weight, rng);
    }
    // (round FIREFLY) RTXDI's boiling filter, as the opaque surfaces' ReSTIR GI applies it after its temporal reuse
    // (restir_boiling - every invocation of the group takes part): a sample whose contribution dwarfs the group's - a
    // cosine ray that met a small, very bright patch far off (a ceiling round a lamp mounted on it, a cell of the radiance
    // cache whose few samples hold such a hit) - is dropped instead of being kept for frames and shared with the
    // neighbours (round STILL's "odd bright dot" on BA's scaffold net: round blobs the reuse spread and the history's
    // anti-lag let through as a change of light)
    if (restir_boiling(weight)) {
        r.ng = vec3(0.0);
        r.W = 0.0;
        r.M = 0.0;
    }
    if (queued) {
        uvec4 w0;
        uvec4 w1;
        bounce_reservoir_words(r, pass.eye.w, w0, w1);
        bounce_now[2u * i] = w0;
        bounce_now[2u * i + 1u] = w1;
        bounced[slot].y = rng;
    }
}
#endif

#ifdef PASS_BOUNCE_REUSE
// (round SQUARES2) The bounce's reuse pass: one thread a queued pixel, after the bounce pass wrote every pixel's
// reservoir - ReSTIR GI's spatial reuse (RTXDI's defaults for its GI: a few neighbours in a disc round the pixel). Each
// neighbour on the layer's same surface (its point within 1 % of the distance of the pixel's plane, its normal within
// ~25 degrees) gives its reservoir, its sample reconnected to this point (the reconnection shift - Lin et al. 2022 - its
// Jacobian the sample's surface element seen from here over from there, RTXDI's validation: 1/10 .. 10); the combined
// reservoir's weight by 1 / Z, Z the candidates (Ms) of the reservoirs whose point could have drawn the kept sample
// (Bitterli et al. 2020's unbiased combination, the targets unshadowed). The kept sample's visibility traced (one ray to
// its point - what the opaque surfaces' ReSTIR GI traces), its light x the cosine x W / pi the pixel's bounce (E / pi -
// a white diffuser's), then the rest of the layer's light (finish_layer). Not written back: the next frame's temporal
// reuse takes the bounce pass's reservoir (no spatial feedback - RTXDI's choice against correlation spreading).
// (BOUNCE_NEIGHBOURS, BOUNCE_RADIUS: vulkan_front_layer.h kFrontLayerNeighbours, kFrontLayerReuseRadius)
void main()
{
    uint slot = gl_WorkGroupID.x * TAIL_GROUP + gl_LocalInvocationIndex;
    if (slot >= bounce_count) {
        return;
    }
    uint e_at = slot;
    uvec4 e = bounced[e_at];
    ivec2 p = ivec2(int(e.x & 0xFFFFu), int(e.x >> 16));
    uint rng = e.y;
    bool water = (e.z & 1u) != 0u;
    float z;
    vec3 here;
    float dist;
    vec3 n;
    vec3 at;
    bounce_pixel(p, water, z, here, dist, n, at);
    uint i = bounce_index(p);
    BounceReservoir r = bounce_reservoir_of(bounce_now[2u * i], bounce_now[2u * i + 1u], pass.eye.w);
    vec3 toward;
    float reach;
    float chosen = bounce_target(r, at, n, toward, reach);
    float wsum = chosen * r.W * r.M;
    wsum = isnan(wsum) || isinf(wsum) ? 0.0 : wsum;
    chosen = wsum > 0.0 ? chosen : 0.0;
    BounceReservoir kept = r;
    // (the light list's reservoir - the layer pass's temporal one, ReSTIR DI's - reused over the same neighbours: its
    // samples are lights' points and the sky's directions, the same measure at every point - no Jacobian, RTXDI's)
    LayerReservoir l_own = layer_reservoir_of(reservoirs_now[2u * i], reservoirs_now[2u * i + 1u]);
    vec3 l_light;
    vec3 l_dir;
    float l_reach;
    float l_chosen = layer_target(l_own, at, n, l_light, l_dir, l_reach);
    float l_wsum = good(l_chosen * l_own.W * l_own.M);
    l_chosen = l_wsum > 0.0 ? l_chosen : 0.0;
    LayerReservoir l_kept = l_own;
    float near_lm[BOUNCE_NEIGHBOURS];
    // the neighbours taken: their points and normals (Z's test) and Ms
    vec3 near_at[BOUNCE_NEIGHBOURS];
    vec3 near_n[BOUNCE_NEIGHBOURS];
    float near_m[BOUNCE_NEIGHBOURS];
    uint taken = 0u;
    float spin = path_next(rng) * 2.0 * PATH_PI;
    for (uint k = 0u; k < BOUNCE_NEIGHBOURS; ++k) {
        float a = spin + float(k) * (2.0 * PATH_PI / float(BOUNCE_NEIGHBOURS));
        float rad = BOUNCE_RADIUS * sqrt(mix(0.05, 1.0, path_next(rng)));
        ivec2 q = p + ivec2(round(vec2(cos(a), sin(a)) * rad));
        if (any(lessThan(q, pass.rect.xy)) || any(greaterThanEqual(q, pass.rect.xy + pass.rect.zw)) || q == p) {
            continue;
        }
        float zq;
        if (!in_front(q, zq, water)) {
            continue;
        }
        vec3 xq = world_at(vec2(q) + 0.5, zq);
        if (abs(dot(xq - here, n)) > 0.01 * dist + 0.25) {
            continue;
        }
        float dq = length(xq - pass.eye.xyz);
        vec3 nq = front_normal(q, xq, (xq - pass.eye.xyz) / dq, water);
        if (dot(nq, n) < 0.9) {
            continue;
        }
        vec3 at_q = xq + nq * local_light_offset(xq);
        uint j = bounce_index(q);
        BounceReservoir h = bounce_reservoir_of(bounce_now[2u * j], bounce_now[2u * j + 1u], pass.eye.w);
        near_at[taken] = at_q;
        near_n[taken] = nq;
        near_m[taken] = h.M;
        LayerReservoir lh = layer_reservoir_of(reservoirs_now[2u * j], reservoirs_now[2u * j + 1u]);
        near_lm[taken] = lh.M;
        ++taken;
        {
            vec3 lh_light;
            vec3 lh_dir;
            float lh_reach;
            float t_l = layer_target(lh, at, n, lh_light, lh_dir, lh_reach);
            float w_l = good(t_l * lh.W * lh.M);
            if (w_l > 0.0) {
                l_wsum += w_l;
                if (path_next(rng) * l_wsum < w_l) {
                    l_kept = lh;
                    l_chosen = t_l;
                }
            }
        }
        float t_h = bounce_target(h, at, n, toward, reach);
        float g_then = bounce_solid(h, at_q);
        float jacobian = t_h > 0.0 && g_then > 0.0 ? bounce_solid(h, at) / g_then : 0.0;
        if (!(jacobian <= 10.0 && jacobian >= 0.1)) {
            continue;
        }
        float w_h = t_h * h.W * h.M * jacobian;
        if (w_h > 0.0 && !isinf(w_h) && !isnan(w_h)) {
            wsum += w_h;
            if (path_next(rng) * wsum < w_h) {
                kept = h;
                chosen = t_h;
            }
        }
    }
    vec3 bounce = vec3(0.0);
    if (chosen > 0.0 && wsum > 0.0) {
        // Z: the Ms of the reservoirs that could have given the kept sample here - its light reaches their point (its
        // target there over 0) and its reconnection from there to here is one the validation takes (a sample it would
        // refuse from there brought nothing: counted, it would darken every pixel by the refused share)
        float z_sum = r.M;
        float g_here = bounce_solid(kept, at);
        for (uint k = 0u; k < taken; ++k) {
            vec3 dk;
            float rk;
            float g_k = bounce_solid(kept, near_at[k]);
            float jacobian = g_k > 0.0 ? g_here / g_k : 0.0;
            if (bounce_target(kept, near_at[k], near_n[k], dk, rk) > 0.0 &&
                jacobian <= 10.0 && jacobian >= 0.1) {
                z_sum += near_m[k];
            }
        }
        float W = wsum / (max(z_sum, 1.0) * chosen);
        float t = bounce_target(kept, at, n, toward, reach);
        if (t > 0.0 && W > 0.0 && !isinf(W)) {
            vec3 through = ray_light_leaving(FRONT_RAYS, at, n, toward, max(reach - 2.0 * local_light_offset(kept.x), 0.0));
            bounce = good3(kept.L * (dot(n, toward) * W / PATH_PI) * through);
        }
    }
    // the light list's: Z the Ms of the reservoirs whose point the kept sample's light reaches, its ray traced
    vec3 listed = vec3(0.0);
    if (l_chosen > 0.0 && l_wsum > 0.0) {
        float z_sum = l_own.M;
        for (uint k = 0u; k < taken; ++k) {
            vec3 lk;
            vec3 dk;
            float rk;
            if (layer_target(l_kept, near_at[k], near_n[k], lk, dk, rk) > 0.0) {
                z_sum += near_lm[k];
            }
        }
        float W = l_wsum / (max(z_sum, 1.0) * l_chosen);
        float t = layer_target(l_kept, at, n, l_light, l_dir, l_reach);
        if (t > 0.0 && W > 0.0 && !isinf(W)) {
            vec3 through = ray_light_leaving(FRONT_RAYS, at, n, l_dir, l_reach);
            listed = good3(l_light * (dot(n, l_dir) * W) * through);
        }
    }
    finish_layer(p, z, here, dist, n, at, water, listed, bounce, rng);
}
#endif

#if defined(PASS_TAIL) || defined(PASS_TAIL_SHADE) || defined(PASS_TAIL_FINISH)
// (round LW) The closest surface along `r` from `origin` a mirror sees: the world, the objects, the cut-outs by their
// alpha. False: nothing met (the sky's light that way).
bool mirror_hit(vec3 origin, vec3 r, out uint instance, out uint primitive, out uint id, out vec2 barycentrics, out float t,
                out mat4x3 to_world)
{
    rayQueryEXT query;
    rayQueryInitializeEXT(query, u_scene, gl_RayFlagsNoneEXT, FRONT_RAYS, origin, 0.0, r, LL_REACH);
    while (rayQueryProceedEXT(query)) {
        if (rayQueryGetIntersectionTypeEXT(query, false) == gl_RayQueryCandidateIntersectionTriangleEXT &&
            cutout_kept(rayQueryGetIntersectionInstanceIdEXT(query, false), rayQueryGetIntersectionPrimitiveIndexEXT(query, false),
                        rayQueryGetIntersectionInstanceCustomIndexEXT(query, false),
                        rayQueryGetIntersectionBarycentricsEXT(query, false))) {
            rayQueryConfirmIntersectionEXT(query);
        }
    }
    instance = 0u;
    primitive = 0u;
    id = 0u;
    barycentrics = vec2(0.0);
    t = -1.0;
    to_world = mat4x3(1.0);
    if (rayQueryGetIntersectionTypeEXT(query, true) != gl_RayQueryCommittedIntersectionTriangleEXT) {
        return false;
    }
    instance = rayQueryGetIntersectionInstanceIdEXT(query, true);
    primitive = rayQueryGetIntersectionPrimitiveIndexEXT(query, true);
    id = rayQueryGetIntersectionInstanceCustomIndexEXT(query, true);
    barycentrics = rayQueryGetIntersectionBarycentricsEXT(query, true);
    t = rayQueryGetIntersectionTEXT(query, true);
    to_world = rayQueryGetIntersectionObjectToWorldEXT(query, true);
    return true;
}

// (round TAIL) The tail's hit records - the trace pass's, the shade pass's input: the queued pixel's entry (queue_tail),
// then where its three rays went (TAIL_WORDS uvec4s a pixel): which met a surface to light (bits 0 - 2), whether a blended
// layer lies on ray 1's hit (bit 3) and ray 2 was traced (bit 4), the three distances; what the surfaces crossed before
// ray 1's hit let through and the blended surface's coverage; each hit's instance, triangle, material and barycentrics
// (its surface found again by them - hit_surface_at - its transform the instance's), the layer's on ray 1's; the four
// barycentric y's.
const uint TAIL_LIT_ANY = 7u;
const uint TAIL_LAYERED = 8u;
const uint TAIL_BEYOND = 16u;
// The tail's pixel found again from its entry: its place, the layer's point, the view's direction and the rest surface's
// normal facing up (as the layer's pass found them - the same depths, the same numbers).
void tail_pixel(uvec4 e, out ivec2 p, out vec3 here, out vec3 dir, out vec3 up_n)
{
    p = ivec2(int(e.x & 0xFFFFu), int(e.x >> 16));
    bool water = e.w != 0u;
    float z = texelFetch(u_drawn, p, 0).r;
    vec3 eye = pass.eye.xyz;
    here = world_at(vec2(p) + 0.5, z);
    float dist = length(here - eye);
    dir = (here - eye) / dist;
    vec3 n = front_normal(p, here, dir, water);
    up_n = n.y < 0.0 ? -n : n;
}
// The tail's outputs at pixel p from its three rays' light (`lit`, the global unit) and distances (-1: nothing met): the
// mirror, with its history where the mirror image's point (as far behind the surface along the view as the hit is in
// front of it - the point the reflection shows) was in the last view's layer; what is behind (ray 1's light over the
// blended surface's coverage, ray 2's for the rest, times what was crossed before it), with its history where the hit was.
void tail_finish(ivec2 p, vec3 here, vec3 dir, float frames, vec3 lit[3], float travel[3], uint flags, float coverage,
                 vec3 through)
{
    {
        vec3 mirrored = lit[0] * pass.eye.w;
        float r_frames = 0.0;
        vec3 r_before = vec3(0.0);
        if (frames > 0.0) {
            // (its validity the layer's own history - the same point found there; its weight at most REFLECT_FRAMES)
            vec3 image = here + dir * (travel[0] > 0.0 ? travel[0] : 1.0e5);
            vec4 q = pass.prev_to_pixel * vec4(image, 1.0);
            if (q.w > 0.0) {
                ivec2 qi = ivec2(floor(q.xy / q.w));
                if (all(greaterThanEqual(qi, pass.rect.xy)) && all(lessThan(qi, pass.rect.xy + pass.rect.zw))) {
                    vec4 hr = imageLoad(h_reflect, qi);
                    r_frames = hr.a > 0.0 ? min(frames, REFLECT_FRAMES - 1.0) : 0.0;
                    r_before = good3(hr.rgb * pass.prev.x);
                }
            }
        }
        // (a the hit's distance - the water's shading moves the image by the waves' tilt x it; the sky's far)
        imageStore(o_reflect, p, vec4(min(mix(r_before, good3(mirrored), 1.0 / (r_frames + 1.0)), vec3(65504.0)),
                                      travel[0] > 0.0 ? max(travel[0], 1.0e-3) : 65504.0));
    }
    vec4 behind_out = vec4(0.0, 0.0, 0.0, -65504.0); // (traced; nothing met)
    if (travel[1] > 0.0) {
        vec3 lit_behind = lit[1];
        if ((flags & TAIL_BEYOND) != 0u) {
            lit_behind = lit_behind * coverage + (travel[2] > 0.0 ? lit[2] : vec3(0.0)) * (1.0 - coverage);
        }
        vec3 seen = lit_behind * through * pass.eye.w;
        float b_frames = 0.0;
        vec3 b_before = vec3(0.0);
        if (frames > 0.0) {
            vec4 q = pass.prev_to_pixel * vec4(here + dir * travel[1], 1.0);
            if (q.w > 0.0) {
                ivec2 qi = ivec2(floor(q.xy / q.w));
                if (all(greaterThanEqual(qi, pass.rect.xy)) && all(lessThan(qi, pass.rect.xy + pass.rect.zw))) {
                    vec4 hb = imageLoad(h_behind, qi);
                    b_frames = hb.a != 0.0 && abs(abs(hb.a) - travel[1]) <= 0.05 * travel[1] + 1.0 ? min(frames, REFLECT_FRAMES - 1.0) : 0.0;
                    b_before = good3(hb.rgb * pass.prev.x);
                }
            }
        }
        // (a: the distance; negative where a blended layer lies on the hit - the overlay the raster may draw after the
        // water's copy: the water takes the trace there, not the copy)
        behind_out = vec4(min(mix(b_before, good3(seen), 1.0 / (b_frames + 1.0)), vec3(65504.0)),
                          max(travel[1], 1.0e-3) * ((flags & TAIL_LAYERED) != 0u ? -1.0 : 1.0));
    }
    imageStore(o_behind, p, behind_out);
}
#endif

#ifdef PASS_TAIL
// (round GPU) The tail pass: one thread a queued pixel (the dispatch the queue's length), its point, view and normal found
// again as the layer's pass found them (the same depths, the same numbers), then the rest surface's mirror and its other
// side with the random sequence where the layer's pass left it - what one pass did, in two.
// (round REUSE) Its three rays - the mirror's, what is behind, what is beyond a blended surface met behind - in one loop.
// (round TAIL) Since: the rays traced here, their hits' light (hit_lit - the light list's sample, the disc's ray, the
// radiance cache) the shade pass's: each pixel whose rays met a surface to light written as a hit record and queued for
// it (compacted - wavefront path tracing's split of tracing from shading, Laine et al. 2013, as 2026 path tracers run
// their hits' shading in a pass of its own). A pixel whose rays met none (the sky in the mirror, nothing behind) is
// finished here. The rays don't draw random numbers: the shade pass lights the hits in the order and with the sequence
// this pass had, so the same light.
// Ray 0 (round LW): the rest surface's mirror - the view's ray reflected about its normal, to the closest surface,
// lit (hit_lit), or the sky's light that way (the disc's glint is the water's own: its glitter).
// Ray 1 (round SHEETS - the reference's interface: what is under it seen through it, whatever was drawn when): the
// rest surface's other side - the view's ray traced on past the surface (the path tracer's thin interface goes
// straight on) to the surface a camera ray takes there (camera_surface's rule: a cut-out by its alpha, a blended surface
// the prepass would keep, the blended world layer lying on it laid into its material - trace_drawn_layered), lit, times
// what the see-through surfaces crossed before it let through (seen_through: a lower water sheet, glass - each one's
// expected share, as every light ray takes them; the layer lying on the hit is its material's, left out). The water's
// shading takes it in place of the frame copied before the view's first water draw, which lacks whatever is drawn
// after that copy (each sheet over another, the see-through and cut-out surfaces drawn among the transparencies -
// Barcelona's harbour slope, the fountain's coins). The water's own medium along it is the shading's (its distance).
// Ray 2: where ray 1 met a blended surface (one the prepass would keep - over half covering): what lies behind it, as
// the mirror sees, for the rest of its coverage - a surface over its coverage, as the path tracer meets it
// (HIT_COVERAGE): a foam card round a buoy under the water's sheet is not a white floor.
void queue_shade(uint q, uint slot)
{
    uint at = atomicAdd(shade_heads[q].w, 1u);
    if (at % TAIL_GROUP == 0u) {
        atomicAdd(shade_heads[q].x, 1u);
    }
    shade_slots[at * TAIL_QUEUES + q] = slot;
}
void main()
{
    uint slot = gl_WorkGroupID.x * TAIL_GROUP + gl_LocalInvocationIndex;
    if (slot >= tail_count) {
        return;
    }
    uint base = slot * TAIL_WORDS;
    uvec4 e = tail[base];
    ivec2 p;
    vec3 here;
    vec3 dir;
    vec3 up_n;
    tail_pixel(e, p, here, dir, up_n);
    vec3 sky_mirrored = vec3(0.0);
    float travel[3] = float[3](-1.0, -1.0, -1.0); // (-1: nothing met - the sky, deep water)
    uint flags = 0u;
    float coverage = 1.0;
    vec3 through = vec3(1.0);
    vec3 beyond_from = vec3(0.0);
    uvec4 hit[3] = uvec4[3](uvec4(0u), uvec4(0u), uvec4(0u));
    vec3 bary_y = vec3(0.0);
    uvec4 layer_hit = uvec4(0u);
    float layer_y = 0.0;
    for (uint ray = 0u; ray < 3u; ++ray) {
        if (ray == 2u && (flags & TAIL_BEYOND) == 0u) {
            break;
        }
        vec3 origin = ray == 0u ? here + up_n * local_light_offset(here)
                                : (ray == 1u ? here + dir * local_light_offset(here) : beyond_from);
        vec3 r = ray == 0u ? reflect(dir, up_n) : dir;
        uint instance;
        uint primitive;
        uint id;
        vec2 barycentrics;
        float t;
        mat4x3 to_world;
        bool lay = false;
        uint li = 0u;
        uint lp = 0u;
        uint lid = 0u;
        vec2 lb = vec2(0.0);
        mat4x3 lw = mat4x3(1.0);
        bool met = ray == 1u ? trace_drawn_layered(origin, r, LL_REACH, -1.0, instance, primitive, id, barycentrics, t,
                                                   to_world, lay, li, lp, lid, lb, lw)
                             : mirror_hit(origin, r, instance, primitive, id, barycentrics, t, to_world);
        if (!met) {
            if (ray == 0u) {
                sky_mirrored = sky_radiance(r);
            }
            continue;
        }
        // the hit's surface (whether it is there to light; ray 1: where it is, its normal), then (ray 1) the layer lying
        // on it - one copy of hit_surface_at
        HitSurface h;
        bool seen = true;
        bool layer_seen = false;
        for (uint k = 0u; k < (lay ? 2u : 1u); ++k) {
            HitSurface s;
            bool got = hit_surface_at(k == 0u ? instance : li, k == 0u ? primitive : lp, k == 0u ? id : lid,
                                      k == 0u ? barycentrics : lb, k == 0u ? to_world : lw, r, no_cone(), s);
            if (k == 0u) {
                h = s;
                seen = got && !s.hidden;
                if (!seen) {
                    break;
                }
            } else {
                layer_seen = got && !s.hidden && !s.cut_out;
            }
        }
        if (!seen) {
            continue;
        }
        hit[ray] = uvec4(instance, primitive, id, floatBitsToUint(barycentrics.x));
        bary_y[ray] = barycentrics.y;
        flags |= 1u << ray;
        if (ray == 1u) {
            if (layer_seen) {
                flags |= TAIL_LAYERED;
                layer_hit = uvec4(li, lp, lid, floatBitsToUint(lb.x));
                layer_y = lb.y;
            }
            float lift = RAY_LAYER_LIFT / max(abs(dot(h.normal, r)), 0.1); // (the layer lying on the hit: within this)
            through = t > lift ? seen_through(RAY_WORLD_KINDS | RAY_OBJECT_KINDS, origin, r, t - lift) : vec3(1.0);
        }
        travel[ray] = t;
        if (ray == 1u && (geometry_record(instance).instance_flags & HIT_INSTANCE_TRANSPARENT) != 0u) {
            HitBlend b = hit_blend(instance, primitive, id, barycentrics);
            coverage = clamp(b.coverage, 0.0, 1.0);
            flags |= TAIL_BEYOND;
            beyond_from = h.position + r * local_light_offset(h.position);
        }
    }
    if ((flags & TAIL_LIT_ANY) == 0u) {
        // nothing to light: the sky in the mirror (or nothing), nothing behind
        vec3 lit[3] = vec3[3](sky_mirrored, vec3(0.0), vec3(0.0));
        tail_finish(p, here, dir, uintBitsToFloat(e.z), lit, travel, flags, coverage, through);
        return;
    }
    // (where ray 0 met nothing to light: the sky's light it met, or none, in place of its hit)
    tail[base + 1u] = uvec4(flags, floatBitsToUint(travel[0]), floatBitsToUint(travel[1]), floatBitsToUint(travel[2]));
    tail[base + 2u] = uvec4(floatBitsToUint(through), floatBitsToUint(coverage));
    tail[base + 3u] = (flags & 1u) != 0u ? hit[0] : uvec4(floatBitsToUint(sky_mirrored), 0u);
    tail[base + 4u] = hit[1];
    tail[base + 5u] = hit[2];
    tail[base + 6u] = layer_hit;
    tail[base + 7u] = uvec4(floatBitsToUint(bary_y), floatBitsToUint(layer_y));
    for (uint ray = 0u; ray < 3u; ++ray) {
        if ((flags & (1u << ray)) != 0u) {
            queue_shade(ray, slot);
        }
    }
    queue_shade(TAIL_FINISH, slot);
}
#endif

#ifdef PASS_TAIL_SHADE
// (round TAIL) The tail's shade passes, one a ray (TAIL_RAY: 0 the mirror's, 1 what is behind, 2 what is beyond a blended
// surface met behind), each over its own queue: one thread a hit to light (the trace pass's queue - the hits compacted,
// each pass's of one kind: wavefront path tracing's split of tracing from shading, Laine et al. 2013, shading sorted by
// the ray's kind), its surface found again from its record (hit_surface_at by its instance, triangle and barycentrics,
// the instance's transform), the layer lying on ray 1's laid into its material, lit (hit_lit). The rays' passes run in
// the rays' order and each takes the pixel's random sequence where the last left it (the tail's entry's y): the same
// numbers, the same light the one pass found. Its light in place of its record (the finish pass's). Its registers are one
// hit's shading alone: the rays' traversals and their candidates' tests are the trace pass's, the outputs the finish's.
void main()
{
    uint at = gl_WorkGroupID.x * TAIL_GROUP + gl_LocalInvocationIndex;
    if (at >= shade_heads[TAIL_RAY].w) {
        return;
    }
    uint base = shade_slots[at * TAIL_QUEUES + TAIL_RAY] * TAIL_WORDS;
    uvec4 e = tail[base];
    vec3 r;
    {
        ivec2 p;
        vec3 here;
        vec3 dir;
        vec3 up_n;
        tail_pixel(e, p, here, dir, up_n);
        r = TAIL_RAY == 0u ? reflect(dir, up_n) : dir;
    }
    uint rng = e.y;
    uvec4 hit = tail[base + 3u + TAIL_RAY];
    vec4 bary_y = uintBitsToFloat(tail[base + 7u]); // (the three hits' barycentric y, the layer's)
    HitSurface h;
    float by = TAIL_RAY == 0u ? bary_y.x : (TAIL_RAY == 1u ? bary_y.y : bary_y.z);
    hit_surface_at(hit.x, hit.y, hit.z, vec2(uintBitsToFloat(hit.w), by), instance_transform(hit.x), r, no_cone(), h);
#ifdef TAIL_RAY_BEHIND
    if ((tail[base + 1u].x & TAIL_LAYERED) != 0u) {
        uvec4 w = tail[base + 6u];
        HitSurface layer;
        hit_surface_at(w.x, w.y, w.z, vec2(uintBitsToFloat(w.w), bary_y.w), instance_transform(w.x), r, no_cone(), layer);
        float a = clamp(layer.alpha, 0.0, 1.0);
        h.base_colour = mix(h.base_colour, layer.base_colour, a);
        h.material.albedo = mix(h.material.albedo, layer.material.albedo, a);
        h.material.f0 = mix(h.material.f0, layer.material.f0, a);
        h.material.roughness = mix(h.material.roughness, layer.material.roughness, a);
    }
#endif
    vec3 lit = hit_lit(h, r, rng, true);
    tail[base + 3u + TAIL_RAY] = uvec4(floatBitsToUint(lit), 0u);
    tail[base].y = rng;
}
#endif

#ifdef PASS_TAIL_FINISH
// (round TAIL) The tail's finish pass: one thread a pixel whose rays met a surface to light (the trace pass finished the
// rest), its outputs from the rays' light the shade passes left in their records (ray 0's the sky's where it met none to
// light; nothing where a ray met nothing) - tail_finish.
void main()
{
    uint at = gl_WorkGroupID.x * TAIL_GROUP + gl_LocalInvocationIndex;
    if (at >= shade_heads[TAIL_FINISH].w) {
        return;
    }
    uint base = shade_slots[at * TAIL_QUEUES + TAIL_FINISH] * TAIL_WORDS;
    uvec4 e = tail[base];
    ivec2 p;
    vec3 here;
    vec3 dir;
    vec3 up_n;
    tail_pixel(e, p, here, dir, up_n);
    uvec4 head = tail[base + 1u];
    uint flags = head.x;
    float travel[3] = float[3](uintBitsToFloat(head.y), uintBitsToFloat(head.z), uintBitsToFloat(head.w));
    uvec4 shares = tail[base + 2u];
    vec3 lit[3] = vec3[3](uintBitsToFloat(tail[base + 3u].xyz),
                          (flags & 2u) != 0u ? uintBitsToFloat(tail[base + 4u].xyz) : vec3(0.0),
                          (flags & 4u) != 0u ? uintBitsToFloat(tail[base + 5u].xyz) : vec3(0.0));
    tail_finish(p, here, dir, uintBitsToFloat(e.z), lit, travel, flags, uintBitsToFloat(shares.w),
                uintBitsToFloat(shares.xyz));
}
#endif
)";

// (round SQUARES2) The layer's spatial filter - the spatial stage of a real-time path tracer's denoiser, which Ray
// Reconstruction is for the opaque surfaces and nothing was for the layer (RR composites its transparency layer
// undenoised - NVIDIA's DLSS-RR guide 3.4.10): SVGF's edge-avoiding a-trous wavelet filter (Dammertz et al. 2010, Schied
// et al. 2017; NRD's RELAX is its descendant) over the layer's demodulated light - a white diffuser's, its texture not in
// it - two passes of the 5 x 5 B3-spline kernel, the taps FILTER_STEP pixels apart (1, then 2: a 13 x 13 footprint),
// each tap weighed by how near it lies to the pixel's own plane (the layer's same surface - its point within 1 % of the
// distance + 0.25 units along the normal, fading to 0 there; another pane, the wall behind, the sky: none). Not
// recurrent: the history (`accum`) stays the frames' own average, so the filter never compounds over frames (ReBLUR's
// and SVGF's recurrent blur widen with every frame), and the light the draws read is the filtered one. No luminance
// edge-stopping (SVGF's variance-guided weight): it keeps an outlier as it is - the outliers' cause is the sampling's
// (the reservoirs). The disc's light (its traced visibility: the shadows' edges) is not filtered.
constexpr const char* kFilterGlsl = R"(
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 4) uniform sampler2D u_drawn;
#if FILTER_STEP == 1
// (round STILL) the first pass reads the accumulated light (the light pass's accum_words): the slow mean and its frames
layout(set = 0, binding = 6, rgba32ui) uniform readonly uimage2D f_src;
vec4 source_at(ivec2 q)
{
    uvec4 w = imageLoad(f_src, q);
    return vec4(unpackHalf2x16(w.x), unpackHalf2x16(w.y));
}
#else
layout(set = 0, binding = 6, rgba16f) uniform readonly image2D f_src;
vec4 source_at(ivec2 q) { return imageLoad(f_src, q); }
#endif
layout(set = 0, binding = 9, rgba16f) uniform writeonly image2D f_dst;
vec3 world_at(vec2 pixel, float depth)
{
    vec4 w = pass.to_world * vec4(pixel, depth, 1.0);
    return w.xyz / w.w;
}
// Whether pixel q holds the layer (its accumulated light's frames over 0), its point.
bool layer_at(ivec2 q, out vec3 x, out vec4 light)
{
    x = vec3(0.0);
    light = vec4(0.0);
    if (any(lessThan(q, pass.rect.xy)) || any(greaterThanEqual(q, pass.rect.xy + pass.rect.zw))) {
        return false;
    }
    light = source_at(q);
    if (!(light.a > 0.0)) {
        return false;
    }
    x = world_at(vec2(q) + 0.5, texelFetch(u_drawn, q, 0).r);
    return true;
}
void main()
{
    ivec2 p = pass.rect.xy + ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(ivec2(gl_GlobalInvocationID.xy), pass.rect.zw))) {
        return;
    }
    vec3 here;
    vec4 own;
    if (!layer_at(p, here, own)) {
        imageStore(f_dst, p, own);
        return;
    }
    vec3 eye = pass.eye.xyz;
    float dist = length(here - eye);
    vec3 dir = (here - eye) / max(dist, 1.0e-6);
    // the plane: from the layer's neighbours, the nearer along the view on each axis (the layer pass's front_normal)
    float best[2] = float[2](1.0e30, 1.0e30);
    vec3 step[2] = vec3[2](vec3(0.0), vec3(0.0));
    for (int k = 0; k < 4; ++k) {
        ivec2 o = k == 0 ? ivec2(1, 0) : (k == 1 ? ivec2(-1, 0) : (k == 2 ? ivec2(0, 1) : ivec2(0, -1)));
        vec3 q;
        vec4 unused;
        if (!layer_at(p + o, q, unused)) {
            continue;
        }
        float apart = abs(dot(q - here, dir));
        int axis = k < 2 ? 0 : 1;
        if (apart < best[axis]) {
            best[axis] = apart;
            step[axis] = (q - here) * float(o.x + o.y);
        }
    }
    vec3 n = cross(step[0], step[1]);
    n = dot(n, n) > 0.0 ? normalize(n) : -dir;
    float reach = 0.01 * dist + 0.25;
    const float kernel[5] = float[5](1.0 / 16.0, 1.0 / 4.0, 3.0 / 8.0, 1.0 / 4.0, 1.0 / 16.0);
    vec3 sum = vec3(0.0);
    float weights = 0.0;
    for (int j = -2; j <= 2; ++j) {
        for (int i = -2; i <= 2; ++i) {
            vec3 q;
            vec4 light;
            if (!layer_at(p + ivec2(i, j) * FILTER_STEP, q, light)) {
                continue;
            }
            float off = abs(dot(q - here, n)) / reach;
            float w = kernel[i + 2] * kernel[j + 2] * max(1.0 - off, 0.0);
            sum += light.rgb * w;
            weights += w;
        }
    }
    imageStore(f_dst, p, vec4(weights > 0.0 ? sum / weights : own.rgb, own.a));
}
)";

struct Timing {
    VkQueryPool pool = VK_NULL_HANDLE;
    bool unavailable = false;
    double period_ns = 0.0;
    std::array<uint64_t, kTimingSlots> pending{};
    double sum_ms = 0.0;
    uint32_t measured = 0;
    uint64_t draws = 0; // (the see-through draws in the layer's depth over the measured passes)
};

struct FrontState {
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout material_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    // without, with the clouds' shadow map, a step each (Step): the light, (round GPU) the bounce, the tail, (round TAIL) the
    // tail's three shade passes and its finish
    std::array<VkPipeline, 16> pipelines{}; // (round SQUARES2: + the bounce's reuse pass)
    // (round SQUARES2) the spatial filter's own layout (the block, the see-through depth, its source and target) and its
    // two passes' pipelines (the taps 1 and 2 pixels apart)
    VkDescriptorSetLayout filter_set_layout = VK_NULL_HANDLE;
    VkPipelineLayout filter_layout = VK_NULL_HANDLE;
    std::array<VkPipeline, 2> filter_pipelines{};
    VkSampler sampler = VK_NULL_HANDLE;
    DeviceBuffer tail;   // (round GPU) the tail pass's queue (its dispatch, then a pixel's entry each)
    DeviceBuffer bounce; // (round GPU) the bounce pass's
    DeviceBuffer shade;  // (round TAIL) the tail's shade pass's
    // (round REUSE) the layer's light reservoirs, the two in turn (`reservoir_now` this frame's), and the view's size
    // they were written at (the history's reservoirs only at the same size)
    std::array<DeviceBuffer, 2> reservoirs{};
    std::array<DeviceBuffer, 2> bounce_reservoirs{}; // (round SQUARES2: the bounce's - the same turns)
    uint32_t reservoir_now = 0;
    uint32_t reservoir_width = 0;
    uint32_t reservoir_height = 0;
    bool failed = false;
    // the last lit view's camera (the history's)
    bool before = false;
    std::array<float, 16> prev_to_pixel{};
    std::array<float, 16> prev_to_world{};
    float prev_exposure = 1.0F;
    Timing timing;
    uint64_t passes = 0;
    double last_ms = 0.0;
    uint32_t width = 0;
    uint32_t height = 0;
};

FrontState& front_state()
{
    static FrontState state;
    return state;
}

bool first_report(Backend& state, uint64_t what) { return state.reported.insert(what).second; }

VkDescriptorType binding_type(uint32_t binding)
{
    switch (binding) {
    case kBindingScene: return VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    case kBindingGeometry: return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    case kBindingBlock: return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    case kBindingDrawn:
    case kBindingCloudMap: return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    default: break;
    }
    return binding >= kBindingList ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
}

// (round GPU) The pass's steps: the layer's light, the traced bounces queued by it, the mirror and what is behind (the
// tail) - each a pipeline; (round TAIL) the tail's rays traced, then their hits lit (its shade pass).
// (round SQUARES2) the bounce's reuse pass after the bounce pass
enum class Step : uint8_t { kLight, kBounce, kTail, kTailShade0, kTailShade1, kTailShade2, kTailFinish, kBounceReuse };

std::string shader_source(bool cloud_map, Step step)
{
    std::string source = "#version 460\n#extension GL_EXT_ray_query : require\n";
    if (step == Step::kLight) {
        source += "#define PASS_FRONT_LIGHT\n"; // (round REUSE: the shader statistics' name)
        source += "#define LL_SAMPLE_KEPT\n";   // (round REUSE: light_sample's draws kept - the reservoirs')
    } else if (step == Step::kBounce) {
        source += "#define PASS_BOUNCE\n"; // (round GPU: the traced bounces - the queued pixels)
    } else if (step == Step::kTail) {
        source += "#define PASS_TAIL\n"; // (round GPU: the mirror and what is behind - the queued pixels)
    } else if (step == Step::kTailShade0 || step == Step::kTailShade1 || step == Step::kTailShade2) {
        // (round TAIL: the tail's hits lit - a ray's, the hits its trace pass queued)
        source += "#define PASS_TAIL_SHADE\n#define TAIL_RAY " +
                  std::to_string(static_cast<int>(step) - static_cast<int>(Step::kTailShade0)) + "u\n";
        if (step == Step::kTailShade1) {
            source += "#define TAIL_RAY_BEHIND\n"; // (the layer lying on its hit)
        }
    } else if (step == Step::kBounceReuse) {
        source += "#define PASS_BOUNCE_REUSE\n"; // (round SQUARES2: the bounce reservoirs' spatial reuse, the pixels finished)
    } else if (step == Step::kTailFinish) {
        source += "#define PASS_TAIL_FINISH\n"; // (round TAIL: the tail's outputs where its hits were lit)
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
    source += rt_lamp_glsl();
    if (cloud_map) {
        source += "#define CLOUD_MAP\n" + cloud_map_glsl(kBindingCloudMap);
    }
    source += "const uint SKY_WIDTH = " + std::to_string(rt::lights::kSkyGridWidth) + "u;\n";
    source += "const uint SKY_HEIGHT = " + std::to_string(rt::lights::kSkyGridHeight) + "u;\n";
    source += "const uint CACHE_CAPACITY = " + std::to_string(kRadianceCacheCapacity) + "u;\n";
    source += "const uint CACHE_PROBES = " + std::to_string(kRadianceCacheProbes) + "u;\n";
    source += "const float CACHE_CELL_LEAST = " + std::to_string(kRadianceCacheCellLeast) + ";\n";
    source += "const float CACHE_SCALE = " + std::to_string(kRadianceCacheScale) + ";\n";
    source += "const uint UPDATE_TILES = " + std::to_string(kFrontLayerUpdateTiles) + "u;\n";
    source += "const uint BOUNCE_NEIGHBOURS = " + std::to_string(kFrontLayerNeighbours) + "u;\n";
    source += "const float BOUNCE_RADIUS = " + std::to_string(kFrontLayerReuseRadius) + ";\n";
    source += kBlockGlsl;
    source += kCommon;
    source += denoise_history_glsl(); // (round DENOISE: the denoisers' shared temporal stage)
    source += light_instances_glsl();
    source += rt::lights::kLightListGlsl;
    source += light_pool_reader_glsl("pass.pool"); // (round SK: the local lights resampled as GI's)
    source += light_grid_reader_glsl("pass.grid"); // (round DO: ... from the light grid's cells inside it)
    source += local_light_glsl();
    source += light_sample_glsl();
    source += restir_denoiser_glsl(); // (round FIREFLY: the boiling filter - restir_boiling)
    source += radiance_cache_write_glsl(); // (round PERF: the layer's own cells - its update paths)
    source += kBody;
    source += "#define LL_RAYS FRONT_RAYS\n"; // (round BIND: the bounce's rays - vulkan_light_list.h light_bounce_glsl)
    source += light_bounce_glsl();
    source += kBodyTail;
    return source;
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
                                           .flags = pipeline_statistics_flags(), // (round REUSE: with frame_profile)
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
    if (made != VK_SUCCESS) {
        *error = "vkCreateComputePipelines failed";
        return VK_NULL_HANDLE;
    }
    log_pipeline_statistics(device, pipeline, source); // (round REUSE: with frame_profile)
    return pipeline;
}

// The layout, the sampler and the pipeline wanted (made on first use; `step` the pass's step). False (reported once): they
// can't be made.
VkPipeline ensure_pipeline(Backend& state, bool cloud_map, Step step, std::string* error)
{
    FrontState& own = front_state();
    const VkDevice device = state.context.device();
    if (own.set_layout == VK_NULL_HANDLE) {
        std::array<VkDescriptorSetLayoutBinding, kBindingCount> bindings{};
        for (uint32_t binding = 0; binding < kBindingCount; ++binding) {
            core::at(bindings, binding) = {.binding = binding,
                                           .descriptorType = binding_type(binding),
                                           .descriptorCount = 1,
                                           .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
                                           .pImmutableSamplers = nullptr};
        }
        const VkDescriptorSetLayoutCreateInfo set_info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                       .pNext = nullptr,
                                                       .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                                       .bindingCount = kBindingCount,
                                                       .pBindings = bindings.data()};
        if (vkCreateDescriptorSetLayout(device, &set_info, nullptr, &own.set_layout) != VK_SUCCESS) {
            own.set_layout = VK_NULL_HANDLE;
            *error = "vkCreateDescriptorSetLayout failed";
            return VK_NULL_HANDLE;
        }
    }
    if (own.layout == VK_NULL_HANDLE) {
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
            return VK_NULL_HANDLE;
        }
    }
    if (own.sampler == VK_NULL_HANDLE) {
        VkSamplerCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        info.magFilter = VK_FILTER_NEAREST;
        info.minFilter = VK_FILTER_NEAREST;
        info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(device, &info, nullptr, &own.sampler) != VK_SUCCESS) {
            own.sampler = VK_NULL_HANDLE;
            *error = "vkCreateSampler failed";
            return VK_NULL_HANDLE;
        }
    }
    VkPipeline& pipeline = core::at(own.pipelines, (static_cast<std::size_t>(step) * 2U) + (cloud_map ? 1U : 0U));
    if (pipeline == VK_NULL_HANDLE) {
        pipeline = make_compute(device, own.layout, shader_source(cloud_map, step), error);
    }
    return pipeline;
}

// (round SQUARES2) The spatial filter's layout and its pass `step` (0: taps 1 pixel apart, 1: 2) - made on first use.
constexpr std::array<uint32_t, 4> kFilterBindings{kBindingBlock, kBindingDrawn, kBindingLightNow, kBindingLightBefore};
VkPipeline ensure_filter(Backend& state, std::size_t step, std::string* error)
{
    FrontState& own = front_state();
    const VkDevice device = state.context.device();
    if (own.filter_set_layout == VK_NULL_HANDLE) {
        std::array<VkDescriptorSetLayoutBinding, kFilterBindings.size()> bindings{};
        for (std::size_t k = 0; k < bindings.size(); ++k) {
            const uint32_t binding = core::at(kFilterBindings, k);
            core::at(bindings, k) = {.binding = binding,
                                     .descriptorType = binding_type(binding),
                                     .descriptorCount = 1,
                                     .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
                                     .pImmutableSamplers = nullptr};
        }
        const VkDescriptorSetLayoutCreateInfo set_info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                                       .pNext = nullptr,
                                                       .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
                                                       .bindingCount = static_cast<uint32_t>(bindings.size()),
                                                       .pBindings = bindings.data()};
        if (vkCreateDescriptorSetLayout(device, &set_info, nullptr, &own.filter_set_layout) != VK_SUCCESS) {
            own.filter_set_layout = VK_NULL_HANDLE;
            *error = "vkCreateDescriptorSetLayout failed (the filter's)";
            return VK_NULL_HANDLE;
        }
    }
    if (own.filter_layout == VK_NULL_HANDLE) {
        const VkPipelineLayoutCreateInfo layout_info{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                     .pNext = nullptr,
                                                     .flags = 0,
                                                     .setLayoutCount = 1,
                                                     .pSetLayouts = &own.filter_set_layout,
                                                     .pushConstantRangeCount = 0,
                                                     .pPushConstantRanges = nullptr};
        if (vkCreatePipelineLayout(device, &layout_info, nullptr, &own.filter_layout) != VK_SUCCESS) {
            own.filter_layout = VK_NULL_HANDLE;
            *error = "vkCreatePipelineLayout failed (the filter's)";
            return VK_NULL_HANDLE;
        }
    }
    VkPipeline& pipeline = core::at(own.filter_pipelines, step);
    if (pipeline == VK_NULL_HANDLE) {
        const std::string source = std::string("#version 460\n#define FILTER_STEP ") + std::to_string(1U << step) + "\n" +
                                   kBlockGlsl + kFilterGlsl;
        pipeline = make_compute(device, own.filter_layout, source, error);
    }
    return pipeline;
}

bool ensure_timing(Backend& state, Timing& timing)
{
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

void collect_timing(Backend& state, FrontState& own, uint32_t slot)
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
    timing.sum_ms += static_cast<double>(ticks.back() - ticks.front()) * timing.period_ns / kNsPerMs;
    if (++timing.measured >= kTimingReport) {
        own.last_ms = timing.sum_ms / timing.measured;
        get_log("front layer: %.3f ms a frame on the device over the last %u (%ux%u; the see-through draws' depth and "
                "their light; %.1f see-through draws a view)",
                own.last_ms, timing.measured, own.width, own.height,
                static_cast<double>(timing.draws) / static_cast<double>(timing.measured));
        timing.sum_ms = 0.0;
        timing.measured = 0;
        timing.draws = 0;
    }
}

class FrontListener final : public rt::ViewListener {
public:
    [[nodiscard]] int order() const override { return rt::ViewOrder::kFrontLayer; }
    void opaque_drawn(const rt::ViewDrawn& view) override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        if (!state.device_made || !state.draws_made) {
            return;
        }
        (void)record_front_layer_pass(state, view);
    }
};

FrontListener& listener()
{
    static FrontListener instance;
    return instance;
}

} // namespace

void install_front_layer() { rt::add_view_listener(&listener()); }

void uninstall_front_layer() { rt::remove_view_listener(&listener()); }

void release_front_layer(Backend& state)
{
    FrontState& own = front_state();
    const VkDevice device = state.context.device();
    if (device != VK_NULL_HANDLE) {
        for (const VkPipeline pipeline : own.pipelines) {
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
        for (const VkPipeline pipeline : own.filter_pipelines) {
            if (pipeline != VK_NULL_HANDLE) {
                vkDestroyPipeline(device, pipeline, nullptr);
            }
        }
        if (own.filter_layout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device, own.filter_layout, nullptr);
        }
        if (own.filter_set_layout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device, own.filter_set_layout, nullptr);
        }
        if (own.sampler != VK_NULL_HANDLE) {
            vkDestroySampler(device, own.sampler, nullptr);
        }
        if (own.timing.pool != VK_NULL_HANDLE) {
            vkDestroyQueryPool(device, own.timing.pool, nullptr);
        }
    }
    for (DeviceBuffer* queue : {&own.tail, &own.bounce, &own.shade, &own.reservoirs[0], &own.reservoirs[1],
                                 &core::at(own.bounce_reservoirs, 0), &core::at(own.bounce_reservoirs, 1)}) {
        if (queue->buffer != VK_NULL_HANDLE) {
            state.memory.destroy_buffer(queue);
        }
    }
    own = FrontState{};
}

bool record_front_layer_pass(Backend& state, const rt::ViewDrawn& view)
{
    FrontState& own = front_state();
    if (own.failed || !state.context.ray_tracing_enabled()) {
        return false;
    }
    const SceneView scene = current_scene(state);
    FrameLightList list;
    if (scene.tlas == VK_NULL_HANDLE || scene.geometry == VK_NULL_HANDLE || scene.instances_address == 0 ||
        !state.materials.ready() || state.materials.descriptor_set() == VK_NULL_HANDLE ||
        !restir_gi_frame_lights(state, &list)) {
        return false;
    }
    if (own.layout != VK_NULL_HANDLE && own.material_layout != state.materials.layout()) {
        return false;
    }
    CloudShadowMap cloud_map;
    const bool map_now = cloud_shadow_map(state, &cloud_map);
    std::string error;
    const VkPipeline pipeline = ensure_pipeline(state, map_now, Step::kLight, &error);
    const VkPipeline bounce_pipeline =
        pipeline == VK_NULL_HANDLE ? VK_NULL_HANDLE : ensure_pipeline(state, map_now, Step::kBounce, &error);
    const VkPipeline reuse_pipeline =
        bounce_pipeline == VK_NULL_HANDLE ? VK_NULL_HANDLE : ensure_pipeline(state, map_now, Step::kBounceReuse, &error);
    const VkPipeline tail_pipeline =
        reuse_pipeline == VK_NULL_HANDLE ? VK_NULL_HANDLE : ensure_pipeline(state, map_now, Step::kTail, &error);
    // (round TAIL) the tail's shade passes - a ray's each - and its finish
    std::array<VkPipeline, 4> shade_pipelines{};
    bool shade_made = tail_pipeline != VK_NULL_HANDLE;
    for (std::size_t k = 0; k < shade_pipelines.size() && shade_made; ++k) {
        core::at(shade_pipelines, k) =
            ensure_pipeline(state, map_now, static_cast<Step>(static_cast<std::size_t>(Step::kTailShade0) + k), &error);
        shade_made = core::at(shade_pipelines, k) != VK_NULL_HANDLE;
    }
    std::array<VkPipeline, 2> filter_pipelines{};
    for (std::size_t k = 0; k < filter_pipelines.size() && shade_made; ++k) {
        core::at(filter_pipelines, k) = ensure_filter(state, k, &error);
        shade_made = core::at(filter_pipelines, k) != VK_NULL_HANDLE;
    }
    if (pipeline == VK_NULL_HANDLE || bounce_pipeline == VK_NULL_HANDLE || reuse_pipeline == VK_NULL_HANDLE ||
        tail_pipeline == VK_NULL_HANDLE || !shade_made) {
        own.failed = true;
        if (first_report(state, kReportPipeline)) {
            get_log("front layer: its pass couldn't be made (%s) - see-through surfaces keep their own light", error.c_str());
        }
        return false;
    }
    view_matrix::Matrix to_world{};
    view_matrix::Matrix to_pixel{};
    if (!view_matrix::pixel_to_world(view, &to_world) || !view_matrix::invert(to_world, &to_pixel)) {
        return false;
    }
    const bool timed = ensure_timing(state, own.timing);
    const auto slot = static_cast<uint32_t>(own.passes % kTimingSlots);
    if (timed) {
        collect_timing(state, own, slot);
        VkCommandBuffer commands = outside_pass(state);
        vkCmdResetQueryPool(commands, own.timing.pool, slot * 2, 2);
        vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, own.timing.pool, slot * 2);
    }
    // 1. the see-through draws' depth
    FrontLayerImages images;
    bool depth_made = false;
    {
        // (round LW2) each step its own GPU marker - the frame profile's and a lost device's places
        const FrameStep step(state.frames, outside_pass(state), gpu_markers::section::kFrontDepth);
        depth_made = surface_light_front_prepass(state, &images);
    }
    if (!depth_made) {
        if (timed) {
            vkCmdWriteTimestamp(outside_pass(state), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, own.timing.pool, (slot * 2) + 1);
        }
        return false;
    }
    // 2. its light
    const Extent extent{.width = images.light.front()->extent.width, .height = images.light.front()->extent.height};
    std::array<uint32_t, 4> rect = view.rect;
    core::at(rect, 0) = std::min(core::at(rect, 0), extent.width);
    core::at(rect, 1) = std::min(core::at(rect, 1), extent.height);
    core::at(rect, 2) = std::min(core::at(rect, 2), extent.width - core::at(rect, 0));
    core::at(rect, 3) = std::min(core::at(rect, 3), extent.height - core::at(rect, 1));
    const uint32_t width = core::at(rect, 2);
    const uint32_t height = core::at(rect, 3);
    if (width == 0 || height == 0) {
        return false;
    }
    // (round GPU) the bounce and tail passes' queues: room for every pixel of the view (made again only when it grows);
    // (round TAIL) the tail's shade pass's
    const auto pixels = static_cast<VkDeviceSize>(width) * height;
    for (const auto& [queue, entry] : {std::pair{&own.bounce, kBounceEntryBytes}, std::pair{&own.tail, kTailEntryBytes},
                                       std::pair{&own.shade, kShadeEntryBytes}}) {
        const VkDeviceSize bytes = (queue == &own.shade ? kShadeHeadBytes : kQueueHeadBytes) + (entry * pixels);
        if (queue->buffer == VK_NULL_HANDLE || queue->bytes < bytes) {
            retire_buffer(state, queue);
            if (!state.memory.create_buffer(bytes,
                                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                                                VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                            BufferPlace::kDevice, queue)) {
                *queue = DeviceBuffer{};
                return false;
            }
        }
    }
    // (round REUSE) the reservoirs: a pixel's two words each (made again only when the view grows); (round SQUARES2) the
    // bounce's too
    for (DeviceBuffer* reservoirs : {&core::at(own.reservoirs, 0), &core::at(own.reservoirs, 1),
                                     &core::at(own.bounce_reservoirs, 0), &core::at(own.bounce_reservoirs, 1)}) {
        const VkDeviceSize bytes = kReservoirBytes * pixels;
        if (reservoirs->buffer == VK_NULL_HANDLE || reservoirs->bytes < bytes) {
            retire_buffer(state, reservoirs);
            own.reservoir_width = 0; // (no history in a new buffer)
            if (!state.memory.create_buffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, BufferPlace::kDevice, reservoirs)) {
                *reservoirs = DeviceBuffer{};
                return false;
            }
        }
    }
    const float exposure = rt::frame_pre_exposure();
    const bool history = images.history && own.before;
    const bool reservoir_history = history && own.reservoir_width == width && own.reservoir_height == height;
    FrontBlock block;
    block.to_world = view_matrix::column_major(to_world);
    block.prev_to_pixel = own.prev_to_pixel;
    block.prev_to_world = own.prev_to_world;
    block.eye = {core::at(view.camera.position, 0), core::at(view.camera.position, 1), core::at(view.camera.position, 2),
                 exposure};
    block.prev = {own.prev_exposure > 0.0F ? exposure / own.prev_exposure : 1.0F, history ? 1.0F : 0.0F,
                  kFrontLayerHistoryFrames, reservoir_history ? 1.0F : 0.0F};
    block.rect = {static_cast<int32_t>(core::at(rect, 0)), static_cast<int32_t>(core::at(rect, 1)),
                  static_cast<int32_t>(width), static_cast<int32_t>(height)};
    block.counts = {list.entries, static_cast<uint32_t>(state.frame & 0xFFFFFFFFULL), kFrontLayerCandidates,
                    list.cache_on ? 1U : 0U};
    block.instances = {static_cast<uint32_t>(scene.instances_address & 0xFFFFFFFFULL),
                       static_cast<uint32_t>(scene.instances_address >> 32U), scene.instances, list.cache_frame};
    block.sun = list.sun;
    block.sun_radiance = list.sun_radiance;
    block.sky = {list.sky_dist, (debug_terms() & debug_term::kFront) != 0U ? 1.0F : 0.0F, 0.0F, 0.0F};
    block.cache_cells = {list.cache_cells, 0.0F, 0.0F, 0.0F};
    block.pool = list.pool;
    block.grid = list.grid;
    if (map_now) {
        block.cloud_place = cloud_map.place;
        block.cloud_light = cloud_map.light;
    }
    std::array<uint8_t, sizeof(FrontBlock)> block_bytes{};
    std::memcpy(block_bytes.data(), &block, sizeof(block));
    const std::optional<RingSpan> block_span = state.ring.copy(block_bytes, kUniformAlignment);
    if (!block_span) {
        return false;
    }
    VkCommandBuffer commands = outside_pass(state);
    Memory::transition(commands, images.drawn, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    // (round SQUARES2: the light's bindings the accumulated light's - the history; the filter writes the light)
    std::array<Image*, 11> storage{images.opaque,         images.depth.front(), images.accum.front(), images.sun.front(),
                                   images.depth.back(),   images.accum.back(),  images.sun.back(),
                                   images.reflect.front(), images.reflect.back(), images.behind.front(),
                                   images.behind.back()};
    for (Image* image : storage) {
        Memory::transition(commands, image, VK_IMAGE_LAYOUT_GENERAL, true);
    }
    Memory::transition(commands, images.light.front(), VK_IMAGE_LAYOUT_GENERAL, true);
    Memory::transition(commands, images.light.back(), VK_IMAGE_LAYOUT_GENERAL, true);
    // (round GPU) the queues emptied, their dispatches (0, 1, 1) - after the last pass's reads of them (the barrier below
    // makes the fills visible to this pass)
    const VkMemoryBarrier tail_free{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                    .pNext = nullptr,
                                    .srcAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT |
                                                     VK_ACCESS_SHADER_WRITE_BIT,
                                    .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &tail_free, 0, nullptr, 0, nullptr);
    constexpr std::array<uint32_t, 4> kNoTail{0U, 1U, 1U, 0U};
    vkCmdUpdateBuffer(commands, own.tail.buffer, 0, sizeof(kNoTail), kNoTail.data());
    vkCmdUpdateBuffer(commands, own.bounce.buffer, 0, sizeof(kNoTail), kNoTail.data());
    constexpr std::array<uint32_t, 16> kNoShade{0U, 1U, 1U, 0U, 0U, 1U, 1U, 0U, 0U, 1U, 1U, 0U, 0U, 1U, 1U, 0U};
    vkCmdUpdateBuffer(commands, own.shade.buffer, 0, sizeof(kNoShade), kNoShade.data());
    const VkMemoryBarrier ready{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                .pNext = nullptr,
                                .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
                                .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                                                 VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_UNIFORM_READ_BIT};
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &ready,
                         0, nullptr, 0, nullptr);
    const VkWriteDescriptorSetAccelerationStructureKHR scene_info{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .pNext = nullptr,
        .accelerationStructureCount = 1,
        .pAccelerationStructures = &scene.tlas};
    const auto whole = [](VkBuffer buffer) { return VkDescriptorBufferInfo{.buffer = buffer, .offset = 0, .range = VK_WHOLE_SIZE}; };
    const VkDescriptorBufferInfo geometry_info{.buffer = scene.geometry, .offset = 0, .range = scene.geometry_bytes};
    const VkDescriptorBufferInfo block_info{.buffer = block_span->buffer, .offset = block_span->offset,
                                            .range = sizeof(FrontBlock)};
    const std::array<VkDescriptorBufferInfo, kListBuffers> list_buffers{
        whole(list.table),      whole(list.emitters),  whole(list.lamps),     whole(list.membership),
        whole(list.slots),      whole(list.sky_cells), whole(list.sky_alias), whole(list.cache)};
    const VkDescriptorImageInfo drawn_info{.sampler = own.sampler,
                                           .imageView = images.drawn->view,
                                           .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    std::array<VkDescriptorImageInfo, 11> storage_info{};
    for (std::size_t k = 0; k < storage.size(); ++k) {
        core::at(storage_info, k) = {.sampler = VK_NULL_HANDLE, .imageView = core::at(storage, k)->view,
                                     .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    }
    constexpr std::array<uint32_t, 11> kStorageBindings{kBindingOpaque,      kBindingDepthNow,     kBindingLightNow,
                                                        kBindingSunNow,      kBindingDepthBefore,  kBindingLightBefore,
                                                        kBindingSunBefore,   kBindingReflectNow,   kBindingReflectBefore,
                                                        kBindingBehindNow,   kBindingBehindBefore};
    std::vector<VkWriteDescriptorSet> writes;
    const auto add = [&writes](uint32_t binding, const VkDescriptorBufferInfo* buffer, const VkDescriptorImageInfo* image,
                               const void* next) {
        VkWriteDescriptorSet one{};
        one.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        one.pNext = next;
        one.dstBinding = binding;
        one.descriptorCount = 1;
        one.descriptorType = binding_type(binding);
        one.pBufferInfo = buffer;
        one.pImageInfo = image;
        writes.push_back(one);
    };
    add(kBindingScene, nullptr, nullptr, &scene_info);
    add(kBindingGeometry, &geometry_info, nullptr, nullptr);
    add(kBindingBlock, &block_info, nullptr, nullptr);
    add(kBindingDrawn, nullptr, &drawn_info, nullptr);
    for (std::size_t k = 0; k < storage.size(); ++k) {
        add(core::at(kStorageBindings, k), nullptr, &core::at(storage_info, k), nullptr);
    }
    for (uint32_t k = 0; k < kListBuffers; ++k) {
        add(kBindingList + k, &core::at(list_buffers, k), nullptr, nullptr);
    }
    if (map_now) {
        add(kBindingCloudMap, nullptr, &cloud_map.image, nullptr);
    }
    const VkDescriptorBufferInfo tail_info = whole(own.tail.buffer);
    add(kBindingTail, &tail_info, nullptr, nullptr);
    const VkDescriptorBufferInfo bounce_info = whole(own.bounce.buffer);
    add(kBindingBounce, &bounce_info, nullptr, nullptr);
    const VkDescriptorBufferInfo shade_info = whole(own.shade.buffer);
    add(kBindingShade, &shade_info, nullptr, nullptr);
    const VkDescriptorBufferInfo reservoirs_now = whole(core::at(own.reservoirs, own.reservoir_now).buffer);
    const VkDescriptorBufferInfo reservoirs_before = whole(core::at(own.reservoirs, own.reservoir_now ^ 1U).buffer);
    add(kBindingReservoirsNow, &reservoirs_now, nullptr, nullptr);
    add(kBindingReservoirsBefore, &reservoirs_before, nullptr, nullptr);
    const VkDescriptorBufferInfo bounce_reservoirs_now = whole(core::at(own.bounce_reservoirs, own.reservoir_now).buffer);
    const VkDescriptorBufferInfo bounce_reservoirs_before =
        whole(core::at(own.bounce_reservoirs, own.reservoir_now ^ 1U).buffer);
    add(kBindingBounceNow, &bounce_reservoirs_now, nullptr, nullptr);
    add(kBindingBounceBefore, &bounce_reservoirs_before, nullptr, nullptr);
    const VkDescriptorSet material_set = state.materials.descriptor_set();
    {
        const FrameStep light_step(state.frames, commands, gpu_markers::section::kFrontLight);
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, kMaterialSet, 1, &material_set, 0,
                                nullptr);
        vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, 0,
                                  static_cast<uint32_t>(writes.size()), writes.data());
        vkCmdDispatch(commands, (width + kGroupSide - 1) / kGroupSide, (height + kGroupSide - 1) / kGroupSide, 1);
    }
    // (round GPU) The queued pixels' passes, wavefront style (Laine et al. 2013; ReSTIR GI's continued paths, round
    // PERF5), each over its queue alone (an indirect dispatch), after what queued it: the traced bounces (a miss of the
    // radiance cache, an update tile's pixels) and the rest of their light, then the tail - the mirror and what is
    // behind, where the rest surface faces up (the water, level panes). The layer's pass no longer holds their traces,
    // hits and lights (its registers), and each runs densely over its own pixels - the mist's pixels that face no way up,
    // a trusted cell's, don't sit idle in their work groups.
    const auto queued_pass = [&](VkPipeline queued_pipeline, const DeviceBuffer& queue, VkDeviceSize head = 0) {
        const VkMemoryBarrier queued{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                     .pNext = nullptr,
                                     .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                                     .dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT |
                                                      VK_ACCESS_SHADER_WRITE_BIT};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &queued, 0,
                             nullptr, 0, nullptr);
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, queued_pipeline);
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, kMaterialSet, 1, &material_set, 0,
                                nullptr);
        vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.layout, 0,
                                  static_cast<uint32_t>(writes.size()), writes.data());
        vkCmdDispatchIndirect(commands, queue.buffer, head);
    };
    {
        const FrameStep bounce_step(state.frames, commands, gpu_markers::section::kFrontLight);
        queued_pass(bounce_pipeline, own.bounce);
        queued_pass(reuse_pipeline, own.bounce); // (round SQUARES2: the bounce reservoirs' spatial reuse, the pixels finished)
    }
    {
        const FrameStep tail_step(state.frames, commands, gpu_markers::section::kFrontTail);
        queued_pass(tail_pipeline, own.tail);
    }
    {
        // (round TAIL) the tail's hits lit - each ray's hits compacted by the trace pass, the rays in order - then the
        // pixels' outputs
        const FrameStep shade_step(state.frames, commands, gpu_markers::section::kFrontTailShade);
        for (std::size_t k = 0; k < shade_pipelines.size(); ++k) {
            queued_pass(core::at(shade_pipelines, k), own.shade, 16 * static_cast<VkDeviceSize>(k));
        }
    }
    {
        // (round SQUARES2) the spatial filter: the accumulated light into the last view's light image (free once the
        // passes above read the history - it is the history no more: `accum` is), then from there into this view's
        // light, what the draws read
        const FrameStep filter_step(state.frames, commands, gpu_markers::section::kFrontLight);
        const std::array<std::pair<Image*, Image*>, 2> passes{std::pair{images.accum.front(), images.light.back()},
                                                               std::pair{images.light.back(), images.light.front()}};
        for (std::size_t k = 0; k < passes.size(); ++k) {
            const VkMemoryBarrier before{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                         .pNext = nullptr,
                                         .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                                         .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                                 &before, 0, nullptr, 0, nullptr);
            const VkDescriptorImageInfo source{.sampler = VK_NULL_HANDLE, .imageView = core::at(passes, k).first->view,
                                               .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
            const VkDescriptorImageInfo target{.sampler = VK_NULL_HANDLE, .imageView = core::at(passes, k).second->view,
                                               .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
            std::vector<VkWriteDescriptorSet> filter_writes;
            for (const VkWriteDescriptorSet& write : writes) {
                if (write.dstBinding == kBindingBlock || write.dstBinding == kBindingDrawn) {
                    filter_writes.push_back(write);
                }
            }
            for (const auto& [binding, info] : {std::pair{kBindingLightNow, &source}, std::pair{kBindingLightBefore, &target}}) {
                VkWriteDescriptorSet one{};
                one.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                one.dstBinding = binding;
                one.descriptorCount = 1;
                one.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
                one.pImageInfo = info;
                filter_writes.push_back(one);
            }
            vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, core::at(filter_pipelines, k));
            vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_COMPUTE, own.filter_layout, 0,
                                      static_cast<uint32_t>(filter_writes.size()), filter_writes.data());
            vkCmdDispatch(commands, (width + kGroupSide - 1) / kGroupSide, (height + kGroupSide - 1) / kGroupSide, 1);
        }
    }
    const VkMemoryBarrier written{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                  .pNext = nullptr,
                                  .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                                  .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &written,
                         0, nullptr, 0, nullptr);
    Memory::transition(commands, images.drawn, images.drawn->resting);
    if (timed) {
        vkCmdWriteTimestamp(commands, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, own.timing.pool, (slot * 2) + 1);
        core::at(own.timing.pending, slot) = state.frames.serial();
    }
    state.bound = BoundState{};
    const uint64_t serial = state.frames.serial();
    images.drawn->used = serial;
    for (Image* image : storage) {
        image->used = serial;
    }
    images.light.front()->used = serial;
    images.light.back()->used = serial;
    own.prev_to_world = block.to_world;
    own.prev_to_pixel = view_matrix::column_major(to_pixel);
    own.prev_exposure = exposure;
    own.before = true;
    own.reservoir_now ^= 1U;
    own.reservoir_width = width;
    own.reservoir_height = height;
    own.width = width;
    own.height = height;
    own.timing.draws += images.draws;
    ++own.passes;
    surface_light_front_lit();
    if (first_report(state, kReportFirst)) {
        get_log("front layer: the first see-through surfaces lit by the light list (%ux%u, %u lights listed, %u candidates "
                "a pixel into its reservoir, the clouds' shadow %s)",
                width, height, list.entries, kFrontLayerCandidates, map_now ? "on the disc" : "none");
    }
    return true;
}

void forget_front_layer_history_locked()
{
    FrontState& own = front_state();
    own.before = false;
    own.reservoir_width = 0;
    own.reservoir_height = 0;
}

FrontLayerStats front_layer_stats()
{
    const std::scoped_lock lock(backend().mutex);
    const FrontState& own = front_state();
    return {.passes = own.passes, .gpu_ms = own.last_ms, .width = own.width, .height = own.height};
}

} // namespace render::vulkan
