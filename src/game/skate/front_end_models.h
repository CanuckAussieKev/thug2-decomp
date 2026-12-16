#pragma once

#include <array>
#include <string>

#include "base/maths/vec4.h"

// NOT ORIGINAL (round CASSETTE) - a ported career's level select whose levels are 3D models in its front-end level:
// level geometry (a world sector of the level, each a model of its own) flown out of a node to slots across the screen
// and back, the selected one nearer - THPS3's cassette menu (THPS3.exe Front::CassetteMenu, events 0x00444180; each
// cassette an Obj::CCassette, 0x00485B00, moved by 0x00485D90). The rule is the data's, not a game's: a career entry's
// `level_models` (the source menu's own appearance parameters - THPS3 mainmenu.qb CassetteMenuParams, and the near plane
// its front-end level set) and each level's `model` (the sector its menu element names - THPS3's ModelName). Any career
// whose source menu flies level geometry this way gets it from its data (the pipeline's career_menu.ts
// levelSelectModels).
//
// Each model is a composite object with a LevelObject model of its sector (the engine's sector clone - as the
// front end's Element3d and a level's moving objects), drawn with its own matrix by every renderer (the scene's objects:
// the classic one and the ray tracer's instances alike). As THPS3 placed a cassette (0x004860A0): turned to face the
// camera - the model's x across the view (THPS3's camera "right", which on screen is the left), its y away from the
// camera, its z down the screen - and put at the source node (0x00486270) or at a point of the screen (0x00485910: a
// pixel of THPS3's 640 x 448 layout - scaled to the raster on both axes - at a depth along the view of the near plane
// plus the slot's Z, unprojected through the camera; here through the centred 4:3 view of the camera's horizontal angle
// at 4:3, the angle the scene is drawn with). A move is a straight line over N frames (0x00485D90, cases 1-4: a delay
// counted down first; a move to the screen re-aims at its point every frame, the camera may still move), one frame of
// the front end's input logic a step (THPS3's frame). Drawn cut at the view's centred 4:3 frame - THPS3's screen, whose
// edge cut a cassette standing across it (round CASSETTE3, engine/gfx/view_frame.h).
//
// The screen's events (0x00444180) as commands, the career's scripts saying when (ported_careers.ts):
//   FrontEndModels_Open career=<id>      - the models made (THPS3: BuildCassetteMenu's elements, 0x00445F30), at the
//                                          source node; the selection as the screen last left it
//   FrontEndModels_FanOut                - out to their slots (MAKECASSETTESFANOUT, 0x338D3C05): the selected one at
//                                          SelectedZ, the others UnselectedZ, NumFramesToFanOut frames each, FanOutPause
//                                          frames apart; the first shown such that the selected one is among NumVisible
//   FrontEndModels_Step dir=<-1|1>       - the selection moved (the press event 0x10C1C887, Left / Right): false when it
//                                          can't (an end) or the screen isn't ready; every model to its new slot over
//                                          NumFramesToMoveSideways frames (0x00445030)
//   FrontEndModels_Selected              - the selected level: level=<load script> open=<0/1> tv tv_locked index
//   FrontEndModels_FanIn                 - back to the node (Back, 0xC5F953C2 button 2): NumFramesToFanIn frames each,
//                                          FanInPause apart; the selection kept for the next time
//   FrontEndModels_Ready                 - true once fanned out and still (THPS3 takes the pad only then, 0x00444060)
//   FrontEndModels_Moving                - true while any model moves
//   FrontEndModels_Close                 - the models gone (THPS3's ClearCassetteMenu)
// While they are up the new front end draws the source screen's panel (new_frontend.cpp level_models_view), reading
// shown() / selected_title().
namespace ported_career::front_end_models {

// Once a frame (FrontEnd::input_logic, as the front end's other per-frame parts): the models' moves.
void tick_frame();

// Whether the models are up (made, not yet closed).
[[nodiscard]] bool shown();
// The selected level's title (its career entry's `title`), "" when none.
[[nodiscard]] const char* selected_title();

// (round CASSETTE2, port decision D-95b) The source screen's panel's look - the entry's level_models `panel={...}` (the
// pipeline's career_menu.ts levelSelectPanel, career_skin.ts): its heading's and its lines' text - each a bitmap font
// (an overlay path, "" none: the skin's faces) at its scale on the source screen, its colour (as the game's: 128 full)
// and its shadow's offset (the source's text drawers: THPS3's title and goals_text) -, the best medal's pictures and
// colours (gold, silver, bronze, none: images\ names, "" none) and the stat points' pip picture and spacing, and (round
// CASSETTE3) the pips' colours, lit and unlit (the source element's own - THPS3's statsmenuelement: its highlight colour
// for a point got, its gray for one not).
struct PanelText {
    std::string font;
    float scale = 1.0F;
    std::array<int, 4> rgba{128, 128, 128, 128};
    float shadow_x = 0.0F;
    float shadow_y = 0.0F;
};
struct PanelLook {
    PanelText heading;
    PanelText line;
    std::array<std::string, 4> medals;
    std::array<std::array<int, 4>, 4> medal_rgba{};
    std::string pip;
    float pip_spacing = 0.0F;
    std::array<int, 4> pip_lit{128, 128, 128, 128};
    std::array<int, 4> pip_unlit{128, 128, 128, 0};
};
// The look of the career whose screens are up (an empty one when its entry has none).
[[nodiscard]] PanelLook panel_look();

void register_script_functions();

// NOT ORIGINAL (round SHOPCAM) The side of the view the first player's skater stands on, from the camera the scene is
// drawn with: -1 left of the view's centre, 1 right of it, 0 not known (no camera, no skater, or the skater behind the
// camera). The new front end's skater select puts its panel on the other side: the source games' cameras frame the
// skater where they do (THPS4's skater select, SS_SkaterChoosing, stands him right of centre, its stats on the left).
[[nodiscard]] int home_skater_side();
// NOT ORIGINAL (round SHOPCAM3, D-116) The side of the view a world point is on (as home_skater_side).
[[nodiscard]] int view_side(const maths::Vec4& pos);
// NOT ORIGINAL (round SHOPCAM3, D-116) The side of the view the screen's focus stands on: the node the career's scripts
// named last with FrontEnd_FocusNode name=<node> (THPS4's level select: the focused level's taxi sign - the pipeline's
// career_front_end.ts level_tv), or, none named (FrontEnd_FocusNode without a name), the skater (home_skater_side). A
// screen's panels keep that side clear (the new front end's career level list moves its side column under the list).
[[nodiscard]] int focus_side();

} // namespace ported_career::front_end_models
