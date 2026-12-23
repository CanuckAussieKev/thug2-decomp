// NOT ORIGINAL - round DENOISE: the renderer's own denoiser for ReSTIR's light inputs (vulkan_denoise.h;
// docs/design/vulkan.md "Round DENOISE: our own denoiser").
#include "gpu_vulkan/vulkan_denoise.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <vector>
#include <volk.h>

#include "base/core/checked_index.h"
#include "engine/gfx/gpu_markers.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/gfx/rt_dev.h"
#include "engine/gfx/rt_scene.h"
#include "gpu_vulkan/gpu_vulkan.h"
#include "gpu_vulkan/vulkan_backend.h"
#include "gpu_vulkan/vulkan_frames.h"
#include "gpu_vulkan/vulkan_front_layer.h"
#include "gpu_vulkan/vulkan_layer_tiles.h"
#include "gpu_vulkan/vulkan_light_list.h"
#include "gpu_vulkan/vulkan_memory.h"
#include "gpu_vulkan/vulkan_motion.h"
#include "gpu_vulkan/vulkan_pass_profile.h"
#include "gpu_vulkan/vulkan_restir_gi.h"
#include "gpu_vulkan/vulkan_ring.h"
#include "gpu_vulkan/vulkan_rt_glsl.h"
#include "gpu_vulkan/vulkan_rt_scene.h"
#include "gpu_vulkan/vulkan_surface_light.h"
#include "gpu_vulkan/vulkan_upscale.h"
#include "gpu_vulkan/vulkan_view_matrix.h"
#include "platform/run_log.h"

namespace render::vulkan {

namespace {

constexpr uint64_t kReportPipeline = 0x444E0001U;
constexpr uint64_t kReportFirst = 0x444E0002U;
constexpr uint64_t kReportImages = 0x444E0003U;

// The bindings (push descriptors, set 0).
constexpr uint32_t kBindingBlock = 0;
constexpr uint32_t kBindingDepth = 1;     // the prepass's depth (R32F: the inputs')
constexpr uint32_t kBindingDiffuse = 2;   // the lamps input (read by the pre-pass, written by the last a-trous pass)
constexpr uint32_t kBindingSpecular = 3;  // the specular input (the same)
constexpr uint32_t kBindingLampsOn = 4;   // the lamps on the traced albedo (written by the last pass)
constexpr uint32_t kBindingHit = 5;       // ReSTIR GI's specular hit distance (R16F)
constexpr uint32_t kBindingDiffuseNow = 6; // the histories (RGBA32UI: accum_words) - this view's, written
constexpr uint32_t kBindingSpecularNow = 7;
constexpr uint32_t kBindingGeometryNow = 8; // each pixel's depth, normal and roughness (RG32UI) - this view's
constexpr uint32_t kBindingDiffuseBefore = 9; // ... the last view's, read
constexpr uint32_t kBindingSpecularBefore = 10;
constexpr uint32_t kBindingGeometryBefore = 11;
constexpr uint32_t kBindingWorkFrom = 12; // the work images (RGBA32UI: both signals' rgb and variance, halves): a pass's
constexpr uint32_t kBindingWorkTo = 13;   // source and its target
constexpr uint32_t kBindingMotion = 14;  // (round DENOISE2) the view's motion (vulkan_motion.h: RGBA16F, its target's size)
constexpr uint32_t kBindingCount = 15;
constexpr uint32_t kGroupSide = 8;
constexpr VkDeviceSize kUniformAlignment = 256;
constexpr VkDeviceSize kGuideBytes = 16; // (a uvec4 a pixel)

// The tuning, in one place (the shader's block, `tune`).
constexpr float kLuminanceSigma = 4.0F;     // SVGF's sigma_l: the luminance weight's width in the variance's deviations
constexpr float kPreRadiusDiffuse = 8.0F;   // the pre-pass's disc (pixels of the view)
constexpr float kPreRadiusSpecular = 8.0F;  // ... the specular's at a lobe of roughness 0.5 and more (less below)
// The frames of the accumulated mean whose errors are counted as independent in its variance (the luminance weight's):
// ReSTIR's reservoirs keep a sample up to 20 frames and hand it to neighbours - a longer history's error falls slower.
constexpr float kIndependentFrames = 16.0F;

// The block every pass reads (std140).
struct DenoiseBlock {
    std::array<float, 16> to_world{};      // (pixel x, pixel y, depth, 1) -> world, column-major
    std::array<float, 16> prev_to_pixel{}; // world -> the last view's (pixel x, pixel y, depth, w)
    std::array<float, 16> prev_to_world{}; // the last view's (pixel x, pixel y, depth, 1) -> world
    std::array<float, 4> eye{};            // xyz the camera; w the frame's pre-exposure
    std::array<float, 4> prev_eye{};       // xyz the last view's camera
    std::array<float, 4> prev{};           // x this frame's pre-exposure over the last view's, y 1: history, z the slow
                                           // history's frames (most), w the frame (the pre-pass's turn)
    std::array<int32_t, 4> rect{};         // the view: x, y, width, height (target pixels)
    std::array<uint32_t, 4> guide{};       // xy the guides' device address, z this frame's stamp
    std::array<float, 4> tune{};           // x the luminance sigma, y / z the pre-pass's radii, w the independent frames
    std::array<float, 4> prev_forward{};   // (round DENOISE2) xyz the last view's forward; w 1: the view's motion bound
    std::array<uint32_t, 4> tiles{};       // (round U1 LAYERS) xy the layer's tile list (vulkan_layer_tiles.h), z the layer
};
static_assert(sizeof(DenoiseBlock) == (3 * 64) + (8 * 16), "the shader's block (std140)");

constexpr const char* kHistoryGlsl = R"(
// (round DENOISE - vulkan_denoise.h denoise_history_glsl) The temporal stage every denoiser here shares (the front layer's
// light, the light inputs'): a slow history and a fast one beside it (NRD's ReBLUR and RELAX), the fast one's luminance's
// second moment its noise; where the slow mean leaves the fast one by more than DENOISE_ANTILAG_SIGMAS of a frame's
// deviation, the light has changed - a lamp switched, a shadow moved - and the slow history starts again from the fast
// one (A-SVGF's adaptive history, Schied et al. 2018, with RELAX's fast history for the temporal gradient). Not a clamp:
// the history's length is cut, the value is the fast history's own. (Round DENOISE2) The fast window's frames are one
// sample, not DENOISE_FAST_FRAMES: ReSTIR keeps a sample in a pixel's reservoir longer than the window (up to 20 frames),
// so the fast mean wanders as far as one frame does - counted as 6 independent ones, its noise read as a change of light
// and the slow history restarted on a surface that hadn't changed (0.04 % of the pixels a frame at Training: specks).
const float DENOISE_FAST_FRAMES = @FAST@;
const float DENOISE_ANTILAG_SIGMAS = @SIGMAS@;
float denoise_luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
// The accumulated light's words: the slow mean's rgb and its frames, the fast mean's rgb and its luminance's second
// moment - halves, pre-exposed (65504 at most: the frame's range); (round DENOISE2) the moment as its root - a frame's
// light past 256 overflowed its square: the variance 0 on the brightest samples, which the a-trous then kept as specks.
uvec4 accum_words(vec3 slow, float frames, vec3 fast, float moment)
{
    slow = min(max(slow, vec3(0.0)), vec3(65504.0));
    fast = min(max(fast, vec3(0.0)), vec3(65504.0));
    return uvec4(packHalf2x16(slow.rg), packHalf2x16(vec2(slow.b, frames)), packHalf2x16(fast.rg),
                 packHalf2x16(vec2(fast.b, min(sqrt(max(moment, 0.0)), 65504.0))));
}
void accum_of(uvec4 w, out vec3 slow, out float frames, out vec3 fast, out float moment)
{
    vec2 b = unpackHalf2x16(w.y);
    vec2 d = unpackHalf2x16(w.w);
    slow = vec3(unpackHalf2x16(w.x), b.x);
    frames = b.y;
    fast = vec3(unpackHalf2x16(w.z), d.x);
    moment = d.y * d.y;
}
// One frame `now` into the histories: `frames` the slow history's frames before it (the caller's cap - 1 at most; 0: no
// history), cut back where the anti-lag restarts it - the slow mean then weighs `now` by 1 / (frames + 1).
void history_step(vec3 now, inout vec3 slow, inout float frames, inout vec3 fast, inout float moment)
{
    float w_fast = 1.0 / (min(frames, DENOISE_FAST_FRAMES - 1.0) + 1.0);
    fast = mix(fast, now, w_fast);
    float l_now = denoise_luma(now);
    moment = mix(moment, l_now * l_now, w_fast);
    if (frames >= DENOISE_FAST_FRAMES) {
        float l_fast = denoise_luma(fast);
        float spread = sqrt(max(moment - l_fast * l_fast, 0.0));
        if (abs(denoise_luma(slow) - l_fast) > DENOISE_ANTILAG_SIGMAS * spread) {
            slow = fast; // (the slow history from the fast one's frames on)
            frames = DENOISE_FAST_FRAMES - 1.0;
        }
    }
    float w = 1.0 / (frames + 1.0);
    slow = mix(slow, now, w);
}
)";

constexpr const char* kCommonGlsl = R"(
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require
layout(local_size_x = 8, local_size_y = 8) in;
layout(std140, set = 0, binding = 0) uniform DenoiseBlock {
    mat4 to_world;
    mat4 prev_to_pixel;
    mat4 prev_to_world;
    vec4 eye;
    vec4 prev_eye;
    vec4 prev;
    ivec4 rect;
    uvec4 guide;
    vec4 tune;
    vec4 prev_forward;
    uvec4 tiles;
} pass;
layout(push_constant) uniform Iteration { ivec4 it; }; // x the taps' step (pixels), y 1: the last pass
layout(set = 0, binding = 1, r32f) uniform readonly image2D u_depth;
layout(set = 0, binding = 2, rgba16f) uniform image2D io_diffuse;
layout(set = 0, binding = 3, rgba16f) uniform image2D io_specular;
layout(set = 0, binding = 4, rgba16f) uniform image2D io_lamps_on;
layout(set = 0, binding = 5, r16f) uniform readonly image2D u_hit;
layout(set = 0, binding = 6, rgba32ui) uniform uimage2D diffuse_now;
layout(set = 0, binding = 7, rgba32ui) uniform uimage2D specular_now;
layout(set = 0, binding = 8, rg32ui) uniform uimage2D geometry_now;
layout(set = 0, binding = 9, rgba32ui) uniform readonly uimage2D diffuse_before;
layout(set = 0, binding = 10, rgba32ui) uniform readonly uimage2D specular_before;
layout(set = 0, binding = 11, rg32ui) uniform readonly uimage2D geometry_before;
// the work images: both signals, each its rgb and its variance as halves (work_words)
layout(set = 0, binding = 12, rgba32ui) uniform readonly uimage2D work_from;
layout(set = 0, binding = 13, rgba32ui) uniform writeonly uimage2D work_to;
// (round DENOISE2) the view's motion: xy the move to where the point was the frame before (0 - 1 of the view), w its depth
// in the view then (0: none - the clear, a draw without it); x MOTION_NONE where no draw wrote it
layout(set = 0, binding = 14, rgba16f) uniform readonly image2D u_motion;
const float MOTION_NONE = 999.0;
// a pixel whose motion leaves the camera's reprojection of its point by more than this (pixels) moved itself (the
// motion's halves keep a few hundredths of a pixel at a frame's moves)
const float MOTION_OWN = 0.5;
// ReSTIR GI's guides (vulkan_denoise.h DenoiseGuide)
layout(buffer_reference, buffer_reference_align = 16, scalar) readonly buffer Guides { uvec4 rows[]; };

const float PI = 3.14159265358979;
// The tests a neighbour or a history pixel passes to be this surface: its point within PLANE_SHARE of the distance
// (+ PLANE_FLOOR units) of this surface's plane, its normal within NORMAL_AGREE (ReSTIR DI's temporal test: cos 0.9).
const float PLANE_SHARE = 0.01;
const float PLANE_FLOOR = 0.25;
const float NORMAL_AGREE = 0.9;
// (the firefly pass) a neighbour's specular is of this surface's lobe within this much roughness; the boiling filter's
// bound (vulkan_light_list.h kRestirBoilingStrength - RTXDI's)
const float ROUGH_AGREE = 0.2;
const float BOILING_BOUND = 10.0 / @BOILING@ - 9.0;
// A history this short (frames) has its variance from its neighbourhood (SVGF).
const float SHORT_HISTORY = 4.0;
// The normal weight's exponents: the diffuse's (a wide lobe - the surface maps' bumps kept), the specular's at a lobe of
// roughness 1 (tighter with the lobe: SPECULAR_NORMAL_POWER / GGX alpha)
const float DIFFUSE_NORMAL_POWER = 32.0;
const float SPECULAR_NORMAL_POWER = 32.0;
// The specular is filtered with taps up to this x GGX alpha pixels apart (a mirror not at all: its reflection is sharp)
const float SPECULAR_STEP_REACH = 64.0;
const uint GEOMETRY_VALID = 0x80000000u;
const float MISS_DISTANCE = 65000.0; // (GI's hit distance where its ray met nothing: 65504)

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
vec3 good3(vec3 v) { return any(isnan(v)) || any(isinf(v)) ? vec3(0.0) : v; }
bool inside(ivec2 q) { return all(greaterThanEqual(q, pass.rect.xy)) && all(lessThan(q, pass.rect.xy + pass.rect.zw)); }
vec3 world_at(mat4 m, ivec2 q, float z)
{
    vec4 w = m * vec4(vec2(q) + 0.5, z, 1.0);
    return w.xyz / w.w;
}
// (round DENOISE2) Where the pixel's point was the frame before, by the view's motion where a draw wrote it (a moving
// object's - the skater's), else the point itself (the world, which doesn't move): `then` that point, `clip` its place in
// the last view (pixel x, pixel y, -, w) for history_at; true when it moved (its motion not the camera's).
bool point_then(ivec2 p, vec3 at, out vec3 then, out vec4 clip)
{
    then = at;
    clip = pass.prev_to_pixel * vec4(at, 1.0);
    if (!(pass.prev_forward.w > 0.5)) {
        return false;
    }
    vec4 m = imageLoad(u_motion, p);
    if (!(m.x < MOTION_NONE) || !(m.w > 0.0)) {
        return false;
    }
    vec2 px = vec2(p) + 0.5 + m.xy * vec2(pass.rect.zw);
    vec4 a = pass.prev_to_world * vec4(px, 0.5, 1.0); // (a point on that pixel's ray in the last view)
    vec3 ray = a.xyz / a.w - pass.prev_eye.xyz;
    float along = abs(dot(ray, pass.prev_forward.xyz)); // (the view's z axis: forward or back, its clip w the distance along it)
    if (!(along > 0.0)) {
        return false;
    }
    // (the world's own - where the camera's move alone puts it within MOTION_OWN pixels: reprojected exactly as before)
    if (clip.w > 0.0 && distance(px, clip.xy / clip.w) <= MOTION_OWN) {
        return false;
    }
    then = pass.prev_eye.xyz + ray * (m.w / along);
    clip = vec4(px, 0.0, 1.0);
    return true;
}
// A pixel's surface from the prepass's depth and ReSTIR GI's guide row (this frame's stamp): its depth, point, shading
// normal, roughness and albedo.
struct Px {
    bool valid;
    float z;
    vec3 at;
    vec3 n;
    float rough;
    vec3 albedo;
};
Px pixel_at(ivec2 q)
{
    Px s = Px(false, 1.0, vec3(0.0), vec3(0.0, 1.0, 0.0), 1.0, vec3(0.0));
    if (!inside(q)) {
        return s;
    }
    float z = imageLoad(u_depth, q).r;
    if (!(z < 1.0)) {
        return s;
    }
    uvec4 g = Guides(pass.guide.xy).rows[uint((q.y - pass.rect.y) * pass.rect.z + (q.x - pass.rect.x))];
    if (g.z != pass.guide.z) {
        return s;
    }
    vec4 a = unpackUnorm4x8(g.y);
    s.valid = true;
    s.z = z;
    s.at = world_at(pass.to_world, q, z);
    s.n = oct_decode(unpackSnorm2x16(g.x));
    s.albedo = a.rgb * a.rgb;
    s.rough = a.a;
    return s;
}
// The geometry image (RG32UI): the depth's bits, and the normal (octahedral, 12 bits a side), the roughness (7 bits),
// valid - the point found again through the view's matrix
uint geometry_word(vec3 n, float rough)
{
    uvec2 e = uvec2(round(clamp(oct_encode(n) * 0.5 + 0.5, 0.0, 1.0) * 4095.0));
    return e.x | (e.y << 12) | (uint(round(clamp(rough, 0.0, 1.0) * 127.0)) << 24) | GEOMETRY_VALID;
}
bool geometry_of(uvec2 g, ivec2 q, mat4 m, out vec3 at, out vec3 n, out float rough)
{
    at = world_at(m, q, uintBitsToFloat(g.x));
    n = oct_decode(vec2(float(g.y & 4095u), float((g.y >> 12) & 4095u)) / 4095.0 * 2.0 - 1.0);
    rough = float((g.y >> 24) & 127u) / 127.0;
    return (g.y & GEOMETRY_VALID) != 0u;
}
bool geometry_now_at(ivec2 q, out vec3 at, out vec3 n, out float rough)
{
    return geometry_of(imageLoad(geometry_now, q).xy, q, pass.to_world, at, n, rough);
}
// The work words: the diffuse's rgb and variance, the specular's - halves
uvec4 work_words(vec4 d, vec4 s)
{
    d = clamp(d, vec4(-65504.0), vec4(65504.0));
    s = clamp(s, vec4(-65504.0), vec4(65504.0));
    return uvec4(packHalf2x16(d.rg), packHalf2x16(d.ba), packHalf2x16(s.rg), packHalf2x16(s.ba));
}
void work_of(uvec4 w, out vec4 d, out vec4 s)
{
    d = vec4(unpackHalf2x16(w.x), unpackHalf2x16(w.y));
    s = vec4(unpackHalf2x16(w.z), unpackHalf2x16(w.w));
}
// How far a point may lie off this surface's plane and still be it
float plane_reach(float dist) { return PLANE_SHARE * dist + PLANE_FLOOR; }
// A neighbour's weight by its surface: its distance off the plane (fading to 0 at the reach) and its normal (`power`)
float surface_weight(vec3 at, vec3 n, float reach, vec3 q_at, vec3 q_n, float power)
{
    float off = abs(dot(q_at - at, n)) / reach;
    return max(1.0 - off, 0.0) * pow(max(dot(n, q_n), 0.0), power);
}
float specular_power(float rough) { return SPECULAR_NORMAL_POWER / max(rough * rough, 0.05); }
)";

// 0. The firefly pass: the geometry image written; each signal's outliers brought down to the boiling filter's bound
// (RTXDI's rule, the reservoirs' restir_boiling: over 10 / strength - 9 x the non-zero mean of the same surface's 5 x 5
// neighbours, the pixel itself left out) - the inputs into the work image.
constexpr const char* kFireflyGlsl = R"(
void main()
{
    ivec2 local; // (round U1 LAYERS: the layer's tiles - vulkan_layer_tiles.h)
    if (!layer_pixel(pass.tiles.xy, local) || any(greaterThanEqual(local, pass.rect.zw))) {
        return;
    }
    ivec2 p = pass.rect.xy + local;
    Px c = pixel_at(p);
    imageStore(geometry_now, p, c.valid ? uvec4(floatBitsToUint(c.z), geometry_word(c.n, c.rough), 0u, 0u) : uvec4(0u));
    vec3 d = good3(imageLoad(io_diffuse, p).rgb);
    vec3 s = good3(imageLoad(io_specular, p).rgb);
    float l_d = denoise_luma(d);
    float l_s = denoise_luma(s);
    if (c.valid) {
        float reach = plane_reach(length(c.at - pass.eye.xyz));
        vec2 d_m = vec2(0.0); // (the non-zero luminances' sum and count)
        vec2 s_m = vec2(0.0);
        for (int j = -2; j <= 2; ++j) {
            for (int i = -2; i <= 2; ++i) {
                ivec2 q = p + ivec2(i, j);
                if (i == 0 && j == 0) {
                    continue;
                }
                Px t = pixel_at(q);
                if (!t.valid || abs(dot(t.at - c.at, c.n)) > reach || dot(t.n, c.n) < NORMAL_AGREE) {
                    continue;
                }
                float l = denoise_luma(good3(imageLoad(io_diffuse, q).rgb));
                d_m += l > 0.0 ? vec2(l, 1.0) : vec2(0.0);
                if (abs(t.rough - c.rough) <= ROUGH_AGREE) {
                    l = denoise_luma(good3(imageLoad(io_specular, q).rgb));
                    s_m += l > 0.0 ? vec2(l, 1.0) : vec2(0.0);
                }
            }
        }
        float d_most = BOILING_BOUND * d_m.x / max(d_m.y, 1.0);
        float s_most = BOILING_BOUND * s_m.x / max(s_m.y, 1.0);
        d *= d_m.y > 0.0 && l_d > d_most ? d_most / l_d : 1.0;
        s *= s_m.y > 0.0 && l_s > s_most ? s_most / l_s : 1.0;
    }
    imageStore(work_to, p, work_words(vec4(d, 0.0), vec4(s, 0.0)));
}
)";

// 1. The pre-pass (ReLAX's): each signal over a disc of the same surface (8 taps of a Poisson disc turned per pixel and
// frame; plane and normal weights only).
constexpr const char* kPreGlsl = R"(
const vec2 DISC[8] = vec2[8](vec2(-0.613, 0.617), vec2(0.170, -0.040), vec2(-0.299, -0.792), vec2(0.645, 0.493),
                             vec2(-0.651, -0.072), vec2(0.421, -0.716), vec2(-0.112, 0.982), vec2(0.951, -0.112));
uint hash(uint x)
{
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}
void main()
{
    ivec2 local; // (round U1 LAYERS: the layer's tiles - vulkan_layer_tiles.h)
    if (!layer_pixel(pass.tiles.xy, local) || any(greaterThanEqual(local, pass.rect.zw))) {
        return;
    }
    ivec2 p = pass.rect.xy + local;
    vec4 d4;
    vec4 s4;
    work_of(imageLoad(work_from, p), d4, s4);
    vec3 d = d4.rgb;
    vec3 s = s4.rgb;
    Px c;
    c.valid = geometry_now_at(p, c.at, c.n, c.rough);
    if (!c.valid) {
        imageStore(work_to, p, work_words(vec4(d, 0.0), vec4(s, 0.0)));
        return;
    }
    float dist = length(c.at - pass.eye.xyz);
    float reach = plane_reach(dist);
    float turn = float(hash(uint(p.x) * 73856093u ^ uint(p.y) * 19349663u ^ floatBitsToUint(pass.prev.w))) * (2.0 * PI / 4294967296.0);
    mat2 rotate = mat2(cos(turn), sin(turn), -sin(turn), cos(turn));
    float alpha = c.rough * c.rough;
    float r_diffuse = pass.tune.y;
    float r_specular = pass.tune.z * clamp(alpha * 4.0, 0.0, 1.0);
    float s_power = specular_power(c.rough);
    vec3 d_sum = d;
    float d_w = 1.0;
    vec3 s_sum = s;
    float s_w = 1.0;
    for (int k = 0; k < 8; ++k) {
        vec2 o = rotate * DISC[k];
        ivec2 q = p + ivec2(round(o * r_diffuse));
        vec3 t_at;
        vec3 t_n;
        float t_rough;
        if (q != p && inside(q) && geometry_now_at(q, t_at, t_n, t_rough)) {
            float w = surface_weight(c.at, c.n, reach, t_at, t_n, DIFFUSE_NORMAL_POWER);
            vec4 td;
            vec4 ts;
            work_of(imageLoad(work_from, q), td, ts);
            d_sum += td.rgb * w;
            d_w += w;
        }
        ivec2 qs = p + ivec2(round(o * r_specular));
        if (qs != p && inside(qs) && geometry_now_at(qs, t_at, t_n, t_rough)) {
            float w = surface_weight(c.at, c.n, reach, t_at, t_n, s_power) * max(1.0 - abs(t_rough - c.rough) * 5.0, 0.0);
            vec4 td;
            vec4 ts;
            work_of(imageLoad(work_from, qs), td, ts);
            s_sum += ts.rgb * w;
            s_w += w;
        }
    }
    imageStore(work_to, p, work_words(vec4(d_sum / d_w, 0.0), vec4(s_sum / s_w, 0.0)));
}
)";

// 2. Temporal accumulation: the histories reprojected (the surface's point; the specular's also the point behind the
// mirror - ReLAX's virtual motion) and advanced; the work image: the slow means, their variance (-1: a short history).
constexpr const char* kTemporalGlsl = R"(
// The last view's histories at `clip` (its pixel, homogeneous) from the four pixels round it that are this surface,
// weighed bilinearly; false where none is.
bool history_at(vec4 clip, vec3 then, vec3 n, float reach, bool specular, out vec3 slow, out float frames, out vec3 fast,
                out float moment)
{
    slow = vec3(0.0);
    frames = 0.0;
    fast = vec3(0.0);
    moment = 0.0;
    if (!(pass.prev.y > 0.5) || !(clip.w > 0.0)) {
        return false;
    }
    vec2 f = clip.xy / clip.w - 0.5;
    if (any(greaterThan(abs(f), vec2(1.0e6)))) {
        return false;
    }
    ivec2 base = ivec2(floor(f));
    vec2 t = f - vec2(base);
    float total = 0.0;
    for (int k = 0; k < 4; ++k) {
        ivec2 o = ivec2(k & 1, k >> 1);
        ivec2 q = base + o;
        if (!inside(q)) {
            continue;
        }
        vec3 q_at;
        vec3 q_n;
        float q_rough;
        if (!geometry_of(imageLoad(geometry_before, q).xy, q, pass.prev_to_world, q_at, q_n, q_rough) ||
            abs(dot(q_at - then, n)) > reach || dot(q_n, n) < NORMAL_AGREE) {
            continue;
        }
        float w = (o.x == 1 ? t.x : 1.0 - t.x) * (o.y == 1 ? t.y : 1.0 - t.y);
        if (!(w > 0.0)) {
            continue;
        }
        vec3 s;
        float fr;
        vec3 fa;
        float mo;
        accum_of(specular ? imageLoad(specular_before, q) : imageLoad(diffuse_before, q), s, fr, fa, mo);
        slow += s * w;
        frames += fr * w;
        fast += fa * w;
        moment += mo * w;
        total += w;
    }
    if (total < 1.0e-3) {
        return false;
    }
    slow /= total;
    frames /= total;
    fast /= total;
    moment /= total;
    return true;
}
// One signal's histories advanced: `had` history found (exposure-corrected here), `most` its slow history's frames
vec4 advance(bool had, vec3 now, vec3 slow, float frames, vec3 fast, float moment, float most, out uvec4 words)
{
    float ratio = pass.prev.x;
    frames = had ? clamp(frames, 0.0, most - 1.0) : 0.0;
    slow *= ratio;
    fast *= ratio;
    moment *= ratio * ratio;
    history_step(now, slow, frames, fast, moment);
    frames += 1.0;
    words = accum_words(slow, frames, fast, moment);
    // the variance of the accumulated mean: the frames' (the fast history's moments - SVGF's temporal estimate) over the
    // frames counted independent
    float l_fast = denoise_luma(fast);
    float variance = max(moment - l_fast * l_fast, 0.0) / min(frames, pass.tune.w);
    return vec4(slow, frames < SHORT_HISTORY ? -1.0 : variance);
}
void main()
{
    ivec2 local; // (round U1 LAYERS: the layer's tiles - vulkan_layer_tiles.h)
    if (!layer_pixel(pass.tiles.xy, local) || any(greaterThanEqual(local, pass.rect.zw))) {
        return;
    }
    ivec2 p = pass.rect.xy + local;
    vec4 d4;
    vec4 s4;
    work_of(imageLoad(work_from, p), d4, s4);
    vec3 d = d4.rgb;
    vec3 s = s4.rgb;
    vec3 at;
    vec3 n;
    float rough;
    if (!geometry_now_at(p, at, n, rough)) {
        imageStore(diffuse_now, p, uvec4(0u));
        imageStore(specular_now, p, uvec4(0u));
        imageStore(work_to, p, work_words(vec4(d, 0.0), vec4(s, 0.0)));
        return;
    }
    float dist = length(at - pass.eye.xyz);
    vec3 dir = (at - pass.eye.xyz) / max(dist, 1.0e-6);
    float reach = plane_reach(dist);
    float most = pass.prev.z;
    // the diffuse: the surface's point
    vec3 slow;
    float frames;
    vec3 fast;
    float moment;
    vec3 then;
    vec4 clip_then;
    bool moved = point_then(p, at, then, clip_then);
    bool had = history_at(clip_then, then, n, reach, false, slow, frames, fast, moment);
    uvec4 words;
    vec4 out_d = advance(had, d, slow, frames, fast, moment, most, words);
    imageStore(diffuse_now, p, words);
    // the specular: the surface's point and the point behind the mirror (ReLAX's virtual motion - what a smooth lobe
    // reflects moves as that point), mixed by the lobe's smoothness
    float hit = imageLoad(u_hit, p).r;
    vec4 behind = hit < MISS_DISTANCE ? vec4(at + dir * max(hit, 0.0), 1.0) : vec4(dir, 0.0);
    float virtual_share = moved ? 0.0 : 1.0 - smoothstep(0.0, 0.6, rough); // (a moving mirror: its surface's motion)
    vec3 s_slow;
    float s_frames;
    vec3 s_fast;
    float s_moment;
    bool s_had = history_at(clip_then, then, n, reach, true, s_slow, s_frames, s_fast, s_moment);
    vec3 v_slow;
    float v_frames;
    vec3 v_fast;
    float v_moment;
    bool v_had = virtual_share > 0.0 &&
                 history_at(pass.prev_to_pixel * behind, then, n, reach, true, v_slow, v_frames, v_fast, v_moment);
    if (v_had) {
        float k = s_had ? virtual_share : 1.0;
        s_slow = mix(s_slow, v_slow, k);
        s_frames = mix(s_frames, v_frames, k);
        s_fast = mix(s_fast, v_fast, k);
        s_moment = mix(s_moment, v_moment, k);
        s_had = true;
    }
    // ... its history shortened as the camera's parallax outgrows the lobe (ReLAX's specular accumulation speed): the
    // angle the point turned through from the last camera against the lobe's GGX alpha
    float parallax = acos(clamp(dot(dir, normalize(then - pass.prev_eye.xyz)), -1.0, 1.0));
    float s_most = clamp(most * (rough * rough + 0.002) / (2.0 * parallax + 0.002), 4.0, most);
    vec4 out_s = advance(s_had, s, s_slow, s_frames, s_fast, s_moment, s_most, words);
    imageStore(specular_now, p, words);
    imageStore(work_to, p, work_words(out_d, out_s));
}
)";

// 3. The variance where the history is short: the 7 x 7 neighbourhood's on the same surface (SVGF's spatial estimate).
constexpr const char* kVarianceGlsl = R"(
void main()
{
    ivec2 local; // (round U1 LAYERS: the layer's tiles - vulkan_layer_tiles.h)
    if (!layer_pixel(pass.tiles.xy, local) || any(greaterThanEqual(local, pass.rect.zw))) {
        return;
    }
    ivec2 p = pass.rect.xy + local;
    vec4 d;
    vec4 s;
    work_of(imageLoad(work_from, p), d, s);
    vec3 at;
    vec3 n;
    float rough;
    if (!geometry_now_at(p, at, n, rough) || (d.a >= 0.0 && s.a >= 0.0)) {
        imageStore(work_to, p, work_words(vec4(d.rgb, max(d.a, 0.0)), vec4(s.rgb, max(s.a, 0.0))));
        return;
    }
    float reach = plane_reach(length(at - pass.eye.xyz));
    float s_power = specular_power(rough);
    vec3 d_m = vec3(0.0); // (the luminance's sum, its square's, the weights')
    vec3 s_m = vec3(0.0);
    for (int j = -3; j <= 3; ++j) {
        for (int i = -3; i <= 3; ++i) {
            ivec2 q = p + ivec2(i, j);
            vec3 q_at;
            vec3 q_n;
            float q_rough;
            if (!inside(q) || !geometry_now_at(q, q_at, q_n, q_rough)) {
                continue;
            }
            float wd = surface_weight(at, n, reach, q_at, q_n, DIFFUSE_NORMAL_POWER);
            float ws = surface_weight(at, n, reach, q_at, q_n, s_power) * max(1.0 - abs(q_rough - rough) * 5.0, 0.0);
            vec4 qd;
            vec4 qs;
            work_of(imageLoad(work_from, q), qd, qs);
            float ld = denoise_luma(qd.rgb);
            float ls = denoise_luma(qs.rgb);
            d_m += vec3(ld, ld * ld, 1.0) * wd;
            s_m += vec3(ls, ls * ls, 1.0) * ws;
        }
    }
    if (d.a < 0.0) {
        d.a = d_m.z > 0.0 ? max(d_m.y / d_m.z - (d_m.x / d_m.z) * (d_m.x / d_m.z), 0.0) : 0.0;
    }
    if (s.a < 0.0) {
        s.a = s_m.z > 0.0 ? max(s_m.y / s_m.z - (s_m.x / s_m.z) * (s_m.x / s_m.z), 0.0) : 0.0;
    }
    imageStore(work_to, p, work_words(d, s));
}
)";

// 4. SVGF's a-trous pass (it.x the taps' step); the last (it.y) writes the light inputs.
constexpr const char* kAtrousGlsl = R"(
void main()
{
    ivec2 local; // (round U1 LAYERS: the layer's tiles - vulkan_layer_tiles.h)
    if (!layer_pixel(pass.tiles.xy, local) || any(greaterThanEqual(local, pass.rect.zw))) {
        return;
    }
    ivec2 p = pass.rect.xy + local;
    bool last = it.y != 0;
    uvec4 own = imageLoad(work_from, p);
    vec4 d;
    vec4 s;
    work_of(own, d, s);
    vec3 at;
    vec3 n;
    float rough;
    if (!geometry_now_at(p, at, n, rough)) {
        if (!last) {
            imageStore(work_to, p, own);
        }
        return;
    }
    const float kernel[3] = float[3](0.25, 0.5, 0.25);
    // the variance's 3 x 3 Gaussian (SVGF: the luminance weight's from it)
    vec2 v = vec2(0.0);
    float v_w = 0.0;
    for (int j = -1; j <= 1; ++j) {
        for (int i = -1; i <= 1; ++i) {
            ivec2 q = p + ivec2(i, j);
            if (!inside(q)) {
                continue;
            }
            uvec4 w4 = imageLoad(work_from, q);
            float w = kernel[i + 1] * kernel[j + 1];
            v += vec2(unpackHalf2x16(w4.y).y, unpackHalf2x16(w4.w).y) * w;
            v_w += w;
        }
    }
    v /= max(v_w, 1.0e-6);
    float reach = plane_reach(length(at - pass.eye.xyz));
    float s_power = specular_power(rough);
    int step = it.x;
    bool s_on = float(step) <= SPECULAR_STEP_REACH * rough * rough;
    float l_d = denoise_luma(d.rgb);
    float l_s = denoise_luma(s.rgb);
    float sigma_d = pass.tune.x * sqrt(max(v.x, 0.0)) + 1.0e-4;
    float sigma_s = pass.tune.x * sqrt(max(v.y, 0.0)) + 1.0e-4;
    vec3 d_sum = vec3(0.0);
    float d_var = 0.0;
    float d_w = 0.0;
    vec3 s_sum = vec3(0.0);
    float s_var = 0.0;
    float s_w = 0.0;
    for (int j = -1; j <= 1; ++j) {
        for (int i = -1; i <= 1; ++i) {
            ivec2 q = p + ivec2(i, j) * step;
            vec3 q_at;
            vec3 q_n;
            float q_rough;
            if (!inside(q) || !geometry_now_at(q, q_at, q_n, q_rough)) {
                continue;
            }
            float h = kernel[i + 1] * kernel[j + 1];
            vec4 qd;
            vec4 qs;
            work_of(imageLoad(work_from, q), qd, qs);
            float wd = h * surface_weight(at, n, reach, q_at, q_n, DIFFUSE_NORMAL_POWER) *
                       exp(-abs(denoise_luma(qd.rgb) - l_d) / sigma_d);
            d_sum += qd.rgb * wd;
            d_var += qd.a * wd * wd;
            d_w += wd;
            if (s_on) {
                float ws = h * surface_weight(at, n, reach, q_at, q_n, s_power) *
                           max(1.0 - abs(q_rough - rough) * 5.0, 0.0) * exp(-abs(denoise_luma(qs.rgb) - l_s) / sigma_s);
                s_sum += qs.rgb * ws;
                s_var += qs.a * ws * ws;
                s_w += ws;
            }
        }
    }
    vec4 d_out = d_w > 0.0 ? vec4(d_sum / d_w, d_var / (d_w * d_w)) : d;
    vec4 s_out = s_on && s_w > 0.0 ? vec4(s_sum / s_w, s_var / (s_w * s_w)) : s;
    if (!last) {
        imageStore(work_to, p, work_words(d_out, s_out));
        return;
    }
    // the light inputs: the lamps (a white diffuser's), the specular over E, the lamps on the traced albedo
    vec3 albedo = pixel_at(p).albedo;
    vec3 lamps = min(max(d_out.rgb, vec3(0.0)), vec3(65504.0));
    imageStore(io_diffuse, p, vec4(lamps, imageLoad(io_diffuse, p).a));
    imageStore(io_specular, p, vec4(min(max(s_out.rgb, vec3(0.0)), vec3(65504.0)), imageLoad(io_specular, p).a));
    imageStore(io_lamps_on, p, vec4(lamps * albedo, imageLoad(io_lamps_on, p).a));
}
)";

enum class Pass : uint8_t { kFirefly, kPre, kTemporal, kVariance, kAtrous };
constexpr std::size_t kPasses = 5;

// (round RETHINK0) `firefly_free`: the firefly pass's bound out of reach (an experiment's pipeline - rt_dev.h's
// denoise_firefly 0; the pass still copies the inputs and writes the geometry).
std::string shader_source(Pass which, bool firefly_free = false)
{
    std::string source = "#version 460\n";
    std::string common = kCommonGlsl;
    const std::string boiling = "@BOILING@";
    common.replace(common.find(boiling), boiling.size(),
                   firefly_free ? std::string("1.0e-30") : std::to_string(kRestirBoilingStrength));
    source += common;
    source += layer_tiles_glsl(); // (round U1 LAYERS: each pass over a layer's tiles)
    source += denoise_history_glsl();
    switch (which) {
    case Pass::kFirefly: source += kFireflyGlsl; break;
    case Pass::kPre: source += kPreGlsl; break;
    case Pass::kTemporal: source += kTemporalGlsl; break;
    case Pass::kVariance: source += kVarianceGlsl; break;
    case Pass::kAtrous: source += kAtrousGlsl; break;
    }
    return source;
}

// (round U1 LAYERS) A layer's guides, histories and images (0 the opaque surfaces, 1 the front layer).
struct DenoiseLayer {
    // the guides ReSTIR GI writes (a uvec4 a pixel of the view)
    DeviceBuffer guides;
    uint64_t guide_serial = 0; // (the frame whose GI pass was given the guides)
    uint32_t guide_width = 0;
    uint32_t guide_height = 0;
    uint32_t stamp = 0;
    // the histories and the geometry: [now], [before] taking turns; the work images
    std::array<Image, 2> diffuse{};
    std::array<Image, 2> specular{};
    std::array<Image, 2> geometry{};
    std::array<Image, 2> work{};
    std::size_t now = 0;
    bool before = false;
    std::array<float, 16> prev_to_pixel{};
    std::array<float, 16> prev_to_world{};
    std::array<float, 4> prev_eye{};
    std::array<float, 3> prev_forward{};
    float prev_exposure = 0.0F;
    uint32_t width = 0;
    uint32_t height = 0;
};

struct DenoiseState {
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    std::array<VkPipeline, kPasses> pipelines{};
    VkPipeline firefly_free = VK_NULL_HANDLE; // (round RETHINK0: made when an experiment first asks)
    bool failed = false;
    DenoiseMode mode = DenoiseMode::kSettings;
    std::array<DenoiseLayer, 2> layers{};
    bool began_motion = false; // (round DENOISE2) this view's motion begun by the listener (no upscaler took it)
    uint8_t choice = 0;        // (round RR1) what the log last said cleans the opaque surfaces' light: 1 ours, 2 RR
    uint64_t passes = 0;
    uint64_t last_frame = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

DenoiseState& denoise_state()
{
    static DenoiseState state;
    return state;
}

bool first_report(Backend& state, uint64_t what) { return state.reported.insert(what).second; }

VkDescriptorType binding_type(uint32_t binding)
{
    return binding == kBindingBlock ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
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
                                           .flags = pipeline_statistics_flags(),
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
    log_pipeline_statistics(device, pipeline, source);
    if (made != VK_SUCCESS) {
        *error = "vkCreateComputePipelines failed";
        return VK_NULL_HANDLE;
    }
    return pipeline;
}

// The layouts and the four pipelines, made on first use; false names what failed.
bool ensure_pipelines(Backend& state, std::string* error)
{
    DenoiseState& own = denoise_state();
    const VkDevice device = state.context.device();
    if (own.set_layout == VK_NULL_HANDLE) {
        std::array<VkDescriptorSetLayoutBinding, kBindingCount> bindings{};
        for (uint32_t k = 0; k < kBindingCount; ++k) {
            core::at(bindings, k) = {.binding = k,
                                     .descriptorType = binding_type(k),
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
            return false;
        }
    }
    if (own.layout == VK_NULL_HANDLE) {
        const VkPushConstantRange range{.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT, .offset = 0, .size = 16};
        const VkPipelineLayoutCreateInfo layout_info{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                     .pNext = nullptr,
                                                     .flags = 0,
                                                     .setLayoutCount = 1,
                                                     .pSetLayouts = &own.set_layout,
                                                     .pushConstantRangeCount = 1,
                                                     .pPushConstantRanges = &range};
        if (vkCreatePipelineLayout(device, &layout_info, nullptr, &own.layout) != VK_SUCCESS) {
            own.layout = VK_NULL_HANDLE;
            *error = "vkCreatePipelineLayout failed";
            return false;
        }
    }
    for (std::size_t k = 0; k < kPasses; ++k) {
        VkPipeline& pipeline = core::at(own.pipelines, k);
        if (pipeline == VK_NULL_HANDLE) {
            pipeline = make_compute(device, own.layout, shader_source(static_cast<Pass>(k)), error);
            if (pipeline == VK_NULL_HANDLE) {
                return false;
            }
        }
    }
    return true;
}

bool ensure_image(Backend& state, Image* image, VkFormat format, const Extent& extent)
{
    if (image->image != VK_NULL_HANDLE && image->format == format && image->extent.width == extent.width &&
        image->extent.height == extent.height) {
        return true;
    }
    retire_image(state, image);
    const ImageRequest request{.format = format,
                               .aspect = VK_IMAGE_ASPECT_COLOR_BIT,
                               .extent = extent,
                               .levels = 1,
                               .samples = VK_SAMPLE_COUNT_1_BIT,
                               // (round U1 LAYERS: cleared too - layer 1's geometry each frame)
                               .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                        VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                               .alpha_one = false};
    if (!state.memory.create_image(request, image)) {
        *image = Image{};
        return false;
    }
    image->resting = VK_IMAGE_LAYOUT_GENERAL;
    prepare_image(state, image);
    return true;
}

// Whether this view's `layer` is ours to denoise: ray tracing on, and the rule (vulkan_denoise.h denoiser_takes_layer)
// on the setting and on whether Ray Reconstruction denoises this view (vulkan_upscale.h ray_reconstruction_active - the
// one decision, made as the view begins). (Round DENOISE2 ran ours under Ray Reconstruction too: ReSTIR then kept a
// sample in a pixel's reservoirs up to 20 frames - an error correlated over frames and patches that Ray Reconstruction
// kept as moving blotches. Round U1 LAYERS cut that history to 2 frames of candidates; round RETHINK0 measured Ray
// Reconstruction on ReSTIR's output as it is now, and round RR1 took ours out from in front of it.)
bool wanted(Backend& state, uint32_t layer)
{
    const DenoiseState& own = denoise_state();
    if (own.failed || !ray_tracing_running(state)) {
        return false;
    }
    if (own.mode != DenoiseMode::kSettings) {
        return own.mode == DenoiseMode::kOn;
    }
    return denoiser_takes_layer(upscale_settings_locked().denoiser, ray_reconstruction_active(), layer,
                                rt::dev::on(rt::dev::Key::kDenoiseUnderRr));
}

Image* colour_image_of(Surface* surface)
{
    if (surface == nullptr) {
        return nullptr;
    }
    switch (surface->kind) {
    case SurfaceKind::kTextureLevel:
        return surface->level == 0 ? &surface->texture->image : nullptr;
    case SurfaceKind::kRenderTarget:
    case SurfaceKind::kDepth:
        return &surface->image;
    case SurfaceKind::kSystemMemory:
        break;
    }
    return nullptr;
}

// (round DENOISE2) The view's motion begun where no upscaler began it: every draw of the view writes it from its depth
// prepass on (vulkan_motion.h), so a moving object - the skater - has its history found where it was (NVIDIA ReLAX /
// every 2026 temporal denoiser takes the motion vectors before it runs). (Round RR1) Asked right after the upscaler's
// view_begins (ViewOrder::kDenoiseMotion), by what it did with THIS view - not by the setting: a view the upscaler is
// set for and doesn't take (a split view, a picture, a multisampled target, a provider that failed) has its motion
// begun here too. Before, the setting alone decided, and such a view's moving objects had no motion for our denoiser.
void begin_denoise_motion(Backend& state, const rt::ViewDrawn& view)
{
    DenoiseState& own = denoise_state();
    own.began_motion = false;
    if (state.motion.active || !wanted(state, 0)) {
        return;
    }
    const Image* const colour = colour_image_of(core::at(state.targets, 0));
    if (colour == nullptr || colour->attachment_view == VK_NULL_HANDLE || colour->samples != VK_SAMPLE_COUNT_1_BIT) {
        return;
    }
    const Extent output{.width = std::max(core::at(view.output_rect, 2), 1U),
                        .height = std::max(core::at(view.output_rect, 3), 1U)};
    own.began_motion = begin_motion(state, view, *colour, output);
}

// (round RR1) The view's motion for our denoiser, once the upscaler has said whether the view is its own.
class DenoiseMotionListener final : public rt::ViewListener {
public:
    [[nodiscard]] int order() const override { return rt::ViewOrder::kDenoiseMotion; }
    void opaque_drawn(const rt::ViewDrawn& /*view*/) override {}
    void view_begins(const rt::ViewDrawn& view) override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        if (state.device_made && state.draws_made) {
            begin_denoise_motion(state, view);
        }
    }
};

DenoiseMotionListener& motion_listener()
{
    static DenoiseMotionListener instance;
    return instance;
}

class DenoiseListener final : public rt::ViewListener {
public:
    [[nodiscard]] int order() const override { return rt::ViewOrder::kDenoise; }
    void world_drawn(const rt::ViewDrawn& /*view*/) override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        DenoiseState& own = denoise_state();
        if (own.began_motion) {
            state.motion.active = false; // (the view's motion ends with its world; the camera effects read it after)
            own.began_motion = false;
        }
    }
    void opaque_drawn(const rt::ViewDrawn& view) override
    {
        Backend& state = backend();
        const std::scoped_lock lock(state.mutex);
        if (!state.device_made || !state.draws_made) {
            return;
        }
        (void)record_denoise_pass(state, view);
    }
};

DenoiseListener& listener()
{
    static DenoiseListener instance;
    return instance;
}

} // namespace

std::string_view denoise_history_glsl()
{
    static const std::string text = [] {
        std::string made = kHistoryGlsl;
        const auto put = [&made](const std::string& name, float value) {
            const std::size_t at = made.find(name);
            made.replace(at, name.size(), std::to_string(value));
        };
        put("@FAST@", kDenoiseFastFrames);
        put("@SIGMAS@", kDenoiseAntilagSigmas);
        return made;
    }();
    return text;
}

void install_denoiser()
{
    rt::add_view_listener(&listener());
    rt::add_view_listener(&motion_listener());
}

void uninstall_denoiser()
{
    rt::remove_view_listener(&listener());
    rt::remove_view_listener(&motion_listener());
}

void release_denoiser(Backend& state)
{
    DenoiseState& own = denoise_state();
    const VkDevice device = state.context.device();
    if (device != VK_NULL_HANDLE) {
        for (const VkPipeline pipeline : own.pipelines) {
            if (pipeline != VK_NULL_HANDLE) {
                vkDestroyPipeline(device, pipeline, nullptr);
            }
        }
        if (own.firefly_free != VK_NULL_HANDLE) {
            vkDestroyPipeline(device, own.firefly_free, nullptr);
            own.firefly_free = VK_NULL_HANDLE;
        }
        if (own.layout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device, own.layout, nullptr);
        }
        if (own.set_layout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device, own.set_layout, nullptr);
        }
    }
    for (DenoiseLayer& layer : own.layers) {
        for (std::array<Image, 2>* pair : {&layer.diffuse, &layer.specular, &layer.geometry, &layer.work}) {
            for (Image& image : *pair) {
                if (image.image != VK_NULL_HANDLE) {
                    state.memory.destroy_image(&image);
                }
            }
        }
        if (layer.guides.buffer != VK_NULL_HANDLE) {
            state.memory.destroy_buffer(&layer.guides);
        }
    }
    const DenoiseMode mode = own.mode;
    const uint64_t passes = own.passes;
    own = DenoiseState{};
    own.mode = mode;
    own.passes = passes;
}

DenoiseGuide denoise_guide_for_view(Backend& state, uint32_t width, uint32_t height, uint32_t layer)
{
    DenoiseLayer& own = core::at(denoise_state().layers, layer);
    if (width == 0 || height == 0 || !wanted(state, layer)) {
        return {};
    }
    const VkDeviceSize bytes = kGuideBytes * width * height;
    if (own.guides.buffer == VK_NULL_HANDLE || own.guides.bytes < bytes) {
        retire_buffer(state, &own.guides);
        if (!state.memory.create_buffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                        BufferPlace::kDevice, &own.guides)) {
            own.guides = DeviceBuffer{};
            return {};
        }
    }
    const VkBufferDeviceAddressInfo info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .pNext = nullptr, .buffer = own.guides.buffer};
    own.guide_serial = state.frames.serial();
    own.guide_width = width;
    own.guide_height = height;
    // (a stamp a frame - never 0, the buffer's first contents: rows of another frame are no guide)
    own.stamp = static_cast<uint32_t>(own.guide_serial & 0x7FFFFFFFULL) | 0x80000000U;
    return {.address = vkGetBufferDeviceAddress(state.context.device(), &info), .stamp = own.stamp};
}

namespace {

// (round U1 LAYERS) One layer's passes: its inputs (layer 0 the view's, layer 1 the front layer's), its tiles, its guides
// (ReSTIR GI's this frame), the view's motion (layer 0 alone - the prepass's draws wrote it). False: none recorded.
bool record_layer(Backend& state, const rt::ViewDrawn& view, std::size_t k, const SurfaceInputs& inputs, Image* hit,
                  const LayerTiles& tiles, Image* motion_image)
{
    DenoiseState& shared = denoise_state();
    DenoiseLayer& own = core::at(shared.layers, k);
    const uint64_t serial = state.frames.serial();
    if (own.guide_serial != serial || own.guides.buffer == VK_NULL_HANDLE) {
        own.before = false;
        return false;
    }
    own.guide_serial = 0; // (one pass for the guides GI wrote)
    if (inputs.depth == nullptr || inputs.lamps == nullptr || inputs.lamps_on == nullptr || inputs.specular == nullptr ||
        hit == nullptr || tiles.buffer == VK_NULL_HANDLE) {
        own.before = false;
        return false;
    }
    const Extent extent{.width = inputs.lamps->extent.width, .height = inputs.lamps->extent.height};
    std::array<uint32_t, 4> rect = view.rect;
    core::at(rect, 0) = std::min(core::at(rect, 0), extent.width);
    core::at(rect, 1) = std::min(core::at(rect, 1), extent.height);
    core::at(rect, 2) = std::min(core::at(rect, 2), extent.width - core::at(rect, 0));
    core::at(rect, 3) = std::min(core::at(rect, 3), extent.height - core::at(rect, 1));
    const uint32_t width = core::at(rect, 2);
    const uint32_t height = core::at(rect, 3);
    if (width == 0 || height == 0 || width != own.guide_width || height != own.guide_height) {
        return false;
    }
    view_matrix::Matrix to_world{};
    view_matrix::Matrix to_pixel{};
    if (!view_matrix::pixel_to_world(view, &to_world) || !view_matrix::invert(to_world, &to_pixel)) {
        return false;
    }
    bool made = true;
    for (std::size_t h = 0; h < 2 && made; ++h) {
        made = ensure_image(state, &core::at(own.diffuse, h), VK_FORMAT_R32G32B32A32_UINT, extent) &&
               ensure_image(state, &core::at(own.specular, h), VK_FORMAT_R32G32B32A32_UINT, extent) &&
               ensure_image(state, &core::at(own.geometry, h), VK_FORMAT_R32G32_UINT, extent) &&
               ensure_image(state, &core::at(own.work, h), VK_FORMAT_R32G32B32A32_UINT, extent);
    }
    if (!made) {
        if (first_report(state, kReportImages)) {
            get_log("denoiser: its images (%ux%u) couldn't be made - the light inputs go to the shading undenoised",
                    extent.width, extent.height);
        }
        own.before = false;
        return false;
    }
    const bool history = own.before && own.width == width && own.height == height;
    const float exposure = rt::frame_pre_exposure();
    DenoiseBlock block;
    block.to_world = view_matrix::column_major(to_world);
    block.prev_to_pixel = own.prev_to_pixel;
    block.prev_to_world = own.prev_to_world;
    block.eye = {core::at(view.camera.position, 0), core::at(view.camera.position, 1), core::at(view.camera.position, 2),
                 exposure};
    block.prev_eye = own.prev_eye;
    block.prev = {own.prev_exposure > 0.0F ? exposure / own.prev_exposure : 1.0F, history ? 1.0F : 0.0F,
                  kDenoiseSlowFrames, std::bit_cast<float>(static_cast<uint32_t>(serial & 0xFFFFFFFFULL))};
    block.rect = {static_cast<int32_t>(core::at(rect, 0)), static_cast<int32_t>(core::at(rect, 1)),
                  static_cast<int32_t>(width), static_cast<int32_t>(height)};
    {
        const VkBufferDeviceAddressInfo info{
            .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .pNext = nullptr, .buffer = own.guides.buffer};
        const VkDeviceAddress address = vkGetBufferDeviceAddress(state.context.device(), &info);
        block.guide = {static_cast<uint32_t>(address & 0xFFFFFFFFULL), static_cast<uint32_t>(address >> 32U), own.stamp, 0U};
    }
    block.tune = {kLuminanceSigma, kPreRadiusDiffuse, kPreRadiusSpecular, kIndependentFrames};
    block.prev_forward = {core::at(own.prev_forward, 0), core::at(own.prev_forward, 1), core::at(own.prev_forward, 2),
                          motion_image != nullptr ? 1.0F : 0.0F};
    block.tiles = {static_cast<uint32_t>(tiles.address & 0xFFFFFFFFULL), static_cast<uint32_t>(tiles.address >> 32U),
                   static_cast<uint32_t>(k), 0U};
    std::array<uint8_t, sizeof(DenoiseBlock)> block_bytes{};
    std::memcpy(block_bytes.data(), &block, sizeof(block));
    const std::optional<RingSpan> block_span = state.ring.copy(block_bytes, kUniformAlignment);
    if (!block_span) {
        return false;
    }
    VkCommandBuffer commands = outside_pass(state);
    const std::size_t now = own.now;
    const std::size_t before = now ^ 1U;
    std::vector<Image*> images{inputs.depth,
                               inputs.lamps,
                               inputs.lamps_on,
                               inputs.specular,
                               hit,
                               &core::at(own.diffuse, now),
                               &core::at(own.specular, now),
                               &core::at(own.geometry, now),
                               &core::at(own.diffuse, before),
                               &core::at(own.specular, before),
                               &core::at(own.geometry, before),
                               &core::at(own.work, 0),
                               &core::at(own.work, 1)};
    if (motion_image != nullptr) {
        images.push_back(motion_image);
    }
    for (Image* image : images) {
        Memory::transition(commands, image, VK_IMAGE_LAYOUT_GENERAL, true);
    }
    if (k == 1) {
        // (round U1 LAYERS) layer 1's geometry none this frame but its tiles' (the passes run over those alone; a tap or a
        // history pixel in another tile is no surface - not an older frame's)
        const VkClearColorValue none{};
        const VkImageSubresourceRange range{.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                            .baseMipLevel = 0,
                                            .levelCount = 1,
                                            .baseArrayLayer = 0,
                                            .layerCount = 1};
        vkCmdClearColorImage(commands, core::at(own.geometry, now).image, VK_IMAGE_LAYOUT_GENERAL, &none, 1, &range);
    }
    // (ReSTIR GI's writes - the inputs and the guides, through their address - before the passes read them)
    const VkMemoryBarrier ready{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                .pNext = nullptr,
                                .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
                                .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                                                 VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT};
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0, 1, &ready, 0,
                         nullptr, 0, nullptr);
    const VkDescriptorBufferInfo block_info{.buffer = block_span->buffer, .offset = block_span->offset,
                                            .range = sizeof(DenoiseBlock)};
    const auto image_info = [](const Image* image) {
        return VkDescriptorImageInfo{.sampler = VK_NULL_HANDLE, .imageView = image->view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    };
    // (no motion: the lamps input in its place - an image of its format, never read: prev_forward.w 0)
    const VkDescriptorImageInfo motion_info = image_info(motion_image != nullptr ? motion_image : inputs.lamps);
    // the bindings 1 - 11 for every pass; 12 and 13 (the work images from, to) per pass
    std::array<VkDescriptorImageInfo, 11> fixed{image_info(inputs.depth),
                                                image_info(inputs.lamps),
                                                image_info(inputs.specular),
                                                image_info(inputs.lamps_on),
                                                image_info(hit),
                                                image_info(&core::at(own.diffuse, now)),
                                                image_info(&core::at(own.specular, now)),
                                                image_info(&core::at(own.geometry, now)),
                                                image_info(&core::at(own.diffuse, before)),
                                                image_info(&core::at(own.specular, before)),
                                                image_info(&core::at(own.geometry, before))};
    // (round RETHINK0) the firefly pass without its bound, when an experiment asks
    VkPipeline firefly = core::at(shared.pipelines, static_cast<std::size_t>(Pass::kFirefly));
    if (!rt::dev::on(rt::dev::Key::kDenoiseFirefly)) {
        if (shared.firefly_free == VK_NULL_HANDLE) {
            std::string why;
            shared.firefly_free =
                make_compute(state.context.device(), shared.layout, shader_source(Pass::kFirefly, true), &why);
        }
        firefly = shared.firefly_free != VK_NULL_HANDLE ? shared.firefly_free : firefly;
    }
    const auto run = [&](Pass which, std::size_t from, std::size_t to, int32_t step, bool last) {
        std::array<VkDescriptorImageInfo, 2> moving{image_info(&core::at(own.work, from)),
                                                    image_info(&core::at(own.work, to))};
        std::array<VkWriteDescriptorSet, kBindingCount> writes{};
        for (uint32_t b = 0; b < kBindingCount; ++b) {
            VkWriteDescriptorSet& one = core::at(writes, b);
            one.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            one.dstBinding = b;
            one.descriptorCount = 1;
            one.descriptorType = binding_type(b);
            if (b == kBindingBlock) {
                one.pBufferInfo = &block_info;
            } else if (b == kBindingMotion) {
                one.pImageInfo = &motion_info;
            } else if (b < kBindingWorkFrom) {
                one.pImageInfo = &core::at(fixed, b - 1);
            } else {
                one.pImageInfo = &core::at(moving, b - kBindingWorkFrom);
            }
        }
        const std::array<int32_t, 4> constants{step, last ? 1 : 0, 0, 0};
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE,
                          which == Pass::kFirefly ? firefly : core::at(shared.pipelines, static_cast<std::size_t>(which)));
        vkCmdPushDescriptorSetKHR(commands, VK_PIPELINE_BIND_POINT_COMPUTE, shared.layout, 0, kBindingCount, writes.data());
        vkCmdPushConstants(commands, shared.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), constants.data());
        dispatch_layer(commands, tiles);
        const VkMemoryBarrier between{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                      .pNext = nullptr,
                                      .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                                      .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                             &between, 0, nullptr, 0, nullptr);
    };
    {
        const FrameStep step(state.frames, commands,
                             gpu_markers::section::of_layer(gpu_markers::section::kDenoiseTemporal, k));
        run(Pass::kFirefly, 0, 1, 0, false);  // the inputs -> work 1 (and the geometry)
        run(Pass::kPre, 1, 0, 0, false);      // work 1 -> work 0
        run(Pass::kTemporal, 0, 1, 0, false); // work 0 -> the histories, work 1
        run(Pass::kVariance, 1, 0, 0, false); // work 1 -> work 0
    }
    {
        const FrameStep step(state.frames, commands,
                             gpu_markers::section::of_layer(gpu_markers::section::kDenoiseFilter, k));
        std::size_t from = 0;
        for (uint32_t i = 0; i < kDenoiseIterations; ++i) {
            const bool last = i + 1 == kDenoiseIterations;
            run(Pass::kAtrous, from, from ^ 1U, static_cast<int32_t>(1U << i), last);
            from ^= 1U;
        }
    }
    const VkMemoryBarrier written{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                  .pNext = nullptr,
                                  .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                                  .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &written,
                         0, nullptr, 0, nullptr);
    state.bound = BoundState{};
    for (Image* image : images) {
        image->used = serial;
    }
    own.prev_to_pixel = view_matrix::column_major(to_pixel);
    own.prev_to_world = block.to_world;
    own.prev_eye = {core::at(view.camera.position, 0), core::at(view.camera.position, 1), core::at(view.camera.position, 2),
                    0.0F};
    // (the view's forward: its matrix's third column - a point's depth in the view, the clip w the motion's draws wrote)
    for (std::size_t axis = 0; axis < 3; ++axis) {
        core::at(own.prev_forward, axis) = core::at(core::at(view.camera.view, axis), 2);
    }
    own.prev_exposure = exposure;
    own.before = true;
    own.now = before;
    own.width = width;
    own.height = height;
    return true;
}

} // namespace

bool record_denoise_pass(Backend& state, const rt::ViewDrawn& view)
{
    DenoiseState& own = denoise_state();
    if (own.failed) {
        return false;
    }
    std::string error;
    if (!ensure_pipelines(state, &error)) {
        own.failed = true;
        if (first_report(state, kReportPipeline)) {
            get_log("denoiser: its passes couldn't be made (%s) - the light inputs go to the shading undenoised", error.c_str());
        }
        return false;
    }
    // (round U1 LAYERS) layer 0 (the view's inputs, every tile, the view's motion) and layer 1 (the front layer's, its
    // tiles) - one denoiser, the same passes
    bool zero = false;
    const SurfaceInputs* const inputs = surface_inputs(state);
    if (inputs != nullptr && inputs->lamps != nullptr) {
        LayerTiles tiles;
        const uint32_t left = std::min(core::at(view.rect, 0), inputs->lamps->extent.width);
        const uint32_t top = std::min(core::at(view.rect, 1), inputs->lamps->extent.height);
        const uint32_t width = std::min(core::at(view.rect, 2), inputs->lamps->extent.width - left);
        const uint32_t height = std::min(core::at(view.rect, 3), inputs->lamps->extent.height - top);
        // (round DENOISE2) the view's motion - its depth prepass wrote it for the surfaces the inputs are made for: a
        // moving object's pixels found where they were (vulkan_motion.h; begun by the upscaler, or by this listener)
        const MotionVectors& motion = state.motion;
        Image* const motion_image = motion.active && motion.frame == state.frame && motion.image.image != VK_NULL_HANDLE &&
                                            motion.image.extent.width == inputs->lamps->extent.width &&
                                            motion.image.extent.height == inputs->lamps->extent.height
                                        ? &state.motion.image
                                        : nullptr;
        zero = all_tiles(state, width, height, &tiles) &&
               record_layer(state, view, 0, *inputs, restir_gi_specular_hit(state, 0), tiles, motion_image);
    } else {
        core::at(own.layers, 0).before = false;
    }
    LayerOne one;
    if (front_layer_one(state, &one)) {
        (void)record_layer(state, view, 1, one.inputs, restir_gi_specular_hit(state, 1), one.tiles, nullptr);
    } else {
        core::at(own.layers, 1).before = false;
    }
    // (round RR1) the log's line whenever the opaque surfaces' denoiser changes (a setting, the upscaler starting or
    // failing, a view Ray Reconstruction isn't given)
    if (const uint8_t choice = wanted(state, 0) ? 1 : ray_reconstruction_active() ? 2 : 0; choice != 0 && choice != own.choice) {
        own.choice = choice;
        if (choice == 1) {
            get_log("denoiser: the view's light is cleaned by our own denoiser (Ray Reconstruction doesn't denoise this view)");
        } else {
            get_log("denoiser: the view's light goes to Ray Reconstruction as ReSTIR wrote it (ours on the front layer alone)");
        }
    }
    // (the counts and the sidecar's name are layer 0's: which denoiser the view's surfaces have)
    if (!zero) {
        return false;
    }
    own.width = core::at(own.layers, 0).width;
    own.height = core::at(own.layers, 0).height;
    own.last_frame = state.frames.serial();
    ++own.passes;
    if (first_report(state, kReportFirst)) {
        get_log("denoiser: ReSTIR's light denoised by our own (ReLAX: pre-pass, temporal accumulation up to %.0f frames with "
                "the anti-lag, %u a-trous passes) - %ux%u, on both layers (the opaque surfaces and the front layer)",
                static_cast<double>(kDenoiseSlowFrames), kDenoiseIterations, own.width, own.height);
    }
    return true;
}

void forget_denoise_history_locked()
{
    for (DenoiseLayer& layer : denoise_state().layers) {
        layer.before = false;
    }
}

void set_denoise_mode(DenoiseMode mode)
{
    const std::scoped_lock lock(backend().mutex);
    DenoiseState& own = denoise_state();
    own.mode = mode;
    for (DenoiseLayer& layer : own.layers) {
        layer.before = false;
    }
}

DenoiseStats denoise_stats()
{
    const std::scoped_lock lock(backend().mutex);
    const DenoiseState& own = denoise_state();
    return {.passes = own.passes, .last_frame = own.last_frame, .width = own.width, .height = own.height};
}

const char* running_denoiser_name()
{
    Backend& state = backend();
    const std::scoped_lock lock(state.mutex);
    const DenoiseState& own = denoise_state();
    // (a pass within the last few frames: the views are ours)
    constexpr uint64_t kRecent = 8;
    const bool ours = own.passes > 0 && own.last_frame + kRecent >= state.frames.serial();
    // (round RR1: asked between views - what ran in the last frames, not the view's decision)
    if (ray_reconstruction_recent(state)) {
        return ours ? "ours (ReLAX), then DLSS Ray Reconstruction" : "DLSS Ray Reconstruction";
    }
    return ours ? "ours (ReLAX)" : "none";
}

bool denoiser_takes_view(Backend& state, uint32_t layer) { return wanted(state, layer); }

} // namespace render::vulkan
