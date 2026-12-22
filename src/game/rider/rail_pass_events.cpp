// NOT ORIGINAL - [debug] rail_pass_events: the skater going through a rail, logged with what the rail's collision is
// (see collision_events.h "rail pass-through"). Our own debugging aid, not in the original game; it reads the game's
// state and casts its own probes - nothing the physics uses is changed.

#include "game/rider/collision_events.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>

#include "base/core/checked_index.h"
#include "base/core/enum_ops.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "base/maths/vec4.h"
#include "engine/ext/extension.h"
#include "engine/objects/rail_manager.h"
#include "engine/render/coll_obj.h"
#include "engine/sys/mlp.h"
#include "game/rider/core_physics.h"
#include "game/rider/core_physics_fields.h"
#include "game/rider/skater_score.h"
#include "game/skate/point_tally.h"
#include "game/skate/skate_module.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"

namespace skater::collision_events {

namespace {

constexpr uint32_t kForwardHeight = 0xD4205C9B; // Skater_First_Forward_Collision_Height
constexpr float kAcross = 14.0F;                // the probes across a rail: this far out on each side
constexpr float kNearRail = 24.0F;              // a face this near a rail segment (seen from above) is the rail's
constexpr float kWallNormalUp = 0.5F;           // a face whose normal is less than this along the skater's up is a wall to him
constexpr float kUprightUpY = 0.7F;             // the skater's up at least this far along the world's: upright
constexpr int kGrindRecent = 30;                // a grind outcome this many frames old is still named
constexpr int kStateLip = 3;
constexpr int kStateRail = 4;
constexpr std::size_t kLineBytes = 384;
constexpr std::size_t kNoticeBytes = 96;
constexpr std::size_t kNoteBytes = 64;
constexpr std::size_t kVecBytes = 64;

struct RailPassState {
    uint32_t grind_frame = 0;
    const char* grind_outcome = nullptr;
    int events = 0;
};

RailPassState& rail_pass_state()
{
    static core::NoDestroy<RailPassState> state;
    return state.get();
}

using V3 = std::array<float, 3>;

V3 v3_of(const maths::Vec4& v) { return {v.x, v.y, v.z}; }

std::string text_of(const V3& v)
{
    std::array<char, kVecBytes> text{};
    text::format_to(text, "%.1f,%.1f,%.1f", std::get<0>(v), std::get<1>(v), std::get<2>(v));
    return text.data();
}

// The distance (seen from above) from p to the segment a-b.
float flat_distance(const V3& p, const V3& a, const V3& b)
{
    const float ex = std::get<0>(b) - std::get<0>(a);
    const float ez = std::get<2>(b) - std::get<2>(a);
    const float wx = std::get<0>(p) - std::get<0>(a);
    const float wz = std::get<2>(p) - std::get<2>(a);
    const float ee = (ex * ex) + (ez * ez);
    const float t = ee > 0.0F ? std::clamp(((wx * ex) + (wz * ez)) / ee, 0.0F, 1.0F) : 0.0F;
    return std::hypot(wx - (ex * t), wz - (ez * t));
}

// What the event says about the rail that was gone through.
struct RailPass {
    const char* kind = "node";
    const objects::GrindPoint* node = nullptr; // (null: a mesh with no rail node within reach)
    V3 a{}, b{};                               // the segment
    V3 at{};                                   // where (on the rail, or the face's hit point)
    float rise = 0;                            // how far the rail / hit was over the skater's position
    Face face;                                 // (mesh: the face met from behind)
    std::array<Face, 3> probes;                // as_skater, from_far_side, all_faces
};

// The three probes across the rail at `at`, square to it (`across`: a unit vector, seen from above, pointing to the
// side the skater came from), at `height`.
void probe_across(RailPass& pass, const V3& across, float height)
{
    const V3 near = {std::get<0>(pass.at) + (std::get<0>(across) * kAcross), height,
                     std::get<2>(pass.at) + (std::get<2>(across) * kAcross)};
    const V3 far = {std::get<0>(pass.at) - (std::get<0>(across) * kAcross), height,
                    std::get<2>(pass.at) - (std::get<2>(across) * kAcross)};
    std::get<0>(pass.probes) = probe_face(near, far, false);
    std::get<1>(pass.probes) = probe_face(far, near, false);
    std::get<2>(pass.probes) = probe_face(near, far, true);
}

// The across direction of segment a-b (seen from above) pointing to `side`'s side.
V3 across_towards(const V3& a, const V3& b, const V3& side)
{
    const float ex = std::get<0>(b) - std::get<0>(a);
    const float ez = std::get<2>(b) - std::get<2>(a);
    const float length = std::hypot(ex, ez);
    if (length <= 0.0F) {
        return {1.0F, 0.0F, 0.0F};
    }
    V3 across = {-ez / length, 0.0F, ex / length};
    const float side_dot = ((std::get<0>(side) - std::get<0>(a)) * std::get<0>(across)) +
                           ((std::get<2>(side) - std::get<2>(a)) * std::get<2>(across));
    if (side_dot < 0.0F) {
        across = {-std::get<0>(across), 0.0F, -std::get<2>(across)};
    }
    return across;
}

objects::GrindRailHub* level_rails()
{
    auto* skate = modules::Skate::sole();
    return skate ? skate->rail_manager().get() : nullptr;
}

// The first rail segment the move goes through (null: none) - into `pass`.
bool find_node_pass(const RailFrame& before, const RailFrame& now, RailPass& pass)
{
    objects::GrindRailHub* rails = level_rails();
    if (!rails || !rails->nodes() || rails->on_object()) {
        return false;
    }
    const float lo_x = std::min(std::get<0>(before.pos), std::get<0>(now.pos));
    const float hi_x = std::max(std::get<0>(before.pos), std::get<0>(now.pos));
    const float lo_z = std::min(std::get<2>(before.pos), std::get<2>(now.pos));
    const float hi_z = std::max(std::get<2>(before.pos), std::get<2>(now.pos));
    float best = 2.0F;
    for (const objects::GrindPoint& node : rails->node_run()) {
        const objects::GrindPoint* next = node.succ();
        // (a rail not made yet - a goal's, until its script Creates it - isn't a rail: the skater can't grind it, so
        // going through where it will be is no pass-through)
        if (!next || (node.flag_bits() & objects::kRailFlagClimbing) != 0U ||
            (node.flag_bits() & objects::kRailFlagActive) == 0U) {
            continue;
        }
        const V3 a = v3_of(node.at_point());
        const V3 b = v3_of(next->at_point());
        if (std::max(std::get<0>(a), std::get<0>(b)) < lo_x || std::min(std::get<0>(a), std::get<0>(b)) > hi_x ||
            std::max(std::get<2>(a), std::get<2>(b)) < lo_z || std::min(std::get<2>(a), std::get<2>(b)) > hi_z) {
            continue;
        }
        const RailCrossing crossing = cross_rail(before.pos, now.pos, a, b);
        if (!through_rail(crossing) || crossing.path_at >= best) {
            continue;
        }
        best = crossing.path_at;
        pass.kind = "node";
        pass.node = &node;
        pass.a = a;
        pass.b = b;
        pass.rise = crossing.rise;
        for (int k = 0; k < 3; ++k) {
            core::at(pass.at, k) = core::at(a, k) + ((core::at(b, k) - core::at(a, k)) * crossing.rail_at);
        }
    }
    return pass.node != nullptr;
}

// The rail segment nearest `p` (seen from above) within kNearRail, its height within kRailBodyReach of p's, or null.
const objects::GrindPoint* rail_near(const V3& p)
{
    objects::GrindRailHub* rails = level_rails();
    if (!rails || !rails->nodes() || rails->on_object()) {
        return nullptr;
    }
    const objects::GrindPoint* found = nullptr;
    float best = kNearRail;
    for (const objects::GrindPoint& node : rails->node_run()) {
        const objects::GrindPoint* next = node.succ();
        if (!next || (node.flag_bits() & objects::kRailFlagClimbing) != 0U) {
            continue;
        }
        const V3 a = v3_of(node.at_point());
        const V3 b = v3_of(next->at_point());
        const float distance = flat_distance(p, a, b);
        const float low = std::min(std::get<1>(a), std::get<1>(b)) - kRailBodyReach;
        const float high = std::max(std::get<1>(a), std::get<1>(b)) + kRailBodyReach;
        if (distance < best && std::get<1>(p) >= low && std::get<1>(p) <= high) {
            best = distance;
            found = &node;
        }
    }
    return found;
}

// A rail's collision met from behind at the feeler's height (`lift` along the skater's `up`): the move cast
// backwards. Only a face that is a wall to the skater (a ramp he rides up isn't).
bool find_mesh_pass(const RailFrame& before, const RailFrame& now, float lift, const V3& up, RailPass& pass)
{
    const V3 from = {std::get<0>(now.pos) + (std::get<0>(up) * lift), std::get<1>(now.pos) + (std::get<1>(up) * lift),
                     std::get<2>(now.pos) + (std::get<2>(up) * lift)};
    const V3 to = {std::get<0>(before.pos) + (std::get<0>(up) * lift),
                   std::get<1>(before.pos) + (std::get<1>(up) * lift),
                   std::get<2>(before.pos) + (std::get<2>(up) * lift)};
    const Face face = probe_face(from, to, false);
    const float along_up = (std::get<0>(face.normal) * std::get<0>(up)) + (std::get<1>(face.normal) * std::get<1>(up)) +
                           (std::get<2>(face.normal) * std::get<2>(up));
    if (!face.hit || std::fabs(along_up) >= kWallNormalUp) {
        return false;
    }
    const objects::GrindPoint* node = rail_near(face.point);
    if (!node && (face.flags & core::to_underlying(render::FaceFlag::kNoParkEdit)) == 0U) {
        return false;
    }
    pass.kind = "mesh";
    pass.node = node;
    pass.face = face;
    pass.at = face.point;
    pass.rise = lift;
    if (node) {
        pass.a = v3_of(node->at_point());
        pass.b = v3_of(node->succ()->at_point());
    }
    return true;
}

std::string grind_text(uint32_t frame)
{
    const RailPassState& state = rail_pass_state();
    if (!state.grind_outcome || frame - state.grind_frame > static_cast<uint32_t>(kGrindRecent)) {
        return "none";
    }
    std::array<char, kNoteBytes> text{};
    text::format_to(text, "%s@-%u", state.grind_outcome, frame - state.grind_frame);
    return text.data();
}

void emit(SkaterPhysicsModule* component, const RailFrame& before, const RailFrame& now, RailPass& pass, float lift)
{
    int repeats = 0;
    if (quiet_spot_again(pass.at, &repeats)) {
        return;
    }
    // The probes across the rail at the feeler's height over the skater where he went through.
    V3 across{};
    if (pass.node) {
        across = across_towards(pass.a, pass.b, before.pos);
    } else {
        // (no rail node: across the face, towards its front - the side the skater ended on is its front's)
        const float nx = std::get<0>(pass.face.normal);
        const float nz = std::get<2>(pass.face.normal);
        const float length = std::hypot(nx, nz);
        across = length > 0.0F ? V3{-nx / length, 0.0F, -nz / length} : V3{1.0F, 0.0F, 0.0F};
    }
    const float height = std::get<1>(pass.at) - pass.rise + lift;
    probe_across(pass, across, height);

    RailPassState& state = rail_pass_state();
    const int number = ++state.events;
    static build_info::LiveInt shots{"debug", "collision_event_screenshots", 1};
    std::string screenshot = "-";
    if (shots.on()) {
        std::array<char, kNoteBytes> note{};
        text::format_to(note, "rail pass %d", number);
        screenshot = ext::request_event_shot(note.data()) ? "requested" : "busy";
    }
    const std::string rail = pass.node ? checksum_name(pass.node->label()) : std::string("-");
    const std::string next = pass.node ? checksum_name(pass.node->succ()->label()) : std::string("-");
    const char* active = "-";
    if (pass.node) {
        active = (pass.node->flag_bits() & objects::kRailFlagActive) != 0U ? "1" : "0";
    }
    std::array<char, kLineBytes> head{};
    text::format_to(head, "rail-pass: n=%d level=%s frame=%u kind=%s rail=%s next=%s active=%s rise=%.1f", number,
                    loaded_level_name().c_str(), now.frame, pass.kind, rail.c_str(), next.c_str(), active, pass.rise);
    std::string line = head.data();
    line += " segment=" + (pass.node ? text_of(pass.a) + ">" + text_of(pass.b) : std::string("-"));
    line += " at=" + text_of(pass.at);
    line += " pos_before=" + text_of(before.pos) + " pos=" + text_of(now.pos) + " vel=" + text_of(now.vel);
    line += " face=" + face_text(pass.face, &checksum_name);
    line += " as_skater=" + face_text(std::get<0>(pass.probes), &checksum_name);
    line += " from_far_side=" + face_text(std::get<1>(pass.probes), &checksum_name);
    line += " all_faces=" + face_text(std::get<2>(pass.probes), &checksum_name);
    line += " repeats=" + std::to_string(repeats) + " screenshot=" + screenshot;

    const float speed = std::sqrt((std::get<0>(now.vel) * std::get<0>(now.vel)) +
                                  (std::get<1>(now.vel) * std::get<1>(now.vel)) +
                                  (std::get<2>(now.vel) * std::get<2>(now.vel)));
    uint32_t last_trick = 0;
    if (objects::RiderPointKeeper* score = component->score(); score && score->points_held()) {
        last_trick = score->points_held()->fetch_newest_trick_key();
    }
    if (last_trick == 0xFFFFFFFFU) {
        last_trick = 0; // (an emptied trick log)
    }
    const char* physics = now.physics == 0 ? "skating" : (now.physics == 1 ? "walking" : "-");
    std::array<char, kLineBytes> detail{};
    text::format_to(detail,
                    "rail-pass-detail: n=%d state_before=%s state=%s physics=%s speed=%.1f trick=%d balance=%s "
                    "last_trick=%s grind=%s feeler_height=%.1f",
                    number, skater_state_name(before.state), skater_state_name(now.state), physics, speed,
                    now.trick ? 1 : 0, balance_kind_name(now.balance),
                    last_trick != 0U ? checksum_name(last_trick).c_str() : "-", grind_text(now.frame).c_str(), lift);

    get_log("%s", line.c_str());
    get_log("%s", detail.data());
    std::array<char, kNoticeBytes> notice{};
    text::format_to(notice, "Through a rail: %s%s", pass.node ? rail.c_str() : "rail mesh",
                    screenshot == "requested" ? " (screenshot)" : "");
    ext::show_notice(notice.data());
}

} // namespace

bool rail_pass_on()
{
    static build_info::LiveInt on{"debug", "rail_pass_events", 1};
    return get_on() && on.on();
}

void note_grind(SkaterPhysicsModule* /*component*/, const char* outcome)
{
    RailPassState& state = rail_pass_state();
    if (!rail_pass_on()) {
        return;
    }
    state.grind_frame = frame_loop::frames_run();
    state.grind_outcome = outcome;
}

RailCrossing cross_rail(const std::array<float, 3>& p0, const std::array<float, 3>& p1, const std::array<float, 3>& a,
                        const std::array<float, 3>& b)
{
    RailCrossing crossing;
    const float dx = std::get<0>(p1) - std::get<0>(p0);
    const float dz = std::get<2>(p1) - std::get<2>(p0);
    const float ex = std::get<0>(b) - std::get<0>(a);
    const float ez = std::get<2>(b) - std::get<2>(a);
    const float denominator = (dx * ez) - (dz * ex);
    if (std::fabs(denominator) < 1e-6F) {
        return crossing; // (parallel, or no move)
    }
    const float wx = std::get<0>(a) - std::get<0>(p0);
    const float wz = std::get<2>(a) - std::get<2>(p0);
    const float path_at = ((wx * ez) - (wz * ex)) / denominator;
    const float rail_at = ((wx * dz) - (wz * dx)) / denominator;
    if (path_at < 0.0F || path_at > 1.0F || rail_at < 0.0F || rail_at > 1.0F) {
        return crossing;
    }
    crossing.crossed = true;
    crossing.path_at = path_at;
    crossing.rail_at = rail_at;
    const float rail_y = std::get<1>(a) + ((std::get<1>(b) - std::get<1>(a)) * rail_at);
    const float path_y = std::get<1>(p0) + ((std::get<1>(p1) - std::get<1>(p0)) * path_at);
    crossing.rise = rail_y - path_y;
    return crossing;
}

bool through_rail(const RailCrossing& crossing)
{
    return crossing.crossed && crossing.rise > kRailBoardClear && crossing.rise < kRailBodyReach;
}

void check_rail_pass(SkaterPhysicsModule* component, const RailFrame& before, const RailFrame& now)
{
    // (on a rail or a lip in either frame: riding it, or getting on / off)
    if (before.state == kStateRail || now.state == kStateRail || before.state == kStateLip || now.state == kStateLip) {
        return;
    }
    if (before.pos == now.pos) {
        return;
    }
    // (the skater's own tuning value, as the forward feeler reads it - core_physics_walls.cpp check_wall_ahead)
    const float lift = physics::tuning_float_lookup(kForwardHeight, physics::object_of(component));
    const V3 up = v3_of(core::at(physics::object_of(component)->basis_frame().row, 1));
    RailPass pass;
    // (a rail crossed seen from above counts only while the skater stands upright - on a ramp's vert face his body
    // lies along the ground and the coping's rail is crossed from below by design)
    const bool upright = std::get<1>(up) >= kUprightUpY;
    if (!(upright && find_node_pass(before, now, pass)) && !find_mesh_pass(before, now, lift, up, pass)) {
        return;
    }
    emit(component, before, now, pass, lift);
}

} // namespace skater::collision_events
