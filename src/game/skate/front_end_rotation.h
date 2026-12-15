#pragma once

#include <cstdint>

// NOT ORIGINAL (round COMBINEDFE, port decision D-96) - THPS3's front-end skater rotation and its profile test, the
// commands THPS3's front-end scripts call that THUG2 has none of, with THPS3's meaning (THPS3.exe):
//   EnableSkaterRotation / DisableSkaterRotation (0x00418450 / 0x004184A0) - the skate module's rotation switch (+0x14D;
//     off when the module is made, 0x00437E70): while it is on and the game is in its front end, each frame (the skate
//     module's front-end update, 0x00436920) the current profile's skater is turned 1 degree (0x0058DB7C, 0.01745 rad)
//     one way while square is held, the other while circle is (its pad handler 0x00436870: the held buttons' 0x80 and
//     0x20 bits), and faced (0x00436DE0) its base heading - the heading of its start restart point, taken as it was made
//     in the front end (0x004372A0) - turned by the angle so far.
//   ResetSkaterRotation (0x004184F0, 0x00437010) - each skater faced its base heading again, the angle back to 0.
//   CurrentSkaterProfileIs <n> (0x004182D0) - condition: the profile manager's current profile is n (default 0) - in
//     one-player play the first player's.
// THPS3's career menu (MainMenuToPlayer1CamAnim) turns the rotation on - "Rotate Skater" in its helper line -, its board
// shop's walk to the counter (MoveToCounter), level select and trick menus off. Only a ported career's scripts call
// these (the pipeline's career_tricks.ts CAREER_ENGINE_COMMANDS keeps their calls); here the front end is a career's
// front-end level (ported_career::is_front_end_level).
namespace ported_career::front_end_rotation {

// Once a frame, with the first controller's held buttons (FrontEnd::input_logic).
void tick_frame(uint32_t held);

void register_script_functions();

} // namespace ported_career::front_end_rotation
