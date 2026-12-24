// NOT ORIGINAL - the extension points' registry and dispatch (extension.h).

#include "engine/ext/extension.h"

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/no_destroy.h"
#include "engine/gfx/level_cover.h"
#include "platform/run_log.h"

namespace ext {

namespace {

constexpr size_t kMaxExtensions = 32;

// NOT ORIGINAL grouping - the extensions app/ registered, in their order. Made on first use, never destroyed
// (registry()).
struct Registry {
    std::array<Extension*, kMaxExtensions> extensions_{};
    size_t count_{};
};

Registry& registry()
{
    static core::NoDestroy<Registry> state;
    return state.get();
}

std::span<Extension* const> registered()
{
    return std::span<Extension* const>(registry().extensions_).first(registry().count_);
}

} // namespace

void add(Extension& extension)
{
    // (one past kMaxExtensions ends the game with core::at's report)
    core::at(registry().extensions_, registry().count_++) = &extension;
}

void prepare_input()
{
    for (Extension* extension : registered()) {
        extension->prepare_input();
    }
}

void menu_frame(modules::FrontEnd* front_end)
{
    const bool owned = game_owner() != nullptr;
    for (Extension* extension : registered()) {
        extension->menu_frame(front_end, owned);
    }
    for (Extension* extension : registered()) {
        extension->after_menu_frame(front_end, owned);
    }
}

uint32_t menu_event(uint32_t event)
{
    for (Extension* extension : registered()) {
        event = extension->menu_event(event);
    }
    return event;
}

Extension* game_owner()
{
    for (Extension* extension : registered()) {
        if (extension->owns_game()) {
            return extension;
        }
    }
    return nullptr;
}

bool game_input_blocked()
{
    // (round LS2) a level's first frames under the loading screen (engine/gfx/level_cover.h): the player has no control
    // until the first frame shown - the steps that run under it (the level's own time-of-day scripts, a network game's)
    // read no key or controller
    if (render::level_cover::covered()) {
        return true;
    }
    for (Extension* extension : registered()) {
        if (extension->blocks_game_input()) {
            return true;
        }
    }
    return false;
}

void before_draw_world()
{
    for (Extension* extension : registered()) {
        extension->before_draw_world();
    }
}

void place_camera(gfx::ViewCam* camera, int viewport)
{
    for (Extension* extension : registered()) {
        extension->place_camera(camera, viewport);
    }
}

float near_plane(gfx::ViewCam* camera, float near_z)
{
    for (Extension* extension : registered()) {
        near_z = extension->near_plane(camera, near_z);
    }
    return near_z;
}

float view_angle(gfx::ViewCam* camera, float angle)
{
    for (Extension* extension : registered()) {
        angle = extension->view_angle(camera, angle);
    }
    return angle;
}

void view_drawn(const ViewNote& view)
{
    for (Extension* extension : registered()) {
        extension->view_drawn(view);
    }
}

namespace {

// The extension whose views the frame being drawn has (view_count).
Extension*& views_owner()
{
    static Extension* owner = nullptr;
    return owner;
}

} // namespace

int view_count()
{
    views_owner() = nullptr;
    for (Extension* extension : registered()) {
        const int count = extension->view_count();
        if (count > kMostViews) {
            static bool logged = false;
            if (!logged) {
                logged = true;
                get_log("ERROR - extensions: an extension asked for %d views in a frame (at most %d) - the frame drawn "
                        "once, as the game (logged once)",
                        count, kMostViews);
            }
            return 0;
        }
        if (count > 0) {
            views_owner() = extension;
            return count;
        }
    }
    return 0;
}

bool begin_view(int index, ViewPass* pass)
{
    return views_owner() != nullptr && views_owner()->begin_view(index, pass);
}

void end_views()
{
    if (views_owner() != nullptr) {
        views_owner()->end_views();
    }
    views_owner() = nullptr;
}

void draw_over_frame()
{
    if (overlays_hidden()) {
        // (a clean picture: nothing over the frame - photo mode - but a debug view of the picture asked for)
        for (Extension* extension : registered()) {
            if (extension->draws_over_clean_picture()) {
                extension->draw_over_frame();
            }
        }
        return;
    }
    for (Extension* extension : registered()) {
        extension->draw_over_frame();
    }
}

void before_present(bool rendering)
{
    for (Extension* extension : registered()) {
        extension->before_present(rendering);
    }
}

bool keeps_every_frame()
{
    for (Extension* extension : registered()) {
        if (extension->keeps_every_frame()) {
            return true;
        }
    }
    return false;
}

LoopPace loop_pace(bool covered)
{
    LoopPace pace;
    pace.covered = covered;
    for (Extension* extension : registered()) {
        if (extension->loop_pace(&pace)) {
            return pace;
        }
    }
    LoopPace own;
    own.covered = covered;
    return own;
}

void held_frame()
{
    for (Extension* extension : registered()) {
        extension->held_frame();
    }
}

bool draws_2d()
{
    for (Extension* extension : registered()) {
        if (!extension->draws_2d() || extension->hides_overlays()) {
            return false;
        }
    }
    return true;
}

namespace {
struct PictureState {
    bool wanted = false;
    bool drawn_over = false;
};
PictureState& picture_state()
{
    static PictureState made;
    return made;
}
} // namespace

void want_picture(bool wanted) { picture_state().wanted = wanted; }

bool picture_wanted() { return picture_state().wanted; }

void note_drawn_over_picture() { picture_state().drawn_over = true; }

bool take_drawn_over_picture() { return std::exchange(picture_state().drawn_over, false); }

bool overlays_hidden()
{
    for (Extension* extension : registered()) {
        if (extension->hides_overlays()) {
            return true;
        }
    }
    return false;
}

void device_lost()
{
    for (Extension* extension : registered()) {
        extension->device_lost();
    }
}

void before_screen_layout()
{
    for (Extension* extension : registered()) {
        extension->before_screen_layout();
    }
}

bool uses_front_end_overlay()
{
    for (Extension* extension : registered()) {
        if (extension->uses_front_end_overlay()) {
            return true;
        }
    }
    return false;
}

bool skips_intro_movies()
{
    for (Extension* extension : registered()) {
        if (extension->skips_intro_movies()) {
            return true;
        }
    }
    return false;
}

void scene_loaded(const char* name, bool is_net)
{
    for (Extension* extension : registered()) {
        extension->scene_loaded(name, is_net);
    }
}

void level_load_asked(uint32_t load)
{
    for (Extension* extension : registered()) {
        extension->level_load_asked(load);
    }
}

bool plays_edited_copy()
{
    for (Extension* extension : registered()) {
        if (extension->plays_edited_copy()) {
            return true;
        }
    }
    return false;
}

bool session_copy(uint32_t load, SessionCopy* out)
{
    for (Extension* extension : registered()) {
        if (extension->session_copy(load, out)) {
            return true;
        }
    }
    return false;
}

bool copy_offered(uint32_t load, const SessionCopy* copy, std::string* why)
{
    bool played = true;
    for (Extension* extension : registered()) {
        played = extension->copy_offered(load, copy, why) && played;
    }
    return played;
}

bool added_gaps(const goals::GapTally* checklist, std::vector<std::string>* names,
                std::vector<std::string>* level_names)
{
    for (Extension* extension : registered()) {
        if (extension->added_gaps(checklist, names, level_names)) {
            return true;
        }
    }
    return false;
}

bool* feature_switch(const char* key)
{
    for (Extension* extension : registered()) {
        bool* on = extension->feature_switch(key);
        if (on != nullptr) {
            return on;
        }
    }
    return nullptr;
}

bool draws_unfocused()
{
    for (Extension* extension : registered()) {
        if (extension->draws_unfocused()) {
            return true;
        }
    }
    return false;
}

bool holds_quit()
{
    for (Extension* extension : registered()) {
        if (extension->holds_quit()) {
            return true;
        }
    }
    return false;
}

void game_quitting()
{
    for (Extension* extension : registered()) {
        extension->game_quitting();
    }
}

bool takes_pause_key(int scancode)
{
    for (Extension* extension : registered()) {
        if (extension->takes_pause_key(scancode)) {
            return true;
        }
    }
    return false;
}

void open_editor_when_up()
{
    for (Extension* extension : registered()) {
        extension->open_editor_when_up();
    }
}

void editor_opening_frame(modules::FrontEnd* front_end)
{
    for (Extension* extension : registered()) {
        extension->editor_opening_frame(front_end);
    }
}

std::string screen_command(const std::string& line, bool* done)
{
    std::string result;
    for (Extension* extension : registered()) {
        if (extension->screen_command(line, done, &result)) {
            return result;
        }
    }
    *done = true;
    return "error: no screens to drive";
}

std::string screen_result()
{
    std::string result;
    for (Extension* extension : registered()) {
        if (extension->screen_result(&result)) {
            return result;
        }
    }
    return {};
}

void screen_cancel()
{
    for (Extension* extension : registered()) {
        extension->screen_cancel();
    }
}

bool screen_up(const std::string& name)
{
    for (Extension* extension : registered()) {
        if (extension->screen_up(name)) {
            return true;
        }
    }
    return false;
}

std::string screen_status()
{
    std::string status;
    for (Extension* extension : registered()) {
        if (extension->screen_status(&status)) {
            return status;
        }
    }
    return {};
}

bool request_event_shot(const std::string& note, const std::string& path)
{
    for (Extension* extension : registered()) {
        if (extension->request_event_shot(note, path)) {
            return true;
        }
    }
    return false;
}

void show_notice(const std::string& text)
{
    for (Extension* extension : registered()) {
        extension->show_notice(text);
    }
}

bool last_view(std::span<float, 3> position, std::span<float, 3> forward)
{
    for (Extension* extension : registered()) {
        if (extension->last_view(position, forward)) {
            return true;
        }
    }
    return false;
}

std::vector<Description> describe()
{
    std::vector<Description> sections;
    for (Extension* extension : registered()) {
        Description section;
        if (extension->describe(&section)) {
            sections.push_back(std::move(section));
        }
    }
    return sections;
}

bool show_message(const std::string& text, double seconds)
{
    for (Extension* extension : registered()) {
        if (extension->show_message(text, seconds)) {
            return true;
        }
    }
    return false;
}

} // namespace ext
