#pragma once

#include <cstdint>
#include <string>

namespace gfx {
class ViewCam;
}
namespace script {
class Struct;
}

// NOT ORIGINAL (round MENUCAM) - the main menu's camera, the user's own: where the home front end's main menu is seen
// from (the user, 2026-12-17: "press a key to fly around the mainmenu map, and find a position I like, then press again
// to save it there" - the flight is devtools/menu_camera_flight.h).
//
// The main menu's camera is its front-end level's first-view clip (the level structure's first_view="<a camera clip>":
// the home front end's level_Mainmenu, THPS4's SS_MenuCam - tools/pipeline/menu_level/home_front_end.ts). The scripts
// play that clip under several names (LoadAsset ... desc=: SS_MenuCam itself and THUG2's mainmenu_camera,
// mainmenu_camera02 / 03 and test_cam, loaded from its file), as the main menu's, the career list's, the options' and
// the screens back from a submenu's camera. With a camera saved, that clip - whatever it is called, by its file
// (assets::asset_file) - is this camera wherever it plays while that level is loaded (objects::set_camera_clip_stand_in:
// a camera animation playing it puts this camera instead of the clip's frames; a target still aims it), and the
// start-up's first view is drawn from it (resident_front_end.h show_first_view). The screens with their own cameras
// (Create-a-Skater, the skater select, the level select: other clips) and every other level - the careers' front ends,
// the levels themselves - are untouched.
//
// Kept in thug2-decomp.ini: [frontend] menu_camera=<x> <y> <z> <yaw> <pitch> <fov> - the position (game units), the
// angles in degrees (yaw 0 looks along +z, 90 along +x; pitch up positive, within +-89) and the field of view (degrees at
// 4:3, as the game's cameras take it). Empty or absent: the clip's own camera (THPS4's SS_MenuCam).
namespace frontend::menu_camera {

struct Camera {
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
    float yaw = 0.0F;
    float pitch = 0.0F;
    float fov = 0.0F;
};

// The ini's text and back (false: not a camera - six numbers, finite, a field of view between 1 and 179).
std::string to_text(const Camera& camera);
bool from_text(const std::string& text, Camera* out);

// The saved camera (false: none - the clip's own).
bool saved(Camera* out);
// The camera saved to the ini (null: cleared - the clip's own again), put to use at once. False when the ini couldn't be
// written.
bool save(const Camera* camera);

// Skate::enter_stage, as the level of structure `level` (null: none) launches: the main-menu clip is its first_view's
// (none without one), and the ini read again.
void level_launching(script::Struct* level);
// Whether the level loaded is the one the main-menu camera is for (its structure names a first view).
bool level_here();
// The start-up's first view (`clip`: its first_view text): with a camera saved, `camera` put there - its position, its
// rows and its field of view - and true; false: none saved (the clip's first frame is the view).
bool place_first_view(const char* clip, gfx::ViewCam* camera);

} // namespace frontend::menu_camera
