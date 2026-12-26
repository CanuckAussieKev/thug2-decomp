#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "base/core/api.h"

namespace gfx {
class ViewCam;
}

// NOT ORIGINAL - test views (ours, added at the user's request: "add an engine function that lets you teleport to a
// given position, while standing (not skating) so you don't move, then you can screenshot every frame from that
// position"; not the game's and not PartyMod's). Used by the test-automation channel's `teleport` and `camera`
// commands (devtools/automation.h) and the script command below; the frame series that goes with them is the
// screenshot code's (devtools/screenshot.h, start_series).
//
// - Teleport: the local skater put at a point STANDING (walking, no momentum), on the ground below it (the game's
//   collision ray from 12 units above the point to 4000 below; the point as given if nothing is hit), facing a
//   heading (degrees, 0 = +z, 90 = +x - as the screenshot sidecar gives it) or the way it faced. The game's own way:
//   the skater's custom restart (SetCustomRestart / SkipToCustomRestart walking: Rider::SkipToCustomRestart -
//   jump_to_spawn walking puts it in the walk state, momentum gone, the camera reset behind it), with the skater's own
//   custom restart put back afterwards. Nobody presses anything in a test, so it stands still.
// - Camera lock: viewport 0's camera drawn at an exact pose (a position and a view direction, level horizon) every
//   frame until unlocked - the game's camera keeps running underneath. Frames from the same pose are comparable
//   pixel for pixel. Wins over the level editor's camera while set. With a drift, the position moves by it every game
//   frame (from the frame it was locked): a slow, exact camera move - surfaces barely change from frame to frame,
//   z-fighting ones flip (thug2-level-converter-core/lib/frame_diff.ts).
// - Script command (for level scripts and the console): TeleportSkaterStanding pos=(x, y, z) [heading=<degrees>] -
//   false when there's no local skater.
// A game feature the dev tools drive (their extension: devtools/extensions.h - the camera lock, the script command) and
// start level's -at uses (game/front_end/start_level.h); the namespace is the dev tools', kept when it moved here.
namespace frontend::test_view {

// --- the pieces (pure) ------------------------------------------------------------------------------------------

struct Vec3 {
    float x, y, z;
};
// A camera's rows: right, up, back.
struct CameraRows {
    Vec3 right;
    Vec3 up;
    Vec3 back;
};
// A camera's rows for a view direction (game convention: forward is -back; right = up(0,1,0) x back, up = back x
// right). None for a zero direction or one straight up / down (no horizon).
std::optional<CameraRows> camera_rows(Vec3 direction);
// A standing skater's rows for a heading in degrees (0 = +z, 90 = +x): right, up (0, 1, 0), at.
void standing_rows(float heading_degrees, Vec3* right, Vec3* up, Vec3* at);
// Viewport 0's camera held at `position` looking along `direction`, moved by `drift` a game frame (lock_camera: false
// for a direction camera_rows refuses). (Round MV - a repeatable camera move, to measure the picture in motion)
// `turn_degrees`: the direction also turned about the world's up by that much a frame (positive: from +z toward +x, as a
// heading grows); `move_frames`: the move lasts that many frames, then the camera holds its last pose (0: it moves for
// ever). The pose is a function of the frames since the lock (the main loop's passes - frame_loop::frames_run), never
// of the clock: the same poses frame for frame on every run, the game paused or not.
// Where a hold puts the camera on a frame: the position and the view direction (its length kept).
struct CameraPose {
    Vec3 position;
    Vec3 direction;
};
// `path`: (round STORE) a recorded way instead (a screenshot's [camera path] - read_camera_path): a pose a frame since the
// lock, the last one held; the numbers above are then its first pose's.
struct CameraHold {
    Vec3 position{};
    Vec3 direction{};
    Vec3 drift = {.x = 0.0F, .y = 0.0F, .z = 0.0F};
    float turn_degrees = 0.0F;
    uint32_t move_frames = 0;
    std::vector<CameraPose> path{};
    // (round TWINSPOT - another game's camera matched: tools/game/twin_spots.ts) the horizontal field of view drawn, in
    // degrees, at the view's own aspect (0: the game's), and the camera's up (zero: the level horizon) - an original
    // game's camera with a roll is drawn with it
    float fov = 0.0F;
    Vec3 up = {.x = 0.0F, .y = 0.0F, .z = 0.0F};
};
// (round TWINSPOT) A camera's rows for a view direction and an up (the up made square to it); none for a zero
// direction or an up along it.
std::optional<CameraRows> camera_rows_up(Vec3 direction, Vec3 up);
// A sidecar's text's [camera path] section, a line a view - "<game frame>:  <position>  <direction>": a pose a game frame
// from the first line's to the last's (a frame without a line: the pose before it). Empty: no such section, or no
// pose in it.
[[nodiscard]] std::vector<CameraPose> read_camera_path(const std::string& sidecar);
// Where `hold` puts the camera `frames` frames after its lock.
[[nodiscard]] CameraPose camera_pose_at(const CameraHold& hold, uint32_t frames);

// --- the game ---------------------------------------------------------------------------------------------------

// The local skater to `position` standing; `out_position` where it ended (after the ground snap). "" or why not.
// `on_board`: on its board instead (the custom restart's skating form - still, no momentum; a test that skates on from
// there: automation's `teleport ... board`).
// (the level editor's Play from Here puts the skater down with it - level_editor.cpp)
THUG2_API std::string jump_to(Vec3 position, bool has_heading, float heading_degrees, Vec3* out_position,
                                  bool on_board = false);
// (round EDSCRIPT2) The local skater on its board exactly at `position` - no ground snap: in the air, falling from
// there - facing `heading_degrees` and moving along it at `speed` (inches a second). The game's own physics take it
// from there (with the grind button held, its rail snap takes a rail below - a deterministic way onto a rail for a
// gap's test: automation's `teleport ... board air <speed>`). "" or why not.
std::string drop_to(Vec3 position, float heading_degrees, float speed, Vec3* out_position);
bool lock_camera(const CameraHold& hold);
void unlock_camera();
bool camera_locked();
// (round MV) A measurement under way (the console's `measure on`): the world frozen by the caller, and every logic frame
// drawn exactly once - no late frame skipped, no max_fps frames between (devtools' keeps_every_frame) - so a camera move
// is the same frames on every run.
void set_measuring(bool on);
[[nodiscard]] bool measuring();
// The renderer, a viewport's camera before it's drawn (render_pc/draw_frame.cpp): placed while locked.
void place_camera(gfx::ViewCam* camera, int viewport);
// (round TWINSPOT) The renderer's field of view for a camera being drawn: the lock's (CameraHold::fov) for the camera
// place_camera last held, else `angle` as it is.
float view_angle(gfx::ViewCam* camera, float angle);
// (round TWINSPOT) A clean picture: the 2D pass and everything drawn over the frame left out (the HUD, the panels,
// the counters - the extension's hides_overlays) while the skater and the world are drawn as they are (photo mode
// veils the skater too). The console's `hud off | on`.
void set_clean_picture(bool on);
[[nodiscard]] bool clean_picture();
// (round TWINSPOT) Where things are now, one line: the local skater's position, heading (degrees, 0 = +z, 90 = +x),
// its at row and physics state, and viewport 0's camera as last drawn - its position, view direction, up and the
// field of view drawn (the lock's, else the camera's). The automation channel's `where`.
std::string where_text();
// (round TWINSPOT) The local skater held where it is now for `frames` game frames: its position, last position and
// safe position put back and its velocity zeroed every frame (hold_frame), as the spot pictures hold an original game's
// skater (tools/physrec/recorder/twin_spots.cpp) - its own update runs, so it settles into its idle as standing still
// does. 0: let go. False when there is no skater.
bool hold_skater(int frames);
// ... and an object (its id - its node's checksum) held at `position` while the hold lasts (put back every frame - its
// own motion runs): another game's moving objects matched (tools/game/twin_spots.ts). False when there's no such
// object. hold_skater(0) lets them go too.
bool hold_object(uint32_t id, Vec3 position);
// The moving objects (those with a motion or rigid body component - the twin's O lines' set) now: `<id> <x> <y> <z>`
// separated by `;`.
std::string objects_text();
void hold_frame();
// TeleportSkaterStanding (sys/main.cpp, after the game's own commands).
void register_script_functions();

} // namespace frontend::test_view
