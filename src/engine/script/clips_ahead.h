#pragma once

#include <cstdint>
#include <functional>

#include "engine/script/context.h"

// NOT ORIGINAL (round RESUMELIVE) - clips loaded ahead: the animation clips a load script names (a script of LoadAnim
// calls: a ported career's trick_anims, THUG2's load_unloadable_anims) brought in a few a frame while a front-end level
// is up, instead of all in the frame that needs them.
//
// Each script put on the list (bring) runs once, a share a frame, and in it LoadAnim loads nothing: it notes
// the clip (its name, its checksum by the script's own SetReferenceChecksum, whether from an archive) and, after a few,
// lets the script wait for the next frame. The clips noted are loaded by tick, permanent and on the bottom-up heap as
// the load script's caller has them loaded, for as long as a frame's budget lasts. Their files are read on the disk
// worker and a clip is made once its bytes are there: opening a file can take the frame 30 ms when the disk is busy.
// When the last is in, the script's `done` is called.
//
// Whoever needs a script's clips now takes it off the list (take) and runs it as always: what is in is not loaded again
// (LoadAnim answers for a clip brought ahead as if it had loaded it - a load script goes on to a group's others only
// when its first one loaded).
namespace script::clips_ahead {

// `load_script` at the end of the list (nothing if it is on it or was brought). Its `use_pip` given to it: its clips are
// read from an archive when there is one.
void bring(uint32_t load_script, bool use_pip, std::function<void()> done);
// `load_script` off the list. Whether all its clips are in.
bool take(uint32_t load_script);
// The list emptied (a level changes: its Cleanup frees and unloads what a script half noted stands on). What is in stays.
void drop_list();
// Whether `load_script` is on the list still (some of its clips may be in, and what else it loads).
[[nodiscard]] bool listed(uint32_t load_script);
// A frame's share of the list. Call it only where nothing is loaded and no level changes.
void tick();

// LoadAnim's and SetReferenceChecksum's: whether `context` is the script being noted - then the clip / the checksum is
// noted and nothing else done.
bool note_clip(script::Context context, const char* name, uint32_t desc, bool use_pip);
bool note_reference(script::Context context, uint32_t checksum);
// Whether the clip `checksum` was brought ahead.
[[nodiscard]] bool brought(uint32_t checksum);

} // namespace script::clips_ahead
