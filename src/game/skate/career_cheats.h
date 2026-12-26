#pragma once

#include <cstdint>
#include <string_view>

#include "engine/script/context.h"

namespace script {
class Struct;
} // namespace script

// NOT ORIGINAL (round T3CHEATS) - a ported career's own cheats, as its source game had them: THPS3's code cheats (typed
// in its Options' Cheats - optionsmenu.qb create_cheat_keyboard -> end_cheat -> TryCheatString) and the cheats its pause
// menu switches on and off (cheats.qb cheat_menu_create: CHEAT_ON_1-11, each once its CHEAT_UNLOCKED_<n> is got).
//
// The career entry's `cheats` (the content pipeline's career_cheats.ts, from the career's staged scripts):
//   codes=[{c1=<n> c2=<n> CheatScript=<name>} ...]  THPS3's Cheat_Array - a code's two numbers and the script it runs (the
//                                             source's cheat script, translated into the career's);
//   good=<script> bad=<script>                 the scripts a code found / not found runs (cheat_playsound_good / _bad);
//   flags=[{name=<cheat> flag=<career flag> [ported]} ...] the game's cheat names (cheats.qb CHEAT_SNOWBOARD =
//                                             CHEAT_ON_1...) and the career flag each is; `ported`: its effect is in
//                                             the port (career_cheats.ts CHEAT_EFFECTS) - the engine reads it there;
//   menu=[...] title= locked= menu_flag=       the pause menu's Cheats (the overlay's scripts read them).
//
// Script commands (registered by ported_career::register_script_functions):
//   PortedCareer_TryCheatString string="<code>" - THPS3's TryCheatString (THPS3.exe 0x004251A0): a code shorter than 5
//     characters (the entry's `shortest`: THUG1's 6) does nothing (`short_bad`: runs `bad` - THUG1.exe 0x00528B40); else its numbers (thps3_code_numbers) are looked up in `codes` - each code that matches
//     runs `good` then its script, each to its end (0x00428240 / 0x00428180); none matching runs `bad`. Always false,
//     as THPS3's.
//   PortedCareer_CareerStartLevel level=<n> - THPS3's CareerStartLevel: the career's level (its LevelNum_ number) the
//     following career writes act on (the cheats' ClearALevel...). Nothing else (the port's levels are loaded by the
//     port's own path).
//   PortedCareer_SetGoalBit goal=<n> - THPS3's SetGoal (0x004BAF60): bit n of that level's goals set - through the
//     career's save_import goal_bits (the bit's goal; a competition's medal bits its medal), the goal set won
//     (ported_career::goal_set_won). A bit the career has no goal for: nothing (logged).
//   PortedCareer_SetLevelFlagBit flag=<n> / PortedCareer_GetLevelFlagBit flag=<n> - THPS3's SetFlag / GetFlag
//     (0x004BB260): bit n of that level's flags - through level_flag_bits, the career's flag (a level's stat points, its
//     deck). Get: a condition; a bit the career keeps no flag for reads clear.
namespace career_cheats {

// THPS3's two numbers of a typed code (TryCheatString 0x004251A0).
struct CodeNumbers {
    int32_t c1 = 0;
    int32_t c2 = 0;
};
[[nodiscard]] CodeNumbers thps3_code_numbers(std::string_view code);

// Whether the active career's own cheats decide the cheat named `cheat` (a cheat name's checksum - CHEAT_MATRIX...): a
// career with `cheats.flags` decides every cheat - one it lists as ported reads its career flag (`on`), any other reads
// off (THUG2's cheat of that name is not the career's game's). False: no such career - THUG2's flags decide.
[[nodiscard]] bool career_decides(uint32_t cheat, bool* on);
// (round T3CHEATS2) Whether the active career's own cheat `cheat` is on: career_decides and its flag set. False without
// such a career - for the effects THUG2's engine never had (THPS3's CHEAT_SNOWBOARD, CHEAT_GIANT, CHEAT_KID,
// CHEAT_FIRST_PERSON: rider_cheats.h).
[[nodiscard]] bool cheat_on(uint32_t cheat);
// The same for a global flag number THUG2's scripts and engine test (RiderStoryProgress::get_global_flag): a flag that is
// THUG2's number of one of the career's cheat names (its global's value). False: not one of them, or no such career.
[[nodiscard]] bool career_decides_flag(int flag, bool* on);

// (round T3INTRO2) THPS3's career module's level (+0x138): one state, set by CareerStartLevel (0x004205E0 - every load
// script runs it, levels.qb Load_<x> `CareerStartLevel level=LevelNum_<x>`, in every mode; the cheat scripts too) and read
// by CareerLevelIs (0x00420720) and the career writes above (SetGoal / SetFlag / GetFlag of "that level"):
//   level_structure_named - a level structure named as its level loads (SetLevelStructureName, which load_level runs):
//     its source_career_level, which the content pipeline writes for a THPS3 level (core level_port/ported_levels.ts:
//     its load script's CareerStartLevel), is THPS3's CareerStartLevel of the load. A structure without one (THUG2's
//     levels, the other games') leaves it, as a THPS3 load script without the statement did.
//   PortedCareer_CareerLevelIs <n> - THPS3's CareerLevelIs: whether that level is n. The THPS3 converter's free-skate
//     scripts and the THPS3 source layer call it for THPS3's CareerLevelIs (THUG2's answers by its story mode).
// (round T3INTRO3) THPS4's and THUG1's career level is the same state: their load_level runs `CareerStartLevel
// level=<level_number>` in every mode (THPS4.exe 0x0051AAF0 -> 0x004DC760, the career module's +0x484; THUG.exe
// 0x00534A50 -> 0x00519EB0, +0x5C4) and their CareerLevelIs (0x0051AB20 / 0x00534A80) compares it; their converters
// write the structure's source_career_level, and their layers call PortedCareer_CareerLevelIs. One level is loaded at a
// time, so one state serves every source game.
void level_structure_named(script::Struct* structure);
bool cfunc_career_level_is(script::Struct* params, script::Context context);

bool cfunc_try_cheat_string(script::Struct* params, script::Context context);
bool cfunc_career_start_level(script::Struct* params, script::Context context);
bool cfunc_set_goal_bit(script::Struct* params, script::Context context);
bool cfunc_set_level_flag_bit(script::Struct* params, script::Context context);
bool cfunc_get_level_flag_bit(script::Struct* params, script::Context context);
// (round T3CEND) PortedCareer_JustGotLevelFlagBit flag=<bit>: the career flag of the level's bit got since the level
// loaded (ported_career.h PortedCareer_JustGotFlag).
bool cfunc_just_got_level_flag_bit(script::Struct* params, script::Context context);

} // namespace career_cheats
