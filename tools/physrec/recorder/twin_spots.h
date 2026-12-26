#pragma once

// The spot pictures' original-game side (round TWINSPOT; tools/physrec/README.md "Spot pictures"): given a list of
// spots, the skater put at each one standing - its position, last position, physics and display matrices, no velocity
// -, let down onto the ground below, held there while the camera settles behind it, then the whole world held (the
// game's own pause, without its menu), the HUD hidden, the camera as drawn read (position, direction, up, field of
// view) and the window's picture taken. One record a spot (<out>\<spot>_original.json + .png). What it needs from a
// game is its Profile's `spots` (twin_side.h); a profile missing a piece is refused, naming it. Runs on its own (no
// twin session, no host): tools/game/twin_spots.ts then takes ours' pictures at the cameras recorded here.
//
// The ini's [spots] section: on=1, file=<spots file> (a line a spot: `<name> <x> <y> <z> <heading>` [`camera <x> <y>
// <z> <dx> <dy> <dz>`]: heading in degrees, 0 = +z, 90 = +x - ours' teleport's), out=<folder>, settle (skater
// updates after the level's first before the first spot, 180), lift (units above the spot the skater is put at, 12 -
// ours' ground ray starts there too), land_frames (the most updates to come down onto the ground, 240), hold_frames
// (updates held still on the ground while the camera settles, 120), freeze_passes (passes drawn with the world held
// before the picture, 30), slide (the most it may move sideways before it stands, 24 units), window_rect /
// window_behind (as [twin]'s), quit (1: the game closes when the list is done).

#include <cstdint>
#include <string>

#include "twin_side.h"

namespace twin_spots {

// The [spots] section read and the run armed (false: off). `profile` the game's.
bool install(const twin_side::Profile& profile, const std::string& ini_path, twin_side::LogFn log);
bool on();
// The local skater's update has run (`skater` the object; not counted while its paused byte skipped it).
void skater_updated(uintptr_t skater);
// The main loop's pass ended (the frame drawn and presented): the spot sequence's step.
void pass_end();
// the update of the landing now (1 = the first after the placing), -1 when not landing - for the recorder's watch=
int landing_update();

} // namespace twin_spots
