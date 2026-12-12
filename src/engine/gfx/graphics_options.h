#pragma once

// NOT ORIGINAL - image-quality options ("step 1" of a more modern look), read from [Graphics] in thug2-decomp.ini.
// Every default keeps the original's behaviour exactly:
//   anisotropy=0           (0 = the original: anisotropic minification only on sampler 0, and only at back buffers
//                           up to 480 lines - so never at today's sizes - capped at 3). 2-16: anisotropic
//                           minification on every sampler wherever the original filters linearly, at that many
//                           taps (clamped to the device's MaxAnisotropy; off if it can't filter anisotropically).
//   msaa=0                 (0 = the original: [Graphics] AntiAliasing picks 2 samples or none). 2-16: that many
//                           samples (the most the device has up to it, at its highest quality level), whatever
//                           AntiAliasing says; frames drawn through the screen copies (motion blur, bloom) are
//                           drawn into a multisampled surface and resolved into the copy before it's read.
//   draw_distance_scale=1  the far plane (96000, or the DistanceClipping distance) and the distance clipping's mesh
//                           cull distance, and the cameras' default far clip, multiplied (0.25-8). Fog is left as
//                           the level sets it: the clip line only moves further out behind it.
//   lod_distance_scale=1   the distance objects stop being drawn at (their lod_dist2) multiplied (0.25-8) - the
//                           drawing's only (render_pc/draw_range.h); the simulation never reads it (outside a net game
//                           every object animates on every step; in one the level's own distances, unscaled).
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace render::graphics_options {

struct Options {
    int anisotropy = 0; // 0, or 2-16
    int msaa = 0;       // 0, or 2-16
    float draw_distance_scale_ = 1.0F;
    float lod_distance_scale_ = 1.0F;
};

// The options as read (defaults until Load runs).
Options& get_pull();
// Read them from [Graphics] (at start-up, with the other graphics settings).
void read_in();

// --- The parsing and choices (no device: the self-tests check these) ---

// An anisotropy setting: below 2 off (0), above 16 16.
int parse_anisotropy(int value);
// A sample count setting: below 2 off (0), above 16 16.
int parse_multisample(int value);
// A scale setting ("1.5"): empty, unreadable, not a number or not above 0 -> 1; else clamped to 0.25-8.
float parse_scale(const char* text);
// The anisotropy to use on a device: 0 (the original's filtering) when the option is off or the device can't
// filter anisotropically, else the option clamped to its MaxAnisotropy (0 if that's below 2).
int device_anisotropy(int option, bool device_can_filter, uint32_t max_anisotropy);
// The sample count to ask for: the most, from the option down to 2, `supported` says yes to; 0 when none (or off).
int pick_samples(int option, bool (*supported)(int samples, void* context), void* context);
// A distance multiplied by a scale - the same float when the scale is 1 (the default: bit for bit the original).
float get_scaled(float distance, float scale);

// --- Settings changed while the game runs (the Options screen) ---

// What applies a [Graphics] key the renderer reads again at once: the backend installs it (app/renderer_choice.cpp, on
// Vulkan); true when it applied `key` (false: it isn't one that changes while the game runs).
using LiveReload = bool (*)(const char* key);
void set_live_reload(LiveReload reload);
// The key's new value from the ini put to use now; false when nothing did (no renderer that changes it live).
bool reload_live(const char* key);
// (round CS) The backend's display settings read again - on Vulkan the upscaler (app/renderer_choice.cpp installs it);
// called by the display's reset (render::Device::apply_display_settings) before the back buffer's samples are chosen.
using DisplayReload = void (*)();
void set_display_reload(DisplayReload reload);
void reload_display();

// --- A split comparison (devtools/compare_split.h: [Graphics] compare_split, the demo viewer's Compare panel) ---

// The backend's two sets of the screen-space effects' settings: A - [Graphics] as the ini has it - and B - the same with
// `overrides` ([Graphics] key, value) put over it. `prepare` makes both (again after an override or the ini changes;
// true when the backend has a split: Vulkan's), naming in `both_sides` the overrides that can't differ per side (not an
// effect's, or one the whole device follows: renderer, ray_tracing, rt_hdr, upscaler, rt_tessellation, rt_relit, the texture
// sets...) - left out of B. `apply(side)` sets side 0 (A) or 1 (B) as a swap (rt::settings_swap: the histories kept);
// `end` puts A back for good. The backend installs it (app/renderer_choice.cpp, on Vulkan).
using CompareSettings = std::vector<std::pair<std::string, std::string>>;
struct CompareBackend {
    bool (*prepare)(const CompareSettings& overrides, std::vector<std::string>* both_sides) = nullptr;
    void (*apply)(int side) = nullptr;
    void (*end)() = nullptr;
};
void set_compare_backend(const CompareBackend& backend);
// (false, nothing named: no backend that splits - Direct3D 9: both sides the same)
bool compare_prepare(const CompareSettings& overrides, std::vector<std::string>* both_sides);
void compare_apply(int side);
void compare_end();

} // namespace render::graphics_options
