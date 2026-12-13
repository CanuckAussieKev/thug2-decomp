#pragma once

#include <cstdint>

namespace script {
class Array;
class Struct;
} // namespace script

// NOT ORIGINAL (round CAREERRULES) - a ported career's rules: the player's switches over what the career leaves out to
// be its game's. A career plays as its source game did (rounds CAREERMOVES, CAREERHUD, CAREERPHYSICS); its CAREER RULES
// screen (YOUR OPTIONS) lets the player bring back, one by one, what THUG2 has and the source game hadn't:
//   - each THUG2 move the engine refuses in that career (career_moves.h: one rule per move class the game lacked whose
//     refusal is the engine's - a start point's move_allowed, or THUG2's own off switch read as on; the sticker slap is
//     the wallplant class). A move made only from a trick list (the powerslide) is the career's trick lists, which no
//     rule changes - the goals name their tricks;
//   - thug2_hud: THUG2's HUD in place of the career's (career_hud.h profile);
//   - thug2_physics: THUG2's skater physics and THUG2's ten stats in place of the career's game's (career_physics.h;
//     the stats converted both ways - ported_career.cpp apply_stat_set).
// The list is data: the career's ported_careers entry's `rules=[{rule=<name> text="<menu words>"} ...]`, made by
// make_menu_level (thug2-content-pipeline, career_moves.ts careerRules) - only what that career's game lacked. Every
// rule is off for a new career; the ones switched on are kept in the career's own file (ported_career.cpp, `rules`),
// none of THUG2's settings touched. A rule is no new gate: each is read by the one gate that already decides it -
// move_allowed / flag_forced, career_hud::profile, the career's physics and stat set.
namespace ported_career::rules {

// The rules' own names (a move rule is its move class's name: career_moves.cpp kMoveNames, walking, freak_out).
[[nodiscard]] uint32_t thug2_hud();
[[nodiscard]] uint32_t thug2_physics();

// Whether the active career's rule `rule` is switched on (false without a career, or for a rule it doesn't list).
[[nodiscard]] bool on(uint32_t rule);
// The career's list of rules (its entry's `rules`), null when it has none.
[[nodiscard]] script::Array* listed(script::Struct* entry);
// Whether `entry` lists the rule.
[[nodiscard]] bool lists(script::Struct* entry, uint32_t rule);

// The active career's rules: taken on at its start (`saved`: its file's `rules` - the ones on; null: all off; a rule its
// entry no longer lists is dropped), set by the CAREER RULES screen, written into its file, cleared at its end.
void use(script::Struct* entry, script::Struct* saved);
void set(uint32_t rule, bool value);
void write(script::Struct* out);
void clear();

} // namespace ported_career::rules
