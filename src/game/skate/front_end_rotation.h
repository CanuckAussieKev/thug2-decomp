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
// front-end level (ported_career::is_front_end_level) whose career entry has front_end_rotation=1 (round SHOPCAM4).
// THPS4's SkaterInit (tricks.qb) calls EnableSkaterRotation too, and THPS4.exe has the same per-frame facing (0x004F7BB0,
// the switch the skate module's +0x519, the base heading its +0x520[i] from the "Player%d" restart, 0x004F8760) - but
// it writes the skater object's matrix (+0x554), which the skater's physics update sets from its own each frame
// (0x004C9F71): THPS4 never drew it. Its shop skater faces the way Obj_MoveToNode ... Orient puts him (its skater
// select's TRG_SS_SkaterChoosing, towards the camera), turned by L1 / R1 (the skater's Rotate, 0x004C5970). The
// pipeline records which source game drew it (career_front_end.ts FRONT_END_ROTATION_DRAWN).
namespace ported_career::front_end_rotation {

// Once a frame, with the first controller's held buttons (FrontEnd::input_logic).
void tick_frame(uint32_t held);

void register_script_functions();

} // namespace ported_career::front_end_rotation
