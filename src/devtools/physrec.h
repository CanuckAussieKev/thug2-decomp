#pragma once

#include <cstdint>
#include <string>

namespace ext {
class Extension;
}
namespace input {
class Source;
}

// NOT ORIGINAL - the physics validation's replayer (round PHYSREC; tools/physrec/README.md): a run recorded in the
// original THPS3 / THPS4 (tools/physrec/recorder - a .physrec file: each frame's pad, dt and the skater's physics
// state) played again in our port of that game's career, the skater's state logged in the same format, for
// tools/physrec/compare.ts to find the first frame each field leaves the original's.
//
//   thug2-decomp.ini [debug] physrec_replay=<file.physrec>    (or THUG2.exe -physrec <file>; the command line wins)
//                    [debug] physrec_dt=original | fixed       (-physrec-dt: the frame length - original: each frame's
//                                                               dt the original's, through slow motion's factor - the
//                                                               physics alone compared; fixed: our 1/60 s)
//                    [debug] physrec_segment=<seconds>         (-physrec-segment: the skater put back at the original's
//                                                               state at the start of each segment; 0: only at frame 0)
//                    [debug] physrec_quit=1                    (-physrec-quit: the game closes when the run has played)
//                    [debug] physrec_settle=<updates>          (-physrec-settle: frame 0 this many skater updates after
//                                                               the skater is put at the level's start; default the
//                                                               recorder's settle_frames - 120)
//                    [debug] physrec_autokick=0                (-physrec-autokick 0: the replay's skater doesn't kick on
//                                                               its own; default 1, as the originals: THPS3 always,
//                                                               THPS4 with its Autokick option; the player's own setting
//                                                               is put back at the end)
//                    [debug] physrec_settle_autokick=1         (-physrec-settle-autokick: the auto kick through the
//                                                               settle, before frame 0; default physrec_autokick's)
//
// Once the main menu is up the recorded game's ported career starts (THPS3: career THPS3, game mode portedclassic;
// THPS4: THPS4, portedcareer - as its NEW CAREER does) in the recorded level (the header's `level`: Load_<level>).
// When the level is up and settled, at the end of a skater update the skater is put at the recorded frame 0's state
// (position, velocity, orientation) with its stats (stat.0...) and the vblank count at the recording's (t4.vblanks /
// t2.vblanks: the ms clock the button times read), and from then on port 0's control data each frame is
// made from the recorded frame's pad only (the buttons held, the sticks, a full pressure for each button held) -
// whatever the keyboard or a controller does. Every skater update after it is logged as the next frame:
// <file>.ours-<dt>.physrec beside the recording. The physics code is the game's own either way: nothing here runs
// unless physrec_replay names a file. Off in network games.
namespace devtools::physrec {

// The extension (the main menu's frames: the start; the end) and the input source (after the demos': the recorded pad
// replaces port 0's data).
ext::Extension& extension();
input::Source& input_source();

// (round TWINTH21) A ported career's level started in its career mode, as its NEW CAREER does - the replayer's career
// start and the twin's (-twin-career-mode, devtools/twin.cpp) both run these, with their own steps in between:
// begin_career runs PortedCareer_Begin career=<career>; start_career_level runs change_gamemode_portedcareer
// mode=<mode>, skips the career's first-visit intro cameras (classic_mode_skip_intro, as a retry skips them) and
// spawns level_select_change_level level=<load> (Load_<level>).
void begin_career(uint32_t career);
void start_career_level(uint32_t mode, const std::string& load);

} // namespace devtools::physrec
