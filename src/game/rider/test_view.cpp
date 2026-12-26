// Test views: teleport standing, the camera lock (game/rider/test_view.h). NOT ORIGINAL.

#include "game/rider/test_view.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <array>
#include <sstream>
#include <vector>
#include <string>
#include <optional>
#include <numbers>

#include "engine/gfx/view_cam.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/render/probe_ray.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/script/context.h"
#include "game/skate/skate_module.h"
#include "game/rider/rider.h"
#include "game/rider/walk_camera.h"
#include "engine/objects/compositemgr.h"
#include "engine/objects/entity.h"
#include "engine/objects/model_component.h"
#include "engine/objects/motion.h"
#include "engine/objects/rigidbody_component.h"
#include "base/core/down_cast.h"
#include "engine/sys/mlp.h"
#include "platform/run_log.h"
#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"
#include "base/core/format.h"

namespace frontend::test_view {

namespace {

constexpr float kMinDirectionLength = 1e-6F;
constexpr float kMinRightLength = 1e-4F;
constexpr double kDegreesPerHalfTurn = 180.0;

constexpr uint32_t kSkaterCamObject = 0x967C138C; // the camera object (by id: game/online/gamenet_players.cpp's)
constexpr uint32_t kWalkCamera = 0xC7D37EC2;      // WalkCamera
constexpr int kCutFrames = 3;                     // the walk camera's frames that jump straight to its target

constexpr float kProbeAbove = 12.0F;  // the ground ray starts this far above the point...
constexpr float kProbeBelow = 4000.0F; // ...and ends this far below it

Vec3 perpendicular(Vec3 a, Vec3 b)
{
    return {.x = (a.y * b.z) - (a.z * b.y), .y = (a.z * b.x) - (a.x * b.z), .z = (a.x * b.y) - (a.y * b.x)};
}
float len_of(Vec3 v) { return std::sqrt((v.x * v.x) + (v.y * v.y) + (v.z * v.z)); }
Vec3 scale_tool(Vec3 v, float factor) { return {.x = v.x * factor, .y = v.y * factor, .z = v.z * factor}; }

struct Lock {
    bool on;
    CameraHold hold;
    uint32_t frame; // (the game frame it was locked at)
};

Lock& lock()
{
    static core::NoDestroy<Lock> state;
    return state.get();
}

maths::Vec4 get_row(Vec3 v, float w) { return {.x = v.x, .y = v.y, .z = v.z, .w = w}; }

// The local skater (the skate module's 0x00566520; null with none).
objects::Rider* local_skater()
{
    auto* skate = modules::Skate::sole();
    return skate ? skate->get_home_rider() : nullptr;
}

// The game's collision ray (render::ProbeRay: static collision, the nearest hit) from `from` to `to`.
bool ground_below(Vec3 point, float* y)
{
    // (the game's memory layout, as level_editor_carry.cpp's first_hit: static collision only, nothing to release)
    render::ProbeRay ray_storage;
    render::ProbeRay* feeler = &ray_storage;
    const maths::Vec4 start = {.x = point.x, .y = point.y + kProbeAbove, .z = point.z, .w = 1.0F};
    const maths::Vec4 end = {.x = point.x, .y = point.y - kProbeBelow, .z = point.z, .w = 1.0F};
    if (feeler->get_collision_along(&start, &end, false) == 0) {
        return false;
    }
    *y = feeler->contact_pos().y;
    return true;
}

// TeleportSkaterStanding pos=(x, y, z) [heading=<degrees>]
bool cfunc_teleport_skater_standing(script::Struct* params, script::Context /*context*/)
{
    script::VectorValue pos = {};
    if (!params || !params->fetch_vec("pos", &pos, 0)) {
        get_log("TeleportSkaterStanding: pos=(x, y, z) needed");
        return false;
    }
    float heading = 0.0F;
    const bool has_heading = params->fetch_float("heading", &heading, 0);
    Vec3 at = {};
    const std::string why = jump_to({.x = pos.x, .y = pos.y, .z = pos.z}, has_heading, heading, &at);
    if (!why.empty()) {
        get_log("TeleportSkaterStanding: %s", why.c_str());
        return false;
    }
    return true;
}

} // namespace

// --- the pieces -------------------------------------------------------------------------------------------------

std::optional<CameraRows> camera_rows(Vec3 direction)
{
    const float length = len_of(direction);
    if (!(length > kMinDirectionLength)) {
        return std::nullopt;
    }
    const Vec3 back = scale_tool(direction, -1.0F / length);
    Vec3 right = perpendicular({.x = 0.0F, .y = 1.0F, .z = 0.0F}, back);
    const float rl = len_of(right);
    if (!(rl > kMinRightLength)) {
        return std::nullopt;
    }
    right = scale_tool(right, 1.0F / rl);
    Vec3 u = perpendicular(back, right);
    u = scale_tool(u, 1.0F / len_of(u));
    return CameraRows{.right = right, .up = u, .back = back};
}

std::optional<CameraRows> camera_rows_up(Vec3 direction, Vec3 up)
{
    const float length = len_of(direction);
    if (!(length > kMinDirectionLength)) {
        return std::nullopt;
    }
    const Vec3 back = scale_tool(direction, -1.0F / length);
    Vec3 right = perpendicular(up, back);
    const float rl = len_of(right);
    if (!(rl > kMinRightLength)) {
        return std::nullopt;
    }
    right = scale_tool(right, 1.0F / rl);
    Vec3 u = perpendicular(back, right);
    u = scale_tool(u, 1.0F / len_of(u));
    return CameraRows{.right = right, .up = u, .back = back};
}

void standing_rows(float heading_degrees, Vec3* right, Vec3* up, Vec3* at)
{
    const double heading_radians = static_cast<double>(heading_degrees) * std::numbers::pi / 180.0;
    auto sine = static_cast<float>(std::sin(heading_radians));
    auto cosine = static_cast<float>(std::cos(heading_radians));
    *at = {.x = sine, .y = 0.0F, .z = cosine};
    *up = {.x = 0.0F, .y = 1.0F, .z = 0.0F};
    *right = perpendicular(*up, *at); // (cos, 0, -sin): heading 0 gives the identity
}

// --- the game ---------------------------------------------------------------------------------------------------

namespace {

// jump_to's body; `snap`: put down on the ground below (else exactly at `position` - drop_to).
std::string place_skater(Vec3 position, bool has_heading, float heading_degrees, Vec3* out_position, bool on_board,
                         bool snap)
{
    objects::Rider* skater = local_skater();
    if (!skater) {
        return "no local skater";
    }
    if (!has_heading) {
        const maths::Vec4& at = core::at(skater->basis_frame().row, 2);
        heading_degrees =
            static_cast<float>(std::atan2(static_cast<double>(at.x), static_cast<double>(at.z)) * kDegreesPerHalfTurn / std::numbers::pi);
    }
    float ground = 0.0F;
    const bool grounded = snap && ground_below(position, &ground);
    if (grounded) {
        position.y = ground;
    }
    Vec3 right{};
    Vec3 up{};
    Vec3 at{};
    standing_rows(heading_degrees, &right, &up, &at);
    // (the skater's own custom restart kept and put back: only the restart's code is borrowed)
    const maths::Vec4 saved_pos = skater->custom_restart().pos();
    const maths::Mat4 saved_matrix = skater->custom_restart().matrix();
    const bool saved_walking = skater->custom_restart().walking();
    skater->custom_restart().set_pos(get_row(position, 1.0F));
    core::at(skater->custom_restart().matrix().row, 0) = get_row(right, 0.0F);
    core::at(skater->custom_restart().matrix().row, 1) = get_row(up, 0.0F);
    core::at(skater->custom_restart().matrix().row, 2) = get_row(at, 0.0F);
    core::at(skater->custom_restart().matrix().row, 3) = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    skater->custom_restart().set_walking(!on_board);
    skater->skip_to_custom_restart();
    skater->custom_restart().set_pos(saved_pos);
    skater->custom_restart().set_matrix(saved_matrix);
    skater->custom_restart().set_walking(saved_walking);
    // A teleport is a cut: the walk camera turned straight to the skater's new facing and put behind it within its
    // next frames (as the game's own spectate does), not swung round from wherever it looked before - start_at's
    // heading is what the player sees first.
    auto* cameras = core::down_cast<objects::GameEntity>(objects::EntityHub::look_up_entity(kSkaterCamObject));
    objects::ObjectModule* walk = cameras != nullptr ? cameras->fetch_module(kWalkCamera) : nullptr;
    if (!on_board && walk != nullptr) {
        auto* foot = core::down_cast<objects::FootView>(walk);
        foot->apply_queued_change();
        foot->set_instant_frames(kCutFrames);
    }
    get_log("test view: skater teleported %s to (%.1f, %.1f, %.1f) heading %.1f degrees%s",
            on_board ? "on its board" : "standing", position.x, position.y, position.z, heading_degrees,
            grounded ? " (on the ground below)" : (snap ? " (no ground below: as given)" : " (in the air: as given)"));
    if (out_position) {
        *out_position = position;
    }
    return {};
}

} // namespace

std::string jump_to(Vec3 position, bool has_heading, float heading_degrees, Vec3* out_position, bool on_board)
{
    return place_skater(position, has_heading, heading_degrees, out_position, on_board, true);
}

std::string drop_to(Vec3 position, float heading_degrees, float speed, Vec3* out_position)
{
    const std::string failed = place_skater(position, true, heading_degrees, out_position, true, false);
    if (!failed.empty()) {
        return failed;
    }
    Vec3 right{};
    Vec3 up{};
    Vec3 at{};
    standing_rows(heading_degrees, &right, &up, &at);
    local_skater()->vel() = {.x = at.x * speed, .y = 0.0F, .z = at.z * speed, .w = 1.0F}; // (w 1 as the engine writes velocities)
    get_log("test view: skater dropped moving %.1f a second along its heading", static_cast<double>(speed));
    return {};
}

std::vector<CameraPose> read_camera_path(const std::string& sidecar)
{
    constexpr std::size_t kLineNumbers = 7; // (the frame, the position, the direction)
    constexpr double kLongestGap = 600.0;   // (frames without a line: more than this isn't one movement)
    std::vector<CameraPose> path;
    std::istringstream lines(sidecar);
    std::string line;
    bool inside = false;
    double frame = 0.0;
    while (std::getline(lines, line)) {
        if (line.starts_with('[')) {
            inside = line.starts_with("[camera path]");
            continue;
        }
        if (!inside) {
            continue;
        }
        for (char& c : line) {
            if (c == ':' || c == '(' || c == ')' || c == ',') {
                c = ' ';
            }
        }
        std::istringstream words(line);
        std::array<double, kLineNumbers> n{};
        std::size_t read = 0;
        while (read < kLineNumbers && (words >> core::at(n, read))) {
            ++read;
        }
        if (read != kLineNumbers) {
            continue;
        }
        if (!path.empty() && (core::at(n, 0) <= frame || core::at(n, 0) > frame + kLongestGap)) {
            continue;
        }
        for (; !path.empty() && frame + 1.0 < core::at(n, 0); frame += 1.0) {
            path.push_back(path.back());
        }
        frame = core::at(n, 0);
        path.push_back({.position = {.x = static_cast<float>(core::at(n, 1)),
                                     .y = static_cast<float>(core::at(n, 2)),
                                     .z = static_cast<float>(core::at(n, 3))},
                        .direction = {.x = static_cast<float>(core::at(n, 4)),
                                      .y = static_cast<float>(core::at(n, 5)),
                                      .z = static_cast<float>(core::at(n, 6))}});
    }
    return path;
}

CameraPose camera_pose_at(const CameraHold& hold, uint32_t frames)
{
    if (!hold.path.empty()) {
        return core::at(hold.path, std::min(static_cast<std::size_t>(frames), hold.path.size() - 1));
    }
    const uint32_t moved = hold.move_frames > 0 ? std::min(frames, hold.move_frames) : frames;
    const auto steps = static_cast<double>(moved);
    // (in double: the 1000th frame's pose the same as a tool computes it from the same numbers)
    const double turn = static_cast<double>(hold.turn_degrees) * steps * std::numbers::pi / kDegreesPerHalfTurn;
    const double sine = std::sin(turn);
    const double cosine = std::cos(turn);
    const double dx = hold.direction.x;
    const double dz = hold.direction.z;
    return {.position = {.x = static_cast<float>(static_cast<double>(hold.position.x) + (static_cast<double>(hold.drift.x) * steps)),
                         .y = static_cast<float>(static_cast<double>(hold.position.y) + (static_cast<double>(hold.drift.y) * steps)),
                         .z = static_cast<float>(static_cast<double>(hold.position.z) + (static_cast<double>(hold.drift.z) * steps))},
            // (a heading grows from +z toward +x: x' = x cos + z sin, z' = z cos - x sin)
            .direction = {.x = static_cast<float>((dx * cosine) + (dz * sine)),
                          .y = hold.direction.y,
                          .z = static_cast<float>((dz * cosine) - (dx * sine))}};
}

namespace {
bool has_up(const CameraHold& hold) { return hold.up.x != 0.0F || hold.up.y != 0.0F || hold.up.z != 0.0F; }
std::optional<CameraRows> hold_rows(const CameraHold& hold, Vec3 direction)
{
    return has_up(hold) ? camera_rows_up(direction, hold.up) : camera_rows(direction);
}
// (round TWINSPOT) viewport 0's camera as place_camera last saw it, and the field of view last drawn for it
struct DrawnView {
    gfx::ViewCam* camera = nullptr;
    bool seen = false;
    Vec3 position{};
    Vec3 forward{};
    Vec3 up{};
    float angle = 0.0F;
    bool clean = false;
};
DrawnView& drawn_view()
{
    static DrawnView view;
    return view;
}
} // namespace

bool lock_camera(const CameraHold& hold)
{
    const std::optional<CameraRows> rows = hold_rows(hold, hold.direction);
    if (!rows) {
        return false;
    }
    lock() = {.on = true, .hold = hold, .frame = frame_loop::frames_run()};
    get_log("test view: camera locked at frame %u at (%.4f, %.4f, %.4f) looking along (%.5f, %.5f, %.5f), drifting (%.4f, "
            "%.4f, %.4f) and turning %.4f degrees a frame for %u frames (0: for ever)",
            lock().frame, hold.position.x, hold.position.y, hold.position.z, hold.direction.x, hold.direction.y,
            hold.direction.z, hold.drift.x, hold.drift.y, hold.drift.z, hold.turn_degrees, hold.move_frames);
    if (hold.fov > 0.0F || has_up(hold)) {
        get_log("test view: the lock's field of view %.4f degrees (0: the game's), its up (%.5f, %.5f, %.5f)", hold.fov,
                hold.up.x, hold.up.y, hold.up.z);
    }
    return true;
}

void unlock_camera()
{
    if (lock().on) {
        get_log("test view: camera unlocked");
    }
    lock().on = false;
}

bool camera_locked() { return lock().on; }

namespace {
bool& measuring_flag()
{
    static bool on = false;
    return on;
}
} // namespace

void set_measuring(bool on) { measuring_flag() = on; }

bool measuring() { return measuring_flag(); }

void place_camera(gfx::ViewCam* camera, int viewport)
{
    if (!camera || viewport != 0) {
        return;
    }
    DrawnView& drawn = drawn_view();
    drawn.camera = camera;
    if (lock().on) {
        const CameraPose pose = camera_pose_at(lock().hold, frame_loop::frames_run() - lock().frame);
        const std::optional<CameraRows> rows = hold_rows(lock().hold, pose.direction);
        if (rows) { // (a turn keeps the direction's height: never straight up or down once locked)
            camera->set_at_point(get_row(pose.position, 1.0F));
            core::at(camera->basis_frame().row, 0) = get_row(rows->right, 0.0F);
            core::at(camera->basis_frame().row, 1) = get_row(rows->up, 0.0F);
            core::at(camera->basis_frame().row, 2) = get_row(rows->back, 0.0F);
        }
    }
    const maths::Vec4& at = camera->at_point();
    const maths::Vec4& up = core::at(camera->basis_frame().row, 1);
    const maths::Vec4& back = core::at(camera->basis_frame().row, 2);
    drawn.seen = true;
    drawn.position = {.x = at.x, .y = at.y, .z = at.z};
    drawn.forward = {.x = -back.x, .y = -back.y, .z = -back.z};
    drawn.up = {.x = up.x, .y = up.y, .z = up.z};
}

float view_angle(gfx::ViewCam* camera, float angle)
{
    DrawnView& drawn = drawn_view();
    if (camera == nullptr || camera != drawn.camera) {
        return angle;
    }
    const float used = lock().on && lock().hold.fov > 0.0F ? lock().hold.fov : angle;
    drawn.angle = used;
    return used;
}

void set_clean_picture(bool on)
{
    drawn_view().clean = on;
    get_log("test view: the clean picture %s (no HUD, no panels, no counters; the skater drawn)", on ? "on" : "off");
}

bool clean_picture() { return drawn_view().clean; }

namespace {
struct Hold {
    int frames = 0;
    maths::Vec4 pos{};
    std::vector<std::pair<uint32_t, maths::Vec4>> objects;
};
objects::GameEntity* moving_object(uint32_t id)
{
    auto* object = core::down_cast<objects::GameEntity>(objects::EntityHub::look_up_entity(id));
    return object != nullptr && (object->fetch_module(objects::KinematicsModule::kType) != nullptr ||
                                 object->fetch_module(objects::BodyDynamicsModule::kType) != nullptr)
               ? object
               : nullptr;
}
Hold& hold() { static Hold h; return h; }
} // namespace

bool hold_skater(int frames)
{
    objects::Rider* skater = local_skater();
    if (skater == nullptr) {
        hold().frames = 0;
        return false;
    }
    hold().frames = frames;
    hold().pos = skater->at_point();
    if (frames <= 0) {
        hold().objects.clear();
    }
    get_log("test view: the skater held at (%.3f, %.3f, %.3f) for %d frames", hold().pos.x, hold().pos.y, hold().pos.z,
            frames);
    return true;
}

bool hold_object(uint32_t id, Vec3 position)
{
    objects::GameEntity* object = moving_object(id);
    if (object == nullptr) {
        return false;
    }
    const maths::Vec4 at{.x = position.x, .y = position.y, .z = position.z, .w = 1.0F};
    // (put there now as well: an object on a path takes its path's point at its next update, so in a frozen world - the
    // console's measure - this is where it stays; while the world runs, the frames' holds put it back after its update)
    object->at_point() = at;
    object->old_pos() = at;
    // (and its model drawn there: in a frozen world the model's frame step doesn't run, so it would stay where it was)
    if (objects::ObjectModule* model = object->fetch_module(objects::MeshInstanceModule::kType)) {
        model->tick_frame();
    }
    if (hold().frames > 0) {
        hold().objects.emplace_back(id, at);
    }
    return true;
}

std::string objects_text()
{
    std::string out;
    objects::EntityHub* hub = objects::object_hub_slot().get();
    if (hub == nullptr) {
        return out;
    }
    hub->for_each(
        [](objects::Entity* entity, void* data) {
            auto* object = core::down_cast<objects::GameEntity>(entity);
            if (object->fetch_module(objects::KinematicsModule::kType) == nullptr &&
                object->fetch_module(objects::BodyDynamicsModule::kType) == nullptr) {
                return;
            }
            const maths::Vec4& at = object->at_point();
            auto* text = static_cast<std::string*>(data);
            *text += text::format("%s%u %.4f %.4f %.4f", text->empty() ? "" : "; ", object->ident(), at.x, at.y, at.z);
        },
        &out);
    return out;
}

void hold_frame()
{
    if (hold().frames <= 0) {
        return;
    }
    objects::Rider* skater = local_skater();
    if (skater == nullptr) {
        hold().frames = 0;
        return;
    }
    --hold().frames;
    skater->at_point() = hold().pos;
    skater->old_pos() = hold().pos;
    skater->vel() = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F}; // (w 1 as the engine writes velocities)
    for (const auto& [id, pos] : hold().objects) {
        if (objects::GameEntity* object = moving_object(id)) {
            object->at_point() = pos;
            object->old_pos() = pos;
        }
    }
    if (hold().frames == 0) {
        hold().objects.clear();
    }
}

std::string where_text()
{
    std::string out;
    if (objects::Rider* skater = local_skater()) {
        const maths::Vec4& at = skater->at_point();
        const maths::Vec4& ahead = core::at(skater->basis_frame().row, 2);
        const double heading = std::atan2(static_cast<double>(ahead.x), static_cast<double>(ahead.z)) * kDegreesPerHalfTurn /
                               std::numbers::pi;
        out += text::format("skater %.4f %.4f %.4f heading %.4f at %.5f %.5f %.5f", at.x, at.y, at.z, heading, ahead.x,
                            ahead.y, ahead.z);
    } else {
        out += "skater none";
    }
    if (const DrawnView& drawn = drawn_view(); drawn.seen) {
        out += text::format("; camera %.4f %.4f %.4f dir %.6f %.6f %.6f up %.6f %.6f %.6f fov %.4f", drawn.position.x,
                            drawn.position.y, drawn.position.z, drawn.forward.x, drawn.forward.y, drawn.forward.z, drawn.up.x,
                            drawn.up.y, drawn.up.z, drawn.angle);
    } else {
        out += "; camera none";
    }
    return out;
}

void register_script_functions()
{
    static const auto kFunctions = std::to_array<script::NativeCommand>({
        {.name = "TeleportSkaterStanding", .function = &cfunc_teleport_skater_standing},
    });
    script::install_script_functions(kFunctions);
}

} // namespace frontend::test_view
