#pragma once

#include <cstdint>

namespace script {
class Struct;
} // namespace script

// NOT ORIGINAL - (round CAREERMOVES) a ported career plays with its own game's moves and tricks: the two parts of the
// skater that are the source game's, not THUG2's, while the career runs (its physics and stats: career_physics.h).
//
// Moves. THUG2's skater has moves its predecessors never had (THPS3 had no spine transfer, no skitching; neither
// THPS3 nor THPS4 had acid drops, wallplants, wall pushes, Natas spins, point rails, focus or walking). Each career's
// entry in `ported_careers` carries `moves={<move>=0|1 ...}` - THUG2's move classes, each 1 if the source game had it -
// which make_menu_level derives from the source game's own data (thug2-content-pipeline menu_level/career_moves.ts:
// its physics.qb's tuning of the move, its trick lists). A move the career's game lacked is refused at the one place
// the engine starts it (move_allowed - every caller below). A move missing from the entry, or no career, is allowed:
// THUG2's modes, free skate and network games are never touched.
//   acid_drop      SkaterPhysicsModule::find_acid_drop (skating and walking)
//   spine_transfer SkaterPhysicsModule::try_spine_transfer (the spine and hip transfers)
//   skitch         SkaterPhysicsModule::try_start_skitch (holding on to a car)
//   wallplant      SkaterPhysicsModule::wall_plant / vert_wallplant (the air and vert wallplants - the sticker slap)
//   wallpush       SkaterPhysicsModule::wall_push_off
//   natas_spin     SkaterPhysicsModule::start_grind's spin on a point rail
//   point_rail     SkaterPhysicsModule::can_grind_rail (a one-node rail)
//   focus          SkaterPhysicsModule::update_focus_button (toggle_bullettime)
//   walking        THUG2's own no-walking switch, FLAG_EXPERT_MODE_NO_WALKING (its skater scripts read it before
//                  every way off the board: walking, caveman, ladders, hanging) - set while the career runs, THUG2's
//                  setting put back at its end
// Moves started from a trick list (reverts, manuals, lip tricks, flatland, powerslides...) need no gate: the lists
// are the career's own (below), so a list the source game had no entry for starts nothing.
//
// Tricks. The career's trick set - its entry's `trick_set=<global>`, a structure make_menu_level makes from the source
// game's scripts the converter stages (menu_level/career_tricks.ts: every trick structure, trick list, pro key map and
// ConfigurableTricks, and the data they name; the scripts they need that THUG2 hasn't, translated), in Levels.qb - is
// installed over THUG2's globals of the same
// names while the career runs: each of its fields becomes the global of its name, THUG2's own set aside and put back
// at the career's end. One state, read the one way every trick is looked up (the symbol table): the key bindings name
// the source game's tricks, the trick lists the skater's scripts queue (AirTricks, GroundTricks, Reverts, ...) are the
// source game's, Edit Tricks lists the source game's ConfigurableTricks, a goal's required trick is the source game's.
// A trick list of THUG2's the source game hadn't is in the set as an empty list (career_tricks.ts's rule). The source
// game's default key bindings are the career profile's (round CAREERPROFILE: the entry's skater_profile).
namespace ported_career {

enum class Move : uint8_t {
    kAcidDrop,
    kSpineTransfer,
    kSkitch,
    kWallplant,
    kWallpush,
    kNatasSpin,
    kPointRail,
    kFocus,
    kWalking,
    kCount,
};

// Whether the skater may make `move`: false only while a career whose game lacked it runs.
[[nodiscard]] bool move_allowed(Move move);

// The career's moves and trick set taken on (its ported_careers entry, `entry`) / given up (THUG2's back). The career
// id is for the log.
void use_career_moves(script::Struct* entry, uint32_t career);
void drop_career_moves();

// The career's trick set's name (its entry's trick_set), 0 without one.
[[nodiscard]] uint32_t trick_set_of(script::Struct* entry);

} // namespace ported_career
