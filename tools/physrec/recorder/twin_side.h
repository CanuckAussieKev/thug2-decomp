#pragma once

// The twin session's original-game side (tools/physrec/README.md "Twin sessions"): inside the original game (THUG1's
// THUGPM.exe, THPS4.exe or THPS3.exe), loaded by physrec_inject with the recorder. One layer for every game (round
// TWINTH4): it takes the host's pad (our game, src/devtools/twin.h) frame for frame through the shared memory of
// src/devtools/twin_channel.h - the lockstep, the barrier, the epochs, the start gate -, seeds the random streams as the
// host does (keyed per consumer) and writes the trace in the host's format (E / F / K / S / C / D / T lines). What
// differs per game - its addresses, its skater's layout, its K line's diagnostics - is a Profile (twin_thug1.cpp,
// twin_thps.cpp). physrec_hook.cpp calls it from its per-game hooks.

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace twin_side {

using LogFn = void (*)(const char* format, ...);
using PumpFn = void(__cdecl*)();

// A random stream's three words (the games' Rnd: value = mul x value + add, then mul and add moved on - the same
// algorithm and seed words in THPS3, THPS4, THUG1 and THUG2).
struct Stream {
    uintptr_t add;
    uintptr_t mul;
    uintptr_t value;
};

struct Vec3 {
    float x, y, z;
};
// The skater as the F line writes it: position, velocity (units a second), facing (the matrix's forward row).
struct SkaterView {
    Vec3 pos{};
    Vec3 vel{};
    Vec3 fwd{};
};

// (round TWINSPOT) The spot pictures (twin_spots.h): what a game needs for them - the skater's fields a spot writes,
// the drawn camera, the world's hold, the HUD. A profile missing one can't take spots: the spot run refuses, naming
// the missing piece (twin_spots.cpp missing_piece).
struct SpotCamera {
    Vec3 pos{};   // where the drawn view is from
    Vec3 fwd{};   // the way it looks (unit)
    Vec3 up{};    // its up (unit)
    float tan_x = 0.0F; // tan(half the horizontal field of view) as drawn
    float tan_y = 0.0F; // tan(half the vertical one)
};
struct SpotSkater {
    // offsets in the skater object (0: the game has none known): position, the last frame's position, the physics
    // matrix's rows (right, up, at - 16 bytes apart), the display matrix's, the velocity, the physics state and the
    // byte that skips its update
    uint32_t pos = 0;
    uint32_t old_pos = 0;
    uint32_t mat = 0;
    uint32_t disp_mat = 0;
    uint32_t vel = 0;
    uint32_t state = 0;
    uint32_t paused = 0;
    int32_t ground_state = 0; // the state's value while on the ground
};
struct Spots {
    SpotSkater skater;
    bool (*camera)(SpotCamera* out) = nullptr;        // the camera drawn last (false: none yet)
    bool (*put_camera)(const SpotCamera& c) = nullptr; // the drawn camera put at a spot's own (null: can't)
    bool (*freeze)(bool on) = nullptr;                // the whole world held / let go (the game's pause, no menu)
    bool (*hud)(bool shown) = nullptr;                // the HUD shown / hidden
    std::string (*display)() = nullptr;               // the game's own gamma / brightness settings, as text
    std::string moving;                               // what the hold doesn't stop (said in the run's record)
    // The game's objects now (id - its node's checksum, the same in ours - and position): kept with each picture, so
    // ours can hold its objects there (null: none recorded)
    std::vector<std::pair<uint32_t, Vec3>> (*objects)() = nullptr;
};

// (round TWINTH22) A career's progress (twin_channel.h Side::progress): `kind` kProgressGoals (goal points, the total
// earned, `words` the ids of the goals won) or kProgressWords (`words` the career's bit words in that order).
struct CareerProgress {
    uint32_t kind = 0;
    int32_t goal_points = 0;
    int32_t total_goal_points = 0;
    std::vector<uint32_t> words;
};

// What the shared layer needs from a game.
struct Profile {
    const char* game = "";          // the trace's game= and the log's name ("THUG1", "THPS4", "THPS3")
    std::array<Stream, 2> streams{}; // the first and the second random stream
    std::array<uintptr_t, 2> rnd{};  // Rnd / Rnd2 (cdecl int (int limit)): replaced (a JMP over their first bytes)
    std::array<std::array<uint8_t, 5>, 2> rnd_head{}; // their first bytes as the exe has them (checked first)
    // A spread draw (float (float range)) that steps the first stream inline instead of calling Rnd - replaced by
    // `spread_impl` (the game's own x87 steps after the keyed draw); 0: none (the game's spread calls Rnd).
    uintptr_t spread = 0;
    std::array<uint8_t, 5> spread_head{};
    const void* spread_impl = nullptr;
    // (round TWINTH28) The streams' seed (cdecl void (uint32 value): both streams' add / mul / value set) - replaced by
    // the shared layer's (the same stores), which also starts every keyed consumer again: the game's reseed (THPS3's run
    // start, ReplayInit -> 0x00408490) puts each consumer back to its epoch seed, as ours' maths::seed_random; 0: none.
    uintptr_t seed = 0;
    std::array<uint8_t, 5> seed_head{};
    uintptr_t checksum = 0;          // cdecl uint32 (const char*): a name's checksum
    uint32_t (*level)() = nullptr;   // the level's checksum (its load script's; 0: none)
    // The running script: the global the script update sets while a script runs (0: the side tracks it itself through
    // script_running), its name (a called script's while it runs) and its object at these offsets of the script.
    uintptr_t running_script = 0;
    uint32_t script_name = 0;
    uint32_t script_object = 0;
    uint32_t object_id = 0x14;       // an object's id
    // The script start (thiscall (script, name, [code,] params, object)): every start goes through it - S lines.
    uintptr_t set_script = 0;
    int set_script_args = 4;         // 4: (name, code, params, object); 3: (name, params, object)
    bool params_readable = true;     // a script structure is THUG1's {first component} / {type, name +4, value +8, next +0xC}
    void (*skater_view)(uintptr_t skater, SkaterView* out) = nullptr;
    bool (*vblanks)(uint64_t* out) = nullptr; // the ms clock's vblank count (published at the barrier: ours aligns to it)
    int (*clock_ms)() = nullptr;     // the ms clock the button times read (the F line's ms=)
    bool (*global_flags)(std::array<uint32_t, 16>* out) = nullptr; // the profile's global flags (copied into ours)
    // (round TWINTH5) the skater's stats (put on ours' skater at frame 0): how many written (0: none published)
    int (*stats)(uintptr_t skater, std::array<float, 16>* out) = nullptr;
    bool (*score)(uintptr_t skater, std::array<int32_t, 3>* out) = nullptr; // total, pot, last landed (T lines)
    // (round TWINTH22) the career's progress (published at the barrier: with --career ours plays it - false: none)
    bool (*career_progress)(CareerProgress* out) = nullptr;
    // (round TWINTH22) The script whose start ends the game's run (0: none) - THPS3's EndRunScript, its levels' once_on_exit
    // (levels.qb master_level_list), which a career's timed run starts at 2:00 and whose EndGame then waits for X: the
    // twin's session ends there (twin_side.cpp end_at_run_end), so no prompt waits on a pad nobody presses.
    uint32_t run_end_script = 0;
    std::string (*physics_line)(uintptr_t skater) = nullptr; // the K line's fields (after "K <epoch> <frame>")
    bool (*install_extras)(const std::string& calls) = nullptr; // the game's own hooks (diagnostics), after the shared ones
    // (round TWINTH7) Where the game keeps a registered script command's function, by the name's checksum (0: not
    // registered) - for a game whose symbols don't keep the whole checksum beside the function (THPS3). Null: found by
    // the search of the process's memory (twin_side.cpp wrap_registered_commands).
    uintptr_t (*command_slot)(uint32_t name) = nullptr;
    // (round TWINTH12) The game's objects for the O lines ([twin] objects=1: `O <epoch> <frame> <id> <x> <y> <z>`, the
    // position's float bits, in the object list's order - ours' -twin-objects lines, written at the same point of the
    // frame, after the K line): each object of the list with its id (object_id) and position. Null: no O lines.
    void (*object_lines)() = nullptr;
    Spots spots; // (round TWINSPOT) the spot pictures' pieces (none: the game takes no spots)
};

// The [twin] section of the recorder's ini (on=1 to take part): the shared memory opened, the trace started, the hooks
// the twin needs put in (the random functions, the script start, the script commands' table - before the game
// registers its commands where the DLL is loaded at the entry point). False: off or not installed (logged).
bool install(const Profile& profile, const std::string& ini_path, const std::string& out_dir, LogFn log);
bool on();

// Port 0's control bytes (sio's PS2 format, 0x15 bytes: 2 / 3 the buttons, a bit clear while down; 4 / 5 the right
// stick, 6 / 7 the left; 8..19 pressures; 20 the extra buttons) after the game's own read - each pass: this side's own
// devices published (its window focused), the pass's sim-frame decision, the barrier, the host's pad put in (true: the
// bytes were replaced), the random streams seeded, the frame's trace lines.
bool pad_polled(uint8_t* data);
// The start gate: whether the skater's update of this pass may run (false until the pass was let through - both games
// loaded, at the barrier, the host's pad in); and the control bytes' neutral state before a device read that may leave
// them as they were (the merged pad isn't read back as this side's own).
bool skater_may_update();
void neutralize(uint8_t* data);
// The local skater is about to update (not paused) - counted even when the gate refuses it.
void skater_updating(uintptr_t skater);
// An object's update begins (true) / ends (false): the object drawing when no script runs (keyed streams).
void object_update(uintptr_t object, bool begins);
// A script's update begins / ends (Profile::running_script 0: the side's own running script).
void script_running(uintptr_t script, bool begins);
// The main loop's pass ended.
void pass_end();
// While the game is held waiting: its window's messages (the game's pump; none set: a plain PeekMessage loop).
void set_pump(PumpFn pump);
// The process ends on its own (its window closed, the game quit): the trace ended with a "# ended" line and this side
// marked ended, so the host ends its session at the same frame instead of playing on alone.
void process_ends();

// (round TWINSPOT) for the spot pictures (twin_spots.cpp): this game's window's client area as it shows now, written as
// a PNG at once (false: no window or not written); the window's client area kept at `rect` (x, y, w, h; w 0: left
// where it is), behind the others when `behind`.
bool capture_png_now(const std::string& path);
void keep_window_at(const std::array<int, 4>& rect, bool behind);

// --- for the per-game modules ---
void log(const char* format, ...);
bool read_bytes(uintptr_t address, void* out, size_t bytes);
template <class T>
T read(uintptr_t address, T fallback = T{})
{
    T value = fallback;
    read_bytes(address, &value, sizeof(T));
    return value;
}
bool write_code(uintptr_t at, const void* bytes, size_t count);
int redirect_calls(uintptr_t target, const void* to, const char* what); // every CALL rel32 of target
bool redirect_call_at(uintptr_t at, uintptr_t target, const void* to, const char* what);
bool jump_from(uintptr_t at, const uint8_t* expected, size_t count, const void* to, const char* what);
uint32_t checksum(const char* name);
bool tracing();
void trace_line(const std::string& line);
std::string stamp(char kind); // "<kind> <epoch> <frame>"
void append_struct(std::string& out, uintptr_t structure, int depth);
std::string bits_text(uintptr_t at, int count);
std::string vec_text(uintptr_t at);

} // namespace twin_side

// The spread's keyed sample (0 .. 9999 from the first stream, noted as a D line), for the games' spread replacements
// (naked x87 code calls it: a plain C name).
extern "C" int __cdecl twin_side_spread_sample();
