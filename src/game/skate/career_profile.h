#pragma once

#include <cstdint>

#include "base/core/api.h"

namespace script {
class Struct;
} // namespace script

// NOT ORIGINAL (round CAREERPROFILE) - a skater profile as one record: everything that makes the player's skater, as
// the profile roster holds it (game/skate/profile_manager.h). A ported career owns one (game/skate/ported_career.h): it
// is made the live one for the career's whole life and THUG2's is put back when it ends, so nothing of a career's
// skater - its looks, the skater chosen, its trick bindings and specials - reaches THUG2's modes, nor THUG2's the career.
//
// The record (a script structure - the career's file keeps it under `profile`, THUG2's is kept in memory while a career
// runs):
//   skaters={<template name>={appearance={...} FaceTexture={...} info={...}} ...}
//       every skater template: its appearance (every one - THUG2's own save keeps only the custom skater's), its face
//       picture when it has one, and its whole info (names, stance and push style, trick_mapping, specials, max_specials,
//       the profile's stats and points, is_hidden, the tag and sticker textures' names, CASFileName...);
//   current=<template name>            the skater chosen (the roster's first profile);
//   layer_infos=[...]                  the custom graphic's layers (the edit_graphic_layer_infos global: Create-a-Graphic's
//                                      work, which THUG2's save keeps with the custom skater).
// The stats a career keeps on the career's info (its own stats: ported_career.h thug2_career_info) are the career's state
// and travel beside it, not in the roster.
namespace career_profile {

// The live profile written into `out` (emptied first).
void write_record(script::Struct* out);
// `record` (write_record's form) made the live profile: each skater it holds read over its template (one the roster
// hasn't is logged and left out), the skater chosen, the graphic's layers. Returns how many skaters it held.
// (round T4FIX) `set_in_use_only`: a ported career's own record read into its roster, its Create-a-Skater set installed -
// a saved look that set can't build (a part's desc_id no option of its list: made with another set, as a career's looks
// saved before it had its own set were made with THUG2's) is left out, with its face picture: the skater keeps the look
// make_new gave it, its roster entry's default_appearance. Other records (THUG2's, read into THUG2's roster) are read as
// written - the set installed meanwhile isn't theirs.
int read_record(script::Struct* record, bool set_in_use_only = false);
// Every skater template made new, as the game makes them (ResetAllToDefaultProfile: each from its master_skater_list
// entry - its default looks, stats, specials and its default_trick_mapping as its trick_mapping); the skater chosen
// stays the one it was.
void make_new();
// A career's own defaults over a new profile - its ported_careers entry's `skater_profile` (the careers json's, written
// by the converter; none: the new profile as make_new leaves it):
//   skater=<template name>                         the skater chosen at the career's start;
//   trick_mapping={<key combo>=<trick> ...}        every skater's key map (the profile's trick_mapping, whole);
//   specials=[{trickslot=<key combo> trickname=<trick>} ...] every skater's special slots, in order (the rest emptied);
//   skaters={<template name>={trick_mapping={..} specials=[..]} ...} one skater's own, over the two above.
// Returns how many skaters got bindings.
int apply_defaults(script::Struct* defaults);
// (round SPECIALS) Every skater's bindings kept to the running career's game's tricks (ported_career::career_has_trick):
// a key map entry or special slot naming a trick the career's game hadn't - a THUG2 trick a profile kept from before
// (a career file of round GOALTRICKS took the THUG2 skater's bindings; the record then carried them) - is given the
// source game's default for that key / slot from `defaults` (the career's skater_profile, as apply_defaults puts it: the
// skater's own over the career's), or emptied when it has none, isn't the career's either or its keys / trick another
// slot holds. Each change logged. Special slots are checked all twelve: the trick component binds every slot, Edit Tricks
// and the goals' combo lookups see only the first max_specials, so a slot past them would do its trick unseen.
// Returns how many bindings changed. No trick set in use: nothing changes.
int keep_to_career_tricks(script::Struct* defaults);
// (round SAVEIMPORT) A source game's save's bindings over the profile apply_defaults made - game/skate/career_import.h's
// {skater=<name> skaters={<name>={trick_mapping={<key combo>=<trick> ..} specials=[{trickslot trickname} ..]} ..}}: each
// key combo given replaces the skater's (the others keep the career's default), the special slots as apply_defaults puts
// them; the skater chosen when it is one of the game's. A skater the roster hasn't is logged. Returns the skaters bound.
int overlay_bindings(script::Struct* imported);
// Key bindings ({trick_mapping={..} specials={..}} as the profile's info holds them - a career file from before this
// round kept these) put on the skater chosen.
void apply_bindings(script::Struct* bindings);
// (round CAREERCAS) A career whose game's Create-a-Skater is in use (ported_career::cas_set_in_use - its parts, pros
// and master_skater_list installed) skates with its game's roster: use_career_roster sets THUG2's skater templates
// aside whole and makes the career's from the installed master_skater_list (objects::ProfileRoster::lend_roster), before
// the career's profile is made over them; drop_career_roster deletes them and puts THUG2's back, before THUG2's profile
// is read again; thug2_roster_in_place(true) puts THUG2's in place for a moment (a THUG2 save while the career runs),
// (false) the career's again. Nothing happens without a Create-a-Skater set / a lent roster.
void use_career_roster();
void drop_career_roster();
void thug2_roster_in_place(bool thug2);
// NOT ORIGINAL (round PHYS8) - the key map (its info's trick_mapping) of the skater template `skater`, or null (no roster,
// no such skater).
[[nodiscard]] script::Struct* skater_trick_mapping(uint32_t skater);
// The skater chosen's name (0: no roster).
[[nodiscard]] THUG2_API uint32_t current_skater();
// The skater chosen's looks and info as one number (a CRC of write_record's part for it - appearance, face picture,
// info): the log's way to show which profile is live (0: no roster).
[[nodiscard]] uint32_t current_fingerprint();
// The local skater, when there is one, given the live profile again: the game's load_pro_skater for the skater chosen
// (its model, stats, trick bindings and stance - RefreshSkaterModel - with the board off in the menus, as choosing a
// skater does). (round QUITCRASH) Only while it plays in a session (commands::skater_takes_profile - as THUG2 gives the
// skater a profile only from its menus in a running level): a skater kept between two games (a career ended by the
// quit's game mode change, between LeaveServer and JoinServer) takes it when it joins the next (local_skater_joined); with
// no skater, the next is built from the live profile.
void refresh_skater();
// The local skater taken into a game (modules::Skate::spawn_skater_entity): `built` - made new from the live profile -,
// or kept from the last one, which takes a profile changed between the two now.
void local_skater_joined(bool built);

} // namespace career_profile
