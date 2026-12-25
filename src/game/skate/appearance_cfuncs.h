#pragma once

#include <cstdint>

#include "base/core/api.h"
#include <array>

namespace script {
class Context;
class Struct;
} // namespace script

// Script commands (CFunctions) of the players' appearances (0x005AAEF0-0x005B0A40, the appearance ones): a player's
// appearance and its face (the face points, the face texture and its overlay), the skater's model rebuilt
// from its profile (colours, scale, visibility, UV, the whole model), the appearance's parts and their colour, scale and
// UV settings. All are cdecl (params, script) and
// return whether the script's `if` should be taken (true where nothing is asked).
namespace commands {

bool cfunc_set_player_appearance(script::Struct* params, script::Context context);             // 0x005AE550
bool cfunc_get_player_face_points(script::Struct* params, script::Context context);            // 0x005AE5B0
bool cfunc_set_player_face_points(script::Struct* params, script::Context context);            // 0x005AE710
bool cfunc_set_player_face_texture(script::Struct* params, script::Context context);           // 0x005AE7A0
bool cfunc_set_player_face_overlay_texture(script::Struct* params, script::Context context);   // 0x005AE820
bool cfunc_clear_player_face_texture(script::Struct* params, script::Context context);         // 0x005AE880
bool cfunc_player_face_is_valid(script::Struct* params, script::Context context);              // 0x005AE8C0
bool cfunc_refresh_skater_colors(script::Struct* params, script::Context context);             // 0x005AF750
bool cfunc_refresh_skater_scale(script::Struct* params, script::Context context);              // 0x005AF7D0
bool cfunc_refresh_skater_visibility(script::Struct* params, script::Context context);         // 0x005AF850
bool cfunc_refresh_skater_uv(script::Struct* params, script::Context context);                 // 0x005AF8D0
bool cfunc_refresh_skater_model(script::Struct* params, script::Context context);              // 0x005AFD80
bool cfunc_edit_player_appearance(script::Struct* params, script::Context context);            // 0x005AFF30
bool cfunc_get_actual_cas_option_struct(script::Struct* params, script::Context context);      // 0x005B0420
bool cfunc_get_actual_player_appearance_part(script::Struct* params, script::Context context); // 0x005B0480
bool cfunc_get_player_appearance_part(script::Struct* params, script::Context context);        // 0x005B0500
bool cfunc_get_player_appearance(script::Struct* params, script::Context context);             // 0x005B0580
bool cfunc_set_player_appearance_color(script::Struct* params, script::Context context);       // 0x005B0670
bool cfunc_set_player_appearance_scale(script::Struct* params, script::Context context);       // 0x005B0780
bool cfunc_set_player_appearance_uv(script::Struct* params, script::Context context);          // 0x005B0920

// NOT ORIGINAL (round QUITCRASH) - whether skater `skater_index` can be given a profile now (RefreshSkaterModel,
// load_pro_skater, SelectCurrentSkater): it exists and plays in a session - its client app is up. Giving it a profile
// sets its stance on its animations with its client app's clock, read unchecked (0x00511420, from 0x00580EB0); THUG2
// gives the live skater a profile only from its menus in a running level (choosing a skater, Create-a-Skater, a save
// loaded, story mode's quit resetting the skater - before LeaveServer), never between LeaveServer and JoinServer.
// A profile changed when this is false is the skater's next session's (game/skate/career_profile.h refresh_skater).
[[nodiscard]] THUG2_API bool skater_takes_profile(int skater_index);

} // namespace commands
