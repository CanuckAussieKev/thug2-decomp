// NOT ORIGINAL - the level editor's skateability overlay (ours). See level_editor_skate_view.h.

#include "editor/level_editor_skate_view.h"
#include "editor/level_editor_lang.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <unordered_map>
#include <vector>
#include <utility>
#include <array>

#include "base/core/enum_ops.h"
#include "editor/level_editor.h"
#include "editor/level_editor_overlays.h"
#include "editor/level_editor_scenery.h"
#include "editor/level_editor_triggers.h"
#include "editor/level_editor_view.h"
#include "engine/render/coll_static.h"
#include "base/maths/vec4.h"
#include "engine/render/coll_tri.h"
#include "engine/objects/rail_manager.h"
#include "engine/script/param_struct.h"
#include "imgui.h"
#include "game/skate/skate_module.h"
#include "engine/gfx/sector.h"
#include "base/core/checked_index.h"
#include "editor/level_editor_gui_text.h"
#include "engine/script/degree_ratio.h"
#include "base/core/no_destroy.h"
#include "engine/render/coll_obj.h"
#include "base/maths/trig.h"

namespace frontend::level_editor::skate_view {

namespace {

constexpr float kFloorNormalY = 0.97F; // a face whose normal is this upright is floor, flatter ones are banks
constexpr std::uint32_t kFloorColour = 0x6840D850; // the surface kinds overlay colours (ARGB)
constexpr std::uint32_t kBankColour = 0x7040C8C0;
constexpr std::uint32_t kVertColour = 0x88FF8A20;
constexpr std::uint32_t kWallrideColour = 0x78FFD830;
constexpr std::uint32_t kNotSkatableColour = 0x70E03838;
constexpr std::uint32_t kKillColour = 0x90FF1050;
constexpr std::uint32_t kWaterColour = 0x903070FF;
constexpr float kVertAngleDegrees = 45.0F; // the slope angle used when none is given
constexpr float kEdgeThickness = 2.0F;
constexpr float kRailThickness = 3.0F;
constexpr float kLegendInset = 12.0F; // the legend gap from the view corner, at scale 1
constexpr float kLegendBackgroundAlpha = 0.8F;

} // namespace

namespace {

constexpr float kHalf = 0.5F; // half

} // namespace

// --- the pure parts -----------------------------------------------------------------------------------------------

Kind get_classify(FaceClass face_class)
{
    const auto flags = face_class.flags;
    const auto normal_y = face_class.normal_y_;
    const auto threshold = face_class.threshold;
    const auto trigger = face_class.trigger;
    if (trigger == 1) {
        return Kind::kKill;
    }
    if (trigger == 2) {
        return Kind::kWater;
    }
    if (core::any(flags & render::FaceFlag::kNotCollidable)) {
        return Kind::kNone; // (passed through)
    }
    bool skatable = false;
    const bool vert = core::any(flags & render::FaceFlag::kVert);
    // Skatable by its flag, or vert unless marked not skatable.
    if (core::any(flags & render::FaceFlag::kSkatable) ||
        (!core::any(flags & render::FaceFlag::kNotSkatable) && vert)) {
        skatable = true;
    } else if (core::any(flags & render::FaceFlag::kNotSkatable)) {
        return Kind::kNotSkatable;
    } else if (core::any(flags & render::FaceFlag::kWall)) {
        return Kind::kWallride;
    } else {
        skatable = normal_y >= threshold;
    }
    if (!skatable) {
        return Kind::kNotSkatable;
    }
    if (vert) {
        return Kind::kVert;
    }
    return normal_y >= kFloorNormalY ? Kind::kFloor : Kind::kBank;
}

uint32_t get_colour(Kind kind)
{
    switch (kind) {
    case Kind::kFloor:
        return kFloorColour;
    case Kind::kBank:
        return kBankColour;
    case Kind::kVert:
        return kVertColour;
    case Kind::kWallride:
        return kWallrideColour;
    case Kind::kNotSkatable:
        return kNotSkatableColour;
    case Kind::kKill:
        return kKillColour;
    case Kind::kWater:
        return kWaterColour;
    default:
        return 0;
    }
}

const char* get_name(Kind kind)
{
    switch (kind) {
    case Kind::kFloor:
        return "Skatable floor";
    case Kind::kBank:
        return "Bank / ramp (skatable slope)";
    case Kind::kVert:
        return "Vert";
    case Kind::kWallride:
        return "Wallride wall";
    case Kind::kNotSkatable:
        return "Not skatable (bail / wall)";
    case Kind::kKill:
        return "Kill zone";
    case Kind::kWater:
        return "Water (kill zone)";
    default:
        return "";
    }
}

float get_threshold(float angle, float factor)
{
    if (!std::isfinite(angle) || !std::isfinite(factor) || !(factor > 0.0F)) {
        return maths::runtime32::sin(kVertAngleDegrees * maths::kPi / kDegreesPerHalfTurn);
    }
    return std::max(0.0F, std::min(1.0F, static_cast<float>(std::sin(static_cast<double>(angle) * factor))));
}

// --- the game side ----------------------------------------------------------------------------------------------

namespace {

constexpr float kRadius = 3000.0F;
constexpr int kMaxFaces = 12000;
constexpr uint32_t kRail = 0xF040F0FF;

struct Cached {
    const render::TriMeshSource* tri = nullptr;
    V3 min = {}, max = {}, first = {}, last = {};
    int faces = 0;
    float threshold = -1.0F;
    std::vector<V3> points;
    std::vector<uint8_t> kinds;
};
std::unordered_map<uint32_t, Cached>& cache()
{
    static std::unordered_map<uint32_t, Cached> value;
    return value;
}
// NOT ORIGINAL grouping - level_editor_skate_view.cpp's state (were globals). Made on first use, never destroyed
// (level_editor_skate_view_state()).
struct LevelEditorSkateViewState {
    std::array<int, kKinds> counts_{};
    bool capped_{};
    int rail_segments_{};
    float threshold_ = -1.0F;
};

LevelEditorSkateViewState& level_editor_skate_view_state()
{
    static core::NoDestroy<LevelEditorSkateViewState> state;
    return state.get();
}

V3 to_v3(const maths::Vec4& v) { return {.x = v.x, .y = v.y, .z = v.z}; }

float game_threshold()
{
    if (level_editor_skate_view_state().threshold_ < 0.0F) {
        // (0x005003A0: the script float 0x3EEDE4D3 - 0x00478F00 with its assert on, as it asks - times 0x00645464)
        const float angle = script::fetch_float(0x3EEDE4D3U); // (the original also passes 1, unused)
        const float factor = ::commands::kDegreeToRadianRatio;
        level_editor_skate_view_state().threshold_ = get_threshold(angle, factor);
    }
    return level_editor_skate_view_state().threshold_;
}

const Cached& cache_of(uint32_t checksum, const render::TriMeshSource* tri, int trigger)
{
    const V3 min = to_v3(tri->bounds().min);
    const V3 max = to_v3(tri->bounds().max);
    V3 first = {};
    V3 last = {};
    if (tri->vertices() && (tri->num_vertices() != 0U)) {
        first = to_v3(tri->read_stored_vertex(0));
        last = to_v3(tri->read_stored_vertex(tri->num_vertices() - 1));
    }
    auto same = [](V3 a, V3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
    const float threshold = game_threshold();
    Cached& cached = cache()[checksum];
    if (cached.tri == tri && std::cmp_equal(cached.faces, tri->tri_count()) && cached.threshold == threshold &&
        same(cached.min, min) && same(cached.max, max) && same(cached.first, first) && same(cached.last, last)) {
        return cached;
    }
    cached = Cached{};
    cached.tri = tri, cached.min = min, cached.max = max, cached.first = first, cached.last = last,
    cached.faces = tri->tri_count();
    cached.threshold = threshold;
    if (!tri->faces() || !tri->vertices()) {
        return cached;
    }
    for (int face_index = 0; face_index < cached.faces; ++face_index) {
        std::array<V3, 3> corners{};
        bool ok = true;
        for (int k = 0; k < 3 && ok; ++k) {
            const uint32_t index = tri->face_vertex(face_index, k);
            ok = index < tri->num_vertices();
            if (ok) {
                core::at(corners, k) = to_v3(tri->read_stored_vertex(static_cast<int>(index)));
            }
        }
        if (!ok) {
            continue;
        }
        const render::FaceFlag flags = tri->face_flags(face_index);
        const V3 normal =
            perpendicular(core::at(corners, 1) - core::at(corners, 0), core::at(corners, 2) - core::at(corners, 0));
        const float length = std::sqrt(get_dot(normal, normal));
        const float ny = length > 0.0F ? normal.y / length : 0.0F;
        Kind kind = get_classify({.flags = flags, .normal_y_ = ny, .threshold = threshold, .trigger = core::any(flags & render::FaceFlag::kTrigger) ? trigger : 0});
        if (kind == Kind::kNone) {
            continue;
        }
        cached.points.insert(cached.points.end(), corners.begin(), corners.end());
        cached.kinds.push_back(static_cast<uint8_t>(kind));
    }
    return cached;
}

// A sector near the camera with collision: its checksum, its triangles and how far it is.
struct Candidate {
    uint32_t checksum{};
    const render::TriMeshSource* tri{};
    float distance{};
};

// A face drawn: its depth, colour and corners on screen (3 or 4 once clipped).
struct Polygon {
    float depth{};
    uint32_t argb{};
    int count{};
    std::array<float, 4> x{};
    std::array<float, 4> y{};
};

// The near sectors' faces coloured by what a skater can do there, clipped and on screen (at most kMaxFaces).
std::vector<Polygon> gather_polygons(const overlays::Painter& painter, const std::vector<Candidate>& found,
                                     const std::unordered_map<uint32_t, int>& triggers)
{
    std::vector<Polygon> polygons;
    for (const Candidate& candidate : found) {
        auto trigger = triggers.find(candidate.checksum);
        const Cached& cached =
            cache_of(candidate.checksum, candidate.tri, trigger == triggers.end() ? 0 : trigger->second);
        for (size_t kind_index = 0; kind_index < cached.kinds.size(); ++kind_index) {
            if (static_cast<int>(polygons.size()) >= kMaxFaces) {
                level_editor_skate_view_state().capped_ = true;
                break;
            }
            std::array<V3, 4> clipped{};
            const int count = view::clip_triangle_to_near(
                painter.camera(), painter.frame(), painter.near_z(),
                std::span<const V3>(cached.points).subspan(kind_index * 3).first<3>(), clipped);
            if (count == 0) {
                continue;
            }
            Polygon poly = {};
            poly.count = count;
            bool left = true;
            bool right = true;
            bool below = true;
            bool above = true;
            float depth = 0.0F;
            for (int k = 0; k < count; ++k) {
                float nx = 0.0F;
                float ny = 0.0F;
                cast_onto(painter.camera(), painter.frame(), painter.lens(), core::at(clipped, k), painter.near_z() * kHalf, &nx, &ny);
                left = left && nx < -1.0F, right = right && nx > 1.0F, below = below && ny < -1.0F;
                above = above && ny > 1.0F;
                ndc_to_pixel(painter.viewport(), nx, ny, &core::at(poly.x, k), &core::at(poly.y, k));
                depth += -get_dot(core::at(clipped, k) - painter.camera(), painter.frame().back);
            }
            if (left || right || below || above) {
                continue;
            }
            const Kind kind = static_cast<Kind>(core::at(cached.kinds, kind_index));
            poly.depth = depth / static_cast<float>(count);
            poly.argb = get_colour(kind);
            polygons.push_back(poly);
            ++core::at(level_editor_skate_view_state().counts_, core::at(cached.kinds, kind_index));
        }
        if (level_editor_skate_view_state().capped_) {
            break;
        }
    }
    return polygons;
}

// The editor's own kill / water triggers: their boxes outlined.
void outline_added_kills(const overlays::Painter& painter)
{
    for (const triggers::Added& added_trigger : triggers::added_triggers()) {
        if (!added_trigger.alive || added_trigger.spec.kind != triggers::Kind::kKill) {
            continue;
        }
        OrientedBox box = triggers::box_of(added_trigger.pos, added_trigger.yaw, added_trigger.spec.size);
        std::array<V3, kBoxCorners> corner{};
        box_corners(box.origin, box.axes, box.min, box.max, corner);
        const std::array<std::array<int, 2>, 12> edges = {{{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                                  {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}}};
        const uint32_t colour =
            (get_colour(added_trigger.spec.water ? Kind::kWater : Kind::kKill) & 0x00FFFFFF) | 0xFF000000;
        for (const auto& edge : edges) {
            (void)painter.get_seg(core::at(corner, core::at(edge, 0)), core::at(corner, core::at(edge, 1)), colour,
                                  kEdgeThickness);
        }
    }
}

// Grind rails: the rail manager's active segments near the camera.
void draw_rails(const overlays::Painter& painter)
{
    const modules::Skate* skate = modules::Skate::sole();
    auto* rails = skate ? skate->rail_manager().get() : nullptr;
    if (rails && !rails->on_object() && rails->nodes()) {
        int drawn = 0;
        for (int i = 0; i < rails->num(); ++i) {
            const objects::GrindPoint& node = core::at(rails->node_run(), i);
            if (!node.succ() || ((node.flag_bits() & objects::kRailFlagClimbing) != 0U) ||
                ((node.flag_bits() & objects::kRailFlagActive) == 0U)) {
                continue;
            }
            const V3 point_a = {.x = node.at_point().x, .y = node.at_point().y, .z = node.at_point().z};
            const V3 point_b = {
                .x = node.succ()->at_point().x, .y = node.succ()->at_point().y, .z = node.succ()->at_point().z};
            if (painter.span_to(point_a) > kRadius && painter.span_to(point_b) > kRadius) {
                continue;
            }
            if (painter.get_seg(point_a, point_b, kRail, kRailThickness)) {
                ++drawn;
            }
        }
        level_editor_skate_view_state().rail_segments_ = drawn;
    }
}

} // namespace

bool get_shown() { return overlays::get_shown(overlays::kSkateability); }
void set_shown(bool on) { overlays::assign_value(overlays::kSkateability, on); }
void halt() { cache().clear(); }

void add_overlay(const overlays::Painter& painter)
{
    std::memset(level_editor_skate_view_state().counts_.data(), 0, sizeof(level_editor_skate_view_state().counts_));
    level_editor_skate_view_state().capped_ = false;
    level_editor_skate_view_state().rail_segments_ = 0;
    if (!get_shown() || !painter.overlay()) {
        return;
    }
    // The level's kill / water triggers by sector (1 kill, 2 water).
    std::unordered_map<uint32_t, int> triggers;
    for (const triggers::LevelTrigger& level_trigger : triggers::level_triggers()) {
        if (level_trigger.kind == triggers::Kind::kKill && !level_trigger.off) {
            triggers[level_trigger.sector] = level_trigger.calls.water ? 2 : 1;
        }
    }
    struct Walk {
        V3 camera;
        std::vector<Candidate> found;
    } walk = {.camera = painter.camera(), .found = {}};
    scenery::for_each_level_sector(
        [](void* context, uint32_t checksum, render::WorldCell* sector) {
            auto* w = static_cast<Walk*>(context);
            const render::HitMesh* coll = sector->hit_body();
            if (!render::is_static_collider(coll) || (coll->flag_bits() & 4)) {
                return; // (no collision, or switched off)
            }
            const auto* tri = coll->geometry();
            if (!tri || !tri->tri_count() || view::hidden_sector(checksum)) {
                return;
            }
            const float distance = view::distance_to_box(w->camera, to_v3(tri->bounds().min), to_v3(tri->bounds().max));
            if (distance <= kRadius) {
                w->found.push_back({.checksum = checksum, .tri = tri, .distance = distance});
            }
        },
        &walk);
    std::ranges::sort(walk.found, [](const Candidate& a, const Candidate& b) { return a.distance < b.distance; });
    std::vector<Polygon> polygons = gather_polygons(painter, walk.found, triggers);
    std::ranges::sort(polygons, [](const Polygon& a, const Polygon& b) { return a.depth > b.depth; });
    auto& under = painter.overlay()->under;
    for (const Polygon& polygon : polygons) {
        under.push_back({.ax = core::at(polygon.x, 0),
                         .ay = core::at(polygon.y, 0),
                         .bx = core::at(polygon.x, 1),
                         .by = core::at(polygon.y, 1),
                         .cx = core::at(polygon.x, 2),
                         .cy = core::at(polygon.y, 2),
                         .argb = polygon.argb});
        if (polygon.count == 4) {
            under.push_back({.ax = core::at(polygon.x, 0),
                             .ay = core::at(polygon.y, 0),
                             .bx = core::at(polygon.x, 2),
                             .by = core::at(polygon.y, 2),
                             .cx = core::at(polygon.x, 3),
                             .cy = core::at(polygon.y, 3),
                             .argb = polygon.argb});
        }
    }
    // The editor's own kill / water triggers: their boxes outlined.
    outline_added_kills(painter);
    // Grind rails: the rail manager's active segments near the camera.
    draw_rails(painter);
}

void get_legend(float view_x, float view_y, float view_width, float view_height, float scale)
{
    if (!get_shown()) {
        return;
    }
    ImGui::SetNextWindowPos(
        ImVec2(view_x + view_width - (kLegendInset * scale), view_y + view_height - (kLegendInset * scale)),
        ImGuiCond_Always, ImVec2(1.0F, 1.0F));
    ImGui::SetNextWindowBgAlpha(kLegendBackgroundAlpha);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                   ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;
    if (!ImGui::Begin("##skateLegend", nullptr, flags)) {
        ImGui::End();
        return;
    }
    ImGui::TextUnformatted(lang::tr("Skateability"));
    float box = ImGui::GetTextLineHeight();
    auto row = [&](uint32_t argb, const char* name, int count) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const uint32_t abgr = (argb & 0xFF00FF00U) | ((argb >> 16) & 0xFF) | ((argb & 0xFF) << 16);
        ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + box, at.y + box), abgr | kOpaqueAlpha);
        ImGui::Dummy(ImVec2(box, box));
        ImGui::SameLine();
        if (count >= 0) {
            gui::text("%s  %d", name, count);
        } else {
            ImGui::TextUnformatted(name);
        }
    };
    for (int k = 1; k < kKinds; ++k) {
        row(get_colour(static_cast<Kind>(k)), get_name(static_cast<Kind>(k)), core::at(level_editor_skate_view_state().counts_, k));
    }
    row(kRail, "Grind rail (the rail manager's)", level_editor_skate_view_state().rail_segments_);
    gui::text_disabled("Slope limit: normal y %.2f", game_threshold());
    if (level_editor_skate_view_state().capped_) {
        gui::text_disabled("(nearest %d faces)", kMaxFaces);
    }
    ImGui::End();
}

} // namespace frontend::level_editor::skate_view
