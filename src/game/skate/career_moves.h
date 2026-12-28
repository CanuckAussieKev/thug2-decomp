#pragma once

#include <cstdint>

namespace script {
class Struct;
} // namespace script

// NOT ORIGINAL - (round CAREERMOVES) a ported career plays with its own game's moves and tricks: the two parts of the
// skater that are the source game's, not THUG2's, while the career runs (its physics and stats: career_physics.h).
//
// Moves. THUG2's skater has moves its predecessors never had. Which ones is not a list kept by hand: make_menu_level
// enumerates every start point of a move in THUG2's own skater scripts (menu_level/career_moves.ts auditStarts: each
// exception the scripts set - the engine's events that start a move - and each script that reads the pad itself) and
// fails on one no move class claims; the C++ start points are the engine's own pad reads (below). Each career's entry
// in `ported_careers` carries `moves={<move>=0|1 ...}` - THUG2's move classes, 1 if the source game had it, from the
// source game's own data (its physics.qb's tuning of the move, its scripts' commands, its trick lists) - and
// `switches={<move>=<flag constant> ...}`. A move its game lacked is refused at its one start point while the career
// runs, unless the player switched it back on in the career's rules (round CAREERRULES, career_rules.h); THUG2's modes,
// free skate and network games are never touched.
// Started by engine code - move_allowed at the start:
//   acid_drop      SkaterPhysicsModule::find_acid_drop (skating and walking)
//   spine_transfer SkaterPhysicsModule::try_spine_transfer (the spine and hip transfers)
//   skitch         SkaterPhysicsModule::try_start_skitch (holding on to a car)
//   wallplant      SkaterPhysicsModule::wall_plant (the air wallplant, and walking's; round T1DIFFS2: the vert one
//                  and the sticker slap split off - THUG1 had this one only)
//   wallpush       SkaterPhysicsModule::wall_push_off
//   natas_spin     SkaterPhysicsModule::start_grind's spin on a point rail (PointRailSpin)
//   point_rail     SkaterPhysicsModule::can_grind_rail (a one-node rail)
//   focus          SkaterPhysicsModule::update_focus_button (toggle_bullettime)
//   projectile     SkaterPhysicsModule::update_projectiles (throwing)
//   pressure       RiderStanceDisplay's PressureOn (the pressure stance: L2 in a manual, the nollie toggle's third)
//   created_trick  MoveExecutor's trick slot mapped to a created trick (CreateATrick)
//   recover_in_air SkaterPhysicsModule::recover_in_air's call in the air update (both triggers: turned upright before
//                  landing - round PHYS3; THPS3.exe's air update 0x004A25A0 has none, THPS4.exe's 0x004C0B70 calls
//                  its 0x004B8870)
//   turnaround     SkaterPhysicsModule::turn_round_if_backwards' scripts (round PHYS3): THUG2 turns a skater rolling
//                  backwards round by its scripts - flip_skating_backwards (in a balance trick also BoardRotate and the
//                  nollie manual swap) and, in a manual whose trick isn't a board's, manual_turnaround (turned to face
//                  the velocity). THPS3.exe 0x0049D740 / THPS4.exe 0x004BA3F0 run no script: the matrices turned round
//                  and the skater's flip toggled (0x0049D6D0 / +0x33FC), in a manual too. Refused, the turn round is
//                  theirs.
//   hip_transfer   SkaterPhysicsModule::try_spine_transfer's search (round PHYS4): a transfer to a hip (a vert face not
//                  facing back at the wall) - THPS3 had no transfer at all, THPS4's search (0x004B93A0) takes only a
//                  face whose normal points against the wall's, and runs SkaterAwardTransfer only; refused, the search
//                  passes hips over (spine_transfer refused too: no transfer)
//   vert_wallplant SkaterPhysicsModule::vert_wallplant (round T1DIFFS2: the plant from vert air, with its sticker)
//   sticker_slap   SkaterPhysicsModule::wall_plant's TaggingControl slap_sticker (round T1DIFFS2: the sticker an air or
//                  walking plant leaves on the wall - refused, the plant itself is left)
// Started by THUG2's skater scripts behind one of THUG2's own off switches - the entry's `switches`, global flag
// constants, read as on while the career runs (flag_forced; RiderStoryProgress::get_global_flag), nothing saved:
//   walking        FLAG_EXPERT_MODE_NO_WALKING (every way off the board: walking, caveman, ladders, hanging, tagging)
//   freak_out      TANTRUM_OFF (TantrumCheck, the bail's button mash that ends in a freak out)
// Moves started from a move table or a trick structure (flips, grabs, flips and rolls, reverts, manuals, lip tricks,
// flatland, powerslides, extra tricks, skate-to-walk...) need no gate and no move class: the closed trick namespace
// (below) leaves only the source game's.
//
// Tricks. The career's trick set - its entry's `trick_set=<global>`, a structure make_menu_level makes from the source
// game's scripts the converter stages (menu_level/career_tricks.ts: every trick structure, trick list, pro key map and
// ConfigurableTricks, and the data they name; the scripts they need that THUG2 hasn't, translated), in Levels.qb - is
// installed over THUG2's globals of the same
// names while the career runs: each of its fields becomes the global of its name, THUG2's own set aside and put back
// at the career's end. One state, read the one way every trick is looked up (the symbol table): the key bindings name
// the source game's tricks, the trick lists the skater's scripts queue (AirTricks, GroundTricks, Reverts, ...) are the
// source game's, Edit Tricks lists the source game's ConfigurableTricks, a goal's required trick is the source game's.
// (round CAREERTRICKS) The career's trick namespace is closed: only what its game defines can start. A move table of
// THUG2's the source game hadn't - a trick list, a trigger table, the flips and rolls the engine's check_flip_spin reads
// (AerialFlips): any global array whose entries name pad buttons (career_tricks.ts isMoveTable) - is in the set as an
// empty table, and THUG2's trick structures the set has none of (the entry's `trick_set_lacks`, a list of their names)
// are taken out of the symbol table while the career runs, so they read as absent. The source game's default key
// bindings are the career profile's (round CAREERPROFILE: the entry's skater_profile).
// (round CAREERSKATER) The skater itself is its game's too: the source game's skater layer - every script of its skater
// files (tricks, air / ground / manual / lip / wall tricks, grind scripts, bails) and its skater kills (the scripts of
// its shared level files that reach the engine's Killskater) - is in the overlay, those THUG2 has a script of the name of
// defined as <id>_set_<name>; the entry's `skater_layer={<name>=<id>_set_<name> ...}` installs each over THUG2's by
// name while the career runs (THUG2's set aside and put back, as the trick set's globals), so THPS3's Manual with its
// FLAG_SKATER_MANUALCHEESE repeat rule, its Ollie, Land, bails and SK3_KillSkater_Water run - whoever calls the name.
// (round SRCDEFS) And every other script and global its code reaches that its game defines and THUG2 defines otherwise:
// the entry's `source_layer={<name>=<id>_src_<name> ...}` installed as the skater layer is, `source_globals={...}` as
// the trick set's globals (make_menu_level's career_definitions.ts; the host list of the names THUG2's engine needs in
// THUG2's form: career_resolution_hosts.json) - any career with its game's scripts staged, a trick set or not.
namespace ported_career {

enum class Move : uint8_t {
    kAcidDrop,
    kSpineTransfer,
    kSkitch,
    kWallplant,
    kVertWallplant,
    kStickerSlap,
    kWallpush,
    kNatasSpin,
    kPointRail,
    kFocus,
    kProjectile,
    kPressure,
    kCreatedTrick,
    kRecoverInAir,
    kTurnaround,
    kHipTransfer,
    kCount,
};

// Whether the skater may make `move`: false only while a career whose game lacked it runs (and its rule is off).
[[nodiscard]] bool move_allowed(Move move);

// (round T3DIFFS1) Whether the skater's vert code reads the two triggers (L2 + R2): THUG2's three reads in vert - the
// break vert skipped as the skater leaves the ground with both held, called in vert air while rising with them held,
// and its trigger branch (a transfer tried, else pushed out of vert) - are the spine and hip transfers' start, so they
// are read only while either transfer is allowed. THPS3.exe reads no trigger in its vert code (the ground check
// 0x0049ED30, the air step 0x004A25A0, break vert 0x0049D3F0: up held only).
[[nodiscard]] bool vert_triggers_read();

// Whether global flag `flag` reads as on whatever its stored value: one of the active career's `switches` (THUG2's own
// off switch of a move its game lacked) whose move's rule is off.
[[nodiscard]] bool flag_forced(int flag);

// The career's moves and trick set taken on (its ported_careers entry, `entry`) / given up (THUG2's back). The career
// id is for the log.
void use_career_moves(script::Struct* entry, uint32_t career);
void drop_career_moves();
// (round CAREERSHOP2) A level's load script about to run (Skate::enter_stage): the career's front-end layer (its entry's
// front_end_layer) lent while its game's front-end level (its front_end) is the level, THUG2's front end's statements
// in every other - the career's skater select before it opens its front end runs in THUG2's main menu.
// (round TWIN7) And with no career, a ported level's game's level layer (its career entry's level_layer / level_globals:
// the part of the source layer its levels reach outside a career - their ped, car, object-builder and game-flow
// scripts) lent while a level of that game is the level (career_moves.cpp place_level_layer).
void front_end_level_launched(uint32_t level);

// (round CAREERCAS) Whether the running career's game's Create-a-Skater set is in use: its entry's `cas_set=<global>`
// (make_menu_level's menu_level/career_cas.ts - the source game's part lists, body shapes and bone groups, the pros'
// appearances and master_skater_list, its models and textures in the overlay), installed over THUG2's globals of the
// same names as the trick set is and given back with it. THUG2's model builder and CAS menus read those globals, so the
// skater is built from its game's parts; the roster's templates are made from its master_skater_list
// (career_profile.h use_career_roster).
[[nodiscard]] bool cas_set_in_use();
// NOT ORIGINAL (round TWIN18) - the name a layer of the running career installs script `script`'s code under (its
// skater, source, front-end or level layer: `<name>=<the career's script>` - install_skater_layer), i.e. the source
// game's name of the career's copy of a source script (thug1_set_BloodOn -> BloodOn); 0 when no layer lends it. For
// the twin's keyed random streams (devtools/twin.cpp), which name a consumer as the source game does.
[[nodiscard]] uint32_t layer_name_of(uint32_t script);
// (round T3CAS6) A skater's body type as its game's Create-a-Skater names it: its appearance's body_type={value=<type>}
// (a ported THPS3 career's appearances carry THPS3's; THUG2's have none - 0). Noted by Rider::update_from_profile (by
// skater number); ProfileEquals body_type=<type> - THPS3's scripts' test (its skate shop's idles, SkateShopDummyAI) -
// matches it. True for a description without body_type, so THUG2's ProfileEquals is unchanged.
void note_body_type(int skater, script::Struct* appearance);
[[nodiscard]] bool body_type_matches(int skater, script::Struct* params);
// (round TWINTH25, port decision D-29) THPS3's ProfileEquals trickstyle=<style> (THPS3.exe 0x004AD590 at 0x004AD5F9:
// the description's trickstyle against the profile's +0x594, its info's `trickstyle`; true for a description without
// one): noted by Rider::update_from_profile from the profile's info, by skater number - asked only while a career's
// engine fact profile_equals_as_source is on (career_cfuncs.cpp cfunc_profile_equals).
void note_trick_style(int skater, script::Struct* info);
[[nodiscard]] bool trick_style_matches(int skater, script::Struct* params);
// The same two tests of a profile with no skater (its appearance and info): ProfileEquals asked of the current profile.
[[nodiscard]] bool profile_fields_match(script::Struct* appearance, script::Struct* info, script::Struct* params);
// The career's trick set's name (its entry's trick_set), 0 without one.
[[nodiscard]] uint32_t trick_set_of(script::Struct* entry);

// (round SPECIALS) Whether `trick` is one of the running career's game's: a field of its trick set (every trick structure,
// list and key map the source game has). True with no trick set in use (THUG2's modes: every trick is THUG2's). The
// trick set is what the career's game had, so a name it lacks - a THUG2 trick - is never the career's (and, since round
// CAREERTRICKS, THUG2's global of that name is set aside while the career runs).
[[nodiscard]] bool career_has_trick(uint32_t trick);

} // namespace ported_career
