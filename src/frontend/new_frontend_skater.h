#pragma once

// NOT ORIGINAL - the skater beside the pause menus (round UISKATER): while a list screen of ours is up over a level (the
// pause menu and the plain lists and menus under it - a career's pause menus too) the player's skater stands to the
// right of the list, off the board, idling as the main menu's skater does: a 3D model element of the game's own kind
// (Element3d - THUG2's pause_show_deck makes one of the skater's deck the same way) cloning the skater's model on the
// human skeleton with the main menu skater's idle (element3d_add_components: animName Ped_M_Idle1 - SkateshopAI's, in
// every skater set; the board concealed). It is placed and sized from where the camera sees it: its box fitted to the screen's
// spot once it has been seen, hidden until then. The dim over the level is cut away around it (paint::pause_ground).
// Nothing in network games' own rules changes: the element is the local player's alone, drawn in viewport 0. The user's
// decisions 2026-12-14: a ported career's pause menus show him too; the front end's own lists (not over a level - their
// ground is opaque) have none. (round CASSETTE2) Nor have a career's front-end level's own lists (THPS3's shop, THPS4's -
// their own skater stands in the level); its pause menu (THPS4's practice) has him.
namespace frontend::new_frontend::skater {

// A box in window px.
struct WindowBox {
    float left = 0.0F, top = 0.0F, right = 0.0F, bottom = 0.0F;
    float amount = 0.0F; // (0 - 1: how far it has come in - the cut fades in with it)
};

// Each frame: `wanted` - a screen with the skater beside its list is up over a level; the window's size in px and
// the box the skater is to stand in (window px). Made, fitted, and taken away here.
void update(bool wanted, float window_width, float window_height, const WindowBox& spot, float dt);
// Where the skater is seen now (false: not shown).
bool seen(float window_width, float window_height, WindowBox* out);

} // namespace frontend::new_frontend::skater
