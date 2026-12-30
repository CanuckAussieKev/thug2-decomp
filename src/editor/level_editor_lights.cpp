// NOT ORIGINAL - the level editor's Lights mode (level_editor_lights.h).
#include "editor/level_editor_lights.h"

#include <imgui.h>
#include <SDL3/SDL.h>

#include <array>

#include "editor/level_editor.h"
#include "editor/level_editor_actions.h"
#include "editor/level_editor_internal.h"
#include "engine/gfx/lights_mode.h"
#include "platform/run_log.h"

namespace frontend::level_editor::lights {

namespace {

using render::lights_mode::Host;
using internal::fly_camera;
using internal::FlyCamera;

int& action_index()
{
    static int index = -1;
    return index;
}

render::lights_mode::Mode* editor_mode()
{
    render::lights_mode::Mode* mode = render::lights_mode::mode();
    return mode != nullptr && mode->on() && mode->host() == Host::kEditor ? mode : nullptr;
}

void flip()
{
    render::lights_mode::Mode* mode = render::lights_mode::mode();
    if (mode == nullptr) {
        get_log("level editor: no Lights mode (no ray tracing renderer)");
        return;
    }
    mode->set_on(editor_mode() == nullptr, Host::kEditor);
}

} // namespace

void kickoff()
{
    actions::ActStep step;
    step.id = "lights";
    step.name = "Lights";
    step.category = "View";
    step.tip = "Show the level's lights; tag, untag and set them";
    step.kind = actions::Kind::kPress;
    // (Shift+L: L alone is Lock - level_editor_keys.cpp; both fired on one press)
    step.defaults = {{.scancode = SDL_SCANCODE_L, .mods = actions::kShift}};
    step.keys = step.defaults;
    step.run = [] { flip(); };
    step.checked = [] { return editor_mode() != nullptr ? 1 : 0; };
    action_index() = actions::enrol(step);
}

void halt()
{
    if (render::lights_mode::Mode* mode = editor_mode(); mode != nullptr) {
        mode->set_on(false, Host::kEditor);
    }
}

void open()
{
    if (editor_mode() == nullptr) {
        flip();
    }
}

bool takes_clicks() { return editor_mode() != nullptr; }

void draw_marks(void* list, const std::array<float, 4>& view)
{
    if (render::lights_mode::Mode* mode = editor_mode(); mode != nullptr) {
        mode->draw_marks(static_cast<ImDrawList*>(list), view);
    }
}

void pane(const std::array<float, 4>& view, bool hovered, float scale)
{
    if (action_index() >= 0 && actions::squeezed(action_index())) {
        flip();
    }
    render::lights_mode::Mode* mode = editor_mode();
    if (mode == nullptr) {
        return;
    }
    if (hovered && view[2] > 0.0F && view[3] > 0.0F) {
        const ImVec2 mouse = ImGui::GetMousePos();
        const ImGuiIO& io = ImGui::GetIO();
        const render::lights_mode::Pick pick = io.KeyCtrl    ? render::lights_mode::Pick::kRemove
                                               : io.KeyShift ? render::lights_mode::Pick::kAdd
                                               : io.KeyAlt   ? render::lights_mode::Pick::kOnly
                                                             : render::lights_mode::Pick::kSelect;
        mode->pointer((mouse.x - view[0]) / view[2], (mouse.y - view[1]) / view[3],
                      ImGui::IsMouseClicked(ImGuiMouseButton_Left), pick);
    } else {
        mode->pointer(-1.0F, -1.0F, false, render::lights_mode::Pick::kSelect);
    }
    mode->lights_panel(scale);
    std::array<float, 3> eye{};
    std::array<float, 3> target{};
    if (mode->take_jump(&eye, &target)) {
        FlyCamera& camera = fly_camera();
        camera.free_camera_ = true;
        camera.pos_ = {.x = eye[0], .y = eye[1], .z = eye[2]};
        yaw_pitch_from_back(make_unit({.x = eye[0] - target[0], .y = eye[1] - target[1], .z = eye[2] - target[2]}),
                            {.yaw = &camera.yaw_, .pitch = &camera.pitch_});
    }
}

} // namespace frontend::level_editor::lights
