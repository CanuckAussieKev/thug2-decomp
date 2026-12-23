// NOT ORIGINAL - the Lights mode (lights_mode.h).
#include "render_pc/lights_mode.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <functional>
#include <set>
#include <sstream>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "engine/ext/extension.h"
#include "engine/gfx/light_file.h"
#include "engine/gfx/lights_mode.h"
#include "engine/gfx/rt_scene.h"
#include "engine/pad_input/input_event.h"
#include "engine/ui/ui_backend.h"
#include "engine/ui/ui_fonts.h"
#include "platform/run_log.h"
#include "platform/sdl_window.h"
#include "render_pc/rt_light_world.h"

namespace render::lights_mode {

namespace {

using Vec3 = std::array<float, 3>;
using rt_light_world::SurfaceHit;
using rt_light_world::SurfacePart;
using rt_light_world::Triangle;

constexpr float kSquareUnitsPerSquareMetre = 39.37F * 39.37F;
constexpr float kNearW = 1.0F;           // (a segment cut where it passes this near the eye: clip w)
constexpr float kBaseHeight = 720.0F;    // (the photo host's sizes are for a 720-line window)
constexpr float kFontPixels = 15.0F;
constexpr float kMarkFar = 9000.0F;      // (lights further than this aren't outlined: units)
constexpr float kLabelFar = 1600.0F;     // (... nor labelled)
constexpr std::size_t kMostLabels = 40;
constexpr std::size_t kMostUndo = 64;
constexpr float kJumpBack = 260.0F;      // (a jump puts the eye this far from the light, a little above it)
constexpr float kJumpUp = 90.0F;
constexpr float kLeastLumens = 10.0F;
constexpr float kMostLumens = 200000.0F;
constexpr float kLeastKelvin = 1800.0F;
constexpr float kMostKelvin = 10000.0F;
constexpr float kNewKelvin = 2700.0F;    // (a light tagged: a warm bulb)
constexpr float kNewLumens = 800.0F;
constexpr float kUpright = 0.3F;         // (a surface whose front's normal is within this of level is upright: front / back)
constexpr float kOffNow = 0.01F;         // (a light on less than this is drawn as off)
constexpr float kSameCentroid = 0.15F;   // (two centroids the file names alike: a tenth of a unit apart at most)
constexpr float kShell = 0.2F;           // (a light whose faces point out of (or into) its middle more than this, and more than
                                         // they point one way, is a shell - a shade, a globe: INSIDE / OUTSIDE)
constexpr float kWholeDegrees = 180.0F;  // (a pick's edge angle that joins everything: the whole piece)

struct Preset {
    const char* label;
    float lumens;
};
constexpr std::array<Preset, 5> kPresets{{{.label = "BULB", .lumens = 800.0F},
                                          {.label = "TUBE", .lumens = 2500.0F},
                                          {.label = "STREET LIGHT", .lumens = 12000.0F},
                                          {.label = "HIGH BAY", .lumens = 25000.0F},
                                          {.label = "FLOOD", .lumens = 60000.0F}}};

// The view the world was last drawn in (its camera and where it is shown).
struct View {
    bool valid = false;
    rt::Camera camera;
    std::array<uint32_t, 4> output{};
};

class ViewCopy final : public rt::ViewListener {
public:
    void opaque_drawn(const rt::ViewDrawn& /*view*/) override {}
    void world_drawn(const rt::ViewDrawn& view) override
    {
        const std::scoped_lock lock(mutex_);
        view_.valid = true;
        view_.camera = view.camera;
        view_.output = view.output_rect[2] != 0U ? view.output_rect : view.rect;
    }
    [[nodiscard]] int order() const override { return rt::ViewOrder::kDebugView; }
    View get()
    {
        const std::scoped_lock lock(mutex_);
        return view_;
    }

private:
    std::mutex mutex_;
    View view_;
};

// A light as it is drawn: its outline (the edges only one of its triangles has), its triangles, its centre, its front's
// mean normal (its triangles' (b - a) x (c - a) x kFrontFaceSign, area-weighted), and (round LD4c) how much its fronts
// face out of its middle: the area-weighted mean of each front's cosine with the way out from the centre (1 a closed
// shell's fronts all out, -1 all in, 0 a flat panel).
struct Outline {
    std::vector<std::pair<Vec3, Vec3>> edges;
    std::vector<Triangle> triangles;
    Vec3 centre{};
    Vec3 front{};
    float area = 0.0F;
    float outward = 0.0F;
};

// (round LD4b - the leak check, lights-data.md 5) What the outside reaches: a fan of rays from a camera - over the sphere and
// through every cell of the picture - and from each point the picture shows, rays toward the light (the sun or the moon) and
// the open sky. A ray that hits nothing has escaped the level. The escaping rays are kept as segments, drawn in the marks.
struct Leaks {
    bool valid = false;
    Vec3 origin{};                            // (where the fan was cast from)
    std::vector<std::pair<Vec3, Vec3>> lines; // (a sample of the escaping rays: from, to - to draw)
    std::size_t rays = 0;                     // the fan: the sphere's and the picture's
    std::size_t escaped = 0;                  // ... of them out of the level
    std::size_t view_rays = 0;                // the picture's
    std::size_t view_escaped = 0;
    std::string text;
};

struct State {
    bool on = false;
    Host host = Host::kEditor;
    ViewCopy view;
    bool listening = false;
    uint32_t level = 0;
    // (the photo host's own ImGui frame)
    ImGuiContext* context = nullptr;
    bool failed = false;
    float scale = 1.0F;
    // the lights as drawn, for the version of the world's lights they were made for
    uint64_t version = 0;
    std::vector<Outline> outlines;
    std::vector<rt_light_world::LightNow> now;
    // the pointer: what it is on (a trace answered a frame or two later), the trace in flight
    uint64_t ticket = 0;
    bool hover_valid = false;
    SurfaceHit hover;
    rt::MeshId hover_mesh = 0;
    uint32_t hover_primitive = 0;
    uint64_t hover_version = 0;
    // the selection: a surface (its piece) and its light's id ("" none)
    bool selected_valid = false;
    SurfaceHit selected;
    std::string selected_id;
    std::vector<SurfaceHit> copies;
    // (round LD4c) how a click takes a part: the smooth region within `crease` degrees, or the whole joined piece; the
    // hover's pick (what a click would do: its modifier keys)
    float crease = rt::kSmoothRegionDegrees;
    bool whole = false;
    Pick hover_pick = Pick::kSelect;
    float hover_rule = -1.0F;
    std::vector<rt::LightFile> undo;
    std::set<std::string> touched; // (the lights edited this session: their emitting_m2 measured again at SAVE)
    std::string message;
    Leaks leaks;
    bool jump = false;
    Vec3 jump_eye{};
    Vec3 jump_target{};
};

State& state()
{
    static core::NoDestroy<State> made;
    return made.get();
}

Vec3 minus(const Vec3& a, const Vec3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Vec3 cross(const Vec3& a, const Vec3& b)
{
    return {(a[1] * b[2]) - (a[2] * b[1]), (a[2] * b[0]) - (a[0] * b[2]), (a[0] * b[1]) - (a[1] * b[0])};
}
float length(const Vec3& a) { return std::sqrt((a[0] * a[0]) + (a[1] * a[1]) + (a[2] * a[2])); }

uint64_t place_key(const Vec3& p)
{
    uint64_t key = 14695981039346656037ULL;
    for (const float c : p) {
        key = (key ^ static_cast<uint64_t>(static_cast<int64_t>(std::lround(c * 20.0F)))) * 1099511628211ULL;
    }
    return key;
}

Outline outline_of(std::vector<Triangle> triangles)
{
    Outline out;
    std::map<std::pair<uint64_t, uint64_t>, std::pair<int, std::pair<Vec3, Vec3>>> edges;
    double area = 0.0;
    std::array<double, 3> centre{};
    for (const Triangle& t : triangles) {
        const Vec3 across = cross(minus(t[1], t[0]), minus(t[2], t[0]));
        const double a = 0.5 * static_cast<double>(length(across));
        for (std::size_t k = 0; k < 3; ++k) {
            core::at(out.front, k) += core::at(across, k) * rt::kFrontFaceSign;
            core::at(centre, k) += a * (static_cast<double>(t[0][k] + t[1][k] + t[2][k]) / 3.0);
        }
        area += a;
        for (std::size_t k = 0; k < 3; ++k) {
            const Vec3& p = core::at(t, k);
            const Vec3& q = core::at(t, (k + 1) % 3);
            uint64_t kp = place_key(p);
            uint64_t kq = place_key(q);
            if (kp > kq) {
                std::swap(kp, kq);
            }
            auto& edge = edges[{kp, kq}];
            edge.first += 1;
            edge.second = {p, q};
        }
    }
    for (const auto& [key, edge] : edges) {
        if (edge.first == 1) {
            out.edges.push_back(edge.second);
        }
    }
    if (area > 0.0) {
        for (std::size_t k = 0; k < 3; ++k) {
            core::at(out.centre, k) = static_cast<float>(core::at(centre, k) / area);
        }
    } else if (!triangles.empty()) {
        out.centre = triangles.front()[0];
    }
    out.area = static_cast<float>(area);
    double outward = 0.0;
    for (const Triangle& t : triangles) {
        const Vec3 across = cross(minus(t[1], t[0]), minus(t[2], t[0]));
        const Vec3 mid{(t[0][0] + t[1][0] + t[2][0]) / 3.0F, (t[0][1] + t[1][1] + t[2][1]) / 3.0F,
                       (t[0][2] + t[1][2] + t[2][2]) / 3.0F};
        const Vec3 out_way = minus(mid, out.centre);
        const float l = length(out_way);
        if (l > 0.0F) {
            // (|across| / 2 its area x the cosine: across . out_way / (|across| |out_way|))
            outward += 0.5 * static_cast<double>(rt::kFrontFaceSign *
                                                 ((across[0] * out_way[0]) + (across[1] * out_way[1]) + (across[2] * out_way[2])) / l);
        }
    }
    out.outward = area > 0.0 ? static_cast<float>(outward / area) : 0.0F;
    out.triangles = std::move(triangles);
    return out;
}

void measure_touched();

// The world's lights as drawn, made again when they changed.
void refresh()
{
    State& st = state();
    const uint32_t level = rt_light_world::level_scene();
    if (level != st.level) {
        st.level = level;
        st.selected_valid = false;
        st.selected_id.clear();
        st.copies.clear();
        st.undo.clear();
        st.touched.clear();
        st.hover_valid = false;
        st.message.clear();
        st.leaks = Leaks{};
        st.version = 0;
    }
    rt_light_world::lights_now(&st.now);
    measure_touched();
    if (st.version == rt_light_world::lights_version()) {
        return;
    }
    st.version = rt_light_world::lights_version();
    std::vector<std::vector<Triangle>> per_light;
    rt_light_world::light_triangles(&per_light);
    st.outlines.clear();
    for (std::vector<Triangle>& triangles : per_light) {
        st.outlines.push_back(outline_of(std::move(triangles)));
    }
}

// The file now - a copy to edit (an empty one for the level when it has none).
rt::LightFile file_now()
{
    const rt_light_world::FileNow now = rt_light_world::light_file_now();
    rt::LightFile file = now.file != nullptr ? *now.file : rt::LightFile{};
    file.scene = state().level;
    return file;
}

int light_index(const rt::LightFile& file, const std::string& id)
{
    for (std::size_t li = 0; li < file.lights.size(); ++li) {
        if (core::at(file.lights, li).id == id) {
            return static_cast<int>(li);
        }
    }
    return -1;
}

void push_undo(rt::LightFile before)
{
    State& st = state();
    st.undo.push_back(std::move(before));
    if (st.undo.size() > kMostUndo) {
        st.undo.erase(st.undo.begin());
    }
}

// An edit made: the world lit by it at once (rt_light_world.h edit_light_file) and the file written at once (round LD4b:
// hand edits are permanent level data - nothing the editor changed lives only in memory, a reload can't drop it).
void commit(rt::LightFile file)
{
    if (!rt_light_world::edit_light_file(std::move(file))) {
        state().message = "NO LEVEL";
        return;
    }
    if (const std::string why = rt_light_world::save_light_file(); !why.empty()) {
        state().message = "NOT SAVED - " + why;
    }
}

// The lights edited this session carry the area they are drawn over as their emitting_m2 (the editor's measure, kept in
// the file): written once the world has matched the edit - the file saved again with it.
void measure_touched()
{
    State& st = state();
    if (st.touched.empty() || st.now.empty()) {
        return;
    }
    rt::LightFile file = file_now();
    bool changed = false;
    for (rt::LightEntry& light : file.lights) {
        const int at = light_index(file, light.id);
        if (!st.touched.contains(light.id) || at < 0 || std::cmp_greater_equal(at, st.now.size())) {
            continue;
        }
        const double drawn = core::at(st.now, static_cast<std::size_t>(at)).drawn_m2;
        const auto rounded = static_cast<float>(std::round(drawn * 10000.0) / 10000.0);
        if (drawn > 0.0 && rounded != light.emitting_m2 && light.luminance_nits <= 0.0F) {
            light.emitting_m2 = rounded;
            changed = true;
        }
    }
    if (changed) {
        commit(std::move(file));
    }
}

// Each light's colour as the marks show it (display, its brightest channel 1).
ImU32 mark_colour(const rt::LightEntry& light, int alpha)
{
    const std::array<float, 3> c = rt::light_chromaticity(light);
    const float most = std::max({c[0], c[1], c[2], 1e-6F});
    std::array<int, 3> rgb{};
    for (std::size_t k = 0; k < 3; ++k) {
        core::at(rgb, k) = static_cast<int>(std::lround(255.0F * std::pow(std::clamp(core::at(c, k) / most, 0.0F, 1.0F),
                                                                          1.0F / 2.2F)));
    }
    return IM_COL32(rgb[0], rgb[1], rgb[2], alpha);
}

// The world point a ray from the view's camera through (across, down) of its picture heads for.
bool view_ray(const View& view, float across, float down, Vec3* origin, Vec3* direction)
{
    if (!view.valid) {
        return false;
    }
    const auto& m = view.camera.view;
    const auto& p = view.camera.projection;
    if (p[0][0] == 0.0F || p[1][1] == 0.0F) {
        return false;
    }
    const float x = ((2.0F * across) - 1.0F) / p[0][0];
    const float y = (1.0F - (2.0F * down)) / p[1][1];
    const float ahead = p[2][3] >= 0.0F ? 1.0F : -1.0F;
    Vec3 d{};
    for (std::size_t i = 0; i < 3; ++i) {
        const auto& row = core::at(m, i);
        core::at(d, i) = (row[2] * ahead) + (row[0] * x) + (row[1] * y);
    }
    const float l = length(d);
    if (!(l > 0.0F)) {
        return false;
    }
    *origin = view.camera.position;
    *direction = {d[0] / l, d[1] / l, d[2] / l};
    return true;
}

rt::ProbeRequest probe_of(const Vec3& origin, const Vec3& direction)
{
    // (every instance - a lamp's globe may be a seen-through or light-adding one -, through cut-outs' holes)
    return {.origin = origin, .direction = direction, .max_distance = 100000.0F, .cull_mask = rt::kAllMasks, .cutouts = true};
}

// The edge angle a click takes a part by (the whole piece: everything joined).
float pick_rule()
{
    const State& st = state();
    return st.whole ? kWholeDegrees : st.crease;
}

// The surface a probe met (false: none, or not one the lights can be on).
bool hit_of(const rt::ProbeResult& found, SurfaceHit* out)
{
    return found.traced && found.hit && rt_light_world::surface_hit(found.mesh, found.primitive, pick_rule(), out);
}

// The draft's note made short (its JSON's punctuation dropped).
std::string draft_note(const std::string& json)
{
    std::string out;
    for (const char c : json) {
        if (c == '{' || c == '}' || c == '"' || c == '[' || c == ']') {
            continue;
        }
        out += c;
    }
    return out;
}

std::string lumens_text(float lumens) { return text::format("%.0f LM", static_cast<double>(lumens)); }

// --- the selection's edits ---

// The selected light (in `file`), or null.
rt::LightEntry* selected_light(rt::LightFile* file)
{
    const State& st = state();
    const int at = st.selected_id.empty() ? -1 : light_index(*file, st.selected_id);
    return at >= 0 ? &core::at(file->lights, static_cast<std::size_t>(at)) : nullptr;
}

std::string new_id(const rt::LightFile& file)
{
    for (int n = 1;; ++n) {
        std::string id = text::format("tag-%d", n);
        if (light_index(file, id) < 0) {
            return id;
        }
    }
}

rt::LightSurface surface_of(const SurfaceHit& hit)
{
    rt::LightSurface surface;
    surface.object = hit.object;
    surface.sector = hit.object ? 0U : hit.sector;
    surface.material = hit.material;
    surface.texture = hit.texture;
    surface.triangles = hit.piece.centroids;
    return surface;
}

// A new light on a surface (GLOWS on): a warm bulb from both faces, always on - it lights what is round it at once.
rt::LightEntry new_light(const rt::LightFile& file, const SurfaceHit& hit)
{
    rt::LightEntry light;
    light.id = new_id(file);
    light.surfaces.push_back(surface_of(hit));
    light.kelvin_given = true;
    light.kelvin = kNewKelvin;
    light.flux_lm = kNewLumens;
    light.faces = rt::LightFaces::kBoth;
    light.pattern = rt::LightPattern::kWhole;
    light.on = {.kind = rt::LightSwitchKind::kAlways};
    light.by_hand = true;
    double area = 0.0;
    for (const Triangle& t : hit.piece.triangles) {
        area += 0.5 * static_cast<double>(length(cross(minus(t[1], t[0]), minus(t[2], t[0]))));
    }
    light.emitting_m2 = static_cast<float>(2.0 * area / kSquareUnitsPerSquareMetre);
    return light;
}

// What a copy of the selected light takes from it (its surfaces its own): its colour, brightness, faces, pattern and -
// unless it follows a light node of its own - its switch.
void take_settings(const rt::LightEntry& from, rt::LightEntry* to)
{
    to->kelvin_given = from.kelvin_given;
    to->kelvin = from.kelvin;
    to->rgb = from.rgb;
    to->flux_lm = from.flux_lm;
    to->luminance_nits = from.luminance_nits;
    to->emitting_m2 = from.emitting_m2;
    to->faces = from.faces;
    to->pattern = from.pattern;
    to->by_hand = true;
    to->off = from.off;
    if (from.on.kind != rt::LightSwitchKind::kNode) {
        to->on = from.on;
    } else if (to->on.kind != rt::LightSwitchKind::kNode) {
        to->on = {.kind = rt::LightSwitchKind::kAlways};
    }
}

// A click's selection: on a light's triangle, that light (its triangles in the mesh - what its hover showed); elsewhere the
// part the pick rule takes (round LD4c: the smooth region round the hit, or the whole joined piece).
void select_hit(const SurfaceHit& hit)
{
    State& st = state();
    st.selected_valid = true;
    st.selected = hit;
    st.copies.clear();
    st.selected_id.clear();
    if (hit.light != rt_light_world::kNoLightHere) {
        const rt_light_world::FileNow now = rt_light_world::light_file_now();
        if (now.file != nullptr && hit.light < now.file->lights.size()) {
            st.selected_id = core::at(now.file->lights, hit.light).id;
            st.selected.piece = hit.lit;
        }
    }
}

// A light of the list selected: its triangles as the piece (its first surface's key), the camera sent to it.
void select_light(const rt::LightFile& file, std::size_t li)
{
    State& st = state();
    const rt::LightEntry& light = core::at(file.lights, li);
    SurfaceHit hit;
    hit.found = true;
    hit.light = static_cast<uint32_t>(li);
    if (!light.surfaces.empty()) {
        const rt::LightSurface& surface = light.surfaces.front();
        hit.object = surface.object;
        hit.sector = surface.sector;
        hit.material = surface.material;
        hit.texture = surface.texture;
        hit.piece.centroids = surface.triangles;
    }
    if (li < st.outlines.size()) {
        hit.piece.triangles = core::at(st.outlines, li).triangles;
    }
    st.selected_valid = true;
    st.selected = std::move(hit);
    st.selected_id = light.id;
    st.copies.clear();
    if (li < st.outlines.size() && !core::at(st.outlines, li).triangles.empty()) {
        const View view = st.view.get();
        const Vec3 target = core::at(st.outlines, li).centre;
        Vec3 back = view.valid ? minus(view.camera.position, target) : Vec3{0.0F, 0.0F, 1.0F};
        back[1] = 0.0F;
        const float l = length(back);
        back = l > 0.0F ? Vec3{back[0] / l, 0.0F, back[2] / l} : Vec3{0.0F, 0.0F, 1.0F};
        st.jump = true;
        st.jump_target = target;
        st.jump_eye = {target[0] + (back[0] * kJumpBack), target[1] + kJumpUp, target[2] + (back[2] * kJumpBack)};
    }
}

// --- (round LD4c) part of a fixture: picks that add to the selection and its light, or take out of them ---

bool same_place(const Vec3& a, const Vec3& b)
{
    return std::abs(a[0] - b[0]) <= kSameCentroid && std::abs(a[1] - b[1]) <= kSameCentroid &&
           std::abs(a[2] - b[2]) <= kSameCentroid;
}

bool listed(const std::vector<Vec3>& in, const Vec3& c)
{
    return std::ranges::any_of(in, [&c](const Vec3& p) { return same_place(p, c); });
}

// A surface of a light the hit's mesh is (its object or sector, material and texture).
bool same_surface(const rt::LightSurface& surface, const SurfaceHit& hit)
{
    return surface.object == hit.object && (hit.object || surface.sector == hit.sector) && surface.material == hit.material &&
           (surface.texture == 0U || surface.texture == hit.texture);
}

// The part's triangles added to the light on the hit's mesh (a surface of its own for a mesh it wasn't on). A surface that
// names no triangles is every triangle of its mesh already.
void add_part(rt::LightEntry* light, const SurfaceHit& hit, const SurfacePart& part)
{
    for (rt::LightSurface& surface : light->surfaces) {
        if (!same_surface(surface, hit)) {
            continue;
        }
        if (surface.triangles.empty()) {
            return;
        }
        for (const Vec3& c : part.centroids) {
            if (!listed(surface.triangles, c)) {
                surface.triangles.push_back(c);
            }
        }
        return;
    }
    rt::LightSurface made = surface_of(hit);
    made.triangles = part.centroids;
    light->surfaces.push_back(std::move(made));
}

// The part's triangles taken out of the light on the hit's mesh (`all`: the light's triangles there now - what a surface
// naming none of them stands for); a surface left with none is dropped. The triangles taken out.
std::size_t remove_part(rt::LightEntry* light, const SurfaceHit& hit, const SurfacePart& part, const std::vector<Vec3>& all)
{
    std::size_t taken = 0;
    for (auto at = light->surfaces.begin(); at != light->surfaces.end();) {
        if (!same_surface(*at, hit)) {
            ++at;
            continue;
        }
        if (at->triangles.empty()) {
            at->triangles = all;
        }
        const std::size_t before = at->triangles.size();
        std::erase_if(at->triangles, [&part](const Vec3& c) { return listed(part.centroids, c); });
        taken += before - at->triangles.size();
        at = at->triangles.empty() ? light->surfaces.erase(at) : at + 1;
    }
    return taken;
}

// The selection's own part grown or cut by another (by the centroids the file names them by).
void part_add(SurfacePart* into, const SurfacePart& more)
{
    for (std::size_t i = 0; i < more.centroids.size() && i < more.triangles.size(); ++i) {
        if (!listed(into->centroids, core::at(more.centroids, i))) {
            into->centroids.push_back(core::at(more.centroids, i));
            into->triangles.push_back(core::at(more.triangles, i));
        }
    }
}
void part_remove(SurfacePart* from, const SurfacePart& less)
{
    SurfacePart kept;
    for (std::size_t i = 0; i < from->centroids.size() && i < from->triangles.size(); ++i) {
        if (!listed(less.centroids, core::at(from->centroids, i))) {
            kept.centroids.push_back(core::at(from->centroids, i));
            kept.triangles.push_back(core::at(from->triangles, i));
        }
    }
    *from = std::move(kept);
}

// ONLY THIS (Alt-click, round LD4d): the part under the click becomes the light's only emitting triangles on that mesh (its
// other meshes keep theirs) - the light under the click, else the selected one; with no light yet it is a plain select.
// Practice: Blender's select linked + invert, RTX Remix's emissive mask.
std::string op_only(const SurfaceHit& hit)
{
    State& st = state();
    if (hit.light != rt_light_world::kNoLightHere) {
        select_hit(hit);
    } else if (st.selected_id.empty()) {
        select_hit(hit);
        st.message = text::format("%zu TRIANGLES", st.selected.piece.triangles.size());
        return st.message;
    }
    rt::LightFile before = file_now();
    rt::LightFile file = before;
    rt::LightEntry* light = selected_light(&file);
    if (light == nullptr) {
        select_hit(hit);
        return st.message;
    }
    rt::LightEntry made = *light;
    std::erase_if(made.surfaces, [&hit](const rt::LightSurface& surface) { return same_surface(surface, hit); });
    rt::LightSurface surface = surface_of(hit);
    surface.triangles = hit.piece.centroids;
    made.surfaces.push_back(std::move(surface));
    made.by_hand = true;
    *light = std::move(made);
    const std::string id = light->id;
    const int at = light_index(file, id);
    st.selected = hit;
    st.selected.light = at >= 0 ? static_cast<uint32_t>(at) : rt_light_world::kNoLightHere;
    st.selected_id = id;
    st.touched.insert(id);
    st.copies.clear();
    st.message = text::format("ONLY THIS - %zu TRIANGLES", hit.piece.triangles.size());
    push_undo(std::move(before));
    commit(std::move(file));
    return st.message;
}

// A click with its pick: SELECT takes the part (or the light under it); ADD (Shift) puts the part into the selection - and
// into its light, saved at once with an undo step; REMOVE (Ctrl) takes it out of both. Practice: Blender's select linked
// (L, Shift+L to deselect) delimited by sharp edges, and RTX Remix's / UE5's emissive mask - the part of a mesh that emits
// is chosen on the mesh, the rest of it stays lit only.
std::string op_pick(const SurfaceHit& hit, Pick pick)
{
    State& st = state();
    if (pick == Pick::kSelect || (!st.selected_valid && pick != Pick::kOnly)) {
        select_hit(hit);
        st.message = st.selected_id.empty() ? text::format("%zu TRIANGLES", st.selected.piece.triangles.size())
                                            : st.selected_id;
        return st.message;
    }
    if (pick == Pick::kOnly) {
        return op_only(hit);
    }
    const bool add = pick == Pick::kAdd;
    if (st.selected_id.empty()) {
        // (no light yet: the selection's own part, one mesh at a time - a part of another mesh starts again)
        if (!(hit.object == st.selected.object && hit.sector == st.selected.sector && hit.material == st.selected.material &&
              hit.texture == st.selected.texture)) {
            if (add) {
                select_hit(hit);
                st.message = "NEW PICK - OTHER SURFACE";
            }
            return st.message;
        }
        if (add) {
            part_add(&st.selected.piece, hit.piece);
        } else {
            part_remove(&st.selected.piece, hit.piece);
        }
        st.copies.clear();
        st.message = text::format("%zu TRIANGLES", st.selected.piece.triangles.size());
        return st.message;
    }
    rt::LightFile before = file_now();
    rt::LightFile file = before;
    rt::LightEntry* light = selected_light(&file);
    if (light == nullptr) {
        select_hit(hit);
        return st.message;
    }
    if (add) {
        add_part(light, hit, hit.piece);
        part_add(&st.selected.piece, hit.piece);
        st.message = text::format("ADDED %zu", hit.piece.triangles.size());
    } else {
        const int at = light_index(file, light->id);
        const std::vector<Vec3> all = at >= 0 && std::cmp_equal(hit.light, at) ? hit.lit.centroids : std::vector<Vec3>{};
        rt::LightEntry cut = *light;
        const std::size_t taken = remove_part(&cut, hit, hit.piece, all);
        if (taken == 0) {
            st.message = "NOT PART OF IT";
            return st.message;
        }
        if (cut.surfaces.empty()) {
            st.message = "THAT'S ALL OF IT - GLOWS OFF";
            return st.message;
        }
        *light = std::move(cut);
        part_remove(&st.selected.piece, hit.piece);
        st.message = text::format("TOOK OUT %zu", taken);
    }
    light->by_hand = true;
    st.touched.insert(light->id);
    st.copies.clear();
    push_undo(std::move(before));
    commit(std::move(file));
    return st.message;
}

// --- the operations: the panel's, and the console's (`lights ...` - the automation channel drives the same) ---

// An edit of the selected light (false: none selected); the file before it on the undo list when `undo_step` (a drag
// takes one step: its first frame's).
bool edit_selected(const std::function<void(rt::LightEntry*)>& change, bool undo_step)
{
    rt::LightFile before = file_now();
    rt::LightFile file = before;
    rt::LightEntry* target = selected_light(&file);
    if (target == nullptr) {
        return false;
    }
    change(target);
    target->by_hand = true;
    state().touched.insert(target->id);
    if (undo_step) {
        push_undo(std::move(before));
    }
    commit(std::move(file));
    return true;
}

// GLOWS: on - the selected surface a new light (it lights what is round it at once), or its switched-off light on again;
// off - its light switched off, kept in the file as a hand mark (a redraft can't bring the lamp back).
std::string op_glows(bool on)
{
    State& st = state();
    if (!st.selected_valid) {
        return "NOTHING SELECTED";
    }
    rt::LightFile before = file_now();
    rt::LightFile file = before;
    rt::LightEntry* has = selected_light(&file);
    const bool glowing = has != nullptr && !has->off;
    if (on == glowing) {
        return on ? "GLOWS ALREADY" : "NOT A LIGHT";
    }
    if (on && has != nullptr) {
        has->off = false;
        has->by_hand = true;
        st.touched.insert(has->id);
        st.message = "ON " + has->id;
    } else if (on) {
        rt::LightEntry made = new_light(file, st.selected);
        st.selected_id = made.id;
        st.touched.insert(made.id);
        file.lights.push_back(std::move(made));
        st.message = "TAGGED " + st.selected_id;
    } else {
        has->off = true;
        has->by_hand = true;
        st.message = "OFF " + has->id;
    }
    st.copies.clear();
    push_undo(std::move(before));
    commit(std::move(file));
    return st.message;
}

// GLOWS FROM's choices for a light: the faces the first and second choices mean - (round LD4c) INSIDE / OUTSIDE on a shell
// (a shade, a globe: its faces point out of - or into - its middle more than they point one way; inside the faces turned to
// its middle), else DOWN / UP by its front's mean normal, FRONT / BACK on an upright surface.
enum class FaceWords : uint8_t { kDownUp, kFrontBack, kInsideOutside };
struct FaceChoices {
    rt::LightFaces first = rt::LightFaces::kFront;
    rt::LightFaces second = rt::LightFaces::kBack;
    FaceWords words = FaceWords::kDownUp;
};
FaceChoices face_choices(int light)
{
    const State& st = state();
    const Outline* outline = light >= 0 && std::cmp_less(light, st.outlines.size())
                                 ? &core::at(st.outlines, static_cast<std::size_t>(light))
                                 : nullptr;
    const Vec3 front = outline != nullptr ? outline->front : Vec3{0.0F, 1.0F, 0.0F};
    const float l = length(front);
    const float up = l > 0.0F ? front[1] / l : 1.0F;
    // (one way: |the fronts' sum| over their area - 1 a flat panel; out: their mean cosine with the way out of the middle)
    const float one_way = outline != nullptr && outline->area > 0.0F ? l / (2.0F * outline->area) : 1.0F;
    const float outward = outline != nullptr ? outline->outward : 0.0F;
    FaceChoices out;
    if (std::abs(outward) > kShell && std::abs(outward) > one_way) {
        out.words = FaceWords::kInsideOutside;
        out.first = outward > 0.0F ? rt::LightFaces::kBack : rt::LightFaces::kFront; // (inside: the faces turned in)
    } else if (std::abs(up) < kUpright) {
        out.words = FaceWords::kFrontBack;
        out.first = rt::LightFaces::kFront;
    } else {
        out.first = up < 0.0F ? rt::LightFaces::kFront : rt::LightFaces::kBack; // (down: the face looking down)
    }
    out.second = out.first == rt::LightFaces::kFront ? rt::LightFaces::kBack : rt::LightFaces::kFront;
    return out;
}

// GLOWS FROM: 0 down / front / inside, 1 up / back / outside, 2 both.
bool op_faces(int choice)
{
    const rt::LightFile file = file_now();
    const FaceChoices faces = face_choices(light_index(file, state().selected_id));
    const rt::LightFaces to = choice == 2 ? rt::LightFaces::kBoth : (choice == 0 ? faces.first : faces.second);
    return edit_selected([to](rt::LightEntry* l) { l->faces = to; }, true);
}

bool op_lumens(float lumens, bool undo_step)
{
    return edit_selected(
        [lumens](rt::LightEntry* l) {
            l->flux_lm = std::round(std::clamp(lumens, kLeastLumens, kMostLumens));
            l->luminance_nits = 0.0F;
        },
        undo_step);
}

bool op_kelvin(float kelvin, bool undo_step)
{
    return edit_selected(
        [kelvin](rt::LightEntry* l) {
            l->kelvin_given = true;
            l->kelvin = std::round(std::clamp(kelvin, kLeastKelvin, kMostKelvin) / 50.0F) * 50.0F;
        },
        undo_step);
}

bool op_pattern(bool texels)
{
    return edit_selected(
        [texels](rt::LightEntry* l) { l->pattern = texels ? rt::LightPattern::kTexels : rt::LightPattern::kWhole; }, true);
}

// ON: 0 always, 1 at night (the open sky's lamps). (WITH THE LEVEL is a light node's: kept, not chosen.)
bool op_switch(int choice)
{
    return edit_selected(
        [choice](rt::LightEntry* l) {
            l->on = {.kind = choice == 0 ? rt::LightSwitchKind::kAlways : rt::LightSwitchKind::kDark};
        },
        true);
}

// SAME LAMP EVERYWHERE: the copies of the selected fixture found (and outlined).
std::size_t op_same()
{
    State& st = state();
    st.copies.clear();
    if (st.selected_valid) {
        rt_light_world::fixture_copies(st.selected, &st.copies);
    }
    st.message = text::format("%zu FOUND", st.copies.size());
    return st.copies.size();
}

// APPLY TO ALL: every copy given the selected light - (round LD4c) on the same part of it: the copy's light (or a new one)
// emits from the copy's part (fixture_copies put the selected part on each copy by its place in the fixture), with the
// selected light's colour, brightness, faces, pattern and switch - or, the selected one untagged, every copy's light
// switched off. One undo step.
std::string op_apply_all()
{
    State& st = state();
    if (st.copies.empty()) {
        return "NO COPIES - SAME LAMP EVERYWHERE FIRST";
    }
    const rt::LightFile before = file_now();
    rt::LightFile file = before;
    const int at = st.selected_id.empty() ? -1 : light_index(file, st.selected_id);
    const bool has_model = at >= 0;
    const rt::LightEntry model = has_model ? core::at(file.lights, static_cast<std::size_t>(at)) : rt::LightEntry{};
    std::vector<std::string> gone;
    std::size_t changed = 0;
    for (const SurfaceHit& copy : st.copies) {
        const std::string copy_id = copy.light != rt_light_world::kNoLightHere && copy.light < before.lights.size()
                                        ? core::at(before.lights, copy.light).id
                                        : std::string();
        if (!has_model) {
            if (!copy_id.empty()) {
                gone.push_back(copy_id);
            }
            continue;
        }
        if (copy.piece.triangles.empty()) {
            continue;
        }
        const int ci = copy_id.empty() ? -1 : light_index(file, copy_id);
        if (ci < 0) {
            rt::LightEntry made = new_light(file, copy);
            take_settings(model, &made);
            st.touched.insert(made.id);
            file.lights.push_back(std::move(made));
            ++changed;
            continue;
        }
        rt::LightEntry& light = core::at(file.lights, static_cast<std::size_t>(ci));
        if (light.id != model.id) {
            take_settings(model, &light);
        }
        // (the copy's fixture made the part: its triangles out of the light, the part's in)
        (void)remove_part(&light, copy, copy.fixture, copy.lit.centroids);
        add_part(&light, copy, copy.piece);
        light.by_hand = true;
        st.touched.insert(light.id);
        changed += light.id != model.id ? 1U : 0U; // (the selected lamp itself isn't counted as set)
    }
    for (rt::LightEntry& light : file.lights) {
        if (std::ranges::find(gone, light.id) != gone.end()) {
            light.off = true; // (kept as a hand mark: not deleted, so a redraft can't bring the lamp back)
            light.by_hand = true;
        }
    }
    push_undo(before);
    commit(std::move(file));
    st.message = has_model ? text::format("%zu LAMPS SET", changed) : text::format("%zu LAMPS OFF", gone.size());
    st.copies.clear();
    return st.message;
}

// SAVE: the file written again (every edit is written as it is made - this only writes it once more).
std::string op_save()
{
    State& st = state();
    const std::string why = rt_light_world::save_light_file();
    st.message = why.empty() ? "SAVED" : why;
    return st.message;
}

// OUTSIDE LIGHT: whether the sun, the moon and the sky light the level (the file's `"outside": "none"` when they don't - a
// sealed interior). Written at once like every edit.
std::string op_outside(bool lit)
{
    State& st = state();
    rt::LightFile before = file_now();
    if (before.outside_none == !lit) {
        return lit ? "OUTSIDE ALREADY LIGHTS IT" : "OUTSIDE ALREADY OFF";
    }
    rt::LightFile file = before;
    file.outside_none = !lit;
    push_undo(std::move(before));
    commit(std::move(file));
    st.message = lit ? "OUTSIDE LIGHT ON" : "OUTSIDE LIGHT OFF";
    return st.message;
}

// CARDS (round REMASTER): the level's light cards by the draft's rule (rt_light_world rule_cards) - listed, or all put in
// the file's `cards.hide` (one edit, one UNDO step): what a drafted level's file has from its draft, for a level that
// never had one. A card the file's `show` keeps stays shown.
std::string op_cards(bool hide)
{
    State& st = state();
    std::vector<std::string> cards;
    rt_light_world::rule_cards(&cards);
    rt::LightFile before = file_now();
    std::string listed;
    std::size_t added = 0;
    rt::LightFile file = before;
    for (const std::string& card : cards) {
        const bool hidden = std::ranges::find(before.hide, card) != before.hide.end();
        listed += (listed.empty() ? "" : " ") + card + (hidden ? "(hidden)" : "");
        if (hide && !hidden) {
            file.hide.push_back(card);
            ++added;
        }
    }
    if (hide && added != 0) {
        std::ranges::sort(file.hide);
        push_undo(std::move(before));
        commit(std::move(file));
    }
    st.message = text::format("%zu LIGHT CARDS%s", cards.size(), hide ? text::format(", %zu NOW HIDDEN", added).c_str() : "");
    return st.message + (listed.empty() ? "" : ": " + listed);
}

// LEAK CHECK (design 5): a fan of rays from the camera - over the whole sphere and through every cell of a dense grid over
// the picture (a thin crack in view is hit by the picture's rays, not by a sphere's few) - and the share that escape the
// level: they hit nothing opaque (what stops light: kLeakBlockers), so the sun and the sky light whatever they reach.
// Cut-outs count as what they are: a grate's holes let a ray through. A gap is placed in the world by the surfaces the
// escaping rays' neighbours hit; the escaping rays are kept to be drawn.
constexpr uint32_t kLeakBlockers = 0x11; // (the opaque level geometry - the TLAS's instance mask the shadows and the sun use;
                                         // glass and halo cards don't stop light, so they don't seal a hall - and (round
                                         // GLAZING) the light file's seals, 0x10: a sealed gap no longer leaks)
constexpr std::size_t kLeakSphereRays = 16384;
constexpr std::size_t kLeakViewColumns = 768;
constexpr std::size_t kLeakViewRows = 432;
constexpr std::size_t kLeakPlaced = 512;  // (the escaping rays whose gap is placed: at most this many)
constexpr std::size_t kLeakDrawn = 360;   // (the escaping rays drawn: at most this many lines)
constexpr float kLeakLine = 900.0F;       // (a drawn line's length: units)
constexpr float kLeakCell = 120.0F;       // (gaps within a cell this wide are one place)

rt::ProbeRequest leak_ray(const Vec3& origin, const Vec3& direction)
{
    rt::ProbeRequest ray = probe_of(origin, direction);
    ray.cull_mask = kLeakBlockers;
    return ray;
}

// BLOCKED (round REMASTER): the lights whose light never leaves their own fixture - each light's triangles (up to
// kBlockedTriangles of them, spread over the list) send light_file.h's way-out rays; a ray leaves when nothing opaque
// stops it within kWayOutReach. A light with fewer than kBlockedShare of its rays leaving is tagged on the wrong side,
// sits behind its own lens, or lights the room only by what its housing bounces: listed with its count.
constexpr std::size_t kBlockedTriangles = 48;
constexpr double kBlockedShare = 0.05;
std::string op_blocked()
{
    State& st = state();
    rt::RayTracing* tracer = rt::ray_tracing();
    if (tracer == nullptr) {
        st.message = "NO RAYS TO CHECK WITH";
        return st.message;
    }
    const rt::LightFile file = file_now();
    std::vector<std::vector<rt_light_world::Triangle>> per_light;
    rt_light_world::light_triangles(&per_light);
    std::vector<rt::ProbeRequest> rays;
    std::vector<std::pair<std::size_t, std::size_t>> spans; // (per light: its first ray, its rays)
    std::vector<rt::WayOutRay> fan;
    for (std::size_t li = 0; li < per_light.size() && li < file.lights.size(); ++li) {
        const std::vector<rt_light_world::Triangle>& triangles = core::at(per_light, li);
        const std::size_t step = std::max<std::size_t>(1, triangles.size() / kBlockedTriangles);
        const std::size_t first = rays.size();
        for (std::size_t ti = 0; ti < triangles.size(); ti += step) {
            fan.clear();
            rt::way_out_rays(core::at(triangles, ti), core::at(file.lights, li).faces, &fan);
            for (const rt::WayOutRay& ray : fan) {
                rays.push_back({.origin = ray.origin, .direction = ray.direction, .max_distance = rt::kWayOutReach, .cull_mask = kLeakBlockers,
                                .cutouts = true});
            }
        }
        spans.emplace_back(first, rays.size() - first);
    }
    std::vector<rt::ProbeResult> answers;
    tracer->probe_many(rays, &answers);
    if (answers.size() != rays.size()) {
        st.message = "THE RAYS WERE NOT TRACED";
        return st.message;
    }
    std::string listed;
    std::size_t blocked = 0;
    for (std::size_t li = 0; li < spans.size(); ++li) {
        const auto [first, count] = core::at(spans, li);
        if (count == 0) {
            continue; // (matches nothing now: the stale report's)
        }
        std::size_t leaving = 0;
        for (std::size_t r = first; r < first + count; ++r) {
            leaving += core::at(answers, r).hit ? 0U : 1U;
        }
        if (static_cast<double>(leaving) < kBlockedShare * static_cast<double>(count)) {
            ++blocked;
            listed += text::format("%s%s (%zu of %zu rays leave it)", listed.empty() ? "" : ", ", core::at(file.lights, li).id.c_str(),
                                   leaving, count);
        }
    }
    st.message = blocked == 0 ? "EVERY LIGHT GETS OUT" : text::format("%zu LIGHTS SHINE INTO THEIR OWN FIXTURE", blocked);
    return st.message + (listed.empty() ? "" : ": " + listed);
}

// LUX (round REMASTER2): the light the level's lamps give a point - what a lighting plan is judged by. Direct: every
// light that is on, its matched triangles as light_file.h's illuminance samples, each sample's ray to the point traced
// (what stops light: kLeakBlockers, cut-outs' holes open) - luminance x the weights seen, per light and summed by the
// lights' names' stems ("pendant-07" -> pendant). First bounce: kLuxBounceRays directions over the point's hemisphere,
// cosine-spread; each meets a surface, whose own direct light (the same sum, there, on its facing found from two rays
// beside it) x its albedo (the renderers' own - ProbeRequest::albedo) is what it sends back: the mean of that is the
// bounce's lux. The lamps only - no sun, moon or sky -, and no light after the first bounce: a floor.
constexpr std::size_t kLuxBounceRays = 192;
constexpr float kLuxLift = 0.5F;      // (a ray starts this far off its surface, and stops this far short of the lamp)
constexpr float kLuxBeside = 0.004F;  // (the two rays beside a bounce ray: this far off its direction)

struct LuxPoint {
    Vec3 at{};
    Vec3 normal{};
};
struct LuxAsk {
    std::size_t point = 0;
    std::size_t light = 0;
    double weight = 0.0;
};

// The rays from each point to every lit light's samples, and what each stands for.
void lux_rays(const std::vector<LuxPoint>& points, const std::vector<std::vector<rt_light_world::Triangle>>& per_light,
              const rt::LightFile& file, const std::vector<rt_light_world::LightNow>& now, std::vector<rt::ProbeRequest>* rays,
              std::vector<LuxAsk>* asks)
{
    std::vector<rt::LuxSample> samples;
    for (std::size_t pi = 0; pi < points.size(); ++pi) {
        const LuxPoint& point = core::at(points, pi);
        const Vec3 origin{point.at[0] + (point.normal[0] * kLuxLift), point.at[1] + (point.normal[1] * kLuxLift),
                          point.at[2] + (point.normal[2] * kLuxLift)};
        for (std::size_t li = 0; li < per_light.size() && li < file.lights.size() && li < now.size(); ++li) {
            const double luminance = static_cast<double>(core::at(now, li).luminance) * static_cast<double>(core::at(now, li).on);
            if (!(luminance > 0.0)) {
                continue;
            }
            samples.clear();
            for (const rt_light_world::Triangle& triangle : core::at(per_light, li)) {
                rt::illuminance_samples(triangle, core::at(file.lights, li).faces, origin, point.normal, &samples);
            }
            for (const rt::LuxSample& sample : samples) {
                const Vec3 to = minus(sample.from, origin);
                const float distance = length(to);
                if (!(distance > 2.0F * kLuxLift)) {
                    continue;
                }
                rays->push_back({.origin = origin,
                                 .direction = {to[0] / distance, to[1] / distance, to[2] / distance},
                                 .max_distance = distance - kLuxLift,
                                 .cull_mask = kLeakBlockers,
                                 .cutouts = true});
                asks->push_back({.point = pi, .light = li, .weight = sample.weight * luminance});
            }
        }
    }
}

std::string light_stem(const std::string& id)
{
    std::size_t end = id.size();
    while (end > 0 && (std::isdigit(static_cast<unsigned char>(core::at(id, end - 1))) != 0)) {
        --end;
    }
    while (end > 0 && core::at(id, end - 1) == '-') {
        --end;
    }
    return end == 0 ? id : id.substr(0, end);
}

std::string op_lux(const Vec3& at, Vec3 normal)
{
    State& st = state();
    rt::RayTracing* tracer = rt::ray_tracing();
    const float size = length(normal);
    if (tracer == nullptr || !(size > 0.0F)) {
        st.message = tracer == nullptr ? "NO RAYS TO MEASURE WITH" : "NO FACING";
        return st.message;
    }
    for (float& c : normal) {
        c /= size;
    }
    const rt::LightFile file = file_now();
    std::vector<std::vector<rt_light_world::Triangle>> per_light;
    rt_light_world::light_triangles(&per_light);
    std::vector<rt_light_world::LightNow> now;
    rt_light_world::lights_now(&now);
    // the point's own direct light
    std::vector<LuxPoint> points{{.at = at, .normal = normal}};
    std::vector<rt::ProbeRequest> rays;
    std::vector<LuxAsk> asks;
    lux_rays(points, per_light, file, now, &rays, &asks);
    std::vector<rt::ProbeResult> answers;
    tracer->probe_many(rays, &answers);
    if (answers.size() != rays.size()) {
        st.message = "THE RAYS WERE NOT TRACED";
        return st.message;
    }
    std::vector<std::pair<std::string, double>> stems;
    double direct = 0.0;
    for (std::size_t i = 0; i < asks.size(); ++i) {
        const rt::ProbeResult& answer = core::at(answers, i);
        if (answer.hit) {
            continue;
        }
        const double lux = core::at(asks, i).weight * static_cast<double>(answer.seen_through);
        direct += lux;
        const std::string stem = light_stem(core::at(file.lights, core::at(asks, i).light).id);
        auto found = std::ranges::find_if(stems, [&](const auto& s) { return s.first == stem; });
        if (found == stems.end()) {
            stems.emplace_back(stem, 0.0);
            found = std::prev(stems.end());
        }
        found->second += lux;
    }
    // the first bounce: the hemisphere's directions (cosine-spread, a fixed spiral), each with two rays beside it
    Vec3 u = cross(normal, std::abs(normal[1]) < 0.9F ? Vec3{0.0F, 1.0F, 0.0F} : Vec3{1.0F, 0.0F, 0.0F});
    const float u_size = length(u);
    for (float& c : u) {
        c /= u_size;
    }
    const Vec3 v = cross(normal, u);
    const Vec3 origin{at[0] + (normal[0] * kLuxLift), at[1] + (normal[1] * kLuxLift), at[2] + (normal[2] * kLuxLift)};
    std::vector<rt::ProbeRequest> fan;
    constexpr float kGolden = 2.39996323F;
    for (std::size_t k = 0; k < kLuxBounceRays; ++k) {
        const float share = (static_cast<float>(k) + 0.5F) / static_cast<float>(kLuxBounceRays);
        const float across = std::sqrt(share);
        const float up = std::sqrt(1.0F - share);
        const float turn = kGolden * static_cast<float>(k);
        const Vec3 d{(u[0] * across * std::cos(turn)) + (v[0] * across * std::sin(turn)) + (normal[0] * up),
                     (u[1] * across * std::cos(turn)) + (v[1] * across * std::sin(turn)) + (normal[1] * up),
                     (u[2] * across * std::cos(turn)) + (v[2] * across * std::sin(turn)) + (normal[2] * up)};
        for (const Vec3& beside : {Vec3{0.0F, 0.0F, 0.0F}, Vec3{u[0] * kLuxBeside, u[1] * kLuxBeside, u[2] * kLuxBeside},
                                   Vec3{v[0] * kLuxBeside, v[1] * kLuxBeside, v[2] * kLuxBeside}}) {
            Vec3 direction{d[0] + beside[0], d[1] + beside[1], d[2] + beside[2]};
            const float l = length(direction);
            for (float& c : direction) {
                c /= l;
            }
            fan.push_back({.origin = origin, .direction = direction, .max_distance = 100000.0F, .cull_mask = kLeakBlockers,
                           .cutouts = true, .albedo = true});
        }
    }
    std::vector<rt::ProbeResult> met;
    tracer->probe_many(fan, &met);
    std::vector<LuxPoint> surfaces;
    std::vector<double> albedo;
    if (met.size() == fan.size()) {
        for (std::size_t k = 0; k < kLuxBounceRays; ++k) {
            const rt::ProbeResult& centre = core::at(met, k * 3);
            const rt::ProbeResult& one = core::at(met, (k * 3) + 1);
            const rt::ProbeResult& two = core::at(met, (k * 3) + 2);
            if (!centre.hit) {
                continue; // (out of the level: no lamp's light comes back)
            }
            const auto where = [&](std::size_t ray, const rt::ProbeResult& hit) {
                const rt::ProbeRequest& r = core::at(fan, ray);
                return Vec3{r.origin[0] + (r.direction[0] * hit.distance), r.origin[1] + (r.direction[1] * hit.distance),
                            r.origin[2] + (r.direction[2] * hit.distance)};
            };
            const Vec3 p = where(k * 3, centre);
            const Vec3& d = core::at(fan, k * 3).direction;
            Vec3 facing{-d[0], -d[1], -d[2]};
            if (one.hit && two.hit) {
                Vec3 n = cross(minus(where((k * 3) + 1, one), p), minus(where((k * 3) + 2, two), p));
                const float l = length(n);
                // (the three hits on one flat surface: its facing, turned toward the point; an edge between them: the ray's)
                if (l > 0.0F && std::abs(one.distance - centre.distance) < 0.05F * centre.distance &&
                    std::abs(two.distance - centre.distance) < 0.05F * centre.distance) {
                    const float toward = ((n[0] * d[0]) + (n[1] * d[1]) + (n[2] * d[2])) < 0.0F ? 1.0F : -1.0F;
                    facing = {n[0] * toward / l, n[1] * toward / l, n[2] * toward / l};
                }
            }
            surfaces.push_back({.at = p, .normal = facing});
            albedo.push_back(static_cast<double>((0.2126F * centre.albedo[0]) + (0.7152F * centre.albedo[1]) + (0.0722F * centre.albedo[2])));
        }
    }
    rays.clear();
    asks.clear();
    lux_rays(surfaces, per_light, file, now, &rays, &asks);
    answers.clear();
    tracer->probe_many(rays, &answers);
    double bounce = 0.0;
    double mean_albedo = 0.0;
    if (answers.size() == rays.size()) {
        for (std::size_t i = 0; i < asks.size(); ++i) {
            const rt::ProbeResult& answer = core::at(answers, i);
            if (!answer.hit) {
                bounce += core::at(asks, i).weight * static_cast<double>(answer.seen_through) * core::at(albedo, core::at(asks, i).point);
            }
        }
        bounce /= static_cast<double>(kLuxBounceRays);
        for (const double a : albedo) {
            mean_albedo += a / static_cast<double>(std::max<std::size_t>(1, albedo.size()));
        }
    }
    std::ranges::sort(stems, [](const auto& a, const auto& b) { return a.second > b.second; });
    std::string by;
    for (const auto& [stem, lux] : stems) {
        if (lux >= 0.05) {
            by += text::format("%s%s %.1f", by.empty() ? "" : ", ", stem.c_str(), lux);
        }
    }
    st.message = text::format("%.1f LUX", direct + bounce);
    return text::format("lux at %.1f %.1f %.1f facing %.2f %.2f %.2f: %.1f = direct %.1f + first bounce %.1f (the lamps alone; "
                        "%zu of %zu bounce rays met a surface, mean albedo %.2f); direct by light: %s",
                        static_cast<double>(at[0]), static_cast<double>(at[1]), static_cast<double>(at[2]),
                        static_cast<double>(normal[0]), static_cast<double>(normal[1]), static_cast<double>(normal[2]),
                        direct + bounce, direct, bounce, surfaces.size(), kLuxBounceRays, mean_albedo, by.empty() ? "none" : by.c_str());
}

std::string leak_text(const Leaks& leaks, const std::vector<std::pair<Vec3, std::size_t>>& places)
{
    const auto percent = [](std::size_t part, std::size_t all) {
        return 100.0 * static_cast<double>(part) / static_cast<double>(std::max<std::size_t>(all, 1));
    };
    std::string out = text::format("%zu OF %zu RAYS ESCAPE (%.3f%%), %zu OF %zu IN VIEW (%.3f%%)", leaks.escaped, leaks.rays,
                                   percent(leaks.escaped, leaks.rays), leaks.view_escaped, leaks.view_rays,
                                   percent(leaks.view_escaped, leaks.view_rays));
    for (std::size_t i = 0; i < places.size() && i < 4; ++i) {
        const Vec3& c = core::at(places, i).first;
        out += text::format("; %zu RAYS AT (%.0f, %.0f, %.0f)", core::at(places, i).second, static_cast<double>(c[0]),
                            static_cast<double>(c[1]), static_cast<double>(c[2]));
    }
    return out;
}

std::string op_leaks()
{
    State& st = state();
    rt::RayTracing* tracer = rt::ray_tracing();
    const View view = st.view.get();
    if (tracer == nullptr || !view.valid) {
        st.message = "NO VIEW TO CHECK FROM";
        return st.message;
    }
    constexpr double kGolden = 2.39996322972865332; // (the golden angle: a Fibonacci sphere)
    const Vec3 origin = view.camera.position;
    std::vector<rt::ProbeRequest> rays;
    rays.reserve(kLeakSphereRays + (kLeakViewColumns * kLeakViewRows));
    for (std::size_t i = 0; i < kLeakSphereRays; ++i) {
        const double y = 1.0 - ((2.0 * (static_cast<double>(i) + 0.5)) / static_cast<double>(kLeakSphereRays));
        const double r = std::sqrt(std::max(0.0, 1.0 - (y * y)));
        const double a = kGolden * static_cast<double>(i);
        rays.push_back(leak_ray(origin, {static_cast<float>(r * std::cos(a)), static_cast<float>(y), static_cast<float>(r * std::sin(a))}));
    }
    // the picture's grid: each cell's ray (or none), by its place in the grid
    std::vector<std::size_t> grid(kLeakViewColumns * kLeakViewRows, SIZE_MAX);
    for (std::size_t row = 0; row < kLeakViewRows; ++row) {
        for (std::size_t column = 0; column < kLeakViewColumns; ++column) {
            Vec3 from{};
            Vec3 toward{};
            if (view_ray(view, (static_cast<float>(column) + 0.5F) / static_cast<float>(kLeakViewColumns),
                         (static_cast<float>(row) + 0.5F) / static_cast<float>(kLeakViewRows), &from, &toward)) {
                core::at(grid, (row * kLeakViewColumns) + column) = rays.size();
                rays.push_back(leak_ray(from, toward));
            }
        }
    }
    std::vector<rt::ProbeResult> answers;
    tracer->probe_many(rays, &answers);
    if (answers.size() != rays.size()) {
        st.message = "THE RAYS WERE NOT TRACED";
        return st.message;
    }
    const auto escapes = [&](std::size_t i) { return core::at(answers, i).traced && !core::at(answers, i).hit; };
    Leaks leaks;
    leaks.rays = rays.size();
    leaks.view_rays = kLeakViewColumns * kLeakViewRows;
    std::vector<std::pair<Vec3, Vec3>> all;
    std::vector<std::size_t> out_rays;
    for (std::size_t i = 0; i < rays.size(); ++i) {
        if (!escapes(i)) {
            continue;
        }
        ++leaks.escaped;
        if (i >= kLeakSphereRays) {
            ++leaks.view_escaped;
        }
        out_rays.push_back(i);
        const Vec3& d = core::at(rays, i).direction;
        all.emplace_back(origin, Vec3{origin[0] + (d[0] * kLeakLine), origin[1] + (d[1] * kLeakLine), origin[2] + (d[2] * kLeakLine)});
    }
    // where the gaps are: a ring of rays a third of a degree round an escaping ray hits the surfaces the gap is in - their
    // mean is the gap's place (a sample of the escaping rays - at most kLeakPlaced)
    std::map<std::array<int, 3>, std::pair<Vec3, std::size_t>> cells; // (cells of kLeakCell)
    {
        constexpr std::size_t kRing = 8;
        constexpr double kPi = 3.14159265358979323846;
        constexpr double kRingAngle = 0.35 * kPi / 180.0;
        std::vector<rt::ProbeRequest> ring;
        const std::size_t step = std::max<std::size_t>(1, out_rays.size() / kLeakPlaced);
        for (std::size_t oi = 0; oi < out_rays.size(); oi += step) {
            const Vec3& d = core::at(rays, core::at(out_rays, oi)).direction;
            const Vec3 up = std::abs(d[1]) < 0.9F ? Vec3{0.0F, 1.0F, 0.0F} : Vec3{1.0F, 0.0F, 0.0F};
            Vec3 u = cross(up, d);
            const float ul = length(u);
            u = {u[0] / ul, u[1] / ul, u[2] / ul};
            const Vec3 v = cross(d, u);
            for (std::size_t k = 0; k < kRing; ++k) {
                const double t = 2.0 * kPi * static_cast<double>(k) / static_cast<double>(kRing);
                const auto cu = static_cast<float>(std::cos(t) * std::sin(kRingAngle));
                const auto cv = static_cast<float>(std::sin(t) * std::sin(kRingAngle));
                const Vec3 dir{d[0] + (u[0] * cu) + (v[0] * cv), d[1] + (u[1] * cu) + (v[1] * cv), d[2] + (u[2] * cu) + (v[2] * cv)};
                const float l = length(dir);
                ring.push_back(leak_ray(origin, {dir[0] / l, dir[1] / l, dir[2] / l}));
            }
        }
        std::vector<rt::ProbeResult> ring_answers;
        tracer->probe_many(ring, &ring_answers);
        for (std::size_t g = 0; (g + 1) * kRing <= ring.size() && (g + 1) * kRing <= ring_answers.size(); ++g) {
            Vec3 sum{};
            float n = 0.0F;
            for (std::size_t k = 0; k < kRing; ++k) {
                const rt::ProbeResult& found = core::at(ring_answers, (g * kRing) + k);
                if (!found.traced || !found.hit) {
                    continue;
                }
                const rt::ProbeRequest& ray = core::at(ring, (g * kRing) + k);
                for (std::size_t c = 0; c < 3; ++c) {
                    core::at(sum, c) += core::at(ray.origin, c) + (core::at(ray.direction, c) * found.distance);
                }
                n += 1.0F;
            }
            if (n > 0.0F) {
                const Vec3 at{sum[0] / n, sum[1] / n, sum[2] / n};
                auto& cell = cells[{static_cast<int>(std::floor(at[0] / kLeakCell)), static_cast<int>(std::floor(at[1] / kLeakCell)),
                                    static_cast<int>(std::floor(at[2] / kLeakCell))}];
                for (std::size_t c = 0; c < 3; ++c) {
                    core::at(cell.first, c) += core::at(at, c);
                }
                ++cell.second;
            }
        }
    }
    std::vector<std::pair<Vec3, std::size_t>> places;
    for (const auto& [key, cell] : cells) {
        const auto n = static_cast<float>(cell.second);
        places.emplace_back(Vec3{cell.first[0] / n, cell.first[1] / n, cell.first[2] / n}, cell.second);
    }
    std::ranges::stable_sort(places, [](const auto& a, const auto& b) { return a.second > b.second; });
    leaks.origin = origin;
    const std::size_t stride = std::max<std::size_t>(1, all.size() / kLeakDrawn);
    for (std::size_t i = 0; i < all.size(); i += stride) {
        leaks.lines.push_back(core::at(all, i));
    }
    leaks.valid = true;
    leaks.text = leak_text(leaks, places);
    st.leaks = std::move(leaks);
    st.message = st.leaks.text;
    get_log("lights mode: LEAKS: %s", st.leaks.text.c_str());
    return st.leaks.text;
}

bool undo_last()
{
    State& st = state();
    if (st.undo.empty()) {
        return false;
    }
    rt::LightFile last = std::move(st.undo.back());
    st.undo.pop_back();
    commit(std::move(last));
    st.copies.clear();
    st.message = "UNDONE";
    return true;
}

// --- the marks ---

struct Projector {
    rt::Camera camera;
    std::array<float, 4> rect{};

    [[nodiscard]] std::array<float, 4> clip(const Vec3& p) const
    {
        std::array<float, 4> eye{};
        const std::array<float, 4> in{p[0], p[1], p[2], 1.0F};
        for (std::size_t j = 0; j < 4; ++j) {
            for (std::size_t i = 0; i < 4; ++i) {
                core::at(eye, j) += core::at(in, i) * core::at(core::at(camera.view, i), j);
            }
        }
        std::array<float, 4> out{};
        for (std::size_t j = 0; j < 4; ++j) {
            for (std::size_t i = 0; i < 4; ++i) {
                core::at(out, j) += core::at(eye, i) * core::at(core::at(camera.projection, i), j);
            }
        }
        return out;
    }
    [[nodiscard]] ImVec2 pixel(const std::array<float, 4>& c) const
    {
        return {rect[0] + (((c[0] / c[3]) * 0.5F) + 0.5F) * rect[2], rect[1] + (0.5F - ((c[1] / c[3]) * 0.5F)) * rect[3]};
    }
    bool segment(const Vec3& a, const Vec3& b, ImVec2* pa, ImVec2* pb) const
    {
        std::array<float, 4> ca = clip(a);
        std::array<float, 4> cb = clip(b);
        if (ca[3] < kNearW && cb[3] < kNearW) {
            return false;
        }
        if (ca[3] < kNearW || cb[3] < kNearW) {
            const float t = (kNearW - ca[3]) / (cb[3] - ca[3]);
            std::array<float, 4> cut{};
            for (std::size_t k = 0; k < 4; ++k) {
                core::at(cut, k) = core::at(ca, k) + (t * (core::at(cb, k) - core::at(ca, k)));
            }
            (ca[3] < kNearW ? ca : cb) = cut;
        }
        *pa = pixel(ca);
        *pb = pixel(cb);
        return true;
    }
    bool point(const Vec3& p, ImVec2* at) const
    {
        const std::array<float, 4> c = clip(p);
        if (c[3] < kNearW) {
            return false;
        }
        *at = pixel(c);
        return true;
    }
};

void draw_edges(const Projector& p, ImDrawList* list, const std::vector<std::pair<Vec3, Vec3>>& edges, ImU32 colour,
                float width)
{
    for (const auto& [a, b] : edges) {
        ImVec2 pa;
        ImVec2 pb;
        if (p.segment(a, b, &pa, &pb)) {
            list->AddLine(pa, pb, colour, width);
        }
    }
}

void draw_fill(const Projector& p, ImDrawList* list, const std::vector<Triangle>& triangles, ImU32 colour)
{
    for (const Triangle& t : triangles) {
        ImVec2 a;
        ImVec2 b;
        ImVec2 c;
        if (p.point(t[0], &a) && p.point(t[1], &b) && p.point(t[2], &c)) {
            list->AddTriangleFilled(a, b, c, colour);
        }
    }
}

void draw_piece(const Projector& p, ImDrawList* list, const std::vector<Triangle>& piece, ImU32 colour, float width)
{
    const Outline outline = outline_of(piece);
    draw_edges(p, list, outline.edges, colour, width);
}

void marks(ImDrawList* list, const std::array<float, 4>& rect, float scale)
{
    State& st = state();
    const View view = st.view.get();
    if (!view.valid || rect[2] <= 0.0F || rect[3] <= 0.0F) {
        return;
    }
    const rt_light_world::FileNow now = rt_light_world::light_file_now();
    if (now.file == nullptr) {
        return;
    }
    const Projector p{.camera = view.camera, .rect = rect};
    list->PushClipRect(ImVec2(rect[0], rect[1]), ImVec2(rect[0] + rect[2], rect[1] + rect[3]), true);
    const float width = 1.6F * scale;
    const int selected_at = st.selected_id.empty() ? -1 : light_index(*now.file, st.selected_id);
    struct Label {
        float distance;
        std::size_t light;
    };
    std::vector<Label> labels;
    for (std::size_t li = 0; li < st.outlines.size() && li < now.file->lights.size(); ++li) {
        const Outline& outline = core::at(st.outlines, li);
        if (outline.triangles.empty()) {
            continue;
        }
        const float distance = length(minus(outline.centre, view.camera.position));
        if (distance > kMarkFar) {
            continue;
        }
        const rt::LightEntry& light = core::at(now.file->lights, li);
        const bool off = light.off || (li < st.now.size() && core::at(st.now, li).on < kOffNow);
        const ImU32 edge = off ? IM_COL32(140, 140, 140, 255) : mark_colour(light, 255);
        draw_fill(p, list, outline.triangles, off ? IM_COL32(140, 140, 140, 60) : mark_colour(light, 70));
        draw_edges(p, list, outline.edges, edge, std::cmp_equal(selected_at, li) ? width * 2.2F : width);
        if (distance <= kLabelFar) {
            labels.push_back({.distance = distance, .light = li});
        }
    }
    for (const SurfaceHit& copy : st.copies) {
        draw_fill(p, list, copy.piece.triangles, IM_COL32(40, 220, 255, 50));
        draw_piece(p, list, copy.piece.triangles, IM_COL32(40, 220, 255, 255), width * 1.6F);
    }
    if (st.leaks.valid) {
        for (const auto& [from, to] : st.leaks.lines) {
            ImVec2 pa;
            ImVec2 pb;
            if (p.segment(from, to, &pa, &pb)) {
                list->AddLine(pa, pb, IM_COL32(255, 70, 30, 220), width);
                list->AddCircleFilled(pb, width * 1.6F, IM_COL32(255, 70, 30, 255)); // (seen from where it was cast, a line is a dot)
            }
        }
    }
    if (st.selected_valid) {
        const std::vector<Triangle>& piece =
            selected_at >= 0 && std::cmp_less(selected_at, st.outlines.size())
                ? core::at(st.outlines, static_cast<std::size_t>(selected_at)).triangles
                : st.selected.piece.triangles;
        draw_fill(p, list, piece, IM_COL32(255, 255, 255, 40));
        draw_piece(p, list, piece, IM_COL32(255, 255, 255, 255), width * 2.4F);
    }
    if (st.hover_valid) {
        // (exactly what a click takes: on a light's triangle with no modifier its light, else the part - yellow to select,
        // green to add, red to take out)
        const bool whole_light = st.hover_pick == Pick::kSelect && st.hover.light != rt_light_world::kNoLightHere;
        const std::vector<Triangle>& piece = whole_light ? st.hover.lit.triangles : st.hover.piece.triangles;
        const ImU32 colour = st.hover_pick == Pick::kAdd      ? IM_COL32(80, 240, 90, 255)
                             : st.hover_pick == Pick::kRemove ? IM_COL32(255, 70, 60, 255)
                             : st.hover_pick == Pick::kOnly   ? IM_COL32(60, 200, 255, 255)
                                                              : IM_COL32(255, 225, 40, 255);
        draw_fill(p, list, piece, (colour & 0x00FFFFFFU) | (60U << 24U));
        draw_piece(p, list, piece, colour, width * 1.8F);
    }
    std::ranges::sort(labels, [](const Label& a, const Label& b) { return a.distance < b.distance; });
    for (std::size_t i = 0; i < labels.size() && i < kMostLabels; ++i) {
        const std::size_t li = core::at(labels, i).light;
        ImVec2 at;
        if (p.point(core::at(st.outlines, li).centre, &at)) {
            const std::string& id = core::at(now.file->lights, li).id;
            list->AddText(ImVec2(at.x + 1.0F, at.y + 1.0F), IM_COL32(0, 0, 0, 220), id.c_str());
            list->AddText(at, IM_COL32(255, 255, 255, 255), id.c_str());
        }
    }
    list->PopClipRect();
}

// --- the panel ---

void heading(const char* text)
{
    ImGui::Spacing();
    ImGui::TextDisabled("%s", text);
}

// A row of choices: the one chosen lit; returns the one clicked (-1 none).
int choices(const char* id, const std::vector<const char*>& labels, int chosen, const std::vector<bool>& enabled = {})
{
    int clicked = -1;
    ImGui::PushID(id);
    for (std::size_t i = 0; i < labels.size(); ++i) {
        if (i > 0) {
            ImGui::SameLine();
        }
        const bool on = std::cmp_equal(chosen, i);
        const bool can = enabled.empty() || core::at(enabled, i);
        ImGui::BeginDisabled(!can);
        if (on) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        if (ImGui::Button(core::at(labels, i))) {
            clicked = static_cast<int>(i);
        }
        if (on) {
            ImGui::PopStyleColor();
        }
        ImGui::EndDisabled();
    }
    ImGui::PopID();
    return clicked;
}

void light_controls(const rt::LightFile& file, const rt::LightEntry& light)
{
    State& st = state();
    const int at = light_index(file, light.id);
    const rt_light_world::LightNow now =
        at >= 0 && std::cmp_less(at, st.now.size()) ? core::at(st.now, static_cast<std::size_t>(at)) : rt_light_world::LightNow{};
    // COLOUR
    heading("COLOUR");
    const int kind = light.kelvin_given ? 0 : 1;
    if (const int picked = choices("colour", {"KELVIN", "PICK"}, kind); picked >= 0 && picked != kind) {
        (void)edit_selected(
            [picked](rt::LightEntry* l) {
                if (picked == 0) {
                    l->kelvin = kNewKelvin;
                    l->kelvin_given = true;
                } else {
                    l->rgb = rt::light_chromaticity(*l);
                    l->kelvin_given = false;
                }
            },
            true);
    }
    if (light.kelvin_given) {
        float kelvin = std::clamp(light.kelvin, kLeastKelvin, kMostKelvin);
        ImGui::SetNextItemWidth(-1.0F);
        const bool moved = ImGui::SliderFloat("##kelvin", &kelvin, kLeastKelvin, kMostKelvin, "%.0f K");
        const bool started = ImGui::IsItemActivated();
        if (moved) {
            (void)op_kelvin(kelvin, started);
        } else if (started) {
            push_undo(file);
        }
        ImGui::TextDisabled("WARM 2700   NEUTRAL 4000   DAYLIGHT 6500");
    } else {
        std::array<float, 3> rgb = light.rgb;
        const float most = std::max({rgb[0], rgb[1], rgb[2], 1e-6F});
        for (float& c : rgb) {
            c /= most;
        }
        const bool moved = ImGui::ColorEdit3("##rgb", rgb.data(), ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_Float);
        const bool started = ImGui::IsItemActivated();
        if (moved && std::max({rgb[0], rgb[1], rgb[2]}) > 0.0F) {
            (void)edit_selected([rgb](rt::LightEntry* l) { l->rgb = rgb; }, started);
        } else if (started) {
            push_undo(file);
        }
    }
    // BRIGHTNESS
    heading("BRIGHTNESS");
    const float shown_lumens = light.luminance_nits > 0.0F
                                   ? light.luminance_nits * 3.14159265F * static_cast<float>(now.drawn_m2)
                                   : light.flux_lm;
    float lumens = std::clamp(shown_lumens, kLeastLumens, kMostLumens);
    ImGui::SetNextItemWidth(-1.0F);
    const bool moved = ImGui::SliderFloat("##lumens", &lumens, kLeastLumens, kMostLumens, "%.0f lm",
                                          ImGuiSliderFlags_Logarithmic);
    const bool started = ImGui::IsItemActivated();
    if (moved) {
        (void)op_lumens(lumens, started);
    } else if (started) {
        push_undo(file);
    }
    for (std::size_t i = 0; i < kPresets.size(); ++i) {
        if (i > 0) {
            ImGui::SameLine();
        }
        if (ImGui::SmallButton(core::at(kPresets, i).label)) {
            (void)op_lumens(core::at(kPresets, i).lumens, true);
        }
    }
    ImGui::TextDisabled("%.0f cd/m2 over %.2f m2", static_cast<double>(now.luminance), now.drawn_m2);
    // GLOWS FROM
    heading("GLOWS FROM");
    const FaceChoices faces = face_choices(at);
    const int face = light.faces == rt::LightFaces::kBoth ? 2 : (light.faces == faces.first ? 0 : 1);
    const std::vector<const char*> face_labels =
        faces.words == FaceWords::kInsideOutside ? std::vector<const char*>{"INSIDE", "OUTSIDE", "BOTH"}
        : faces.words == FaceWords::kFrontBack   ? std::vector<const char*>{"FRONT", "BACK", "BOTH"}
                                                 : std::vector<const char*>{"DOWN", "UP", "BOTH"};
    if (const int picked = choices("faces", face_labels, face); picked >= 0 && picked != face) {
        (void)op_faces(picked);
    }
    // SHAPE
    heading("SHAPE");
    const int pattern = light.pattern == rt::LightPattern::kTexels ? 0 : 1;
    if (const int picked = choices("shape", {"LIT PARTS", "WHOLE"}, pattern); picked >= 0 && picked != pattern) {
        (void)op_pattern(picked == 0);
    }
    // ON
    heading("ON");
    const int switched =
        light.on.kind == rt::LightSwitchKind::kAlways ? 0 : (light.on.kind == rt::LightSwitchKind::kNode ? 2 : 1);
    const bool has_node = light.on.kind == rt::LightSwitchKind::kNode;
    if (const int picked = choices("on", {"ALWAYS", "AT NIGHT", "WITH THE LEVEL"}, switched, {true, true, has_node});
        picked >= 0 && picked != switched && picked != 2) {
        (void)op_switch(picked);
    }
    if (now.on < kOffNow) {
        ImGui::TextDisabled("OFF RIGHT NOW");
    }
    if (!light.draft.empty()) {
        ImGui::Spacing();
        ImGui::PushTextWrapPos(0.0F);
        ImGui::TextDisabled("%s", draft_note(light.draft).c_str());
        ImGui::PopTextWrapPos();
    }
}

void same_lamp()
{
    State& st = state();
    ImGui::Spacing();
    if (ImGui::Button("SAME LAMP EVERYWHERE")) {
        (void)op_same();
    }
    if (st.copies.empty()) {
        return;
    }
    ImGui::SameLine();
    if (ImGui::Button("APPLY TO ALL")) {
        (void)op_apply_all();
        return;
    }
    ImGui::TextDisabled("%zu COPIES", st.copies.size());
}

void lights_list(const rt::LightFile& file)
{
    State& st = state();
    heading("LIGHTS");
    std::vector<std::size_t> order(file.lights.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        core::at(order, i) = i;
    }
    const auto flux_of = [&](std::size_t li) {
        const rt::LightEntry& l = core::at(file.lights, li);
        const double drawn = li < st.now.size() ? core::at(st.now, li).drawn_m2 : 0.0;
        return l.luminance_nits > 0.0F ? static_cast<double>(l.luminance_nits) * 3.14159265 * drawn
                                       : static_cast<double>(l.flux_lm);
    };
    std::ranges::stable_sort(order, [&](std::size_t a, std::size_t b) { return flux_of(a) > flux_of(b); });
    const float height = ImGui::GetTextLineHeightWithSpacing() * 10.0F;
    if (ImGui::BeginTable("##lights", 2, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg, ImVec2(0.0F, height))) {
        ImGui::TableSetupColumn("##id", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("##lm", ImGuiTableColumnFlags_WidthFixed);
        for (const std::size_t li : order) {
            const rt::LightEntry& light = core::at(file.lights, li);
            const bool stale = li < st.now.size() && core::at(st.now, li).stale;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (stale) {
                ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 80, 80, 255));
            }
            ImGui::PushID(static_cast<int>(li));
            if (ImGui::Selectable(light.id.c_str(), light.id == st.selected_id, ImGuiSelectableFlags_SpanAllColumns)) {
                select_light(file, li);
            }
            ImGui::PopID();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(lumens_text(static_cast<float>(flux_of(li))).c_str());
            if (stale) {
                ImGui::PopStyleColor();
            }
        }
        ImGui::EndTable();
    }
}

void panel_body()
{
    State& st = state();
    const rt_light_world::FileNow now = rt_light_world::light_file_now();
    if (now.file == nullptr) {
        ImGui::TextDisabled("NO LEVEL");
        return;
    }
    const rt::LightFile file = file_now();
    // what the pointer is on
    if (st.hover_valid) {
        if (st.hover.light != rt_light_world::kNoLightHere && st.hover.light < file.lights.size()) {
            const rt::LightEntry& l = core::at(file.lights, st.hover.light);
            ImGui::Text("%s  %s", l.id.c_str(), lumens_text(l.flux_lm).c_str());
            if (!l.draft.empty()) {
                ImGui::PushTextWrapPos(0.0F);
                ImGui::TextDisabled("%s", draft_note(l.draft).c_str());
                ImGui::PopTextWrapPos();
            }
        } else {
            ImGui::Text("NO LIGHT");
            ImGui::TextDisabled("%s %08x  MATERIAL %08x", st.hover.object ? "OBJECT" : "SECTOR", st.hover.sector,
                                st.hover.material);
        }
    } else {
        ImGui::TextDisabled("POINT AT A LAMP");
    }
    ImGui::Separator();
    // (round LD4c) how a click takes a part
    heading("PICK");
    if (const int picked = choices("pick", {"PART", "WHOLE PIECE"}, st.whole ? 1 : 0); picked >= 0) {
        st.whole = picked == 1;
    }
    ImGui::BeginDisabled(st.whole);
    ImGui::SetNextItemWidth(-1.0F);
    ImGui::SliderFloat("##crease", &st.crease, 1.0F, 179.0F, "EDGE ANGLE %.0f");
    ImGui::EndDisabled();
    ImGui::TextDisabled("SHIFT-CLICK ADD   CTRL-CLICK TAKE OUT   ALT-CLICK ONLY THIS");
    ImGui::Separator();
    // the selection
    if (st.selected_valid) {
        rt::LightFile scratch = file;
        const rt::LightEntry* light = selected_light(&scratch);
        bool glows = light != nullptr;
        ImGui::Text("%s", light != nullptr ? light->id.c_str()
                                           : text::format("NOT A LIGHT - %zu TRIANGLES", st.selected.piece.triangles.size()).c_str());
        glows = light != nullptr && !light->off;
        if (ImGui::Checkbox("GLOWS", &glows)) {
            (void)op_glows(glows);
        } else if (light != nullptr) {
            light_controls(file, *light);
        }
        same_lamp();
    } else {
        ImGui::TextDisabled("CLICK A SURFACE");
    }
    ImGui::Separator();
    lights_list(file);
    ImGui::Separator();
    bool outside = !file.outside_none;
    if (ImGui::Checkbox("OUTSIDE LIGHT", &outside)) {
        (void)op_outside(outside);
    }
    ImGui::SameLine();
    if (ImGui::Button("LEAK CHECK")) {
        (void)op_leaks();
    }
    if (st.leaks.valid) {
        ImGui::PushTextWrapPos(0.0F);
        ImGui::TextDisabled("%s", st.leaks.text.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::Separator();
    ImGui::BeginDisabled(st.undo.empty());
    if (ImGui::Button("UNDO")) {
        (void)undo_last();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("%s", now.edited ? "NOT SAVED" : "SAVED AS YOU GO");
    if (!st.message.empty()) {
        ImGui::TextDisabled("%s", st.message.c_str());
    }
}

void the_pointer(float across, float down, bool click, Pick pick);

// The console's `lights <verb> ...` (devtools/console.cpp) - the same operations as the panel's.
std::string console(const std::string& args)
{
    State& st = state();
    std::istringstream in(args);
    std::string verb;
    in >> verb;
    refresh();
    const rt::LightFile file = file_now();
    if (verb == "select") {
        std::string id;
        in >> id;
        const int at = light_index(file, id);
        if (at < 0) {
            return "lights: no light " + id;
        }
        select_light(file, static_cast<std::size_t>(at));
        return "lights: selected " + id;
    }
    if (verb == "pick") {
        float across = -1.0F;
        float down = -1.0F;
        std::string how;
        in >> across >> down >> how;
        const Pick pick = how == "add"    ? Pick::kAdd
                           : how == "remove" ? Pick::kRemove
                           : how == "only"   ? Pick::kOnly
                                             : Pick::kSelect;
        st.message.clear();
        the_pointer(across, down, true, pick);
        if (!st.selected_valid) {
            return "lights: nothing there";
        }
        return text::format("lights: picked %s (%zu triangles of a %zu-triangle piece, %s %08x, material %08x) %s",
                            st.selected_id.empty() ? "NO LIGHT" : st.selected_id.c_str(), st.selected.piece.triangles.size(),
                            st.selected.fixture.triangles.size(), st.selected.object ? "object" : "sector",
                            st.selected.sector, st.selected.material, st.message.c_str());
    }
    if (verb == "angle") {
        float degrees = rt::kSmoothRegionDegrees;
        in >> degrees;
        st.crease = std::clamp(degrees, 1.0F, 179.0F);
        return text::format("lights: edge angle %.0f", static_cast<double>(st.crease));
    }
    if (verb == "whole") {
        std::string on;
        in >> on;
        st.whole = on != "off";
        return st.whole ? "lights: whole piece" : "lights: part";
    }
    if (verb == "glows") {
        std::string on;
        in >> on;
        return "lights: " + op_glows(on != "off");
    }
    if (verb == "up") {
        std::string which;
        in >> which;
        const int choice = which == "both" ? 2 : (which == "up" || which == "back" || which == "outside" ? 1 : 0);
        return op_faces(choice) ? "lights: lights up " + which : "lights: no light selected";
    }
    if (verb == "lumens") {
        float lumens = 0.0F;
        in >> lumens;
        return op_lumens(lumens, true) ? text::format("lights: %.0f lm", static_cast<double>(lumens))
                                       : "lights: no light selected";
    }
    if (verb == "kelvin") {
        float kelvin = 0.0F;
        in >> kelvin;
        return op_kelvin(kelvin, true) ? text::format("lights: %.0f K", static_cast<double>(kelvin))
                                       : "lights: no light selected";
    }
    if (verb == "same") {
        return text::format("lights: %zu copies", op_same());
    }
    if (verb == "apply") {
        return "lights: " + op_apply_all();
    }
    if (verb == "save") {
        return "lights: " + op_save();
    }
    if (verb == "outside") {
        std::string which;
        in >> which;
        return "lights: " + op_outside(which == "on");
    }
    if (verb == "cards") {
        std::string how;
        in >> how;
        return "lights: " + op_cards(how == "hide");
    }
    if (verb == "leaks") {
        return "lights: " + op_leaks();
    }
    if (verb == "blocked") {
        return "lights: " + op_blocked();
    }
    if (verb == "lux") {
        Vec3 at{};
        Vec3 normal{0.0F, 1.0F, 0.0F};
        if (!(in >> at[0] >> at[1] >> at[2])) {
            return "lights lux <x> <y> <z> [<nx> <ny> <nz>]";
        }
        Vec3 given{};
        if (in >> given[0] >> given[1] >> given[2]) {
            normal = given;
        }
        return "lights: " + op_lux(at, normal);
    }
    if (verb == "undo") {
        return undo_last() ? "lights: undone" : "lights: nothing to undo";
    }
    return "lights mode [on | off] | select <id> | pick <across> <down> [add | remove | only] | angle <degrees> | whole on | off | "
           "glows on | off | up down | up | inside | outside | both | lumens <lm> | kelvin <K> | same | apply | save | outside "
           "on | off | leaks | blocked | lux <x> <y> <z> [<nx> <ny> <nz>] | cards [hide] | undo";
}

// --- the photo host: the mode's own ImGui frame ---

bool begin_context(ImGuiContext** previous)
{
    State& st = state();
    *previous = ImGui::GetCurrentContext();
    if (st.context == nullptr) {
        if (st.failed) {
            return false;
        }
        st.context = ImGui::CreateContext();
        ImGui::SetCurrentContext(st.context);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        int height = 0;
        if (SDL_Window* window = sys::sdl_window()) {
            SDL_GetWindowSize(window, nullptr, &height);
        }
        st.scale = std::max(1.0F, static_cast<float>(height) / kBaseHeight);
        const frontend::ui_fonts::CompressedFont font = frontend::ui_fonts::inter_semi_bold();
        io.Fonts->AddFontFromMemoryCompressedTTF(font.data, font.size, kFontPixels * st.scale);
        io.Fonts->Build();
        ImGui::StyleColorsDark();
        ImGui::GetStyle().ScaleAllSizes(st.scale);
        if (!frontend::ui_backend::prepare_all()) {
            ImGui::DestroyContext(st.context);
            st.context = nullptr;
            st.failed = true;
            ImGui::SetCurrentContext(*previous);
            get_log("lights mode: ImGui couldn't start on the game's window / device - no panel");
            return false;
        }
    }
    ImGui::SetCurrentContext(st.context);
    return true;
}

class LightsMode final : public Mode {
public:
    [[nodiscard]] bool on() const override { return state().on; }
    [[nodiscard]] Host host() const override { return state().host; }
    void set_on(bool on, Host host) override
    {
        State& st = state();
        if (!st.listening) {
            rt::add_view_listener(&st.view);
            st.listening = true;
        }
        if (on == st.on && host == st.host) {
            return;
        }
        if (!on && st.ticket != 0) {
            if (rt::RayTracing* tracer = rt::ray_tracing(); tracer != nullptr) {
                tracer->probe_forget(st.ticket);
            }
            st.ticket = 0;
        }
        st.on = on;
        st.host = host;
        st.hover_valid = false;
        st.version = 0;
        get_log("lights mode: %s (%s)", on ? "on" : "off", host == Host::kPhoto ? "photo mode" : "the level editor");
    }
    void pointer(float across, float down, bool click, Pick pick) override
    {
        State& st = state();
        rt::RayTracing* tracer = rt::ray_tracing();
        if (!st.on || tracer == nullptr) {
            return;
        }
        st.hover_pick = pick;
        if (st.ticket != 0) {
            std::vector<rt::ProbeResult> answers;
            if (tracer->probe_ready(st.ticket, &answers)) {
                st.ticket = 0;
                const rt::ProbeResult found = answers.empty() ? rt::ProbeResult{} : answers.front();
                if (!found.traced || !found.hit) {
                    st.hover_valid = false;
                } else if (!st.hover_valid || found.mesh != st.hover_mesh || found.primitive != st.hover_primitive ||
                           st.hover_version != rt_light_world::lights_version() || st.hover_rule != pick_rule()) {
                    st.hover_valid = hit_of(found, &st.hover);
                    st.hover_mesh = found.mesh;
                    st.hover_primitive = found.primitive;
                    st.hover_version = rt_light_world::lights_version();
                    st.hover_rule = pick_rule();
                }
            }
        }
        if (across < 0.0F || across > 1.0F || down < 0.0F || down > 1.0F) {
            st.hover_valid = false;
            return;
        }
        Vec3 origin{};
        Vec3 direction{};
        if (!view_ray(st.view.get(), across, down, &origin, &direction)) {
            return;
        }
        const rt::ProbeRequest ray = probe_of(origin, direction);
        if (click) {
            SurfaceHit hit;
            if (hit_of(tracer->probe(ray), &hit)) {
                (void)op_pick(hit, pick);
            } else if (pick == Pick::kSelect) {
                st.selected_valid = false;
                st.selected_id.clear();
                st.copies.clear();
            }
            return;
        }
        if (st.ticket == 0) {
            st.ticket = tracer->probe_later(std::span<const rt::ProbeRequest>(&ray, 1));
        }
    }
    void lights_panel(float scale) override
    {
        State& st = state();
        if (!st.on) {
            return;
        }
        refresh();
        bool open = true;
        // (as tall as its content, never taller than the window: past that it scrolls)
        const float most = std::max(200.0F * scale, ImGui::GetIO().DisplaySize.y - (24.0F * scale));
        ImGui::SetNextWindowSizeConstraints(ImVec2(360.0F * scale, 0.0F), ImVec2(360.0F * scale, most));
        if (ImGui::Begin("LIGHTS", &open, ImGuiWindowFlags_AlwaysAutoResize)) {
            panel_body();
        }
        ImGui::End();
        if (!open) {
            set_on(false, st.host);
        }
    }
    void draw_marks(ImDrawList* list, const std::array<float, 4>& view) override
    {
        State& st = state();
        if (!st.on || list == nullptr) {
            return;
        }
        refresh();
        marks(list, view, st.host == Host::kPhoto ? st.scale : 1.0F);
    }
    bool take_jump(std::array<float, 3>* eye, std::array<float, 3>* target) override
    {
        State& st = state();
        if (!st.jump) {
            return false;
        }
        st.jump = false;
        *eye = st.jump_eye;
        *target = st.jump_target;
        return true;
    }
    bool undo() override { return state().on && undo_last(); }
    std::string command(const std::string& args) override { return console(args); }
    [[nodiscard]] bool panel_has_mouse() const override
    {
        const State& st = state();
        if (!st.on || st.host != Host::kPhoto || st.context == nullptr) {
            return false;
        }
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(st.context);
        const bool has = ImGui::GetIO().WantCaptureMouse;
        ImGui::SetCurrentContext(previous);
        return has;
    }
};

LightsMode& the_mode()
{
    static core::NoDestroy<LightsMode> made;
    return made.get();
}

void the_pointer(float across, float down, bool click, Pick pick) { the_mode().pointer(across, down, click, pick); }

// Photo mode's frame: the marks over the picture, the panel at the right, the pointer the mouse's.
void draw_photo()
{
    State& st = state();
    if (!st.on || st.host != Host::kPhoto || ext::picture_wanted()) {
        return;
    }
    const View view = st.view.get();
    ImGuiContext* previous = nullptr;
    if (!begin_context(&previous)) {
        return;
    }
    frontend::ui_backend::new_frame();
    ImGui::NewFrame();
    const ImGuiIO& io = ImGui::GetIO();
    int back_width = 0;
    int back_height = 0;
    frontend::ui_backend::back_buffer_size({.width = &back_width, .height = &back_height});
    const float sx = back_width > 0 ? io.DisplaySize.x / static_cast<float>(back_width) : 1.0F;
    const float sy = back_height > 0 ? io.DisplaySize.y / static_cast<float>(back_height) : 1.0F;
    std::array<float, 4> rect{0.0F, 0.0F, io.DisplaySize.x, io.DisplaySize.y};
    if (view.valid && view.output[2] != 0U && view.output[3] != 0U) {
        rect = {static_cast<float>(view.output[0]) * sx, static_cast<float>(view.output[1]) * sy,
                static_cast<float>(view.output[2]) * sx, static_cast<float>(view.output[3]) * sy};
    }
    const ImVec2 mouse = io.MousePos;
    const bool over_panel = io.WantCaptureMouse;
    const Pick pick = io.KeyCtrl    ? Pick::kRemove
                      : io.KeyShift ? Pick::kAdd
                      : io.KeyAlt   ? Pick::kOnly
                                    : Pick::kSelect;
    the_mode().pointer(over_panel ? -1.0F : (mouse.x - rect[0]) / rect[2], over_panel ? -1.0F : (mouse.y - rect[1]) / rect[3],
                       !over_panel && ImGui::IsMouseClicked(ImGuiMouseButton_Left), pick);
    the_mode().draw_marks(ImGui::GetBackgroundDrawList(), rect);
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - (12.0F * st.scale), 12.0F * st.scale), ImGuiCond_FirstUseEver,
                            ImVec2(1.0F, 0.0F));
    ImGui::SetNextWindowBgAlpha(0.88F);
    the_mode().lights_panel(st.scale);
    ImGui::Render();
    frontend::ui_backend::render();
    ImGui::SetCurrentContext(previous);
    ext::note_drawn_over_picture();
}

void handle_event(const input::Event& event)
{
    State& st = state();
    if (!st.on || st.host != Host::kPhoto || st.context == nullptr) {
        return;
    }
    if (event.type == input::EventType::kKeyDown && !event.repeat && event.key == SDL_SCANCODE_Z &&
        (event.modifiers & SDL_KMOD_CTRL) != 0) {
        (void)undo_last();
        return;
    }
    if (event.native != nullptr) {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(st.context);
        frontend::ui_backend::process_event(event.native);
        ImGui::SetCurrentContext(previous);
    }
}

class LightsModeExtension final : public ext::Extension {
public:
    void prepare_input() override { input::add_event_handler(handle_event); }
    void draw_over_frame() override { draw_photo(); }
    bool draws_over_clean_picture() override { return state().on && state().host == Host::kPhoto; }
    void device_lost() override
    {
        State& st = state();
        if (st.context == nullptr) {
            return;
        }
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(st.context);
        frontend::ui_backend::invalidate_context_objects();
        ImGui::SetCurrentContext(previous);
    }
};

} // namespace

ext::Extension& extension()
{
    static core::NoDestroy<LightsModeExtension> made;
    set_mode(&the_mode());
    return made.get();
}

} // namespace render::lights_mode
