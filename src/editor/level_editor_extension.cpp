// NOT ORIGINAL - the level editor as an extension (level_editor_extension.h).

#include "editor/level_editor_extension.h"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "editor/level_editor.h"
#include "editor/level_editor_ghost.h"
#include "editor/level_editor_hud.h"
#include "editor/level_editor_layout.h"
#include "editor/level_editor_levels.h"
#include "editor/level_editor_open.h"
#include "editor/level_editor_play.h"
#include "editor/level_editor_playtest.h"
#include "editor/level_editor_shell.h"
#include "editor/level_editor_split.h"
#include "editor/level_editor_triggers.h"
#include "editor/level_editor_ui.h"
#include "editor/level_editor_ui_app.h"
#include "engine/ext/extension.h"
#include "game/front_end/start_level.h"

namespace frontend::level_editor {

namespace {

class LevelEditorExtension final : public ext::Extension {
public:
    void register_script_commands() override { register_script_functions(); }
    void prepare_input() override { prepare_all(); }

    // While it runs: its own input logic (a requested exit - Escape - runs level_editor_exit); otherwise play from
    // here's way back to the editor (F5 / Ctrl+P) and play testing (the skater's trail, a restart's play from here).
    // The editor mode's own steps either way (level_editor_shell.h).
    void menu_frame(modules::FrontEnd* front_end, bool game_owned) override
    {
        shell::tick_frame(front_end);
        if (game_owned) {
            input_logic();
            return;
        }
        perform::tick_frame(front_end);
        play_test::tick_frame(front_end);
    }

    bool owns_game() override { return live_now(); }
    bool pass_pause_key(bool down) override { return level_editor::pass_pause_key(down); }
    // (playing in the Scene panel: the game's keys and controller only while the panel has the focus)
    // (the editor mode: also while its pages are up and while it edits - level_editor_shell.h)
    bool blocks_game_input() override
    {
        return shell::blocks_game_input() || (!live_now() && ui::app::blocks_game_input());
    }
    bool holds_quit() override { return shell::holds_quit(); }
    bool takes_pause_key(int scancode) override { return perform::takes_pause_key(scancode); }
    // (the editor mode: straight to its Start page)
    bool skips_intro_movies() override { return shell::on(); }

    // The automation channel's `fe editor ...` (level_editor_shell.h).
    bool screen_command(const std::string& line, bool* done, std::string* result) override
    {
        return shell::screen_command(line, done, result);
    }
    bool screen_result(std::string* result) override { return shell::screen_result(result); }
    void screen_cancel() override { shell::screen_cancel(); }
    bool screen_status(std::string* status) override { return shell::screen_status(status); }

    // (then the ghosts asked for - level_editor_ghost.h: drawn in this frame's 3D view)
    void before_draw_world() override
    {
        tick_frame();
        ghost::hand_over();
    }
    // (any viewport: the editor takes the first camera it is given while it runs)
    void place_camera(gfx::ViewCam* camera, int /*viewport*/) override { level_editor::place_camera(camera); }
    float near_plane(gfx::ViewCam* camera, float near_z) override { return get_near_plane(camera, near_z); }
    float view_angle(gfx::ViewCam* camera, float angle) override { return adjust_view_angle(camera, angle); }
    void view_drawn(const ext::ViewNote& view) override
    {
        note_view(view.camera, view.angle, view.aspect, std::span<const uint32_t, 4>(view.rect));
    }
    // (the split view's passes - level_editor_split.h)
    int view_count() override { return live_now() ? split_view::view_count() : 0; }
    bool begin_view(int index, ext::ViewPass* pass) override { return split_view::begin_view(index, pass); }
    void end_views() override { split_view::end_views(); }
    void draw_over_frame() override { blit(); }
    // (round EDMAKE2: the level card picture's frames - level_editor_levels.h take_card_picture)
    bool hides_overlays() override { return live_now() && levels::card_picture_frame(); }
    void device_lost() override { ui::device_lost(); }

    // (-edit: opened in the level start level loads)
    void open_editor_when_up() override { open_in_level::begin(begin_level::get_requested()); }
    void editor_opening_frame(modules::FrontEnd* front_end) override { open_in_level::tick_frame(front_end); }

    void scene_loaded(const char* name, bool is_net) override { layout::on_scene_loaded(name, is_net); }
    void level_load_asked(uint32_t load) override { layout::on_level_load_asked(load); }
    bool plays_edited_copy() override { return layout::editing_copy(); }
    // (round EDMAKE3: a LAN session's edited level - level_editor_layout.h)
    bool session_copy(uint32_t load, ext::SessionCopy* out) override { return layout::session_copy(load, out); }
    bool copy_offered(uint32_t load, const ext::SessionCopy* copy, std::string* why) override
    {
        return layout::copy_offered(load, copy, why);
    }
    bool added_gaps(const goals::GapTally* checklist, std::vector<std::string>* names,
                    std::vector<std::string>* level_names) override
    {
        return triggers::get_editor_gaps(checklist, names, level_names);
    }

    bool describe(ext::Description* out) override
    {
        if (!live_now()) {
            return false;
        }
        out->title = "level editor";
        for (auto& [key, value] : describe_for_screenshot()) {
            out->fields.emplace_back(key, value);
        }
        return true;
    }
    bool show_message(const std::string& text, double seconds) override
    {
        if (!live_now()) {
            return false;
        }
        hud::get_message(text, seconds);
        return true;
    }
};

} // namespace

ext::Extension& extension()
{
    static LevelEditorExtension editor;
    return editor;
}

} // namespace frontend::level_editor
