// NOT ORIGINAL - the relit mode: see rt_relit.h.
#include "engine/gfx/rt_relit.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "engine/file/disk_files.h"
#include "engine/gfx/lamp_fixtures.h"
#include "engine/gfx/light_store.h"
#include "engine/gfx/rt_display.h"
#include "engine/gfx/rt_lights.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/rt_sun.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"
#include "rt_relit_levels.h"

namespace render::rt {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kRadiansPerDegree = kPi / 180.0;
constexpr double kGoldenFraction = 0.6180339887498949; // (the azimuths' step)
constexpr double kHalf = 0.5;
constexpr std::size_t kBatchRays = std::size_t{1} << 20; // rays a probe_many call
constexpr float kLumaRed = 0.299F;                       // (Rec. 601, as the baked sun's samples)
constexpr float kLumaGreen = 0.587F;
constexpr float kLumaBlue = 0.114F;
constexpr uint32_t kByteMask = 0xFF;
constexpr int kRedShift = 16;
constexpr int kGreenShift = 8;
constexpr int kAlphaShift = 24;
constexpr float kBytesPerLight = 128.0F;
constexpr float kMaxByte = 255.0F;
constexpr std::size_t kMinFitVertices = 100;
constexpr float kDeadSunChannel = 0.1F; // (fit_relit_model) a channel's sun under this share of the strongest's: none
constexpr float kMinSunLight = kRelitMinSunLight;
constexpr float kBlackLight = 1.0F / 128.0F; // a colour this dark (luma) isn't fitted: unlit or painted black
constexpr int kFitRounds = 6; // the pairs' fit, then reweighted (and its light per edge made again) five times
constexpr double kLeastEdgeLight = 0.01; // an edge's light (its terms' mean x beta, beta summing to 1) at least this
constexpr int kLampRounds =
    4; // the lamp-lit vertices looked for at most this often           // the pairs' fit, then reweighted three times
constexpr double kSingular = 1e-12;
constexpr float kLeastRatio = 1e-3F; // a tint's least value before its logarithm
constexpr float kLeastLight = 1e-4F;
constexpr float kLeastWeight = 1e-6F;
constexpr float kUpNormal = 0.7F;          // a face this much up (or down) counts toward the world's winding
constexpr uint32_t kHashOne = 0x7FEB352DU; // (a 32-bit integer hash's steps - Wellons's lowbias32)
constexpr uint32_t kHashTwo = 0x846CA68BU;
constexpr int kHashShiftOne = 16;
constexpr int kHashShiftTwo = 15;
constexpr double kHashScale = 1.0 / 4294967296.0;
constexpr uint32_t kSunSalt = 0x9E3779B9U;
constexpr float kNearlyFlat = 0.9999F;
constexpr float kHermiteThree = 3.0F; // (smoothstep: t^2 (3 - 2t))
constexpr float kHermiteTwo = 2.0F;
constexpr double kThird = 1.0 / 3.0;
constexpr uint32_t kMeshSalt = 0x10000U; // (a vertex's hash: its mesh's index times this, plus its own)
constexpr float kShadowEdgeFacing = 0.95F; // (the fit's report) an edge's vertices facing the same way ...
constexpr float kShadowEdgeStep = 0.5F;    // ... and the rays' sun on one, not the other
constexpr float kFacingSun = 0.7F;         // (the fit's report) a face toward the sun (N.L above this) ...
constexpr float kSunlitShare = 0.75F;      // ... in the rays' sun
constexpr std::size_t kFacingLeast = 4;    // (facing_calibration) a mesh's vertices on each side at least
constexpr std::size_t kFacingMeshes = 16;  // meshes showing both sides at least (a median of a few tells little)
constexpr float kFacingMostFactor = 16.0F; // the sun's factor within 1/this - this
constexpr int kFacingSteps = 24;

struct SettingsSlot {
    std::mutex mutex;
    RelitSettings settings;
    std::string status = "relit: off";
};
SettingsSlot& settings_slot()
{
    static SettingsSlot slot;
    return slot;
}

[[nodiscard]] Vec3 normalised(const Vec3& vi)
{
    const float length = std::sqrt(dot(vi, vi));
    if (!(length > 0.0F) || !std::isfinite(length)) {
        return {0.0F, 1.0F, 0.0F};
    }
    return scaled(vi, 1.0F / length);
}

[[nodiscard]] float luma(const Rgbf& ch)
{
    return (kLumaRed * std::get<0>(ch)) + (kLumaGreen * std::get<1>(ch)) + (kLumaBlue * std::get<2>(ch));
}

uint32_t hashed(uint32_t x)
{
    x ^= x >> kHashShiftOne;
    x *= kHashOne;
    x ^= x >> kHashShiftTwo;
    x *= kHashTwo;
    x ^= x >> kHashShiftOne;
    return x;
}

// Two vectors at right angles to `n` (normalised), making a basis with it.
std::pair<Vec3, Vec3> basis_of(const Vec3& nv)
{
    const Vec3 helper = std::abs(y_of(nv)) < kNearlyFlat ? Vec3{0.0F, 1.0F, 0.0F} : Vec3{1.0F, 0.0F, 0.0F};
    const Vec3 tt = normalised(cross(helper, nv));
    return {tt, cross(nv, tt)};
}

// The k-th of `count` cosine-weighted directions over the hemisphere round `n`, turned by `turn` (0 - 1 of a circle).
// The k-th ray of a set of `count`, the set turned by `turn` (0 - 1 of a circle).
struct RayPick {
    uint32_t index = 0;
    uint32_t count = 1;
    double turn = 0.0;
};

Vec3 hemisphere_direction(const Vec3& nv, const std::pair<Vec3, Vec3>& sides, const RayPick& pick)
{
    const uint32_t idx = pick.index;
    const uint32_t count = pick.count;
    const double turn = pick.turn;
    const double height = (static_cast<double>(idx) + kHalf) / static_cast<double>(count);
    const double across = std::sqrt(height);
    const double angle = 2.0 * kPi * (std::fmod(static_cast<double>(idx) * kGoldenFraction, 1.0) + turn);
    const double up = std::sqrt(std::max(0.0, 1.0 - height));
    return normalised(plus(plus(scaled(sides.first, static_cast<float>(across * std::cos(angle))),
                                scaled(sides.second, static_cast<float>(across * std::sin(angle)))),
                           scaled(nv, static_cast<float>(up))));
}

// The k-th of `count` directions over the sun's disc (its radius `radius` radians), turned by `turn`.
Vec3 sun_direction(const Vec3& toward, const std::pair<Vec3, Vec3>& sides, const RayPick& pick, double radius)
{
    const uint32_t idx = pick.index;
    const uint32_t count = pick.count;
    const double turn = pick.turn;
    if (count <= 1) {
        return toward;
    }
    const double out = std::tan(radius) * std::sqrt((static_cast<double>(idx) + kHalf) / static_cast<double>(count));
    const double angle = 2.0 * kPi * (std::fmod(static_cast<double>(idx) * kGoldenFraction, 1.0) + turn);
    return normalised(plus(toward, plus(scaled(sides.first, static_cast<float>(out * std::cos(angle))),
                                        scaled(sides.second, static_cast<float>(out * std::sin(angle))))));
}

// Where each mesh is among `meshes`, by its id.
std::unordered_map<MeshId, std::size_t> index_of_ids(std::span<const RelitMesh> meshes)
{
    std::unordered_map<MeshId, std::size_t> out;
    for (std::size_t iv = 0; iv < meshes.size(); ++iv) {
        if (core::at(meshes, iv).id != 0) {
            out.emplace(core::at(meshes, iv).id, iv);
        }
    }
    return out;
}

bool is_wanted(std::span<const uint8_t> wanted, std::size_t mesh)
{
    return wanted.empty() || (mesh < wanted.size() && core::at(wanted, mesh) != 0);
}

// The colour (as light) at a point of a triangle: its corners' blended by the point's barycentrics.
Rgbf colour_at(const RelitMesh& mesh, uint32_t primitive, const Vec3& point)
{
    if (primitive >= mesh.triangles.size()) {
        return {};
    }
    const auto [one, two, three] = core::at(mesh.triangles, primitive);
    const std::size_t count = std::min(mesh.positions.size(), mesh.colours.size());
    if (one >= count || two >= count || three >= count) {
        return {};
    }
    const Vec3& pa = core::at(mesh.positions, one);
    const Vec3 e1 = minus(core::at(mesh.positions, two), pa);
    const Vec3 e2 = minus(core::at(mesh.positions, three), pa);
    const Vec3 pv = minus(point, pa);
    const float d11 = dot(e1, e1);
    const float d12 = dot(e1, e2);
    const float d22 = dot(e2, e2);
    const float p1 = dot(pv, e1);
    const float p2 = dot(pv, e2);
    const float det = (d11 * d22) - (d12 * d12);
    float vi = 0.0F;
    float w = 0.0F;
    if (std::abs(det) > kLeastLight) {
        vi = std::clamp(((d22 * p1) - (d12 * p2)) / det, 0.0F, 1.0F);
        w = std::clamp(((d11 * p2) - (d12 * p1)) / det, 0.0F, 1.0F - vi);
    }
    const float u = 1.0F - vi - w;
    // (round L) the light the vertices show when the bounce gives it (physical), else the baked colours'
    const bool shown = mesh.light.size() >= count;
    const Rgbf ca = shown ? core::at(mesh.light, one) : colour_light(core::at(mesh.colours, one));
    const Rgbf cb = shown ? core::at(mesh.light, two) : colour_light(core::at(mesh.colours, two));
    const Rgbf cc = shown ? core::at(mesh.light, three) : colour_light(core::at(mesh.colours, three));
    Rgbf out{};
    for (std::size_t ch = 0; ch < out.size(); ++ch) {
        core::at(out, ch) = (core::at(ca, ch) * u) + (core::at(cb, ch) * vi) + (core::at(cc, ch) * w);
    }
    return out;
}

// The vertices of the wanted meshes in batches of whole vertices with at most kBatchRays rays: `rays_of` says a
// vertex's count, `make` writes them, `take` reads their answers. (added for the moving light) With `ask`: one half -
// the rays recorded into it (asked), or its answers taken (answered).
using VertexRef = RelitRun;

template <typename RaysOf, typename Make, typename Take>
void trace_in_batches(std::span<const RelitMesh> meshes, std::span<const uint8_t> wanted, RayTracing& tracer,
                      RelitStats* stats, RaysOf rays_of, Make make, Take take, RelitAsk* ask)
{
    if (ask != nullptr && ask->answered) {
        const bool whole = ask->answers.size() == ask->requests.size();
        for (const VertexRef& ref : ask->runs) {
            take(ref, whole ? std::span<const ProbeResult>(ask->answers).subspan(ref.first, ref.count)
                            : std::span<const ProbeResult>());
        }
        stats->vertices += ask->runs.size();
        stats->rays += ask->requests.size();
        return;
    }
    if (ask != nullptr) {
        std::vector<RelitSpan> spans = ask->spans;
        if (spans.empty()) {
            for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
                if (is_wanted(wanted, mi)) {
                    spans.push_back({.mesh = mi, .first = 0, .end = core::at(meshes, mi).positions.size()});
                }
            }
        }
        for (const RelitSpan& span : spans) {
            const std::size_t mi = span.mesh;
            const std::size_t vertices = std::min(span.end, mi < meshes.size() ? core::at(meshes, mi).positions.size() : 0);
            for (std::size_t vi = span.first; vi < vertices; ++vi) {
                const uint32_t count = rays_of(mi, vi);
                if (count == 0) {
                    continue;
                }
                const VertexRef ref{
                    .mesh = mi, .vertex = vi, .first = static_cast<uint32_t>(ask->requests.size()), .count = count};
                make(ref, &ask->requests);
                ask->runs.push_back(ref);
            }
        }
        return;
    }
    std::vector<ProbeRequest> requests;
    std::vector<ProbeResult> results;
    std::vector<VertexRef> batch;
    const auto flush = [&]() {
        if (batch.empty()) {
            return;
        }
        tracer.probe_many(requests, &results);
        stats->rays += requests.size();
        const bool answered = results.size() == requests.size();
        for (const VertexRef& ref : batch) {
            take(ref, answered ? std::span<const ProbeResult>(results).subspan(ref.first, ref.count)
                               : std::span<const ProbeResult>());
        }
        requests.clear();
        batch.clear();
    };
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        if (!is_wanted(wanted, mi)) {
            continue;
        }
        const RelitMesh& mesh = core::at(meshes, mi);
        const std::size_t vertices = mesh.positions.size();
        const bool made = mesh.sources.size() == vertices;
        for (std::size_t vi = 0; vi < vertices; ++vi) {
            // (building relief's made vertices take their sources' light: relit_derive)
            const uint32_t count = made && core::at(mesh.sources, vi).count != 0 ? 0U : rays_of(mi, vi);
            if (count == 0) {
                continue;
            }
            if (requests.size() + count > kBatchRays) {
                flush();
            }
            const VertexRef ref{
                .mesh = mi, .vertex = vi, .first = static_cast<uint32_t>(requests.size()), .count = count};
            make(ref, &requests);
            batch.push_back(ref);
            ++stats->vertices;
        }
    }
    flush();
}

// (added by building relief) The made vertices of the meshes `wanted` says given their sources' light.
void derive_wanted(std::span<const RelitMesh> meshes, std::span<const uint8_t> wanted, std::vector<RelitVertices>* light)
{
    for (std::size_t mi = 0; mi < meshes.size() && mi < light->size(); ++mi) {
        if (is_wanted(wanted, mi) && !core::at(meshes, mi).sources.empty()) {
            relit_derive(core::at(meshes, mi), &core::at(*light, mi));
        }
    }
}

// (added for the moving light) derive_wanted after a trace: at once, or once an asked trace's answers are taken - the
// meshes its spans are in (a mesh's made vertices are its last: derived again when its last span is taken).
void derive_traced(std::span<const RelitMesh> meshes, std::span<const uint8_t> wanted, std::vector<RelitVertices>* light,
                   const RelitAsk* ask)
{
    if (ask == nullptr || (ask->answered && ask->spans.empty())) {
        derive_wanted(meshes, wanted, light);
        return;
    }
    if (!ask->answered) {
        return;
    }
    std::vector<uint8_t> spanned(meshes.size(), 0);
    for (const RelitSpan& span : ask->spans) {
        if (span.mesh < spanned.size()) {
            core::at(spanned, span.mesh) = 1;
        }
    }
    derive_wanted(meshes, spanned, light);
}

// The sun's direct term of a vertex toward `toward`.
float sun_term(const RelitVertex& vertex, const Vec3& toward)
{
    return vertex.sun * std::max(0.0F, dot(vertex.normal, toward));
}

// The model's light at a vertex with the sun's colour `a` (per channel).
Rgbf model_light(const RelitModel& model, const Rgbf& pa, const RelitVertex& vertex, const Vec3& toward)
{
    const float sv = sun_term(vertex, toward);
    Rgbf out{};
    for (std::size_t ch = 0; ch < out.size(); ++ch) {
        core::at(out, ch) = (core::at(pa, ch) * sv) + (core::at(model.sky, ch) * vertex.sky) +
                            (core::at(model.bounce, ch) * core::at(vertex.bounce, ch)) +
                            (core::at(model.lamps, ch) * core::at(vertex.lamp, ch)) + // (the lamps' term: 0 until fitted)
                            core::at(model.floor, ch); // (round bounce unit 2: the bake's floor - 0 once in the unit)
    }
    return out;
}

// How far an edge counts in the fit: 1, but an edge across a traced shadow's border (one vertex's sun share
// kShadowEdgeStep over the other's) counts only where the bake has a shadow there too - its colours step down into the
// traced shade, by kRelitLampLow or more (from none at a step of 1). Where the bake has no such shadow (the traced
// geometry's own shadows - its cut-outs, its night pieces, its other meshes - or the bake's shadows left out or
// softened away) the traced border says nothing of the sun's strength, and they are most of them: Berlin's and
// Boston's ~16000 traced borders step 1.00 at the median in the bake, and a fit told by them took the sun to a fifth
// of what the bake's faces show (the faces toward the sun over those turned away: 2.17 in Berlin's bake, 1.43 in that
// fit). (The bake's shadows the rays don't see are edges whose terms don't change: errors the fit weighs down.)
float shadow_edge_trust(const RelitMesh& mesh, const RelitVertices& vertices, std::pair<uint32_t, uint32_t> edge)
{
    const RelitVertex& first = core::at(vertices, edge.first);
    const RelitVertex& second = core::at(vertices, edge.second);
    if (std::abs(first.sun - second.sun) < kShadowEdgeStep) {
        return 1.0F;
    }
    const bool first_lit = first.sun > second.sun;
    const float lit = luma(colour_light(core::at(mesh.colours, first_lit ? edge.first : edge.second)));
    const float shade = luma(colour_light(core::at(mesh.colours, first_lit ? edge.second : edge.first)));
    const float step = lit / std::max(shade, kLeastLight);
    return std::clamp((step - 1.0F) / (kRelitLampLow - 1.0F), 0.0F, 1.0F);
}

// Whether a mesh's used vertices are all one colour (within a byte a channel): painted, not lit by the bake.
bool one_colour(const RelitMesh& mesh, const RelitVertices& vertices)
{
    const std::size_t count = std::min(vertices.size(), mesh.colours.size());
    bool first = true;
    std::array<uint32_t, 3> low{};
    std::array<uint32_t, 3> high{};
    for (std::size_t vi = 0; vi < count; ++vi) {
        if (!core::at(vertices, vi).used) {
            continue;
        }
        const uint32_t colour = core::at(mesh.colours, vi);
        const std::array<uint32_t, 3> bytes{(colour >> kRedShift) & kByteMask, (colour >> kGreenShift) & kByteMask,
                                            colour & kByteMask};
        for (std::size_t ch = 0; ch < 3; ++ch) {
            core::at(low, ch) = first ? core::at(bytes, ch) : std::min(core::at(low, ch), core::at(bytes, ch));
            core::at(high, ch) = first ? core::at(bytes, ch) : std::max(core::at(high, ch), core::at(bytes, ch));
        }
        first = false;
    }
    for (std::size_t ch = 0; ch < 3; ++ch) {
        if (core::at(high, ch) > core::at(low, ch) + 1U) {
            return false;
        }
    }
    return true;
}

// (the bake's evidence - RelitMesh::baked_triangles) The triangles the bake's light is on (their vertices:
// relit_baked_vertex).
std::span<const std::array<uint32_t, 3>> baked_triangles(const RelitMesh& mesh)
{
    return mesh.baked_triangles.empty() ? std::span<const std::array<uint32_t, 3>>(mesh.triangles)
                                        : std::span<const std::array<uint32_t, 3>>(mesh.baked_triangles);
}

// The sun's strength against the rest of the light, told by which way faces turn: in each mesh (one tint) with faces
// toward the bake's sun in the rays' sun (N.L over kFacingSun, sun share over kSunlitShare) and faces turned from it
// (N.L under 0), the bake's colours' medians over the two give how much brighter the sun makes the faces it reaches;
// the factor on the model's sun that makes its light's medians the same, the meshes' median. The edges' fit tells the
// light's parts by their changes along each mesh - but the sun's changes are mostly its traced shadows' borders, and
// where the bake has no such shadow they say nothing (shadow_edge_trust), so the few left can't be told from colour
// changes that happen to lie on a border: alone they made Berlin's sun too strong (its faces 3.48 x against the
// bake's 2.17), all of them too weak (1.43 x). 1 when fewer than kFacingMeshes meshes show both sides. Channel by
// channel (`channel`: 0 red, 1 green, 2 blue) - a tint's colour weighs the sun's and the sky's differently.
constexpr std::size_t kLumaChannel = 3; // (facing_calibration: the luminance, not a channel)
float facing_calibration(std::span<const RelitMesh> meshes, std::span<const RelitVertices> light, const RelitModel& model,
                         std::size_t channel)
{
    const auto part = [channel](const Rgbf& colour) {
        return channel == kLumaChannel ? luma(colour) : core::at(colour, channel);
    };
    struct Toward {
        float sun = 0.0F;  // the model's sun here (luma)
        float rest = 0.0F; // the rest of its light
    };
    struct Sides {
        std::vector<Toward> toward;
        float toward_baked = 0.0F; // the bake's median there
        float away_ratio = 0.0F;   // log(bake's median over the model's) on the side turned away
    };
    const auto median_of = [](std::vector<float>* values) {
        const auto middle = values->begin() + static_cast<std::ptrdiff_t>(values->size() / 2);
        std::ranges::nth_element(*values, middle);
        return *middle;
    };
    const float sun_light = part(model.sun);
    std::vector<Sides> sides;
    for (std::size_t mi = 0; mi < meshes.size() && mi < light.size(); ++mi) {
        const RelitMesh& mesh = core::at(meshes, mi);
        const RelitVertices& vertices = core::at(light, mi);
        if (one_colour(mesh, vertices)) {
            continue;
        }
        Sides made;
        std::vector<float> toward_baked;
        std::vector<float> away_baked;
        std::vector<float> away_model;
        const std::size_t count = std::min(vertices.size(), mesh.colours.size());
        for (std::size_t vi = 0; vi < count; ++vi) {
            const RelitVertex& vertex = core::at(vertices, vi);
            const float y = part(colour_light(core::at(mesh.colours, vi)));
            if (!vertex.used || y < kBlackLight || !relit_baked_vertex(mesh, vi)) {
                continue;
            }
            const float nl = dot(vertex.normal, model.toward);
            RelitVertex shaded = vertex;
            shaded.sun = 0.0F;
            const float rest = part(model_light(model, model.sun, shaded, model.toward));
            if (nl > kFacingSun && vertex.sun > kSunlitShare) {
                made.toward.push_back({.sun = sun_light * vertex.sun * nl, .rest = rest});
                toward_baked.push_back(y);
            } else if (nl < 0.0F && rest > kLeastLight) {
                away_baked.push_back(y);
                away_model.push_back(rest);
            }
        }
        if (made.toward.size() < kFacingLeast || away_baked.size() < kFacingLeast) {
            continue;
        }
        made.toward_baked = median_of(&toward_baked);
        made.away_ratio = std::log(median_of(&away_baked) / median_of(&away_model));
        sides.push_back(std::move(made));
    }
    if (sides.size() < kFacingMeshes) {
        return 1.0F;
    }
    // the meshes' median of log(the model's toward over away / the bake's) at a factor k on the sun: rises with k
    std::vector<float> lights;
    std::vector<float> misses(sides.size());
    const auto miss_at = [&](float factor) {
        for (std::size_t si = 0; si < sides.size(); ++si) {
            const Sides& each = core::at(sides, si);
            lights.clear();
            for (const Toward& vertex : each.toward) {
                lights.push_back((factor * vertex.sun) + vertex.rest);
            }
            // (the bake's toward over away against the model's: log(model toward) - log(bake toward) + away_ratio)
            core::at(misses, si) = std::log(std::max(median_of(&lights), kLeastLight) / each.toward_baked) + each.away_ratio;
        }
        return median_of(&misses);
    };
    float low = 1.0F / kFacingMostFactor;
    float high = kFacingMostFactor;
    if (miss_at(low) >= 0.0F) {
        return low;
    }
    if (miss_at(high) <= 0.0F) {
        return high;
    }
    for (int step = 0; step < kFacingSteps; ++step) {
        const float middle = std::sqrt(low * high);
        (miss_at(middle) < 0.0F ? low : high) = middle;
    }
    return std::sqrt(low * high);
}

// The model's light at a vertex at the bake (its sun toward the bake's): what its tint is taken over.
Rgbf baked_light(const RelitModel& model, const RelitVertex& vertex)
{
    RelitVertex at_bake = vertex;
    at_bake.sun = vertex.sun_baked;
    return model_light(model, model.sun, at_bake, model.toward);
}

float smoothstep(float low, float high, float x)
{
    const float tt = std::clamp((x - low) / (high - low), 0.0F, 1.0F);
    return tt * tt * (kHermiteThree - (kHermiteTwo * tt));
}

// A mesh's tints in logarithms: each vertex's own (its colour over the model's light), its neighbourhood's, and how far
// the model vouches for it.
struct TintField {
    std::vector<Rgbf> own;
    std::vector<Rgbf> nearby;
    std::vector<float> confidence; // (the vertex's own: an excluded vertex's too - it only spreads nothing)
    std::vector<uint8_t> spread;   // its neighbourhood gave a tint (else nearby is its own)
};

// The level's light as the model gives it: the floor under which no vertex's light is taken (a share of the mean),
// and the median (the confidence's scale).
struct LightScale {
    Rgbf floor{kLeastLight, kLeastLight, kLeastLight};
    float median = 1.0F;
};

LightScale light_scale(std::span<const RelitMesh> meshes, std::span<const RelitVertices> light, const RelitModel& model)
{
    LightScale out;
    Rgbf mean{};
    std::vector<float> lumas;
    for (std::size_t mi = 0; mi < meshes.size() && mi < light.size(); ++mi) {
        for (const RelitVertex& vertex : core::at(light, mi)) {
            if (!vertex.used) {
                continue;
            }
            const Rgbf en = model_light(model, model.sun, vertex, model.toward);
            for (std::size_t ch = 0; ch < mean.size(); ++ch) {
                core::at(mean, ch) += core::at(en, ch);
            }
            lumas.push_back(luma(en));
        }
    }
    if (lumas.empty()) {
        return out;
    }
    for (std::size_t ch = 0; ch < mean.size(); ++ch) {
        core::at(out.floor, ch) =
            std::max(kLeastLight, kRelitFloorShare * core::at(mean, ch) / static_cast<float>(lumas.size()));
    }
    const auto middle = lumas.begin() + static_cast<std::ptrdiff_t>(lumas.size() / 2);
    std::ranges::nth_element(lumas, middle);
    out.median = std::max(*middle, kLeastLight);
    return out;
}

// The tints of a mesh: each vertex's own, and its neighbourhood's - a normalised convolution over the mesh's edges,
// kRelitSmoothPasses rings out, each vertex weighted by its confidence (its light over kRelitConfidence x the level's
// median, at most 1; 0 for the vertices `excluded` marks), so the vertices the model vouches for spread their tints
// into those it can't.
TintField local_tints(const RelitMesh& mesh, const RelitVertices& vertices, const RelitModel& model,
                      const LightScale& scale, std::span<const uint8_t> excluded)
{
    const std::size_t count = std::min(vertices.size(), mesh.colours.size());
    TintField out;
    out.own.assign(count, Rgbf{});
    out.confidence.assign(count, 0.0F);
    std::vector<float> weight(count, 0.0F); // (what each spreads: its confidence, 0 when excluded)
    for (std::size_t vi = 0; vi < count; ++vi) {
        const RelitVertex& vertex = core::at(vertices, vi);
        if (!vertex.used) {
            continue;
        }
        const Rgbf en = model_light(model, model.sun, vertex, model.toward);
        const Rgbf y = colour_light(core::at(mesh.colours, vi));
        for (std::size_t ch = 0; ch < en.size(); ++ch) {
            const float ratio = core::at(y, ch) / std::max(core::at(en, ch), core::at(scale.floor, ch));
            core::at(core::at(out.own, vi), ch) = std::log(std::max(ratio, kLeastRatio));
        }
        const bool left_out = vi < excluded.size() && core::at(excluded, vi) != 0;
        core::at(out.confidence, vi) = std::min(1.0F, luma(en) / (kRelitConfidence * scale.median));
        core::at(weight, vi) = left_out ? 0.0F : core::at(out.confidence, vi);
    }
    std::vector<std::vector<uint32_t>> neighbours(count);
    for (const auto& [one, two, three] : mesh.triangles) {
        if (one >= count || two >= count || three >= count) {
            continue;
        }
        for (const auto& [from, to] : {std::pair{one, two}, std::pair{two, three}, std::pair{three, one}}) {
            if (from != to) {
                core::at(neighbours, from).push_back(to);
                core::at(neighbours, to).push_back(from);
            }
        }
    }
    std::vector<Rgbf> numerator(count);
    std::vector<float> denominator(count);
    for (std::size_t vi = 0; vi < count; ++vi) {
        for (std::size_t ch = 0; ch < 3; ++ch) {
            core::at(core::at(numerator, vi), ch) = core::at(core::at(out.own, vi), ch) * core::at(weight, vi);
        }
        core::at(denominator, vi) = core::at(weight, vi);
    }
    for (uint32_t pass = 0; pass < kRelitSmoothPasses; ++pass) {
        std::vector<Rgbf> next_numerator = numerator;
        std::vector<float> next_denominator = denominator;
        for (std::size_t vi = 0; vi < count; ++vi) {
            const std::vector<uint32_t>& around = core::at(neighbours, vi);
            if (around.empty()) {
                continue;
            }
            Rgbf nv = core::at(numerator, vi);
            float dv = core::at(denominator, vi);
            for (const uint32_t other : around) {
                for (std::size_t ch = 0; ch < 3; ++ch) {
                    core::at(nv, ch) += core::at(core::at(numerator, other), ch);
                }
                dv += core::at(denominator, other);
            }
            const auto share = static_cast<float>(around.size() + 1);
            for (std::size_t ch = 0; ch < 3; ++ch) {
                core::at(core::at(next_numerator, vi), ch) = core::at(nv, ch) / share;
            }
            core::at(next_denominator, vi) = dv / share;
        }
        numerator = std::move(next_numerator);
        denominator = std::move(next_denominator);
    }
    out.nearby = out.own;
    out.spread.assign(count, 0);
    for (std::size_t vi = 0; vi < count; ++vi) {
        if (core::at(vertices, vi).used && core::at(denominator, vi) > kLeastWeight) {
            core::at(out.spread, vi) = 1;
            for (std::size_t ch = 0; ch < 3; ++ch) {
                core::at(core::at(out.nearby, vi), ch) =
                    core::at(core::at(numerator, vi), ch) / core::at(denominator, vi);
            }
        }
    }
    return out;
}

// A colour of logarithms back as a colour.
Rgbf exp_of(const Rgbf& logs)
{
    return {std::exp(std::get<0>(logs)), std::exp(std::get<1>(logs)), std::exp(std::get<2>(logs))};
}

Rgbf times(const Rgbf& one, const Rgbf& other)
{
    return {std::get<0>(one) * std::get<0>(other), std::get<1>(one) * std::get<1>(other),
            std::get<2>(one) * std::get<2>(other)};
}

// M x = 1 solved on the coefficients `use` keeps (the others 0): false when singular.
bool solve_square(const std::array<std::array<double, 3>, 3>& mi, const std::array<bool, 3>& use,
                  std::array<double, 3>* out)
{
    std::array<std::size_t, 3> map{};
    std::size_t nv = 0;
    for (std::size_t idx = 0; idx < use.size(); ++idx) {
        if (core::at(use, idx)) {
            core::at(map, nv++) = idx;
        }
    }
    std::array<std::array<double, 4>, 3> pa{}; // [row][column], the last column the right side
    for (std::size_t row = 0; row < nv; ++row) {
        for (std::size_t ch = 0; ch < nv; ++ch) {
            core::at(core::at(pa, row), ch) = core::at(core::at(mi, core::at(map, row)), core::at(map, ch));
        }
        core::at(core::at(pa, row), 3) = 1.0;
    }
    for (std::size_t col = 0; col < nv; ++col) {
        std::size_t pivot = col;
        for (std::size_t row = col + 1; row < nv; ++row) {
            if (std::abs(core::at(core::at(pa, row), col)) > std::abs(core::at(core::at(pa, pivot), col))) {
                pivot = row;
            }
        }
        if (std::abs(core::at(core::at(pa, pivot), col)) < kSingular) {
            return false;
        }
        std::swap(core::at(pa, col), core::at(pa, pivot));
        const double inverse = 1.0 / core::at(core::at(pa, col), col);
        for (double& value : core::at(pa, col)) {
            value *= inverse;
        }
        for (std::size_t row = 0; row < nv; ++row) {
            if (row == col) {
                continue;
            }
            const double factor = core::at(core::at(pa, row), col);
            for (std::size_t ch = 0; ch < core::at(pa, row).size(); ++ch) {
                core::at(core::at(pa, row), ch) -= factor * core::at(core::at(pa, col), ch);
            }
        }
    }
    *out = {};
    for (std::size_t row = 0; row < nv; ++row) {
        core::at(*out, core::at(map, row)) = core::at(core::at(pa, row), 3);
    }
    return true;
}

// The direction of one channel's coefficients (a, b, g) from neighbouring vertices: two vertices joined by an edge
// share their surface's colour, so their colours' ratio is their light's - y_i E_j = y_j E_i, a condition on the
// coefficients that no tint enters: (a, b, g) . (y_i x_j - y_j x_i) = 0, x = (S, K, B). Each edge gives one (its
// difference d, over y_i + y_j so a dark pair counts as much as a bright one); the coefficients minimise the sum of
// (beta . d)^2 with beta at least 0 and summing to 1 (the channel's scale isn't in the condition), each edge's over
// (beta . c)^2 - c = y_i x_j + y_j x_i, beta the round before's -: (y_i E_j - y_j E_i) / (y_i E_j + y_j E_i) is half the
// difference of the light's and the colours' log ratios along the edge (nearly), so an edge across a change of colour
// (a painted stripe, the bake's own unevenness) misses by the same under any light. Measured in the light's own units
// instead, the coefficients whose terms are small everywhere (the bounce's) made every such edge cheapest and took the
// light from the sun (Berlin's fit found a fifth of its bake's sun so); over the light's mean, those that make the
// light's contrast across edges large (the sun's) took it from the sky. Reweighted
// kFitRounds - 1 times toward the median residual (an edge across a change of colour counts little). Also its
// objective (the last round's weights) and the least one without the sun's coefficient (with nearly as small an
// objective, the bake's light needs no sun: an indoor level), and the median residual (relative).
struct PairEdge {
    std::array<float, 3> difference{}; // d
    std::array<float, 3> across{};     // c: (y_i x_j + y_j x_i), over y_i + y_j as d
    float trust = 1.0F;                // how far the edge counts (a traced shadow's edge: the bake's agreement there)
};
struct PairFit {
    std::array<double, 3> beta{};
    double objective = 0.0;
    double without_sun = 0.0;
    double spread = 0.0;
};
PairFit pair_direction(std::span<const PairEdge> edges)
{
    PairFit fit;
    std::vector<double> robust(edges.size(), 1.0);
    std::vector<double> weights(edges.size(), 1.0);
    std::array<double, 3> beta{kThird, kThird, kThird};
    const auto dot3 = [](const std::array<double, 3>& coefficients, const std::array<float, 3>& terms) {
        return (core::at(coefficients, 0) * core::at(terms, 0)) + (core::at(coefficients, 1) * core::at(terms, 1)) +
               (core::at(coefficients, 2) * core::at(terms, 2));
    };
    const auto light_of = [&dot3](const std::array<double, 3>& coefficients, const std::array<float, 3>& terms) {
        return std::max(dot3(coefficients, terms), kLeastEdgeLight);
    };
    // an edge's error under `coefficients`: |beta . d| / (beta . c), at most 1 (d's parts are never more than c's);
    // 1 where the light is none - colours the model gives no light to are its worst miss, not a free one
    const auto relative = [&dot3](const std::array<double, 3>& coefficients, const PairEdge& edge) {
        const double light = dot3(coefficients, edge.across);
        return light > kSingular ? std::min(std::abs(dot3(coefficients, edge.difference)) / light, 1.0) : 1.0;
    };
    for (int round = 0; round < kFitRounds; ++round) {
        for (std::size_t idx = 0; idx < edges.size(); ++idx) {
            const double light = light_of(beta, core::at(edges, idx).across);
            core::at(weights, idx) = core::at(robust, idx) * core::at(edges, idx).trust / (light * light);
        }
        std::array<std::array<double, 3>, 3> mi{};
        for (std::size_t idx = 0; idx < edges.size(); ++idx) {
            const std::array<float, 3>& dv = core::at(edges, idx).difference;
            for (std::size_t row = 0; row < 3; ++row) {
                for (std::size_t ch = 0; ch < 3; ++ch) {
                    core::at(core::at(mi, row), ch) += core::at(weights, idx) * core::at(dv, row) * core::at(dv, ch);
                }
            }
        }
        // every subset of the coefficients (the others 0): beta = M^-1 1 / (1 . M^-1 1) on it - the least objective
        // among those with no coefficient below 0
        double best = -1.0;
        double best_without_sun = -1.0;
        constexpr uint32_t kSubsets = 8;
        for (uint32_t subset = 1; subset < kSubsets; ++subset) {
            const std::array<bool, 3> use{(subset & 1U) != 0U, (subset & 2U) != 0U, (subset & 4U) != 0U};
            std::array<double, 3> solved{};
            if (!solve_square(mi, use, &solved)) {
                continue;
            }
            const double total = core::at(solved, 0) + core::at(solved, 1) + core::at(solved, 2);
            if (!(std::abs(total) > kSingular)) {
                continue;
            }
            const std::array<double, 3> candidate{core::at(solved, 0) / total, core::at(solved, 1) / total,
                                                  core::at(solved, 2) / total};
            if (std::ranges::any_of(candidate, [](double pb) { return pb < 0.0; })) {
                continue;
            }
            // (judged by the edges' own relative errors under it: the least squares' weights are the round before's)
            double objective = 0.0;
            for (std::size_t idx = 0; idx < edges.size(); ++idx) {
                const double error = relative(candidate, core::at(edges, idx));
                objective += core::at(robust, idx) * core::at(edges, idx).trust * error * error;
            }
            if (best < 0.0 || objective < best) {
                best = objective;
                beta = candidate;
            }
            if ((subset & 1U) == 0U && (best_without_sun < 0.0 || objective < best_without_sun)) {
                best_without_sun = objective;
            }
        }
        std::vector<double> residuals(edges.size());
        for (std::size_t idx = 0; idx < edges.size(); ++idx) {
            core::at(residuals, idx) = relative(beta, core::at(edges, idx));
        }
        std::vector<double> sorted = residuals;
        const auto middle = sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2);
        std::ranges::nth_element(sorted, middle);
        const double floor = std::max(*middle, kSingular);
        fit.spread = *middle;
        fit.objective = std::max(best, 0.0);
        fit.without_sun = std::max(best_without_sun, 0.0);
        for (std::size_t idx = 0; idx < edges.size(); ++idx) {
            core::at(robust, idx) = 1.0 / std::max(core::at(residuals, idx), floor);
        }
    }
    fit.beta = beta;
    return fit;
}

// --- a small JSON reader: objects, strings, numbers, true / false / null, arrays skipped -----------------------------

class JsonReader {
public:
    explicit JsonReader(std::string_view text) : text_(text) {}

    bool skip_space()
    {
        while (at_ < text_.size() && (core::at(text_, at_) == ' ' || core::at(text_, at_) == '\n' ||
                                      core::at(text_, at_) == '\r' || core::at(text_, at_) == '\t')) {
            ++at_;
        }
        return at_ < text_.size();
    }
    bool take(char ch)
    {
        if (skip_space() && core::at(text_, at_) == ch) {
            ++at_;
            return true;
        }
        return false;
    }
    [[nodiscard]] bool peek(char ch) { return skip_space() && core::at(text_, at_) == ch; }
    bool string(std::string* out)
    {
        if (!take('"')) {
            return false;
        }
        out->clear();
        while (at_ < text_.size() && core::at(text_, at_) != '"') {
            if (core::at(text_, at_) == '\\' && at_ + 1 < text_.size()) {
                ++at_;
            }
            out->push_back(core::at(text_, at_++));
        }
        return take('"');
    }
    // A value of any kind passed over; `number` / `flag` set when it was one.
    struct Scalar {
        bool is_number = false;
        double number = 0.0;
        bool is_flag = false;
        bool flag = false;
        bool is_text = false; // (added by the scene's sun: "sun": "level")
        std::string text;
    };
    bool value(Scalar* scalar)
    {
        *scalar = {};
        if (!skip_space()) {
            return false;
        }
        const char ch = core::at(text_, at_);
        if (ch == '"') {
            scalar->is_text = true;
            return string(&scalar->text);
        }
        if (ch == '{' || ch == '[') {
            return skip_container();
        }
        if (text_.substr(at_).starts_with("true") || text_.substr(at_).starts_with("false")) {
            scalar->is_flag = true;
            scalar->flag = ch == 't';
            at_ += scalar->flag ? std::string_view("true").size() : std::string_view("false").size();
            return true;
        }
        if (text_.substr(at_).starts_with("null")) {
            at_ += std::string_view("null").size();
            return true;
        }
        const std::size_t start = at_;
        while (at_ < text_.size() &&
               (std::string_view("+-.eE0123456789").find(core::at(text_, at_)) != std::string_view::npos)) {
            ++at_;
        }
        if (at_ == start) {
            return false;
        }
        scalar->is_number = true;
        scalar->number = std::strtod(std::string(text_.substr(start, at_ - start)).c_str(), nullptr);
        return true;
    }

private:
    bool skip_container()
    {
        const char open = core::at(text_, at_);
        const char close = open == '{' ? '}' : ']';
        ++at_;
        if (take(close)) {
            return true;
        }
        while (true) {
            if (open == '{') {
                std::string key;
                if (!string(&key) || !take(':')) {
                    return false;
                }
            }
            Scalar ignored;
            if (!value(&ignored)) {
                return false;
            }
            if (take(close)) {
                return true;
            }
            if (!take(',')) {
                return false;
            }
        }
    }

    std::string_view text_;
    std::size_t at_ = 0;
};

bool parse_level(JsonReader& reader, RelitLevel* level)
{
    if (!reader.take('{')) {
        return false;
    }
    if (reader.take('}')) {
        return true;
    }
    while (true) {
        std::string key;
        JsonReader::Scalar scalar;
        if (!reader.string(&key) || !reader.take(':') || !reader.value(&scalar)) {
            return false;
        }
        if (key == "relit" && scalar.is_flag) {
            level->off = !scalar.flag;
        } else if (key == "north" && scalar.is_number && std::isfinite(scalar.number)) {
            constexpr double kFullTurn = 360.0;
            level->north_set = true;
            level->north_heading = static_cast<float>(std::fmod(std::fmod(scalar.number, kFullTurn) + kFullTurn, kFullTurn));
        }
        if (reader.take('}')) {
            return true;
        }
        if (!reader.take(',')) {
            return false;
        }
    }
}

} // namespace

void set_relit_settings(const RelitSettings& settings)
{
    RelitSettings kept = settings;
    kept.sky_rays = std::clamp(kept.sky_rays, 1U, kRelitMaxSkyRays);
    kept.sun_rays = std::clamp(kept.sun_rays, 1U, kRelitMaxSunRays);
    SettingsSlot& slot = settings_slot();
    const std::scoped_lock lock(slot.mutex);
    slot.settings = kept;
}

RelitSettings relit_settings()
{
    SettingsSlot& slot = settings_slot();
    const std::scoped_lock lock(slot.mutex);
    return slot.settings;
}

void set_relit_status(std::string text)
{
    SettingsSlot& slot = settings_slot();
    const std::scoped_lock lock(slot.mutex);
    slot.status = std::move(text);
}

std::string relit_status()
{
    SettingsSlot& slot = settings_slot();
    const std::scoped_lock lock(slot.mutex);
    return slot.status;
}

namespace {
ScreenProbe& screen_probe_slot()
{
    static ScreenProbe probe = nullptr;
    return probe;
}
} // namespace

void set_screen_probe(ScreenProbe probe) { screen_probe_slot() = probe; }

std::string screen_probe(float across, float down, bool solid)
{
    const ScreenProbe probe = screen_probe_slot();
    return probe != nullptr ? probe(across, down, solid) : std::string("rt probe: no ray tracing");
}

bool parse_relit_levels(std::string_view json, std::vector<RelitLevel>* out)
{
    JsonReader reader(json);
    if (!reader.take('{')) {
        return false;
    }
    if (reader.take('}')) {
        return true;
    }
    while (true) {
        std::string key;
        if (!reader.string(&key) || !reader.take(':')) {
            return false;
        }
        if (key == "levels" && reader.peek('{')) {
            reader.take('{');
            if (!reader.take('}')) {
                while (true) {
                    RelitLevel level;
                    if (!reader.string(&level.name) || !reader.take(':') || !parse_level(reader, &level)) {
                        return false;
                    }
                    out->push_back(std::move(level));
                    if (reader.take('}')) {
                        break;
                    }
                    if (!reader.take(',')) {
                        return false;
                    }
                }
            }
        } else {
            JsonReader::Scalar ignored;
            if (!reader.value(&ignored)) {
                return false;
            }
        }
        if (reader.take('}')) {
            return true;
        }
        if (!reader.take(',')) {
            return false;
        }
    }
}

std::string_view built_in_relit_levels() { return kRelitLevelsJson; }

const std::vector<RelitLevel>& relit_levels()
{
    static const std::vector<RelitLevel> kLevels = [] {
        std::vector<RelitLevel> levels;
        if (!parse_relit_levels(built_in_relit_levels(), &levels)) {
            get_log("rt_relit: the built-in level list isn't valid JSON of its layout");
        }
        std::string text;
        const std::string path = std::string(build_info::executable_directory()) + "thug2-decomp-relit.json";
        if (fs::read_text(path, &text)) {
            const bool read = parse_relit_levels(text, &levels);
            get_log("rt_relit: %s %s", read ? "read" : "couldn't read (not JSON of the layout)", path.c_str());
        }
        return levels;
    }();
    return kLevels;
}

const RelitLevel* relit_level_entry(uint32_t scene)
{
    const RelitLevel* found = nullptr;
    for (const RelitLevel& entry : relit_levels()) {
        if (checksums::hash_from_text(entry.name.c_str()) == scene) {
            found = &entry;
        }
    }
    return found;
}

Rgbf colour_light(uint32_t argb)
{
    // (lighting round A2 with round F's linear frame: the game's colours are display-referred - rt_display.h - so a
    // colour's light is its byte over 128 decoded; a table of the 256)
    static const std::array<float, 256> kLinear = [] {
        std::array<float, 256> table{};
        for (std::size_t byte = 0; byte < table.size(); ++byte) {
            core::at(table, byte) = linear_from_display(static_cast<float>(byte) * kRelitPerByte);
        }
        return table;
    }();
    return {core::at(kLinear, (argb >> kRedShift) & kByteMask), core::at(kLinear, (argb >> kGreenShift) & kByteMask),
            core::at(kLinear, argb & kByteMask)};
}

void relit_vertex_from_data(const RelitVertex& stored, bool clock_lit, RelitVertex* out)
{
    out->sun = stored.sun_baked;
    out->sun_baked = stored.sun_baked;
    out->sky = stored.sky;
    out->bounce = clock_lit ? Rgbf{} : stored.bounce;
    out->tint = stored.tint;
    out->lamp = stored.lamp;
}

void relit_normals(const RelitMesh& mesh, float facing, RelitVertices* out)
{
    const std::size_t count = mesh.positions.size();
    out->assign(count, RelitVertex{});
    std::vector<Vec3> sums(count, Vec3{});
    std::vector<Vec3> centres(count, Vec3{}); // (round A3) the triangles' centres less the vertex, x area ...
    std::vector<float> areas(count, 0.0F);    // ... and their areas
    for (const auto& [one, two, three] : mesh.triangles) {
        if (one >= count || two >= count || three >= count || one == two || two == three || one == three) {
            continue;
        }
        const Vec3& pa = core::at(mesh.positions, one);
        const Vec3 face =
            scaled(cross(minus(core::at(mesh.positions, two), pa), minus(core::at(mesh.positions, three), pa)), facing);
        if (!std::isfinite(dot(face, face))) {
            continue;
        }
        const Vec3 centre = scaled(plus(plus(pa, core::at(mesh.positions, two)), core::at(mesh.positions, three)), 1.0F / 3.0F);
        const float area = std::sqrt(dot(face, face));
        for (const uint32_t corner : {one, two, three}) {
            core::at(sums, corner) = plus(core::at(sums, corner), face); // (its length twice the area: area-weighted)
            core::at(*out, corner).used = true;
            core::at(centres, corner) =
                plus(core::at(centres, corner), scaled(minus(centre, core::at(mesh.positions, corner)), area));
            core::at(areas, corner) += area;
        }
    }
    // (added by building relief) a made vertex's sources are traced for it - corners of no triangle any more (the
    // relief's pieces replaced theirs): used, their normal the made vertices' that come from them
    if (mesh.sources.size() == count) {
        for (std::size_t vi = 0; vi < count; ++vi) {
            const RelitMesh::Source& source = core::at(mesh.sources, vi);
            for (uint8_t k = 0; k < source.count; ++k) {
                const uint32_t from = core::at(source.from, k);
                if (from < count && core::at(mesh.sources, from).count == 0 && !core::at(*out, from).used) {
                    core::at(sums, from) = plus(core::at(sums, from), core::at(sums, vi));
                }
            }
        }
        for (std::size_t vi = 0; vi < count; ++vi) {
            const RelitMesh::Source& source = core::at(mesh.sources, vi);
            for (uint8_t k = 0; k < source.count; ++k) {
                if (core::at(source.from, k) < count) {
                    core::at(*out, core::at(source.from, k)).used = true;
                }
            }
        }
    }
    const bool given = mesh.normals.size() == count;
    for (std::size_t vi = 0; vi < count; ++vi) {
        core::at(*out, vi).normal = normalised(given ? core::at(mesh.normals, vi) : core::at(sums, vi));
        // (round A3) into its own surface: its triangles' centres' mean less it, at most kRelitInward
        if (core::at(areas, vi) > 0.0F) {
            const Vec3 mean = scaled(core::at(centres, vi), 1.0F / core::at(areas, vi));
            const float length = std::sqrt(dot(mean, mean));
            if (std::isfinite(length) && length > 0.0F) {
                core::at(*out, vi).inward = scaled(mean, std::min(length, kRelitInward) / length);
            }
        }
    }
}

Vec3 relit_ray_origin(const Vec3& position, const RelitVertex& vertex)
{
    return plus(plus(position, scaled(vertex.normal, kRelitOffset)), vertex.inward);
}

void relit_derive(const RelitMesh& mesh, RelitVertices* light)
{
    const std::size_t count = std::min(mesh.sources.size(), light->size());
    for (std::size_t vi = 0; vi < count; ++vi) {
        const RelitMesh::Source& source = core::at(mesh.sources, vi);
        if (source.count == 0) {
            continue;
        }
        RelitVertex blended = core::at(*light, vi);
        blended.sun = 0.0F;
        blended.sky = 0.0F;
        blended.bounce = {};
        blended.lamp = {};
        blended.sun_baked = 0.0F;
        for (uint8_t k = 0; k < source.count; ++k) {
            const uint32_t from = core::at(source.from, k);
            if (from >= light->size()) {
                continue;
            }
            const RelitVertex& own = core::at(*light, from);
            const float w = core::at(source.weight, k);
            blended.sun += own.sun * w;
            blended.sky += own.sky * w;
            blended.bounce = plus(blended.bounce, scaled(own.bounce, w));
            blended.lamp = plus(blended.lamp, scaled(own.lamp, w));
            blended.sun_baked += own.sun_baked * w;
        }
        core::at(*light, vi) = blended;
    }
}

float relit_facing(std::span<const RelitMesh> meshes)
{
    double up = 0.0;
    for (const RelitMesh& mesh : meshes) {
        const std::size_t count = mesh.positions.size();
        for (const auto& [one, two, three] : mesh.triangles) {
            if (one >= count || two >= count || three >= count) {
                continue;
            }
            const Vec3& pa = core::at(mesh.positions, one);
            const Vec3 face =
                cross(minus(core::at(mesh.positions, two), pa), minus(core::at(mesh.positions, three), pa));
            const float area = std::sqrt(dot(face, face));
            if (area > 0.0F && std::isfinite(area) && std::abs(y_of(face)) >= kUpNormal * area) {
                up += y_of(face) > 0.0F ? area : -area;
            }
        }
    }
    return up < 0.0 ? -1.0F : 1.0F;
}

void trace_relit_light(std::span<const RelitMesh> meshes, std::span<const uint8_t> wanted, const Vec3& toward,
                       const RelitParams& params, RayTracing& tracer, std::vector<RelitVertices>* light,
                       RelitStats* stats)
{
    light->resize(meshes.size());
    const float facing = relit_facing(meshes);
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        if (is_wanted(wanted, mi)) {
            relit_normals(core::at(meshes, mi), facing, &core::at(*light, mi));
        }
    }
    trace_relit_sky(meshes, wanted, params, tracer, light, stats);
    trace_relit_sun(meshes, wanted, toward, params, tracer, light, stats);
}

void trace_relit_sky(std::span<const RelitMesh> meshes, std::span<const uint8_t> wanted, const RelitParams& params,
                     RayTracing& tracer, std::vector<RelitVertices>* light, RelitStats* stats, RelitAsk* ask)
{
    if (light->size() != meshes.size()) {
        return;
    }
    const std::unordered_map<MeshId, std::size_t> ids = index_of_ids(meshes);
    const uint32_t sky_rays = std::max(1U, params.sky_rays);
    trace_in_batches(
        meshes, wanted, tracer, stats,
        [&](std::size_t mi, std::size_t vi) { return core::at(core::at(*light, mi), vi).used ? sky_rays : 0U; },
        [&](const VertexRef& ref, std::vector<ProbeRequest>* requests) {
            const RelitVertex& vertex = core::at(core::at(*light, ref.mesh), ref.vertex);
            const Vec3 origin =
                relit_ray_origin(core::at(core::at(meshes, ref.mesh).positions, ref.vertex), vertex);
            const std::pair<Vec3, Vec3> basis = basis_of(vertex.normal);
            const double turn =
                static_cast<double>(hashed(static_cast<uint32_t>((ref.mesh * kMeshSalt) + ref.vertex))) * kHashScale;
            for (uint32_t idx = 0; idx < sky_rays; ++idx) {
                requests->push_back({.origin = origin,
                                     .direction = hemisphere_direction(vertex.normal, basis,
                                                                       {.index = idx, .count = sky_rays, .turn = turn}),
                                     .max_distance = kRelitRayLength,
                                     .cull_mask = kRelitWorldMask,
                                     .cutouts = true,
                                     .albedo = true});
            }
        },
        [&](const VertexRef& ref, std::span<const ProbeResult> answers) {
            RelitVertex& vertex = core::at(core::at(*light, ref.mesh), ref.vertex);
            if (answers.size() != ref.count) {
                return;
            }
            const Vec3 origin =
                relit_ray_origin(core::at(core::at(meshes, ref.mesh).positions, ref.vertex), vertex);
            const std::pair<Vec3, Vec3> basis = basis_of(vertex.normal);
            const double turn =
                static_cast<double>(hashed(static_cast<uint32_t>((ref.mesh * kMeshSalt) + ref.vertex))) * kHashScale;
            // (round PT-B: each ray's light x what the seen-through surfaces on its way let through - ProbeResult's
            // seen_through, the one light ray's share) (round BAKEALB - one albedo definition: what a hit reflects is
            // its material's albedo there - the texel the ray lands on, ProbeResult::albedo, the renderers' own - x the
            // light it shows (colour_at: tint x light); the tint alone, the texture left out, made the fit's g - and
            // the tints x g, the albedos - the texture's mean too bright, and every renderer's texel x tint as much too
            // dark)
            float open = 0.0F;
            Rgbf bounce{};
            for (uint32_t idx = 0; idx < ref.count; ++idx) {
                const ProbeResult& answer = core::at(answers, idx);
                if (!answer.hit) {
                    open += answer.seen_through;
                    continue;
                }
                const auto found = ids.find(answer.mesh);
                if (found == ids.end()) {
                    continue;
                }
                const Vec3 direction =
                    hemisphere_direction(vertex.normal, basis, {.index = idx, .count = ref.count, .turn = turn});
                const Vec3 point = plus(origin, scaled(direction, answer.distance));
                const Rgbf there = colour_at(core::at(meshes, found->second), answer.primitive, point);
                if (stats != nullptr) {
                    ++stats->albedo_hits;
                    stats->albedo_sum += static_cast<double>(luma(answer.albedo));
                }
                for (std::size_t ch = 0; ch < bounce.size(); ++ch) {
                    core::at(bounce, ch) += core::at(there, ch) * core::at(answer.albedo, ch) * answer.seen_through;
                }
            }
            if (!params.keep_sky) {
                vertex.sky = open / static_cast<float>(ref.count);
            }
            for (float& ch : bounce) {
                ch /= static_cast<float>(ref.count);
            }
            vertex.bounce = bounce;
        },
        ask);
    derive_traced(meshes, wanted, light, ask); // (added by building relief: the made vertices' light)
}

void trace_relit_sun(std::span<const RelitMesh> meshes, std::span<const uint8_t> wanted, const Vec3& toward,
                     const RelitParams& params, RayTracing& tracer, std::vector<RelitVertices>* light,
                     RelitStats* stats, RelitAsk* ask)
{
    if (light->size() != meshes.size()) {
        return;
    }
    const Vec3 sun = normalised(toward);
    const std::pair<Vec3, Vec3> sides = basis_of(sun);
    const uint32_t sun_rays = std::max(1U, params.sun_rays);
    const double radius = static_cast<double>(params.sun_radius_degrees) * kRadiansPerDegree;
    // (the wanted meshes' sun cleared where it is taken - not when the rays are only asked; only the asked spans' when
    // the ask has spans)
    if (ask != nullptr && ask->answered && !ask->spans.empty()) {
        for (const RelitSpan& span : ask->spans) {
            RelitVertices& vertices = core::at(*light, span.mesh);
            for (std::size_t vi = span.first; vi < span.end && vi < vertices.size(); ++vi) {
                core::at(vertices, vi).sun = 0.0F;
            }
        }
    }
    for (std::size_t mi = 0; mi < meshes.size() && (ask == nullptr || (ask->answered && ask->spans.empty())); ++mi) {
        if (!is_wanted(wanted, mi)) {
            continue;
        }
        for (RelitVertex& vertex : core::at(*light, mi)) {
            vertex.sun = 0.0F;
        }
    }
    trace_in_batches(
        meshes, wanted, tracer, stats,
        [&](std::size_t mi, std::size_t vi) {
            const RelitVertex& vertex = core::at(core::at(*light, mi), vi);
            return vertex.used && dot(vertex.normal, sun) > 0.0F ? sun_rays : 0U;
        },
        [&](const VertexRef& ref, std::vector<ProbeRequest>* requests) {
            const RelitVertex& vertex = core::at(core::at(*light, ref.mesh), ref.vertex);
            const Vec3 origin =
                relit_ray_origin(core::at(core::at(meshes, ref.mesh).positions, ref.vertex), vertex);
            const double turn =
                static_cast<double>(hashed(static_cast<uint32_t>((ref.mesh * kMeshSalt) + ref.vertex) ^ kSunSalt)) *
                kHashScale;
            for (uint32_t idx = 0; idx < sun_rays; ++idx) {
                requests->push_back(
                    {.origin = origin,
                     .direction = sun_direction(sun, sides, {.index = idx, .count = sun_rays, .turn = turn}, radius),
                     .max_distance = kRelitRayLength,
                     .cull_mask = kRelitWorldMask,
                     .cutouts = true});
            }
        },
        [&](const VertexRef& ref, std::span<const ProbeResult> answers) {
            if (answers.size() != ref.count) {
                return;
            }
            // (round PT-B: an open ray by the share the seen-through surfaces on its way let through)
            float open = 0.0F;
            for (const ProbeResult& answer : answers) {
                open += answer.hit ? 0.0F : answer.seen_through;
            }
            core::at(core::at(*light, ref.mesh), ref.vertex).sun = open / static_cast<float>(ref.count);
        },
        ask);
    derive_traced(meshes, wanted, light, ask); // (added by building relief: the made vertices' light)
}

namespace {

// (the sun's evidence) Each channel's light fitted alone - the bake's own colours, its sun's and sky's as the art painted
// them: where the bake's light steps (its shadows, its faces turning) tells whether it has a sun and where (the relit
// bake's candidates, RelitModel::sun_needed). False: the model is as far as it goes (not enough to fit, or sunless).
bool fit_channels(std::span<const RelitMesh> meshes, std::span<const RelitVertices> light, bool sunless, RelitModel& model)
{
    const std::size_t count = std::min(meshes.size(), light.size());
    // each mesh edge's difference (pair_direction), per channel; the vertices' terms and colours for the scale
    std::array<std::vector<PairEdge>, 3> differences;
    struct Term {
        std::array<Rgbf, 3> x{}; // per channel: S, K, B
        Rgbf y{};
    };
    std::vector<Term> terms;
    for (std::size_t mi = 0; mi < count; ++mi) {
        const RelitMesh& mesh = core::at(meshes, mi);
        const RelitVertices& vertices = core::at(light, mi);
        const std::size_t vertex_count = std::min(vertices.size(), mesh.colours.size());
        const auto lit = [&](uint32_t vi) {
            return vi < vertex_count && core::at(vertices, vi).used && relit_baked_vertex(mesh, vi) &&
                   luma(colour_light(core::at(mesh.colours, vi))) >= kBlackLight;
        };
        const auto x_of_vertex = [&](uint32_t vi, std::size_t ch) {
            const RelitVertex& vertex = core::at(vertices, vi);
            return std::array<float, 3>{sun_term(vertex, model.toward), vertex.sky, core::at(vertex.bounce, ch)};
        };
        // (a mesh of one colour all over wasn't lit by the bake - painted one colour - and tells nothing of its light:
        // its edges left out; its vertices still count toward the scale)
        const bool painted = one_colour(mesh, vertices);
        model.one_colour_meshes += painted ? 1 : 0;
        const std::span<const std::array<uint32_t, 3>> triangles =
            painted ? std::span<const std::array<uint32_t, 3>>() : baked_triangles(mesh);
        for (const auto& [one, two, three] : triangles) {
            for (const auto& [iv, ja] : {std::pair{one, two}, std::pair{two, three}, std::pair{three, one}}) {
                if (iv == ja || !lit(iv) || !lit(ja)) {
                    continue;
                }
                const Rgbf yi = colour_light(core::at(mesh.colours, iv));
                const Rgbf yj = colour_light(core::at(mesh.colours, ja));
                const float trust = shadow_edge_trust(mesh, vertices, {iv, ja});
                if (!(trust > 0.0F)) {
                    continue;
                }
                for (std::size_t ch = 0; ch < differences.size(); ++ch) {
                    const std::array<float, 3> xi = x_of_vertex(iv, ch);
                    const std::array<float, 3> xj = x_of_vertex(ja, ch);
                    const float over = 1.0F / std::max(core::at(yi, ch) + core::at(yj, ch), kLeastLight);
                    PairEdge edge;
                    edge.trust = trust;
                    for (std::size_t idx = 0; idx < edge.difference.size(); ++idx) {
                        core::at(edge.difference, idx) =
                            ((core::at(yi, ch) * core::at(xj, idx)) - (core::at(yj, ch) * core::at(xi, idx))) * over;
                        core::at(edge.across, idx) =
                            ((core::at(yi, ch) * core::at(xj, idx)) + (core::at(yj, ch) * core::at(xi, idx))) * over;
                    }
                    core::at(differences, ch).push_back(edge);
                }
            }
        }
        for (uint32_t vi = 0; vi < vertex_count; ++vi) {
            if (lit(vi)) {
                terms.push_back({.x = {x_of_vertex(vi, 0), x_of_vertex(vi, 1), x_of_vertex(vi, 2)},
                                 .y = colour_light(core::at(mesh.colours, vi))});
            }
        }
    }
    model.vertices = terms.size();
    if (terms.size() < kMinFitVertices || differences.front().size() < kMinFitVertices) {
        return false;
    }
    // each channel: the direction from the pairs, the scale so that the median tint is 1
    double spread = 0.0;
    double with_sun = 0.0;
    double without_sun = 0.0;
    constexpr std::array<float, 3> kWeights{kLumaRed, kLumaGreen, kLumaBlue};
    for (std::size_t ch = 0; ch < differences.size(); ++ch) {
        const PairFit fit = pair_direction(core::at(differences, ch));
        const std::array<double, 3>& beta = fit.beta;
        spread += core::at(kWeights, ch) * fit.spread;
        with_sun += core::at(kWeights, ch) * fit.objective;
        without_sun += core::at(kWeights, ch) * fit.without_sun;
        std::vector<double> ratios;
        for (const Term& term : terms) {
            const std::array<float, 3>& x = core::at(term.x, ch);
            const double en = (core::at(beta, 0) * core::at(x, 0)) + (core::at(beta, 1) * core::at(x, 1)) +
                              (core::at(beta, 2) * core::at(x, 2));
            if (en > kSingular) {
                ratios.push_back(core::at(term.y, ch) / en);
            }
        }
        if (ratios.empty()) {
            return false;
        }
        const auto middle = ratios.begin() + static_cast<std::ptrdiff_t>(ratios.size() / 2);
        std::ranges::nth_element(ratios, middle);
        const double scale = *middle;
        core::at(model.sun, ch) = static_cast<float>(core::at(beta, 0) * scale);
        core::at(model.sky, ch) = static_cast<float>(core::at(beta, 1) * scale);
        core::at(model.bounce, ch) = static_cast<float>(core::at(beta, 2) * scale);
    }
    model.error = static_cast<float>(spread);
    model.sun_needed = with_sun > 0.0 ? static_cast<float>(without_sun / with_sun) : 0.0F;
    if (sunless) {
        // (lighting round A) a bake with no sun: its light the sky and the bounce (the lamps fitted next) - valid when
        // they light it; its sun the daylight the clock brings
        model.sun = {};
        model.valid = luma(model.sky) + luma(model.bounce) >= kMinSunLight;
        return false;
    }
    // the sun's strength against the rest told by which way the faces turn (facing_calibration), then each channel's
    // scale again (the median tint 1)
    bool seeded = false; // (the offline relit data: every channel's sun seeded - the faces' turning alone tells it)
    // (added by the light energy audit) A channel whose edges gave the sun nothing - their changes explained by the sky or
    // the bounce alone (AU: red 0; sch: red and blue 0; Berlin in a workspace: red 0) - can't be put right by a factor:
    // it starts from the other channels' sun, and the faces' turning in that channel tells its strength. A sun lights
    // every channel; a fit that left one at nothing gave a green sun.
    {
        const float strongest = std::max({core::at(model.sun, 0), core::at(model.sun, 1), core::at(model.sun, 2)});
        float seed = 0.0F;
        int alive = 0;
        for (std::size_t ch = 0; ch < 3; ++ch) {
            if (core::at(model.sun, ch) >= kDeadSunChannel * strongest) {
                seed += core::at(model.sun, ch);
                ++alive;
            }
        }
        // (the offline relit data) no channel's edges gave the sun anything - the bake's sun shows mostly in which way the
        // faces turn, little along the edges (TR, thps3_la, hof: a baked sun found with confidence 0.38 - 0.47, the fit's
        // sun 0): every channel starts from a share of the sky's (grey), and the faces' turning below sets its strength (a bake
        // whose faces don't turn with the sun takes it down to nothing: no model)
        seeded = !(strongest > 0.0F);
        if (seeded) {
            constexpr float kSunSeedOfSky = 0.5F;
            // (a white sun: one channel's sky can be fitted to nothing too - z_lv's green)
            const float grey = (core::at(model.sky, 0) + core::at(model.sky, 1) + core::at(model.sky, 2)) / 3.0F;
            model.sun = {kSunSeedOfSky * grey, kSunSeedOfSky * grey, kSunSeedOfSky * grey};
            model.dead_channels = 3;
        }
        if (strongest > 0.0F && alive > 0 && alive < 3) {
            seed /= static_cast<float>(alive);
            for (std::size_t ch = 0; ch < 3; ++ch) {
                if (core::at(model.sun, ch) < kDeadSunChannel * strongest) {
                    core::at(model.sun, ch) = seed;
                    model.dead_channels += 1;
                }
            }
        }
    }
    Rgbf factors{1.0F, 1.0F, 1.0F};
    for (std::size_t ch = 0; ch < 3; ++ch) {
        core::at(factors, ch) = facing_calibration(meshes.first(count), light.first(count), model, ch);
    }
    model.sun_calibration = luma(factors);
    if (seeded && factors == Rgbf{1.0F, 1.0F, 1.0F}) {
        model.sun = {}; // (too few meshes show both sides to tell the seeded sun's strength: none - no model)
    }
    if (factors != Rgbf{1.0F, 1.0F, 1.0F}) {
        for (std::size_t ch = 0; ch < 3; ++ch) {
            core::at(model.sun, ch) *= core::at(factors, ch);
        }
        for (std::size_t ch = 0; ch < 3; ++ch) {
            std::vector<double> ratios;
            for (const Term& term : terms) {
                const std::array<float, 3>& x = core::at(term.x, ch);
                const double en = (core::at(model.sun, ch) * core::at(x, 0)) + (core::at(model.sky, ch) * core::at(x, 1)) +
                                  (core::at(model.bounce, ch) * core::at(x, 2));
                if (en > kSingular) {
                    ratios.push_back(core::at(term.y, ch) / en);
                }
            }
            if (ratios.empty()) {
                continue;
            }
            const auto middle = ratios.begin() + static_cast<std::ptrdiff_t>(ratios.size() / 2);
            std::ranges::nth_element(ratios, middle);
            const auto again = static_cast<float>(*middle);
            core::at(model.sun, ch) *= again;
            core::at(model.sky, ch) *= again;
            core::at(model.bounce, ch) *= again;
        }
    }
    return true;
}

// (round bounce unit 2) A vertex where only bounced light reaches (relit_bounce_evidence_vertex): its colour, its traced
// bounce B and its sky share K (the sky's leak there: K under kRelitEnclosedSky, not none).
struct BounceSample {
    Rgbf colour{};
    Rgbf bounce{};
    float sky = 0.0F;
    float ceiling = 0.0F; // (clamp_light: its colour's luminance where it would reach the bake's clamp - its own at it)
};

// (round bounce unit 2) The luminance a baked colour would have where its first channel reached the bake's clamp, scaled
// as it is (relit_clamped_colour: at it already - its own luminance; else the clamp at 1, or at the byte's top for a
// channel past 1): what a censored fit compares a model's light with when the model would take it past the clamp.
float clamp_light(uint32_t argb)
{
    const Rgbf colour = colour_light(argb);
    const float y = luma(colour);
    if (relit_clamped_colour(argb)) {
        return y;
    }
    static const float kTopLight = linear_from_display(static_cast<float>(kByteMask) * kRelitPerByte);
    float ratio = std::numeric_limits<float>::max();
    for (const float channel : colour) {
        if (channel > 0.0F) {
            ratio = std::min(ratio, (channel < 1.0F ? 1.0F : kTopLight) / channel);
        }
    }
    return ratio == std::numeric_limits<float>::max() ? std::numeric_limits<float>::max() : y * ratio;
}
struct BounceFloorFit {
    bool valid = false;
    float bounce = 0.0F;     // g
    Rgbf floor{};            // A, per channel
    std::size_t unexplained = 0; // left out: brighter than the fit by kRelitUnexplained of its spread
    std::size_t leak_only = 0;   // left out: the sky's leak as bright as their colour (nothing left of it to tell)
};

// (round bounce unit 2) The weighted median of values some of which are only lower bounds (`bounds` 1: a colour at the
// bake's clamp - its light at least this): the Kaplan-Meier estimate - each bound's weight handed on to the values above
// it - read at one half. NaN when the bounds leave it untold (half or more of the weight above every measured value).
float weighted_censored_median(std::span<const float> values, std::span<const float> weights,
                               std::span<const uint8_t> bounds)
{
    std::vector<uint32_t> order(values.size());
    for (uint32_t k = 0; k < order.size(); ++k) {
        core::at(order, k) = k;
    }
    // (a measured value before a bound at the same value: a bound there is at least it)
    std::ranges::sort(order, [&](uint32_t one, uint32_t two) {
        const float first = core::at(values, one);
        const float second = core::at(values, two);
        return first < second || (first == second && core::at(bounds, one) < core::at(bounds, two));
    });
    double at_risk = 0.0;
    for (const float weight : weights) {
        at_risk += static_cast<double>(weight);
    }
    double survival = 1.0;
    for (const uint32_t k : order) {
        const double weight = core::at(weights, k);
        if (core::at(bounds, k) == 0 && at_risk > 0.0) {
            survival *= 1.0 - (weight / at_risk);
            if (survival <= 0.5) {
                return core::at(values, k);
            }
        }
        at_risk -= weight;
    }
    return std::numeric_limits<float>::quiet_NaN();
}

// (round bounce unit 2) g and the bake's floor A from the evidence (rt_relit.h kRelitLeastBounceEvidence): each
// vertex's colour less the sky's leak (`sky` x K, per channel) is t (g B + A), t its tint - fitted in luminance by the
// least sum of |log y - log(g B + A)| (the conditional median under the tint's multiplicative spread: a robust fit,
// unmoved by the tail of lamp-lit or darkened vertices); then those brighter than the fit by kRelitUnexplained of its
// robust spread are left out and it is fitted again; then each channel's floor with g held. A profile search: for each
// floor on a grid (0 and geometric steps up to the colours' median, then narrowed round the best) the best g by a golden
// section on log g. Not valid with too few vertices left.
BounceFloorFit fit_bounce_floor(std::span<const BounceSample> samples, const Rgbf& sky)
{
    BounceFloorFit out;
    const float sky_luma = luma(sky);
    std::vector<double> ys;
    std::vector<double> bs;
    std::vector<double> cs; // (log of each one's ceiling less the leak: a censored fit's)
    std::vector<uint32_t> from; // (each kept sample's index)
    for (uint32_t k = 0; k < samples.size(); ++k) {
        const BounceSample& one = core::at(samples, k);
        const double y = static_cast<double>(luma(one.colour)) - (static_cast<double>(sky_luma) * one.sky);
        if (!(y > 0.0)) {
            ++out.leak_only;
            continue;
        }
        ys.push_back(y);
        bs.push_back(luma(one.bounce));
        cs.push_back(std::log(std::max(static_cast<double>(one.ceiling) - (static_cast<double>(sky_luma) * one.sky), y)));
        from.push_back(k);
    }
    // the cost at (g, A) over the kept samples - censored (Powell's): the model's light compared as the bake would show it,
    // no brighter than the clamp (c: the log ceiling; a vertex at the clamp is matched by any light past it)
    const auto cost = [](std::span<const double> y, std::span<const double> b, std::span<const double> c, double g,
                         double a) {
        double sum = 0.0;
        for (std::size_t k = 0; k < y.size(); ++k) {
            sum += std::abs(std::log(core::at(y, k)) - std::min(core::at(c, k), std::log((g * core::at(b, k)) + a)));
        }
        return sum;
    };
    constexpr double kLeastBounce = 1e-4;
    constexpr double kMostBounce = 1e3;
    constexpr int kGoldenSteps = 60;
    constexpr double kGolden = 0.6180339887498949;
    // the best of a function of one value on [low, high] (unimodal there): golden section
    const auto golden = [](double low, double high, const auto& value) {
        double inner_low = high - (kGolden * (high - low));
        double inner_high = low + (kGolden * (high - low));
        double at_low = value(inner_low);
        double at_high = value(inner_high);
        for (int step = 0; step < kGoldenSteps; ++step) {
            if (at_low < at_high) {
                high = inner_high;
                inner_high = inner_low;
                at_high = at_low;
                inner_low = high - (kGolden * (high - low));
                at_low = value(inner_low);
            } else {
                low = inner_low;
                inner_low = inner_high;
                at_low = at_high;
                inner_high = low + (kGolden * (high - low));
                at_high = value(inner_high);
            }
        }
        return 0.5 * (low + high);
    };
    struct Best {
        double g = 0.0;
        double a = 0.0;
        double cost = std::numeric_limits<double>::max();
    };
    const auto fit = [&](std::span<const double> y, std::span<const double> b, std::span<const double> c) {
        std::vector<double> sorted(y.begin(), y.end());
        const auto middle = sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2);
        std::ranges::nth_element(sorted, middle);
        const double typical = *middle;
        const auto at_floor = [&](double a) {
            const double log_g = golden(std::log(kLeastBounce), std::log(kMostBounce),
                                        [&](double lg) { return cost(y, b, c, std::exp(lg), a); });
            return Best{.g = std::exp(log_g), .a = a, .cost = cost(y, b, c, std::exp(log_g), a)};
        };
        // the floor's grid: none, then 10^-3 .. 1 of the typical colour
        constexpr int kFloorSteps = 40;
        constexpr double kLeastFloor = 1e-3;
        std::vector<double> floors{0.0};
        for (int k = 0; k < kFloorSteps; ++k) {
            floors.push_back(typical * kLeastFloor *
                             std::pow(1.0 / kLeastFloor, static_cast<double>(k) / static_cast<double>(kFloorSteps - 1)));
        }
        Best best;
        std::size_t best_at = 0;
        for (std::size_t k = 0; k < floors.size(); ++k) {
            const Best here = at_floor(core::at(floors, k));
            if (here.cost < best.cost) {
                best = here;
                best_at = k;
            }
        }
        // narrowed between the grid's neighbours of the best
        const double low = best_at == 0 ? 0.0 : core::at(floors, best_at - 1);
        const double high = best_at + 1 < floors.size() ? core::at(floors, best_at + 1) : core::at(floors, best_at);
        if (high > low) {
            const double a = golden(low, high, [&](double floor) { return at_floor(floor).cost; });
            const Best narrowed = at_floor(a);
            if (narrowed.cost < best.cost) {
                best = narrowed;
            }
        }
        return best;
    };
    if (ys.size() < kRelitLeastBounceEvidence) {
        return out;
    }
    Best best = fit(ys, bs, cs);
    {
        // the unexplained: brighter than the fit by kRelitUnexplained robust sigmas (1.4826 x the median absolute
        // deviation of the log residuals)
        constexpr double kMadSigma = 1.4826;
        std::vector<double> residuals(ys.size());
        for (std::size_t k = 0; k < ys.size(); ++k) {
            core::at(residuals, k) =
                std::log(core::at(ys, k)) - std::min(core::at(cs, k), std::log((best.g * core::at(bs, k)) + best.a));
        }
        std::vector<double> sorted = residuals;
        const auto middle_of = [](std::vector<double>* values) {
            const auto middle = values->begin() + static_cast<std::ptrdiff_t>(values->size() / 2);
            std::ranges::nth_element(*values, middle);
            return *middle;
        };
        const double centre = middle_of(&sorted);
        for (double& value : sorted) {
            value = std::abs(value - centre);
        }
        const double sigma = kMadSigma * middle_of(&sorted);
        std::vector<double> kept_y;
        std::vector<double> kept_b;
        std::vector<double> kept_c;
        std::vector<uint32_t> kept_from;
        for (std::size_t k = 0; k < ys.size(); ++k) {
            if (core::at(residuals, k) - centre > static_cast<double>(kRelitUnexplained) * sigma) {
                ++out.unexplained;
                continue;
            }
            kept_y.push_back(core::at(ys, k));
            kept_b.push_back(core::at(bs, k));
            kept_c.push_back(core::at(cs, k));
            kept_from.push_back(core::at(from, k));
        }
        if (kept_y.size() < kRelitLeastBounceEvidence) {
            return out;
        }
        if (out.unexplained > 0) {
            best = fit(kept_y, kept_b, kept_c);
        }
        from = std::move(kept_from);
    }
    // each channel's floor with g held: the same least sum of |log residual| over A alone
    for (std::size_t ch = 0; ch < 3; ++ch) {
        std::vector<double> y;
        std::vector<double> b;
        std::vector<double> c;
        for (const uint32_t k : from) {
            const BounceSample& one = core::at(samples, k);
            const double value = static_cast<double>(core::at(one.colour, ch)) -
                                 (static_cast<double>(core::at(sky, ch)) * one.sky);
            if (value > 0.0) {
                // (its ceiling in this channel: the colour scaled as the luminance's)
                const double over = static_cast<double>(one.ceiling) / std::max(static_cast<double>(luma(one.colour)), 1e-9);
                y.push_back(value);
                b.push_back(core::at(one.bounce, ch));
                c.push_back(std::log(std::max((static_cast<double>(core::at(one.colour, ch)) * over) -
                                                  (static_cast<double>(core::at(sky, ch)) * one.sky),
                                              value)));
            }
        }
        if (y.size() < kRelitLeastBounceEvidence) {
            core::at(out.floor, ch) = static_cast<float>(best.a);
            continue;
        }
        // (searched up to the channel's median colour: a floor brighter than the typical enclosed colour isn't one)
        std::vector<double> sorted = y;
        const auto middle = sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2);
        std::ranges::nth_element(sorted, middle);
        const double a = golden(0.0, *middle, [&](double floor) { return cost(y, b, c, best.g, floor); });
        core::at(out.floor, ch) = static_cast<float>(cost(y, b, c, best.g, 0.0) <= cost(y, b, c, best.g, a) ? 0.0 : a);
    }
    out.bounce = static_cast<float>(best.g);
    out.valid = std::isfinite(out.bounce) && out.bounce > 0.0F;
    return out;
}

// (the light's split) The sun's, the sky's and the bounce's strengths, one each over every channel, their colours their
// sources' (`colours`). False: the model is as far as it goes (not enough to fit, or sunless).
bool fit_coloured(std::span<const RelitMesh> meshes, std::span<const RelitVertices> light, bool sunless,
                  const RelitLightColours& colours, RelitModel& model)
{
    const std::size_t count = std::min(meshes.size(), light.size());
    // (round relit-misses) The light's colours are the light sources' (`colours`: the sun's and the sky's at the bake's
    // own time - physical), each at luma 1; the fit tells their strengths and the bounce's (whose colour is its hits').
    const auto chroma = [](const Rgbf& colour) {
        const float y = luma(colour);
        return y > 0.0F ? scaled(colour, 1.0F / y) : Rgbf{1.0F, 1.0F, 1.0F};
    };
    const Rgbf sun_colour = chroma(colours.sun);
    const Rgbf sky_colour = chroma(colours.sky);
    // each mesh edge's difference (pair_direction) in every channel - one set of strengths for all three; the vertices'
    // terms and colours for the scale
    std::vector<PairEdge> differences;
    struct Term {
        std::array<std::array<float, 3>, 3> x{}; // per channel: S, K, B (S and K in their light's colour)
        Rgbf y{};
        bool daylit = false; // (round bounce unit) the sky or the sun reaches it (anchor_bounce's median tint 1 over these)
        bool lamp_lit = false; // ... and a listed lamp
        bool painted = false;  // (round bounce unit 2) on a mesh of one colour (not lit by the bake)
        float ceiling = 0.0F;  // ... the luminance at which its colour would reach the bake's clamp (relit_clamp_light)
        bool clamped = false;  // ... it has (its light a bound)
    };
    std::vector<Term> terms;
    std::vector<BounceSample> evidence; // (round bounce unit) the bounce's evidence: the enclosed vertices
    for (std::size_t mi = 0; mi < count; ++mi) {
        const RelitMesh& mesh = core::at(meshes, mi);
        const RelitVertices& vertices = core::at(light, mi);
        const std::size_t vertex_count = std::min(vertices.size(), mesh.colours.size());
        const auto lit = [&](uint32_t vi) {
            return vi < vertex_count && core::at(vertices, vi).used && relit_baked_vertex(mesh, vi) &&
                   luma(colour_light(core::at(mesh.colours, vi))) >= kBlackLight;
        };
        const auto x_of_vertex = [&](uint32_t vi, std::size_t ch) {
            const RelitVertex& vertex = core::at(vertices, vi);
            return std::array<float, 3>{sun_term(vertex, model.toward) * core::at(sun_colour, ch),
                                        vertex.sky * core::at(sky_colour, ch), core::at(vertex.bounce, ch)};
        };
        // (a mesh of one colour all over wasn't lit by the bake - painted one colour - and tells nothing of its light:
        // its edges left out; its vertices still count toward the scale)
        const bool painted = one_colour(mesh, vertices);
        model.one_colour_meshes += painted ? 1 : 0;
        const std::span<const std::array<uint32_t, 3>> triangles =
            painted ? std::span<const std::array<uint32_t, 3>>() : baked_triangles(mesh);
        for (const auto& [one, two, three] : triangles) {
            for (const auto& [iv, ja] : {std::pair{one, two}, std::pair{two, three}, std::pair{three, one}}) {
                if (iv == ja || !lit(iv) || !lit(ja)) {
                    continue;
                }
                const Rgbf yi = colour_light(core::at(mesh.colours, iv));
                const Rgbf yj = colour_light(core::at(mesh.colours, ja));
                const float trust = shadow_edge_trust(mesh, vertices, {iv, ja});
                if (!(trust > 0.0F)) {
                    continue;
                }
                for (std::size_t ch = 0; ch < 3; ++ch) {
                    const std::array<float, 3> xi = x_of_vertex(iv, ch);
                    const std::array<float, 3> xj = x_of_vertex(ja, ch);
                    const float over = 1.0F / std::max(core::at(yi, ch) + core::at(yj, ch), kLeastLight);
                    PairEdge edge;
                    edge.trust = trust;
                    for (std::size_t idx = 0; idx < edge.difference.size(); ++idx) {
                        core::at(edge.difference, idx) =
                            ((core::at(yi, ch) * core::at(xj, idx)) - (core::at(yj, ch) * core::at(xi, idx))) * over;
                        core::at(edge.across, idx) =
                            ((core::at(yi, ch) * core::at(xj, idx)) + (core::at(yj, ch) * core::at(xi, idx))) * over;
                    }
                    differences.push_back(edge);
                }
            }
        }
        for (uint32_t vi = 0; vi < vertex_count; ++vi) {
            if (lit(vi)) {
                const RelitVertex& vertex = core::at(vertices, vi);
                const Rgbf y = colour_light(core::at(mesh.colours, vi));
                terms.push_back({.x = {x_of_vertex(vi, 0), x_of_vertex(vi, 1), x_of_vertex(vi, 2)},
                                 .y = y,
                                 .daylit = vertex.sky >= kRelitEnclosedSky || vertex.sun > 0.0F,
                                 .lamp_lit = luma(vertex.lamp) > 0.0F,
                                 .painted = painted,
                                 .ceiling = clamp_light(core::at(mesh.colours, vi)),
                                 .clamped = relit_clamped_colour(core::at(mesh.colours, vi))});
                model.clamped += relit_clamped_colour(core::at(mesh.colours, vi)) ? 1 : 0;
                if (!painted && relit_bounce_evidence_vertex(vertex, core::at(mesh.colours, vi))) {
                    evidence.push_back({.colour = y,
                                        .bounce = vertex.bounce,
                                        .sky = vertex.sky,
                                        .ceiling = clamp_light(core::at(mesh.colours, vi))});
                }
            }
        }
    }
    model.vertices = terms.size();
    if (terms.size() < kMinFitVertices || differences.size() < 3 * kMinFitVertices) {
        return false;
    }
    // (round bounce unit) The bounce held at the bake's own measure of it, the daylight scaled to match (rt_relit.h
    // kRelitLeastBounceEvidence) - after the edges' strengths (round bounce unit 2: the sun's and the sky's measured too,
    // where each is seen; the edges' kept where one isn't)
    const auto anchor_bounce = [&terms, &evidence, &model]() {
        model.bounce_evidence = evidence.size();
        model.bounce_edges = luma(model.bounce);
        model.sun_edges = luma(model.sun);
        model.sky_edges = luma(model.sky);
        if (evidence.size() < kRelitLeastBounceEvidence) {
            return;
        }
        {
            // (reported) the raw measure - colour over B, the floor and the sky's leak in it - and with the edges' leak out
            std::vector<float> ratios;
            std::vector<float> leakless;
            const float sky_now = luma(model.sky);
            for (const BounceSample& one : evidence) {
                const float b = luma(one.bounce);
                ratios.push_back(luma(one.colour) / b);
                leakless.push_back((luma(one.colour) - (sky_now * one.sky)) / b);
            }
            const auto median_of = [](std::vector<float>* values) {
                const auto middle = values->begin() + static_cast<std::ptrdiff_t>(values->size() / 2);
                std::ranges::nth_element(*values, middle);
                return *middle;
            };
            model.bounce_ratio_median = median_of(&ratios);
            model.bounce_leakless_median = median_of(&leakless);
        }
        // each vertex's colour and its terms in luminance: the sun's S (in the sun's colour), the sky's K (in its), B
        constexpr std::array<float, 3> kWeights{kLumaRed, kLumaGreen, kLumaBlue};
        struct Lit {
            float y = 0.0F;
            float sun = 0.0F;
            float sky = 0.0F;
            float bounce = 0.0F;
            uint8_t set = 0;      // 1: daylit, 2: daylit with no listed lamp
            bool measure = false; // (a term's measure: no listed lamp, a mesh the bake lit)
            bool clamped = false;
        };
        std::vector<Lit> lit;
        for (const Term& term : terms) {
            Lit one{.y = luma(term.y), .measure = !term.lamp_lit && !term.painted, .clamped = term.clamped};
            for (std::size_t ch = 0; ch < 3; ++ch) {
                const std::array<float, 3>& x = core::at(term.x, ch);
                one.sun += core::at(kWeights, ch) * std::get<0>(x);
                one.sky += core::at(kWeights, ch) * std::get<1>(x);
                one.bounce += core::at(kWeights, ch) * std::get<2>(x);
            }
            one.set = static_cast<uint8_t>((term.daylit ? 1U : 0U) | (term.daylit && !term.lamp_lit ? 2U : 0U));
            if (one.sun > 0.0F || one.sky > 0.0F || one.bounce > 0.0F) {
                lit.push_back(one);
            }
        }
        // (round bounce unit 2) Every term measured where it is seen, the others taken out: g and the floor where only
        // bounced light reaches (fit_bounce_floor); the sky b in the shade (S 0): (colour - g B - A) / K, weighted K^2 (its
        // error goes as 1 / K); the sun a where it shines: (colour - b K - g B - A) / S, weighted S^2 - each the median
        // (the tints' median 1), colours at the bake's clamp as the bounds they are (weighted_censored_median). Again
        // with the new leak until they hold. The edges' sun : sky split only where a term isn't seen (too few vertices).
        // Proving Ground's edges gave a / b 0.24 (sun 0.37, sky 9.6 x the physical): its sunlit floors 64% at the clamp
        // gave its sun's steps and faces as bounds; measured, its a / b is 1.8 - THUG2's levels' 1.6 - 4.
        constexpr int kMeasureRounds = 8;
        constexpr double kSettled = 1e-4;
        constexpr float kTiny = 1e-6F;
        const float sky_seed = luma(model.sky);
        float sun_strength = luma(model.sun);
        float sky_strength = luma(model.sky);
        BounceFloorFit fit;
        bool settled = false;
        std::vector<float> values;
        std::vector<float> weights;
        std::vector<uint8_t> bounds;
        for (int round = 0; round < kMeasureRounds && !settled; ++round) {
            fit = fit_bounce_floor(evidence, scaled(model.sky, sky_strength / std::max(sky_seed, kTiny)));
            if (!fit.valid) {
                return;
            }
            const float floor_luma = luma(fit.floor);
            const auto measure = [&](bool of_sun, float sky_now) {
                values.clear();
                weights.clear();
                bounds.clear();
                for (const Lit& one : lit) {
                    const bool sunlit = sun_strength > 0.0F && one.sun > 0.0F; // (a sunless bake: no vertex in its sun)
                    if (!one.measure || (of_sun ? !sunlit : (sunlit || !(one.sky > 0.0F)))) {
                        continue;
                    }
                    const float term = of_sun ? one.sun : one.sky;
                    const float rest = (fit.bounce * one.bounce) + floor_luma + (of_sun ? sky_now * one.sky : 0.0F);
                    values.push_back((one.y - rest) / term);
                    weights.push_back(term * term);
                    bounds.push_back(one.clamped ? 1 : 0);
                }
                return values.size() >= kRelitLeastBounceEvidence ? weighted_censored_median(values, weights, bounds)
                                                                   : std::numeric_limits<float>::quiet_NaN();
            };
            const float sky_found = measure(false, 0.0F);
            const float sky_next = std::isfinite(sky_found) && sky_found > 0.0F ? sky_found : sky_strength;
            model.sky_seen = values.size();
            float sun_next = 0.0F;
            if (sun_strength > 0.0F) {
                const float sun_found = measure(true, sky_next);
                sun_next = std::isfinite(sun_found) && sun_found > 0.0F ? sun_found : sun_strength;
                model.sun_seen = values.size();
            }
            settled = std::abs(sky_next - sky_strength) <= kSettled * sky_next &&
                      std::abs(sun_next - sun_strength) <= kSettled * std::max(sun_next, kTiny) && round > 0;
            sky_strength = sky_next;
            sun_strength = sun_next;
        }
        const float floor_luma = luma(fit.floor);
        // the median tint over a set with the daylight x s, the bounce and the floor as measured: falls as s grows; the s
        // that makes it 1 (0: none - too few, or the bounce and the floor alone as bright as the bake)
        const auto scale_over = [&lit, &fit, floor_luma, sun_strength, sky_strength](uint8_t mask) {
            std::vector<const Lit*> chosen;
            for (const Lit& one : lit) {
                if (mask == 0 || (one.set & mask) != 0) {
                    chosen.push_back(&one);
                }
            }
            if (chosen.size() < kMinFitVertices) {
                return 0.0;
            }
            std::vector<float> tints(chosen.size());
            const auto median_tint = [&](double s) {
                for (std::size_t k = 0; k < chosen.size(); ++k) {
                    const Lit& one = *core::at(chosen, k);
                    const double daylight = (static_cast<double>(sun_strength) * one.sun) +
                                            (static_cast<double>(sky_strength) * one.sky);
                    const double light = (s * daylight) + (static_cast<double>(fit.bounce) * one.bounce) +
                                         static_cast<double>(floor_luma);
                    core::at(tints, k) = light > 0.0 ? static_cast<float>(static_cast<double>(one.y) / light)
                                                     : std::numeric_limits<float>::max();
                }
                const auto at = tints.begin() + static_cast<std::ptrdiff_t>(tints.size() / 2);
                std::ranges::nth_element(tints, at);
                return static_cast<double>(*at);
            };
            if (!(median_tint(0.0) > 1.0)) {
                return 0.0;
            }
            // bracketed by doubling or halving from 1, then halved geometrically (the scale is a ratio)
            constexpr double kMostScale = 1e6;
            constexpr int kHalvings = 48;
            double low = 1.0;
            double high = 1.0;
            if (median_tint(1.0) > 1.0) {
                while (median_tint(high) > 1.0 && high < kMostScale) {
                    low = high;
                    high *= 2.0;
                }
            } else {
                while (median_tint(low) <= 1.0 && low > 1.0 / kMostScale) {
                    high = low;
                    low *= 0.5;
                }
            }
            for (int k = 0; k < kHalvings; ++k) {
                const double mid = std::sqrt(low * high);
                (median_tint(mid) > 1.0 ? low : high) = mid;
            }
            return std::sqrt(low * high);
        };
        const double found = scale_over(1);
        if (!(found > 0.0)) {
            return;
        }
        model.bounce_measured = fit.bounce;
        model.bounce_unexplained = fit.unexplained;
        model.bounce_leak_only = fit.leak_only;
        model.daylight_scale_all = static_cast<float>(scale_over(0));
        model.daylight_scale_lamp_free = static_cast<float>(scale_over(2));
        const auto factor = static_cast<float>(found);
        const auto chroma_of = [](const Rgbf& colour) {
            const float y = luma(colour);
            return y > 0.0F ? scaled(colour, 1.0F / y) : Rgbf{1.0F, 1.0F, 1.0F};
        };
        model.sun = sun_strength > 0.0F ? scaled(chroma_of(model.sun), sun_strength * factor) : Rgbf{};
        model.sky = scaled(chroma_of(model.sky), sky_strength * factor);
        model.bounce = {fit.bounce, fit.bounce, fit.bounce};
        model.floor = fit.floor;
        model.daylight_scale = factor;
        model.bounce_anchored = true;
    };
    // The strengths from the pairs (every channel's edges: one sun, one sky and one bounce light the level - their
    // colours their sources'), then the scale: the median tint's luminance 1. (round relit-misses) Before, each channel
    // was fitted alone and scaled to a median tint of 1 on its own: the sky's and the bounce's terms - both large where a
    // surface is open - were split differently in each, and the level's colour went into its light: Barcelona's sky came
    // out green (0.29 0.68 0.39 in the unit) over shade the bake paints blue.
    const PairFit fit = pair_direction(differences);
    const std::array<double, 3>& beta = fit.beta;
    const auto light_of = [&beta](const Term& term, std::size_t ch) {
        const std::array<float, 3>& x = core::at(term.x, ch);
        return (core::at(beta, 0) * core::at(x, 0)) + (core::at(beta, 1) * core::at(x, 1)) +
               (core::at(beta, 2) * core::at(x, 2));
    };
    std::vector<double> ratios;
    ratios.reserve(terms.size());
    for (const Term& term : terms) {
        const double en = (kLumaRed * light_of(term, 0)) + (kLumaGreen * light_of(term, 1)) + (kLumaBlue * light_of(term, 2));
        if (en > kSingular) {
            ratios.push_back(luma(term.y) / en);
        }
    }
    if (ratios.empty()) {
        return false;
    }
    const auto median_ratio = [](std::vector<double>* values) {
        const auto middle = values->begin() + static_cast<std::ptrdiff_t>(values->size() / 2);
        std::ranges::nth_element(*values, middle);
        return *middle;
    };
    const double scale = median_ratio(&ratios);
    model.sun = scaled(sun_colour, static_cast<float>(core::at(beta, 0) * scale));
    model.sky = scaled(sky_colour, static_cast<float>(core::at(beta, 1) * scale));
    const auto bounce = static_cast<float>(core::at(beta, 2) * scale);
    model.bounce = {bounce, bounce, bounce};
    model.error = static_cast<float>(fit.spread);
    model.sun_needed = fit.objective > 0.0 ? static_cast<float>(fit.without_sun / fit.objective) : 0.0F;
    if (sunless) {
        // (lighting round A) a bake with no sun: its light the sky and the bounce (the lamps fitted next) - valid when
        // they light it; its sun the daylight the clock brings
        model.sun = {};
        anchor_bounce();
        model.valid = luma(model.sky) + luma(model.bounce) >= kMinSunLight;
        return false;
    }
    // the sun's strength against the rest told by which way the faces turn (facing_calibration), then the scale again
    // (the offline relit data) the edges gave the sun nothing - the bake's sun shows mostly in which way the faces turn,
    // little along the edges (TR, thps3_la, hof: a baked sun found with confidence 0.38 - 0.47, the fit's sun 0): it
    // starts from a share of the sky's light, and the faces' turning below sets its strength (a bake whose faces don't
    // turn with the sun takes it down to nothing: no model)
    const bool seeded = !(luma(model.sun) > 0.0F);
    if (seeded) {
        constexpr float kSunSeedOfSky = 0.5F;
        model.sun = scaled(sun_colour, kSunSeedOfSky * luma(model.sky));
        model.dead_channels = 3;
    }
    const float factor = facing_calibration(meshes.first(count), light.first(count), model, kLumaChannel);
    model.sun_calibration = factor;
    if (seeded && factor == 1.0F) {
        model.sun = {}; // (too few meshes show both sides to tell the seeded sun's strength: none - no model)
    }
    if (factor != 1.0F) {
        model.sun = scaled(model.sun, factor);
        ratios.clear();
        for (const Term& term : terms) {
            double en = 0.0;
            for (std::size_t ch = 0; ch < 3; ++ch) {
                const std::array<float, 3>& x = core::at(term.x, ch);
                // (the sun's term in its colour already: the model's sun over its colour is its strength)
                const double channel = (static_cast<double>(luma(model.sun)) * core::at(x, 0)) +
                                       (static_cast<double>(luma(model.sky)) * core::at(x, 1)) +
                                       (static_cast<double>(bounce) * core::at(x, 2));
                en += (ch == 0 ? kLumaRed : (ch == 1 ? kLumaGreen : kLumaBlue)) * channel;
            }
            if (en > kSingular) {
                ratios.push_back(luma(term.y) / en);
            }
        }
        if (!ratios.empty()) {
            const auto again = static_cast<float>(median_ratio(&ratios));
            model.sun = scaled(model.sun, again);
            model.sky = scaled(model.sky, again);
            model.bounce = scaled(model.bounce, again);
        }
    }
    anchor_bounce();
    return true;
}

} // namespace

bool relit_clamped_colour(uint32_t argb)
{
    constexpr uint32_t kClampLow = 127; // (1, rounded down)
    constexpr uint32_t kClampOne = 128;
    constexpr uint32_t kClampTop = 255;
    for (const int shift : {kRedShift, kGreenShift, 0}) {
        const uint32_t byte = (argb >> shift) & kByteMask;
        if (byte == kClampLow || byte == kClampOne || byte == kClampTop) {
            return true;
        }
    }
    return false;
}

bool relit_bounce_evidence_vertex(const RelitVertex& vertex, uint32_t argb)
{
    return vertex.used && vertex.sky < kRelitEnclosedSky && !(vertex.sun > 0.0F) && !(luma(vertex.lamp) > 0.0F) &&
           luma(vertex.bounce) > 0.0F && luma(colour_light(argb)) >= kBlackLight;
}

RelitBounceEvidence relit_bounce_evidence(std::span<const RelitMesh> meshes, std::span<const RelitVertices> light)
{
    std::vector<float> ratios;
    const std::size_t count = std::min(meshes.size(), light.size());
    for (std::size_t mi = 0; mi < count; ++mi) {
        const RelitMesh& mesh = core::at(meshes, mi);
        const RelitVertices& vertices = core::at(light, mi);
        if (one_colour(mesh, vertices)) {
            continue;
        }
        const std::size_t vertex_count = std::min(vertices.size(), mesh.colours.size());
        for (uint32_t vi = 0; vi < vertex_count; ++vi) {
            const RelitVertex& vertex = core::at(vertices, vi);
            const float y = luma(colour_light(core::at(mesh.colours, vi)));
            if (relit_baked_vertex(mesh, vi) && relit_bounce_evidence_vertex(vertex, core::at(mesh.colours, vi))) {
                ratios.push_back(y / luma(vertex.bounce));
            }
        }
    }
    RelitBounceEvidence out;
    out.vertices = ratios.size();
    if (ratios.empty()) {
        return out;
    }
    const auto quantile = [&ratios](std::size_t numerator) {
        const auto at = ratios.begin() + static_cast<std::ptrdiff_t>((ratios.size() - 1) * numerator / 4);
        std::ranges::nth_element(ratios, at);
        return *at;
    };
    out.low = quantile(1);
    out.median = quantile(2);
    out.high = quantile(3);
    return out;
}

RelitModel fit_relit_model(std::span<const RelitMesh> meshes, std::span<const RelitVertices> light, const Vec3& toward,
                           bool sunless, const RelitLightColours* colours)
{
    RelitModel model;
    model.toward = normalised(toward);
    model.sunless = sunless;
    const std::size_t count = std::min(meshes.size(), light.size());
    const bool fitted = colours != nullptr ? fit_coloured(meshes, light, sunless, *colours, model)
                                           : fit_channels(meshes, light, sunless, model);
    if (!fitted) {
        return model;
    }
    // (sun_needed is only reported: a bake with no sun is told by rt_sun.h's fit, before this one runs)
    model.valid = luma(model.sun) >= kMinSunLight;
    // (reported: the traced sun's edges - a vertex in the rays' sun beside one in their shade, facing the same way -
    // their colours' ratio in the bake and their light's in the model, the medians: the sun's strength told from the
    // shadows alone)
    std::vector<float> baked_ratios;
    std::vector<float> model_ratios;
    for (std::size_t mi = 0; mi < count; ++mi) {
        const RelitMesh& mesh = core::at(meshes, mi);
        const RelitVertices& vertices = core::at(light, mi);
        if (one_colour(mesh, vertices)) {
            continue;
        }
        const std::size_t vertex_count = std::min(vertices.size(), mesh.colours.size());
        for (const auto& [one, two, three] : baked_triangles(mesh)) {
            for (const auto& [iv, ja] : {std::pair{one, two}, std::pair{two, three}, std::pair{three, one}}) {
                if (iv >= vertex_count || ja >= vertex_count || iv == ja) {
                    continue;
                }
                const RelitVertex& first = core::at(vertices, iv);
                const RelitVertex& second = core::at(vertices, ja);
                const float yi = luma(colour_light(core::at(mesh.colours, iv)));
                const float yj = luma(colour_light(core::at(mesh.colours, ja)));
                if (!first.used || !second.used || yi < kBlackLight || yj < kBlackLight ||
                    dot(first.normal, second.normal) < kShadowEdgeFacing) {
                    continue;
                }
                const float si = sun_term(first, model.toward);
                const float sj = sun_term(second, model.toward);
                if (std::abs(si - sj) < kShadowEdgeStep) {
                    continue;
                }
                if (shadow_edge_trust(mesh, vertices, {iv, ja}) >= 1.0F) {
                    ++model.shadow_edges_kept;
                }
                const bool first_lit = si > sj;
                const float lit_light = luma(model_light(model, model.sun, first_lit ? first : second, model.toward));
                const float shade_light = luma(model_light(model, model.sun, first_lit ? second : first, model.toward));
                baked_ratios.push_back(first_lit ? yi / yj : yj / yi);
                model_ratios.push_back(lit_light / std::max(shade_light, kLeastLight));
            }
        }
    }
    const auto median_of = [](std::vector<float>* values) {
        if (values->empty()) {
            return 0.0F;
        }
        const auto middle = values->begin() + static_cast<std::ptrdiff_t>(values->size() / 2);
        std::ranges::nth_element(*values, middle);
        return *middle;
    };
    // (reported) the faces toward the sun in the rays' sun against those turned from it: their colours' medians' ratio
    // in the bake, and their light's in the model - the sun's strength told by which way surfaces face, not by shadows
    {
        std::vector<float> toward_baked;
        std::vector<float> toward_model;
        std::vector<float> away_baked;
        std::vector<float> away_model;
        for (std::size_t mi = 0; mi < count; ++mi) {
            const RelitMesh& mesh = core::at(meshes, mi);
            const RelitVertices& vertices = core::at(light, mi);
            if (one_colour(mesh, vertices)) {
                continue;
            }
            const std::size_t vertex_count = std::min(vertices.size(), mesh.colours.size());
            for (std::size_t vi = 0; vi < vertex_count; ++vi) {
                const RelitVertex& vertex = core::at(vertices, vi);
                const float y = luma(colour_light(core::at(mesh.colours, vi)));
                if (!vertex.used || y < kBlackLight) {
                    continue;
                }
                const float nl = dot(vertex.normal, model.toward);
                const float lit = luma(model_light(model, model.sun, vertex, model.toward));
                if (nl > kFacingSun && vertex.sun > kSunlitShare) {
                    toward_baked.push_back(y);
                    toward_model.push_back(lit);
                } else if (nl < 0.0F) {
                    away_baked.push_back(y);
                    away_model.push_back(lit);
                }
            }
        }
        const auto median_of = [](std::vector<float>* values) {
            if (values->empty()) {
                return 0.0F;
            }
            const auto middle = values->begin() + static_cast<std::ptrdiff_t>(values->size() / 2);
            std::ranges::nth_element(*values, middle);
            return *middle;
        };
        const float away_bake = median_of(&away_baked);
        const float away_lit = median_of(&away_model);
        model.facing_baked = away_bake > 0.0F ? median_of(&toward_baked) / away_bake : 0.0F;
        model.facing_model = away_lit > 0.0F ? median_of(&toward_model) / away_lit : 0.0F;
    }
    model.shadow_edges = baked_ratios.size();
    model.shadow_baked = median_of(&baked_ratios);
    model.shadow_model = median_of(&model_ratios);
    return model;
}

float relit_edge_error(std::span<const RelitMesh> meshes, std::span<const RelitVertices> light, const RelitModel& model)
{
    constexpr std::array<float, 3> kWeights{kLumaRed, kLumaGreen, kLumaBlue};
    std::vector<float> errors;
    const std::size_t count = std::min(meshes.size(), light.size());
    for (std::size_t mi = 0; mi < count; ++mi) {
        const RelitMesh& mesh = core::at(meshes, mi);
        const RelitVertices& vertices = core::at(light, mi);
        if (one_colour(mesh, vertices)) {
            continue;
        }
        const std::size_t vertex_count = std::min(vertices.size(), mesh.colours.size());
        const auto lit = [&](uint32_t vi) {
            return vi < vertex_count && core::at(vertices, vi).used && relit_baked_vertex(mesh, vi) &&
                   luma(colour_light(core::at(mesh.colours, vi))) >= kBlackLight;
        };
        for (const auto& [one, two, three] : baked_triangles(mesh)) {
            for (const auto& [iv, ja] : {std::pair{one, two}, std::pair{two, three}, std::pair{three, one}}) {
                if (iv >= ja || !lit(iv) || !lit(ja)) { // (each edge once: from its lower vertex)
                    continue;
                }
                const Rgbf yi = colour_light(core::at(mesh.colours, iv));
                const Rgbf yj = colour_light(core::at(mesh.colours, ja));
                const Rgbf ei = model_light(model, model.sun, core::at(vertices, iv), model.toward);
                const Rgbf ej = model_light(model, model.sun, core::at(vertices, ja), model.toward);
                float error = 0.0F;
                for (std::size_t ch = 0; ch < 3; ++ch) {
                    const float cross_one = core::at(yi, ch) * core::at(ej, ch);
                    const float cross_two = core::at(yj, ch) * core::at(ei, ch);
                    const float sum = cross_one + cross_two;
                    error += core::at(kWeights, ch) * (sum > kLeastLight ? std::abs(cross_one - cross_two) / sum : 1.0F);
                }
                errors.push_back(error);
            }
        }
    }
    if (errors.empty()) {
        return 1.0F;
    }
    // (the mean, not the median: the sun's evidence - its shadows' borders, the faces turned to it or from it - is in a
    // minority of the edges; a median over them all is the flat surfaces', the same for every model)
    double sum = 0.0;
    for (const float error : errors) {
        sum += static_cast<double>(error);
    }
    return static_cast<float>(sum / static_cast<double>(errors.size()));
}

float relit_sun_share(const RelitModel& model)
{
    if (model.sunless || !model.valid) {
        return 0.0F;
    }
    // (an open level surface: the sun's light there - a x its sine - over the whole, the sky's b with it)
    const float sine = std::max(0.0F, y_of(model.toward));
    const float direct = luma(model.sun) * sine;
    const float whole = direct + luma(model.sky);
    return whole > 0.0F ? direct / whole : 0.0F;
}

void decompose_relit(std::span<const RelitMesh> meshes, std::span<const uint8_t> wanted, const RelitParams& params,
                     RelitModel* model, std::vector<RelitVertices>* light)
{
    if (!model->valid) {
        return;
    }
    model->brighter = 0;
    model->darker = 0;
    model->across = 0;
    const std::size_t count = std::min(meshes.size(), light->size());
    const LightScale scale =
        light_scale(meshes.first(count), std::span<const RelitVertices>(*light).first(count), *model);
    // each vertex's bake over its tint x the model's light (1: they agree) - the evidence relit_light_across reads
    std::vector<std::vector<float>> differs(count);
    for (std::size_t mi = 0; mi < count; ++mi) {
        const RelitMesh& mesh = core::at(meshes, mi);
        RelitVertices& vertices = core::at(*light, mi);
        const std::size_t vertex_count = std::min(vertices.size(), mesh.colours.size());
        core::at(differs, mi).assign(vertex_count, 1.0F);
        if (!is_wanted(wanted, mi)) {
            continue;
        }
        std::vector<Rgbf> lights(vertex_count);
        for (std::size_t vi = 0; vi < vertex_count; ++vi) {
            RelitVertex& vertex = core::at(vertices, vi);
            vertex.sun_baked = vertex.sun; // (traced toward the bake's sun for the analysis)
            core::at(lights, vi) = baked_light(*model, vertex);
        }
        // The neighbourhoods' tints, then again without the vertices whose bake differs from what theirs predicts -
        // brighter (lamps the list doesn't hold, the bake's sun where the rays saw a caster) or darker (the bake's
        // shadows where the rays saw the sun, its darkened corners): their colour holds light the model doesn't, which
        // mustn't spread. kLampRounds times: a wide pool of light or shade moves its neighbourhood's tint, so its edges
        // show first.
        std::vector<uint8_t> differing(vertex_count, 0);
        TintField field = local_tints(mesh, vertices, *model, scale, differing);
        for (int round = 0; round < kLampRounds; ++round) {
            bool more = false;
            for (std::size_t vi = 0; vi < vertex_count; ++vi) {
                const float predicted = luma(times(exp_of(core::at(field.nearby, vi)), core::at(lights, vi)));
                const float y = luma(colour_light(core::at(mesh.colours, vi)));
                if (core::at(differing, vi) == 0 && core::at(field.spread, vi) != 0 &&
                    (y > kRelitLampLow * predicted || y * kRelitLampLow < predicted)) {
                    core::at(differing, vi) = 1;
                    more = true;
                }
            }
            if (!more) {
                break;
            }
            field = local_tints(mesh, vertices, *model, scale, differing);
        }
        for (std::size_t vi = 0; vi < vertex_count; ++vi) {
            RelitVertex& vertex = core::at(vertices, vi);
            if (!vertex.used) {
                continue;
            }
            const Rgbf& en = core::at(lights, vi);
            const Rgbf y = colour_light(core::at(mesh.colours, vi));
            const Rgbf& nearby = core::at(field.nearby, vi);
            const Rgbf near_light = times(exp_of(nearby), en);
            // how far the bake differs from the surroundings' prediction, either way (1: not at all): from kRelitLampLow
            // on a share of the vertex's own tint gives way to its surroundings', all of it from kRelitLampHigh
            const float ratio = luma(y) / std::max(luma(near_light), kLeastLight);
            const float apart = std::max(ratio, 1.0F / std::max(ratio, kLeastRatio));
            const bool spread = core::at(field.spread, vi) != 0;
            const float differ = spread ? smoothstep(kRelitLampLow, kRelitLampHigh, apart) : 0.0F;
            if (differ > 0.0F) {
                ++(ratio > 1.0F ? model->brighter : model->darker);
            }
            const float keep = spread ? params.detail * core::at(field.confidence, vi) * (1.0F - differ) : 1.0F;
            for (std::size_t ch = 0; ch < 3; ++ch) {
                const float own =
                    std::log(std::max(core::at(y, ch) / std::max(core::at(en, ch), core::at(scale.floor, ch)), kLeastRatio));
                const float log_tint = core::at(nearby, ch) + ((own - core::at(nearby, ch)) * keep);
                core::at(vertex.tint, ch) = std::clamp(std::exp(log_tint), 0.0F, kRelitMaxTint);
            }
            const float drawn = luma(times(vertex.tint, en));
            core::at(core::at(differs, mi), vi) = drawn > kLeastLight ? luma(y) / drawn : 1.0F;
        }
    }
    // the light a mesh holds whole (a lamp's over a recessed door, a shadow over a small patch) told by its neighbours
    model->across = relit_light_across(meshes.first(count), wanted, differs, std::span<RelitVertices>(*light).first(count));
}

ObjectTints relit_object_tints(std::span<const uint64_t> models, std::span<RelitVertices> light)
{
    ObjectTints out;
    std::unordered_map<uint64_t, std::vector<std::size_t>> groups;
    const std::size_t count = std::min(models.size(), light.size());
    for (std::size_t mi = 0; mi < count; ++mi) {
        if (core::at(models, mi) != 0) {
            groups[core::at(models, mi)].push_back(mi);
        }
    }
    std::vector<float> spreads;
    for (auto& [model, members] : groups) {
        const std::size_t vertices = core::at(light, members.front()).size();
        std::erase_if(members, [&light, vertices](std::size_t mi) { return core::at(light, mi).size() != vertices; });
        if (members.size() < 2) {
            continue;
        }
        out.models += 1;
        out.meshes += members.size();
        float brightest = 0.0F;
        float darkest = std::numeric_limits<float>::max();
        for (const std::size_t mi : members) {
            double sum = 0.0;
            std::size_t used = 0;
            for (const RelitVertex& vertex : core::at(light, mi)) {
                if (vertex.used) {
                    sum += luma(vertex.tint);
                    ++used;
                }
            }
            const float mean = used > 0 ? static_cast<float>(sum / static_cast<double>(used)) : 0.0F;
            brightest = std::max(brightest, mean);
            darkest = std::min(darkest, mean);
        }
        spreads.push_back(darkest > 0.0F ? brightest / darkest : 1.0F);
        std::vector<float> values(members.size());
        for (std::size_t vi = 0; vi < vertices; ++vi) {
            Rgbf median{};
            for (std::size_t ch = 0; ch < 3; ++ch) {
                for (std::size_t k = 0; k < members.size(); ++k) {
                    core::at(values, k) = core::at(core::at(core::at(light, core::at(members, k)), vi).tint, ch);
                }
                const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
                std::ranges::nth_element(values, middle);
                core::at(median, ch) = *middle;
            }
            for (const std::size_t mi : members) {
                core::at(core::at(light, mi), vi).tint = median;
            }
        }
    }
    if (!spreads.empty()) {
        const auto middle = spreads.begin() + static_cast<std::ptrdiff_t>(spreads.size() / 2);
        std::ranges::nth_element(spreads, middle);
        out.spread_median = *middle;
        out.spread_most = *std::ranges::max_element(spreads);
    }
    return out;
}

std::size_t relit_light_across(std::span<const RelitMesh> meshes, std::span<const uint8_t> wanted,
                               std::span<const std::vector<float>> differs, std::span<RelitVertices> light)
{
    std::size_t changed = 0;
    const std::size_t count = std::min({meshes.size(), light.size(), differs.size()});
    // every vertex's difference (a factor on its light: light adds, so its neighbours' are averaged as they are), in a
    // grid kRelitLocalReach across
    struct Evidence {
        Vec3 at{};
        Vec3 normal{};
        float differ = 1.0F;
        std::size_t mesh = 0;
    };
    std::vector<Evidence> evidence;
    std::unordered_map<int64_t, std::vector<uint32_t>> grid;
    const auto cell_of = [](float value) { return static_cast<int64_t>(std::floor(value / kRelitLocalReach)); };
    const auto key_of = [](int64_t x, int64_t y, int64_t z) {
        constexpr int64_t kBits = 21;
        constexpr int64_t kMask = (int64_t{1} << kBits) - 1;
        constexpr int64_t kBias = int64_t{1} << (kBits - 1);
        return ((x + kBias) & kMask) | (((y + kBias) & kMask) << kBits) | (((z + kBias) & kMask) << (2 * kBits));
    };
    for (std::size_t mi = 0; mi < count; ++mi) {
        const RelitMesh& mesh = core::at(meshes, mi);
        const RelitVertices& vertices = core::at(light, mi);
        const std::vector<float>& differ = core::at(differs, mi);
        const std::size_t vertex_count = std::min({vertices.size(), mesh.positions.size(), differ.size()});
        for (std::size_t vi = 0; vi < vertex_count; ++vi) {
            const RelitVertex& vertex = core::at(vertices, vi);
            if (!vertex.used) {
                continue;
            }
            const Vec3& at = core::at(mesh.positions, vi);
            grid[key_of(cell_of(x_of(at)), cell_of(y_of(at)), cell_of(z_of(at)))].push_back(
                static_cast<uint32_t>(evidence.size()));
            evidence.push_back({.at = at,
                                .normal = vertex.normal,
                                .differ = core::at(differ, vi),
                                .mesh = mi});
        }
    }

    for (std::size_t mi = 0; mi < count; ++mi) {
        if (!is_wanted(wanted, mi)) {
            continue;
        }
        const RelitMesh& mesh = core::at(meshes, mi);
        RelitVertices& vertices = core::at(light, mi);
        const std::vector<float>& differ = core::at(differs, mi);
        const std::size_t vertex_count = std::min({vertices.size(), mesh.positions.size(), differ.size()});
        for (std::size_t vi = 0; vi < vertex_count; ++vi) {
            RelitVertex& vertex = core::at(vertices, vi);
            if (!vertex.used) {
                continue;
            }
            const float own = std::max(core::at(differ, vi), kLeastRatio);
            const Vec3& at = core::at(mesh.positions, vi);
            const int64_t cx = cell_of(x_of(at));
            const int64_t cy = cell_of(y_of(at));
            const int64_t cz = cell_of(z_of(at));
            float sum = 0.0F;
            float weights = 0.0F;
            for (int64_t dz = -1; dz <= 1; ++dz) {
                for (int64_t dy = -1; dy <= 1; ++dy) {
                    for (int64_t dx = -1; dx <= 1; ++dx) {
                        const auto found = grid.find(key_of(cx + dx, cy + dy, cz + dz));
                        if (found == grid.end()) {
                            continue;
                        }
                        for (const uint32_t index : found->second) {
                            const Evidence& other = core::at(evidence, index);
                            if (other.mesh == mi) {
                                continue; // (its own mesh's word is the vertex's own)
                            }
                            const float facing = dot(other.normal, vertex.normal);
                            if (facing <= kRelitLocalFacing) {
                                continue;
                            }
                            const Vec3 apart = minus(other.at, at);
                            const float closeness = 1.0F - (dot(apart, apart) / (kRelitLocalReach * kRelitLocalReach));
                            if (closeness <= 0.0F) {
                                continue;
                            }
                            const float weight = facing * facing * closeness * closeness;
                            sum += weight * other.differ;
                            weights += weight;
                        }
                    }
                }
            }
            if (!(weights > kRelitLocalLeastWeight)) {
                continue;
            }
            const float around = std::max(sum / weights, kLeastRatio);
            if (around <= own * kRelitLocalOver && around * kRelitLocalOver >= own) {
                continue; // (the vertex's own surroundings differ as much: nothing it holds whole)
            }
            // its tint over the difference its neighbours show (its light then as theirs: the lamp's, the shadow's)
            const float factor = own / around;
            for (std::size_t ch = 0; ch < 3; ++ch) {
                core::at(vertex.tint, ch) = std::clamp(core::at(vertex.tint, ch) * factor, 0.0F, kRelitMaxTint);
            }
            ++changed;
        }
    }
    return changed;
}
// --- (the offline relit data) the lamps' term -----------------------------------------------------------------------

void trace_relit_lamps(std::span<const RelitMesh> meshes, std::span<const uint8_t> wanted,
                       std::span<const RelitLamp> lamps, RayTracing& tracer, std::vector<RelitVertices>* light,
                       RelitStats* stats, RelitLampLinks* links)
{
    if (light->size() != meshes.size()) {
        return;
    }
    // the lamps by where they are: a grid of cells kLampCell across, each lamp in every cell its reach touches
    constexpr float kLampCell = 256.0F;
    // (a lamp this faint at the vertex - against its light at a core's distance, the reach over kEmitterReachPerCore,
    // the core of the emitters' own falloff - isn't traced. Round indoor lamps: against the light right at it, a small
    // physical head's light - a bulb's 4 units, a fitting's 13 - ended 30 cores off, short of its own window: a ceiling
    // fitting never reached the floor its pool is on)
    constexpr float kLeastFalloff = 1e-3F;
    const auto cell_of = [](float value) { return static_cast<int64_t>(std::floor(value / kLampCell)); };
    const auto key_of = [](int64_t x, int64_t y, int64_t z) {
        constexpr int64_t kBits = 21;
        constexpr int64_t kMask = (int64_t{1} << kBits) - 1;
        constexpr int64_t kBias = int64_t{1} << (kBits - 1);
        return ((x + kBias) & kMask) | (((y + kBias) & kMask) << kBits) | (((z + kBias) & kMask) << (2 * kBits));
    };
    std::unordered_map<int64_t, std::vector<uint32_t>> grid;
    for (std::size_t li = 0; li < lamps.size(); ++li) {
        const RelitLamp& lamp = core::at(lamps, li);
        if (!(lamp.reach > 0.0F) || !std::isfinite(lamp.reach)) {
            continue;
        }
        const Vec3& at = lamp.position;
        for (int64_t z = cell_of(z_of(at) - lamp.reach); z <= cell_of(z_of(at) + lamp.reach); ++z) {
            for (int64_t y = cell_of(y_of(at) - lamp.reach); y <= cell_of(y_of(at) + lamp.reach); ++y) {
                for (int64_t x = cell_of(x_of(at) - lamp.reach); x <= cell_of(x_of(at) + lamp.reach); ++x) {
                    grid[key_of(x, y, z)].push_back(static_cast<uint32_t>(li));
                }
            }
        }
    }
    const std::vector<uint32_t> none;
    const auto lamps_near = [&](const Vec3& at) -> const std::vector<uint32_t>& {
        const auto found = grid.find(key_of(cell_of(x_of(at)), cell_of(y_of(at)), cell_of(z_of(at))));
        return found != grid.end() ? found->second : none;
    };
    // a vertex's lamps: those it faces within their reach, bright enough to count (lamp_geometry: the shape's)
    struct Reach {
        uint32_t lamp = 0;
        float weight = 0.0F; // lamp_geometry
        Vec3 from{};         // the point the light comes from
    };
    std::vector<LampShape> shapes;
    std::vector<float> least; // (each lamp's: kLeastFalloff x its falloff a core's distance off)
    shapes.reserve(lamps.size());
    least.reserve(lamps.size());
    for (const RelitLamp& lamp : lamps) {
        shapes.push_back(lamp_shape(lamp));
        const float span = std::max(lamp.core, lamp.reach / kEmitterReachPerCore);
        least.push_back(kLeastFalloff * light_falloff(span, lamp.core, std::max(lamp.reach, 2.0F * span)));
    }
    const auto reached = [&](std::size_t mi, std::size_t vi, std::vector<Reach>* out) {
        out->clear();
        const RelitVertex& vertex = core::at(core::at(*light, mi), vi);
        if (!vertex.used) {
            return;
        }
        const Vec3& at = core::at(core::at(meshes, mi).positions, vi);
        for (const uint32_t li : lamps_near(at)) {
            Vec3 from{};
            const float weight = lamp_geometry(core::at(shapes, li), at, vertex.normal, &from);
            if (weight > core::at(least, li)) {
                out->push_back({.lamp = li, .weight = weight, .from = from});
            }
        }
    };
    // (round A2) the links kept per vertex while the answers come, then packed
    std::vector<std::vector<std::vector<RelitLampLink>>> gathered;
    if (links != nullptr) {
        gathered.resize(meshes.size());
        for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
            if (is_wanted(wanted, mi)) {
                core::at(gathered, mi).resize(core::at(*light, mi).size());
            }
        }
    }
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        if (is_wanted(wanted, mi)) {
            for (RelitVertex& vertex : core::at(*light, mi)) {
                vertex.lamp = {};
            }
        }
    }
    std::vector<Reach> scratch;
    trace_in_batches(
        meshes, wanted, tracer, stats,
        [&](std::size_t mi, std::size_t vi) {
            reached(mi, vi, &scratch);
            return static_cast<uint32_t>(scratch.size());
        },
        [&](const VertexRef& ref, std::vector<ProbeRequest>* requests) {
            reached(ref.mesh, ref.vertex, &scratch);
            const RelitVertex& vertex = core::at(core::at(*light, ref.mesh), ref.vertex);
            const Vec3 origin =
                relit_ray_origin(core::at(core::at(meshes, ref.mesh).positions, ref.vertex), vertex);
            for (const Reach& reach : scratch) {
                const RelitLamp& lamp = core::at(lamps, reach.lamp);
                const Vec3 apart = minus(reach.from, origin);
                const float distance = std::sqrt(dot(apart, apart));
                requests->push_back({.origin = origin,
                                     .direction = normalised(apart),
                                     .max_distance = std::max(0.0F, distance - lamp.size),
                                     .cull_mask = kRelitWorldMask,
                                     .cutouts = true});
            }
        },
        [&](const VertexRef& ref, std::span<const ProbeResult> answers) {
            reached(ref.mesh, ref.vertex, &scratch);
            if (answers.size() != ref.count || scratch.size() != ref.count) {
                return;
            }
            RelitVertex& vertex = core::at(core::at(*light, ref.mesh), ref.vertex);
            for (std::size_t k = 0; k < scratch.size(); ++k) {
                const ProbeResult& answer = core::at(answers, k);
                if (answer.hit || !(answer.seen_through > 0.0F)) {
                    continue;
                }
                // (round PT-B: the lamp's light x what the seen-through surfaces between let through)
                const Reach& reach = core::at(scratch, k);
                const float weight = reach.weight * answer.seen_through;
                vertex.lamp = plus(vertex.lamp, scaled(core::at(lamps, reach.lamp).light, weight));
                if (links != nullptr) {
                    core::at(core::at(gathered, ref.mesh), ref.vertex).push_back({.lamp = reach.lamp, .weight = weight});
                }
            }
        },
        nullptr);
    derive_wanted(meshes, wanted, light); // (building relief's made vertices: their sources' light)
    if (links != nullptr) {
        links->assign(meshes.size(), {});
        for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
            RelitMeshLinks& packed = core::at(*links, mi);
            const std::vector<std::vector<RelitLampLink>>& per_vertex = core::at(gathered, mi);
            if (per_vertex.empty()) {
                continue;
            }
            packed.first.reserve(per_vertex.size() + 1);
            for (const std::vector<RelitLampLink>& vertex_links : per_vertex) {
                packed.first.push_back(static_cast<uint32_t>(packed.links.size()));
                packed.links.insert(packed.links.end(), vertex_links.begin(), vertex_links.end());
            }
            packed.first.push_back(static_cast<uint32_t>(packed.links.size()));
        }
    }
}

double lit_fitting_area(float lumens)
{
    constexpr double kUnitsPerMetre = 39.37; // (the world's units are inches)
    constexpr double kPiD = 3.14159265358979323846;
    return static_cast<double>(lumens) / (kPiD * static_cast<double>(kLitFittingLeast)) * kUnitsPerMetre * kUnitsPerMetre;
}

std::vector<FittingTriangle> lit_fitting_triangles(std::span<const RelitMesh> meshes, std::span<const uint8_t> skipped,
                                                   const RelitLamp& lamp, const std::array<float, 4>& extent)
{
    std::vector<FittingTriangle> out;
    const double most = lit_fitting_area(lamp.lumens);
    const auto bright_of = [](uint32_t colour) {
        return std::max({colour & 0xFFU, (colour >> 8U) & 0xFFU, (colour >> 16U) & 0xFFU});
    };
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        const RelitMesh& mesh = core::at(meshes, mi);
        if ((mi < skipped.size() && core::at(skipped, mi) != 0) || mesh.colours.size() < mesh.positions.size()) {
            continue;
        }
        // (round LAMPS2) every corner at the lamp's height, the triangle's middle in the column - a fitting's long tube
        // runs past a pool's footprint; (round LAMPS3) how bright the original drew it kept, not required
        const auto at_height = [&](uint32_t vertex) {
            const Vec3& at = core::at(mesh.positions, vertex);
            return std::abs(y_of(at) - y_of(lamp.position)) <= lamp.size + lamp.core;
        };
        for (const auto& [one, two, three] : mesh.triangles) {
            if (one >= mesh.positions.size() || two >= mesh.positions.size() || three >= mesh.positions.size() ||
                !at_height(one) || !at_height(two) || !at_height(three)) {
                continue;
            }
            const Vec3& a = core::at(mesh.positions, one);
            const Vec3& b = core::at(mesh.positions, two);
            const Vec3& c = core::at(mesh.positions, three);
            const Vec3 middle = scaled(plus(plus(a, b), c), 1.0F / 3.0F);
            if (x_of(middle) < std::get<0>(extent) || x_of(middle) > std::get<2>(extent) || z_of(middle) < std::get<1>(extent) ||
                z_of(middle) > std::get<3>(extent)) {
                continue;
            }
            const Vec3 n = cross(minus(b, a), minus(c, a));
            const float twice = std::sqrt(dot(n, n));
            // (round HAZE) no larger than the fitting's whole luminous area: before, the nearest candidate was taken
            // whatever its area - Training's hanging glass boxes' 9 m^2 undersides were their lamps' heads, the lamps'
            // 3 600 lm sent from 18 m^2 at 60 cd/m^2 (no lit fitting's face: kLitFittingLeast)
            if (!(twice > 0.0F) || 0.5 * static_cast<double>(twice) > most ||
                (lamp.shape == EmitterShape::kPanel && std::abs(dot(n, lamp.axis)) < kPanelFacing * twice)) {
                continue;
            }
            const Vec3 apart = minus(middle, lamp.position);
            out.push_back({.mesh = mi,
                           .triangle = {one, two, three},
                           .distance = static_cast<double>(dot(apart, apart)),
                           .area = 0.5 * static_cast<double>(twice),
                           .bright = std::min({bright_of(core::at(mesh.colours, one)), bright_of(core::at(mesh.colours, two)),
                                               bright_of(core::at(mesh.colours, three))})});
        }
    }
    return out;
}

std::vector<FittingTriangle> relit_fitting_head(std::vector<FittingTriangle> region, double luminous)
{
    std::erase_if(region, [](const FittingTriangle& each) { return each.bright < kFullBrightByte; });
    std::ranges::sort(region, {}, &FittingTriangle::distance);
    double taken = 0.0;
    std::size_t kept = 0;
    while (kept < region.size() && (kept == 0 || taken < luminous)) {
        taken += core::at(region, kept).area;
        ++kept;
    }
    region.resize(kept);
    return region;
}

std::size_t relit_adopt_game_lights(std::vector<RelitLamp>* lamps, std::vector<uint32_t>* moved_to)
{
    std::vector<RelitLamp>& list = *lamps;
    std::vector<uint8_t> taken(list.size(), 0);   // (an emitter that is a light's head)
    std::vector<uint8_t> absorbed(list.size(), 0); // (a light carried by its head)
    // (round LAMPS2 - a light card lights nothing: a light's head is a glowing fixture, never a card)
    const auto head_kind = [](const RelitLamp& lamp) { return lamp.game_light == 0U && candidate_kind(lamp.kind); };
    std::size_t adopted = 0;
    for (std::size_t gi = 0; gi < list.size(); ++gi) {
        const RelitLamp& light = core::at(list, gi);
        if (light.kind != EmitterKind::kPoint || light.game_light == 0U) {
            continue;
        }
        const bool off_in_bake = !(light.game_on > 0.0F);
        std::size_t best = list.size();
        float best_distance = 0.0F;
        bool best_preferred = false;
        for (std::size_t hi = 0; hi < list.size(); ++hi) {
            const RelitLamp& head = core::at(list, hi);
            if (core::at(taken, hi) != 0 || !head_kind(head)) {
                continue;
            }
            // (round FG - the evidence a surface is the light's lit lamp) a light off at the bake's time (a night's) can't
            // be seen lighting a surface the bake shows: that surface's bright texels or colours are its daylight look -
            // paint, mortar, a sign - not the light's lamp (A3's rule: a bright surface is a lamp only where the bake shows
            // its light or the artists marked it). Its head is a surface the artists made for the lit state - its night
            // geometry - or a light card; else it stays the game's point light. Before, Boston's night window lights took
            // the brick facades' mortar and stone as heads (rows of "tubes" 25 - 55 m long, 34 000 - 118 000 lm): the
            // facades blown white with a speckle of lit texels, and a wall plaque at 53 000 cd/m^2 that grained the fog
            // (round LAMPS2) a fixture a light card marked is the artists' mark as the card was
            if (off_in_bake && !head.other_state && !head.marked) {
                continue;
            }
            // (round LAMPS2 - rule 2; round LAMPS5 - painted_surface) a texture the bake shaded like the surface round it
            // is paint - a poster, a decal, a stripe -, never a light's lamp, a card drawn near it or not (a sign's, a
            // lens's own light is drawn unshaded)
            if (painted_surface(head)) {
                continue;
            }
            const Vec3 apart = minus(head.position, light.position);
            const float distance = std::sqrt(dot(apart, apart));
            // (round LAMPS2 - rule 4: the nearest glowing fixture within the light's reach)
            if (!(distance <= light.reach)) {
                continue;
            }
            const bool preferred = head.other_state == off_in_bake;
            if (best == list.size() || (preferred && !best_preferred) ||
                (preferred == best_preferred && distance < best_distance)) {
                best = hi;
                best_distance = distance;
                best_preferred = preferred;
            }
        }
        if (best == list.size()) {
            continue;
        }
        RelitLamp& head = core::at(list, best);
        head.game_light = light.game_light;
        head.game_on = head.other_state ? 0.0F : light.game_on;
        head.reach = std::max(head.reach, light.reach);
        head.node_at = light.position;
        if (!(head.game_on > 0.0F)) {
            head.light = light.light; // (unseen in the bake: its colour the light's, at full brightness)
        }
        core::at(taken, best) = 1;
        core::at(absorbed, gi) = 1;
        ++adopted;
    }
    if (moved_to != nullptr) {
        moved_to->assign(list.size(), kNoEmitter);
    }
    std::size_t kept = 0;
    for (std::size_t li = 0; li < list.size(); ++li) {
        if (core::at(absorbed, li) == 0) {
            if (moved_to != nullptr) {
                core::at(*moved_to, li) = static_cast<uint32_t>(kept);
            }
            core::at(list, kept++) = core::at(list, li);
        }
    }
    list.resize(kept);
    return adopted;
}

LampShape lamp_shape(const RelitLamp& lamp)
{
    return {.position = lamp.position,
            .shape = lamp.shape,
            .axis = lamp.axis,
            .half_length = lamp.half_length,
            .core = lamp.core,
            .reach = lamp.reach};
}

namespace {

// One edge of the lamps' solve, per channel: sum_l I_l x coefficient_l = target, weighed by `weight`.
struct LampEdge {
    double target = 0.0;
    double weight = 0.0;
    uint32_t first = 0; // its coefficients in the solve's list
    uint32_t count = 0;
};
struct LampTerm {
    uint32_t lamp = 0;
    double value = 0.0;
    // (lighting round A3) its instrument: the edge's mean colour in place of each end's own (the same geometry). The
    // coefficient y1 G2 - y2 G1 is a difference of two near-equal products, so the colours' own noise (8-bit art) is a
    // large share of it where the lamp's light is most of the light - an indoor level's - and least squares on it shrinks
    // the intensity toward 0 (errors in the variables: a hall lit by its panel came out at 0.08 of it). The instrument
    // carries the same geometry with none of that noise in the difference: the solve takes sum z r / sum z v.
    double instrument = 0.0;
};

} // namespace

void relit_mesh_lamp_light(const RelitMesh& mesh, RelitVertices* light, const RelitMeshLinks& links,
                           std::span<const RelitLamp> lamps, std::span<const float> on)
{
    if (links.first.empty()) {
        return;
    }
    RelitVertices& vertices = *light;
    for (std::size_t vi = 0; vi < vertices.size() && vi + 1 < links.first.size(); ++vi) {
        Rgbf sum{};
        for (uint32_t k = core::at(links.first, vi); k < core::at(links.first, vi + 1); ++k) {
            const RelitLampLink& link = core::at(links.links, k);
            if (link.lamp >= lamps.size()) {
                continue;
            }
            const float share = link.lamp < on.size() ? core::at(on, link.lamp) : 1.0F;
            sum = plus(sum, scaled(core::at(lamps, link.lamp).light, link.weight * share));
        }
        core::at(vertices, vi).lamp = sum;
    }
    if (!mesh.sources.empty()) {
        relit_derive(mesh, &vertices); // (building relief's made vertices: their sources' light)
    }
}

void relit_lamp_light(std::span<const RelitMesh> meshes, std::span<RelitVertices> light, const RelitLampLinks& links,
                      std::span<const RelitLamp> lamps, std::span<const float> on)
{
    const std::size_t count = std::min({meshes.size(), light.size(), links.size()});
    for (std::size_t mi = 0; mi < count; ++mi) {
        relit_mesh_lamp_light(core::at(meshes, mi), &core::at(light, mi), core::at(links, mi), lamps, on);
    }
}

void relit_lamp_switches(std::span<const RelitVertices> light, const RelitLampLinks& links, std::span<RelitLamp> lamps,
                         double unit_lux)
{
    std::vector<double> weights(lamps.size(), 0.0);
    std::vector<double> sky(lamps.size(), 0.0);
    const std::size_t count = std::min(light.size(), links.size());
    for (std::size_t mi = 0; mi < count; ++mi) {
        const RelitVertices& vertices = core::at(light, mi);
        const RelitMeshLinks& mesh_links = core::at(links, mi);
        for (std::size_t vi = 0; vi < vertices.size() && vi + 1 < mesh_links.first.size(); ++vi) {
            const RelitVertex& vertex = core::at(vertices, vi);
            for (uint32_t k = core::at(mesh_links.first, vi); k < core::at(mesh_links.first, vi + 1); ++k) {
                const RelitLampLink& link = core::at(mesh_links.links, k);
                if (link.lamp >= lamps.size()) {
                    continue;
                }
                // (each surface it lights counts alike - the area it lights, not its own fixture next to it)
                core::at(weights, link.lamp) += 1.0;
                core::at(sky, link.lamp) += static_cast<double>(vertex.sky);
            }
        }
    }
    for (std::size_t li = 0; li < lamps.size(); ++li) {
        RelitLamp& lamp = core::at(lamps, li);
        const double weight = core::at(weights, li);
        // (lamp solve check) where its light falls, whatever its light now: a candidate the bake didn't confirm (its
        // light 0 until its fixture's model) is roofed or not by the surfaces it reaches - the model's kind reads it
        if (!(weight > 0.0)) {
            lamp.switch_sky = 0.0F; // (it reaches nothing: not known - the open sky's rule)
            continue;
        }
        const double open = core::at(sky, li) / weight; // those surfaces' sky share
        lamp.switch_sky = open < static_cast<double>(kRelitIndoorSky) || !(unit_lux > 0.0)
                              ? kLampAlwaysOn
                              : static_cast<float>(static_cast<double>(kPhotocellLux) / unit_lux / open);
    }
}

void relit_lamp_mounts(std::span<const RelitMesh> meshes, std::span<const RelitVertices> light,
                       const RelitLampLinks& links, std::span<RelitLamp> lamps)
{
    struct Height {
        float below = 0.0F;
        float weight = 0.0F;
    };
    std::vector<std::vector<Height>> heights(lamps.size());
    const std::size_t count = std::min({meshes.size(), light.size(), links.size()});
    for (std::size_t mi = 0; mi < count; ++mi) {
        const RelitMesh& mesh = core::at(meshes, mi);
        const RelitVertices& vertices = core::at(light, mi);
        const RelitMeshLinks& mesh_links = core::at(links, mi);
        for (std::size_t vi = 0; vi < vertices.size() && vi < mesh.positions.size() && vi + 1 < mesh_links.first.size();
             ++vi) {
            const RelitVertex& vertex = core::at(vertices, vi);
            if (!vertex.used || y_of(vertex.normal) < kMountFloor) {
                continue;
            }
            for (uint32_t k = core::at(mesh_links.first, vi); k < core::at(mesh_links.first, vi + 1); ++k) {
                const RelitLampLink& link = core::at(mesh_links.links, k);
                if (link.lamp < lamps.size()) {
                    const float below = y_of(core::at(lamps, link.lamp).position) - y_of(core::at(mesh.positions, vi));
                    if (below > 0.0F) {
                        core::at(heights, link.lamp).push_back({.below = below, .weight = link.weight});
                    }
                }
            }
        }
    }
    for (std::size_t li = 0; li < lamps.size(); ++li) {
        std::vector<Height>& list = core::at(heights, li);
        float& mount = core::at(lamps, li).mount;
        mount = 0.0F;
        double total = 0.0;
        for (const Height& height : list) {
            total += height.weight;
        }
        if (!(total > 0.0)) {
            continue;
        }
        std::ranges::sort(list, [](const Height& a, const Height& b) { return a.below < b.below; });
        double walked = 0.0;
        for (const Height& height : list) {
            walked += height.weight;
            if (walked >= 0.5 * total) {
                mount = height.below;
                break;
            }
        }
    }
}

namespace {

constexpr uint8_t kAllChannels = 7U; // (a lamp told in every channel: bits 0 - 2)

// A vertex's lamp links (RelitMeshLinks: `first` indexes `links`).
std::span<const RelitLampLink> links_of(const RelitLampLinks& links, std::size_t mi, uint32_t vi)
{
    const RelitMeshLinks& mesh_links = core::at(links, mi);
    if (vi + 1 >= mesh_links.first.size()) {
        return {};
    }
    const uint32_t from = core::at(mesh_links.first, vi);
    const uint32_t to = core::at(mesh_links.first, vi + 1);
    return std::span<const RelitLampLink>(mesh_links.links).subspan(from, to - from);
}

// The lamps' solve's equations in channel `ch`: one an edge of two lit vertices with lamps (one-colour meshes left out).
void lamp_edges(std::span<const RelitMesh> meshes, std::span<const RelitVertices> light, const RelitLampLinks& links,
                const RelitModel& without, std::size_t ch, std::vector<LampEdge>* out_edges,
                std::vector<LampTerm>* out_terms)
{
    std::vector<LampEdge>& edges = *out_edges;
    std::vector<LampTerm>& terms = *out_terms;
    const std::size_t count = std::min({meshes.size(), light.size(), links.size()});
    for (std::size_t mi = 0; mi < count; ++mi) {
        const RelitMesh& mesh = core::at(meshes, mi);
        const RelitVertices& vertices = core::at(light, mi);
        if (core::at(links, mi).first.empty() || one_colour(mesh, vertices)) {
            continue;
        }
        const std::size_t vertex_count = std::min(vertices.size(), mesh.colours.size());
        for (const auto& [one, two, three] : baked_triangles(mesh)) {
            for (const auto& [iv, ja] : {std::pair{one, two}, std::pair{two, three}, std::pair{three, one}}) {
                if (iv >= ja || ja >= vertex_count) { // (each edge once)
                    continue;
                }
                const RelitVertex& first = core::at(vertices, iv);
                const RelitVertex& second = core::at(vertices, ja);
                const std::span<const RelitLampLink> li = links_of(links, mi, iv);
                const std::span<const RelitLampLink> lj = links_of(links, mi, ja);
                if (!first.used || !second.used || (li.empty() && lj.empty())) {
                    continue;
                }
                const Rgbf colour_one = colour_light(core::at(mesh.colours, iv));
                const Rgbf colour_two = colour_light(core::at(mesh.colours, ja));
                const double y1 = core::at(colour_one, ch);
                const double y2 = core::at(colour_two, ch);
                if (y1 < kBlackLight || y2 < kBlackLight) {
                    continue;
                }
                const Rgbf light_one = model_light(without, without.sun, first, without.toward);
                const Rgbf light_two = model_light(without, without.sun, second, without.toward);
                const double e1 = core::at(light_one, ch);
                const double e2 = core::at(light_two, ch);
                // y1 (e2 + sum I G2) = y2 (e1 + sum I G1)  ->  sum I (y1 G2 - y2 G1) = y2 e1 - y1 e2
                LampEdge edge;
                edge.first = static_cast<uint32_t>(terms.size());
                for (const RelitLampLink& link : lj) {
                    terms.push_back({.lamp = link.lamp,
                                     .value = y1 * static_cast<double>(link.weight),
                                     .instrument = 0.5 * (y1 + y2) * static_cast<double>(link.weight)});
                }
                for (const RelitLampLink& link : li) {
                    terms.push_back({.lamp = link.lamp,
                                     .value = -y2 * static_cast<double>(link.weight),
                                     .instrument = -0.5 * (y1 + y2) * static_cast<double>(link.weight)});
                }
                edge.count = static_cast<uint32_t>(terms.size()) - edge.first;
                edge.target = (y2 * e1) - (y1 * e2);
                const double whole = (y1 * e2) + (y2 * e1) + kSingular;
                edge.weight = 1.0 / (whole * whole);
                edges.push_back(edge);
            }
        }
    }
}

// The non-negative least squares over the lamps' columns: projected coordinate descent, the residuals kept; reweighted
// toward the median relative error (Cauchy) between rounds - an edge across a baked shadow or a lamp the list doesn't
// hold counts little. Each lamp's intensity; `told` set for the lamps with kRelitLampEdges edges or more.
std::vector<double> solve_lamp_columns(std::span<const LampEdge> edges, std::span<const LampTerm> terms,
                                       std::size_t lamp_count, std::vector<uint8_t>* told,
                                       std::span<const uint8_t> excluded)
{
    told->assign(lamp_count, 0);
    // each lamp's column: its edges and coefficients
    struct Entry {
        uint32_t edge = 0;
        double value = 0.0;
        double instrument = 0.0;
    };
    std::vector<std::vector<Entry>> columns(lamp_count);
    for (std::size_t ei = 0; ei < edges.size(); ++ei) {
        const LampEdge& edge = core::at(edges, ei);
        for (uint32_t k = 0; k < edge.count; ++k) {
            const LampTerm& term = core::at(terms, edge.first + k);
            core::at(columns, term.lamp).push_back(
                {.edge = static_cast<uint32_t>(ei), .value = term.value, .instrument = term.instrument});
        }
    }
    std::vector<double> intensity(lamp_count, 0.0);
    std::vector<double> residual(edges.size()); // target - sum I x coefficient
    std::vector<double> robust(edges.size(), 1.0);
    for (std::size_t ei = 0; ei < edges.size(); ++ei) {
        core::at(residual, ei) = core::at(edges, ei).target;
    }
    constexpr int kLampRounds = 4;
    constexpr int kSweeps = 40;
    for (int round = 0; round < kLampRounds; ++round) {
        for (int sweep = 0; sweep < kSweeps; ++sweep) {
            for (std::size_t li = 0; li < lamp_count; ++li) {
                const auto& column = core::at(columns, li);
                if (column.size() < kRelitLampEdges || (li < excluded.size() && core::at(excluded, li) != 0)) {
                    continue;
                }
                double numerator = 0.0;
                double denominator = 0.0;
                double plain_numerator = 0.0; // (least squares: where the instrument tells too little)
                double plain_denominator = 0.0;
                double instrument_power = 0.0;
                for (const Entry& entry : column) {
                    const double weight = core::at(edges, entry.edge).weight * core::at(robust, entry.edge);
                    numerator += weight * entry.instrument * core::at(residual, entry.edge);
                    denominator += weight * entry.instrument * entry.value;
                    plain_numerator += weight * entry.value * core::at(residual, entry.edge);
                    plain_denominator += weight * entry.value * entry.value;
                    instrument_power += weight * entry.instrument * entry.instrument;
                }
                // (the instrument used only where it goes with the coefficient - their correlation at least
                // kInstrumentLeast: a weak one makes the estimate blow up)
                constexpr double kInstrumentLeast = 0.5;
                if (!(denominator > kInstrumentLeast * std::sqrt(instrument_power * plain_denominator))) {
                    numerator = plain_numerator;
                    denominator = plain_denominator;
                }
                if (!(denominator > 0.0)) {
                    continue;
                }
                const double was = core::at(intensity, li);
                const double now = std::max(0.0, was + (numerator / denominator));
                if (now != was) {
                    for (const Entry& entry : column) {
                        core::at(residual, entry.edge) -= (now - was) * entry.value;
                    }
                    core::at(intensity, li) = now;
                }
            }
        }
        // the errors relative to each edge's light; their median sets the Cauchy scale
        std::vector<double> errors;
        errors.reserve(edges.size());
        for (std::size_t ei = 0; ei < edges.size(); ++ei) {
            errors.push_back(std::abs(core::at(residual, ei)) * std::sqrt(core::at(edges, ei).weight));
        }
        std::vector<double> sorted = errors;
        const auto middle = sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2);
        std::ranges::nth_element(sorted, middle);
        const double scale = std::max(*middle, kSingular) * 2.0;
        for (std::size_t ei = 0; ei < edges.size(); ++ei) {
            const double relative = core::at(errors, ei) / scale;
            core::at(robust, ei) = 1.0 / (1.0 + (relative * relative));
        }
    }
    for (std::size_t li = 0; li < lamp_count; ++li) {
        core::at(*told, li) = core::at(columns, li).size() >= kRelitLampEdges ? 1 : 0;
    }
    return intensity;
}

// (round indoor lamps - the bake's light by its level) The edges tell a lamp by the shape of its light: a room lit
// evenly by its lamps - a warehouse's rows of fittings, Training's hall - shows next to no gradient where the lamps
// light, so the edges see nothing ("dark") however bright the room is. Its level does show: the bake's colour over the
// model's light (sun, sky, bounce) is the level's tint where no lamp reaches - the art's own exposure of its surfaces -,
// and several times that in a lamp-lit room (Training's floors: 0.25 against 0.06 of the model's). That surplus is the
// lamps' light, and with the level's tint the vertices are equations in the lamps' intensities directly:
//   y_v / t - E_v - sum_told I G_v = sum_l I_l G_lv
// (t the level's tint per channel: the median of y / E over the vertices no lamp reaches; E the model's light without
// the lamps; the lamps the edges told kept as they are), each relative to the vertex's own light (y / t), non-negative
// least squares as the edges' (solve_lamp_columns: Cauchy-reweighted, so a painted dark or bright patch counts little).
// Over the lamps `wanted` - not told by the edges, on in the bake by their own switch. A lamp is told by the level when it
// has kRelitLampEdges vertices in every channel and its light is at least the tint's own spread (the median relative
// difference of y / (t E) from 1 where no lamp reaches - how far a surface's colour strays from the level's tint
// without a lamp) of the light where it lights, and is a light's colour.
struct LevelSolve {
    std::vector<Rgbf> light;     // each lamp's solved intensity (0 for those not wanted)
    std::vector<double> share;   // its light's share of the light where it lights
    std::vector<uint8_t> told;   // all three channels told
    Rgbf tint{};                 // the level's tint (per channel)
    float spread = 0.0F;         // its relative spread
    bool measured = false;       // enough vertices no lamp reaches to tell the tint
};
LevelSolve solve_lamps_by_level(std::span<const RelitMesh> meshes, std::span<const RelitVertices> light,
                                const RelitLampLinks& links, std::span<const RelitLamp> lamps, const RelitModel& without,
                                std::span<const uint8_t> wanted)
{
    LevelSolve out;
    out.light.assign(lamps.size(), Rgbf{});
    out.share.assign(lamps.size(), 0.0);
    out.told.assign(lamps.size(), 0);
    const std::size_t count = std::min({meshes.size(), light.size(), links.size()});
    // the level's tint where no lamp reaches, per channel, and its spread
    std::array<std::vector<float>, 3> ratios;
    for (std::size_t mi = 0; mi < count; ++mi) {
        const RelitMesh& mesh = core::at(meshes, mi);
        const RelitVertices& vertices = core::at(light, mi);
        for (std::size_t vi = 0; vi < vertices.size() && vi < mesh.colours.size(); ++vi) {
            const RelitVertex& vertex = core::at(vertices, vi);
            if (!vertex.used || !relit_baked_vertex(mesh, vi) || !links_of(links, mi, static_cast<uint32_t>(vi)).empty()) {
                continue;
            }
            const Rgbf y = colour_light(core::at(mesh.colours, vi));
            const Rgbf e = model_light(without, without.sun, vertex, without.toward);
            for (std::size_t ch = 0; ch < 3; ++ch) {
                if (core::at(y, ch) >= kBlackLight && core::at(e, ch) > kLeastLight) {
                    core::at(ratios, ch).push_back(core::at(y, ch) / core::at(e, ch));
                }
            }
        }
    }
    const auto median_of = [](std::vector<float>& values) {
        const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
        std::ranges::nth_element(values, middle);
        return *middle;
    };
    for (std::size_t ch = 0; ch < 3; ++ch) {
        if (core::at(ratios, ch).size() < kRelitLampEdges) {
            return out; // (no reference: every surface is lamp-lit - the edges alone)
        }
        core::at(out.tint, ch) = median_of(core::at(ratios, ch));
    }
    {
        std::vector<float> apart;
        for (std::size_t k = 0; k < core::at(ratios, 1).size(); ++k) {
            apart.push_back(std::abs((core::at(core::at(ratios, 1), k) / core::at(out.tint, 1)) - 1.0F));
        }
        out.spread = median_of(apart);
    }
    out.measured = true;
    for (std::size_t ch = 0; ch < 3; ++ch) {
        std::vector<LampEdge> rows;
        std::vector<LampTerm> terms;
        const double tint = core::at(out.tint, ch);
        for (std::size_t mi = 0; mi < count; ++mi) {
            const RelitMesh& mesh = core::at(meshes, mi);
            const RelitVertices& vertices = core::at(light, mi);
            if (one_colour(mesh, vertices)) {
                continue;
            }
            for (std::size_t vi = 0; vi < vertices.size() && vi < mesh.colours.size(); ++vi) {
                const RelitVertex& vertex = core::at(vertices, vi);
                const std::span<const RelitLampLink> here = links_of(links, mi, static_cast<uint32_t>(vi));
                if (!vertex.used || here.empty() || !relit_baked_vertex(mesh, vi)) {
                    continue;
                }
                const Rgbf colour = colour_light(core::at(mesh.colours, vi));
                const double y = core::at(colour, ch);
                if (y < kBlackLight) {
                    continue;
                }
                const Rgbf model_there = model_light(without, without.sun, vertex, without.toward);
                double target = (y / tint) - core::at(model_there, ch);
                LampEdge row;
                row.first = static_cast<uint32_t>(terms.size());
                for (const RelitLampLink& link : here) {
                    const RelitLamp& lamp = core::at(lamps, link.lamp);
                    const bool unknown = link.lamp < wanted.size() && core::at(wanted, link.lamp) != 0;
                    if (lamp.solved && !unknown) {
                        target -= static_cast<double>(core::at(lamp.light, ch)) * link.weight;
                    } else if (unknown) {
                        terms.push_back({.lamp = link.lamp,
                                         .value = static_cast<double>(link.weight),
                                         .instrument = static_cast<double>(link.weight)});
                    }
                }
                row.count = static_cast<uint32_t>(terms.size()) - row.first;
                if (row.count == 0) {
                    terms.resize(row.first);
                    continue;
                }
                row.target = target;
                // (relative to the larger of the bake's light and the model's there: a vertex painted dark under a
                // bright model counts no more than a lit one)
                const double level = std::max(y / tint, (y / tint) - target) + kSingular;
                row.weight = 1.0 / (level * level);
                rows.push_back(row);
            }
        }
        std::vector<uint8_t> excluded(lamps.size(), 0);
        for (std::size_t li = 0; li < lamps.size(); ++li) {
            core::at(excluded, li) = li < wanted.size() && core::at(wanted, li) != 0 ? 0 : 1;
        }
        if (rows.size() < kRelitLampEdges) {
            continue; // (too few vertices to tell anything by)
        }
        std::vector<uint8_t> channel_told;
        const std::vector<double> intensity = solve_lamp_columns(rows, terms, lamps.size(), &channel_told, excluded);
        for (std::size_t li = 0; li < lamps.size(); ++li) {
            if (core::at(channel_told, li) != 0 && core::at(excluded, li) == 0) {
                core::at(core::at(out.light, li), ch) = static_cast<float>(core::at(intensity, li));
                core::at(out.told, li) |= static_cast<uint8_t>(1U << ch);
            }
        }
    }
    // each lamp's share of the light where it lights (weighted by its geometry: where it lights most)
    std::vector<double> part(lamps.size(), 0.0);
    std::vector<double> whole(lamps.size(), 0.0);
    for (std::size_t mi = 0; mi < count; ++mi) {
        const RelitMesh& mesh = core::at(meshes, mi);
        const RelitVertices& vertices = core::at(light, mi);
        for (std::size_t vi = 0; vi < vertices.size() && vi < mesh.colours.size(); ++vi) {
            if (!core::at(vertices, vi).used || !relit_baked_vertex(mesh, vi)) {
                continue;
            }
            const float y = luma(colour_light(core::at(mesh.colours, vi))) / luma(out.tint);
            for (const RelitLampLink& link : links_of(links, mi, static_cast<uint32_t>(vi))) {
                const double weight = link.weight;
                core::at(part, link.lamp) += weight * static_cast<double>(luma(core::at(out.light, link.lamp))) * weight;
                core::at(whole, link.lamp) += weight * static_cast<double>(y);
            }
        }
    }
    for (std::size_t li = 0; li < lamps.size(); ++li) {
        core::at(out.share, li) = core::at(whole, li) > 0.0 ? core::at(part, li) / core::at(whole, li) : 0.0;
        core::at(out.told, li) = core::at(out.told, li) == kAllChannels ? 1 : 0;
    }
    return out;
}

} // namespace

void solve_relit_lamps(std::span<const RelitMesh> meshes, std::span<RelitVertices> light, const RelitLampLinks& links,
                       std::span<RelitLamp> lamps, RelitModel* model, const BakeTime& bake_time,
                       std::vector<RelitLampTold>* told_out)
{
    // (round L) each lamp's verdict - what the bake knew of its light (no edges until a solve says more)
    std::vector<RelitLampTold> verdicts(lamps.size(), RelitLampTold::kNoEdges);
    struct Hand {
        std::vector<RelitLampTold>* out;
        std::vector<RelitLampTold>* verdicts;
        Hand(const Hand&) = delete;
        Hand& operator=(const Hand&) = delete;
        Hand(Hand&&) = delete;
        Hand& operator=(Hand&&) = delete;
        Hand(std::vector<RelitLampTold>* to, std::vector<RelitLampTold>* from) : out(to), verdicts(from) {}
        ~Hand()
        {
            if (out != nullptr) {
                *out = *verdicts;
            }
        }
    } hand(told_out, &verdicts);
    const double unit_lux = bake_time.unit_lux;
    model->lamps = {1.0F, 1.0F, 1.0F};
    // (a lamp the bake doesn't tell shines by its own surface: pi x the radiance its glow shows - its colour
    // display-referred, decoded (rt_display.h); the 8-bit data's range - a vertex colour's 2 x a pass's - is all the
    // radiance the original's art can hold: a real lamp is 10^2 - 10^4 x brighter, and only a bake with it lit tells
    // that)
    for (RelitLamp& lamp : lamps) {
        for (float& channel : lamp.light) {
            channel = kRelitLambertian * linear_from_display(channel);
        }
        lamp.solved = false;
    }
    // (round A3) a candidate - a bright surface or texture - whose light the bake doesn't show is no lamp
    const auto unconfirmed = [&lamps]() {
        for (RelitLamp& lamp : lamps) {
            if (!lamp.solved && unconfirmed_candidate(lamp)) {
                lamp.light = {};
            }
        }
    };
    model->lamps_solved = 0;
    model->lamps_dark = 0;
    model->lamps_zero = 0;
    model->lamps_off_in_bake = 0;
    model->lamp_votes = {};
    model->lamp_median = {};
    if (lamps.empty()) {
        return;
    }
    if (!model->valid) {
        unconfirmed();
        relit_lamp_light(meshes, light, links, lamps);
        return;
    }
    RelitModel without = *model; // (the model's light without the lamps)
    without.lamps = {};
    // (round A3) twice at most: a candidate the first solve gives light but the bake doesn't confirm is left out of the
    // second - the light it took from the confirmed lamps given back to them
    std::vector<uint8_t> excluded(lamps.size(), 0);
    std::vector<uint8_t> lit_in_bake(lamps.size(), 1); // (round indoor lamps) on at the bake's time by its own switch
    // (round SL) a lamp whose light can't be in the bake's colours takes no part in the solve - it would only take the
    // light the others don't explain: one of the game's lights off at the bake's time (the game's switch, not a guess),
    // a surface shown only in another lighting state (hidden in the bake)
    const auto unseen = [](const RelitLamp& lamp) {
        return (lamp.game_light != 0U && !(lamp.game_on > 0.0F)) || lamp.other_state;
    };
    for (std::size_t li = 0; li < lamps.size(); ++li) {
        core::at(excluded, li) = unseen(core::at(lamps, li)) ? 1 : 0;
    }
    const std::vector<Rgbf> listed = [&lamps]() {
        std::vector<Rgbf> out;
        for (const RelitLamp& lamp : lamps) {
            out.push_back(lamp.light);
        }
        return out;
    }();
    for (int pass = 0; pass < 2; ++pass) {
    for (std::size_t li = 0; li < lamps.size(); ++li) {
        core::at(lamps, li).light = core::at(listed, li);
        core::at(lamps, li).solved = false;
    }
    model->lamps_solved = 0;
    model->lamps_dark = 0;
    model->lamps_zero = 0;
    model->lamps_off_in_bake = 0;
    model->lamps_implausible = 0;
    std::vector<Rgbf> solved(lamps.size(), Rgbf{});
    std::vector<uint8_t> told(lamps.size(), 0);
    for (std::size_t ch = 0; ch < 3; ++ch) {
        std::vector<LampEdge> edges;
        std::vector<LampTerm> terms;
        lamp_edges(meshes, light, links, without, ch, &edges, &terms);
        core::at(model->lamp_votes, ch) = edges.size();
        if (edges.size() < kRelitLampEdges) {
            continue;
        }
        std::vector<uint8_t> channel_told;
        const std::vector<double> intensity = solve_lamp_columns(edges, terms, lamps.size(), &channel_told, excluded);
        for (std::size_t li = 0; li < lamps.size(); ++li) {
            if (core::at(channel_told, li) != 0) {
                core::at(core::at(solved, li), ch) = static_cast<float>(core::at(intensity, li));
                core::at(told, li) |= static_cast<uint8_t>(1U << ch);
            }
        }
    }
    // (reported) the solved lamps against their own surfaces' light (pi x radiance): those the bake says are dark, the
    // median and the 95th percentile of the rest
    Rgbf median_ratio{};
    for (std::size_t ch = 0; ch < 3; ++ch) {
        std::vector<float> ratios;
        for (std::size_t li = 0; li < lamps.size(); ++li) {
            const float own = core::at(core::at(lamps, li).light, ch);
            if (core::at(told, li) == kAllChannels && own > kLeastLight && luma(core::at(solved, li)) > 0.0F) {
                ratios.push_back(core::at(core::at(solved, li), ch) / own);
            }
        }
        if (!ratios.empty()) {
            const auto middle = ratios.begin() + static_cast<std::ptrdiff_t>(ratios.size() / 2);
            std::ranges::nth_element(ratios, middle);
            core::at(median_ratio, ch) = *middle;
            constexpr double kHigh = 0.95;
            const auto high = ratios.begin() + static_cast<std::ptrdiff_t>(static_cast<double>(ratios.size() - 1) * kHigh);
            std::ranges::nth_element(ratios, high);
            core::at(model->lamp_high, ch) = *high;
        }
    }
    model->lamp_median = median_ratio; // (reported: the solved over their own surfaces' pi x radiance)
    // (round A3) each lamp's solved light against the light where it lights (the model's without the lamps, and the
    // lamps' own there): its share - told only above the fit's noise
    std::vector<double> part(lamps.size(), 0.0);
    std::vector<double> whole(lamps.size(), 0.0);
    // (and its own light and the sky share over the surfaces it lights, each alike - its switch in the bake's light)
    std::vector<double> reached(lamps.size(), 0.0);
    std::vector<double> own(lamps.size(), 0.0);
    std::vector<double> open(lamps.size(), 0.0);
    // (and the surface colours its light leaves where it is most of the light - the bake's colour over the light there -
    // against the darkest the level's surfaces no lamp reaches have: a solve run off along the flat valley of a lamp's
    // own pool (its size untold there) leaves them black)
    std::vector<std::array<std::vector<float>, 3>> implied(lamps.size()); // (per channel)
    std::array<std::vector<float>, 3> unlit;
    {
        const std::size_t count = std::min({meshes.size(), light.size(), links.size()});
        for (std::size_t mi = 0; mi < count; ++mi) {
            const RelitVertices& vertices = core::at(light, mi);
            for (std::size_t vi = 0; vi < vertices.size(); ++vi) {
                const std::span<const RelitLampLink> here = links_of(links, mi, static_cast<uint32_t>(vi));
                const RelitVertex& vertex = core::at(vertices, vi);
                const RelitMesh& mesh = core::at(meshes, mi);
                const Rgbf colour = vi < mesh.colours.size() ? colour_light(core::at(mesh.colours, vi)) : Rgbf{};
                const float shown = luma(colour);
                // (each channel's surface colour where that channel shows: one channel's run-off shows as that
                // channel black)
                const auto tints_into = [&colour](const Rgbf& light_there, std::array<std::vector<float>, 3>* into) {
                    for (std::size_t ch = 0; ch < 3; ++ch) {
                        if (core::at(colour, ch) >= kBlackLight && core::at(light_there, ch) > kLeastLight) {
                            core::at(*into, ch).push_back(core::at(colour, ch) / core::at(light_there, ch));
                        }
                    }
                };
                const Rgbf model_there = model_light(without, without.sun, vertex, without.toward);
                if (here.empty() && vertex.used && relit_baked_vertex(mesh, vi)) { // (round L: the bake's own vertices - their colours its light)
                    tints_into(model_there, &unlit);
                }
                if (here.empty() || !vertex.used) {
                    continue;
                }
                double lamps_here = 0.0;
                Rgbf light_there = model_there;
                for (const RelitLampLink& link : here) {
                    lamps_here += static_cast<double>(luma(core::at(solved, link.lamp))) * link.weight;
                    light_there = plus(light_there, scaled(core::at(solved, link.lamp), link.weight));
                }
                const double base =
                    static_cast<double>(luma(model_light(without, without.sun, vertex, without.toward))) + lamps_here;
                // (weighted by its geometry: where it lights most - not diluted by the far edge of its reach)
                for (const RelitLampLink& link : here) {
                    const double mine = static_cast<double>(luma(core::at(solved, link.lamp))) * link.weight;
                    if (shown > kBlackLight && base > 0.0 && mine >= 0.5 * base && relit_baked_vertex(mesh, vi)) {
                        tints_into(light_there, &core::at(implied, link.lamp));
                    }
                    const double weight = link.weight;
                    core::at(part, link.lamp) +=
                        weight * static_cast<double>(luma(core::at(solved, link.lamp))) * link.weight;
                    core::at(whole, link.lamp) += weight * base;
                    core::at(reached, link.lamp) += 1.0;
                    core::at(own, link.lamp) += static_cast<double>(luma(core::at(solved, link.lamp))) * link.weight;
                    core::at(open, link.lamp) += static_cast<double>(vertex.sky);
                }
            }
        }
    }
    // the fit's own noise: the median relative error of the edges no lamp reaches (a lamp-lit bake's error over every
    // edge counts the lamps' own light - untold yet - as error: New Orleans' 0.18)
    double noise = static_cast<double>(model->error);
    {
        std::vector<float> errors;
        const std::size_t count = std::min({meshes.size(), light.size(), links.size()});
        for (std::size_t mi = 0; mi < count; ++mi) {
            const RelitMesh& mesh = core::at(meshes, mi);
            const RelitVertices& vertices = core::at(light, mi);
            if (one_colour(mesh, vertices)) {
                continue;
            }
            const std::size_t vertex_count = std::min(vertices.size(), mesh.colours.size());
            const auto quiet = [&](uint32_t vi) {
                return vi < vertex_count && core::at(vertices, vi).used && links_of(links, mi, vi).empty() &&
                       luma(colour_light(core::at(mesh.colours, vi))) >= kBlackLight;
            };
            for (const auto& [one, two, three] : baked_triangles(mesh)) {
                for (const auto& [iv, ja] : {std::pair{one, two}, std::pair{two, three}, std::pair{three, one}}) {
                    if (iv >= ja || !quiet(iv) || !quiet(ja)) {
                        continue;
                    }
                    const float yi = luma(colour_light(core::at(mesh.colours, iv)));
                    const float yj = luma(colour_light(core::at(mesh.colours, ja)));
                    const float ei = luma(model_light(without, without.sun, core::at(vertices, iv), without.toward));
                    const float ej = luma(model_light(without, without.sun, core::at(vertices, ja), without.toward));
                    const float sum = (yi * ej) + (yj * ei);
                    if (sum > kLeastLight) {
                        errors.push_back(std::abs((yi * ej) - (yj * ei)) / sum);
                    }
                }
            }
        }
        if (errors.size() >= kRelitLampEdges) {
            const auto middle = errors.begin() + static_cast<std::ptrdiff_t>(errors.size() / 2);
            std::ranges::nth_element(errors, middle);
            noise = *middle;
        }
    }
    // (round indoor lamps: never under one step of the bake's colour bytes - a share below the data's own precision is
    // no light it shows; a noiseless bake's edges agree to 0 and any numerical crumb was told)
    constexpr double kBakeQuantum = 1.0 / 255.0;
    noise = std::max(noise, kBakeQuantum);
    model->lamp_noise = static_cast<float>(noise);
    Rgbf darkest{}; // (the unlit surfaces' 1st percentile, per channel)
    for (std::size_t ch = 0; ch < 3; ++ch) {
        std::vector<float>& values = core::at(unlit, ch);
        if (!values.empty()) {
            constexpr double kDarkest = 0.01;
            const auto at = values.begin() + static_cast<std::ptrdiff_t>(static_cast<double>(values.size() - 1) * kDarkest);
            std::ranges::nth_element(values, at);
            core::at(darkest, ch) = *at;
        }
    }
    for (std::size_t li = 0; li < lamps.size(); ++li) {
        RelitLamp& lamp = core::at(lamps, li);
        const bool told_all = core::at(told, li) == kAllChannels;
        const double share = core::at(whole, li) > 0.0 ? core::at(part, li) / core::at(whole, li) : 0.0;
        // (lighting round A3) and a candidate - brightness alone, no artist's mark - on in the bake by its own switch
        // (rt_lights.h lamp_on: the photocell's rule the game switches it by) against the bake's own sky light: one
        // outdoors whose solved light is under the daylight where it lights would have been off - that light is the
        // fit's residue (a sunlit level's), not a lamp's
        const double reach = core::at(reached, li);
        const double sky_share = reach > 0.0 ? core::at(open, li) / reach : 0.0;
        const float switch_sky = !(reach > 0.0) || !(unit_lux > 0.0)       ? 0.0F
                                 : sky_share < static_cast<double>(kRelitIndoorSky) ? kLampAlwaysOn
                                                                         : static_cast<float>(static_cast<double>(kPhotocellLux) / unit_lux / sky_share);
        // (at the bake's own time: its physical open sky and the open sky's lamps - the game's switch then)
        // (round SL: one of the game's lights by the game's own switch then; an unseen lamp never)
        const bool on_in_bake = lamp.game_light != 0U ? lamp.game_on > 0.0F && !lamp.other_state
                                : unseen(lamp)        ? false
                                                      : !unconfirmed_candidate(lamp) || !(unit_lux > 0.0) ||
                                                     lamp_on(switch_sky, bake_time.sky, bake_time.lamps) >= 0.5F;
        bool plausible = true;
        for (std::size_t ch = 0; ch < 3; ++ch) {
            if (std::vector<float>& tints = core::at(core::at(implied, li), ch); !tints.empty()) {
                const auto middle = tints.begin() + static_cast<std::ptrdiff_t>(tints.size() / 2);
                std::ranges::nth_element(tints, middle);
                plausible = plausible && *middle >= core::at(darkest, ch);
            }
        }
        {
            // (and a light's colour: a lamp's - its weakest channel at least kTexelLeastShare of its brightest, a
            // blackbody's run or a white; a solve run off in one channel isn't)
            const Rgbf& colour = core::at(solved, li);
            const float most = std::max({std::get<0>(colour), std::get<1>(colour), std::get<2>(colour)});
            const float least = std::min({std::get<0>(colour), std::get<1>(colour), std::get<2>(colour)});
            plausible = plausible && (!(most > 0.0F) || least >= kTexelLeastShare * most);
        }
        model->lamps_implausible += told_all && share >= noise && on_in_bake && !plausible ? 1 : 0;
        lamp.solved = told_all && share >= noise && on_in_bake && plausible;
        {
            // (round L) the verdict: off at the bake's time by its own switch - any kind, a glow too (the street lamp
            // the afternoon bake can't see) -, no edges, a run-off, or dark
            const bool off = lamp.game_light != 0U || unseen(lamp)
                                 ? !on_in_bake
                                 : unit_lux > 0.0 && lamp_on(switch_sky, bake_time.sky, bake_time.lamps) < 0.5F;
            core::at(lit_in_bake, li) = off ? 0 : 1;
            core::at(verdicts, li) = lamp.solved                          ? RelitLampTold::kSolved
                                     : !told_all                           ? RelitLampTold::kNoEdges
                                     : off                                 ? RelitLampTold::kOffInBake
                                     : share >= noise && !plausible        ? RelitLampTold::kRunOff
                                                                           : RelitLampTold::kDark;
        }
        model->lamps_off_in_bake += told_all && share >= noise && !on_in_bake ? 1 : 0;
        model->lamps_dark += told_all && !lamp.solved ? 1 : 0;
        model->lamps_zero += told_all && !lamp.solved && !(luma(core::at(solved, li)) > 0.0F) ? 1 : 0;
        model->lamps_solved += lamp.solved ? 1 : 0;
        if (lamp.solved) {
            lamp.light = core::at(solved, li);
        }
    }
    bool again = false;
    for (std::size_t li = 0; li < lamps.size(); ++li) {
        if (!core::at(lamps, li).solved && unconfirmed_candidate(core::at(lamps, li)) && core::at(excluded, li) == 0 &&
            luma(core::at(solved, li)) > 0.0F) {
            core::at(excluded, li) = 1;
            again = true;
        }
    }
    if (!again) {
        break;
    }
    }
    {
        // (round indoor lamps) the lamps the edges couldn't tell, by the bake's light level (solve_lamps_by_level): those
        // on in the bake by their own switch, not told by the edges and not a run-off of theirs
        std::vector<uint8_t> wanted(lamps.size(), 0);
        for (std::size_t li = 0; li < lamps.size(); ++li) {
            const RelitLampTold verdict = core::at(verdicts, li);
            core::at(wanted, li) = !core::at(lamps, li).solved && core::at(lit_in_bake, li) != 0 &&
                                           (verdict == RelitLampTold::kDark || verdict == RelitLampTold::kNoEdges)
                                       ? 1
                                       : 0;
        }
        const LevelSolve level = solve_lamps_by_level(meshes, light, links, lamps, without, wanted);
        model->level_tint = luma(level.tint);
        model->level_spread = level.spread;
        model->lamps_by_level = 0;
        // (the level's measure takes the surfaces' paint to be the level's own tint: a lighter-painted floor would read
        // as light. The edges can't size a flat pool but they do tell which way its light goes: a lamp told by the level
        // must be one the edges want more of - the slope of their Cauchy-weighted residuals over its edges, at none of
        // its light, every channel summed, falls as it grows. A light given to paint adds a slope the bake hasn't got:
        // the edges' slope rises)
        std::vector<double> slope(lamps.size(), 0.0); // (d loss / d its light, at none)
        if (level.measured) {
            for (std::size_t ch = 0; ch < 3; ++ch) {
                std::vector<LampEdge> edges;
                std::vector<LampTerm> terms;
                lamp_edges(meshes, light, links, without, ch, &edges, &terms);
                std::vector<double> residual(edges.size(), 0.0);
                for (std::size_t ei = 0; ei < edges.size(); ++ei) {
                    const LampEdge& edge = core::at(edges, ei);
                    double r = edge.target;
                    for (uint32_t k = 0; k < edge.count; ++k) {
                        const LampTerm& term = core::at(terms, edge.first + k);
                        if (core::at(lamps, term.lamp).solved) {
                            r -= static_cast<double>(core::at(core::at(lamps, term.lamp).light, ch)) * term.value;
                        }
                    }
                    core::at(residual, ei) = r * std::sqrt(edge.weight);
                }
                if (residual.empty()) {
                    continue;
                }
                std::vector<double> sorted;
                sorted.reserve(residual.size());
                for (const double r : residual) {
                    sorted.push_back(std::abs(r));
                }
                const auto middle = sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2);
                std::ranges::nth_element(sorted, middle);
                const double scale = std::max(*middle, kSingular) * 2.0;
                // (log(1 + (r / s)^2)'s slope in r: 2 r / (s^2 + r^2))
                const auto loss_slope = [scale](double r) { return 2.0 * r / ((scale * scale) + (r * r)); };
                for (std::size_t ei = 0; ei < edges.size(); ++ei) {
                    const LampEdge& edge = core::at(edges, ei);
                    for (uint32_t k = 0; k < edge.count; ++k) {
                        const LampTerm& term = core::at(terms, edge.first + k);
                        if (core::at(wanted, term.lamp) == 0) {
                            continue;
                        }
                        // (its own edge-told light, if any, taken out: the lamp at its level value against none)
                        const RelitLamp& tested = core::at(lamps, term.lamp);
                        const double own = tested.solved ? static_cast<double>(core::at(tested.light, ch)) : 0.0;
                        const double r0 = core::at(residual, ei) + (own * term.value * std::sqrt(edge.weight));
                        // (r falls by v sqrt(w) per unit of its light, in this channel's share of its level colour)
                        core::at(slope, term.lamp) -= loss_slope(r0) * term.value * std::sqrt(edge.weight) *
                                                      static_cast<double>(core::at(core::at(level.light, term.lamp), ch));
                    }
                }
            }
        }
        for (std::size_t li = 0; li < lamps.size() && level.measured; ++li) {
            RelitLamp& lamp = core::at(lamps, li);
            const Rgbf& colour = core::at(level.light, li);
            const float most = std::max({std::get<0>(colour), std::get<1>(colour), std::get<2>(colour)});
            const float least = std::min({std::get<0>(colour), std::get<1>(colour), std::get<2>(colour)});
            if (core::at(wanted, li) == 0 || core::at(level.told, li) == 0 || !(most > 0.0F) ||
                least < kTexelLeastShare * most || core::at(level.share, li) < static_cast<double>(model->lamp_noise) ||
                !(core::at(slope, li) < 0.0)) {
                continue;
            }
            model->lamps_solved += 1;
            lamp.solved = true;
            lamp.light = colour;
            model->lamps_dark -= core::at(verdicts, li) == RelitLampTold::kDark && model->lamps_dark > 0 ? 1 : 0;
            core::at(verdicts, li) = RelitLampTold::kSolved;
            model->lamps_by_level += 1;
        }
    }
    unconfirmed();
    // (round indoor lamps) L as the bake shows it - the told lamps' light alone: the decomposition takes the bake's colours
    // over the light the bake holds (a lamp it doesn't tell - off in it, under its noise, no edges - lit nothing there it
    // could see; its own surface's light, pi x its card's radiance, left in L darkened the albedos round it: Training's
    // floors under the light cards 0.05 - 0.3). The lamps' light where the bake couldn't tell it is their fixtures'
    // (relit_lamp_models), made into L after.
    std::vector<float> shown(lamps.size(), 0.0F);
    for (std::size_t li = 0; li < lamps.size(); ++li) {
        core::at(shown, li) = core::at(lamps, li).solved ? 1.0F : 0.0F;
    }
    relit_lamp_light(meshes, light, links, lamps, shown);
}

std::vector<RelitLampEvidence> relit_lamp_evidence(std::span<const RelitMesh> meshes,
                                                    std::span<const RelitVertices> light, const RelitLampLinks& links,
                                                    std::span<const RelitLamp> lamps, const RelitModel& model,
                                                    std::span<const RelitLampTold> told, LampEvidenceReport* report)
{
    std::vector<RelitLampEvidence> out(lamps.size());
    LampEvidenceReport own_report;
    LampEvidenceReport& counted = report != nullptr ? *report : own_report;
    counted = {};
    if (!model.valid || lamps.empty()) {
        return out;
    }
    // (the model's direct light: its sun and sky. Its bounce is light the level's own sources sent - reflected, it carries
    // their colour: where lamps light a surface their share of the light there takes the bounce with it, as the bake's
    // colour shows it. A hall lit only by lamps - Training's, a sunless bake - has its lamps' light mostly in the fit's
    // bounce term, which left their own levels under the noise and no evidence)
    RelitModel direct = model;
    direct.lamps = {};
    direct.bounce = {};
    direct.floor = {};
    const float tint = model.level_tint > 0.0F ? model.level_tint : 1.0F;
    // which lamps the bake can hold the light of: on at its time (the game's switch, its own photocell), not a surface
    // of another lighting state, not an unconfirmed candidate
    const auto verdict_of = [&told](std::size_t li) {
        return li < told.size() ? core::at(told, li) : RelitLampTold::kNoEdges;
    };
    std::vector<uint8_t> in_bake(lamps.size(), 0);
    std::vector<double> level(lamps.size(), 0.0); // (each lamp's light in the bake's colours, luma x its link weight)
    for (std::size_t li = 0; li < lamps.size(); ++li) {
        const RelitLamp& lamp = core::at(lamps, li);
        const RelitLampTold verdict = verdict_of(li);
        const bool unseen = (lamp.game_light != 0U && !(lamp.game_on > 0.0F)) || lamp.other_state;
        const bool lit = !unseen && verdict != RelitLampTold::kOffInBake && (lamp.solved || !unconfirmed_candidate(lamp));
        core::at(in_bake, li) = lit ? 1 : 0;
        if (lit && lamp.solved) {
            core::at(level, li) = static_cast<double>(luma(lamp.light));
        }
    }
    struct Seen {
        Rgbf hue{};        // the bake's colour over its luma
        Rgbf model_part{}; // the model's light's share of it, in its own hue (share x hue)
        float weight = 0.0F;
        float target = 0.0F; // (the lamps' luma there the level's light leaves: the bake's over the tint, less the model's)
        Rgbf left{};         // (... and that light's colour, each channel at least 0: a pool's)
        uint32_t first = 0;  // (its lamps in `terms`)
        uint32_t count = 0;
    };
    struct Term {
        uint32_t lamp = 0;
        float weight = 0.0F; // its link's
        float share = 0.0F;  // its share of the light there (set once the levels are known)
    };
    std::vector<Seen> seen;
    std::vector<Term> terms;
    const std::size_t count = std::min({meshes.size(), light.size(), links.size()});
    for (std::size_t mi = 0; mi < count; ++mi) {
        const RelitMesh& mesh = core::at(meshes, mi);
        const RelitVertices& vertices = core::at(light, mi);
        const std::size_t vertex_count = std::min(vertices.size(), mesh.colours.size());
        for (std::size_t vi = 0; vi < vertex_count; ++vi) {
            const RelitVertex& vertex = core::at(vertices, vi);
            const uint32_t argb = core::at(mesh.colours, vi);
            if (!vertex.used || !relit_baked_vertex(mesh, vi) || relit_clamped_colour(argb)) {
                continue; // (a colour at the bake's clamp has lost its hue)
            }
            const Rgbf colour = colour_light(argb);
            const float shown = luma(colour);
            if (shown < kBlackLight) {
                continue;
            }
            Seen at;
            at.first = static_cast<uint32_t>(terms.size());
            for (const RelitLampLink& link : links_of(links, mi, static_cast<uint32_t>(vi))) {
                if (link.lamp < lamps.size() && core::at(in_bake, link.lamp) != 0 && link.weight > 0.0F) {
                    terms.push_back({.lamp = link.lamp, .weight = link.weight});
                }
            }
            at.count = static_cast<uint32_t>(terms.size()) - at.first;
            if (at.count == 0) {
                continue;
            }
            const Rgbf model_there = model_light(direct, direct.sun, vertex, direct.toward);
            const float model_luma = std::max(luma(model_there), 0.0F);
            at.hue = scaled(colour, 1.0F / shown);
            at.model_part = model_luma > 0.0F ? model_there : Rgbf{}; // (its light: over the whole once that is known)
            at.weight = shown; // (a bright colour's hue is told to more of its bytes' steps)
            at.target = (shown / tint) - model_luma;
            for (std::size_t ch = 0; ch < 3; ++ch) {
                core::at(at.left, ch) = std::max(0.0F, (core::at(colour, ch) / tint) - core::at(model_there, ch));
            }
            seen.push_back(at);
        }
    }
    // (1) each lamp lit in the bake: its light's level (luma) where it shines, the bounce it sends with it - the bake's
    // colour over the level's tint less the model's sun and sky, by non-negative least squares over the vertices
    // (projected Gauss-Seidel; a lamp its edges told starts at its solve - the edges told its own light, not the light it
    // bounces - and one they didn't at none)
    std::vector<std::vector<uint32_t>> lamp_terms(lamps.size()); // (each lamp's terms: seen index, term index)
    std::vector<std::vector<uint32_t>> lamp_seen(lamps.size());
    for (uint32_t si = 0; si < seen.size(); ++si) {
        const Seen& at = core::at(seen, si);
        for (uint32_t k = 0; k < at.count; ++k) {
            const Term& term = core::at(terms, at.first + k);
            core::at(lamp_terms, term.lamp).push_back(at.first + k);
            core::at(lamp_seen, term.lamp).push_back(si);
        }
    }
    {
        std::vector<double> left(seen.size(), 0.0); // (the target less every lamp's light at its level)
        for (std::size_t si = 0; si < seen.size(); ++si) {
            const Seen& at = core::at(seen, si);
            double lamps_there = 0.0;
            for (uint32_t k = 0; k < at.count; ++k) {
                const Term& term = core::at(terms, at.first + k);
                lamps_there += static_cast<double>(term.weight) * core::at(level, term.lamp);
            }
            core::at(left, si) = static_cast<double>(at.target) - lamps_there;
        }
        for (int sweep = 0; sweep < kLampEvidenceSweeps; ++sweep) {
            for (std::size_t li = 0; li < lamps.size(); ++li) {
                if (core::at(in_bake, li) == 0) {
                    continue;
                }
                double numerator = 0.0;
                double denominator = 0.0;
                const std::vector<uint32_t>& mine = core::at(lamp_terms, li);
                const std::vector<uint32_t>& where = core::at(lamp_seen, li);
                const double was = core::at(level, li);
                for (std::size_t k = 0; k < mine.size(); ++k) {
                    const double w = core::at(terms, core::at(mine, k)).weight;
                    numerator += w * (core::at(left, core::at(where, k)) + (w * was));
                    denominator += w * w;
                }
                const double now = denominator > 0.0 ? std::max(0.0, numerator / denominator) : 0.0;
                for (std::size_t k = 0; k < mine.size(); ++k) {
                    const double w = core::at(terms, core::at(mine, k)).weight;
                    core::at(left, core::at(where, k)) -= w * (now - was);
                }
                core::at(level, li) = now;
            }
        }
    }
    // (2) each source's share of the light at each vertex: the model's and each lamp's light there over their sum
    for (Seen& at : seen) {
        double whole = static_cast<double>(luma(at.model_part));
        for (uint32_t k = 0; k < at.count; ++k) {
            const Term& term = core::at(terms, at.first + k);
            whole += static_cast<double>(term.weight) * core::at(level, term.lamp);
        }
        if (!(whole > 0.0)) {
            at.weight = 0.0F;
            continue;
        }
        at.model_part = scaled(at.model_part, static_cast<float>(1.0 / whole)); // (share x hue)
        for (uint32_t k = 0; k < at.count; ++k) {
            Term& term = core::at(terms, at.first + k);
            term.share = static_cast<float>(static_cast<double>(term.weight) * core::at(level, term.lamp) / whole);
        }
    }
    // (3) the hues: a vertex's colour over its luma is the share-weighted mix of its lights' hues (each light's colour
    // over its luma - the surface's tint, a scale, divides out), so the lamps' hues are the least-squares solution of
    // those mixes over every vertex, each weighted by its luma - one system for the level, the lamps that overlap
    // separated by where each is more or less of the light (projected Gauss-Seidel, every channel at once)
    std::vector<Rgbf> hue(lamps.size(), Rgbf{1.0F, 1.0F, 1.0F});
    std::vector<Rgbf> residual(seen.size());
    for (std::size_t si = 0; si < seen.size(); ++si) {
        const Seen& at = core::at(seen, si);
        Rgbf r = minus(at.hue, at.model_part);
        for (uint32_t k = 0; k < at.count; ++k) {
            const Term& term = core::at(terms, at.first + k);
            r = minus(r, scaled(core::at(hue, term.lamp), term.share));
        }
        core::at(residual, si) = r;
    }
    std::vector<double> strength(lamps.size(), 0.0); // (sum of its shares: the vertices' worth it is all the light at)
    for (std::size_t li = 0; li < lamps.size(); ++li) {
        const std::vector<uint32_t>& mine = core::at(lamp_terms, li);
        const std::vector<uint32_t>& where = core::at(lamp_seen, li);
        for (std::size_t k = 0; k < mine.size(); ++k) {
            if (core::at(seen, core::at(where, k)).weight > 0.0F) {
                core::at(strength, li) += core::at(terms, core::at(mine, k)).share;
            }
        }
    }
    for (int sweep = 0; sweep < kLampEvidenceSweeps; ++sweep) {
        for (std::size_t li = 0; li < lamps.size(); ++li) {
            if (core::at(strength, li) < static_cast<double>(kLampEvidenceVertices)) {
                continue;
            }
            const std::vector<uint32_t>& mine = core::at(lamp_terms, li);
            const std::vector<uint32_t>& where = core::at(lamp_seen, li);
            const Rgbf was = core::at(hue, li);
            std::array<double, 3> numerator{};
            double denominator = 0.0;
            for (std::size_t k = 0; k < mine.size(); ++k) {
                const Seen& at = core::at(seen, core::at(where, k));
                const double s = core::at(terms, core::at(mine, k)).share;
                const double w = at.weight;
                const Rgbf& r = core::at(residual, core::at(where, k));
                for (std::size_t ch = 0; ch < 3; ++ch) {
                    core::at(numerator, ch) +=
                        w * s * (static_cast<double>(core::at(r, ch)) + (s * static_cast<double>(core::at(was, ch))));
                }
                denominator += w * s * s;
            }
            if (!(denominator > 0.0)) {
                continue;
            }
            Rgbf now{};
            for (std::size_t ch = 0; ch < 3; ++ch) {
                core::at(now, ch) = static_cast<float>(std::max(0.0, core::at(numerator, ch) / denominator));
            }
            for (std::size_t k = 0; k < mine.size(); ++k) {
                const float s = core::at(terms, core::at(mine, k)).share;
                Rgbf& r = core::at(residual, core::at(where, k));
                r = minus(r, scaled(minus(now, was), s));
            }
            core::at(hue, li) = now;
        }
    }
    for (std::size_t li = 0; li < lamps.size(); ++li) {
        const bool evident = core::at(strength, li) >= static_cast<double>(kLampEvidenceVertices) &&
                             luma(core::at(hue, li)) > 0.0F;
        if (evident) {
            core::at(out, li) = {.hue = core::at(hue, li), .vertices = static_cast<float>(core::at(strength, li))};
            ++counted.told;
            continue;
        }
        if (core::at(in_bake, li) == 0) {
            ++counted.not_in_bake;
            continue;
        }
        // (4) lit in the bake, but its share of the light nowhere enough to tell its hue from its neighbours' (the level
        // solve gave its pool's light to them): its pool's light as the bake shows it - what is left of the bake's colour
        // after the model's sun and sky, weighted by where it would shine (its links' geometry)
        const std::vector<uint32_t>& mine = core::at(lamp_terms, li);
        const std::vector<uint32_t>& where = core::at(lamp_seen, li);
        Rgbf pool{};
        for (std::size_t k = 0; k < mine.size(); ++k) {
            pool = plus(pool, scaled(core::at(seen, core::at(where, k)).left, core::at(terms, core::at(mine, k)).weight));
        }
        if (mine.size() >= static_cast<std::size_t>(kLampEvidenceVertices) && luma(pool) > 0.0F) {
            core::at(out, li) = {.hue = scaled(pool, 1.0F / luma(pool)), .vertices = kLampEvidenceVertices};
            ++counted.by_pool;
        } else {
            ++counted.too_little;
        }
    }
    counted.vertices = seen.size();
    return out;
}

bool pool_card_lamp(const RelitLamp& lamp)
{
    return lamp.kind == EmitterKind::kGlow && lamp.shape == EmitterShape::kPanel && y_of(lamp.axis) >= kFlatUpShare &&
           lamp.core > 0.0F;
}

bool unconfirmed_candidate(const RelitLamp& lamp)
{
    return candidate_kind(lamp.kind) && !lamp.marked && !lamp.drawn_lit;
}

bool painted_surface(const RelitLamp& lamp)
{
    return lamp.kind == EmitterKind::kTextured && !lamp.unshaded && lamp.pools.empty();
}

namespace {
Vec3 mesh_centre(const RelitMesh& mesh)
{
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    for (const Vec3& at : mesh.positions) {
        x += static_cast<double>(x_of(at));
        y += static_cast<double>(y_of(at));
        z += static_cast<double>(z_of(at));
    }
    const double count = static_cast<double>(std::max<std::size_t>(mesh.positions.size(), 1));
    return {static_cast<float>(x / count), static_cast<float>(y / count), static_cast<float>(z / count)};
}
} // namespace

Vec3 relit_twin_direction(const TwinTransform& turn, const Vec3& direction)
{
    return {(turn.cos_turn * x_of(direction)) - (turn.sin_turn * z_of(direction)), y_of(direction),
            (turn.sin_turn * x_of(direction)) + (turn.cos_turn * z_of(direction))};
}

Vec3 relit_twin_point(const TwinTransform& turn, const Vec3& point)
{
    const Vec3 turned = relit_twin_direction(turn, minus(point, turn.from_centre));
    return {x_of(turn.to_centre) + x_of(turned), y_of(turn.to_centre) + y_of(turned), z_of(turn.to_centre) + z_of(turned)};
}

bool relit_twin_transform(const RelitMesh& from, const RelitMesh& to, TwinTransform* out)
{
    if (from.positions.empty() || from.positions.size() != to.positions.size() || from.triangles != to.triangles ||
        from.colours != to.colours) {
        return false;
    }
    TwinTransform turn{.from_centre = mesh_centre(from), .to_centre = mesh_centre(to)};
    // the turn about the vertical: from the vertex furthest from the centre across (any other agrees or it is no copy)
    std::size_t far = 0;
    float far_across = -1.0F;
    for (std::size_t vi = 0; vi < from.positions.size(); ++vi) {
        const Vec3 d = minus(core::at(from.positions, vi), turn.from_centre);
        const float across = (x_of(d) * x_of(d)) + (z_of(d) * z_of(d));
        if (across > far_across) {
            far_across = across;
            far = vi;
        }
    }
    if (far_across > kTwinTolerance * kTwinTolerance) {
        const Vec3 a = minus(core::at(from.positions, far), turn.from_centre);
        const Vec3 b = minus(core::at(to.positions, far), turn.to_centre);
        const float angle = std::atan2(z_of(b), x_of(b)) - std::atan2(z_of(a), x_of(a));
        turn.cos_turn = std::cos(angle);
        turn.sin_turn = std::sin(angle);
    }
    for (std::size_t vi = 0; vi < from.positions.size(); ++vi) {
        const Vec3 apart = minus(relit_twin_point(turn, core::at(from.positions, vi)), core::at(to.positions, vi));
        if (dot(apart, apart) > kTwinTolerance * kTwinTolerance) {
            return false;
        }
    }
    *out = turn;
    return true;
}

std::vector<uint32_t> relit_twin_classes(std::span<const RelitMesh> meshes, std::span<const uint64_t> looks,
                                         std::vector<TwinTransform>* turns)
{
    std::vector<uint32_t> classes(meshes.size(), kNoTwin);
    if (turns != nullptr) {
        turns->assign(meshes.size(), TwinTransform{});
    }
    // (the candidates for one class: the same look, vertex and triangle counts and colours - hashed)
    std::unordered_map<uint64_t, std::vector<std::size_t>> buckets;
    for (std::size_t mi = 0; mi < meshes.size() && mi < looks.size(); ++mi) {
        const RelitMesh& mesh = core::at(meshes, mi);
        if (core::at(looks, mi) == 0 || mesh.positions.empty()) {
            continue;
        }
        uint64_t key = core::at(looks, mi);
        const auto mix = [&key](uint64_t value) { key = (key ^ value) * 0x100000001B3ULL; };
        mix(mesh.positions.size());
        mix(mesh.triangles.size());
        for (const uint32_t colour : mesh.colours) {
            mix(colour);
        }
        buckets[key].push_back(mi);
    }
    // (in the meshes' order: the same classes whatever the hash map's)
    std::vector<std::vector<std::size_t>> ordered;
    ordered.reserve(buckets.size());
    for (auto& [key, members] : buckets) {
        if (members.size() > 1) {
            ordered.push_back(std::move(members));
        }
    }
    std::ranges::sort(ordered, {}, [](const std::vector<std::size_t>& members) { return members.front(); });
    uint32_t next = 0;
    for (const std::vector<std::size_t>& members : ordered) {
        std::vector<std::size_t> firsts; // (each class's first mesh in this bucket)
        std::vector<uint32_t> ids;
        for (const std::size_t mi : members) {
            bool placed = false;
            for (std::size_t c = 0; c < firsts.size() && !placed; ++c) {
                TwinTransform turn;
                if (relit_twin_transform(core::at(meshes, core::at(firsts, c)), core::at(meshes, mi), &turn)) {
                    core::at(classes, mi) = core::at(ids, c);
                    if (turns != nullptr) {
                        core::at(*turns, mi) = turn;
                    }
                    placed = true;
                }
            }
            if (!placed) {
                firsts.push_back(mi);
                ids.push_back(next++);
                core::at(classes, mi) = ids.back();
                if (turns != nullptr) {
                    const Vec3 centre = mesh_centre(core::at(meshes, mi));
                    core::at(*turns, mi) = {.from_centre = centre, .to_centre = centre};
                }
            }
        }
    }
    // (a class of one is no twin)
    std::vector<uint32_t> count(next, 0);
    for (const uint32_t c : classes) {
        if (c != kNoTwin) {
            ++core::at(count, c);
        }
    }
    for (uint32_t& c : classes) {
        if (c != kNoTwin && core::at(count, c) < 2) {
            c = kNoTwin;
        }
    }
    return classes;
}

FixtureOwners relit_fixture_owners(std::vector<RelitLamp>* lamps, const PlayBounds& bounds,
                                   std::span<const RelitMesh> meshes, std::span<const uint8_t> cards, RayTracing& tracer)
{
    FixtureOwners result;
    std::vector<RelitLamp>& list = *lamps;
    std::vector<uint8_t> leaves(list.size(), 0);
    // 1. the backdrops: outside the playable bounds
    if (bounds.known) {
        for (std::size_t li = 0; li < list.size(); ++li) {
            const Vec3& at = core::at(list, li).position;
            const bool inside = x_of(at) >= x_of(bounds.low) && x_of(at) <= x_of(bounds.high) && y_of(at) >= y_of(bounds.low) &&
                                y_of(at) <= y_of(bounds.high) && z_of(at) >= z_of(bounds.low) && z_of(at) <= z_of(bounds.high);
            const float reach = core::at(list, li).reach;
            const bool reaches = bounds.faces.empty() || std::ranges::any_of(bounds.faces, [&](const std::array<float, 6>& box) {
                float apart = 0.0F;
                for (std::size_t k = 0; k < 3; ++k) {
                    const float below = core::at(box, k) - core::at(at, k);
                    const float above = core::at(at, k) - core::at(box, k + 3);
                    const float gap = std::max({below, above, 0.0F});
                    apart += gap * gap;
                }
                return apart <= reach * reach;
            });
            if (!inside || !reaches) {
                core::at(leaves, li) = 1;
                ++result.backdrops;
            }
        }
    }
    // the fixtures a card may be drawn round: the glowing candidates within the bounds
    std::vector<std::size_t> fixtures;
    for (std::size_t li = 0; li < list.size(); ++li) {
        if (core::at(leaves, li) == 0 && candidate_kind(core::at(list, li).kind)) {
            fixtures.push_back(li);
        }
    }
    // (round LAMPS3) a fixture's nearest point to a place: a line's along its length (a troffer row's tubes run past a
    // pool or a card at its end - its middle may be far outside the card's extent or the pool's cone), else its centre
    const auto nearest_point = [](const RelitLamp& fixture, const Vec3& from) {
        if (fixture.shape != EmitterShape::kLine || !(fixture.half_length > 0.0F)) {
            return fixture.position;
        }
        const float along = std::clamp(dot(minus(from, fixture.position), fixture.axis), -fixture.half_length,
                                       fixture.half_length);
        return plus(fixture.position, scaled(fixture.axis, along));
    };
    // (round LAMPS3 - rule 2: all the evidence of one light on its fixture) a pool card is its fixture's light on one
    // patch of floor: the pools under one fixture add (pools); any other card is the light seen at the lamp - its glare,
    // the same light again: the largest (glare), never added
    const auto mark = [&](std::size_t fixture, const RelitLamp& card) {
        RelitLamp& lamp = core::at(list, fixture);
        result.fixtures_marked += lamp.marked ? 0 : 1;
        lamp.marked = true;
        if (pool_card_lamp(card)) {
            lamp.pools.push_back(card.card_area);
            lamp.pools.insert(lamp.pools.end(), card.pools.begin(), card.pools.end());
        } else {
            lamp.glare = std::max({lamp.glare, card.card_area, card.glare});
        }
        lamp.reach = std::max(lamp.reach, card.reach);
        if (luma(card.light) > 0.0F && saturated_colour(card.light) && !saturated_colour(lamp.light)) {
            lamp.light = scaled(card.light, luma(lamp.light) / luma(card.light)); // (a neon's or a sign's glow: its colour)
        }
    };
    // 2a. the pool cards: the fixture in their cone most nearly straight over them that sees the pool
    const auto least_up = static_cast<float>(std::cos(kPoolConeDegrees * kRadiansPerDegree));
    struct Sight {
        std::size_t card = 0;
        std::size_t fixture = 0;
        float up = 0.0F; // (the cosine of its tilt from the vertical)
        std::size_t ray = 0;
    };
    std::vector<Sight> sights;
    std::vector<ProbeRequest> rays;
    for (std::size_t li = 0; li < list.size(); ++li) {
        const RelitLamp& card = core::at(list, li);
        if (core::at(leaves, li) != 0 || !pool_card_lamp(card)) {
            continue;
        }
        ++result.pool_cards;
        // (the card's own plane: emitter_of lifted the lamp by its core)
        const Vec3 origin = plus(minus(card.position, Vec3{0.0F, card.core, 0.0F}), Vec3{0.0F, kRelitOffset, 0.0F});
        for (const std::size_t fi : fixtures) {
            const RelitLamp& fixture = core::at(list, fi);
            const Vec3 to = minus(nearest_point(fixture, origin), origin);
            const float distance = std::sqrt(dot(to, to));
            if (!(distance > 0.0F) || y_of(to) < kPoolLeastMount || y_of(to) < least_up * distance) {
                continue;
            }
            sights.push_back({.card = li, .fixture = fi, .up = y_of(to) / distance, .ray = rays.size()});
            rays.push_back({.origin = origin,
                            .direction = scaled(to, 1.0F / distance),
                            .max_distance = std::max(distance - std::max(fixture.size, kRelitOffset), kRelitOffset),
                            .cull_mask = kRelitWorldMask,
                            .cutouts = false});
        }
    }
    std::vector<ProbeResult> answers;
    if (!rays.empty()) {
        tracer.probe_many(rays, &answers);
    }
    std::vector<uint8_t> on_fitting(list.size(), 0); // (a pool card put on the fitting over it)
    // the fittings the original drew lit (every corner at full brightness - lit_fitting_triangles' rule), not a card's,
    // their luminous faces facing down (a fitting lights what is under it; a face up at full brightness is as likely the
    // bake's sunlight at its clamp): their triangles' middles
    // (round LAMPS3 - drawn-lit is evidence, not a gate) every face toward the floor, with how bright the original drew
    // it (its corners' darkest brightest byte): a pool's fitting is the one drawn lit (full-bright) most nearly straight
    // over it
    struct Face {
        Vec3 middle{};
        uint32_t bright = 0;
    };
    std::vector<Face> lit;
    const float facing = relit_facing(meshes);
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        const RelitMesh& mesh = core::at(meshes, mi);
        if ((mi < cards.size() && core::at(cards, mi) != 0) || mesh.colours.size() < mesh.positions.size()) {
            continue;
        }
        const auto bright_of = [&mesh](uint32_t vertex) {
            const uint32_t colour = core::at(mesh.colours, vertex);
            return std::max({colour & 0xFFU, (colour >> 8U) & 0xFFU, (colour >> 16U) & 0xFFU});
        };
        for (const auto& [one, two, three] : mesh.triangles) {
            if (one >= mesh.positions.size() || two >= mesh.positions.size() || three >= mesh.positions.size()) {
                continue;
            }
            const Vec3 n = cross(minus(core::at(mesh.positions, two), core::at(mesh.positions, one)),
                                 minus(core::at(mesh.positions, three), core::at(mesh.positions, one)));
            const float length = std::sqrt(dot(n, n));
            const float down = -facing * y_of(n);
            if (length > 0.0F && (down >= kVerticalPanel * length || (mesh.two_sided && std::abs(down) >= kVerticalPanel * length))) {
                lit.push_back({.middle = scaled(plus(plus(core::at(mesh.positions, one), core::at(mesh.positions, two)),
                                                     core::at(mesh.positions, three)),
                                                1.0F / 3.0F),
                               .bright = std::min({bright_of(one), bright_of(two), bright_of(three)})});
            }
        }
    }
    if (answers.size() == rays.size()) {
        std::vector<std::pair<std::size_t, float>> best(list.size(), {list.size(), -1.0F}); // (per card)
        for (std::size_t k = 0; k < sights.size(); ++k) {
            const Sight& sight = core::at(sights, k);
            auto& [fixture, up] = core::at(best, sight.card);
            if (!core::at(answers, sight.ray).hit && sight.up > up) {
                fixture = sight.fixture;
                up = sight.up;
            }
        }
        // (a ceiling fitting's luminous size - its kind's typical: lamp_fixtures.h - the luminous disc its head is
        // looked for within)
        const FixtureValues& panel = fixture_values(LampFixture::kPanel);
        constexpr float kSquareUnitsPerSquareMetre = 39.37F * 39.37F;
        const float fitting_core = emitter_core(
            static_cast<float>(static_cast<double>(panel.lumens) / (kPi * static_cast<double>(panel.luminance))) *
            kSquareUnitsPerSquareMetre);
        for (std::size_t li = 0; li < list.size(); ++li) {
            RelitLamp& card = core::at(list, li);
            if (core::at(leaves, li) != 0 || !pool_card_lamp(card)) {
                continue;
            }
            if (const std::size_t fixture = core::at(best, li).first; fixture < list.size()) {
                mark(fixture, card);
                ++result.pools_on_fixtures;
                core::at(leaves, li) = 1; // (the pool is the look of its fixture's light)
                continue;
            }
            // no glowing candidate over it: the fitting drawn lit most nearly straight over it within its cone, a
            // fitting's least height up (the nearer of two as straight) - the fitting the pool was drawn under; its head
            // is that fitting's lit geometry (relit_bake.cpp emitting_vertices). None: it lights nothing - no lamp hangs
            // in the air, and a fitting not drawn lit has nothing to emit from.
            const Vec3 origin = plus(minus(card.position, Vec3{0.0F, card.core, 0.0F}), Vec3{0.0F, kRelitOffset, 0.0F});
            float best_up = -1.0F;
            float best_distance = 0.0F;
            Vec3 fitting{};
            for (const Face& face : lit) {
                const Vec3 to = minus(face.middle, origin);
                const float distance = std::sqrt(dot(to, to));
                if (!(distance > 0.0F) || y_of(to) < kPoolLeastMount || y_of(to) < least_up * distance) {
                    continue;
                }
                if (face.bright < kFullBrightByte) {
                    continue; // (a fitting the original drew lit - round LAMPS3: the brightest face of a ceiling the
                              // original didn't draw lit was a ceiling patch, no fitting: a blob)
                }
                const float up = y_of(to) / distance;
                constexpr float kAsStraight = 1e-3F; // (two fittings as straight over it: the nearer)
                if (up > best_up + kAsStraight || (std::abs(up - best_up) <= kAsStraight && distance < best_distance)) {
                    best_up = up;
                    best_distance = distance;
                    fitting = face.middle;
                }
            }
            if (best_up <= 0.0F) {
                core::at(leaves, li) = 1;
                continue;
            }
            const Vec3 toward = scaled(minus(fitting, origin), 1.0F / best_distance);
            // (on the fitting's face, the rays' offset off it - the same flux from a fitting's luminous disc: a panel's
            // is 2 pi^2 I core^2, rt_light_list.h lamp_power)
            card.light = scaled(card.light, (card.core * card.core) / (fitting_core * fitting_core));
            card.core = fitting_core;
            card.position = minus(fitting, scaled(toward, kRelitOffset));
            card.size = kRelitOffset;
            const bool over = std::abs(y_of(toward)) >= kVerticalPanel;
            card.shape = over ? EmitterShape::kPanel : EmitterShape::kPoint;
            card.axis = over ? toward : Vec3{0.0F, 1.0F, 0.0F};
            card.on_fitting = true;
            card.pools.push_back(card.card_area); // (its own pool: the flux it brings to the fitting it shares)
            core::at(on_fitting, li) = 1;
            ++result.pools_on_surfaces;
        }
    }
    // 2b. every other card: the fixture nearest its centre within both their extents
    for (std::size_t li = 0; li < list.size(); ++li) {
        const RelitLamp& card = core::at(list, li);
        if (core::at(leaves, li) != 0 || card.kind != EmitterKind::kGlow || core::at(on_fitting, li) != 0) {
            continue;
        }
        ++result.cards;
        std::size_t nearest = list.size();
        float nearest_distance = 0.0F;
        for (const std::size_t fi : fixtures) {
            const RelitLamp& fixture = core::at(list, fi);
            const Vec3 apart = minus(nearest_point(fixture, card.position), card.position);
            const float distance = std::sqrt(dot(apart, apart));
            const float reach = card.core + card.half_length + fixture.core;
            if (distance <= reach && (nearest == list.size() || distance < nearest_distance)) {
                nearest = fi;
                nearest_distance = distance;
            }
        }
        if (nearest < list.size()) {
            mark(nearest, card);
            core::at(leaves, li) = 1;
            ++result.cards_on_fixtures;
        }
    }
    result.moved_to.resize(list.size());
    std::size_t kept = 0;
    for (std::size_t li = 0; li < list.size(); ++li) {
        if (core::at(leaves, li) == 0U) {
            core::at(result.moved_to, li) = static_cast<uint32_t>(kept);
            core::at(list, kept++) = core::at(list, li);
        } else {
            core::at(result.moved_to, li) = kNoEmitter;
        }
    }
    list.resize(kept);
    // 3. the light nodes: each on the nearest glowing fixture within its reach, else where it was authored
    for (const RelitLamp& lamp : list) {
        result.nodes += lamp.kind == EmitterKind::kPoint && lamp.game_light != 0U ? 1 : 0;
    }
    std::vector<uint32_t> adopted_to;
    result.nodes_on_fixtures = relit_adopt_game_lights(lamps, &adopted_to);
    for (uint32_t& to : result.moved_to) {
        to = to < adopted_to.size() ? core::at(adopted_to, to) : kNoEmitter;
    }
    // ... and a light no candidate took: the nearest fitting drawn lit within its reach - it is put on it (its head that
    // fitting's lit geometry), its authored place kept should that show nothing.
    // (Round LAMPS4) Only a light on when the original was baked: drawn lit is the light's evidence only where the light
    // was on (relit_adopt_game_lights' rule for its candidates) - a night's light in a daylight bake finds the day's
    // full-bright faces, not its lamp: Barcelona's shop-front frame bars (white, facing down) took its street-light nodes
    // and glowed white with their 3 400 lm on 0.15 - 0.3 m^2. It stays at its authored place.
    for (RelitLamp& node : list) {
        if (node.kind != EmitterKind::kPoint || node.game_light == 0U || !(node.game_on > 0.0F)) {
            continue;
        }
        float nearest = node.reach;
        const Vec3* fitting = nullptr;
        for (const Face& face : lit) {
            if (face.bright < kFullBrightByte) {
                continue; // (a node is put on a fitting drawn lit only: its own place is authored)
            }
            const Vec3& at = face.middle;
            const Vec3 apart = minus(at, node.position);
            const float distance = std::sqrt(dot(apart, apart));
            if (distance <= nearest) {
                nearest = distance;
                fitting = &at;
            }
        }
        if (fitting != nullptr) {
            node.node_at = node.position;
            node.position = minus(*fitting, Vec3{0.0F, kRelitOffset, 0.0F}); // (just under its face)
            node.on_fitting = true;
            ++result.nodes_on_fittings;
        }
    }
    return result;
}

void relit_to_unit(RelitModel* model, std::span<RelitVertices> light, std::span<RelitLamp> lamps)
{
    // (per channel: the balance holds in each - the fit's per-channel scales, its tints' medians 1, put right too)
    Rgbf scale{};
    for (std::size_t ch = 0; ch < 3; ++ch) {
        const float coefficient = core::at(model->bounce, ch);
        core::at(scale, ch) = std::isfinite(coefficient) && coefficient > 0.0F ? coefficient : 1.0F;
    }
    for (RelitVertices& vertices : light) {
        for (RelitVertex& vertex : vertices) {
            for (std::size_t ch = 0; ch < 3; ++ch) {
                core::at(vertex.tint, ch) =
                    std::clamp(core::at(vertex.tint, ch) * core::at(scale, ch), 0.0F, kRelitMaxTint);
                core::at(vertex.lamp, ch) /= core::at(scale, ch);
            }
        }
    }
    for (std::size_t ch = 0; ch < 3; ++ch) {
        for (RelitLamp& lamp : lamps) {
            if (lamp.solved) {
                core::at(lamp.light, ch) /= core::at(scale, ch);
            }
        }
        core::at(model->sun, ch) /= core::at(scale, ch);
        core::at(model->sky, ch) /= core::at(scale, ch);
    }
    model->bounce = {1.0F, 1.0F, 1.0F};
    model->lamps = {1.0F, 1.0F, 1.0F};
    model->albedo_scale = luma(scale);
    // (round bounce unit 2) the bake's floor, out of the tints already: reported in the unit, then gone - nothing in the
    // world sends it
    Rgbf floor_unit{};
    for (std::size_t ch = 0; ch < 3; ++ch) {
        core::at(floor_unit, ch) = core::at(model->floor, ch) / core::at(scale, ch);
    }
    model->floor_unit = luma(floor_unit);
    model->floor = {};
}

void relit_lamp_photometry(RelitLamp* lamp, double unit_lux)
{
    constexpr double kMetresPerUnit = 1.0 / 39.37; // (the world's units are inches)
    constexpr double kPiD = 3.14159265358979323846;
    const double radius = static_cast<double>(lamp->core) * kMetresPerUnit;
    const double y = (0.2126 * static_cast<double>(std::get<0>(lamp->light))) +
                     (0.7152 * static_cast<double>(std::get<1>(lamp->light))) +
                     (0.0722 * static_cast<double>(std::get<2>(lamp->light)));
    // the light right at it (lux) over its core's area: E = I r^2 / (r^2 + d^2) -> I r^2 far off
    double candela = y * unit_lux * radius * radius;
    double lumens = 4.0 * kPiD * candela; // a sphere
    if (lamp->shape == EmitterShape::kPanel) {
        lumens = 2.0 * kPiD * candela; // two Lambertian sides
    } else if (lamp->shape == EmitterShape::kLine) {
        // a line: E -> I core h / d^2 far off, broadside; a Lambertian cylinder sends pi^2 x that
        candela = y * unit_lux * radius * static_cast<double>(lamp->half_length) * kMetresPerUnit;
        lumens = kPiD * kPiD * candela;
    }
    lamp->candela = static_cast<float>(candela);
    lamp->lumens = static_cast<float>(lumens);
    // the colour temperature: linear sRGB -> XYZ -> xy, McCamy's cubic (meaningful from about 2000 to 12500 K)
    const double r = std::get<0>(lamp->light);
    const double g = std::get<1>(lamp->light);
    const double b = std::get<2>(lamp->light);
    const double big_x = (0.4124 * r) + (0.3576 * g) + (0.1805 * b);
    const double big_y = (0.2126 * r) + (0.7152 * g) + (0.0722 * b);
    const double big_z = (0.0193 * r) + (0.1192 * g) + (0.9505 * b);
    const double sum = big_x + big_y + big_z;
    lamp->kelvin = 0.0F;
    if (sum > 1e-9) {
        const double x = big_x / sum;
        const double yy = big_y / sum;
        const double slope = (x - 0.3320) / (0.1858 - yy);
        const double cct = (449.0 * slope * slope * slope) + (3525.0 * slope * slope) + (6823.3 * slope) + 5520.33;
        constexpr double kLeastKelvin = 1000.0;
        constexpr double kMostKelvin = 25000.0;
        lamp->kelvin = cct >= kLeastKelvin && cct <= kMostKelvin ? static_cast<float>(cct) : 0.0F;
    }
}

const char* relit_lamp_source_name(RelitLampSource source)
{
    switch (source) {
    case RelitLampSource::kNone:
        return "none";
    case RelitLampSource::kSolved:
        return "solved";
    case RelitLampSource::kModel:
        return "model";
    case RelitLampSource::kImplausible:
        return "implausible solve - model";
    case RelitLampSource::kOwnSurface:
        return "own surface";
    case RelitLampSource::kNotAFixture:
        return "not a fixture's size";
    case RelitLampSource::kGameLight:
        return "the game's light - model";
    case RelitLampSource::kJoined:
        return "joined to its fixture's lamp";
    case RelitLampSource::kTwin:
        return "an identical fixture's evidence";
    }
    return "?";
}

float relit_lamp_intensity_for(const RelitLamp& lamp, double lumens, double unit_lux)
{
    constexpr double kMetresPerUnit = 1.0 / 39.37; // (the world's units are inches)
    const double radius = static_cast<double>(lamp.core) * kMetresPerUnit;
    if (!(radius > 0.0) || !(unit_lux > 0.0) || !(lumens > 0.0)) {
        return 0.0F;
    }
    // (relit_lamp_photometry's sums, the other way: lumens -> candela -> the light right at it in the unit)
    if (lamp.shape == EmitterShape::kLine) {
        const double half = static_cast<double>(lamp.half_length) * kMetresPerUnit;
        const double candela = lumens / (kPi * kPi);
        return half > 0.0 ? static_cast<float>(candela / (unit_lux * radius * half)) : 0.0F;
    }
    const double candela = lumens / ((lamp.shape == EmitterShape::kPanel ? 2.0 : 4.0) * kPi);
    return static_cast<float>(candela / (unit_lux * radius * radius));
}

namespace {

Rgbf hue_of(const Rgbf& colour)
{
    // (the photometric luminance, Rec. 709 - relit_lamp_photometry's - not the Rec. 601 luma the fit uses)
    const float y = (0.2126F * std::get<0>(colour)) + (0.7152F * std::get<1>(colour)) + (0.0722F * std::get<2>(colour));
    return y > 0.0F ? scaled(colour, 1.0F / y) : Rgbf{1.0F, 1.0F, 1.0F};
}

// A colour's photometric luminance (Rec. 709 - hue_of's).
float luminance_of(const Rgbf& colour)
{
    return (0.2126F * std::get<0>(colour)) + (0.7152F * std::get<1>(colour)) + (0.0722F * std::get<2>(colour));
}

} // namespace

LampFixtures lamp_fixtures(const RelitLamp& lamp, LampFixture fixture, float area)
{
    const FixtureValues& values = fixture_values(fixture);
    LampFixtures out;
    if (!(area > 0.0F)) {
        return out;
    }
    constexpr double kMetresPerUnit = 1.0 / 39.37; // (the world's units are inches)
    if (lamp.shape == EmitterShape::kLine && lamp.half_length > 0.0F && values.most_width > 0.0F) {
        // a row of fittings: its luminous width a fitting's, any length
        const double length = 2.0 * static_cast<double>(lamp.half_length) * kMetresPerUnit;
        const double width = static_cast<double>(area) / length;
        out.sized = width >= static_cast<double>(values.least_width) && width <= static_cast<double>(values.most_width);
        out.count = std::max(1.0, std::ceil(length / static_cast<double>(values.most_length)));
        return out;
    }
    out.sized = area >= values.least_area && area <= values.most_area;
    return out;
}

namespace {
// (round relit-misses) Whether the artists marked a candidate as a lamp: a light card (a glow with a saturated core - a
// luminous area above none: a haze card is no lamp's) drawn at it - the card's centre within the candidate's own extent
// (its core, a line's half length) and the card's core.
bool glow_marks(std::span<const RelitLamp> lamps, std::span<const float> areas, const RelitLamp& candidate)
{
    for (std::size_t gi = 0; gi < lamps.size(); ++gi) {
        const RelitLamp& glow = core::at(lamps, gi);
        if (glow.kind != EmitterKind::kGlow || !(gi < areas.size() && core::at(areas, gi) > 0.0F)) {
            continue;
        }
        const Vec3 apart = minus(glow.position, candidate.position);
        const float reach = candidate.core + candidate.half_length + glow.core;
        if (dot(apart, apart) <= reach * reach) {
            return true;
        }
    }
    return false;
}
} // namespace

LampModelCounts relit_lamp_models(std::span<RelitLamp> lamps, std::span<const RelitLampTold> told,
                                  std::span<const float> areas, std::span<const Rgbf> own_colours, double unit_lux,
                                  std::span<const RelitLampEvidence> evidence)
{
    LampModelCounts counts;
    const auto verdict_of = [&told](std::size_t li) {
        return li < told.size() ? core::at(told, li) : RelitLampTold::kNoEdges;
    };
    const auto area_of = [&areas](std::size_t li) { return li < areas.size() ? core::at(areas, li) : 0.0F; };
    const auto fixture_for = [](const RelitLamp& lamp, const Rgbf& colour) {
        // (a point light - the level's own - by its colour and place as a point emitter)
        constexpr float kMetresPerUnit = 1.0F / 39.37F; // (the world's units are inches)
        return fixture_of({.shape = static_cast<uint8_t>(lamp.shape),
                           .axis = {x_of(lamp.axis), y_of(lamp.axis), z_of(lamp.axis)},
                           .colour = colour,
                           .indoors = lamp.switch_sky >= 0.5F * kLampAlwaysOn,
                           .mount = lamp.mount * kMetresPerUnit,
                           .pool = !lamp.pools.empty()});
    };
    // the art's lamp exposure, from the lamps the bake told (rt_relit.h kLeastExposureLamps)
    {
        std::vector<double> logs;
        for (std::size_t li = 0; li < lamps.size(); ++li) {
            const RelitLamp& lamp = core::at(lamps, li);
            if (verdict_of(li) != RelitLampTold::kSolved || !(luma(lamp.light) > 0.0F)) {
                continue;
            }
            RelitLamp measured = lamp;
            if (lamp.game_light != 0U && lamp.game_on > 0.0F) {
                measured.light = scaled(measured.light, 1.0F / lamp.game_on); // (round SL: at full brightness)
            }
            relit_lamp_photometry(&measured, unit_lux);
            const LampFixture fixture = fixture_for(lamp, lamp.light);
            const FixtureValues& values = fixture_values(fixture);
            const double typical = static_cast<double>(values.lumens) * lamp_fixtures(lamp, fixture, area_of(li)).count;
            if (measured.lumens > 0.0F && typical > 0.0) {
                logs.push_back(std::log(typical / static_cast<double>(measured.lumens)));
            }
        }
        counts.exposure_lamps = logs.size();
        if (logs.size() >= kLeastExposureLamps) {
            const auto middle = logs.begin() + static_cast<std::ptrdiff_t>(logs.size() / 2);
            std::ranges::nth_element(logs, middle);
            double centre = *middle;
            if (logs.size() % 2 == 0) {
                const double below = *std::max_element(logs.begin(), middle);
                centre = kHalf * (centre + below);
            }
            counts.exposure = std::exp(centre);
            std::ranges::sort(logs);
            counts.exposure_low = std::exp(core::at(logs, (logs.size() - 1) / 4));
            counts.exposure_high = std::exp(core::at(logs, ((logs.size() - 1) * 3) / 4));
        }
    }
    // (round U0b LIGHT COLOUR - rt_relit.h RelitLampEvidence) a lamp's colour, one rule for every lamp: a coloured light
    // (its authored colour off the Planckian locus - a sign's, a neon's, a coloured light node's) keeps its authored
    // colour; a white light is a black body's at its evidence's colour temperature (the bake's light where it shines),
    // without evidence at its authored colour's where the level defines the light (a point light, a light node), else at
    // its fixture's nominal - held to a white light's range. The colour's hue (Rec. 709 luminance 1) and where it came
    // from.
    enum class ColourFrom : uint8_t { kEvidence, kAuthored, kFixture, kColoured };
    struct LampColour {
        Rgbf hue{1.0F, 1.0F, 1.0F};
        ColourFrom from = ColourFrom::kFixture;
    };
    const auto colour_of = [&evidence](std::size_t li, const RelitLamp& lamp, const Rgbf& own, LampFixture fixture) {
        LampColour out;
        if (luma(own) > 0.0F && saturated_colour(own)) {
            out.hue = hue_of(own);
            out.from = ColourFrom::kColoured;
            return out;
        }
        float kelvin = 0.0F;
        if (li < evidence.size() && core::at(evidence, li).vertices >= kLampEvidenceVertices) {
            kelvin = colour_kelvin(core::at(evidence, li).hue);
            out.from = ColourFrom::kEvidence;
        }
        if (!(kelvin > 0.0F) && lamp.kind == EmitterKind::kPoint && luma(own) > 0.0F) {
            kelvin = colour_kelvin(own);
            out.from = ColourFrom::kAuthored;
        }
        if (!(kelvin > 0.0F)) {
            kelvin = fixture_values(fixture).kelvin;
            out.from = ColourFrom::kFixture;
        }
        out.hue = hue_of(blackbody_colour(std::clamp(kelvin, kWhiteLightLeastKelvin, kWhiteLightMostKelvin)));
        return out;
    };
    for (std::size_t li = 0; li < lamps.size(); ++li) {
        RelitLamp& lamp = core::at(lamps, li);
        const RelitLampTold verdict = verdict_of(li);
        const float area = area_of(li);
        const Rgbf own = li < own_colours.size() ? core::at(own_colours, li) : lamp.light;
        const bool indoors = lamp.switch_sky >= 0.5F * kLampAlwaysOn;
        const bool solved_lamp = verdict == RelitLampTold::kSolved; // (a glow, a candidate or a point light the bake told)
        if (solved_lamp && counts.exposure > 0.0) {
            lamp.light = scaled(lamp.light, static_cast<float>(counts.exposure)); // (in physical units)
        }
        if (solved_lamp && lamp.game_light != 0U && lamp.game_on > 0.0F) {
            // (round SL) one of the game's lights at its full brightness: the game dims it by its own brightness now
            // (rt_lights.h lamp_switch) - the bake saw it at game_on of that
            lamp.light = scaled(lamp.light, 1.0F / lamp.game_on);
        }
        relit_lamp_photometry(&lamp, unit_lux);
        // (its kind told by its colour too - a sodium street light's from a white one's: round U0b, the bake's evidence of
        // its light where it has some, else its solve's or its own)
        const bool evident = li < evidence.size() && core::at(evidence, li).vertices >= kLampEvidenceVertices &&
                             !saturated_colour(own);
        const Rgbf evidence_colour = evident                                    ? core::at(evidence, li).hue
                                     : lamp.solved && luma(lamp.light) > 0.0F ? lamp.light
                                                                              : own;
        const LampFixture fixture = fixture_for(lamp, evidence_colour);
        const FixtureValues& values = fixture_values(fixture);
        const LampFixtures fixtures = lamp_fixtures(lamp, fixture, area);
        lamp.fixture = static_cast<uint8_t>(fixture);
        lamp.area = area;
        RelitLampSource source = RelitLampSource::kNone;
        bool model = false;
        bool typical = false; // (no luminous area of a fixture's: its kind's typical fixture's flux)
        bool glow_row = false; // (round EMIT: a row drawn as a light card - below)
        bool by_reach = false; // (round SL: one of the game's lights with no surface - its flux from its own reach)
        const bool candidate = unconfirmed_candidate(lamp);
        // (its flux against its kind's range - x its fittings' count for a row)
        const bool flux_out = static_cast<double>(lamp.lumens) < static_cast<double>(values.least_lumens) ||
                              static_cast<double>(lamp.lumens) > static_cast<double>(values.most_lumens) * fixtures.count;
        // (round LAMPS2 - rule 2: only truly lit signs and windows emit) A sign or window drawn in a texture is lit only
        // where the original drew it unshaded (RelitLamp::unshaded - every triangle at full brightness: its own light,
        // as a backlit sign, a neon or a lit window is drawn); one the bake shaded like the wall round it is a printed
        // poster, a decal or a picture of a window - paint, whatever its bright texels or the bake's light near it say.
        // Its misses: a lit sign the artists shaded by hand, a poster drawn full-bright; a scene light (engine/gfx/
        // scene_lights.cpp) adding enough to a poster's vertices to reach full brightness.
        // (Round LAMPS3) A pool of light drawn under it is no poster's: a pool card it took (RelitLamp::pools) says it
        // lights the floor (fixture_of: a luminaire, then).
        // (Round LAMPS5 - painted_surface) For every fixture a texture can draw, not signs alone: a tube, a panel or a
        // bulb drawn in a shaded texture is paint too, whatever the bake solved round it (Training's half pipe stripes,
        // told by the pendant's light falling on them) or a card drawn near it.
        const bool painted = painted_surface(lamp);
        if (painted) {
            source = RelitLampSource::kNotAFixture;
            lamp.light = {};
        } else if (solved_lamp) {
            // told by the bake: its flux in physical units by the art's exposure, plausible within its kind's flux (x its
            // fittings for a row); else (or no exposure told) a failed measurement: the model, not a clamp. Its flux is
            // what the bake measured - not its luminous area's: a lamp's lamp texels or a card's saturated core are the
            // drawn lamp with its housing, diffuser or glare round it (nj's textured panels 0.6 - 9.5 m^2, Boston's
            // church cards 23 m^2) - its head drawn at its flux over that area where that is a luminance of its kind,
            // else at its kind's
            source = RelitLampSource::kSolved;
            const double luminance = area > 0.0F ? static_cast<double>(lamp.lumens) / (kPi * static_cast<double>(area)) : 0.0;
            const bool kind_luminance =
                luminance >= static_cast<double>(values.least) && luminance <= static_cast<double>(values.most);
            lamp.luminance = kind_luminance ? static_cast<float>(luminance) : values.luminance;
            // (round EMIT - the catalogue's luminance bounds the flux too) its drawn luminous area holds the lamp with its
            // housing and glare, so it is at least the lamp's own: a flux over pi x its kind's brightest luminance x
            // that area is more than any fixture of its kind that size sends - a failed measurement. Before, a solve
            // was held to its kind's flux alone: New Orleans' sign (5.97 m^2) 51 000 lm - 2 700 cd/m^2 on a sign whose
            // kind is at most 1 000 -, Boston's textured sign (1.8 m^2) 53 600 lm.
            const bool area_out = area > 0.0F && values.most > 0.0F && luminance > static_cast<double>(values.most);
            if (!(counts.exposure > 0.0) || flux_out || area_out) {
                source = RelitLampSource::kImplausible;
                model = true;
                typical = !fixtures.sized;
            }
        } else if (lamp.game_light != 0U) {
            // (round SL - the game's own lights, as RTX Remix converts a game's) one the game defines - a light node, or
            // the emitter that is its head (relit_adopt_game_lights) - the bake couldn't tell: off at the bake's time (a
            // night state's light), or on but not told. The game's own light is the evidence: it is a lamp, its fixture's
            // model at full brightness - its kind from its own colour, shape and place (fixture_of) - and the game's
            // brightness switches it. A head's flux is pi L A over its luminous area where that is a fixture's, else (and
            // a light node, which has no surface) its kind's typical fixture's
            source = RelitLampSource::kGameLight;
            model = true;
            typical = !fixtures.sized;
            by_reach = lamp.kind == EmitterKind::kPoint;
        } else if (lamp.kind == EmitterKind::kPoint) {
            source = luma(lamp.light) > 0.0F ? RelitLampSource::kOwnSurface : RelitLampSource::kNone;
            if (source != RelitLampSource::kNone && flux_out) {
                source = RelitLampSource::kImplausible;
                model = true;
                typical = true;
            }
        } else if (lamp.other_state) {
            // (round SL) a surface the level shows only in another lighting state that is no light's head: the game
            // never shows it lit as a lamp of its own - no light (its own surface still shows its night colours)
            source = RelitLampSource::kNone;
            lamp.light = {};
        } else if (!candidate) {
            // a glow (the artists' mark of a lamp) the bake didn't tell - no edges, off in the bake by its own switch,
            // under the fit's noise (its size untold), a run-off: its kind's model over its luminous core, when that
            // core is a fixture's (or a row of fittings); a saturated core of no fixture's size is still drawn round a lamp
            // (its glare blown out with it - Boston's church lanterns' cards): its kind's typical fixture. A card with no
            // saturated core (sch's magenta haze) is no lamp - (round LAMPS3) unless cards drawn for it say so (a fixture
            // its pools or its glare mark: their light is its)
            if (area > 0.0F || !lamp.pools.empty() || lamp.glare > 0.0F) {
                source = verdict == RelitLampTold::kRunOff ? RelitLampSource::kImplausible : RelitLampSource::kModel;
                model = true;
                typical = !fixtures.sized;
            } else {
                source = RelitLampSource::kNotAFixture;
                lamp.light = {};
            }
        } else if (verdict == RelitLampTold::kOffInBake && !indoors && fixture != LampFixture::kSign &&
                   fixture != LampFixture::kNeon) {
            // a candidate the bake couldn't see lit - off by its own switch then - shaped like a luminaire outdoors, of
            // one fixture's size: its brightness the only evidence, a row of lamp texels outdoors is no luminaire (a
            // band of paint, a window strip) - a row needs the artists' mark (a glow) or the bake's own light.
            // (round relit-misses) So does one fitting: bright texels in a daylight bake are paint as often as a lamp -
            // College's striped stand on the roof (its white stripes "lamp texels") shone as a street light all night,
            // its awning glowing and the trees and grass round it lit to daylight. Without the bake's light, the
            // artists' mark tells a luminaire: a glow drawn at it (glow_marks).
            if (fixtures.sized && fixtures.count <= 1.0 && glow_marks(lamps, areas, lamp)) {
                source = RelitLampSource::kModel;
                model = true;
            } else {
                source = RelitLampSource::kNotAFixture;
                lamp.light = {};
            }
        } else {
            // (a bright surface the bake doesn't confirm: no lamp - A3's rule.) (Round LAMPS4) Indoors too: round LAMPS3
            // lit every roofed candidate of a fitting's size the bake called dark by its fixture's model - with no
            // evidence of light at all it lit paint: Training's wall graffiti (19 m^2 triangles, a few white texels)
            // as 40 000 - 59 000 lm tubes, its half pipe's stripes as 11 000 - 34 000 lm ones, banners' letters;
            // Barcelona's 46 m^2 frame triangles as 98 000 lm. Training's hall troffers are its light nodes' and cards'
            // (their heads), and a lamp the bake can't tell is lit by the original's own statement - a card, a node,
            // its surface drawn lit
            lamp.light = {};
        }
        if (lamp.kind == EmitterKind::kGlow && lamp.shape == EmitterShape::kLine && fixtures.count > 1.0 && area > 0.0F &&
            !typical) {
            // (round EMIT) a row drawn as a light card: the card's saturated core is the row's glare blown out along it,
            // not its tubes' surface - its width passes for a fitting's (a troffer's lens is 0.6 m), so pi x a tube's
            // luminance x the core sent up to the brightest fittings' flux the length holds (New Orleans' 39 m row
            // 150 000 lm, School's 21 m rows 58 000 - 81 000 lm). The core's area is then a bound, not a measure: a row's
            // flux is at most its fittings' typical (one fixture's x the count its length holds), as a card's whose
            // core is no one fixture's size - and no more than its core shows at its kind's luminance (a narrow core:
            // a sparse or short row).
            glow_row = true;
        }
        // (round U0b LIGHT COLOUR) its colour by the one rule (colour_of above), its luminance kept - the solve's or its
        // own surface's (a told lamp's per-channel solve no longer gives its hue: the evidence of every vertex it lights
        // does)
        const LampColour colour = colour_of(li, lamp, own, fixture);
        if (!model && luma(lamp.light) > 0.0F) {
            lamp.light = scaled(colour.hue, luminance_of(lamp.light));
        }
        if (model) {
            // Phi = pi L A (or, with no luminous area of a fixture's, its kind's typical fixture's), in its colour: a
            // sign's or a neon's own, a light's own where it is one, else its kind's
            double lumens = typical ? static_cast<double>(values.lumens)
                                    : kPi * static_cast<double>(values.luminance) * static_cast<double>(area);
            if (glow_row) {
                lumens = std::min(kPi * static_cast<double>(values.luminance) * static_cast<double>(area),
                                  static_cast<double>(values.lumens) * fixtures.count);
            }
            if (by_reach) {
                // (round SL) a light node has no surface to size it, but the artists gave it a reach (the game's outer
                // radius: where its light ends on the level). One rule for every light: its light falls to
                // kGameLightReachLux at its reach - an isotropic source of intensity I = E R^2, flux 4 pi I -, within its
                // kind's range of fixtures (a wall light's 2.5 m reach a small fitting's flux, a street lamp's 12 m a
                // street light's)
                constexpr double kMetresPerUnit = 1.0 / 39.37; // (the world's units are inches)
                const double reach = static_cast<double>(lamp.reach) * kMetresPerUnit;
                lumens = std::clamp(4.0 * kPi * static_cast<double>(kGameLightReachLux) * reach * reach,
                                    static_cast<double>(values.least_lumens), static_cast<double>(values.most_lumens));
            }
            // (round indoor lamps) the model's own flux within its kind's too, x its fittings for a row: a drawn area of
            // lamp texels holds housing and glare round the tubes (Training's rows: 5.2 m^2 of texels at a tube's
            // luminance, 165 000 lm for six fittings) - outside it, its fittings' typical flux
            if (lumens < static_cast<double>(values.least_lumens) ||
                lumens > static_cast<double>(values.most_lumens) * fixtures.count) {
                lumens = static_cast<double>(values.lumens) * fixtures.count;
            }
            // (round LAMPS3 - rule 2: every piece of evidence of this light summed onto its fixture) the light cards drawn
            // for it state its light too, each by the same model over its own luminous core: the pools under it each its
            // light on one patch of floor (they add), its glare the light seen at the lamp (the same light: never added
            // to the rest) - the light is the largest statement, so nothing drawn for it is lost and nothing counted twice
            lamp.pool_lumens = 0.0F;
            if (!by_reach && (!lamp.pools.empty() || lamp.glare > 0.0F)) {
                const auto card_lumens = [&values](float card_area) {
                    const bool one = card_area >= values.least_area && card_area <= values.most_area;
                    double flux = one ? kPi * static_cast<double>(values.luminance) * static_cast<double>(card_area)
                                      : static_cast<double>(values.lumens);
                    if (flux < static_cast<double>(values.least_lumens) || flux > static_cast<double>(values.most_lumens)) {
                        flux = static_cast<double>(values.lumens);
                    }
                    return flux;
                };
                double pooled = 0.0;
                for (const float pool : lamp.pools) {
                    pooled += card_lumens(pool);
                }
                lamp.pool_lumens = static_cast<float>(pooled);
                lumens = std::max({lumens, pooled, lamp.glare > 0.0F ? card_lumens(lamp.glare) : 0.0});
            }
            // (round U0b LIGHT COLOUR - rt_relit.h RelitLampEvidence) in its colour by the one rule
            lamp.light = scaled(colour.hue, relit_lamp_intensity_for(lamp, lumens, unit_lux));
            lamp.luminance = values.luminance;
            if (source == RelitLampSource::kGameLight && area > 0.0F &&
                (lamp.kind == EmitterKind::kTextured || lamp.kind == EmitterKind::kSelfLit)) {
                // (round SL - one owner, one energy) a head shows the light's flux over its drawn luminous area - pi L A =
                // its flux -, not its kind's luminance over an area that is no fixture's (lamp texels with their housing
                // and glare, a row's flux held at its fittings' typical: Boston's night heads sent 12 x their lamps' flux
                // from their surfaces)
                lamp.luminance = static_cast<float>(lumens / (kPi * static_cast<double>(area)));
            }
            lamp.solved = false;
        }
        lamp.source = static_cast<uint8_t>(source);
        relit_lamp_photometry(&lamp, unit_lux);
        core::at(counts.by_source, static_cast<std::size_t>(source)) += 1;
        core::at(counts.by_fixture, static_cast<std::size_t>(fixture)) += luma(lamp.light) > 0.0F ? 1 : 0;
        if (luma(lamp.light) > 0.0F) {
            counts.white_by_evidence += colour.from == ColourFrom::kEvidence ? 1 : 0;
            counts.white_by_authored += colour.from == ColourFrom::kAuthored ? 1 : 0;
            counts.white_by_fixture += colour.from == ColourFrom::kFixture ? 1 : 0;
            counts.coloured += colour.from == ColourFrom::kColoured ? 1 : 0;
        }
    }
    return counts;
}

RelitLighting relit_own_lighting(const RelitModel& model, float lamps)
{
    return {.toward = model.toward, .sun = model.sunless ? Rgbf{} : model.sun, .sky = model.sky, .lamps = lamps};
}

RelitParts relit_parts(const RelitModel& /*model*/, const RelitVertex& vertex, const RelitLighting& lighting)
{
    const Vec3 toward = normalised(lighting.toward);
    const float nl = std::max(0.0F, dot(vertex.normal, toward));
    RelitParts out;
    for (std::size_t ch = 0; ch < 3; ++ch) {
        // the direct light, as much of it as the vertex sees; the sky's by its share K; the surroundings' radiance B
        core::at(out.direct, ch) = core::at(lighting.sun, ch) * nl * vertex.sun;
        core::at(out.indirect, ch) = (core::at(lighting.sky, ch) * vertex.sky) + core::at(vertex.bounce, ch);
        core::at(out.lamps, ch) = core::at(vertex.lamp, ch) * lighting.lamps;
    }
    return out;
}

Rgbf relit_light(const RelitModel& model, const RelitVertex& vertex, const RelitLighting& lighting)
{
    const RelitParts parts = relit_parts(model, vertex, lighting);
    Rgbf out{};
    for (std::size_t ch = 0; ch < out.size(); ++ch) {
        core::at(out, ch) = core::at(parts.direct, ch) + core::at(parts.indirect, ch) + core::at(parts.lamps, ch);
    }
    return out;
}

Rgbf relit_received(const RelitModel& model, const RelitVertex& vertex, const RelitLighting& lighting)
{
    const Rgbf en = relit_light(model, vertex, lighting);
    Rgbf out{};
    for (std::size_t ch = 0; ch < out.size(); ++ch) {
        const float value = core::at(en, ch); // (round MATALB: no tint - the hit's albedo is the material's)
        core::at(out, ch) = std::isfinite(value) ? std::max(value, 0.0F) : 0.0F;
    }
    return out;
}

Rgbf relit_shown(const RelitModel& model, const RelitVertex& vertex, const RelitLighting& lighting)
{
    Rgbf out = relit_received(model, vertex, lighting);
    for (std::size_t ch = 0; ch < out.size(); ++ch) {
        const float emit = core::at(vertex.emit, ch);
        core::at(out, ch) += std::isfinite(emit) ? std::max(emit, 0.0F) : 0.0F;
    }
    return out;
}

uint32_t relit_colour(const RelitModel& model, const RelitVertex& vertex, const RelitLighting& lighting)
{
    // (round L: the light as it is - no display encoding, no hold at 2, no pre-exposure: light_store.h)
    return store_light(relit_shown(model, vertex, lighting));
}
} // namespace render::rt
