#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "base/core/api.h"

namespace gfx {
class ViewCam;
}
namespace modules {
struct FrontEnd;
}
namespace goals {
class GapTally;
}

// NOT ORIGINAL - the extension points: where the engine and the game call what we added on top of the original (the
// level editor, the new front end and the mouse menus, the dev tools, our NOT ORIGINAL game features that run at the
// same places). The original code calls ext:: at a fixed place in its frame or at an event; ext:: calls the
// extensions that app/ registered at start-up, in their order (the registration order is the call order at every
// point - app/extensions.cpp). Nothing here knows which extensions there are: the exe registers the new front end,
// the dev tools and our game features, and the level editor's from its plugin (plugin.h).
//
// The grain is coarse: a few calls per frame, per viewport or per event, never per object. Every method has a default
// that does nothing (or passes its value through), so an extension overrides only the points it uses.
namespace ext {

// What the 3D frame noted of a viewport's camera once the world's projection was chosen (render::draw_viewport).
struct ViewNote {
    gfx::ViewCam* camera = nullptr;
    int viewport = 0;
    float angle = 0.0F;  // the field of view used for the world, degrees
    float aspect = 0.0F; // width over height
    std::array<uint32_t, 4> rect = {{0U, 0U, 0U, 0U}};      // the device viewport: x, y, width, height
    std::array<float, 3> position = {{0.0F, 0.0F, 0.0F}};    // the camera's
    std::array<float, 3> forward = {{0.0F, 0.0F, 0.0F}};     // where it looks (its matrix's -z row)
};

// One of the views a frame's 3D is drawn in when an extension splits it (the level editor's split view): where in the
// frame (parts of its 3D area: x, y, width, height - 0..1), how it is drawn (render::view_mode::Mode as a number) and
// whether the level's fog applies (an orthographic view's eye is far back: fogged, it would show only the fog).
struct ViewPass {
    std::array<float, 4> rect = {{0.0F, 0.0F, 1.0F, 1.0F}};
    int mode = 0;
    bool fog = true;
    // (added by the split comparison) The view is a part of the whole viewport's picture: the camera's projection is the
    // whole viewport's (its aspect too), cropped to `rect` - each pixel where it would be without the split. False (the
    // level editor's views): the view is a camera of its own, its aspect the part's.
    bool crop = false;
};

// (added by the demo viewer) How the main loop runs this loop - asked once a loop, at its start (frame_loop's
// get_main_loop; the first extension that answers decides):
//   hold       the simulation held: no clock counted, no input read for the game, no task run - the frame drawn again
//              as the last logic frame left it (the viewer paused, or between a slow motion's logic frames);
//   flat_out   no wait for the frame's time: logic frames as fast as they run (the viewer seeking);
//   skip_draw  the frame isn't drawn (begun, rendered and presented as a late frame isn't).
struct LoopPace {
    bool hold = false;
    bool flat_out = false;
    bool skip_draw = false;
    // (added by photo mode) with `hold`: the held loop's frame a render-only frame (engine/sys/mlp.cpp - as a level's
    // first frames under its loading screen are drawn): none of the renderer's own steps run either (the particles, the
    // weather, the sun's scripts, the time of day's clock) and the game's random sequences are left as they were - the
    // simulation's state untouched while the frames are drawn.
    bool render_only = false;
    // (added by round TWIN8 - an input, set by the main loop before it asks) this loop's simulation is held whatever
    // the extensions answer: the level's first frames under the loading screen (engine/gfx/level_cover.h
    // holds_simulation). An extension that counts the simulation's steps (the twin session's passes) counts no step
    // here - the same steps run after the cover, in the same order.
    bool covered = false;
};

// A section of the screenshot key's sidecar that an extension adds (title, then key / value lines).
struct Description {
    std::string title;
    std::vector<std::pair<std::string, std::string>> fields;
};

// (round EDMAKE3) An edited copy of a level as a LAN session names it (wire/gamenet_messages.h online::edited): its key
// on the host, its play hash (the same copy on every machine), its name.
struct SessionCopy {
    uint32_t key = 0;
    uint32_t hash = 0;
    std::string name;
};

class Extension {
public:
    Extension() = default;
    Extension(const Extension&) = delete;
    Extension& operator=(const Extension&) = delete;
    Extension(Extension&&) = delete;
    Extension& operator=(Extension&&) = delete;

    // --- start-up ---
    // Its script commands (app's start-up calls each extension's at its own place in the order of the added commands).
    virtual void register_script_commands() {}
    // os_layer::init_input, after the input sources started (SDL's own event handler first): its event handlers
    // registered, its keys read.
    virtual void prepare_input() {}

    // --- the front end's input logic (modules::FrontEnd::input_logic, once a frame with the first controller) ---
    // `game_owned`: an extension owns the game this frame (owns_game, asked once before the first call).
    virtual void menu_frame(modules::FrontEnd* /*front_end*/, bool /*game_owned*/) {}
    // After every extension's menu_frame (what must see what the others did this frame: who has the mouse).
    virtual void after_menu_frame(modules::FrontEnd* /*front_end*/, bool /*game_owned*/) {}
    // (round PROPROMPT) A menu event the pad or keyboard made (pad_up, pad_down, pad_left, pad_right, pad_choose...)
    // just before it goes to the menus: the event to send instead (the same: as it was). The new front end draws a
    // horizontal menu as a vertical list and turns Up / Down into Left / Right for it.
    virtual uint32_t menu_event(uint32_t event) { return event; }

    // --- input ---
    // While true the extension owns the game: the game is paused under it, its tools that read keys stand aside, and
    // the keyboard gives the game only the Pause key - as pass_pause_key says (asked only of the owner).
    virtual bool owns_game() { return false; }
    virtual bool pass_pause_key(bool down) { return down; }
    // While true the game reads no key or controller (the extension has them all).
    virtual bool blocks_game_input() { return false; }

    // --- the frame ---
    // render::draw_world, first: its own frame (it may run while the game is paused).
    virtual void before_draw_world() {}
    // render::draw_viewport, before the viewport is set up: the camera may be put elsewhere.
    virtual void place_camera(gfx::ViewCam* /*camera*/, int /*viewport*/) {}
    // The near plane for the world's passes (the sky's keeps the original's) and the field of view of every pass.
    virtual float near_plane(gfx::ViewCam* /*camera*/, float near_z) { return near_z; }
    virtual float view_angle(gfx::ViewCam* /*camera*/, float angle) { return angle; }
    // The world's projection chosen for a viewport.
    virtual void view_drawn(const ViewNote& /*view*/) {}
    // Split views: how many times render::draw_world draws the first viewport this frame (0: once, as the game - the
    // other calls aren't made), each pass's place and mode (begin_view, before it is drawn: false skips it; the camera
    // hooks above then answer for that pass), and the passes done.
    virtual int view_count() { return 0; }
    virtual bool begin_view(int /*index*/, ViewPass* /*pass*/) { return false; }
    virtual void end_views() {}
    // render::draw_world, after the 2D pass and its black bars: drawn over everything.
    virtual void draw_over_frame() {}
    // The main loop, just before the scene is ended and presented (`rendering`: this frame was drawn).
    virtual void before_present(bool /*rendering*/) {}
    // While true the main loop doesn't skip frames to catch up (every logic frame is drawn).
    virtual bool keeps_every_frame() { return false; }
    // (added by the demo viewer) This loop's pace (above): true when the extension decides it.
    virtual bool loop_pace(LoopPace* /*pace*/) { return false; }
    // A loop whose simulation is held (LoopPace::hold), after the window's events: what must go on while the game's
    // tasks don't run (the automation channel's file read, for its console commands).
    virtual void held_frame() {}
    // render::draw_world: whether the 2D pass (the HUD, the game's menus, text) is drawn this frame (false: the 3D only -
    // the demo viewer's HUD switch).
    virtual bool draws_2d() { return true; }
    // (added by photo mode) While true the frame is a clean picture: no 2D pass (as draws_2d false) and no extension's
    // draw_over_frame - the HUD, the menus, the panels, the counters and the console all left out.
    virtual bool hides_overlays() { return false; }
    // (added by the lamp inventory's view - render_pc/draft/lamp_inventory.h) While true its draw_over_frame is called over a
    // clean picture too: a debug view of the picture itself, asked for by its setting, is what the clean picture is for.
    virtual bool draws_over_clean_picture() { return false; }
    // The device is about to be reset: its default-pool objects dropped (made again on its next frame).
    virtual void device_lost() {}
    // The screen elements' layout pass is about to run (the original's elements may be hidden or shown).
    virtual void before_screen_layout() {}

    // --- data and levels ---
    // The data overlay's front_end folder (the new front end's scripts) searched first.
    virtual bool uses_front_end_overlay() { return false; }
    // The start-up's logo and intro movies skipped (read once, at the first movie).
    virtual bool skips_intro_movies() { return false; }
    // A level's scene file loaded (render::load_scene, once the scene is up).
    virtual void scene_loaded(const char* /*name*/, bool /*is_net*/) {}
    // A level's load asked for (Skate::change_level - every change of level, the same level loaded again too), before
    // its load script runs: `load` is that script's checksum. What the level's structure is to hold for this load goes
    // in now (load_level reads it).
    virtual void level_load_asked(uint32_t /*load*/) {}
    // The level played is an edited copy: its records and high scores are kept apart from the level's.
    virtual bool plays_edited_copy() { return false; }
    // (round EDMAKE3) As a LAN host: the edited copy this session loads for the level `load` (false: the level as
    // shipped) - our own clients are told (game/online/net_outbound.cpp).
    virtual bool session_copy(uint32_t /*load*/, SessionCopy* /*out*/) { return false; }
    // (round EDMAKE3) As our host's client: its level switch to `load` names `copy` (null: the level as shipped). True:
    // played - put in place when the level loads; false: refused (why in `why`) - the session is left before the load.
    virtual bool copy_offered(uint32_t /*load*/, const SessionCopy* /*copy*/, std::string* /*why*/) { return true; }
    // The career save: the names of the gaps the extension put in `checklist` and the level's own gap names (false,
    // nothing: none of its gaps are in that checklist).
    virtual bool added_gaps(const goals::GapTally* /*checklist*/, std::vector<std::string>* /*names*/,
                            std::vector<std::string>* /*level_names*/)
    {
        return false;
    }

    // --- settings ---
    // Its feature switch `key` (thug2-decomp.ini [features] <key>, read once; the options screen sets it live), or none
    // (not its).
    virtual bool* feature_switch(const char* /*key*/) { return nullptr; }
    // While true the game keeps drawing while its window is in the background (a test's picture of the window shows the
    // frame now).
    virtual bool draws_unfocused() { return false; }
    // The window's close (or a quit the platform asked for): true when the extension takes it - it asks its own
    // question first (unsaved changes) and ends the game itself (engine_parts' quit request); false: the game quits.
    virtual bool holds_quit() { return false; }
    // The game is quitting (the main loop has ended, the process ends next - ExitProcess runs no atexit functions):
    // what the extension still has to write (round T1TWIN2: the twin session's trace, its "ended" mark).
    virtual void game_quitting() {}
    // Whether the keyboard's Pause key (its SDL scan code, as bound) is kept from the game this frame - the extension
    // reads the key itself (the level editor: Esc while playing from here goes back to the editor, without the pause
    // menu). A pad's Start still reaches the game.
    virtual bool takes_pause_key(int /*scancode*/) { return false; }

    // --- the editor opened in a level (-edit / edit_level: game/front_end/start_level.h) ---
    // The level's load began, and the editor is to open there once it is up.
    virtual void open_editor_when_up() {}
    // Once a frame after that, from start level's frame (the level loading, then up): the editor's own steps to open.
    virtual void editor_opening_frame(modules::FrontEnd* /*front_end*/) {}

    // --- the screens a test drives (the test-automation channel's `fe` commands) ---
    // A command for the screens: false when not its; `result` and `done` as the automation channel reads them.
    virtual bool screen_command(const std::string& /*line*/, bool* /*done*/, std::string* /*result*/) { return false; }
    // The result of a command still waiting ("" while it waits).
    virtual bool screen_result(std::string* /*result*/) { return false; }
    // The command waiting given up.
    virtual void screen_cancel() {}
    // Whether the screen `name` is shown and not moving.
    virtual bool screen_up(const std::string& /*name*/) { return false; }
    // Its line of the automation channel's status file ("" when off).
    virtual bool screen_status(std::string* /*status*/) { return false; }

    // --- what a dev tool offers the game's own debugging aids, and what it asks of the others ---
    // A picture of the frame being drawn, `note` in its sidecar (false: dropped - none taken).
    // `path` (round EDMAKE2 - the level editor's level card): the PNG written there, without a sidecar ("": the screenshot
    // folder's next name, with one).
    virtual bool request_event_shot(const std::string& /*note*/, const std::string& /*path*/) { return false; }
    // A notice on screen for a moment.
    virtual void show_notice(const std::string& /*text*/) {}
    // The last camera noted (false: none lately).
    virtual bool last_view(std::span<float, 3> /*position*/, std::span<float, 3> /*forward*/) { return false; }
    // Its section of the screenshot's sidecar (false: none now).
    virtual bool describe(Description* /*out*/) { return false; }
    // A message shown by the extension that has the screen (false: none has - the caller shows it).
    virtual bool show_message(const std::string& /*text*/, double /*seconds*/) { return false; }

protected:
    ~Extension() = default;
};

// app/'s start-up: an extension added after the others (before anything below is called).
void add(Extension& extension);

// The dispatch: each calls the registered extensions in their order.
void prepare_input();
// The front end's input logic, once a frame: owns_game asked once, then every menu_frame, then every
// after_menu_frame.
void menu_frame(modules::FrontEnd* front_end);
// A menu event on its way to the menus, passed through every extension's menu_event in turn.
uint32_t menu_event(uint32_t event);
// The extension that owns the game (the first whose owns_game is true), or none.
Extension* game_owner();
// The game reads no key or controller: an extension has them all (blocks_game_input), or a level's first frames are
// under the loading screen (engine/gfx/level_cover.h covered - no control until the level is shown).
bool game_input_blocked();
void before_draw_world();
void place_camera(gfx::ViewCam* camera, int viewport);
// Each extension's near_plane / view_angle in turn, starting from the original's value.
float near_plane(gfx::ViewCam* camera, float near_z);
float view_angle(gfx::ViewCam* camera, float angle);
void view_drawn(const ViewNote& view);
// The most views a frame splits into (a quad layout's four). Each view draws the world again into the same frame, and
// what a frame records is recycled only when it ends: a count over this is an extension's error - logged, and the
// frame drawn once, as the game (round STUCKLEAK: a stale plugin's count, millions of views in one frame that never
// ended, its recording growing to 35 GB).
inline constexpr int kMostViews = 4;
// The first extension that splits the view: its count (0: none does; over kMostViews: none, logged), then its passes.
int view_count();
bool begin_view(int index, ViewPass* pass);
void end_views();
void draw_over_frame();
void before_present(bool rendering);
bool keeps_every_frame();
// The first extension's pace for this loop (none: the game's own - every field false but `covered`, the loop's own
// input: whether the level cover holds its simulation).
LoopPace loop_pace(bool covered);
void held_frame();
// False when any extension leaves the 2D out (or hides the overlays).
bool draws_2d();
// True when any extension hides everything over the frame (hides_overlays).
bool overlays_hidden();
// (added by the Lights mode - render_pc/lights_mode.h) A picture is wanted (the screenshot key's): what pictures leave
// out - the Lights mode's panel and marks over photo mode's picture - isn't drawn until it is taken. An overlay that was
// drawn says so each frame (note_drawn_over_picture); the picture waits for a frame without one (take_drawn_over_picture:
// whether one was drawn since the last ask).
void want_picture(bool wanted);
bool picture_wanted();
void note_drawn_over_picture();
bool take_drawn_over_picture();
void device_lost();
void before_screen_layout();
bool uses_front_end_overlay();
bool skips_intro_movies();
void scene_loaded(const char* name, bool is_net);
void level_load_asked(uint32_t load);
bool plays_edited_copy();
bool session_copy(uint32_t load, SessionCopy* out);
bool copy_offered(uint32_t load, const SessionCopy* copy, std::string* why);
bool added_gaps(const goals::GapTally* checklist, std::vector<std::string>* names,
                std::vector<std::string>* level_names);
// The first extension's switch `key` (null: none has it).
bool* feature_switch(const char* key);
bool draws_unfocused();
// The first extension that takes the quit (false: none - the game quits).
bool holds_quit();
void game_quitting();
bool takes_pause_key(int scancode);
void open_editor_when_up();
void editor_opening_frame(modules::FrontEnd* front_end);
// The first extension that takes it; with none: "error: no screens to drive" (done), "", nothing, false, "".
std::string screen_command(const std::string& line, bool* done);
std::string screen_result();
void screen_cancel();
bool screen_up(const std::string& name);
std::string screen_status();
// (the first extension that takes it)
THUG2_API bool request_event_shot(const std::string& note, const std::string& path = {});
void show_notice(const std::string& text);
bool last_view(std::span<float, 3> position, std::span<float, 3> forward);
// Every extension's section that has one, in order.
std::vector<Description> describe();
bool show_message(const std::string& text, double seconds);

} // namespace ext
