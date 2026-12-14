#pragma once

#include <cstdint>

namespace objects {
class GameEntity;
} // namespace objects

// NOT ORIGINAL - (round T4CAS3) the skeleton the skater is on, from one piece of data: THUG2's global
// skater_asset_info (scripts\game\skeleton.qb: {skater_skeleton=THPS6_human}). The original read it once, when the
// skater was built (Rider::prepare_all: its animation blender and skeleton components). A ported career whose game's
// skater had a skeleton of its own (THPS4's: cloth bones, a jaw, its shoulders - make_menu_level's
// thps4_skater/own_skeleton.ts) has its Create-a-Skater set install a skater_asset_info of its own while it runs
// (career_moves.h: install_set lends it in THUG2's place and gives THUG2's back at the career's end):
//   skater_skeleton=<the skeleton>   the asset the skater's rig is made from - and the set its animations are found in
//                                    (an animation is the set's name + its own; the career's load script loads them so)
//   skater_assets=<script>           what loads that skeleton and its animations: run once, when the skeleton isn't
//                                    loaded, the assets permanent on the bottom-up heap (as the game's start-up loads
//                                    its own skater's) - they stay for the next career
// A skater built while it is installed is built on that skeleton; the skater already there is moved onto it when its
// profile is taken again (career_profile::refresh_skater, at the career's start and end): its rig made anew from the
// skeleton, its model given the rig (the parts the profile then builds are skinned to it), its animation blender's set
// changed and its channels reset. THUG2's modes are untouched: THUG2's skater_asset_info names THPS6_human.
namespace skater::skater_rig {

// The skeleton skater_asset_info names (THPS6_human when it names none).
[[nodiscard]] uint32_t wanted_skeleton();

// The wanted skeleton loaded (skater_assets run if it isn't). False - logged - when it isn't loaded after.
bool load_wanted();

// `skater` (a skater object: skeleton, model and animation blender components) put on the wanted skeleton, when it is
// on another.
void follow(objects::GameEntity* skater);

} // namespace skater::skater_rig
