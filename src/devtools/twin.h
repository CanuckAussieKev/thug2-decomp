#pragma once

#include <string>

namespace ext {
class Extension;
}
namespace input {
class Source;
}

// NOT ORIGINAL - the twin session's host (round T1TWIN; tools/physrec/README.md "Twin sessions"): our game and the
// original THUG1 (tools/physrec/recorder's DLL in it, twin_thug1.cpp) played side by side in real time with one pad -
// each sim frame's pad (port 0's control bytes as our devices left them) handed to THUG1 for the same frame through the
// shared memory of devtools/twin_channel.h, the two games kept within a frame of each other, the random streams seeded
// the same on both, and a trace written by each in one format for tools/physrec/twin_compare.ts.
//
//   thug2-decomp.ini [debug] twin=1                  (or -twin: the host's part; nothing below runs without it)
//                    [debug] twin_session=<name>     (-twin-session: the shared memory's name - THUG1's physrec.ini
//                                                     [twin] session= the same; default "default")
//                    [debug] twin_seed=<n>           (-twin-seed: the random seed - the session's maker sets it;
//                                                     default 12345)
//                    [debug] twin_rng=keyed|frame|epoch|off (-twin-rng: keyed, the default - each draw of a sim frame
//                                                     from its consumer's own stream: the running script + its object,
//                                                     or the object updating, seeded the same in both games at the
//                                                     epoch's start -
//                                                     twin_channel.h; frame: both games' streams seeded at each sim
//                                                     frame's pad read; epoch: at each epoch's start; off)
//                    [debug] twin_trace=<file>       (-twin-trace; default twin-ours.trace beside the exe)
//                    [debug] twin_calls=<list>       (-twin-calls: the script commands traced as C lines: names, `Name*` a prefix)
//                    [debug] twin_rng_log=0          (-twin-no-rng-log: no D lines - by default every draw of a sim
//                                                     frame is one, with its consumer)
//                    [debug] twin_record=<file>      (-twin-record: each sim frame's pad written: `P <epoch> <frame> <hex>` lines)
//                    [debug] twin_replay=<file>      (-twin-replay: a recorded session's pads put in instead of the
//                                                     devices' - both games then play the recording)
//                    [debug] twin_level=<name>       (-twin-level, round T1SKATER: the twin starts the level itself, in
//                                                     free skate, once the main menu has settled - instead of -level)
//                    [debug] twin_career=<id>        (-twin-career: with twin_level, that ported career's skater layer
//                                                     in free skate - its game's skater scripts, tricks and roster, as
//                                                     the physics replayer's free skate runs: thug1 for THUG1's levels)
//                    [debug] twin_skater=<name>      (-twin-skater: with twin_level, the roster's skater chosen - a
//                                                     master_skater_list name; THUG1's recorder chooses the same)
//                    [debug] twin_flags=<file>       (-twin-flags, round TWIN6: the career's numbered flags, `<number>
//                                                     <name>` lines - tools/game/twin.ts writes them: THUG1's profile
//                                                     flags copied into the career's at each epoch's start)
//
// The trace's lines (both games): `E <epoch> <seq> synced|alone level=<crc>` an epoch's start; `F <epoch> <frame> x y z
// <buttons> <draws0> <draws1>` each sim frame (the skater's position at the pad read, the pad's buttons, the frame
// before's draws from each stream); `S <epoch> <frame> <script> <object id> {params}` a script started; `C <epoch>
// <frame> <command> {params}` a traced script command (a name given whole - a member function such as StartGap, or a
// script - traced whatever it is; round TWIN6); `T <epoch> <frame> <total> <pot> <last>` the skater's score at a sim
// frame's pad read when it changed (round TWIN6); `D <epoch> <frame> <script> <object> <stream> <limit> <result>` a draw and its consumer. Ours adds
// `N <checksum> <name>` the first time a checksum it can name is written.
namespace devtools::twin {

// The extension (the loop held while THUG1 catches up or at an epoch's barrier) and the input source (last: the pad
// published, or a replay's put in).
ext::Extension& extension();

// (round TWINSPOT) A ported career's skater layer begun in free skate (ported_career::begin_skater_layer: its game's
// skater scripts, tricks, roster; `source_levels`: its levels in their source form too) and the roster's skater
// `skater` (a master_skater_list name) chosen - the twin's -twin-career / -twin-skater start, and the automation
// channel's `skater` (an original game's skater in ours: tools/game/twin_spots.ts). In the front end, before the level
// starts. False with `*why` when either step didn't take (the next not tried).
bool choose_career_skater(const std::string& career, const std::string& skater, bool source_levels, std::string* why);
input::Source& input_source();

} // namespace devtools::twin
