// NOT ORIGINAL - the lamp inventory and its debug view (see lamp_inventory.h).
#include "render_pc/draft/lamp_inventory.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "engine/ext/extension.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "engine/gfx/engine_geom.h"
#include "engine/gfx/engine_parts.h"
#include "engine/gfx/engine_scene.h"
#include "engine/gfx/game_hooks.h"
#include "engine/gfx/draft/lamp_fixtures.h"
#include "engine/gfx/light_file.h"
#include "engine/gfx/draft/relit_data.h"
#include "engine/gfx/rt_lights.h"
#include "engine/gfx/draft/rt_relit.h"
#include "engine/gfx/rt_scene.h"
#include "engine/gfx/rt_sky.h"
#include "engine/gfx/rt_sun.h"
#include "engine/gfx/sector.h"
#include "engine/gfx/surface_material.h"
#include "engine/gfx/texel_decode.h"
#include "engine/lists/key_map.h"
#include "engine/memory/arena_alloc.h"
#include "engine/script/names.h"
#include "engine/ui/ui_backend.h"
#include "engine/ui/ui_fonts.h"
#include "platform/platform_config.h"
#include "platform/process_flags.h"
#include "platform/run_log.h"
#include "platform/sdl_window.h"
#include "render_pc/bitmap_texture.h"
#include "render_pc/geom.h"
#include "render_pc/rt_record.h"
#include "render_pc/draft/relit_draft_world.h"
#include "render_pc/rt_light_world.h"
#include "render_pc/sub_mesh.h"

namespace render::lamp_inventory {

namespace {

using rt::Vec3;

constexpr const char* kFolder = "thug2-decomp-lamps";
constexpr float kUnitsPerMetre = 39.37F;
constexpr float kSquareUnitsPerSquareMetre = kUnitsPerMetre * kUnitsPerMetre;
constexpr int kMostScenes = 256;
constexpr uint32_t kMostTableBits = 20;
constexpr uint32_t kNone = 0xFFFFFFFFU;
// (the build) a world whose meshes are lent to a trace is tried again next frame, at most this many frames - then the
// inventory is made from what is there (the lent meshes' lamps left without their surfaces, counted in the summary)
constexpr int kMostTries = 600;
constexpr int kSteadyFrames = 60;
// (the rule) a light further from its surface than this (and than its own size) is "away from its surface"
constexpr float kLeastOffset = 24.0F;
constexpr float kOffsetPerSize = 2.0F;
constexpr float kLargeSquareMetres = 4.0F; // a surface larger than this: a window, a screen or the sky?
constexpr float kTubeRatio = 4.0F;         // a surface this many times longer than wide is a tube ...
constexpr float kFlatRatio = 0.25F;        // ... this thin across against its width flat
constexpr float kHigh = 2.5F;
constexpr float kMedium = 1.5F;
constexpr float kQuantum = 0.01F; // (a vertex's place as a key: to a hundredth of a unit)
// (the view) the lamps drawn within this of the camera, labelled within the nearer distance
constexpr float kDrawFar = 9000.0F;
constexpr float kLabelFar = 2500.0F;
constexpr float kNearW = 1.0F; // (a segment cut where it passes this near the eye: clip w)
constexpr std::size_t kMostOutlineTriangles = 4096; // (more: the surface's box is drawn)
constexpr float kBaseHeight = 720.0F;
constexpr float kLabelPixels = 13.0F;
constexpr float kLineWidth = 1.5F;
constexpr float kMarkPixels = 7.0F;

enum class Category : uint8_t { kLamp, kGlowOnly, kLightOnly, kDarkLight };

const char* category_name(Category c)
{
    switch (c) {
    case Category::kLamp: return "lamp";
    case Category::kGlowOnly: return "glow, no light";
    case Category::kLightOnly: return "light, no fixture";
    case Category::kDarkLight: return "dark light";
    }
    return "?";
}

const char* kind_name(rt::EmitterKind kind)
{
    switch (kind) {
    case rt::EmitterKind::kGlow: return "glow";
    case rt::EmitterKind::kSelfLit: return "self-lit";
    case rt::EmitterKind::kPoint: return "light node";
    case rt::EmitterKind::kTextured: return "lamp texels";
    }
    return "?";
}

const char* shape_name(rt::EmitterShape shape)
{
    switch (shape) {
    case rt::EmitterShape::kPoint: return "point";
    case rt::EmitterShape::kPanel: return "panel";
    case rt::EmitterShape::kLine: return "line";
    }
    return "?";
}

// What a surface of the inventory is on.
struct SurfaceObject {
    uint32_t sector = 0;   // the sector's name (0: an object's mesh, or none found)
    bool object = false;   // an object drawn where it stands (relit_draft_world::InventoryMesh::object)
    uint32_t material = 0; // the material's name
    uint32_t texture = 0;  // its first texture's
    uint32_t blend = 0;    // its first pass's blend mode
    bool card = false;     // one of the original's light cards
    std::size_t triangles = 0;
    bool operator<(const SurfaceObject& o) const
    {
        return std::tie(sector, object, material, texture) < std::tie(o.sector, o.object, o.material, o.texture);
    }
};

struct Triangle {
    std::array<Vec3, 3> corners{};
    std::size_t object = 0; // (an index into the lamp's objects)
};

struct Lamp {
    std::size_t index = 0;
    rt::RelitLamp data;
    Category category = Category::kLamp;
    float confidence = 0.0F;
    bool emitting = false;   // its surface the bake confirmed (emitting vertices), else candidate triangles
    std::vector<Triangle> surface;
    std::vector<SurfaceObject> objects;
    // measured from the surface
    float area = 0.0F;        // m^2
    Vec3 centre{};
    std::array<float, 3> extent{}; // its spread's three lengths, longest first (world units)
    const char* measured = "none";
    float offset = 0.0F; // the light's distance from its surface (world units)
    bool away = false;
    // its light node
    bool node_found = false;
    rt::GameLight node;
    std::vector<std::string> flags;
    // (a light with no fixture) the nearest surface of the inventory and its distance
    std::size_t nearest = kNone;
    float nearest_distance = 0.0F;
};

struct Inventory {
    uint32_t scene = 0;
    uint64_t serial = 0;
    std::vector<Lamp> lamps;
    std::vector<rt::GameLight> unlisted; // light nodes not among the data's lamps
    std::size_t lent = 0;
    std::size_t orphan_triangles = 0; // candidate triangles of no lamp
    std::array<std::size_t, 4> counts{};
    std::array<std::size_t, 3> confidence{}; // high, medium, low (lamps and lights)
    std::string path;
};

// The camera the world was last drawn with (a view listener's copy: the frame's drawing thread).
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

struct State {
    std::shared_ptr<const Inventory> inventory;
    uint32_t tried_scene = 0;
    uint64_t tried_serial = 0;
    int tries = 0;
    int steady = 0;          // frames the matched meshes' count held ...
    std::size_t meshes = 0;  // ... at this
    bool built = false;
    bool listening = false;
    ViewCopy view;
    // the view's ImGui context
    ImGuiContext* context = nullptr;
    bool failed = false;
    ImFont* font = nullptr;
    float scale = 1.0F;
};

State& state()
{
    static core::NoDestroy<State> made;
    return made.get();
}

bool on()
{
    static build_info::LiveInt setting{"debug", "lamp_inventory", 0};
    return setting.on();
}

std::string name_of(uint32_t checksum)
{
    if (checksum == 0U) {
        return {};
    }
    const char* name = script::look_up_hash_name(checksum);
    return name != nullptr ? std::string(name) : text::format("%08x", checksum);
}

// --- the level's sectors: each mesh's ---

std::unordered_map<const MeshRef*, uint32_t> sectors_of_meshes()
{
    std::unordered_map<const MeshRef*, uint32_t> out;
    const memory::ListNode* node = engine_parts().scene_list().next();
    for (int guard = 0; node != nullptr && !node->is_head() && guard < kMostScenes; ++guard) {
        const auto* scene = static_cast<const WorldScene*>(node->data());
        node = node->next();
        if (scene == nullptr || scene->is_sky()) {
            continue;
        }
        const lists::KeyMap* table = scene->sectors();
        if (table == nullptr || std::cmp_greater(table->bits(), kMostTableBits) || table->buckets() == nullptr) {
            continue;
        }
        const std::span<const lists::KeyMap::Item> buckets(table->buckets(), std::size_t{1} << table->bits());
        for (const lists::KeyMap::Item& bucket : buckets) {
            for (const lists::KeyMap::Item* entry = &bucket; entry != nullptr; entry = entry->next) {
                const auto* sector = static_cast<const WorldCell*>(entry->value);
                if (sector == nullptr || !is_pc_geom(sector->geom_handle())) {
                    continue;
                }
                const auto* geom = static_cast<const PcGeom*>(static_cast<const Geom*>(sector->geom_handle()));
                if (geom->meshes() == nullptr) {
                    continue;
                }
                for (const MeshRef* mesh : geom->mesh_run()) {
                    out.emplace(mesh, sector->checksum());
                }
            }
        }
    }
    return out;
}

// --- geometry ---

float length(const Vec3& v) { return std::sqrt(rt::dot(v, v)); }

float triangle_area(const std::array<Vec3, 3>& t)
{
    return 0.5F * length(rt::cross(rt::minus(t[1], t[0]), rt::minus(t[2], t[0])));
}

// The nearest point of a triangle to `p` (Ericson, Real-Time Collision Detection 5.1.5) - its distance.
float distance_to_triangle(const Vec3& p, const std::array<Vec3, 3>& t)
{
    const Vec3& a = t[0];
    const Vec3& b = t[1];
    const Vec3& c = t[2];
    const Vec3 ab = rt::minus(b, a);
    const Vec3 ac = rt::minus(c, a);
    const Vec3 ap = rt::minus(p, a);
    const float d1 = rt::dot(ab, ap);
    const float d2 = rt::dot(ac, ap);
    if (d1 <= 0.0F && d2 <= 0.0F) {
        return length(ap);
    }
    const Vec3 bp = rt::minus(p, b);
    const float d3 = rt::dot(ab, bp);
    const float d4 = rt::dot(ac, bp);
    if (d3 >= 0.0F && d4 <= d3) {
        return length(bp);
    }
    const float vc = (d1 * d4) - (d3 * d2);
    if (vc <= 0.0F && d1 >= 0.0F && d3 <= 0.0F) {
        const float v = d1 / (d1 - d3);
        return length(rt::minus(p, rt::plus(a, rt::scaled(ab, v))));
    }
    const Vec3 cp = rt::minus(p, c);
    const float d5 = rt::dot(ab, cp);
    const float d6 = rt::dot(ac, cp);
    if (d6 >= 0.0F && d5 <= d6) {
        return length(cp);
    }
    const float vb = (d5 * d2) - (d1 * d6);
    if (vb <= 0.0F && d2 >= 0.0F && d6 <= 0.0F) {
        const float w = d2 / (d2 - d6);
        return length(rt::minus(p, rt::plus(a, rt::scaled(ac, w))));
    }
    const float va = (d3 * d6) - (d5 * d4);
    if (va <= 0.0F && (d4 - d3) >= 0.0F && (d5 - d6) >= 0.0F) {
        const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return length(rt::minus(p, rt::plus(b, rt::scaled(rt::minus(c, b), w))));
    }
    const float denominator = 1.0F / (va + vb + vc);
    const float v = vb * denominator;
    const float w = vc * denominator;
    return length(rt::minus(p, rt::plus(a, rt::plus(rt::scaled(ab, v), rt::scaled(ac, w)))));
}

// The eigenvalues of a symmetric 3 x 3 matrix (Jacobi rotations), largest first.
std::array<double, 3> eigenvalues(std::array<std::array<double, 3>, 3> m)
{
    constexpr int kSweeps = 24;
    constexpr double kTiny = 1e-12;
    for (int sweep = 0; sweep < kSweeps; ++sweep) {
        for (std::size_t p = 0; p < 2; ++p) {
            for (std::size_t q = p + 1; q < 3; ++q) {
                const double apq = core::at(core::at(m, p), q);
                if (std::abs(apq) < kTiny) {
                    continue;
                }
                const double theta = (core::at(core::at(m, q), q) - core::at(core::at(m, p), p)) / (2.0 * apq);
                const double t = (theta >= 0.0 ? 1.0 : -1.0) / (std::abs(theta) + std::sqrt((theta * theta) + 1.0));
                const double c = 1.0 / std::sqrt((t * t) + 1.0);
                const double s = t * c;
                for (std::size_t k = 0; k < 3; ++k) {
                    const double mkp = core::at(core::at(m, k), p);
                    const double mkq = core::at(core::at(m, k), q);
                    core::at(core::at(m, k), p) = (c * mkp) - (s * mkq);
                    core::at(core::at(m, k), q) = (s * mkp) + (c * mkq);
                }
                for (std::size_t k = 0; k < 3; ++k) {
                    const double mpk = core::at(core::at(m, p), k);
                    const double mqk = core::at(core::at(m, q), k);
                    core::at(core::at(m, p), k) = (c * mpk) - (s * mqk);
                    core::at(core::at(m, q), k) = (s * mpk) + (c * mqk);
                }
            }
        }
    }
    std::array<double, 3> out{m[0][0], m[1][1], m[2][2]};
    std::ranges::sort(out, std::greater<>());
    return out;
}

// The surface's area, centre and spread (its triangles' corners weighted by the triangles' areas): its three lengths
// (a uniform spread's full length, 2 sqrt(3) x its deviation) and the shape they make.
void measure(Lamp* lamp)
{
    double area = 0.0;
    std::array<double, 3> sum{};
    for (const Triangle& t : lamp->surface) {
        const double a = triangle_area(t.corners);
        area += a;
        for (const Vec3& c : t.corners) {
            for (std::size_t k = 0; k < 3; ++k) {
                core::at(sum, k) += a * static_cast<double>(core::at(c, k)) / 3.0;
            }
        }
    }
    if (!(area > 0.0)) {
        if (!lamp->surface.empty()) {
            lamp->centre = lamp->surface.front().corners[0];
        }
        return;
    }
    const std::array<double, 3> mean{sum[0] / area, sum[1] / area, sum[2] / area};
    std::array<std::array<double, 3>, 3> covariance{};
    for (const Triangle& t : lamp->surface) {
        const double a = triangle_area(t.corners) / 3.0;
        for (const Vec3& c : t.corners) {
            for (std::size_t i = 0; i < 3; ++i) {
                for (std::size_t j = 0; j < 3; ++j) {
                    core::at(core::at(covariance, i), j) += a * (static_cast<double>(core::at(c, i)) - core::at(mean, i)) *
                                                            (static_cast<double>(core::at(c, j)) - core::at(mean, j));
                }
            }
        }
    }
    for (auto& row : covariance) {
        for (double& v : row) {
            v /= area;
        }
    }
    const std::array<double, 3> values = eigenvalues(covariance);
    constexpr double kTwoRootThree = 3.4641016;
    for (std::size_t k = 0; k < 3; ++k) {
        core::at(lamp->extent, k) = static_cast<float>(kTwoRootThree * std::sqrt(std::max(core::at(values, k), 0.0)));
    }
    lamp->area = static_cast<float>(area) / kSquareUnitsPerSquareMetre;
    lamp->centre = {static_cast<float>(mean[0]), static_cast<float>(mean[1]), static_cast<float>(mean[2])};
    const float longest = lamp->extent[0];
    const float middle = lamp->extent[1];
    const float least = lamp->extent[2];
    lamp->measured = longest >= kTubeRatio * std::max(middle, 1e-3F) ? "tube"
                     : least <= kFlatRatio * std::max(middle, 1e-3F) ? "flat"
                                                                      : "bulb";
}

// --- the build ---

std::string json_text(const std::string& s)
{
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20U) {
            out += ' ';
        } else {
            out += c;
        }
    }
    return out + "\"";
}

std::string json_vec(const Vec3& v)
{
    return text::format("[%.1f, %.1f, %.1f]", static_cast<double>(v[0]), static_cast<double>(v[1]),
                        static_cast<double>(v[2]));
}

std::string json_colour(const std::array<float, 3>& v)
{
    return text::format("[%.4g, %.4g, %.4g]", static_cast<double>(v[0]), static_cast<double>(v[1]),
                        static_cast<double>(v[2]));
}

std::string lamp_json(const Lamp& lamp)
{
    const rt::RelitLamp& d = lamp.data;
    const float brightest = std::max({d.light[0], d.light[1], d.light[2]});
    const std::array<float, 3> colour =
        brightest > 0.0F ? std::array<float, 3>{d.light[0] / brightest, d.light[1] / brightest, d.light[2] / brightest}
                         : std::array<float, 3>{};
    std::string objects;
    for (const SurfaceObject& o : lamp.objects) {
        objects += text::format("%s{\"sector\": %s, \"object\": %s, \"material\": %s, \"texture\": %s, \"blend\": %u, "
                                "\"card\": %s, \"triangles\": %zu}",
                                objects.empty() ? "" : ", ", json_text(name_of(o.sector)).c_str(),
                                o.object ? "true" : "false", json_text(name_of(o.material)).c_str(),
                                json_text(name_of(o.texture)).c_str(), o.blend, o.card ? "true" : "false", o.triangles);
    }
    std::string flags;
    for (const std::string& f : lamp.flags) {
        flags += (flags.empty() ? "" : ", ") + json_text(f);
    }
    std::string node = "null";
    if (d.game_light != 0U) {
        node = lamp.node_found
                   ? text::format("{\"name\": %s, \"position\": %s, \"colour\": %s, \"radius\": %.0f, \"brightness\": %.2f}",
                                  json_text(name_of(d.game_light)).c_str(), json_vec(lamp.node.position).c_str(),
                                  json_colour(lamp.node.colour).c_str(), static_cast<double>(lamp.node.radius),
                                  static_cast<double>(lamp.node.strength))
                   : text::format("{\"name\": %s}", json_text(name_of(d.game_light)).c_str());
    }
    std::string nearest = "null";
    if (lamp.nearest != kNone) {
        nearest = text::format("{\"lamp\": %zu, \"distance\": %.0f}", lamp.nearest,
                               static_cast<double>(lamp.nearest_distance));
    }
    return text::format(
        "{\"index\": %zu, \"category\": %s, \"confidence\": %.1f, \"kind\": %s, \"source\": %s, \"fixture\": %s, "
        "\"shape\": %s, \"half_length\": %.1f, \"core\": %.1f, \"reach\": %.0f, \"light_position\": %s, "
        "\"colour\": %s, \"kelvin\": %.0f, \"lumens\": %.0f, \"candela\": %.0f, \"luminous_area_m2\": %.4f, "
        "\"luminance\": %.0f, \"solved\": %s, \"switch_sky\": %.4g, \"node\": %s, \"surface\": %s, "
        "\"surface_triangles\": %zu, \"surface_area_m2\": %.4f, \"surface_centre\": %s, \"surface_extent\": [%.1f, %.1f, "
        "%.1f], \"surface_shape\": %s, \"offset\": %.1f, \"away\": %s, \"objects\": [%s], \"nearest\": %s, \"flags\": [%s]}",
        lamp.index, json_text(category_name(lamp.category)).c_str(), static_cast<double>(lamp.confidence),
        json_text(kind_name(d.kind)).c_str(),
        json_text(rt::relit_lamp_source_name(static_cast<rt::RelitLampSource>(d.source))).c_str(),
        json_text(std::string(rt::fixture_name(static_cast<rt::LampFixture>(d.fixture)))).c_str(),
        json_text(shape_name(d.shape)).c_str(), static_cast<double>(d.half_length), static_cast<double>(d.core),
        static_cast<double>(d.reach), json_vec(d.position).c_str(), json_colour(colour).c_str(),
        static_cast<double>(d.kelvin), static_cast<double>(d.lumens), static_cast<double>(d.candela),
        static_cast<double>(d.area), static_cast<double>(d.luminance), d.solved ? "true" : "false",
        static_cast<double>(d.switch_sky), node.c_str(),
        json_text(lamp.surface.empty() ? "none" : lamp.emitting ? "emitting" : "candidate").c_str(), lamp.surface.size(),
        static_cast<double>(lamp.area), json_vec(lamp.centre).c_str(), static_cast<double>(lamp.extent[0]),
        static_cast<double>(lamp.extent[1]), static_cast<double>(lamp.extent[2]), json_text(lamp.measured).c_str(),
        static_cast<double>(lamp.offset), lamp.away ? "true" : "false", objects.c_str(), nearest.c_str(), flags.c_str());
}

void write_inventory(Inventory* inv)
{
    std::string text = text::format("{\n\"scene\": \"%08x\", \"scene_name\": %s, \"lamps_in_data\": %zu, \"lent\": %zu, "
                                    "\"orphan_candidate_triangles\": %zu,\n\"counts\": {\"lamp\": %zu, \"glow_only\": %zu, "
                                    "\"light_only\": %zu, \"dark_light\": %zu},\n\"lamps\": [\n",
                                    inv->scene, json_text(name_of(inv->scene)).c_str(), inv->lamps.size(), inv->lent,
                                    inv->orphan_triangles, inv->counts[0], inv->counts[1], inv->counts[2], inv->counts[3]);
    for (std::size_t i = 0; i < inv->lamps.size(); ++i) {
        text += lamp_json(core::at(inv->lamps, i)) + (i + 1 < inv->lamps.size() ? ",\n" : "\n");
    }
    text += "],\n\"unlisted_nodes\": [";
    for (std::size_t i = 0; i < inv->unlisted.size(); ++i) {
        const rt::GameLight& n = core::at(inv->unlisted, i);
        text += text::format("%s{\"name\": %s, \"position\": %s, \"colour\": %s, \"radius\": %.0f, \"brightness\": %.2f}",
                             i == 0 ? "" : ", ", json_text(name_of(n.owner)).c_str(), json_vec(n.position).c_str(),
                             json_colour(n.colour).c_str(), static_cast<double>(n.radius),
                             static_cast<double>(n.strength));
    }
    text += "]\n}\n";
    const std::string folder = std::string(build_info::executable_directory()) + kFolder;
    fs::disk().make_folders(folder.c_str());
    inv->path = text::format("%s\\%08x.json", folder.c_str(), inv->scene);
    const fs::Written written = fs::write_text(inv->path, text);
    if (!written.written || !written.closed) {
        get_log("lamp inventory: %s not written", inv->path.c_str());
        inv->path.clear();
    }
}

// --- the light file's draft (round LD1) ---

bool draft_on()
{
    static build_info::LiveInt setting{"debug", "lights_draft", 0};
    return setting.on();
}

constexpr const char* kDraftFolder = "thug2-decomp-lights-draft";
constexpr float kPiF = 3.14159265F;
constexpr float kSameHue = 1.0e-3F; // (a light's hue this near a black body's: its temperature written)

float luma709(const std::array<float, 3>& c) { return (0.2126F * c[0]) + (0.7152F * c[1]) + (0.0722F * c[2]); }

// The level's name as the run was started with it (-level <name>), or "".
std::string started_level()
{
    const std::string& line = sys::startup_command_line();
    constexpr std::array<std::string_view, 2> kFlags{"-level ", "--level "};
    for (const std::string_view flag : kFlags) {
        const std::size_t at = line.find(flag);
        if (at == std::string::npos) {
            continue;
        }
        const std::size_t from = line.find_first_not_of(' ', at + flag.size());
        if (from == std::string::npos) {
            return {};
        }
        const std::size_t to = line.find_first_of(" \"", from);
        return line.substr(from, to == std::string::npos ? std::string::npos : to - from);
    }
    return {};
}

std::string draft_id(const Lamp& l)
{
    std::string fixture(rt::fixture_name(static_cast<rt::LampFixture>(l.data.fixture)));
    std::ranges::replace(fixture, ' ', '-');
    return text::format("%s-%zu", fixture.c_str(), l.index);
}

std::string draft_note(const Lamp& l)
{
    std::string flags;
    for (const std::string& f : l.flags) {
        flags += (flags.empty() ? "" : ", ") + json_text(f);
    }
    return text::format(
        "{ \"lamp\": %zu, \"fixture\": %s, \"found_as\": %s, \"source\": %s, \"confidence\": %s, \"score\": %.1f, "
        "\"surface_m2\": %.4g%s%s }",
        l.index, json_text(std::string(rt::fixture_name(static_cast<rt::LampFixture>(l.data.fixture)))).c_str(),
        json_text(kind_name(l.data.kind)).c_str(),
        json_text(rt::relit_lamp_source_name(static_cast<rt::RelitLampSource>(l.data.source))).c_str(),
        json_text(l.confidence >= kHigh ? "high" : l.confidence >= kMedium ? "medium" : "low").c_str(),
        static_cast<double>(l.confidence), static_cast<double>(l.area),
        l.data.game_light != 0U ? text::format(", \"node\": \"%08x\"", l.data.game_light).c_str() : "",
        flags.empty() ? "" : (", \"flags\": [" + flags + "]").c_str());
}

// A lamp's colour as the file says it: a black body's temperature where its light's hue is one's, else its rgb.
void draft_colour(const rt::RelitLamp& d, rt::LightEntry* out)
{
    const float y = luma709(d.light);
    if (d.kelvin >= 1000.0F && d.kelvin <= 25000.0F && y > 0.0F) {
        const std::array<float, 3> body = rt::blackbody_colour(d.kelvin);
        const float yb = luma709(body);
        float worst = 0.0F;
        for (std::size_t k = 0; k < 3; ++k) {
            worst = std::max(worst, std::abs((core::at(body, k) / yb) - (core::at(d.light, k) / y)));
        }
        if (worst <= kSameHue) {
            out->kelvin_given = true;
            out->kelvin = std::round(d.kelvin);
            // (the temperature rounded to a kelvin: kept only while its hue still is the light's)
            const std::array<float, 3> rounded = rt::blackbody_colour(out->kelvin);
            const float yr = luma709(rounded);
            for (std::size_t k = 0; k < 3; ++k) {
                if (std::abs((core::at(rounded, k) / yr) - (core::at(d.light, k) / y)) > kSameHue) {
                    out->kelvin = d.kelvin;
                }
            }
            return;
        }
    }
    const float brightest = std::max({d.light[0], d.light[1], d.light[2]});
    out->rgb = {d.light[0] / brightest, d.light[1] / brightest, d.light[2] / brightest};
}

// The lamp of the relit data a drafted light was (its note's "lamp"), or kNone.
std::size_t lamp_of_note(const std::string& note)
{
    constexpr std::string_view kKey = "\"lamp\": ";
    const std::size_t at = note.find(kKey);
    if (at == std::string::npos) {
        return kNone;
    }
    std::size_t value = 0;
    bool any = false;
    for (std::size_t i = at + kKey.size(); i < note.size() && note.at(i) >= '0' && note.at(i) <= '9'; ++i) {
        value = (value * 10) + static_cast<std::size_t>(note.at(i) - '0');
        any = true;
    }
    return any ? value : kNone;
}

// (a level's states show different meshes - its night's lamps) A draft made before at another time of day joined to this
// one: a lamp's surfaces each draft found, its triangles the union (a surface that is every triangle of its material in
// one stays so); a lamp only the other found kept whole; its light cards. The number of lamps it added to.
std::size_t merge_drafts(const rt::LightFile& before, rt::LightFile* now)
{
    constexpr float kSamePlace = 0.06F; // (a centroid written to a tenth of a unit)
    std::size_t merged = 0;
    for (const rt::LightEntry& old : before.lights) {
        const std::size_t lamp = lamp_of_note(old.draft);
        const auto same = std::ranges::find_if(
            now->lights, [lamp](const rt::LightEntry& e) { return lamp != kNone && lamp_of_note(e.draft) == lamp; });
        if (same == now->lights.end()) {
            now->lights.push_back(old);
            ++merged;
            continue;
        }
        bool added = false;
        for (const rt::LightSurface& surface : old.surfaces) {
            const auto match = std::ranges::find_if(same->surfaces, [&surface](const rt::LightSurface& s) {
                return s.object == surface.object && s.sector == surface.sector && s.material == surface.material &&
                       s.texture == surface.texture;
            });
            if (match == same->surfaces.end()) {
                same->surfaces.push_back(surface);
                added = true;
                continue;
            }
            if (match->triangles.empty() || surface.triangles.empty()) {
                added = added || !match->triangles.empty();
                match->triangles.clear();
                continue;
            }
            for (const std::array<float, 3>& c : surface.triangles) {
                const bool known = std::ranges::any_of(match->triangles, [&c](const std::array<float, 3>& t) {
                    return std::abs(t[0] - c[0]) <= kSamePlace && std::abs(t[1] - c[1]) <= kSamePlace &&
                           std::abs(t[2] - c[2]) <= kSamePlace;
                });
                if (!known) {
                    match->triangles.push_back(c);
                    added = true;
                }
            }
            std::ranges::sort(match->triangles);
        }
        merged += added ? 1 : 0;
    }
    std::ranges::stable_sort(now->lights, [](const rt::LightEntry& a, const rt::LightEntry& b) {
        return lamp_of_note(a.draft) < lamp_of_note(b.draft);
    });
    now->hide.insert(now->hide.end(), before.hide.begin(), before.hide.end());
    return merged;
}

struct DraftCounts {
    std::size_t lights = 0;
    std::size_t surfaces = 0;
    std::size_t whole = 0;           // surfaces written without triangles (every triangle of the material)
    std::size_t triangles = 0;       // centroids written
    std::size_t kelvin = 0;
    std::size_t by_node = 0;
    std::size_t always = 0;
    std::size_t photocell = 0;
    std::size_t dark_switch = 0;
    std::size_t texels = 0;
    std::size_t dark = 0;            // emitting surfaces the data shows no light on
    std::size_t unplaced = 0;        // lights with no surface
    std::size_t unkeyed = 0;         // surfaces with no sector found (left out - reported)
    std::size_t partly = 0;          // lamps whose surface is triangles only partly theirs (no triangle wholly)
    std::size_t rescaled = 0;        // lights whose luminance was scaled to keep their flux (their drawn area changed)
    std::size_t cards = 0;
    std::size_t hot = 0;        // (round GLAZING) lamps that were hot material (lamp_fixtures.h hot_material)
    std::size_t rails = 0;      // (round RAILLIGHT) lamps left out: a grind rail's own surface (share_along_rails)
    std::size_t high_bays = 0;  // ... a hall's fittings made high bays (high_bay_fitting)
    std::size_t no_fitting = 0; // ... lamps with no fitting, left out (painted_band)
};

// --- (round GLAZING) the draft's rules' evidence (lamp_fixtures.h hot_material, high_bay_fitting, painted_band) ---

// What a texture shows the rules: its texels' mean chroma ((max - min) / max) and its brightest texels' luma (the 99.9th
// percentile, 0 - 1).
struct RuleTexture {
    float chroma = 0.0F;
    float brightest = 1.0F;
    std::array<float, 3> mean{1.0F, 1.0F, 1.0F}; // (round FOUNLOOK2) its texels' mean colour, display-referred (0 - 1)
};
RuleTexture rule_texture(const TextureImage* texture, std::map<const TextureImage*, RuleTexture>* kept)
{
    if (texture == nullptr || texture->texture == nullptr) {
        return {}; // (untextured: no colour of its own; its vertex colours its whole look)
    }
    const auto found = kept->find(texture);
    if (found != kept->end()) {
        return found->second;
    }
    texel::Image image;
    rt_record::decode_first_level(texture->texture, &image);
    RuleTexture made;
    if (!image.empty()) {
        std::vector<float> lumas;
        lumas.reserve(image.texels.size());
        double chroma = 0.0;
        std::array<double, 3> sum{};
        for (const std::array<uint8_t, 4>& t : image.texels) {
            for (std::size_t k = 0; k < 3; ++k) {
                core::at(sum, k) += static_cast<double>(core::at(t, k)) / 255.0;
            }
            const float most = std::max({t[0], t[1], t[2]});
            const float least = std::min({t[0], t[1], t[2]});
            chroma += most > 0.0F ? (most - least) / most : 0.0F;
            lumas.push_back(((0.2126F * t[0]) + (0.7152F * t[1]) + (0.0722F * t[2])) / 255.0F);
        }
        made.chroma = static_cast<float>(chroma / static_cast<double>(image.texels.size()));
        for (std::size_t k = 0; k < 3; ++k) {
            core::at(made.mean, k) = static_cast<float>(core::at(sum, k) / static_cast<double>(image.texels.size()));
        }
        constexpr double kBrightest = 0.999;
        const auto at = static_cast<std::ptrdiff_t>(kBrightest * static_cast<double>(lumas.size() - 1));
        std::ranges::nth_element(lumas, lumas.begin() + at);
        made.brightest = *(lumas.begin() + at);
    }
    kept->emplace(texture, made);
    return made;
}

// The nearest world triangle straight above (`up`) or below a point, past `from` (world units) and not of `own` (the
// lamp's own fitting's material - a pendant's reflector rim under its lamp): its distance, or a negative number for none.
// Every world mesh's triangles, tested on the processor (a draft's few hundred lamps).
float vertical_hit(std::span<const relit_draft_world::InventoryMesh> meshes, const Vec3& at, bool up, float from,
                   uint32_t own)
{
    float best = -1.0F;
    for (const relit_draft_world::InventoryMesh& m : meshes) {
        if (m.object != nullptr || m.read == nullptr) {
            continue;
        }
        if (const MaterialRef* material = m.mesh != nullptr ? m.mesh->material() : nullptr;
            material != nullptr && material->checksum() == own) {
            continue;
        }
        const std::vector<Vec3>& p = m.read->positions;
        for (const std::array<uint32_t, 3>& t : m.read->triangles) {
            if (t[0] >= p.size() || t[1] >= p.size() || t[2] >= p.size()) {
                continue;
            }
            const Vec3& a = core::at(p, t[0]);
            const Vec3& b = core::at(p, t[1]);
            const Vec3& c = core::at(p, t[2]);
            // (the vertical line through `at` in the triangle, in x / z: barycentric by the 2D cross products)
            const float d = ((b[0] - a[0]) * (c[2] - a[2])) - ((c[0] - a[0]) * (b[2] - a[2]));
            if (std::abs(d) < 1.0e-6F) {
                continue;
            }
            const float u = (((at[0] - a[0]) * (c[2] - a[2])) - ((c[0] - a[0]) * (at[2] - a[2]))) / d;
            const float v = (((b[0] - a[0]) * (at[2] - a[2])) - ((at[0] - a[0]) * (b[2] - a[2]))) / d;
            if (u < 0.0F || v < 0.0F || u + v > 1.0F) {
                continue;
            }
            const float y = a[1] + (u * (b[1] - a[1])) + (v * (c[1] - a[1]));
            const float distance = up ? y - at[1] : at[1] - y;
            if (distance > from && (best < 0.0F || distance < best)) {
                best = distance;
            }
        }
    }
    return best;
}

// A draft note with the rule that decided the light added.
std::string note_with_rule(const std::string& note, const std::string& rule)
{
    const std::size_t end = note.rfind('}');
    if (end == std::string::npos) {
        return note;
    }
    return note.substr(0, end) + text::format(", \"rule\": %s }", json_text(rule).c_str());
}

// The level's light file drafted from the inventory (lamp_inventory.h, round LD1): written to kDraftFolder.
void write_draft(const Inventory& inv, std::span<const relit_draft_world::InventoryMesh> meshes, const rt::RelitLevelData& data,
                 const std::unordered_map<const MeshRef*, uint32_t>& sectors)
{
    rt::LightFile file;
    file.scene = inv.scene;
    file.level = started_level();
    if (data.sun.found) {
        file.sun_given = true;
        file.sun_toward = {rt::x_of(data.sun.toward), rt::y_of(data.sun.toward), rt::z_of(data.sun.toward)};
        file.sun_from = text::format("draft: the relit data's baked sun (confidence %.2f)",
                                     static_cast<double>(data.sun.confidence));
    }
    // every usable triangle of each sector's material and texture (a lamp that is all of them is written without its
    // triangles: "every triangle of that material in that sector")
    std::map<std::tuple<uint32_t, uint32_t, uint32_t>, std::size_t> totals;
    for (const relit_draft_world::InventoryMesh& m : meshes) {
        if (m.object != nullptr || m.mesh == nullptr || m.mesh->material() == nullptr) {
            continue;
        }
        const auto found = sectors.find(m.mesh);
        const MaterialRef* material = m.mesh->material();
        const TextureImage* texture = core::at(material->textures(), 0);
        const auto key = std::make_tuple(found != sectors.end() ? found->second : 0U, material->checksum(),
                                         texture != nullptr ? texture->checksum : 0U);
        const std::size_t count = m.read->positions.size();
        for (const std::array<uint32_t, 3>& t : m.read->triangles) {
            if (t[0] < count && t[1] < count && t[2] < count && t[0] != t[1] && t[1] != t[2] && t[0] != t[2]) {
                totals[key] += 1;
            }
        }
    }
    // each lamp's triangles from the data's emitting vertices: the triangles whose corners are all its own; a lamp with
    // none (its vertices on triangles it shares - the fence's corners, a node's head on a strip), those with two of their
    // corners its own, else one - the surface the store showed its light on
    struct DraftTriangle {
        std::array<float, 3> centroid{};
        std::size_t mesh = 0;
        int corners = 0; // (how many of its corners are the lamp's)
        std::array<uint32_t, 3> vertices{};
    };
    std::vector<std::vector<DraftTriangle>> of_lamp(inv.lamps.size());
    // (each lamp's emission as the store drew it: every triangle's area x the share of its corners that show the lamp -
    // the interpolated emission's mean over it)
    std::vector<double> drawn_share(inv.lamps.size(), 0.0);
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        const relit_draft_world::InventoryMesh& m = core::at(meshes, mi);
        if (m.data == nullptr || m.data->emitting.empty()) {
            continue;
        }
        const std::vector<Vec3>& positions = m.read->positions;
        std::vector<uint32_t> lamp_of(positions.size(), kNone);
        for (const rt::RelitEmitting& e : m.data->emitting) {
            if (e.vertex < lamp_of.size() && e.lamp < of_lamp.size()) {
                core::at(lamp_of, e.vertex) = e.lamp;
            }
        }
        for (const std::array<uint32_t, 3>& t : m.read->triangles) {
            const std::size_t count = positions.size();
            if (t[0] >= count || t[1] >= count || t[2] >= count || t[0] == t[1] || t[1] == t[2] || t[0] == t[2]) {
                continue;
            }
            std::array<float, 3> c{};
            for (const uint32_t v : t) {
                for (std::size_t k = 0; k < 3; ++k) {
                    core::at(c, k) += core::at(core::at(positions, v), k) / 3.0F;
                }
            }
            std::array<uint32_t, 3> seen{kNone, kNone, kNone};
            for (std::size_t k = 0; k < 3; ++k) {
                const uint32_t lamp = core::at(lamp_of, core::at(t, k));
                if (lamp == kNone || std::ranges::find(seen, lamp) != seen.end()) {
                    continue;
                }
                core::at(seen, k) = lamp;
                const int corners = static_cast<int>(std::ranges::count(std::array<uint32_t, 3>{core::at(lamp_of, t[0]),
                                                                                                 core::at(lamp_of, t[1]),
                                                                                                 core::at(lamp_of, t[2])},
                                                                        lamp));
                core::at(of_lamp, lamp).push_back({.centroid = c, .mesh = mi, .corners = corners, .vertices = t});
                core::at(drawn_share, lamp) += triangle_area({core::at(positions, t[0]), core::at(positions, t[1]),
                                                              core::at(positions, t[2])}) *
                                               static_cast<double>(corners) / 3.0;
            }
        }
    }
    const float unit_luminance = static_cast<float>(rt::unit_illuminance()) / kPiF;
    // (round GLAZING - lamp_fixtures.h high_bay_fitting) each lamp's fixture's copies (the same material, texture and
    // surface area to a hundredth of a m^2): the median height of their surfaces over the floor under them, and whether
    // the lamp is roofed - world geometry straight above it within kRoofReach, past its own fitting (kOwnFitting)
    struct Copies {
        float mount = 0.0F; // m
        bool roofed = false;
    };
    std::map<std::size_t, Copies> high_bay_mounts;
    {
        constexpr float kMetresPerUnit = 1.0F / 39.37F;
        constexpr float kOwnFitting = 60.0F; // (world units, 1.5 m: a pendant's reflector over its lamp)
        constexpr float kLeastDrop = 4.0F;   // (world units: the fitting's own lower edge)
        std::map<std::tuple<uint32_t, uint32_t, long>, std::vector<std::pair<std::size_t, float>>> groups;
        std::map<std::size_t, uint32_t> fitting_material;
        for (const Lamp& l : inv.lamps) {
            const std::vector<DraftTriangle>& own = core::at(of_lamp, l.index);
            if (own.empty() || !(luma709(l.data.light) > 0.0F)) {
                continue;
            }
            const relit_draft_world::InventoryMesh& m = core::at(meshes, own.front().mesh);
            const MaterialRef* material = m.mesh != nullptr ? m.mesh->material() : nullptr;
            if (material == nullptr) {
                continue;
            }
            const TextureImage* texture = core::at(material->textures(), 0);
            const float drop = vertical_hit(meshes, l.centre, false, kLeastDrop, material->checksum());
            if (drop <= 0.0F) {
                continue;
            }
            groups[std::make_tuple(material->checksum(), texture != nullptr ? texture->checksum : 0U,
                                   std::lround(l.area * 100.0F))]
                .emplace_back(l.index, drop * kMetresPerUnit);
            fitting_material[l.index] = material->checksum();
        }
        for (auto& [key, members] : groups) {
            std::vector<float> drops;
            for (const auto& [index, drop] : members) {
                drops.push_back(drop);
            }
            std::ranges::sort(drops);
            const float median = core::at(drops, drops.size() / 2);
            for (const auto& [index, drop] : members) {
                const float roof = vertical_hit(meshes, core::at(inv.lamps, index).centre, true, kOwnFitting,
                                                fitting_material[index]);
                high_bay_mounts[index] = {.mount = median,
                                          .roofed = roof > 0.0F && roof * kMetresPerUnit <= rt::kRoofReach};
            }
        }
    }
    std::map<const TextureImage*, RuleTexture> rule_textures;
    // (painted_band) each material's world area, m^2
    std::map<uint32_t, float> material_m2;
    for (const relit_draft_world::InventoryMesh& m : meshes) {
        const MaterialRef* material = m.mesh != nullptr ? m.mesh->material() : nullptr;
        if (material == nullptr || m.read == nullptr) {
            continue;
        }
        const std::vector<Vec3>& p = m.read->positions;
        double area = 0.0;
        for (const std::array<uint32_t, 3>& t : m.read->triangles) {
            if (t[0] >= p.size() || t[1] >= p.size() || t[2] >= p.size()) {
                continue;
            }
            const Vec3& a = core::at(p, t[0]);
            const Vec3& b = core::at(p, t[1]);
            const Vec3& c = core::at(p, t[2]);
            const std::array<double, 3> e1{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
            const std::array<double, 3> e2{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
            const double cx = (e1[1] * e2[2]) - (e1[2] * e2[1]);
            const double cy = (e1[2] * e2[0]) - (e1[0] * e2[2]);
            const double cz = (e1[0] * e2[1]) - (e1[1] * e2[0]);
            area += 0.5 * std::sqrt((cx * cx) + (cy * cy) + (cz * cz));
        }
        constexpr double kSquareMetresPerUnit = 1.0 / (39.37 * 39.37);
        material_m2[material->checksum()] += static_cast<float>(area * kSquareMetresPerUnit);
    }
    DraftCounts counts;
    std::vector<rt::RailSegment> rails; // (round RAILLIGHT: the level's grind rails)
    if (const auto level_rails = game_hooks().level_rails; level_rails != nullptr) {
        level_rails(&rails);
    }
    std::vector<const Lamp*> unplaced;
    for (const Lamp& l : inv.lamps) {
        const rt::RelitLamp& d = l.data;
        const float y = luma709(d.light);
        std::vector<DraftTriangle>& own = core::at(of_lamp, l.index);
        if (own.empty()) {
            // (a light with no surface of its own: the relit data shone it as an analytic light - rt_path.h
            // analytic_lamps - where it has light; the file's lights are surfaces, so it waits here for one)
            if (y > 0.0F) {
                unplaced.push_back(&l);
            }
            continue;
        }
        if (!(y > 0.0F)) {
            ++counts.dark; // (its surface emits nothing in the data: a glow with no light)
            continue;
        }
        rt::LightEntry light;
        light.id = draft_id(l);
        // its surfaces: its own triangles (all corners its own, else most, else one) grouped by what they are on
        int least = 3;
        while (least > 1 && std::ranges::none_of(own, [least](const DraftTriangle& t) { return t.corners >= least; })) {
            --least;
        }
        counts.partly += least < 3 ? 1 : 0;
        std::map<std::tuple<bool, uint32_t, uint32_t, uint32_t>, std::vector<std::array<float, 3>>> by_object;
        bool two_sided = false;
        std::map<std::size_t, std::set<uint32_t>> marked; // (the vertices the file's triangles make emit, per mesh)
        for (const DraftTriangle& t : own) {
            if (t.corners < least) {
                continue;
            }
            marked[t.mesh].insert(t.vertices.begin(), t.vertices.end());
            const relit_draft_world::InventoryMesh& m = core::at(meshes, t.mesh);
            const MaterialRef* material = m.mesh != nullptr ? m.mesh->material() : nullptr;
            if (material == nullptr) {
                continue;
            }
            const TextureImage* texture = core::at(material->textures(), 0);
            const auto sector = sectors.find(m.mesh);
            const bool object = m.object != nullptr;
            by_object[std::make_tuple(object, object || sector == sectors.end() ? 0U : sector->second,
                                      material->checksum(), texture != nullptr ? texture->checksum : 0U)]
                .push_back(t.centroid);
            two_sided = two_sided || m.read->two_sided;
        }
        for (auto& [key, centroids] : by_object) {
            const auto& [object, sector, material, texture] = key;
            if (!object && sector == 0U) {
                ++counts.unkeyed;
                continue;
            }
            rt::LightSurface surface{.object = object, .sector = sector, .material = material, .texture = texture};
            const auto total = totals.find(std::make_tuple(sector, material, texture));
            if (!object && total != totals.end() && total->second == centroids.size()) {
                ++counts.whole;
            } else {
                std::ranges::sort(centroids);
                counts.triangles += centroids.size();
                surface.triangles = std::move(centroids);
            }
            light.surfaces.push_back(std::move(surface));
        }
        if (light.surfaces.empty()) {
            continue;
        }
        // (round GLAZING - lamp_fixtures.h) the rules' evidence: the lamp's texture (its first surface's) and its vertices'
        // mean colour (the game's full brightness 1)
        const MaterialRef* rule_material = nullptr;
        std::array<double, 3> colour_sum{};
        std::size_t colour_count = 0;
        std::vector<rt::FixtureTriangle> lit_triangles; // (round RAILLIGHT: where it emits)
        for (const DraftTriangle& t : own) {
            if (t.corners < least) {
                continue;
            }
            const relit_draft_world::InventoryMesh& m = core::at(meshes, t.mesh);
            if (rule_material == nullptr && m.mesh != nullptr) {
                rule_material = m.mesh->material();
            }
            rt::FixtureTriangle& lit = lit_triangles.emplace_back();
            for (std::size_t k = 0; k < lit.size(); ++k) {
                core::at(lit, k) = core::at(m.read->positions, core::at(t.vertices, k));
            }
            for (const uint32_t v : t.vertices) {
                if (v < m.read->colours.size()) {
                    const uint32_t c = core::at(m.read->colours, v);
                    constexpr double kFull = 128.0;
                    colour_sum[0] += static_cast<double>((c >> 16U) & 0xFFU) / kFull;
                    colour_sum[1] += static_cast<double>((c >> 8U) & 0xFFU) / kFull;
                    colour_sum[2] += static_cast<double>(c & 0xFFU) / kFull;
                    ++colour_count;
                }
            }
        }
        const RuleTexture look =
            rule_texture(rule_material != nullptr ? core::at(rule_material->textures(), 0) : nullptr, &rule_textures);
        const bool texel_light = d.kind == rt::EmitterKind::kTextured || d.kind == rt::EmitterKind::kGlow;
        const float panel_m2 = rule_material != nullptr ? material_m2[rule_material->checksum()] : 0.0F;
        if (texel_light && rule_material != nullptr && rt::painted_band(look.brightest, panel_m2, l.area)) {
            ++counts.no_fitting; // (a painted band in a panel's texture: no fitting - left out)
            get_log("lights draft: lamp %zu (%s) left out - no fitting: its texture's brightest texels %.2f of white, "
                    "its material %.0f m^2 to its %.2f",
                    l.index, light.id.c_str(), static_cast<double>(look.brightest), static_cast<double>(panel_m2),
                    static_cast<double>(l.area));
            continue;
        }
        const std::array<float, 3> vertex_colour =
            colour_count > 0 ? std::array<float, 3>{static_cast<float>(colour_sum[0] / static_cast<double>(colour_count)),
                                                    static_cast<float>(colour_sum[1] / static_cast<double>(colour_count)),
                                                    static_cast<float>(colour_sum[2] / static_cast<double>(colour_count))}
                             : std::array<float, 3>{};
        // (flux kept) the store shows a vertex's emission interpolated over every triangle it is a corner of: the file's
        // triangles make all their corners emit, so where they are not the data's exact vertices (a lamp only partly on
        // its triangles, or a neighbour sharing a corner) the surface draws another area - its luminance scaled by the
        // data's drawn share over the file's, the lamp's flux the same
        double file_share = 0.0;
        for (const auto& [mi, vertices] : marked) {
            const relit_draft_world::InventoryMesh& m = core::at(meshes, mi);
            const std::vector<Vec3>& positions = m.read->positions;
            for (const std::array<uint32_t, 3>& t : m.read->triangles) {
                if (t[0] >= positions.size() || t[1] >= positions.size() || t[2] >= positions.size() || t[0] == t[1] ||
                    t[1] == t[2] || t[0] == t[2]) {
                    continue;
                }
                const auto in = static_cast<double>(vertices.contains(t[0])) + static_cast<double>(vertices.contains(t[1])) +
                                static_cast<double>(vertices.contains(t[2]));
                if (in > 0.0) {
                    file_share += triangle_area({core::at(positions, t[0]), core::at(positions, t[1]),
                                                 core::at(positions, t[2])}) *
                                  in / 3.0;
                }
            }
        }
        const double data_share = core::at(drawn_share, l.index);
        const float share_scale = file_share > 0.0 && data_share > 0.0 ? static_cast<float>(data_share / file_share) : 1.0F;
        counts.rescaled += std::abs(share_scale - 1.0F) > 1.0e-4F ? 1 : 0;
        draft_colour(d, &light);
        counts.kelvin += light.kelvin_given ? 1 : 0;
        // its brightness: the radiance the data shows it at (rt_light_world.cpp switch_lamps) - its flux over pi x the
        // emitting area that gives its luminance, or (no flux or no luminance) the luminance it is shown at
        if (d.luminance > 0.0F && d.lumens > 0.0F) {
            light.flux_lm = d.lumens;
            light.emitting_m2 = rt::light_emitting_area(d.lumens, d.luminance * share_scale);
        } else if (d.luminance > 0.0F) {
            light.luminance_nits = d.luminance * share_scale;
        } else {
            light.luminance_nits = unit_luminance * y / kPiF * share_scale; // (the data's light / pi)
        }
        light.faces = two_sided ? rt::LightFaces::kBoth : rt::LightFaces::kFront;
        light.pattern = d.kind == rt::EmitterKind::kTextured ? rt::LightPattern::kTexels : rt::LightPattern::kWhole;
        counts.texels += light.pattern == rt::LightPattern::kTexels ? 1 : 0;
        if (d.game_light != 0U) {
            light.on = {.kind = rt::LightSwitchKind::kNode, .node = d.game_light};
            ++counts.by_node;
        } else if (d.switch_sky >= rt::kLampAlwaysOn) {
            light.on = {.kind = rt::LightSwitchKind::kAlways};
            ++counts.always;
        } else if (d.switch_sky > 0.0F) {
            light.on = {.kind = rt::LightSwitchKind::kPhotocell, .photocell = d.switch_sky};
            ++counts.photocell;
        } else {
            light.on = {.kind = rt::LightSwitchKind::kDark};
            ++counts.dark_switch;
        }
        light.draft = draft_note(l);
        // (round GLAZING - lamp_fixtures.h) glowing metal, not a lamp; a hall's fitting a high bay
        if (rt::hot_material(vertex_colour, look.chroma, d.game_light != 0U)) {
            // (round FOUNLOOK2) its temperature and luminance from its own colour as the original drew it
            const std::array<float, 3> shown{vertex_colour[0] * look.mean[0], vertex_colour[1] * look.mean[1],
                                             vertex_colour[2] * look.mean[2]};
            const rt::HotGlow glow = rt::hot_glow(shown, static_cast<double>(unit_luminance));
            light.id = text::format("hot-metal-%zu", l.index);
            light.kelvin_given = true;
            light.kelvin = glow.kelvin;
            light.flux_lm = 0.0F;
            light.emitting_m2 = 0.0F;
            light.luminance_nits = std::round(glow.nits);
            light.pattern = rt::LightPattern::kTexels;
            light.on = {.kind = rt::LightSwitchKind::kAlways};
            light.draft = note_with_rule(
                light.draft, text::format("hot material: vertex colour %.2f %.2f %.2f over a texture of chroma %.2f "
                                          "(mean %.2f %.2f %.2f) - glowing metal, %.0f K, %.0f cd/m^2",
                                          static_cast<double>(vertex_colour[0]), static_cast<double>(vertex_colour[1]),
                                          static_cast<double>(vertex_colour[2]), static_cast<double>(look.chroma),
                                          static_cast<double>(look.mean[0]), static_cast<double>(look.mean[1]),
                                          static_cast<double>(look.mean[2]), static_cast<double>(glow.kelvin),
                                          static_cast<double>(light.luminance_nits)));
            ++counts.hot;
        } else if (const float along = rt::share_along_rails(lit_triangles, rails); along >= rt::kRailShare) {
            ++counts.rails;
            get_log("lights draft: lamp %zu (%s) left out - a grind rail's surface: %.0f %% of it along the level's rails",
                    l.index, light.id.c_str(), static_cast<double>(along * 100.0F));
            continue;
        } else if (const auto copies = high_bay_mounts.find(l.index); copies != high_bay_mounts.end() &&
                   rt::high_bay_fitting(static_cast<rt::LampFixture>(d.fixture), copies->second.roofed,
                                        copies->second.mount)) {
            const rt::FixtureValues& bay = rt::fixture_values(rt::LampFixture::kHighBay);
            light.id = text::format("high-bay-%zu", l.index);
            light.kelvin_given = true;
            light.kelvin = bay.kelvin;
            light.luminance_nits = 0.0F;
            light.flux_lm = bay.lumens;
            light.emitting_m2 = std::max(l.area, rt::light_emitting_area(bay.lumens, bay.luminance));
            light.on = {.kind = rt::LightSwitchKind::kAlways};
            light.draft = note_with_rule(light.draft, text::format("high bay: roofed, its copies hung %.1f m over the floor",
                                                                   static_cast<double>(copies->second.mount)));
            ++counts.high_bays;
        }
        counts.surfaces += light.surfaces.size();
        ++counts.lights;
        file.lights.push_back(std::move(light));
    }
    // (a draft made before at another time of day - whose meshes this one doesn't show: the night state's) merged
    const std::string folder = std::string(build_info::executable_directory()) + kDraftFolder;
    const std::string path = folder + "\\" + rt::light_file_name(inv.scene);
    std::size_t merged = 0;
    {
        std::string text;
        rt::LightFile before;
        if (fs::read_text(path, &text) && rt::read_light_file(text, &before, nullptr) && before.scene == file.scene) {
            merged = merge_drafts(before, &file);
            file.north_given = before.north_given; // (round LD2: the level's compass, the user's - kept)
            file.north_heading = before.north_heading;
        }
    }
    // the lights with no surface in any draft
    std::string listed;
    for (const Lamp* l : unplaced) {
        if (std::ranges::any_of(file.lights, [l](const rt::LightEntry& e) { return lamp_of_note(e.draft) == l->index; })) {
            continue;
        }
        ++counts.unplaced;
        const rt::RelitLamp& d = l->data;
        listed += text::format("%s{ \"id\": %s, \"at\": %s, \"flux_lm\": %.6g, \"colour\": %s%s }",
                               listed.empty() ? "\n    " : ",\n    ", json_text(draft_id(*l)).c_str(),
                               json_vec(d.position).c_str(), static_cast<double>(d.lumens), json_colour(d.light).c_str(),
                               d.game_light != 0U ? text::format(", \"node\": \"%08x\"", d.game_light).c_str() : "");
    }
    if (!listed.empty()) {
        file.unplaced = "[" + listed + "\n  ]";
    }
    // the light cards the rule hides: their materials (a light volume's in its sector)
    std::set<std::string> hidden;
    for (const auto& [mesh, sector] : sectors) {
        if (mesh == nullptr || mesh->material() == nullptr) {
            continue;
        }
        if (rt_record::light_card_material(mesh->material())) {
            hidden.insert(rt::light_card_key(0, mesh->material()->checksum()));
        } else if (rt_record::light_volume_mesh(mesh)) {
            hidden.insert(rt::light_card_key(sector, mesh->material()->checksum()));
        }
    }
    hidden.insert(file.hide.begin(), file.hide.end()); // (with the draft's before)
    file.hide.assign(hidden.begin(), hidden.end());
    counts.cards = file.hide.size();
    fs::disk().make_folders(folder.c_str());
    const fs::Written written = fs::write_text(path, rt::write_light_file(file));
    get_log("lights draft: scene %08x (%s) - %zu lights on %zu surfaces (%zu lights on triangles only partly theirs; "
            "%zu surfaces every triangle of their material, %zu triangles named), %zu by a black body's temperature, "
            "%zu luminances scaled to keep the flux, %zu lamp-texel patterns; switches: %zu light nodes, %zu "
            "always, %zu photocells, %zu dark; %zu emitting surfaces dark in the data (left out), %zu lights with no "
            "surface (unplaced), %zu surfaces with no sector (left out), %zu light cards the rule hides; the level's own "
            "sun %s; %zu lights joined with the draft made before (another time of day); (round GLAZING's rules) %zu hot "
            "material, %zu high bays, %zu with no fitting left out, %zu a grind rail's surface left out -> %s%s",
            inv.scene, file.level.empty() ? "level not named" : file.level.c_str(), counts.lights, counts.surfaces,
            counts.partly, counts.whole, counts.triangles, counts.kelvin, counts.rescaled, counts.texels, counts.by_node,
            counts.always, counts.photocell, counts.dark_switch, counts.dark, counts.unplaced, counts.unkeyed, counts.cards,
            file.sun_given ? "the baked sun" : "none", merged, counts.hot, counts.high_bays, counts.no_fitting, counts.rails, path.c_str(),
            written.written && written.closed ? "" : " (NOT WRITTEN)");
}

// The quantised place of a vertex (a key).
uint64_t place_key(const Vec3& p)
{
    const auto q = [](float v) { return static_cast<uint64_t>(static_cast<int64_t>(std::lround(v / kQuantum)) & 0x1FFFFF); };
    return (q(p[0]) << 42U) | (q(p[1]) << 21U) | q(p[2]);
}

std::shared_ptr<Inventory> build(uint32_t scene, uint64_t serial, bool partial_ok)
{
    std::vector<relit_draft_world::InventoryMesh> meshes;
    std::size_t lent = 0;
    const rt::RelitLevelData* data = relit_draft_world::inventory_meshes(&meshes);
    if (data == nullptr || (lent > 0 && !partial_ok)) {
        return nullptr;
    }
    auto inv = std::make_shared<Inventory>();
    inv->scene = scene;
    inv->serial = serial;
    inv->lent = lent;
    const std::unordered_map<const MeshRef*, uint32_t> sectors = sectors_of_meshes();
    const std::size_t count = data->lamp_list.size();
    inv->lamps.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        core::at(inv->lamps, i).index = i;
        core::at(inv->lamps, i).data = core::at(data->lamp_list, i);
    }
    // each lamp's objects, by what they are on
    std::vector<std::map<SurfaceObject, std::size_t>> object_of(count);
    const auto object_index = [&](std::size_t lamp, const relit_draft_world::InventoryMesh& m) {
        SurfaceObject key;
        const auto found = sectors.find(m.mesh);
        key.sector = found != sectors.end() ? found->second : 0U;
        key.object = m.object != nullptr;
        if (const MaterialRef* material = m.mesh != nullptr ? m.mesh->material() : nullptr; material != nullptr) {
            key.material = material->checksum();
            key.blend = material->blend_modes()[0] & 0xFFFFFFU;
            if (const TextureImage* texture = material->textures()[0]; texture != nullptr) {
                key.texture = texture->checksum;
            }
        }
        key.card = m.glow_card;
        Lamp& l = core::at(inv->lamps, lamp);
        auto& map = core::at(object_of, lamp);
        const auto [at, added] = map.try_emplace(key, l.objects.size());
        if (added) {
            l.objects.push_back(key);
        }
        return at->second;
    };
    // 1. the emitting surfaces: the triangles whose corners are all one lamp's emitting vertices
    std::unordered_map<uint64_t, std::size_t> mesh_at; // (a vertex's place -> its mesh, for the candidates below)
    for (std::size_t mi = 0; mi < meshes.size(); ++mi) {
        const relit_draft_world::InventoryMesh& m = core::at(meshes, mi);
        const std::vector<Vec3>& positions = m.read->positions;
        for (const Vec3& p : positions) {
            mesh_at.emplace(place_key(p), mi);
        }
        if (m.data->emitting.empty()) {
            continue;
        }
        std::vector<uint32_t> lamp_of(positions.size(), kNone);
        for (const rt::RelitEmitting& e : m.data->emitting) {
            if (e.vertex < lamp_of.size() && e.lamp < count) {
                core::at(lamp_of, e.vertex) = e.lamp;
            }
        }
        for (const std::array<uint32_t, 3>& t : m.read->triangles) {
            if (t[0] >= lamp_of.size() || t[1] >= lamp_of.size() || t[2] >= lamp_of.size()) {
                continue;
            }
            const uint32_t lamp = core::at(lamp_of, t[0]);
            if (lamp == kNone || core::at(lamp_of, t[1]) != lamp || core::at(lamp_of, t[2]) != lamp ||
                t[0] == t[1] || t[1] == t[2] || t[0] == t[2]) {
                continue;
            }
            Lamp& l = core::at(inv->lamps, lamp);
            l.emitting = true;
            const std::size_t object = object_index(lamp, m);
            l.surface.push_back({.corners = {core::at(positions, t[0]), core::at(positions, t[1]), core::at(positions, t[2])},
                                 .object = object});
            core::at(l.objects, object).triangles += 1;
        }
    }
    // 2. the candidate triangles the lamps were found from (the data's emissive triangles) - a lamp's surface where it
    //    has no emitting one
    for (const rt::RelitEmissive& e : data->emissive) {
        if (e.lamp >= count) {
            inv->orphan_triangles += 1;
            continue;
        }
        Lamp& l = core::at(inv->lamps, e.lamp);
        if (l.emitting) {
            continue;
        }
        const auto found = mesh_at.find(place_key(e.corners[0]));
        std::size_t object = kNone;
        if (found != mesh_at.end()) {
            object = object_index(e.lamp, core::at(meshes, found->second));
            core::at(l.objects, object).triangles += 1;
        }
        l.surface.push_back({.corners = e.corners, .object = object});
    }
    // 3. each lamp's light node, measures, class and confidence
    const std::vector<rt::GameLight>& nodes = rt::frame_record().game_lights;
    std::unordered_map<uint32_t, std::size_t> node_of;
    for (std::size_t n = 0; n < nodes.size(); ++n) {
        node_of.emplace(core::at(nodes, n).owner, n);
    }
    std::set<uint32_t> listed;
    for (Lamp& l : inv->lamps) {
        const rt::RelitLamp& d = l.data;
        if (d.game_light != 0U) {
            listed.insert(d.game_light);
            if (const auto n = node_of.find(d.game_light); n != node_of.end()) {
                l.node_found = true;
                l.node = core::at(nodes, n->second);
            }
        }
        measure(&l);
        const bool has_surface = !l.surface.empty();
        const auto source = static_cast<rt::RelitLampSource>(d.source);
        const bool lit = std::max({d.light[0], d.light[1], d.light[2]}) > 0.0F && source != rt::RelitLampSource::kNone &&
                         source != rt::RelitLampSource::kNotAFixture;
        l.category = has_surface ? (lit ? Category::kLamp : Category::kGlowOnly)
                                 : (lit ? Category::kLightOnly : Category::kDarkLight);
        if (has_surface) {
            float nearest = 1e30F;
            for (const Triangle& t : l.surface) {
                nearest = std::min(nearest, distance_to_triangle(d.position, t.corners));
            }
            l.offset = nearest;
            // (the light's own size - not its surface's: a card many metres wide with the light hanging over it is a
            // light away from its surface)
            const float own = std::max({d.size, d.core, d.half_length});
            l.away = nearest > std::max(kLeastOffset, kOffsetPerSize * own);
        }
        float score = 0.0F;
        score += d.game_light != 0U ? 1.0F : 0.0F;
        score += l.emitting ? 1.0F : has_surface ? 0.5F : 0.0F;
        score += source == rt::RelitLampSource::kSolved ? 1.0F : 0.0F;
        score -= l.away ? 1.0F : 0.0F;
        l.confidence = score;
        // the flags: where the rule may misread
        const auto fixture = static_cast<rt::LampFixture>(d.fixture);
        if (fixture == rt::LampFixture::kSign || fixture == rt::LampFixture::kNeon) {
            l.flags.emplace_back("sign / neon / lit window (its fixture)");
        }
        if (l.area > kLargeSquareMetres) {
            l.flags.push_back(text::format("large surface %.1f m2 (window, screen, sky?)", static_cast<double>(l.area)));
        }
        if (has_surface && std::ranges::all_of(l.objects, [](const SurfaceObject& o) { return o.card; })) {
            l.flags.emplace_back("light card its only surface");
        }
        if (l.away) {
            l.flags.push_back(text::format("light %.0f units from its surface", static_cast<double>(l.offset)));
        }
        if (source == rt::RelitLampSource::kJoined) {
            l.flags.emplace_back("joined: its light is its fixture's lamp's (round LAMPS3)");
        }
    }
    // 4. the lights with no fixture: the nearest surface of the inventory
    for (Lamp& l : inv->lamps) {
        if (l.category != Category::kLightOnly && l.category != Category::kDarkLight) {
            continue;
        }
        for (const Lamp& other : inv->lamps) {
            for (const Triangle& t : other.surface) {
                const float distance = distance_to_triangle(l.data.position, t.corners);
                if (l.nearest == kNone || distance < l.nearest_distance) {
                    l.nearest = other.index;
                    l.nearest_distance = distance;
                }
            }
        }
    }
    for (const rt::GameLight& n : nodes) {
        if (!listed.contains(n.owner)) {
            inv->unlisted.push_back(n);
        }
    }
    for (const Lamp& l : inv->lamps) {
        core::at(inv->counts, static_cast<std::size_t>(l.category)) += 1;
        if (l.category == Category::kLamp || l.category == Category::kLightOnly) {
            core::at(inv->confidence, l.confidence >= kHigh ? 0U : l.confidence >= kMedium ? 1U : 2U) += 1;
        }
    }
    write_inventory(inv.get());
    if (draft_on()) {
        write_draft(*inv, meshes, *data, sectors); // (round LD1: the level's light file drafted)
    }
    std::size_t away = 0;
    for (const Lamp& l : inv->lamps) {
        away += l.away ? 1 : 0;
    }
    get_log("lamp inventory: scene %08x - %zu of the data's lamps: %zu lamps (surface + light), %zu glows with no light, "
            "%zu lights with no fixture, %zu dark lights; confidence high %zu, medium %zu, low %zu; %zu lights away from "
            "their surface; %zu light nodes not listed, %zu candidate triangles of no lamp%s -> %s",
            scene, count, inv->counts[0], inv->counts[1], inv->counts[2], inv->counts[3], inv->confidence[0],
            inv->confidence[1], inv->confidence[2], away, inv->unlisted.size(), inv->orphan_triangles,
            lent > 0 ? text::format(" (%zu meshes lent to a trace: their surfaces left out)", lent).c_str() : "",
            inv->path.empty() ? "(not written)" : inv->path.c_str());
    return inv;
}

void step()
{
    State& st = state();
    if (!on() && !draft_on()) {
        return;
    }
    if (!st.listening && on()) {
        rt::add_view_listener(&st.view);
        st.listening = true;
    }
    const uint32_t scene = rt_light_world::level_scene();
    const std::shared_ptr<const rt::LevelEmitters> emitters = rt::level_emitters();
    const uint64_t serial = emitters != nullptr ? emitters->serial : 0U;
    if (scene == 0U || serial == 0U) {
        return;
    }
    if (scene != st.tried_scene || serial != st.tried_serial) {
        st.tried_scene = scene;
        st.tried_serial = serial;
        st.tries = 0;
        st.built = false;
        st.inventory = nullptr;
    }
    if (st.built) {
        return;
    }
    // (the level's scripts show their meshes over its first frames: the inventory waits for the matched meshes to hold
    // still kSteadyFrames frames)
    {
        std::vector<relit_draft_world::InventoryMesh> meshes;
        std::size_t lent = 0;
        const bool data = relit_draft_world::inventory_meshes(&meshes) != nullptr;
        const std::size_t now = data ? meshes.size() + lent : 0U;
        st.steady = now == st.meshes ? st.steady + 1 : 0;
        st.meshes = now;
        if (data && st.steady < kSteadyFrames && st.tries < kMostTries) {
            ++st.tries;
            return;
        }
    }
    ++st.tries;
    std::shared_ptr<Inventory> made = build(scene, serial, st.tries >= kMostTries);
    if (made != nullptr) {
        st.inventory = std::move(made);
        st.built = true;
    } else if (st.tries >= kMostTries) {
        st.built = true; // (no relit data for this world: nothing to list)
        get_log("lamp inventory: scene %08x - no relit data matched (nothing listed)", scene);
    }
}

// --- the view ---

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
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange | ImGuiConfigFlags_NoMouse;
        int height = 0;
        if (SDL_Window* window = sys::sdl_window()) {
            SDL_GetWindowSize(window, nullptr, &height);
        }
        st.scale = std::max(1.0F, static_cast<float>(height) / kBaseHeight);
        const frontend::ui_fonts::CompressedFont font = frontend::ui_fonts::inter_semi_bold();
        st.font = io.Fonts->AddFontFromMemoryCompressedTTF(font.data, font.size, kLabelPixels * st.scale);
        io.Fonts->Build();
        if (!frontend::ui_backend::prepare_all()) {
            ImGui::DestroyContext(st.context);
            st.context = nullptr;
            st.failed = true;
            ImGui::SetCurrentContext(*previous);
            get_log("lamp inventory: ImGui couldn't start on the game's window / device - no view");
            return false;
        }
    }
    ImGui::SetCurrentContext(st.context);
    return true;
}

struct Projector {
    rt::Camera camera;
    std::array<float, 4> rect{}; // the output rectangle in ImGui's pixels: x, y, width, height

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
        const float x = c[0] / c[3];
        const float y = c[1] / c[3];
        return {rect[0] + ((x * 0.5F) + 0.5F) * rect[2], rect[1] + (0.5F - (y * 0.5F)) * rect[3]};
    }
    // A segment, cut where it passes behind the eye; false: wholly behind.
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

ImU32 colour_of(const Lamp& l)
{
    switch (l.category) {
    case Category::kLamp:
        return l.confidence >= kHigh ? IM_COL32(60, 230, 90, 255)
               : l.confidence >= kMedium ? IM_COL32(240, 220, 40, 255)
                                         : IM_COL32(255, 140, 30, 255);
    case Category::kGlowOnly: return IM_COL32(240, 60, 240, 255);
    case Category::kLightOnly: return IM_COL32(255, 40, 40, 255);
    case Category::kDarkLight: return IM_COL32(150, 150, 150, 255);
    }
    return IM_COL32(255, 255, 255, 255);
}

// A surface's outline: the edges only one of its triangles has (its border), or its box when it has very many.
void draw_outline(const Lamp& l, const Projector& p, ImDrawList* list, ImU32 colour, float width)
{
    const auto line = [&](const Vec3& a, const Vec3& b) {
        ImVec2 pa;
        ImVec2 pb;
        if (p.segment(a, b, &pa, &pb)) {
            list->AddLine(pa, pb, colour, width);
        }
    };
    if (l.surface.size() > kMostOutlineTriangles) {
        Vec3 low = l.surface.front().corners[0];
        Vec3 high = low;
        for (const Triangle& t : l.surface) {
            for (const Vec3& c : t.corners) {
                for (std::size_t k = 0; k < 3; ++k) {
                    core::at(low, k) = std::min(core::at(low, k), core::at(c, k));
                    core::at(high, k) = std::max(core::at(high, k), core::at(c, k));
                }
            }
        }
        for (uint32_t e = 0; e < 12; ++e) {
            // (the box's 12 edges: a corner and the one across one axis)
            const uint32_t axis = e / 4;
            const uint32_t others = e % 4;
            Vec3 a{};
            for (uint32_t k = 0, bit = 0; k < 3; ++k) {
                if (k == axis) {
                    core::at(a, k) = core::at(low, k);
                } else {
                    core::at(a, k) = ((others >> bit) & 1U) != 0U ? core::at(high, k) : core::at(low, k);
                    ++bit;
                }
            }
            Vec3 b = a;
            core::at(b, axis) = core::at(high, axis);
            line(a, b);
        }
        return;
    }
    std::map<std::pair<uint64_t, uint64_t>, std::pair<int, std::pair<Vec3, Vec3>>> edges;
    for (const Triangle& t : l.surface) {
        for (std::size_t k = 0; k < 3; ++k) {
            const Vec3& a = core::at(t.corners, k);
            const Vec3& b = core::at(t.corners, (k + 1) % 3);
            uint64_t ka = place_key(a);
            uint64_t kb = place_key(b);
            if (ka > kb) {
                std::swap(ka, kb);
            }
            auto& edge = edges[{ka, kb}];
            edge.first += 1;
            edge.second = {a, b};
        }
    }
    for (const auto& [key, edge] : edges) {
        if (edge.first == 1) {
            line(edge.second.first, edge.second.second);
        }
    }
}

void draw_view()
{
    State& st = state();
    const std::shared_ptr<const Inventory> inv = st.inventory;
    if (inv == nullptr) {
        return;
    }
    const View view = st.view.get();
    if (!view.valid || view.output[2] == 0U || view.output[3] == 0U) {
        return;
    }
    ImGuiContext* previous = nullptr;
    if (!begin_context(&previous)) {
        return;
    }
    frontend::ui_backend::new_frame();
    ImGui::NewFrame();
    ImDrawList* list = ImGui::GetForegroundDrawList();
    const ImGuiIO& io = ImGui::GetIO();
    int back_width = 0;
    int back_height = 0;
    frontend::ui_backend::back_buffer_size({.width = &back_width, .height = &back_height});
    const float sx = back_width > 0 ? io.DisplaySize.x / static_cast<float>(back_width) : 1.0F;
    const float sy = back_height > 0 ? io.DisplaySize.y / static_cast<float>(back_height) : 1.0F;
    const Projector p{.camera = view.camera,
                      .rect = {static_cast<float>(view.output[0]) * sx, static_cast<float>(view.output[1]) * sy,
                               static_cast<float>(view.output[2]) * sx, static_cast<float>(view.output[3]) * sy}};
    const float width = kLineWidth * st.scale;
    const float mark = kMarkPixels * st.scale;
    for (const Lamp& l : inv->lamps) {
        const Vec3 at = l.surface.empty() ? l.data.position : l.centre;
        const float distance = length(rt::minus(at, view.camera.position));
        if (distance > kDrawFar) {
            continue;
        }
        const ImU32 colour = colour_of(l);
        if (!l.surface.empty()) {
            draw_outline(l, p, list, colour, width);
        }
        ImVec2 light;
        const bool light_seen = p.point(l.data.position, &light);
        if (l.surface.empty() && light_seen) {
            list->AddCircle(light, mark, colour, 0, width);
            list->AddLine(ImVec2(light.x - mark, light.y - mark), ImVec2(light.x + mark, light.y + mark), colour, width);
            list->AddLine(ImVec2(light.x - mark, light.y + mark), ImVec2(light.x + mark, light.y - mark), colour, width);
        }
        if (l.away) {
            ImVec2 a;
            ImVec2 b;
            if (p.segment(l.centre, l.data.position, &a, &b)) {
                list->AddLine(a, b, IM_COL32(40, 220, 255, 255), width);
                list->AddCircleFilled(b, mark * 0.5F, IM_COL32(40, 220, 255, 255));
            }
        }
        ImVec2 label;
        if (distance <= kLabelFar && p.point(at, &label)) {
            const std::string text =
                text::format("#%zu %s %.1f", l.index,
                             std::string(rt::fixture_name(static_cast<rt::LampFixture>(l.data.fixture))).c_str(),
                             static_cast<double>(l.confidence));
            list->AddText(st.font, st.font->FontSize, ImVec2(label.x + 1.0F, label.y + 1.0F), IM_COL32(0, 0, 0, 200),
                          text.c_str());
            list->AddText(st.font, st.font->FontSize, label, colour, text.c_str());
        }
    }
    const std::string legend = text::format(
        "LAMPS %08x: %zu lamps (green high, yellow medium, orange low)  %zu glows no light (magenta)  %zu lights no "
        "fixture (red)  %zu dark (grey)  cyan: light away from its surface",
        inv->scene, inv->counts[0], inv->counts[1], inv->counts[2], inv->counts[3]);
    list->AddRectFilled(ImVec2(8.0F, 8.0F),
                        ImVec2(16.0F + st.font->CalcTextSizeA(st.font->FontSize, 1e9F, 0.0F, legend.c_str()).x,
                               16.0F + st.font->FontSize),
                        IM_COL32(0, 0, 0, 160));
    list->AddText(st.font, st.font->FontSize, ImVec2(12.0F, 12.0F), IM_COL32(255, 255, 255, 255), legend.c_str());
    ImGui::Render();
    frontend::ui_backend::render();
    ImGui::SetCurrentContext(previous);
}

class LampInventoryExtension final : public ext::Extension {
public:
    void before_draw_world() override { step(); }
    void draw_over_frame() override
    {
        if (on()) {
            draw_view();
        }
    }
    bool draws_over_clean_picture() override { return on(); }
    void device_lost() override
    {
        if (state().context == nullptr) {
            return;
        }
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(state().context);
        frontend::ui_backend::invalidate_context_objects();
        ImGui::SetCurrentContext(previous);
    }
    bool describe(ext::Description* out) override
    {
        const std::string text = summary();
        if (text.empty()) {
            return false;
        }
        out->title = "lamp inventory";
        out->fields = {{"inventory", text}};
        return true;
    }
};

} // namespace

std::string summary()
{
    const std::shared_ptr<const Inventory> inv = state().inventory;
    if (inv == nullptr || !on()) {
        return {};
    }
    return text::format("scene %08x: %zu lamps, %zu glows with no light, %zu lights with no fixture, %zu dark lights - %s",
                        inv->scene, inv->counts[0], inv->counts[1], inv->counts[2], inv->counts[3], inv->path.c_str());
}

ext::Extension& extension()
{
    static core::NoDestroy<LampInventoryExtension> made;
    return made.get();
}

} // namespace render::lamp_inventory
