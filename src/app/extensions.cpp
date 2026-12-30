// NOT ORIGINAL - the game exe's extensions (extensions.h): thug2-decomp.exe.

#include "app/extensions.h"

#include <string>

#include <SDL3/SDL.h>

#include "app/look_compare.h"
#include "app/no_editor.h"
#include "app/settings_appliers.h"
#include "app/settings_report.h"
#include "engine/sys/editor_mode.h"
#include "platform/app_window.h"
#include "platform/crt.h"
#include "platform/test_workspace.h"
#include "platform/run_log.h"
#include "devtools/automation.h"
#include "devtools/compare_split.h"
#include "devtools/console.h"
#include "devtools/fps_counter.h"
#include "devtools/demo.h"
#include "devtools/physrec.h"
#include "devtools/twin.h"
#include "devtools/menu_camera_flight.h"
#include "devtools/photo_mode.h"
#include "devtools/extensions.h"
#include "devtools/rt_check.h"
#include "engine/ext/extension.h"
#include "engine/ext/plugin.h"
#include "engine/pad_input/input_source.h"
#include "engine/objects/model_component.h"
#include "engine/objects/object_exceptions.h"
#include "engine/objects/object_vars.h"
#include "engine/objects/motion.h"
#include "game/world/bouncy_object.h"
#include "game/world/ped_avoid.h"
#include "engine/sys/debug_mode.h"
#include "engine/sys/tool_gate.h"
#include "frontend/mouse_menus.h"
#include "frontend/new_frontend_extension.h"
#include "game/commands/career_complete.h"
#include "game/goals/goal_manager_cfuncs.h"
#include "game/online/lan_test.h"
#include "game/rider/skater_camera_component.h"
#include "game/online/level_gate.h"
#include "engine/objects/shadow_component.h"
#include "game/skate/front_end_models.h"
#include "game/skate/front_end_rotation.h"
#include "game/skate/ported_career.h"
#include "game/skate/ported_career_cash_key.h"
#include "game/front_end/level_reload.h"
#include "game/front_end/start_level.h"
#include "game/rider/paint_brushes.h"
#include "game/rider/thaw_bmx.h"
#include "render_pc/draft/lamp_inventory.h"
#include "render_pc/lights_mode.h"
#include "render_pc/look_panel.h"

namespace app {

namespace {

// The editor's slot: the level editor plugin's extension (plugins\thug2-level-editor.dll - engine/ext/plugin.h), or,
// without it, the editor's script commands answered "no editor" (no_editor.h).
ext::Extension& editor()
{
    ext::Extension* plugin = ext::plugin_at("editor");
    return plugin != nullptr ? *plugin : no_editor_extension();
}

// The editor mode (engine/sys/editor_mode.h: -editor, [features] editor_mode=1), once the plugins are loaded: on with
// the level editor's plugin - the window then an application's, "THUG2 Editor" (platform/app_window.h); without it,
// (EDSAFE) its reason shown and the game ended: the editor was asked for (THUG2 Editor's launcher, -editor), and the
// game starting in its place would only hide why.
void choose_editor_mode()
{
    if (!sys::editor_mode::requested()) {
        return;
    }
    if (ext::plugin_at("editor") == nullptr) {
        static constexpr const char* kPluginFile = "thug2-level-editor.dll";
        const std::string refused = ext::refusal(kPluginFile);
        const std::string why = refused.empty() ? "The level editor isn't installed (plugins\\thug2-level-editor.dll)."
                                                : "The level editor couldn't start: " + refused +
                                                      ". Install the editor that came with this game.";
        get_log("ERROR - editor mode: %s", why.c_str());
        // (a test workspace's game never leaves a dialog - platform/test_workspace.h; the log says it)
        if (!platform::test_workspace() && !platform::batch_run()) {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "THUG2 Editor", why.c_str(), nullptr);
        }
        log_flush();
        crt::exit_fatal(1);
    }
    sys::editor_mode::set_on(true);
    sys::app_window::request({.title = "THUG2 Editor",
                              .placement_file = game_folder_path("thug2-decomp-editor-window.ini"),
                              .app_id = L"THUG2.Editor",
                              .display_name = L"THUG2 Editor",
                              .launcher = L"thug2-editor.exe"});
    get_log("editor mode: on - the level editor's window, no front end");
}

} // namespace

const char* exe_name() { return "thug2-decomp"; }

// The order is the call order at every extension point (engine/ext/extension.h). It is the one order that keeps every
// point's calls as they were made before the extension points: the front end's frame (the mouse menus' stand-aside
// first; the restart tester, THAW's BMX, the editor, debug mode, the start level, automation, the new front end; the
// mouse's menu events after them all), the input handlers (mouse menus, editor, new front end, screenshot key), the
// camera (editor, then the automation's camera lock), the view noted (editor, screenshot), the draw over the frame
// and the device reset (editor, new front end). The editor is a plugin, loaded first (engine/ext/plugin.h): its
// extension goes in at the editor's slot.
void register_extensions()
{
    ext::load_plugins();
    choose_editor_mode();
    ext::add(mouse_menus::extension());
    ext::add(frontend::restart_tester::extension());
    ext::add(skater::thaw_bmx::extension());
    ext::add(app::look_compare::extension()); // (round LIVELOOK: the look-compare key, off unless [debug] look_compare=1)
    ext::add(ported_career::cash_key::extension()); // (round C4CASHLVL: the debug cash hotkey, off unless [debug] cash_hotkey=1)
    // (round LD3: the Lights mode - its photo-mode frame drawn before the editor's; in the editor the editor draws it)
    ext::add(render::lights_mode::extension());
    ext::add(render::look_panel::extension()); // (round LOOK: the visuals edited while the game runs - over the game and photo mode)
    ext::add(editor());
    ext::add(sys::debug_mode::extension());
    ext::add(frontend::begin_level::extension());
    ext::add(online::lan_test::extension()); // (-host-lan / -join-lan, once the main menu is up)
    ext::add(frontend::level_reload::extension()); // (round CS: a setting read as a level loads, changed while it runs)
    // (the split comparison before the demos: its views after the editor's, its divider and labels drawn before a demo's
    // video takes its picture - devtools/compare_split.h)
    ext::add(devtools::compare_split::extension());
    ext::add(devtools::demo::extension()); // (right after the start level: a demo starts its level at the same point of
                                           // the frame as -level does)
    ext::add(devtools::physrec::extension()); // (round PHYSREC: a recorded THPS3 / THPS4 run replayed - devtools/physrec.h)
    ext::add(devtools::twin::extension()); // (round T1TWIN: the twin session's host - devtools/twin.h)
    ext::add(frontend::automation::extension());
    ext::add(frontend::test_view::extension());
    // (photo mode after the test views: its camera the one drawn - devtools/photo_mode.h)
    ext::add(devtools::photo_mode::extension());
    // (round MENUCAM: the main menu's camera flown and saved - its camera the one drawn, as photo mode's)
    ext::add(devtools::menu_camera_flight::extension());
    ext::add(frontend::new_frontend::extension());
    // (the lamp inventory's view over the frame and photo mode's picture, before the screenshot: in its pictures -
    // render_pc/draft/lamp_inventory.h)
    ext::add(render::lamp_inventory::extension());
    // (the demos' badge and tags after the new front end - a replay's REPLAY badge over its menus - and before the
    // screenshot - in its pictures and its sidecar: devtools/demo.h)
    ext::add(devtools::demo::badge_extension());
    ext::add(sys::screenshot::extension());
    ext::add(settings_report_extension());
    ext::add(devtools::rt_check::extension());
    ext::add(devtools::fps_counter::extension()); // (over the frame; the console still over it)
    ext::add(devtools::console::extension()); // (last: drawn over everything, the others' frames)
    install_setting_appliers(); // (round CS: who puts each setting changed while the game runs to use)
}

// The order the start-up has always registered them in (each makes its symbols in the script's tables in turn).
void register_added_script_commands()
{
    editor().register_script_commands();                            // (LevelEditor_Start...)
    frontend::career_complete::register_script_functions();          // (CREATE 100% CAS: Career100_Apply...)
    frontend::test_view::extension().register_script_commands();    // (TeleportSkaterStanding)
    skater::thaw_bmx::register_script_functions();                   // (ThawBmx_Available, the bike's members)
    frontend::new_frontend::extension().register_script_commands(); // (the overlay's pause items: NewFrontend_...)
    devtools::demo::extension().register_script_commands();          // (the overlay's DEMOS menu: Demo_...)
    skater::paint_brushes::register_script_functions();              // (PaintTrailsClear)
    devtools::photo_mode::extension().register_script_commands();    // (the overlay's PHOTO MODE: PhotoMode_...)
    online::level_gate::register_script_functions();                 // (the overlay's level select: NetLevelGate)
    ported_career::register_script_functions();                      // (the ported careers: PortedCareer_...)
    ported_career::front_end_rotation::register_script_functions(); // (THPS3's EnableSkaterRotation... - round COMBINEDFE)
    ported_career::front_end_models::register_script_functions(); // (THPS3's cassette level select - round CASSETTE)
    sys::tool_gate::register_script_functions();                     // (the tools' career gate: Tools_Allowed)
    objects::object_vars::register_script_functions();               // (THPS3's / THPS4's Obj_VarSet... - round NODROP)
    objects::object_exceptions::register_script_functions(); // (THPS4's exceptions on the object - round T4GOALS3)
    objects::register_added_model_members();                         // (THPS3's Obj_SetGroundOffset - round BATCH12)
    objects::register_added_shadow_members(); // (THPS3's SwitchOffShadow / SwitchOnShadow - round COMBINEDFE)
    goals::register_run_clock_functions(); // (THPS3's / THPS4's PauseClock / UnPauseClock - round LEFTOUT34B)
    objects::register_added_camera_commands(); // (THPS3's / THPS4's SetSkaterCamLerpReductionTimer - round PHYS23)
    objects::register_added_motion_members();  // (THPS3's / THPS4's Obj_StopMovingAndRotating - round TWINTH26)
    objects::PedAvoidModule::register_script_functions(); // (THPS3's Ped_AvoidSkater - round TWINTH26)
    objects::BouncyObjectModule::register_script_functions(); // (THPS3's BouncyObj_Go... - round TWINTH27)
}

// (the demos last: a recording takes port 0 as every other source left it; a playback replaces it)
void add_input_sources()
{
    input::add_source(frontend::automation::input_source());
    input::add_source(devtools::demo::input_source());
    input::add_source(devtools::physrec::input_source()); // (a physrec replay's pad replaces port 0's)
    input::add_source(devtools::twin::input_source()); // (last: the twin session's pad, as the others left it)
}

} // namespace app
