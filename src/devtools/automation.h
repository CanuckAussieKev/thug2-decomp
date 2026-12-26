#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace frontend {
class UiWidget;
}
namespace input {
class Source;
}
namespace modules {
struct FrontEnd;
}
namespace script {
class Struct;
}

// NOT ORIGINAL - the test-automation channel (ours, added at the user's request; not the game's and not PartyMod's):
// tests drive the menus by commands instead of posted key presses, and read where the game is from a status file.
//
// thug2-decomp.ini [features] automation=1 turns it on (default 0: off - the main install never has it on;
// tools/game/make_workspace.ps1 turns it on in the workspaces). While it's on, once a frame (the front end's input
// logic, also paused and in a level) the game looks at <game folder>\thug2-decomp-commands.txt (its size and time
// first) and runs the lines added since, in order; each command and its result go to the log and to
// <game folder>\thug2-decomp-status.json (rewritten when something in it changes, readable while the game runs).
// A command file written more than 10 s before the game started (a last run's) is ignored; tools delete it before
// and after a run and may write commands just before starting the game. If the file gets shorter (rewritten), it's read from the
// start again.
//
// Commands, one a line (keywords in any case; `#` starts a comment; an <id> is a name - its checksum - or 0x<hex>):
//   run <script> [name=value | flag]...   spawn a script; values: 12, 1.5, "text", or a name (a checksum)
//   choose <id> [seconds]                 the menu item <id>: its menu's selection moved there by pad_up / pad_down
//                                         (or pad_left / pad_right) as the pad does, then pad_choose - waits (default
//                                         10 s) for the item to exist and its menu to take pad events; an element not
//                                         in a menu gets pad_choose itself
//   focus <id> [seconds]                  the same without pad_choose (an element not in a menu: a focus event)
//   press <button> [frames]               a pad button held through our input layer (Sio, port 0) for `frames`
//                                         frames (default 3), then up for 3: up down left right x (cross, choose,
//                                         enter, a) circle (back, esc, b) square triangle (y) start (pause) select
//                                         l1 r1 l2 r2 l3 r3
//   hold <button> [frames]                the same button held for `frames` (1-3600) without waiting: the next
//                                         commands (capture, trace...) run while it's down; holds of different
//                                         buttons are held together (both triggers, up and a jump)
//   wait <frames>
//   goal <name>                           NOT ORIGINAL (round T4GOALS3) - the goal <name> of the level now started as
//                                         its giver starts it when the skater takes its offer: the giver's accept
//                                         script (goal_accept_trigger - in a career with a script_prefix the career's
//                                         own, THPS4's thps4_goal_accept_trigger: ported_career::hook_script) run
//                                         with the goal's params, goal_id=<name> and force_start (what both games'
//                                         accept scripts take to start a goal without the talk prompt's checks). A
//                                         locked goal is unlocked first (said in the result). In a level only, no
//                                         goal of that name an error; the goal's intro plays as the giver's does
//   bail [script]                         NOT ORIGINAL (round T4GOALS4) - the local skater bails: its script goes to
//                                         <script> (default DoingTrickBail - the bail both THUG2's and THPS4's Land
//                                         take for a trick not finished; in a career with a script_prefix the
//                                         career's own: ported_career::hook_script), as MakeSkaterGoto does. In a
//                                         level only
//   waitfor <condition> [seconds]         until the condition holds (default 90 s; then an error):
//                                         ready (the main menu up, taking pad events for a second: chosen away at
//                                         once, the next menu came up under a loading logo that stayed), frontend (the front end's
//                                         level loaded - SKATE NOW skates there too), ingame (a level other than the
//                                         front end, with the skater, not paused), level <name> (the skate module's
//                                         level is Load_<name>, with the skater, its loading screen down and its first
//                                         frames shown - after a `level`, a load begun since: the same level asked for
//                                         again too) - those two for a second in a row,
//                                         past the level's first frames -, menu <id> (the element exists), focus <id>
//                                         (the element is focused, or a focused menu's selected item)
//   level <name>                          free skate in a level, as -level (game/front_end/start_level.h)
//   teleport <x> <y> <z> [heading]        the local skater put there STANDING (walking, no momentum), on the ground
//                                         below; heading in degrees (0 = +z, 90 = +x, as the screenshot sidecar);
//                                         none: the way it faced (game/rider/test_view.h). In a level only.
//                                         `board` last: on its board; `on <object>` last: x y z relative to that
//                                         object's position (a spot on a moving object, e.g. a float on its path)
//   camera <x> <y> <z> <dx> <dy> <dz> [<vx> <vy> <vz>]
//                                         viewport 0's camera held at that position looking along (dx, dy, dz) every
//                                         frame (comparable frames), moved by (vx, vy, vz) a game frame if given (a
//                                         slow exact move: z-fighting shows); `camera off` lets it go.
//                                         (round TWINSPOT) last `fov <degrees>`: the horizontal field of view drawn,
//                                         at the view's aspect; `up <x> <y> <z>`: the camera's up (its roll) - another
//                                         game's camera matched (tools/game/twin_spots.ts)
//   skater <career> <name>                (round TWINSPOT) in the front end, before `level`: that ported career's
//                                         skater layer in free skate (its levels in their free-skate form) and its
//                                         roster's skater <name> - an original game's skater in ours (devtools/twin.h
//                                         choose_career_skater)
//   still <frames>                        (round TWINSPOT) the local skater held where it is now for that many game
//                                         frames (0: let go) - its position put back and its velocity zeroed each
//                                         frame while its own update runs (it settles into its idle); done at once
//   still_object <id> <x> <y> <z>         (round TWINSPOT) with a `still` on: that moving object (its id a node's
//                                         checksum, decimal) put back there every frame while the hold lasts
//   objects                               (round TWINSPOT) the result: the moving objects (a motion or rigid body
//                                         component) - `<id> <x> <y> <z>` separated by `;`
//   where                                 (round TWINSPOT) the result: the local skater's position, heading and at
//                                         row, viewport 0's camera as last drawn (position, direction, up, the field
//                                         of view drawn) and the build's commit (test_view::where_text)
//   capture <frames> [folder]             the next <frames> rendered frames (1-600), every one, as frame_0001.png ...
//                                         in the screenshot folder's <folder> (default series_<time>), with one
//                                         series.txt (devtools/screenshot.h start_series); done once all are written.
//   capture <frames> [folder] afterload   the same from the first frame drawn after the next loading screen of a level
//                                         (not the front end's) is taken down - its first frame (`capture 61 x
//                                         afterload` while -level loads it); done at once (armed) - the series is
//                                         written while the next commands run; the log's "screenshot: series - ok"
//                                         line says when
//   clip start | stop                     the clip recorder started / stopped as its key does (devtools/clip.h);
//                                         done at once - the clip is written while the next commands run (the log's
//                                         "clip: saved" line says when)
//   trace <frames>                        the local skater traced for the next <frames> game frames (1-36000) into
//                                         thug2-decomp-trace.txt (rewritten): a line a frame - frame, position,
//                                         velocity, the up row's y, the SkaterState state (0 ground, 1 air, 2 wall,
//                                         3 lip, 4 rail, 5 wallplant) and physics (0 skating, 1 walking), bailing,
//                                         doing a trick, the score's combo so far, multiplier and +0x20, the last
//                                         ground face's flags and collision object; a `teleport` while it runs
//                                         adds a "# teleport ..." line (tools/game/trace_summary.ts). Done at
//                                         once: the trace runs on under the next commands (`press up 120`...); a
//                                         new trace replaces a running one. `trace <frames> objects` also writes
//                                         thug2-decomp-trace-objects.txt: each frame a line for every object with
//                                         a motion or rigid body component (kind m / r / b), in the object list's
//                                         order - frame, id, position, velocity, the matrix's at row
//   fe select <screen>/<item> [seconds]   the new front end (frontend/new_frontend.h, [features] new_frontend=1):
//                                         waits (default 10 s) for its screen <screen> to be shown and still, then
//                                         selects and chooses <item> - a list's item id (career, freeskate, story,
//                                         continue, cas, resume ...), a level's load script or name, an option's
//                                         [section.]key or game_options, tab:<game> / group:<group>; screens main,
//                                         career, story, classic, difficulty, confirm, create, online, options, levels,
//                                         pause, pausegoals. fe focus <screen>/<item>: selects only. fe back, fe press
//                                         <up|down|left|right|confirm|back|resume|prevtab|nexttab>. Online's Play
//                                         online is refused. `waitfor fe <screen> [seconds]`: until that screen is
//                                         shown and still.
//   rtprobe <x> <y> <z> <dx> <dy> <dz> [max]
//                                         one ray traced through the ray-traced scene's last TLAS (renderer=vulkan,
//                                         [Graphics] ray_tracing=1; gpu_vulkan/vulkan_rt_scene.h): from (x, y, z) along
//                                         (dx, dy, dz) up to `max` (default 100000) - the result "hit <distance>
//                                         instance <i> mesh <id> material <id> primitive <p> point <x y z>", "miss", or
//                                         "no scene" (no ray tracing, or no frame built yet)
//   colprobe <x> <y> <z> <dx> <dy> <dz> [max]
//                                         the same ray through the game's own collision (a collision feeler, movable
//                                         objects included): "hit <distance> point <x y z> normal <x y z> face <f>
//                                         object <checksum>" or "miss". In a level only.
//   host_lan [<level> [<mode>]]           host a LAN game, as -host-lan (game/online/lan_test.h): the menus' host path
//                                         without the menus, LAN mode, nothing reported to GameSpy; the main menu up
//   join_lan [<address[:port]>]           join the LAN game at that address (default 127.0.0.1:5153; only a loopback,
//                                         private or link-local one - anything else is refused)
//   lan_chat <text>                       a chat line to the other players (in a LAN game only)
//   lan_level <level> [edited | <key>]    the level change the host options ask for (in a LAN game only); edited / a
//                                         copy key in hex: the level editor's copy, as the level select picks it
//   waitfor lan [seconds]                 until the LAN game is up (the host serving / the client joined, the skater there)
//   waitfor lanplayers <n> [seconds]      until the LAN game has at least n players
//   (the LAN commands are the only ones that run in a network game besides wait / waitfor / echo / quit - and only in
//   a LAN one; every other command stays refused while a game is online or a network one)
//   echo <text>                           logged and shown as the result (a marker for tools)
//   console <line>                        the developer console's command (console.h), its output logged and the result
//   screenshot                            a picture as the screenshot key takes it (devtools/screenshot.h: the picture
//                                         and its sidecar written on a worker thread; the log's "screenshot: saved" line)
//   screenshot <path>                     (round TWINSPOT) the frame as presented, as a PNG at <path> (its folder made), no
//                                         sidecar, no cursor mark; refused while another picture is being written
//   quit                                  the game closes (as its window's close button)
//   crash <kind>                          a deliberate fault, to check the crash handling (platform/crash.h): access, rtc,
//                                         crterror, invalidparam, purecall, abort, overrun (the game's /GS box),
//                                         crtbox (the game's CRT message box) - each logged, then the game ends
//                                         without a dialog -, fastfail (ends at once, nothing logged), hang (the
//                                         main thread stops: tools' not-responding check). Only here: the channel
//                                         is on in the workspaces only.
// A failure (a parse error, a refusal, a timeout, an element that never came) ends the batch: the lines after it
// are skipped (counted as done, logged).
//
// Status file (JSON, one object): frames, ready (the main menu has been up), main_menu (it's up now), where
// ("starting", "front_end", "level"), paused, live_paused, loading (a loading screen is up - choose and press wait for it to go,
// at most 5 s), level (the skate module's level without Load_: Mainmenu, BO...; 0x<hex> if not known), game_mode,
// focus (the focused elements' ids), selected (the focused menus' selected items), lines_read, lines_done, queued,
// current (the command running), last (the last command finished), result ("ok", "error: ...", "refused: ...",
// or the echo's text), errors, refusals. Ids show as names when the name is known (the game's menu ids, game
// modes, levels, names used in commands; tools/game/make_automation_tables.ts), else 0x<hex>.
//
// Command line: -run <script> (or --run <script>, --run=<script>) runs that script once the main menu is up (with
// or without [features] automation; the same safety rules).
//
// Safety (hard rules - tests never go online):
// - nothing online: `run` refuses the scripts of the game's network / online script files and every script, and
//   every parameter value, whose name has an online word between underscores (net, online, internet, lobby,
//   login, logon, buddy, homie, gamespy, network, server, join, host, lan) or internet / lobby / gamespy / network /
//   login anywhere; `choose` / `focus` refuse those ids and any
//   item whose event handlers (or its menus' pad_choose / pad_start handlers) name such a script anywhere in their
//   parameters (MULTIPLAYER, Network / Online Play, the skate shop's net Ready...); `press` of a button that isn't a
//   direction refuses while a focused item is such an item. (Tables: automation_tables.inc, generated from the
//   game's scripts.)
// - while the game is online, in a network game or in a network game mode, every command but wait / echo / quit
//   is refused.
// - a refusal is logged ("automation: REFUSED ...") and ends the batch.
// - keys and controllers keep working as ever: commands only add to them.
namespace frontend::automation {

// [features] automation (read once).
bool& is_switched_on();
// Once a frame from the front end's input logic (its extension): the command file, the running command, the
// status file; and the -run script.
void tick_frame(modules::FrontEnd* front_end);
// A loop whose simulation is held (the demo viewer paused - engine/ext/extension.h LoopPace): the command file read and
// the commands at its head that don't need the game to run - `console`, `echo`, `screenshot` and `wait <frames>` (held
// frames drawn) - run; the others wait for a frame that runs. The status file written.
void held_tick();
// The buttons a `press` holds, added to port 0's PS2-format control data (its input source's poll, after the
// keyboard's and the controller's, before the bits are inverted: a set bit is a button down).
void add_pad_buttons(int port, std::span<uint8_t> data);
// The channel's input source (engine/pad_input/input_source.h; app/ adds it after SDL's): add_pad_buttons for each
// port's poll.
input::Source& input_source();

// --- the pieces (pure) ------------------------------------------------------------------------------------------

enum class Op : uint8_t {
    kRun,
    kChoose,
    kFocus,
    kPress,
    kHold,
    kStall,
    kWaitFor,
    kStageMap,
    kEcho,
    kConsole,
    kQuit,
    kScreenshot,
    kClip,
    kJumpTo,
    kViewCam,
    kCapture,
    kLogTricks,
    kCrash,
    kTrace,
    kFrontend,
    kRayProbe,      // NOT ORIGINAL (ray tracing, R2): rtprobe
    kCollisionProbe, // colprobe
    kScore,          // NOT ORIGINAL (round C3COMP): score <points>
    kGoal,           // NOT ORIGINAL (round T4GOALS3): goal <name>
    kBail,           // NOT ORIGINAL (round T4GOALS4): bail [script]
    kStick,          // NOT ORIGINAL (round T1GAP5): stick <x> <y> [frames]
    kLan,            // host_lan / join_lan / lan_chat / lan_level (a LAN test - game/online/lan_test.h)
    kWhere,          // NOT ORIGINAL (round TWINSPOT): where - the skater and the drawn camera (test_view::where_text)
    kSkater,         // NOT ORIGINAL (round TWINSPOT): skater <career> <name> - an original game's skater (twin.h)
    kStill,          // NOT ORIGINAL (round TWINSPOT): still <frames> - the skater held where it is (test_view::hold_skater)
    kStillObject,    // NOT ORIGINAL (round TWINSPOT): still_object <id> <x> <y> <z> (test_view::hold_object)
    kObjects         // NOT ORIGINAL (round TWINSPOT): objects - the moving objects' ids and positions
};
enum class Condition : uint8_t { kNone, kReady, kFrontEnd, kInGame, kStageMap, kMenu, kFocus, kNewFrontend, kPathReference, kLan, kLanPlayers };

struct Param {
    enum class Kind : uint8_t { kBitMark, kInteger, kFloat, kChars, kName } kind{};
    std::string name; // "" for a flag (its name is `text`)
    std::string text; // a string's / name's text
    int integer{};
    float real{};
};

struct OrderCode {
    Op op{};
    std::string target;         // run: the script; choose / focus: the id; press: the button; level / echo: the text;
                                // waitfor level / menu / focus: the name; capture: the folder ("" default); camera:
                                // "off" to let it go
    std::vector<Param> params;  // run
    Condition condition{};      // waitfor
    int frames{};               // press / wait / capture; score: the points
    int seconds{};              // choose / focus / waitfor: the timeout
    std::vector<float> numbers; // teleport: x y z [heading]; camera: x y z dx dy dz; rtprobe / colprobe: x y z dx dy dz [max]
    bool after_load{};          // (added by the first frame) capture ... afterload
    std::string relative_to;    // teleport ... on <object>: x y z relative to that object's position ("" none)
};

enum class CommandLineOutcome : uint8_t { kOrderCode, kVacant, kError };
// One line of the command file. Empty: a blank line or a comment.
CommandLineOutcome parse_command(const std::string& line, OrderCode* out, std::string* error);

// A pad button: its bit in the control data's button bytes (2 or 3) and its pressure byte (0: none).
struct Button {
    const char* name;
    uint8_t byte;
    uint8_t bit;
    uint8_t pressure;
};
// By name or alias (any case); null if none.
const Button* find_button(const std::string& name);
// Whether pressing it can choose something (not a direction).
bool button_chooses(const Button& button);

// An online-looking name: one of the online words between underscores, or internet / lobby / gamespy / network /
// login anywhere (any case; tools/game/make_automation_tables.ts has the same rule).
bool name_looks_online(const std::string& name);
// A script `run` refuses: online-looking, or one of the denied scripts.
bool script_denied(const std::string& name);
// A checksum naming a denied script or a denied id.
bool checksum_denied(uint32_t checksum);
// An id `choose` / `focus` refuses (its checksum; `name` too if known, "" if not).
bool id_denied(uint32_t id, const std::string& name);
// Whether a script's parameters name a denied script or id anywhere (names, structures, arrays).
bool params_denied(script::Struct* params);
// Why choosing the element is refused ("" if it isn't): a denied id, its event handlers running or naming a denied
// script, or its menus' (parents') pad_choose / pad_start handlers doing so.
std::string element_refusal(const frontend::UiWidget* element);
// Why the command is refused by its words alone (a script, a parameter, an id), or "" - before any game state.
std::string refusal_by_name(const OrderCode& command);
// The name of a checksum if known (the tables and the names commands used), else 0x<hex>.
std::string get_name_of(uint32_t checksum);
// Why a command that plays is refused now - online, a network game ("" if it isn't) - and whether a loading screen is
// up: as the channel sees them (also the demos' - devtools/demo.h).
std::string online_refusal();
bool loading_now();
// The main menu (the game's main_vmenu) up and taking pad events, in the front end (the status file's main_menu; round
// MENUCAM: where the menu camera's flight may start - devtools/menu_camera_flight.h).
bool main_menu_up();
// A command as text (for the log and the status).
std::string describe(const OrderCode& command);

// The status file's contents.
struct Standing {
    uint32_t frames;
    bool ready, main_menu_, paused, loading;
    bool live_paused; // (paused with the world running - game/front_end/live_pause.h)
    std::string where, level, game_mode_;
    std::vector<std::string> focus, selected;
    int lines_read_, lines_done_, queued;
    std::string current, last, result;
    int errors, refusals;
    std::string frontend; // the new front end's state ("" when off: not written)
    // NOT ORIGINAL (round C3COMP) - the level's goals, a line each (goals::view::read_goal_states: name, active,
    // paused, won, time left, clock), and the competition's state when one is under way ("" none: not written)
    std::vector<std::string> goals;
    std::string competition;
};
std::string status_json(const Standing& status);

} // namespace frontend::automation
