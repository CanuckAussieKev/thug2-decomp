#pragma once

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
//
// The trace's lines (both games): `E <epoch> <seq> synced|alone level=<crc>` an epoch's start; `F <epoch> <frame> x y z
// <buttons> <draws0> <draws1>` each sim frame (the skater's position at the pad read, the pad's buttons, the frame
// before's draws from each stream); `S <epoch> <frame> <script> <object id> {params}` a script started; `C <epoch>
// <frame> <command> {params}` a traced script command; `D <epoch> <frame> <script> <object> <stream> <limit> <result>` a draw and its consumer. Ours adds
// `N <checksum> <name>` the first time a checksum it can name is written.
namespace devtools::twin {

// The extension (the loop held while THUG1 catches up or at an epoch's barrier) and the input source (last: the pad
// published, or a replay's put in).
ext::Extension& extension();
input::Source& input_source();

} // namespace devtools::twin
