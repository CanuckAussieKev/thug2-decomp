// NOT ORIGINAL (round MENUCAM) - the main menu's camera, the user's own (menu_camera.h).

#include "game/front_end/menu_camera.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <sstream>
#include <string>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/format.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/assets/resource_registry.h"
#include "engine/config/settings_live.h"
#include "engine/gfx/view_cam.h"
#include "engine/objects/anim_movies.h"
#include "engine/script/param_struct.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"

namespace frontend::menu_camera {

namespace {

constexpr const char* kSection = "frontend";
constexpr const char* kKey = "menu_camera";
constexpr std::size_t kTextSize = 256;
constexpr float kMostPitch = 89.0F;
constexpr float kLeastFov = 1.0F;
constexpr float kMostFov = 179.0F;
constexpr double kRadians = 3.14159265358979323846 / 180.0;
const uint32_t kFirstView = checksums::hash_from_text("first_view");

struct State {
    Camera camera;
    bool has_camera = false;
    bool read = false;     // the ini read once at least
    uint32_t clip = 0U;    // the main-menu clip's file (its name's checksum) - 0: the level loaded names none
    bool installed = false; // the stand-in given to the camera animations
};

State& state()
{
    static State value;
    return value;
}

void read_ini()
{
    State& menu = state();
    std::array<char, kTextSize> text{};
    build_info::fetch_text(kSection, kKey, "", text.data(), text.size());
    Camera camera;
    const bool had = menu.has_camera;
    menu.has_camera = text[0] != '\0' && from_text(text.data(), &camera);
    if (menu.has_camera) {
        menu.camera = camera;
    } else if (text[0] != '\0') {
        get_log("menu camera: [%s] %s=%s isn't a camera (x y z yaw pitch fov) - the clip's own", kSection, kKey, text.data());
    }
    if (!menu.read || had != menu.has_camera) {
        get_log("menu camera: %s", menu.has_camera ? ("the saved one - " + to_text(menu.camera)).c_str() : "the clip's own");
    }
    menu.read = true;
}

// The camera's rows (right, up, back - the view looks along -back) from its angles: the free camera's convention
// (devtools/demo_camera_path.h rows_of, the screenshot sidecar's heading) - yaw 0 along +z, 90 along +x.
void put_on(const Camera& camera, maths::Vec4* position, maths::Mat4* rows)
{
    const double yaw = static_cast<double>(camera.yaw) * kRadians;
    const double pitch = static_cast<double>(std::clamp(camera.pitch, -kMostPitch, kMostPitch)) * kRadians;
    const maths::Vec4 back = {.x = static_cast<float>(-std::sin(yaw) * std::cos(pitch)),
                              .y = static_cast<float>(-std::sin(pitch)),
                              .z = static_cast<float>(-std::cos(yaw) * std::cos(pitch)),
                              .w = 0.0F};
    // right = (0, 1, 0) x back, up = back x right
    const double flat = std::sqrt((static_cast<double>(back.x) * back.x) + (static_cast<double>(back.z) * back.z));
    const maths::Vec4 right = {.x = static_cast<float>(back.z / flat), .y = 0.0F, .z = static_cast<float>(-back.x / flat), .w = 0.0F};
    const maths::Vec4 up = {.x = (back.y * right.z) - (back.z * right.y),
                            .y = (back.z * right.x) - (back.x * right.z),
                            .z = (back.x * right.y) - (back.y * right.x),
                            .w = 0.0F};
    *position = {.x = camera.x, .y = camera.y, .z = camera.z, .w = 1.0F};
    core::at(rows->row, 0) = right;
    core::at(rows->row, 1) = up;
    core::at(rows->row, 2) = back;
    core::at(rows->row, 3) = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
}

// objects::set_camera_clip_stand_in: the saved camera for the main-menu clip, by its file, while its level is loaded.
bool stand_in(uint32_t clip, maths::Vec4* position, maths::Mat4* rows, float* fov)
{
    const State& menu = state();
    if (!menu.has_camera || menu.clip == 0U || assets::asset_file(clip) != menu.clip) {
        return false;
    }
    put_on(menu.camera, position, rows);
    *fov = menu.camera.fov;
    return true;
}

void install()
{
    State& menu = state();
    if (!menu.installed) {
        objects::set_camera_clip_stand_in(&stand_in);
        menu.installed = true;
    }
}

} // namespace

std::string to_text(const Camera& camera)
{
    return text::format("%.1f %.1f %.1f %.2f %.2f %.2f", static_cast<double>(camera.x), static_cast<double>(camera.y),
                        static_cast<double>(camera.z), static_cast<double>(camera.yaw), static_cast<double>(camera.pitch),
                        static_cast<double>(camera.fov));
}

bool from_text(const std::string& text, Camera* out)
{
    std::istringstream in(text);
    Camera camera;
    if (!(in >> camera.x >> camera.y >> camera.z >> camera.yaw >> camera.pitch >> camera.fov)) {
        return false;
    }
    std::string rest;
    if (in >> rest) {
        return false;
    }
    for (const float value : {camera.x, camera.y, camera.z, camera.yaw, camera.pitch, camera.fov}) {
        if (!std::isfinite(value)) {
            return false;
        }
    }
    if (camera.fov < kLeastFov || camera.fov > kMostFov) {
        return false;
    }
    camera.pitch = std::clamp(camera.pitch, -kMostPitch, kMostPitch);
    *out = camera;
    return true;
}

bool saved(Camera* out)
{
    if (!state().read) {
        read_ini();
    }
    if (state().has_camera && out != nullptr) {
        *out = state().camera;
    }
    return state().has_camera;
}

bool save(const Camera* camera)
{
    std::string why;
    const int setting = config::live::find_named(std::string(kSection) + "/" + kKey, &why);
    if (setting < 0) {
        get_log("menu camera: not saved - %s", why.c_str());
        return false;
    }
    config::live::Write write{.setting = setting, .value = camera != nullptr ? to_text(*camera) : "", .remove = camera == nullptr};
    if (!config::live::write({write})) {
        get_log("menu camera: not saved - %s couldn't be written", config::live::ini_path().c_str());
        return false;
    }
    install();
    read_ini();
    get_log("menu camera: %s - [%s] %s=%s", camera != nullptr ? "saved" : "cleared", kSection, kKey, write.value.c_str());
    return true;
}

void level_launching(script::Struct* level)
{
    install();
    read_ini();
    const char* clip = nullptr;
    State& menu = state();
    menu.clip = (level != nullptr && level->fetch_text(kFirstView, &clip, 0) && clip != nullptr)
                    ? checksums::hash_from_text(clip)
                    : 0U;
}

bool level_here() { return state().clip != 0U; }

bool place_first_view(const char* clip, gfx::ViewCam* camera)
{
    install();
    read_ini();
    State& menu = state();
    menu.clip = clip != nullptr ? checksums::hash_from_text(clip) : 0U;
    if (!menu.has_camera || menu.clip == 0U) {
        return false;
    }
    put_on(menu.camera, camera->fetch_location(), camera->fetch_mat());
    camera->remember_prev_pos();
    camera->change_h_fov(menu.camera.fov);
    get_log("first view: from the saved menu camera (%s)", to_text(menu.camera).c_str());
    return true;
}

} // namespace frontend::menu_camera
