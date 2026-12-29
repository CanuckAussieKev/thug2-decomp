// NOT ORIGINAL - (round RETHINK0) the lighting's experiment switches: see rt_dev.h.
#include "engine/gfx/rt_dev.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <string>

#include "base/core/checked_index.h"
#include "base/core/format.h"

namespace render::rt::dev {

namespace {

struct KeyInfo {
    const char* name;
    float fallback; // (a negative count: the pass's own constant)
    const char* text;
};
constexpr std::size_t kKeys = static_cast<std::size_t>(Key::kCount);
constexpr std::array<KeyInfo, kKeys> kInfo{{
    {"di_temporal", 1.0F, "ReSTIR DI's temporal reuse"},
    {"di_spatial", -1.0F, "ReSTIR DI's spatial neighbours (0: none)"},
    {"di_history", -1.0F, "ReSTIR DI's history at most, frames of candidates"},
    {"di_candidates", -1.0F, "ReSTIR DI's initial candidates a pixel"},
    {"di_boiling", 1.0F, "ReSTIR DI's boiling filter"},
    {"di_permute", 1.0F, "ReSTIR DI's permutation sampling"},
    {"di_guide", 1.0F, "ReSTIR DI's visible-light guide"},
    {"di_samples", -1.0F, "independent light samples a pixel, no reuse (0: ReSTIR DI; -1: one under Ray Reconstruction)"},
    {"di_drop_list", 0.0F, "1: the lamps' list dropped whenever an object comes or goes (before round KEEPLIT)"},
    {"di_real_odds", 1.0F, "0: independent samples from the shared picks and points by their average odds"},
    {"di_guided", -1.0F, "the candidates drawn from the visible lights' table"},
    {"gi_temporal", -1.0F, "ReSTIR GI's temporal reuse (-1: none under Ray Reconstruction)"},
    {"gi_spatial", -1.0F, "ReSTIR GI's spatial neighbours (0: none; -1: none under Ray Reconstruction)"},
    {"gi_history", -1.0F, "ReSTIR GI's history at most, frames"},
    {"gi_boiling", 1.0F, "ReSTIR GI's boiling filter"},
    {"gi_permute", 1.0F, "ReSTIR GI's permutation sampling"},
    {"gi_cache", 1.0F, "the radiance cache (0: one bounce)"},
    {"gi_cache_samples", -1.0F, "the samples a radiance cache entry's light averages at most (-1: the constant)"},
    {"gi_cache_floor", -1.0F, "the samples a radiance cache entry keeps but by age (-1: the constant)"},
    {"gi_cache_frames", -1.0F, "the frames a radiance cache entry's history fades over (-1: the constant)"},
    {"gi_cache_ends", 1.0F, "paths end at trusted cache cells"},
    {"denoise_firefly", 1.0F, "our denoiser's firefly pass"},
    {"denoise_under_rr", 0.0F, "denoiser=auto: ours in front of Ray Reconstruction too (the order before round RR1)"},
    {"ray_probe", 0.0F,
     "a test pass a layer, one ray a pixel toward its reservoir's light: 1 the surface and reservoir read and written "
     "(no ray), 2 + the light's point, 3 + a bare ray (opaque, the first hit ends it), 4 the blocking test (+ cut-outs), "
     "5 the whole light ray (+ what is seen through), 6 the seen-through walk alone"},
    {"di_shade_ray", 1.0F, "ReSTIR DI's spatial pass traces its light ray"},
    {"counts", 0.0F, "the passes' counts read back and logged"},
    {"rr_preset", 0.0F, "Ray Reconstruction's preset (0: the SDK's default)"},
    {"coverage_by_chance", 0.0F,
     "a blended surface that writes depth kept by chance under a temporal resolve (round SKIN's rule, before round RR2)"},
    {"coverage_behind", 1.0F,
     "0: a blended surface that writes depth traces nothing behind it (the surface covers its pixel wholly - the ray's cost)"},
    {"coverage_beside", 1.0F,
     "0: a blended surface's fragments a half or under trace their own light even beside its kept part (that rule's saving)"},
    {"coverage_roulette", 0.0F,
     "1: a blended surface's small shares of a pixel trace their light by Russian roulette (0.6 ms at the hall; dims them under RR)"},
    {"coverage_under_order", 2.0F,
     "a blended surface's parts a half or under: 2 together before the next draw that writes no depth, 1 all at the "
     "view's end, 0 each in its place (2.4 ms more at the hall)"},
    {"primary_near", 1.0F, "0: the primary surfaces' camera rays start at the eye, not near the depth's surface"},
    {"coverage_cut_out", 1.0F, "0: a blended surface whose texture is a cut-out drawn blended, its soft edge lit by its own rays"},
    {"di_grid", 1.0F, "ReSTIR DI's candidates from the light grid's cells (0: the whole list by power)"},
    {"gi_grid", 1.0F, "the secondary vertices' local-light candidates from the grid's picks (0: the pool)"},
    {"regroup", 1.0F, "0: the bounced light's passes as compute shaders, their threads not regrouped by what they met"},
    {"gi_cache_freeze", 0.0F, "1: the radiance cache read as it is, not updated"},
    {"exposure_hold", 0.0F, "1: the meter not run - exposure and pre-exposure stay as they are"},
    {"rr_input_mean", 0.0F, "N > 0: the upscaler is given its colour's mean over N frames of each jitter phase, then that held (still view)"},
    {"di_hidden", 0.0F, "ReSTIR DI's kept sample found hidden: 0 kept (shipped), 1 emptied with its M, 2 emptied and M reset (biased, a diagnosis)"},
    {"di_unshadowed", 0.0F, "1: ReSTIR DI shades every light point as seen (no light ray)"},
    {"di_kept_emission", 0.0F, "1: ReSTIR DI shades its sample with the emission the reservoir kept, not the point's own texel now"},
    {"di_ray_parallel", 0.0F, "1: ReSTIR DI's light ray as before round FLICK1 (parallel from the offset start: a near lamp hides itself)"},
    {"di_own_points", 0.0F, "1: ReSTIR DI's candidates take the pixel's own point on a triangle, not a shared presampled one"},
    {"di_probe_x", 0.0F, "ReSTIR DI's reservoir probe's left pixel (the drawn size)"},
    {"di_probe_y", 0.0F, "its top pixel"},
    {"di_probe", 0.0F, "a new number N: ReSTIR DI's kept reservoirs in 8 x 8 pixels logged over N frames (512 at most)"},
    {"gi_probe_x", 0.0F, "the reservoir probe's left pixel (the drawn size)"},
    {"gi_probe_y", 0.0F, "the reservoir probe's top pixel"},
    {"gi_probe", 0.0F, "any new number: ReSTIR GI's kept reservoirs in 48 x 48 pixels from (gi_probe_x, gi_probe_y) logged"},
    {"restart", 0.0F, "a new number starts the light passes' sequence again (histories, frame numbers, the cache)"},
}};

struct Values {
    std::array<std::atomic<float>, kKeys> numbers{};
    std::atomic<uint64_t> generation{1};
    std::atomic<bool> started{false};
};
Values& values()
{
    static Values made;
    if (!made.started.exchange(true, std::memory_order_acq_rel)) {
        for (std::size_t i = 0; i < kKeys; ++i) {
            core::at(made.numbers, i).store(core::at(kInfo, i).fallback, std::memory_order_relaxed);
        }
    }
    return made;
}

bool key_named(const std::string& name, Key* out)
{
    for (std::size_t i = 0; i < kKeys; ++i) {
        if (name == core::at(kInfo, i).name) {
            *out = static_cast<Key>(i);
            return true;
        }
    }
    return false;
}

std::string listing()
{
    std::string out;
    for (std::size_t i = 0; i < kKeys; ++i) {
        const KeyInfo& info = core::at(kInfo, i);
        const float now = value(static_cast<Key>(i));
        out += text::format("%s %g%s - %s\n", info.name, static_cast<double>(now),
                            now != info.fallback ? text::format(" (default %g)", static_cast<double>(info.fallback)).c_str() : "",
                            info.text);
    }
    return out;
}

} // namespace

float value(Key key)
{
    const auto at = static_cast<std::size_t>(key);
    return at < kKeys ? core::at(values().numbers, at).load(std::memory_order_relaxed) : 0.0F;
}

uint32_t count(Key key, uint32_t otherwise)
{
    const float now = value(key);
    return now < 0.0F || std::isnan(now) ? otherwise : static_cast<uint32_t>(std::lround(now));
}

uint64_t generation() { return values().generation.load(std::memory_order_acquire); }

bool any_set()
{
    for (std::size_t i = 0; i < kKeys; ++i) {
        if (value(static_cast<Key>(i)) != core::at(kInfo, i).fallback) {
            return true;
        }
    }
    return false;
}

void set(Key key, float number)
{
    const auto at = static_cast<std::size_t>(key);
    if (at >= kKeys || std::isnan(number)) {
        return;
    }
    Values& own = values();
    if (core::at(own.numbers, at).exchange(number, std::memory_order_relaxed) != number) {
        own.generation.fetch_add(1, std::memory_order_acq_rel);
    }
}

void reset()
{
    for (std::size_t i = 0; i < kKeys; ++i) {
        set(static_cast<Key>(i), core::at(kInfo, i).fallback);
    }
}

std::string command(const std::string& arguments)
{
    std::istringstream in(arguments);
    std::string name;
    if (!(in >> name)) {
        return listing();
    }
    if (name == "reset") {
        reset();
        return "rt dev: every key at its default";
    }
    std::string done;
    do {
        Key key = Key::kCount;
        std::string number;
        if (!key_named(name, &key) || !(in >> number)) {
            return "rt dev [<key> <value> ...] | rt dev reset - no key " + name + "; the keys:\n" + listing();
        }
        char* end = nullptr;
        const float parsed = std::strtof(number.c_str(), &end);
        if (end == number.c_str() || std::isnan(parsed)) {
            return "rt dev " + name + ": " + number + " isn't a number";
        }
        set(key, parsed);
        done += text::format("%s%s %g", done.empty() ? "" : ", ", name.c_str(), static_cast<double>(parsed));
    } while (in >> name);
    return "rt dev: " + done;
}

} // namespace render::rt::dev
