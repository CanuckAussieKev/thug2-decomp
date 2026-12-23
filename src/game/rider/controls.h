#pragma once

#include <cstdint>

namespace objects {
class FootMovement;
}
namespace script {
class Struct;
}

// The skater's control code: pieces PartyMod changes for its PS2-style controls (thug2-decomp.ini
// [Miscellaneous] UsePS2Controls). The skater component's layout is only partly known: its fields are reached by offset.
namespace skater {

// The UsePS2Controls setting (sio::the_input_settings, engine/pad_input/sdl_input.h).
bool ps2_controls();

// NOT ORIGINAL (round T1TWININPUT) - the trigger tests' rules. PartyMod's PS2 controls turn the physics' two-trigger
// tests (L2 + R2: acid drops, break vert, the spine / hip transfer, recover in air, the lip push - and walking's acid
// drop) into "either" (walking: R2 alone); the same build of PartyMod does it to THUG1's exe (its UsePS2Controls patches
// THUG.exe's ten tests the same way). A ported career follows the player's THUG2 layout (the user, 2026-12-23) unless
// thug2-decomp.ini [career] source_input_rules=1 (default 0): then its game's own exe's tests run - THUG.exe's and
// THPS4.exe's are THUG2's original, both triggers (t1audit2 #38, t4audit #10; THPS3 reads no trigger in vert). A twin
// session forces it on (devtools/twin.cpp: THUG1 runs without PartyMod's patch there, tools/game/twin.ts).
// Whether the source game's own rules are in force: the setting (or the twin's force) and a ported career in use.
bool source_input_rules();
void force_source_input_rules(bool on);
// Whether the trigger tests take either trigger (walking: the second alone) - PartyMod's PS2 rules: ps2_controls()
// unless source_input_rules().
bool triggers_either();

// 0x0051F4C0 (a skater component's member; `this` isn't used): from a control script's parameters, the structure for
// this platform: "xbox" (0xCE42EE1A) on platform 7, 0xCB0E600C on platform 5, else the default (0xE594F0A2,
// asserted). PC is platform 7; with PartyMod's PS2 controls the Xbox structure is skipped (the 7 becomes a 5).
script::Struct* platform_structure(script::Struct* params);

// 0x00527510 / 0x00527600 (the walk component's): start an acid drop from walking (when the physics finds one,
// 0x00502240): two buttons held (the pad's shoulder_left_b_ and shoulder_right_b_). PartyMod's PS2 controls drop the
// first (that's nollie, which centres the camera).
bool try_walk_acid_drop(objects::FootMovement* walk);
bool try_acid_drop(objects::FootMovement* walk);

} // namespace skater
