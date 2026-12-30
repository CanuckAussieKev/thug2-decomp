// NOT ORIGINAL - the level editor's way to the Look panel (level_editor_look.h).
#include "editor/level_editor_look.h"

#include <SDL3/SDL.h>

#include "editor/level_editor_actions.h"
#include "editor/level_editor_lights.h"
#include "engine/gfx/look_panel.h"
#include "platform/run_log.h"

namespace frontend::level_editor::look {

namespace {

using render::look_panel::Host;

int& action_index()
{
    static int index = -1;
    return index;
}

render::look_panel::Panel* editor_panel()
{
    render::look_panel::Panel* panel = render::look_panel::panel();
    return panel != nullptr && panel->on() && panel->host() == Host::kEditor ? panel : nullptr;
}

void flip()
{
    render::look_panel::Panel* panel = render::look_panel::panel();
    if (panel == nullptr) {
        get_log("level editor: no Look panel");
        return;
    }
    panel->set_on(editor_panel() == nullptr, Host::kEditor);
}

} // namespace

void kickoff()
{
    actions::ActStep step;
    step.id = "look";
    step.name = "Look";
    step.category = "View";
    step.tip = "Change the level's time, air, colours and every other visual setting";
    step.kind = actions::Kind::kPress;
    step.defaults = {{.scancode = SDL_SCANCODE_K, .mods = actions::kShift}};
    step.keys = step.defaults;
    step.run = [] { flip(); };
    step.checked = [] { return editor_panel() != nullptr ? 1 : 0; };
    action_index() = actions::enrol(step);
}

void halt()
{
    if (render::look_panel::Panel* panel = editor_panel(); panel != nullptr) {
        panel->set_on(false, Host::kEditor);
    }
}

void pane(float scale)
{
    if (action_index() >= 0 && actions::squeezed(action_index())) {
        flip();
    }
    if (render::look_panel::Panel* panel = editor_panel(); panel != nullptr) {
        panel->window(scale);
        if (panel->take_lamps_request()) {
            lights::open();
        }
    }
}

} // namespace frontend::level_editor::look
