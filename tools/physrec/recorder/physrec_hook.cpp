// physrec_hook.dll - the physics recorder inside THPS3.exe / THPS4.exe (32-bit), loaded by physrec_inject.exe at the
// process's start (tools/physrec/README.md). Nothing is written to the game's folder or its exe: the code is patched
// in memory only, and every patch site's original bytes are checked first (a different exe: nothing is patched).
//
// What it does each frame:
//  - the skater's input step (THPS3 0x00498800, THPS4 0x004B35B0): an input script's buttons put into the handler's
//    control data first (automated runs), then the control data as the step read it kept for the frame's row;
//  - the skater's per-frame update (THPS3 0x004A8620, THPS4 0x004C8ED0): after it, the row - every field of the
//    game's .fields file - and the raw dumps' changed words;
//  - the frame's end (THPS3: the frame timer 0x00409970, tail-called at 0x004F9462; THPS4: its update_frame_length
//    0x00543CA0, called at 0x0042946B): hotkeys, the level started straight from the front end, the 60 Hz lock, the
//    window put on the second monitor and behind, the sound muted.
//
// The 60 Hz lock (lock_60=1, the default): the frame paced to 1/60 s of real time, and the game's frame length set to
// what it is at a steady 60 Hz - THPS3: frame_ms (0x00850FD0) = 16.666666 ms, its initial value (0x00409870), and its
// microsecond clock (0x00409830, the QueryPerformanceCounter read) made to advance exactly 1/60 s a frame, so button
// timings in ms are whole frames as in our game; THPS4: the vblank frame length (0x00B1F310) set to one vblank a
// frame (4 x the 0.25 factor its update uses). Without it each frame's own dt is recorded (`dt`) and the replayer's
// original-dt mode feeds it.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <mmsystem.h>
#include <shlobj.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <string>
#include <vector>

#include "physrec_fields.h"
#include "twin_profiles.h"
#include "twin_side.h"
#include "twin_spots.h"

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "shell32.lib")

namespace {

using physrec::FieldList;
using physrec::FieldType;

// --- options (physrec.ini [physrec], or the file PHYSREC_INI names) ---
struct Options {
    std::string out_dir;
    std::string level;  // a level's load script (load_foun...): started straight from the front end
    std::string record; // "auto": from the level's start (settle_frames after it is up); "hotkey": F9
    std::string script; // an input script (automated runs)
    // (round PHYS21) an input script played through the settle (the same format), from the level's first update: what a
    // career's level needs pressed before the skater is put in (THPS3's goals screen) - counted in skater updates since
    // the level came up, not started again at the skater's placement; neutral after its end
    std::string settle_script;
    std::string name; // the run's file name (default: <game>_<level>_<date>_<time>)
    // (round PHYS19) the game type level= starts the level in: freeskate (the default) or career (THPS3 / THPS4: the
    // skate module's game type set to it before the game's own start, as its career menu sets it); a replay's default
    // is the run's own (its header's game_type)
    std::string game_type;
    // (round T1SKATER) THUG1: the skater level= starts with - a master_skater_list name, made the current skater by
    // THUG1's own load_pro_skater (its skater select's: SelectCurrentSkater, then RefreshSkaterModel) before change_level;
    // "" the save's
    std::string skater;
    int settle_frames = 120;
    int tail_frames = 60;
    int start_delay = 240;   // front-end frames before the level is started
    int max_frames = 0;      // (0: none) the run stops after this many
    int level_wait = 0;      // (0: none) frames after the level was started taken as it being up
    bool quit_after = false; // the game closed once the run is saved
    bool lock_60 = true;
    bool raw = true;
    bool mute = true;
    int window_display = 0; // 2: the second monitor, behind every other window
    std::string replay; // (replay=<run.physrec>) the run played again in this game: its level, frame 0's state, its pad
    bool replay_random = true; // replay: the run's random streams put before each update (as our replayer does)
    int replay_start = 0;      // replay: the run's frame the replay starts from (its state put there)
    bool skip_movies = true;   // (round PHYS10) the PlayMovie script command made to return at once: no intro movies
    // (round TWINTH22) THPS3's ShouldRunIntroScript (0x00422AD0) made to return false: no level intro (gameflow.qb
    // GameFlow_Startup's once_on_startup - the career's goals screen and goal cameras) - the twin's --career, whose
    // ours skips the intro too (-twin-skip-intro)
    bool skip_intro = false;
    // (round PHYS15) a write watch: the debug registers armed over the skater update of frames watch_from..watch_to on
    // up to 4 dwords at skater + watch (hex offsets, comma separated); each write logged with its instruction and the
    // return addresses on the stack (physrec.log, "watch:")
    // (round PHYS16) an entry `<p>*<o>` watches the dword at [skater + p] + o (an object the skater points to: the
    // score's `9268*50`); watch_span=1 keeps the registers armed from the watch_from update to the end of the watch_to
    // one - writes made outside the skater update (scripts, the score, other objects) too
    std::string watch;
    int watch_from = 0;
    int watch_to = -1;
    bool watch_span = false;
};

Options g_options;
std::string g_dll_dir;
FILE* g_log = nullptr;

void logf(const char* format, ...)
{
    if (g_log == nullptr) {
        return;
    }
    va_list args;
    va_start(args, format);
    std::vfprintf(g_log, format, args);
    va_end(args);
    std::fputc('\n', g_log);
    std::fflush(g_log);
}

std::string ini_text(const std::string& path, const char* key, const char* fallback)
{
    std::array<char, 1024> value{};
    GetPrivateProfileStringA("physrec", key, fallback, value.data(), static_cast<DWORD>(value.size()), path.c_str());
    return value.data();
}
int ini_int(const std::string& path, const char* key, int fallback)
{
    return static_cast<int>(GetPrivateProfileIntA("physrec", key, fallback, path.c_str()));
}

std::string documents_folder()
{
    std::array<char, MAX_PATH> path{};
    if (SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_PERSONAL, nullptr, 0, path.data()))) {
        return std::string(path.data()) + "\\thug2-physrec";
    }
    return g_dll_dir + "\\recordings";
}

void read_options()
{
    std::array<char, 1024> env{};
    std::string path = GetEnvironmentVariableA("PHYSREC_INI", env.data(), static_cast<DWORD>(env.size())) > 0
                           ? std::string(env.data())
                           : g_dll_dir + "\\physrec.ini";
    Options& o = g_options;
    o.out_dir = ini_text(path, "out_dir", "");
    if (o.out_dir.empty()) {
        o.out_dir = documents_folder();
    }
    o.level = ini_text(path, "level", "");
    o.record = ini_text(path, "record", "auto");
    o.script = ini_text(path, "script", "");
    o.settle_script = ini_text(path, "settle_script", "");
    o.name = ini_text(path, "name", "");
    o.game_type = ini_text(path, "game_type", "");
    o.skater = ini_text(path, "skater", "");
    o.settle_frames = ini_int(path, "settle_frames", o.settle_frames);
    o.tail_frames = ini_int(path, "tail_frames", o.tail_frames);
    o.start_delay = ini_int(path, "start_delay", o.start_delay);
    o.max_frames = ini_int(path, "max_frames", 0);
    o.level_wait = ini_int(path, "level_wait", 0);
    o.quit_after = ini_int(path, "quit_after", 0) != 0;
    o.lock_60 = ini_int(path, "lock_60", 1) != 0;
    o.raw = ini_int(path, "raw", 1) != 0;
    o.mute = ini_int(path, "mute", 1) != 0;
    o.window_display = ini_int(path, "window_display", 0);
    o.replay = ini_text(path, "replay", "");
    o.replay_random = ini_int(path, "replay_random", 1) != 0;
    o.replay_start = ini_int(path, "replay_start", 0);
    o.skip_movies = ini_int(path, "skip_movies", 1) != 0;
    o.skip_intro = ini_int(path, "skip_intro", 0) != 0;
    o.watch = ini_text(path, "watch", "");
    o.watch_from = ini_int(path, "watch_from", 0);
    o.watch_to = ini_int(path, "watch_to", o.watch_from);
    o.watch_span = ini_int(path, "watch_span", 0) != 0;
    SHCreateDirectoryExA(nullptr, o.out_dir.c_str(), nullptr);
    g_log = std::fopen((o.out_dir + "\\physrec_hook.log").c_str(), "a");
    logf("--- physrec_hook loaded, options %s", path.c_str());
}

// --- reading the game's memory without faulting ---
bool read_bytes(uintptr_t address, void* out, size_t bytes)
{
    if (address < 0x10000) {
        return false;
    }
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(address), bytes);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
template <class T>
T read(uintptr_t address, T fallback = T{})
{
    T value = fallback;
    read_bytes(address, &value, sizeof(T));
    return value;
}

// --- patching ---
bool write_code(uintptr_t at, const void* bytes, size_t count)
{
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(at), count, PAGE_EXECUTE_READWRITE, &old)) {
        return false;
    }
    std::memcpy(reinterpret_cast<void*>(at), bytes, count);
    VirtualProtect(reinterpret_cast<void*>(at), count, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), count);
    return true;
}
// A CALL (E8) or JMP (E9) at `site` to `expected`, redirected to `to`.
bool redirect(uintptr_t site, uint8_t opcode, uintptr_t expected, const void* to, const char* what)
{
    uint8_t op = 0;
    int32_t rel = 0;
    if (!read_bytes(site, &op, 1) || !read_bytes(site + 1, &rel, 4) || op != opcode ||
        site + 5 + static_cast<uintptr_t>(rel) != expected) {
        logf("patch refused: %s at 0x%08X isn't %s 0x%08X (another build of the exe?)", what,
             static_cast<unsigned>(site), opcode == 0xE8 ? "CALL" : "JMP", static_cast<unsigned>(expected));
        return false;
    }
    std::array<uint8_t, 5> code{opcode};
    const int32_t new_rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(to) - (site + 5));
    std::memcpy(&code[1], &new_rel, 4);
    return write_code(site, code.data(), code.size());
}
// A JMP to `to` over the first five bytes of the function at `at` (which must be `expected`).
bool replace_function(uintptr_t at, const std::array<uint8_t, 5>& expected, const void* to, const char* what)
{
    std::array<uint8_t, 5> have{};
    if (!read_bytes(at, have.data(), have.size()) || have != expected) {
        logf("patch refused: %s at 0x%08X has other bytes", what, static_cast<unsigned>(at));
        return false;
    }
    std::array<uint8_t, 5> code{0xE9};
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(to) - (at + 5));
    std::memcpy(&code[1], &rel, 4);
    return write_code(at, code.data(), code.size());
}

// --- the game ---
enum class Game : uint8_t { kNone, kThps3, kThps4, kThug2, kThug1 };
Game g_game = Game::kNone;
const char* game_name()
{
    return g_game == Game::kThps3   ? "THPS3"
           : g_game == Game::kThps4 ? "THPS4"
           : g_game == Game::kThug2 ? "THUG2"
           : g_game == Game::kThug1 ? "THUG1"
                                    : "?";
}

// THPS3.exe
constexpr uintptr_t kT3UpdateCall = 0x0049936A, kT3Update = 0x004A8620;
constexpr uintptr_t kT3InputCall = 0x00498F38, kT3Input = 0x00498800;
constexpr uintptr_t kT3TimerJump = 0x004F9462, kT3Timer = 0x00409970;
// (round TWINTH12) The main loop's first task-list walk (0x004C0562: CALL 0x00410D40 on the loop's +0x7C list, every
// iteration of the loop 0x004C04E3 - the logic and display lists after it run only while the window is active, the
// display's render callback 0x004F9410 not at all in some passes): the pass's start, so the end of the one before.
constexpr uintptr_t kT3FirstWalkCall = 0x004C0562, kT3ListWalk = 0x00410D40;
constexpr uintptr_t kT3Clock = 0x00409830; // QueryPerformanceCounter's value (EDX:EAX)
constexpr uintptr_t kT3FrameMs = 0x00850FD0;
constexpr uintptr_t kT3SkateModule = 0x008E1E90;
constexpr uintptr_t kT3Checksum = 0x004110E0; // cdecl (const char*)
constexpr uintptr_t kT3RunScript =
    0x00428240; // cdecl (const char* name, params, 0, 0) - as SetGameState runs InitLevelLoadProcess
constexpr uint32_t kT3GameTypeOffset = 0x148;       // 0x00438B70 (SetGameType)
constexpr uint32_t kT3RequestedLevelOffset = 0x48C; // 0x0043A530 (RequestLevel)
constexpr uint32_t kT3FrameMs60 = 0x41855555;       // 16.666666 - 0x00409870's start value
// THPS4.exe
constexpr uintptr_t kT4UpdateCall = 0x004B3EE1, kT4Update = 0x004C8ED0;
constexpr uintptr_t kT4InputCall = 0x004B3B2D, kT4Input = 0x004B35B0;
constexpr uintptr_t kT4FrameLengthCall = 0x0042946B, kT4FrameLength = 0x00543CA0;
// (round PHYS20) THPS4's vblank count (a u64, with a second u64 counted beside it at +8 - 0x00543AE0 adds 1 to both):
// the main loop (0x00429180) adds one per 1/60 s of the performance counter that passed (0x00429398, a catch-up loop),
// then 0x00543B20 (called at 0x004293DC) notes the frame's count. The ms clock 0x00543E40 is that count x 1000 / 60 -
// the skater's trick and button times read it (0x004B7500, 0x004BC960, 0x004CEA60...). Real time: a frame counted 0
// or 2 now and then (t4c_goal recorded twice: an air spin's start 906 / 907), so a run didn't repeat. lock_60 makes it
// one a frame.
constexpr uintptr_t kT4VblankStepCall = 0x004293DC, kT4VblankStep = 0x00543B20;
constexpr uintptr_t kT4VblankCount = 0x00B1F368;
constexpr uintptr_t kT4VblankLength = 0x00B1F310;
constexpr uintptr_t kT4VblankFactor = 0x00589808; // 0x00543CA0: sum of the 4 frames' vblanks x this
constexpr uintptr_t kT4SkateModule = 0x00AB5B48;
constexpr uintptr_t kT4Checksum = 0x00413EB0;           // cdecl (const char*)
constexpr uintptr_t kT4SetCurrentGameType = 0x004FA6F0; // thiscall (skate) - SetCurrentGameType 0x0050DB80
constexpr uintptr_t kT4ChangeLevel = 0x004FA910;        // thiscall (skate, level) - "Skate::ChangeLevel(%d)"
constexpr uint32_t kT4GameTypeOffset = 0x514;           // 0x004FB320 (SetGameType)
// (round TWINTH4) RunScript (cdecl (name, params, object, bool) - as 0x0047F0B6 runs change_level), a structure's
// AddChecksum by name (thiscall (structure, const char* name, value) - 0x0047F08D) and its clear (thiscall - 0x0047F0C8)
constexpr uintptr_t kT4RunScript = 0x00413420;
constexpr uintptr_t kT4AddChecksum = 0x00416BA0;
constexpr uintptr_t kT4ClearStruct = 0x004159E0;
// THUG2 (the reference build: the exe our decompilation is named after - started with physrec_inject --at-entry, as its
// window and device are made before its main loop)
constexpr uintptr_t kT2UpdateSlot = 0x0064B968, kT2Update = 0x004F8C40; // the adjust-physics component's vtable: its update
// the core physics component's vtable (0x0064BC48) slot 1: its update - the random streams are noted at its start, before
// the frame's balance shake draws from stream 1 (round PHYS10: at the adjust-physics update they were already past it)
constexpr uintptr_t kT2CoreUpdateSlot = 0x0064BC4C, kT2CoreUpdate = 0x00510830;
// the Walk component's vtable (0x0064C75C) slot 1: its update - a walking skater's frame (its core physics and adjust
// physics suspended): the streams noted at its start and the row taken at its end when they didn't run that frame
constexpr uintptr_t kT2WalkUpdateSlot = 0x0064C760, kT2WalkUpdate = 0x0052D4B0;
// (round PHYS11) the skater's camera object (skatercam0 / skatercam1 by its viewport): thiscall (the skater object) ->
// the object - the base "camera" of the field lists
constexpr uintptr_t kT2SkaterCamera = 0x00580880;
constexpr uintptr_t kT2PullJump = 0x005BDCE0, kT2Pull = 0x005BD200;     // the device's step 0x005BDCC0 -> its pad read
constexpr uintptr_t kT2RefreshCall = 0x0044F14E, kT2Refresh = 0x005BE700; // the main loop's pass: one vblank counted
constexpr uintptr_t kT2Checksum = 0x00401B90;   // cdecl (const char*)
constexpr uintptr_t kT2NewStruct = 0x00409030;  // cdecl () -> a script structure
constexpr uintptr_t kT2DeleteStruct = 0x00409070; // cdecl (structure) - its components cleared first:
constexpr uintptr_t kT2ClearStruct = 0x00477090;  // thiscall (structure)
constexpr uintptr_t kT2AddChecksum = 0x00477D40; // thiscall (structure, name, value)
constexpr uintptr_t kT2RunScript = 0x004758F0;   // cdecl (const char* name, params, object, bool)
constexpr uintptr_t kT2SpawnScript = 0x00475670; // cdecl (const char* name, params, callback, its params, node, id, 4 bools)
constexpr uintptr_t kT2AppActive = 0x007CCBE4;   // the window proc's "active" byte (0x004E16B0): the main loop waits while clear
constexpr uintptr_t kT2Window = 0x007D6A28;      // the game's window
constexpr uint32_t kT2ControlData = 0x1C, kT2PortNumber = 0x0C, kT2Usable = 0x14, kT2Connected = 0xE0, kT2HeldDown = 0xEC;
// (round T1TWIN) THUG1: THUGPM.exe - the PartyMod build of THUG.exe (PartyMod's patcher makes it; partymod.dll, loaded by
// its WinMain, makes the window with SDL, pumps its messages and reads the pad). Started with physrec_inject --at-entry
// (the twin's command table hooks go in before the game registers its commands). Its main loop 0x004218F0 paces itself
// at 60 a second (QueryPerformanceCounter) and counts one vblank a pass (0x00582A00): its frames are 1/60 s whatever the
// time - no lock needed (lock_60 does nothing more). The port's layout is THUG2's (the kT2 offsets above).
constexpr uintptr_t kT1Pull = 0x00581A20;                         // the port's per-frame step (PartyMod's poll jumps from it)
constexpr std::array<uintptr_t, 2> kT1PullCalls = {0x00582267, 0x00581FD9}; // the device updates' calls of it
constexpr uintptr_t kT1PassEndCall = 0x00421BDB, kT1PassEnd = 0x00582AD0; // the loop's last call (the frame length)
constexpr uintptr_t kT1PumpCall = 0x004219A8, kT1Pump = 0x005C30E0;       // the loop's message pump (PartyMod's SDL one)
constexpr uintptr_t kT1AppActive = 0x00768FA9; // the "active" byte: the loop sleeps while it is clear (PartyMod clears it unfocused)
constexpr uintptr_t kT1ObjectUpdate = 0x0041BBA0; // a composite object's update (fastcall object): its script, then its components
constexpr uint32_t kT1ObjectFlags = 0xF4;          // (bit 0: paused - the update returns at once)
constexpr uint32_t kT1ObjectId = 0x14;
constexpr uintptr_t kT1ObjectManager = 0x007078A4; // the composite object manager
constexpr uintptr_t kT1SkateModule = 0x0076A788;
constexpr uint32_t kT1GameTypeOffset = 0x74, kT1LevelOffset = 0x398;
constexpr uintptr_t kT1Checksum = 0x00401920;         // cdecl (const char*)
constexpr uintptr_t kT1SetCurrentGameType = 0x004F7FB0; // fastcall (skate): "Changing Game Mode"
constexpr uintptr_t kT1Alloc = 0x00408960;            // cdecl (size): the script heap's
constexpr uintptr_t kT1AddChecksum = 0x004124A0;      // thiscall (structure, const char* name, value)
constexpr uintptr_t kT1ClearStruct = 0x00411820;      // thiscall (structure)
constexpr uintptr_t kT1Free = 0x004089A0;             // cdecl (pointer)
constexpr uintptr_t kT1RunScript = 0x0040FE50;        // cdecl (const char* name, params, object, bool)

using UpdateFn = void(__fastcall*)(void* skater);
using T3InputFn = uint32_t(__fastcall*)(void* skater, void* edx, int mode, void* handler);
using T4InputFn = uint32_t(__fastcall*)(void* skater, void* edx, void* handler);
using VoidFn = void(__cdecl*)();
using ChecksumFn = uint32_t(__cdecl*)(const char*);
using T3RunScriptFn = void(__cdecl*)(const char*, void*, void*, void*);
using ThisFn = void(__fastcall*)(void* self, void* edx);
using ThisArgFn = void(__fastcall*)(void* self, void* edx, uint32_t arg);

// --- the input script (automated runs) ---
struct ScriptStep {
    int frames = 0;
    uint32_t wire = 0; // PS2 wire order: 0 select, 1 L3, 2 R3, 3 start, 4 up, 5 right, 6 down, 7 left, 8 L2, 9 R2,
                       // 10 L1, 11 R1, 12 triangle, 13 circle, 14 cross, 15 square; THUG2's extra buttons byte (the
                       // control data's +20): 16 black (the PC game's step off the board, SwitchControl_Trigger's Xbox
                       // trigger), 17 white
    uint8_t lx = 0x80, ly = 0x80, rx = 0x80, ry = 0x80;
};
std::vector<ScriptStep> g_script;
int g_script_total = 0;

int wire_bit(const std::string& name)
{
    static const char* const kNames[18] = {"select", "l3",       "r3",     "start", "up",     "right",
                                           "down",   "left",     "l2",     "r2",    "l1",     "r1",
                                           "triangle", "circle", "cross",  "square", "black", "white"};
    for (int i = 0; i < 18; ++i) {
        if (name == kNames[i]) {
            return i;
        }
    }
    return -1;
}

bool load_script_into(const std::string& path, std::vector<ScriptStep>* into, int* total);
bool load_script(const std::string& path) { return load_script_into(path, &g_script, &g_script_total); }
std::vector<ScriptStep> g_settle_script; // (round PHYS21: settle_script)
int g_settle_script_total = 0;
int g_settle_input = 0; // skater updates in the settle so far (never started again)
bool load_script_into(const std::string& path, std::vector<ScriptStep>* into, int* total)
{
    FILE* file = std::fopen(path.c_str(), "r");
    if (file == nullptr) {
        logf("input script %s: can't open", path.c_str());
        return false;
    }
    char line[512];
    int number = 0;
    while (std::fgets(line, sizeof(line), file) != nullptr) {
        ++number;
        std::string text = line;
        const size_t hash = text.find('#');
        if (hash != std::string::npos) {
            text.resize(hash);
        }
        char* context = nullptr;
        std::vector<std::string> words;
        for (char* word = strtok_s(text.data(), " \t\r\n", &context); word != nullptr;
             word = strtok_s(nullptr, " \t\r\n", &context)) {
            words.emplace_back(word);
        }
        if (words.empty()) {
            continue;
        }
        ScriptStep step;
        step.frames = std::atoi(words[0].c_str());
        if (step.frames <= 0) {
            logf("input script line %d: the frame count first - %s", number, line);
            std::fclose(file);
            return false;
        }
        for (size_t i = 1; i < words.size(); ++i) {
            std::string& word = words[i];
            for (char& c : word) {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            const size_t eq = word.find('=');
            if (eq != std::string::npos) {
                const int value = std::atoi(word.c_str() + eq + 1);
                const std::string key = word.substr(0, eq);
                uint8_t* target = key == "lx"   ? &step.lx
                                  : key == "ly" ? &step.ly
                                  : key == "rx" ? &step.rx
                                  : key == "ry" ? &step.ry
                                                : nullptr;
                if (target == nullptr || value < 0 || value > 255) {
                    logf("input script line %d: %s", number, word.c_str());
                    std::fclose(file);
                    return false;
                }
                *target = static_cast<uint8_t>(value);
                continue;
            }
            const int bit = wire_bit(word);
            if (bit < 0) {
                logf("input script line %d: unknown button %s", number, word.c_str());
                std::fclose(file);
                return false;
            }
            step.wire |= 1U << bit;
        }
        into->push_back(step);
        *total += step.frames;
    }
    std::fclose(file);
    logf("input script %s: %zu steps, %d frames", path.c_str(), into->size(), *total);
    return true;
}
const ScriptStep* script_step_in(const std::vector<ScriptStep>& script, int frame)
{
    for (const ScriptStep& step : script) {
        if (frame < step.frames) {
            return &step;
        }
        frame -= step.frames;
    }
    return nullptr;
}
const ScriptStep* script_step_at(int frame) { return script_step_in(g_script, frame); }

// --- replay=<run.physrec>: a recorded run played again in the original ---
// The run's level is started as level= does, frame 0 comes as many updates after the level's start as the run says
// (settle_frames; 120 for a hotkey run), and there the skater is put at the run's frame 0 - position, the last frame's
// position, velocity, the physics and display matrices, state, flip, stance, stats (the columns of kPutColumns). Then
// each frame the run's in.* goes into the pad (an input script of one step a row: step n is the pad of row n), and the
// run's random streams before each update (replay_random=1). The rows are recorded again as <run>.orig-replay.physrec
// beside the run: compare.ts <run> <run>.orig-replay shows how far the original repeats itself.
struct ReplayRun {
    std::string level;
    int settle_frames = -1;
    std::map<std::string, size_t> column;
    std::vector<std::vector<std::string>> rows;
    [[nodiscard]] bool has(const std::string& name) const { return column.count(name) != 0; }
    [[nodiscard]] double value(size_t row, const std::string& name) const
    {
        const auto found = column.find(name);
        if (found == column.end() || row >= rows.size() || found->second >= rows[row].size() ||
            rows[row][found->second].empty()) {
            return NAN;
        }
        return std::strtod(rows[row][found->second].c_str(), nullptr);
    }
};
ReplayRun g_replay;
bool g_replaying = false;
bool g_replay_scripted = false; // replay= with script=: the run's state at replay_start, then the script's pad
size_t g_replay_offset = 0;     // replay_start

std::vector<std::string> split_tabs(const std::string& line)
{
    std::vector<std::string> cells;
    size_t start = 0;
    for (;;) {
        const size_t tab = line.find('\t', start);
        cells.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
        if (tab == std::string::npos) {
            return cells;
        }
        start = tab + 1;
    }
}
std::string header_text(const std::string& header, const char* key)
{
    const std::string form = std::string("\"") + key + "\":\"";
    const size_t at = header.find(form);
    if (at == std::string::npos) {
        return {};
    }
    const size_t start = at + form.size();
    return header.substr(start, header.find('"', start) - start);
}

bool load_replay(const std::string& path)
{
    FILE* in = std::fopen(path.c_str(), "rb");
    if (in == nullptr) {
        logf("replay %s: can't open", path.c_str());
        return false;
    }
    std::string text;
    char buffer[65536];
    size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof(buffer), in)) > 0) {
        text.append(buffer, got);
    }
    std::fclose(in);
    std::vector<std::string> lines;
    for (size_t start = 0; start < text.size();) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(line);
        start = end + 1;
    }
    if (lines.size() < 4 || lines[0].rfind("physrec 1", 0) != 0) {
        logf("replay %s: not a physrec 1 file", path.c_str());
        return false;
    }
    g_replay.level = header_text(lines[1], "level");
    if (g_options.game_type.empty()) {
        g_options.game_type = header_text(lines[1], "game_type"); // (round PHYS19: the run's own game type)
    }
    const size_t settle = lines[1].find("\"settle_frames\":");
    if (settle != std::string::npos) {
        g_replay.settle_frames = std::atoi(lines[1].c_str() + settle + std::strlen("\"settle_frames\":"));
    }
    const std::vector<std::string> columns = split_tabs(lines[2]);
    for (size_t i = 0; i < columns.size(); ++i) {
        g_replay.column[columns[i]] = i;
    }
    for (size_t i = 3; i < lines.size(); ++i) {
        if (!lines[i].empty() && lines[i][0] != '#') {
            g_replay.rows.push_back(split_tabs(lines[i]));
        }
    }
    if (g_replay.level.empty() || g_replay.rows.empty() || !g_replay.has("in.buttons") || !g_replay.has("pos.x")) {
        logf("replay %s: no level, no frames or no in.buttons / pos columns", path.c_str());
        return false;
    }
    // (the pad, a step a row - step n feeds the update that makes row n)
    for (size_t r = 0; r < g_replay.rows.size(); ++r) {
        ScriptStep step;
        step.frames = 1;
        step.wire = static_cast<uint32_t>(g_replay.value(r, "in.buttons"));
        const auto stick = [&](const char* name) {
            const double v = g_replay.value(r, name);
            return static_cast<uint8_t>(std::isnan(v) ? 0x80 : static_cast<int>(v));
        };
        step.lx = stick("in.lx");
        step.ly = stick("in.ly");
        step.rx = stick("in.rx");
        step.ry = stick("in.ry");
        g_script.push_back(step);
    }
    std::string folder = path;
    std::string name = path;
    const size_t slash = path.find_last_of("\\/");
    if (slash != std::string::npos) {
        folder = path.substr(0, slash);
        name = path.substr(slash + 1);
    } else {
        folder = ".";
    }
    if (const size_t dot = name.rfind(".physrec"); dot != std::string::npos) {
        name.resize(dot);
    }
    // (replay_start=k: from the run's frame k - its state put there, its pad from row k on - or with script= that script's
    // pad from there: a new run starting at a spot and state of a recorded one, named name= or <run>.from<k>)
    const int last = static_cast<int>(g_replay.rows.size()) - 1;
    const int start = g_options.replay_start < 0 ? 0 : g_options.replay_start > last ? last : g_options.replay_start;
    g_replay_offset = static_cast<size_t>(start);
    g_script.erase(g_script.begin(), g_script.begin() + start);
    if (!g_options.script.empty()) {
        g_script.clear();
        if (!load_script(g_options.script)) {
            return false;
        }
        g_replay_scripted = true;
        if (g_options.name.empty()) {
            g_options.name = name + ".from" + std::to_string(start);
        }
    } else {
        g_options.name = start > 0 ? name + ".from" + std::to_string(start) + ".orig-replay" : name + ".orig-replay";
        g_options.tail_frames = 0;
    }
    g_script_total = 0;
    for (const ScriptStep& step : g_script) {
        g_script_total += step.frames;
    }
    g_options.level = g_replay.level;
    g_options.record = "auto";
    g_options.out_dir = folder;
    g_options.settle_frames = g_replay.settle_frames >= 0 ? g_replay.settle_frames : 120;
    g_replaying = true;
    logf("replay %s: %zu frames in %s, frame 0 after %d settle updates (the run's: %d), random streams %s", path.c_str(),
         g_replay.rows.size(), g_replay.level.c_str(), g_options.settle_frames, g_replay.settle_frames,
         g_options.replay_random ? "put each frame" : "the game's own");
    return true;
}

// The handler's control data (THPS3 / THPS4 alike - 0x00498800 / 0x004B35B0 read it; the pointer at handler +0x18):
// +0..3 the sticks (the skater reads +0 / +1), +4..+15 a pressure per button in the PS2 pad's pressure order (right,
// left, up, down, triangle, circle, cross, square, L1, R1, L2, R2 - 0x00498800 turns byte i into bit i of the frame's
// buttons, what the skater's button records take: 0x40 up at +0x84D0, 0x80 down at +0x84EC...; found by holding each
// button in turn: the triangle byte (4) turned the skater right), +0x14 a buttons word in the hub's Payload order
// (bit 0 L2, 1 R2, 2 L1, 3 R1, 4 triangle, 5 circle, 6 cross, 7 square, 8 select, 9 L3, 10 R3, 11 start, 12 up,
// 13 right, 14 down, 15 left; 0x00498800 takes 0x100 as select - the camera change).
// (round PHYS22) The words from +0x10 are the device update's (THPS4 0x00428B90 at 0x00428C43..0x00428C7E, THPS3
// 0x004C0F10 at 0x004C1078..): +0x10 the buttons held, +0x14 those pressed this frame (changed & held), +0x18 those
// let go (changed & ~held), +0x1C changed, +0x20 held, +0x24 the frame before's. The front end's menu events
// (THPS4 0x00504410 from 0x005038C3) and the skater's cross / R3 / select presses (0x004B35B0: the movie skip of
// 0x004B34F0) read +0x14 - presses, not held buttons. The recorder took +0x14 for the held word and put the held
// buttons there: every frame a button was held was a press in a scripted run (t4c_goal7: circle held 3 frames - three
// pad_circle events, the goal activated three times).
constexpr size_t kPayloadBytes = 0x30;
constexpr uint32_t kPayloadButtons = 0x10;
constexpr uint32_t kPayloadPressed = 0x14;
constexpr uint32_t kPayloadReleased = 0x18;
constexpr uint32_t kPayloadChanged = 0x1C;
constexpr uint32_t kPayloadCurrent = 0x20;
constexpr uint32_t kPayloadPrevious = 0x24;
// wire bit -> Payload bit
constexpr int kWireToPayload[16] = {8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7};
// wire bit -> pressure byte (-1: none)
constexpr int kWireToPressure[16] = {-1, -1, -1, -1, 6, 4, 7, 5, 14, 15, 12, 13, 8, 9, 10, 11};

uint32_t payload_buttons_from_wire(uint16_t wire)
{
    uint32_t bits = 0;
    for (int i = 0; i < 16; ++i) {
        if ((wire & (1U << i)) != 0U) {
            bits |= 1U << kWireToPayload[i];
        }
    }
    return bits;
}
// The buttons held (PS2 wire order): any button with a pressure, and select / L3 / R3 / start from the word.
uint16_t wire_from_payload(const uint8_t* payload)
{
    uint32_t bits = 0;
    std::memcpy(&bits, payload + kPayloadButtons, 4);
    uint16_t wire = 0;
    for (int i = 0; i < 16; ++i) {
        const bool held =
            kWireToPressure[i] < 0 ? (bits & (1U << kWireToPayload[i])) != 0U : payload[kWireToPressure[i]] != 0;
        if (held) {
            wire = static_cast<uint16_t>(wire | (1U << i));
        }
    }
    return wire;
}

// --- the recording ---
FieldList g_fields;
std::vector<std::string> g_columns;
struct RawDump {
    std::vector<uint32_t> last;
    bool have = false;
};
std::vector<RawDump> g_raw;
FILE* g_out = nullptr;
FILE* g_raw_out = nullptr;
std::string g_run_name;

enum class Phase : uint8_t { kIdle, kWaitLevel, kSettle, kRecording, kTail, kDone };
Phase g_phase = Phase::kIdle;
uint32_t g_input_result = 0; // what the input step returned (THPS3: the frame's buttons, 0x00498800)
// The random streams as the skater's update found them (the replay puts them before its own: the balance's shake draws
// from stream 1) - add, mul, value of stream 1, then of stream 2, as our random_streams() lists them. THPS3: Rnd
// 0x0040E470 (value 0x008590EC, mul 0x008510C8, add 0x008510CC), 0x0040E4C0 (0x008510C4 / 0x008510D0 / 0x008510D4),
// seeded by 0x0040E430; THPS4: 0x00402BF0 (0x005C6920 / 0x005C691C / 0x005C6918), 0x00402C40 (0x005C6914 / 0x005C6910 /
// 0x005C690C), seeded by 0x00402BB0.
constexpr std::array<uintptr_t, 6> kT3Random = {0x008510CC, 0x008510C8, 0x008590EC, 0x008510D4, 0x008510D0, 0x008510C4};
constexpr std::array<uintptr_t, 6> kT4Random = {0x005C6918, 0x005C691C, 0x005C6920, 0x005C690C, 0x005C6910, 0x005C6914};
// THUG2: 0x00403DE0 (add 0x00690FD4, mul 0x00690FD8, value 0x00690FDC), 0x00403E30 (0x00690FC8 / 0x00690FCC /
// 0x00690FD0), seeded by 0x00403DA0
constexpr std::array<uintptr_t, 6> kT2Random = {0x00690FD4, 0x00690FD8, 0x00690FDC, 0x00690FC8, 0x00690FCC, 0x00690FD0};
// THUG1: 0x00403440 (add 0x00698130, mul 0x00698134, value 0x00698138), 0x00403490 (0x00698124 / 0x00698128 / 0x0069812C)
constexpr std::array<uintptr_t, 6> kT1Random = {0x00698130, 0x00698134, 0x00698138, 0x00698124, 0x00698128, 0x0069812C};
std::array<uint32_t, 6> g_random_before{};
int g_updates = 0;
int g_inputs = 0;
void* g_skater = nullptr;
std::array<uint8_t, kPayloadBytes> g_payload{};
uintptr_t g_payload_at = 0; // (round PHYS22) port 0's control data, as the skater's input handler has it
bool g_have_payload = false;
int g_frame = 0; // recorded frames
int g_settle = 0;
int g_tail = 0;
int g_ticks = 0; // frame ends seen
int g_last_update_tick = -1;
int g_fire_tick = -1; // the level started at this tick
int g_skate_seen_tick = -1;
bool g_started_level = false;
double g_time = 0.0;

uintptr_t base_address(const std::string& name, std::map<std::string, uintptr_t>& cache)
{
    const auto found = cache.find(name);
    if (found != cache.end()) {
        return found->second;
    }
    uintptr_t value = 0;
    for (const physrec::Base& base : g_fields.bases) {
        if (base.name == name) {
            const uintptr_t from = base.from.empty() ? 0 : base_address(base.from, cache);
            if (base.from.empty() || from != 0) {
                value = read<uintptr_t>(from + base.offset);
            }
            break;
        }
    }
    cache[name] = value;
    return value;
}

std::string json_escape(const std::string& text)
{
    std::string out;
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            out += ' ';
        } else {
            out += c;
        }
    }
    return out;
}

void append_float(std::string& row, float value)
{
    char text[48];
    std::snprintf(text, sizeof(text), "\t%.9g", static_cast<double>(value));
    row += text;
}

// One field's values onto the row ("" in its columns when its base isn't there).
void append_field(std::string& row, const physrec::Field& field, std::map<std::string, uintptr_t>& bases)
{
    const size_t columns = physrec::columns_of(field).size();
    uintptr_t base = 0;
    if (field.base == "payload") {
        base = g_have_payload ? reinterpret_cast<uintptr_t>(g_payload.data()) : 0;
    } else {
        base = base_address(field.base, bases);
    }
    const uintptr_t at = base + field.offset;
    if (field.base != "global" && base == 0) {
        for (size_t i = 0; i < columns; ++i) {
            row += "\t";
        }
        return;
    }
    char text[64];
    switch (field.type) {
    case FieldType::kF32:
        append_float(row, read<float>(at));
        break;
    case FieldType::kF64:
        std::snprintf(text, sizeof(text), "\t%.17g", read<double>(at));
        row += text;
        break;
    case FieldType::kI32:
        std::snprintf(text, sizeof(text), "\t%d", read<int32_t>(at));
        row += text;
        break;
    case FieldType::kU32:
        std::snprintf(text, sizeof(text), "\t%u", read<uint32_t>(at));
        row += text;
        break;
    case FieldType::kU16:
        std::snprintf(text, sizeof(text), "\t%u", static_cast<unsigned>(read<uint16_t>(at)));
        row += text;
        break;
    case FieldType::kI16:
        std::snprintf(text, sizeof(text), "\t%d", static_cast<int>(read<int16_t>(at)));
        row += text;
        break;
    case FieldType::kU8:
        std::snprintf(text, sizeof(text), "\t%u", static_cast<unsigned>(read<uint8_t>(at)));
        row += text;
        break;
    case FieldType::kI8:
        std::snprintf(text, sizeof(text), "\t%d", static_cast<int>(read<int8_t>(at)));
        row += text;
        break;
    case FieldType::kU64:
        std::snprintf(text, sizeof(text), "\t%llu", static_cast<unsigned long long>(read<uint64_t>(at)));
        row += text;
        break;
    case FieldType::kChecksum:
        std::snprintf(text, sizeof(text), "\t0x%08x", read<uint32_t>(at));
        row += text;
        break;
    case FieldType::kVec3:
    case FieldType::kVec4:
        for (size_t i = 0; i < columns; ++i) {
            append_float(row, read<float>(at + 4 * i));
        }
        break;
    case FieldType::kMat3:
        for (uintptr_t r = 0; r < 3; ++r) {
            for (uintptr_t c = 0; c < 3; ++c) {
                append_float(row, read<float>(at + r * 16 + c * 4));
            }
        }
        break;
    case FieldType::kFlags16: {
        unsigned mask = 0;
        for (unsigned i = 0; i < 16; ++i) {
            if (read<uint8_t>(at + i * 16) != 0) {
                mask |= 1U << i;
            }
        }
        std::snprintf(text, sizeof(text), "\t%u", mask);
        row += text;
        break;
    }
    case FieldType::kBytes: {
        std::vector<uint8_t> bytes(field.count);
        row += "\t";
        if (read_bytes(at, bytes.data(), bytes.size())) {
            for (const uint8_t b : bytes) {
                std::snprintf(text, sizeof(text), "%02x", b);
                row += text;
            }
        }
        break;
    }
    }
}

std::string now_text(const char* format)
{
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_s(&local, &now);
    char text[64];
    std::strftime(text, sizeof(text), format, &local);
    return text;
}

// The game type when the run began (THPS3: skate +0x148 - SetGameType 0x00438B70; THPS4: skate +0x514 - 0x004FB320):
// freeskate / career / ..., or its checksum. The replayer plays a free skate run in free skate with the career's skater.
std::string game_type_name()
{
    if (g_game == Game::kThug2) {
        return g_started_level ? "freeskate" : ""; // (level=: SetGameType freeskate - start_level_now)
    }
    if (g_game == Game::kThug1) {
        const uintptr_t skate = read<uintptr_t>(kT1SkateModule);
        const uint32_t type = skate != 0 ? read<uint32_t>(skate + kT1GameTypeOffset) : 0;
        const auto checksum = reinterpret_cast<ChecksumFn>(kT1Checksum);
        for (const char* name : {"freeskate", "career", "singlesession", "parkeditor", "net"}) {
            if (checksum(name) == type) {
                return name;
            }
        }
        char text[16];
        std::snprintf(text, sizeof(text), "0x%08x", type);
        return text;
    }
    const bool t3 = g_game == Game::kThps3;
    const uintptr_t skate = read<uintptr_t>(t3 ? kT3SkateModule : kT4SkateModule);
    if (skate == 0) {
        return "";
    }
    const uint32_t type = read<uint32_t>(skate + (t3 ? kT3GameTypeOffset : kT4GameTypeOffset));
    const auto checksum = reinterpret_cast<ChecksumFn>(t3 ? kT3Checksum : kT4Checksum);
    for (const char* name : {"freeskate", "career", "singlesession", "parkeditor", "net"}) {
        if (checksum(name) == type) {
            return name;
        }
    }
    char text[16];
    std::snprintf(text, sizeof(text), "0x%08x", type);
    return text;
}

// (round PHYS8) The skater the run is played with, for the header's "skater": its profile's name (the skater setup
// stores the profile's `name` - THPS3 0x004AB3A0 at +0x5A0, THPS4 0x004CD8F0 at +0x6E0), its stance and its trick set:
// the structure the skater's trick mapping update builds (THPS3 0x004AC260 at +0x658, THPS4 0x004CDA50 at +0x28F4) -
// each special's key = trick (type 0xD), then the profile's trick_mapping appended. A script structure is {first
// component, ...}; a component {u8 type, name at +4, value at +8, next at +0xC} (THPS3 0x00428C80, THPS4 0x00416A00 /
// 0x00416100). The replayer skates exactly that skater, whatever the career's save holds.
std::string skater_json()
{
    const auto sk = reinterpret_cast<uintptr_t>(g_skater);
    if (sk == 0) {
        return "";
    }
    const bool t3 = g_game == Game::kThps3;
    char text[64];
    if (g_game == Game::kThug1) {
        return ""; // (round T1TWIN: not read yet)
    }
    if (g_game == Game::kThug2) {
        // (THUG2: the object - the component's +0x0C - keeps its profile's name checksum at +0x158 and its stance at
        // +0x110; its trick set is the profile's, not recorded)
        const uintptr_t object = read<uintptr_t>(sk + 0x0C);
        std::snprintf(text, sizeof(text), "{\"name\":\"0x%08x\",\"goofy\":%d,\"trick_mapping\":{}}",
                      read<uint32_t>(object + 0x158), read<uint8_t>(object + 0x110) != 0 ? 1 : 0);
        return text;
    }
    std::snprintf(text, sizeof(text), "{\"name\":\"0x%08x\",\"goofy\":%d", read<uint32_t>(sk + (t3 ? 0x5A0 : 0x6E0)),
                  read<uint8_t>(sk + (t3 ? 0x59C : 0x698)) != 0 ? 1 : 0);
    std::string out = text;
    out += ",\"trick_mapping\":{";
    const uintptr_t mapping = read<uintptr_t>(sk + (t3 ? 0x658 : 0x28F4));
    uintptr_t component = mapping != 0 ? read<uintptr_t>(mapping) : 0;
    bool first = true;
    for (int i = 0; component != 0 && i < 512; ++i) {
        const auto type = read<uint8_t>(component);
        const auto key = read<uint32_t>(component + 4);
        const auto value = read<uint32_t>(component + 8);
        if (type == 0xD && key != 0) {
            std::snprintf(text, sizeof(text), "%s\"0x%08x\":\"0x%08x\"", first ? "" : ",", key, value);
            out += text;
            first = false;
        }
        component = read<uintptr_t>(component + 0xC);
    }
    out += "}}";
    return out;
}

// (round PHYS20) The career's goal progress as the run began, for the header's "career": what decides whether a goal
// starts. THPS4: the goal manager (skate +0x86C - GoalManager_* reach it through 0x004FA680) - its goal points (+0x1C)
// and total (+0x20: GoalManager_GetNumberOfGoalPoints 0x004EF840; College's intro ped runs only at a total of 0) and
// its goals, a list (+4: {goal id, goal, next}, as 0x004EA900 walks it) whose goal's HasWonGoal is its vtable +0x44
// (0x004EF430, GoalManager_HasWonGoal - goal_got_trigger gives no goal already won). Every goal's id, won or not.
// (round PHYS21) THPS3: its current skater's Career - the skate module (0x008E1E90) +0x134 the skater profiles, the
// current one at +0x14 + 4 x [+0x1C] (0x004BE3A0), its Career at +0x558 (SetGoal's cfunc 0x00420950 -> 0x00438B10;
// 0x004BAF60) - as the save writes it (0x004BB370): GoalFlags at +4 (16 levels x 2 words), LevelFlags at +0x84, GlobalFlags
// at +0x114 (8 words); and the first skater's GlobalFlags, the shared ones' (from 100 on - 0x00420FE0).
std::string words_json(const char* key, uintptr_t at, int count)
{
    std::string out = std::string("\"") + key + "\":[";
    for (int i = 0; i < count; ++i) {
        out += (i != 0 ? "," : "") + std::to_string(read<uint32_t>(at + (static_cast<uintptr_t>(i) * 4)));
    }
    return out + "]";
}
std::string t3_career_json()
{
    const uintptr_t skate = read<uintptr_t>(kT3SkateModule);
    const uintptr_t profiles = skate != 0 ? read<uintptr_t>(skate + 0x134) : 0;
    if (profiles == 0) {
        return "";
    }
    const uintptr_t current = read<uintptr_t>(profiles + 0x14 + (read<uint32_t>(profiles + 0x1C) * 4));
    const uintptr_t first = read<uintptr_t>(profiles + 0x14);
    if (current == 0 || first == 0) {
        return "";
    }
    const uintptr_t career = current + 0x558;
    logf("career: THPS3's current skater's Career at %08X (level %d)", static_cast<unsigned>(career),
         read<int>(career + 0x138));
    return "{" + words_json("goal_flags", career + 4, 32) + "," + words_json("level_flags", career + 0x84, 32) + "," +
           words_json("global_flags", career + 0x114, 8) + "," +
           words_json("first_global_flags", first + 0x558 + 0x114, 8) + "}";
}

std::string career_json()
{
    if (g_game == Game::kThps3) {
        return t3_career_json();
    }
    if (g_game != Game::kThps4) {
        return "";
    }
    const uintptr_t skate = read<uintptr_t>(kT4SkateModule);
    const uintptr_t manager = skate != 0 ? read<uintptr_t>(skate + 0x86C) : 0;
    if (manager == 0) {
        return "";
    }
    using HasWonFn = bool(__fastcall*)(uintptr_t goal, void* edx);
    char text[64];
    std::snprintf(text, sizeof(text), "{\"goal_points\":%d,\"total_goal_points\":%d,\"won\":[",
                  read<int32_t>(manager + 0x1C), read<int32_t>(manager + 0x20));
    std::string out = text;
    std::string others;
    int count = 0;
    uintptr_t node = read<uintptr_t>(manager + 4);
    for (int i = 0; node != 0 && i < 1024; ++i) {
        const auto id = read<uint32_t>(node);
        const auto goal = read<uintptr_t>(node + 4);
        if (goal != 0) {
            const auto has_won = reinterpret_cast<HasWonFn>(read<uintptr_t>(read<uintptr_t>(goal) + 0x44));
            std::snprintf(text, sizeof(text), "\"0x%08x\"", id);
            std::string& list = has_won(goal, nullptr) ? out : others;
            if (!list.empty() && list.back() == '"') {
                list += ",";
            }
            list += text;
            ++count;
        }
        node = read<uintptr_t>(node + 8);
    }
    out += "],\"not_won\":[" + others + "]}";
    logf("career: %d goals in the goal manager", count);
    return out;
}

void begin_run()
{
    std::string name = g_options.name;
    if (name.empty()) {
        name = std::string(game_name()) + "_" + (g_options.level.empty() ? "level" : g_options.level) + "_" +
               now_text("%Y%m%d_%H%M%S");
    }
    g_run_name = name;
    const std::string path = g_options.out_dir + "\\" + name + ".physrec";
    g_out = std::fopen(path.c_str(), "wb");
    if (g_out == nullptr) {
        logf("can't write %s", path.c_str());
        g_phase = Phase::kDone;
        return;
    }
    if (g_options.raw && !g_fields.dumps.empty()) {
        g_raw_out = std::fopen((g_options.out_dir + "\\" + name + ".raw").c_str(), "wb");
        if (g_raw_out != nullptr) {
            std::fwrite("PHYSRAW1", 1, 8, g_raw_out);
            const auto count = static_cast<uint32_t>(g_fields.dumps.size());
            std::fwrite(&count, 4, 1, g_raw_out);
            for (const physrec::Dump& dump : g_fields.dumps) {
                std::array<char, 32> label{};
                std::snprintf(label.data(), label.size(), "%s", dump.name.c_str());
                std::fwrite(label.data(), 1, label.size(), g_raw_out);
                std::fwrite(&dump.bytes, 4, 1, g_raw_out);
            }
        }
        g_raw.assign(g_fields.dumps.size(), RawDump{});
    }
    // header: the format, then the run as JSON, then the columns
    std::string header = "{\"format\":\"physrec\",\"version\":1,\"game\":\"" + std::string(game_name()) + "\"";
    std::array<char, MAX_PATH> exe{};
    GetModuleFileNameA(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    header += ",\"exe\":\"" + json_escape(exe.data()) + "\"";
    header += ",\"level\":\"" + json_escape(g_options.level) + "\"";
    header += ",\"recorded\":\"" + now_text("%Y-%m-%d %H:%M:%S") + "\"";
    header += std::string(",\"lock_60\":") + (g_options.lock_60 ? "true" : "false");
    header += ",\"settle_frames\":" + std::to_string(g_options.record == "auto" ? g_options.settle_frames : -1);
    header += ",\"script\":\"" + json_escape(g_options.script) + "\"";
    header += ",\"game_type\":\"" + game_type_name() + "\"";
    if (g_game == Game::kThug2) {
        // (round PHYS10: where rng.* were noted - the core physics update's start; runs without it noted them at the
        // adjust-physics update's, after the frame's balance)
        header += ",\"rng_at\":\"core_physics\"";
    }
    if (const std::string skater = skater_json(); !skater.empty()) {
        header += ",\"skater\":" + skater;
    }
    if (const std::string career = career_json(); !career.empty()) {
        header += ",\"career\":" + career;
    }
    if (g_replaying) {
        header += ",\"replay_of\":\"" + json_escape(g_options.replay) + "\"";
    }
    header +=
        ",\"input\":\"in.buttons: PS2 wire order (0 select,1 L3,2 R3,3 start,4 up,5 right,6 down,7 left,8 L2,9 R2,10 "
        "L1,11 R1,12 triangle,13 circle,14 cross,15 square); in.lx/ly/rx/ry: the control data's stick bytes 0-3\"";
    header += ",\"fields\":[";
    bool first = true;
    for (const physrec::Field& field : g_fields.fields) {
        header += first ? "" : ",";
        first = false;
        char offset[16];
        std::snprintf(offset, sizeof(offset), "0x%X", field.offset);
        header += "{\"name\":\"" + json_escape(field.name) + "\",\"base\":\"" + json_escape(field.base) +
                  "\",\"offset\":\"" + offset + "\",\"source\":\"" + json_escape(field.source) + "\"}";
    }
    header += "]}";
    std::fprintf(g_out, "physrec 1\n%s\n", header.c_str());
    g_columns = {"frame", "time", "in.buttons", "in.lx", "in.ly", "in.rx", "in.ry", "in.game"};
    for (const physrec::Field& field : g_fields.fields) {
        for (const std::string& column : physrec::columns_of(field)) {
            g_columns.push_back(column);
        }
    }
    for (int i = 0; i < 6; ++i) {
        g_columns.push_back("rng." + std::to_string(i));
    }
    std::string line;
    for (size_t i = 0; i < g_columns.size(); ++i) {
        line += (i == 0 ? "" : "\t") + g_columns[i];
    }
    std::fprintf(g_out, "%s\n", line.c_str());
    g_frame = 0;
    g_time = 0.0;
    logf("recording %s", path.c_str());
}

void end_run(const char* why)
{
    if (g_out != nullptr) {
        std::fprintf(g_out, "# end frames=%d why=%s\n", g_frame, why);
        std::fclose(g_out);
        g_out = nullptr;
    }
    if (g_raw_out != nullptr) {
        std::fclose(g_raw_out);
        g_raw_out = nullptr;
    }
    logf("run %s saved: %d frames (%s)", g_run_name.c_str(), g_frame, why);
    g_phase = Phase::kDone;
    if (g_options.quit_after) {
        logf("quit_after: closing the game");
        if (g_log != nullptr) {
            std::fclose(g_log);
            g_log = nullptr;
        }
        TerminateProcess(GetCurrentProcess(), 0);
    }
}

// (round PHYS11) THUG2's skater camera object for the base "camera" (0: none, or another game)
uintptr_t skater_camera(void* skater)
{
    if (g_game != Game::kThug2 || skater == nullptr) {
        return 0;
    }
    const auto object = read<uintptr_t>(reinterpret_cast<uintptr_t>(skater) + 0x0C);
    if (object == 0) {
        return 0;
    }
    using CameraFn = uintptr_t(__fastcall*)(uintptr_t rider, void* edx);
    return reinterpret_cast<CameraFn>(kT2SkaterCamera)(object, nullptr);
}

void write_row(void* skater)
{
    std::map<std::string, uintptr_t> bases{{"skater", reinterpret_cast<uintptr_t>(skater)}, {"global", 0},
                                           {"camera", skater_camera(skater)}};
    std::string row = std::to_string(g_frame);
    char text[48];
    std::snprintf(text, sizeof(text), "\t%.9g", g_time);
    row += text;
    const uint8_t* p = g_payload.data();
    if (g_game == Game::kThug2 || g_game == Game::kThug1) {
        // (THUG2's control data - THUG1's is the same: the PS2 pad's - bytes 2 / 3 the buttons in wire order, a bit clear while down; 4 / 5
        // the right stick, 6 / 7 the left)
        // (+20: the extra buttons byte, black / white as bits 16 / 17)
        const unsigned wire =
            g_have_payload ? ((~(p[2] | (p[3] << 8))) & 0xFFFFU) | ((static_cast<unsigned>(p[20]) & 3U) << 16) : 0U;
        std::snprintf(text, sizeof(text), "\t%u\t%u\t%u\t%u\t%u", wire, static_cast<unsigned>(p[6]),
                      static_cast<unsigned>(p[7]), static_cast<unsigned>(p[4]), static_cast<unsigned>(p[5]));
    } else {
        std::snprintf(text, sizeof(text), "\t%u\t%u\t%u\t%u\t%u",
                      static_cast<unsigned>(g_have_payload ? wire_from_payload(p) : 0), static_cast<unsigned>(p[0]),
                      static_cast<unsigned>(p[1]), static_cast<unsigned>(p[2]), static_cast<unsigned>(p[3]));
    }
    row += text;
    std::snprintf(text, sizeof(text), "\t%u", g_input_result);
    row += text;
    for (const physrec::Field& field : g_fields.fields) {
        append_field(row, field, bases);
    }
    for (const uint32_t word : g_random_before) {
        std::snprintf(text, sizeof(text), "\t%u", word);
        row += text;
    }
    std::fprintf(g_out, "%s\n", row.c_str());
    if (g_raw_out != nullptr) {
        const auto frame = static_cast<uint32_t>(g_frame);
        std::fwrite(&frame, 4, 1, g_raw_out);
        for (size_t d = 0; d < g_fields.dumps.size(); ++d) {
            const physrec::Dump& dump = g_fields.dumps[d];
            RawDump& raw = g_raw[d];
            const uintptr_t base = base_address(dump.base, bases);
            std::vector<uint32_t> now(dump.bytes / 4, 0);
            const bool have = base != 0 && read_bytes(base + dump.offset, now.data(), now.size() * 4);
            std::vector<uint32_t> changes; // index, value pairs
            for (uint32_t i = 0; have && i < now.size(); ++i) {
                if (!raw.have || raw.last[i] != now[i]) {
                    changes.push_back(i);
                    changes.push_back(now[i]);
                }
            }
            const auto count = static_cast<uint32_t>(have ? changes.size() / 2 : 0xFFFFFFFFU);
            std::fwrite(&count, 4, 1, g_raw_out);
            if (have && !changes.empty()) {
                std::fwrite(changes.data(), 4, changes.size(), g_raw_out);
            }
            if (have) {
                raw.last = std::move(now);
                raw.have = true;
            }
        }
    }
}

// --- hooks ---
void note_payload(void* handler)
{
    ++g_inputs;
    const uintptr_t payload = read<uintptr_t>(reinterpret_cast<uintptr_t>(handler) + 0x18);
    g_payload_at = payload;
    g_have_payload = payload != 0 && read_bytes(payload, g_payload.data(), g_payload.size());
}

void inject_script(uintptr_t payload)
{
    // (replay=: frame 0's pad is not played - the update that makes frame 0 reads the pad before the run, as our
    // replayer's does: the run's state is put after it. Played so, the original itself parts from a hotkey run at its
    // first press that the pad's history before frame 0 decides - user_foundry, round PHYS6.)
    const bool settling = g_phase == Phase::kSettle && !g_settle_script.empty();
    if (!settling && (g_script.empty() || (g_phase != Phase::kRecording && g_phase != Phase::kTail))) {
        return;
    }
    const ScriptStep* step = settling                       ? script_step_in(g_settle_script, g_settle_input)
                             : g_phase == Phase::kRecording ? script_step_at(g_frame)
                                                            : nullptr;
    ScriptStep neutral;
    if (step == nullptr) {
        step = &neutral;
    }
    if (payload == 0) {
        return;
    }
    auto* p = reinterpret_cast<uint8_t*>(payload);
    p[0] = step->lx;
    p[1] = step->ly;
    p[2] = step->rx;
    p[3] = step->ry;
    for (int i = 0; i < 16; ++i) {
        if (kWireToPressure[i] >= 0) {
            p[kWireToPressure[i]] = (step->wire & (1U << i)) != 0U ? 0xFF : 0;
        }
    }
    // (the device update's words as it makes them from the buttons held now and the frame before's - round PHYS22)
    static uint32_t previous = 0;
    const uint32_t buttons = payload_buttons_from_wire(static_cast<uint16_t>(step->wire));
    const uint32_t changed = buttons ^ previous;
    const uint32_t pressed = changed & buttons;
    const uint32_t released = changed & ~buttons;
    std::memcpy(p + kPayloadButtons, &buttons, 4);
    std::memcpy(p + kPayloadPressed, &pressed, 4);
    std::memcpy(p + kPayloadReleased, &released, 4);
    std::memcpy(p + kPayloadChanged, &changed, 4);
    std::memcpy(p + kPayloadCurrent, &buttons, 4);
    std::memcpy(p + kPayloadPrevious, &previous, 4);
    previous = buttons;
}

// (round PHYS22) The script's pad goes in where the game hands its control data to the handlers: the device update of a
// server (THPS3 0x004C0F10, THPS4 0x00428B90) makes the words from the device, then runs the server's handlers - the
// front end's menu events, the skater's - through 0x00410D40 (THPS3: at 0x004C1140, a recording's playback at
// 0x004C0F78; the list at the server + 8, its control data at + 0x44) / 0x00406670 (THPS4: at 0x00428E7F, playback at
// 0x00428BE2; the list at + 4, its control data at + 0x40). Put in before that call on port 0's server, every handler
// reads the same pad, with its presses and releases made from the held buttons as the device update makes them. (It
// went in at the skater's input handler before: a handler run before it saw the device's own pad.)
using DispatchFn = void(__fastcall*)(void* list, void* edx, int arg);
constexpr uintptr_t kT3Dispatch = 0x00410D40, kT3DispatchCall = 0x004C1140, kT3DispatchPlayCall = 0x004C0F78;
constexpr uintptr_t kT3ListToData = 0x44 - 0x8;
constexpr uintptr_t kT4Dispatch = 0x00406670, kT4DispatchCall = 0x00428E7F, kT4DispatchPlayCall = 0x00428BE2;
constexpr uintptr_t kT4ListToData = 0x40 - 0x4;
// (round TWINTH4) A twin session's pad for THPS3 / THPS4: port 0's payload as the device made it turned into the
// port's control bytes (sio's PS2 format - twin_channel.h) for the shared layer (this side's own devices published, the
// pass decided, the host's pad taken), and the bytes it hands back written as the device update would have made them:
// the sticks, the pressures (payload +4.. = control byte +8..), the held buttons' word and its presses / releases from
// the frame before's. Not replaced (a menu, this window focused): the device's own pad stays.
// (round TWINTH20) What the device update does to the pad after taking its bytes, done again on the twin's (it ran on
// the device's own before the dispatch this goes in at): with the port's analog pad (type 7) not read raw - THPS4
// [[server]+0x12C] != 1 (0x00428C9C), THPS3 [[server+4]+0xC8] != 1 (0x004C10B7) - the buttons' pressures from the held
// buttons (THPS4 the table 0x0059F0B8 inline at 0x00428CDC, THPS3 0x004C12F0), the sticks' dead zone (within 50 of the
// centre: centred - THPS4 inline at 0x00428D0E, THPS3 0x004C1160) and the left stick as the pad: THPS4's 0x00428F40
// (when [[0x005CD264]+0xF4], 0x00428B80) its directions' bits and pressures, THPS3's 0x004C12A0 the pressures. Before,
// THPS4's skater, steering by the pad's bits, never turned on a full left stick: the bits were the device's own.
using PadStepFn = void(__fastcall*)(void* payload, void* edx);
void thps_pad_steps(uint8_t* p)
{
    const auto payload = reinterpret_cast<uintptr_t>(p);
    if (g_game == Game::kThps4) {
        const uintptr_t server = payload - 0x40;
        if (read<uint32_t>(read<uintptr_t>(server) + 0x12C) == 1) {
            return;
        }
        uint32_t buttons = 0;
        std::memcpy(&buttons, p + kPayloadButtons, 4);
        for (uintptr_t entry = 0x0059F0B8; read<int32_t>(entry) > 0; entry += 8) {
            p[read<uint32_t>(entry + 4)] = (buttons & read<uint32_t>(entry)) != 0U ? 0xFF : 0;
        }
        for (int i = 0; i < 4; ++i) {
            if (std::abs(0x80 - static_cast<int>(p[i])) <= 0x32) {
                p[i] = 0x80;
            }
        }
        const uintptr_t options = read<uintptr_t>(0x005CD264);
        if (options != 0 && read<uint8_t>(options + 0xF4) != 0) {
            reinterpret_cast<PadStepFn>(0x00428F40)(p, nullptr);
        }
        return;
    }
    if (g_game == Game::kThps3) {
        const uintptr_t server = payload - 0x44;
        if (read<uint32_t>(read<uintptr_t>(server + 4) + 0xC8) == 1) {
            return;
        }
        reinterpret_cast<PadStepFn>(0x004C12F0)(p, nullptr);
        reinterpret_cast<PadStepFn>(0x004C1160)(p, nullptr);
        reinterpret_cast<PadStepFn>(0x004C12A0)(p, nullptr);
    }
}

void twin_pad_thps(uintptr_t payload)
{
    auto* p = reinterpret_cast<uint8_t*>(payload);
    // (the frame before's buttons: a second dispatch in the same pass gets the same presses / releases)
    static uint32_t previous = 0;
    static uint32_t held = 0;
    static int pass = -1;
    if (pass != g_ticks) {
        pass = g_ticks;
        previous = held;
    }
    std::array<uint8_t, 0x15> data{};
    const uint16_t own = wire_from_payload(p);
    data[1] = 0x70;
    data[2] = static_cast<uint8_t>(~(own & 0xFFU));
    data[3] = static_cast<uint8_t>(~(own >> 8U));
    // (round TWINTH20: the payload's sticks are the port's bytes 4-7 in order - right x, y, left x, y: THPS4 0x00428CC5,
    // THPS3 0x004C10DD, as THUG2's device. Swapped before: the twin's left stick was these games' right stick.)
    data[4] = p[0];
    data[5] = p[1];
    data[6] = p[2];
    data[7] = p[3];
    for (int i = 0; i < 12; ++i) {
        data[static_cast<size_t>(8 + i)] = p[4 + i];
    }
    if (!twin_side::pad_polled(data.data())) {
        std::memcpy(&held, p + kPayloadButtons, 4);
        return;
    }
    p[0] = data[4];
    p[1] = data[5];
    p[2] = data[6];
    p[3] = data[7];
    for (int i = 0; i < 12; ++i) {
        p[4 + i] = data[static_cast<size_t>(8 + i)];
    }
    const auto wire = static_cast<uint16_t>(~(data[2] | (data[3] << 8U)) & 0xFFFFU);
    const uint32_t buttons = payload_buttons_from_wire(wire);
    const uint32_t changed = buttons ^ previous;
    const uint32_t pressed = changed & buttons;
    const uint32_t released = changed & ~buttons;
    std::memcpy(p + kPayloadButtons, &buttons, 4);
    std::memcpy(p + kPayloadPressed, &pressed, 4);
    std::memcpy(p + kPayloadReleased, &released, 4);
    std::memcpy(p + kPayloadChanged, &changed, 4);
    std::memcpy(p + kPayloadCurrent, &buttons, 4);
    std::memcpy(p + kPayloadPrevious, &previous, 4);
    held = buttons;
    thps_pad_steps(p);
}
// The pad for port 0's handlers: the twin's, or an input script's.
void pad_for_handlers(uintptr_t payload)
{
    if (twin_side::on()) {
        twin_pad_thps(payload);
    } else {
        inject_script(payload);
    }
}
// (round TWINTH4) The skater's update in a twin session: counted (not while paused - its own flag, the update returns
// at once then), and refused until the start gate lets the pass through. True: it may run.
bool twin_skater_update(void* skater, uint32_t paused_offset)
{
    if (!twin_side::on()) {
        return true;
    }
    const auto at = reinterpret_cast<uintptr_t>(skater);
    if (read<uint8_t>(at + paused_offset) != 0) {
        return true;
    }
    static bool logged = false;
    if (!logged) {
        logged = true;
        // (the object id's word: THUG1's +0x14, THPS3's +0x58, THPS4's +0x7C - twin_thps.cpp Profile::object_id)
        logf("twin: the skater 0x%08X - its words at +0x14 / +0x58 / +0x7C (the object ids the profiles read) are "
             "%u / %u / %u",
             static_cast<unsigned>(at), read<uint32_t>(at + 0x14), read<uint32_t>(at + 0x58), read<uint32_t>(at + 0x7C));
    }
    twin_side::skater_updating(at);
    return twin_side::skater_may_update();
}
void __fastcall t3_dispatch(void* list, void* edx, int arg)
{
    if (g_payload_at != 0 && reinterpret_cast<uintptr_t>(list) + kT3ListToData == g_payload_at) {
        pad_for_handlers(g_payload_at);
    }
    reinterpret_cast<DispatchFn>(kT3Dispatch)(list, edx, arg);
}
void __fastcall t4_dispatch(void* list, void* edx, int arg)
{
    if (g_payload_at != 0 && reinterpret_cast<uintptr_t>(list) + kT4ListToData == g_payload_at) {
        pad_for_handlers(g_payload_at);
    }
    reinterpret_cast<DispatchFn>(kT4Dispatch)(list, edx, arg);
}

uint32_t __fastcall t3_input(void* skater, void* edx, int mode, void* handler)
{
    if (g_payload_at == 0) {
        g_payload_at = read<uintptr_t>(reinterpret_cast<uintptr_t>(handler) + 0x18); // (the first: injected from now)
        pad_for_handlers(g_payload_at);
    }
    const uint32_t result = reinterpret_cast<T3InputFn>(kT3Input)(skater, edx, mode, handler);
    g_input_result = result & 0xFFFFU;
    if (g_phase == Phase::kRecording && g_frame < 3) {
        logf("input step: mode %d, result 0x%X", mode, result & 0xFFFFU);
    }
    note_payload(handler);
    return result;
}
uint32_t __fastcall t4_input(void* skater, void* edx, void* handler)
{
    if (g_payload_at == 0) {
        g_payload_at = read<uintptr_t>(reinterpret_cast<uintptr_t>(handler) + 0x18); // (the first: injected from now)
        pad_for_handlers(g_payload_at);
    }
    const uint32_t result = reinterpret_cast<T4InputFn>(kT4Input)(skater, edx, handler);
    g_input_result = result & 0xFFFFU;
    note_payload(handler);
    return result;
}

// The columns replay= puts on the skater at frame 0 (of the game's .fields: their base and offset).
constexpr const char* kPutColumns[] = {"pos",   "vel",     "mat",   "t3.disp_mat", "t4.disp_mat", "t3.old_pos",
                                       "state", "flipped", "goofy", "stat."};
bool put_column(const std::string& field)
{
    for (const char* name : kPutColumns) {
        const std::string n = name;
        if (n.back() == '.' ? field.rfind(n, 0) == 0 : field == n) {
            return true;
        }
    }
    return false;
}
bool poke(uintptr_t address, const void* bytes, size_t count)
{
    if (address < 0x10000) {
        return false;
    }
    __try {
        std::memcpy(reinterpret_cast<void*>(address), bytes, count);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
void put_replay_state(void* skater, size_t row)
{
    std::map<std::string, uintptr_t> bases{{"skater", reinterpret_cast<uintptr_t>(skater)}, {"global", 0}};
    int put = 0;
    for (const physrec::Field& field : g_fields.fields) {
        if (!put_column(field.name)) {
            continue;
        }
        const uintptr_t base = base_address(field.base, bases);
        if (base == 0) {
            continue;
        }
        const uintptr_t at = base + field.offset;
        const std::vector<std::string> columns = physrec::columns_of(field);
        const auto value = [&](size_t i) { return g_replay.value(row, columns[i]); };
        bool ok = true;
        switch (field.type) {
        case FieldType::kF32: {
            const auto v = static_cast<float>(value(0));
            ok = poke(at, &v, sizeof(v));
            break;
        }
        case FieldType::kI32: {
            const auto v = static_cast<int32_t>(value(0));
            ok = poke(at, &v, sizeof(v));
            break;
        }
        case FieldType::kU8: {
            const auto v = static_cast<uint8_t>(value(0));
            ok = poke(at, &v, sizeof(v));
            break;
        }
        case FieldType::kVec3:
        case FieldType::kVec4:
            for (size_t i = 0; i < columns.size(); ++i) {
                const auto v = static_cast<float>(value(i));
                ok = poke(at + 4 * i, &v, sizeof(v)) && ok;
            }
            break;
        case FieldType::kMat3:
            for (uintptr_t r = 0; r < 3; ++r) {
                for (uintptr_t c = 0; c < 3; ++c) {
                    const auto v = static_cast<float>(value(r * 3 + c));
                    ok = poke(at + r * 16 + c * 4, &v, sizeof(v)) && ok;
                }
            }
            break;
        default:
            continue;
        }
        if (ok) {
            ++put;
        } else {
            logf("replay: %s couldn't be written", field.name.c_str());
        }
    }
    logf("replay: frame %zu's state put on the skater (%d fields)", row, put);
}
// THUG2: the row whose streams go in at the core physics update's start (where its runs note them; SIZE_MAX: none)
size_t g_t2_random_row = SIZE_MAX;
// (round PHYS19) THPS3 / THPS4: the row whose streams go in at the skater update's start, where note_random noted them -
// put at the end of the update before, the objects updated in between (THPS4 College's career: something drawing every
// other frame) moved them before the skater's update: a self-replay's rng.* a row off
size_t g_t34_random_row = SIZE_MAX;
// The run's random streams as its update `row` found them, put before this game's update `row`.
void put_replay_random(size_t row)
{
    if (!g_replay.has("rng.0")) {
        return;
    }
    const std::array<uintptr_t, 6>& words = g_game == Game::kThps3   ? kT3Random
                                            : g_game == Game::kThug2 ? kT2Random
                                            : g_game == Game::kThug1 ? kT1Random
                                                                     : kT4Random;
    for (size_t i = 0; i < words.size(); ++i) {
        const auto v = static_cast<uint32_t>(g_replay.value(row, "rng." + std::to_string(i)));
        poke(words[i], &v, sizeof(v));
    }
}

float frame_dt(void* skater)
{
    std::map<std::string, uintptr_t> bases{{"skater", reinterpret_cast<uintptr_t>(skater)}, {"global", 0}};
    for (const physrec::Field& field : g_fields.fields) {
        if (field.name == "dt") {
            return read<float>(base_address(field.base, bases) + field.offset);
        }
    }
    return 0.0F;
}

void after_update(void* skater)
{
    g_skater = skater;
    ++g_updates;
    // (a level load stops the updates and the frames: a pause of 0.4 s of real time between two updates)
    static ULONGLONG last_ms = 0;
    const ULONGLONG now_ms = GetTickCount64();
    bool gap = (last_ms == 0 || now_ms - last_ms > 400) && g_fire_tick >= 0;
    last_ms = now_ms;
    // (or the skater put somewhere else - the level's start - after the level was started: the front end's skater is
    // updated through the load)
    static float last_pos[3] = {};
    float pos[3] = {};
    std::map<std::string, uintptr_t> bases{{"skater", reinterpret_cast<uintptr_t>(skater)}, {"global", 0}};
    for (const physrec::Field& field : g_fields.fields) {
        if (field.name == "pos") {
            read_bytes(base_address(field.base, bases) + field.offset, pos, sizeof(pos));
        }
    }
    const float moved =
        std::fabs(pos[0] - last_pos[0]) + std::fabs(pos[1] - last_pos[1]) + std::fabs(pos[2] - last_pos[2]);
    std::memcpy(last_pos, pos, sizeof(pos));
    const bool placed = g_fire_tick >= 0 && g_ticks > g_fire_tick && moved > 300.0F;
    if (placed) {
        logf("the skater moved %.0f in a frame (tick %d): the level's start", static_cast<double>(moved), g_ticks);
        gap = true;
    }
    g_last_update_tick = g_ticks;
    if (g_phase == Phase::kWaitLevel) {
        // (the level is up: the first update after the load's gap, once the level was started - or at once when it
        // wasn't the hook's to start)
        if ((g_started_level && gap) || (!g_started_level && g_options.level.empty())) {
            logf("level up (tick %d): settling %d frames", g_ticks, g_options.settle_frames);
            g_phase = Phase::kSettle;
            g_settle = 0;
            g_settle_input = 0;
        }
        return;
    }
    if (g_phase == Phase::kSettle) {
        ++g_settle_input; // (round PHYS21: settle_script's clock)
        // (round PHYS20) the load's gap is real time: now and then the update before the skater's placement at the
        // level's start came after it (t4c_goal recorded twice: frame 0 a frame apart); and a career's level puts the
        // skater in after its intro (THPS3's Canada: held at y -2000 for ~2 s, then put at the start). A placement in
        // the settle starts it again: frame 0 is settle_frames updates after the last one every time (a settle longer
        // than the intro catches it).
        if (placed) {
            logf("settle started again at the skater's placement (tick %d, %d frames in)", g_ticks, g_settle);
            g_settle = 0;
            return;
        }
        if (++g_settle >= g_options.settle_frames) {
            begin_run();
            if (g_phase == Phase::kSettle) {
                g_phase = Phase::kRecording;
            }
            if (g_replaying) {
                put_replay_state(skater, g_replay_offset);
            }
        } else {
            return;
        }
    }
    if (g_phase == Phase::kRecording || g_phase == Phase::kTail) {
        write_row(skater);
        g_time += static_cast<double>(frame_dt(skater));
        ++g_frame;
        const size_t source_row = g_replay_offset + static_cast<size_t>(g_frame);
        if (g_replaying && g_options.replay_random && source_row < g_replay.rows.size() &&
            (!g_replay_scripted || g_frame == 1)) {
            if (g_game == Game::kThug2 || g_game == Game::kThug1) {
                g_t2_random_row = source_row; // (put where they were noted: t2_core_update)
            } else {
                g_t34_random_row = source_row; // (put where they were noted: t3_update / t4_update)
            }
        }
        if (g_phase == Phase::kRecording) {
            if (g_replaying && !g_replay_scripted && g_frame >= g_script_total) {
                end_run("the replayed run ended");
            } else if (!g_script.empty() && g_frame >= g_script_total) {
                g_phase = Phase::kTail;
                g_tail = 0;
            } else if (g_options.max_frames > 0 && g_frame >= g_options.max_frames) {
                end_run("max_frames");
            }
        } else if (++g_tail >= g_options.tail_frames) {
            end_run("the input script ended");
        }
    }
}

void note_random(const std::array<uintptr_t, 6>& words)
{
    for (size_t i = 0; i < words.size(); ++i) {
        g_random_before[i] = read<uint32_t>(words[i]);
    }
}

// --- (round PHYS15) the write watch ---
constexpr DWORD kArmCode = 0xE0575443; // raised to set the thread's debug registers from the handler
std::array<uintptr_t, 4> g_watch_at{};
std::array<std::string, 4> g_watch_name{};
std::array<bool, 4> g_watch_exec{}; // (round PHYS22) `@<address>[:<off>]`: an execute breakpoint, not a write watch
std::array<uintptr_t, 4> g_watch_script_at{}; // (its script pointer's stack offset: 8, a command's second argument)
int g_watch_count = 0;
bool g_in_update = false; // (round PHYS22) inside the THPS3 / THPS4 skater update
bool g_watch_arming = false;
bool g_watch_armed = false;
uintptr_t g_watch_skater = 0;

LONG CALLBACK watch_handler(EXCEPTION_POINTERS* info)
{
    CONTEXT* context = info->ContextRecord;
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    if (code == kArmCode) {
        DWORD dr7 = 0;
        if (g_watch_arming) {
            for (int i = 0; i < g_watch_count; ++i) {
                // (local enable, break on writes (01), 4 bytes (11); an execute breakpoint: 00, length 00)
                dr7 |= g_watch_exec[i] ? (1U << (i * 2))
                                       : (1U << (i * 2)) | (0x1U << (16 + (i * 4))) | (0x3U << (18 + (i * 4)));
            }
        }
        context->Dr0 = g_watch_at[0];
        context->Dr1 = g_watch_at[1];
        context->Dr2 = g_watch_at[2];
        context->Dr3 = g_watch_at[3];
        context->Dr6 = 0;
        context->Dr7 = dr7;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (code == EXCEPTION_SINGLE_STEP && g_watch_armed && (context->Dr6 & 0xFU) != 0) {
        for (int i = 0; i < g_watch_count; ++i) {
            if ((context->Dr6 & (1U << i)) == 0 || !g_watch_exec[i]) {
                continue;
            }
            // (round PHYS22) an execute breakpoint at a function's entry: its return address, its first four stack
            // arguments, and the 128 dwords at the second (a script command's CScript*) - the script's name is found
            // offline among them by its checksum
            std::string words;
            const auto script = read<uintptr_t>(context->Esp + g_watch_script_at[i]);
            for (int k = 0; k < 128 && script >= 0x10000; ++k) {
                char one[16];
                std::snprintf(one, sizeof(one), " %08X", read<unsigned>(script + static_cast<uintptr_t>(k) * 4));
                words += one;
            }
            logf("break: frame %d %s at %08X ret %08X args %08X %08X %08X %08X ecx %08X eax %08X edx %08X ebx %08X ebp "
                 "%08X esi %08X edi %08X | arg2%s",
                 g_frame, g_in_update ? "in the skater update" : "between updates", static_cast<unsigned>(context->Eip),
                 read<unsigned>(context->Esp), read<unsigned>(context->Esp + 4), read<unsigned>(context->Esp + 8),
                 read<unsigned>(context->Esp + 12), read<unsigned>(context->Esp + 16),
                 static_cast<unsigned>(context->Ecx), static_cast<unsigned>(context->Eax),
                 static_cast<unsigned>(context->Edx), static_cast<unsigned>(context->Ebx),
                 static_cast<unsigned>(context->Ebp), static_cast<unsigned>(context->Esi),
                 static_cast<unsigned>(context->Edi), words.c_str());
            context->EFlags |= 0x10000U; // (resume flag: the instruction runs without breaking again)
            context->Dr6 = 0;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
        std::string text;
        for (int i = 0; i < g_watch_count; ++i) {
            if ((context->Dr6 & (1U << i)) != 0) {
                char one[96];
                std::snprintf(one, sizeof(one), " %s=%.9g (%08X)", g_watch_name[i].c_str(),
                              static_cast<double>(read<float>(g_watch_at[i])), read<unsigned>(g_watch_at[i]));
                text += one;
            }
        }
        // (the return addresses: every stack word that points into the exe's code, the first 48)
        std::string calls;
        int found = 0;
        for (uintptr_t sp = context->Esp; sp < context->Esp + 0x800 && found < 48; sp += 4) {
            const auto word = read<uintptr_t>(sp);
            if (word >= 0x00401000 && word < 0x00590000) {
                char one[16];
                std::snprintf(one, sizeof(one), " %08X", static_cast<unsigned>(word));
                calls += one;
                ++found;
            }
        }
        logf("watch: frame %d after %08X:%s | stack%s", g_frame, static_cast<unsigned>(context->Eip), text.c_str(),
             calls.c_str());
        context->Dr6 = 0;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void set_watch(void* skater, bool on)
{
    if (on) {
        g_watch_skater = reinterpret_cast<uintptr_t>(skater);
        g_watch_count = 0;
        size_t from = 0;
        const std::string& list = g_options.watch;
        while (from < list.size() && g_watch_count < 4) {
            size_t to = list.find(',', from);
            if (to == std::string::npos) {
                to = list.size();
            }
            const std::string entry = list.substr(from, to - from);
            const size_t star = entry.find('*');
            g_watch_exec[g_watch_count] = !entry.empty() && entry[0] == '@';
            const size_t colon = entry.find(':');
            g_watch_script_at[g_watch_count] =
                colon == std::string::npos
                    ? 8
                    : static_cast<uintptr_t>(std::strtoul(entry.c_str() + colon + 1, nullptr, 16));
            uintptr_t at = g_watch_exec[g_watch_count]
                               ? static_cast<uintptr_t>(std::strtoul(entry.c_str() + 1, nullptr, 16))
                               : g_watch_skater + static_cast<uintptr_t>(std::strtoul(entry.c_str(), nullptr, 16));
            if (star != std::string::npos) {
                at = read<uintptr_t>(at) + static_cast<uintptr_t>(std::strtoul(entry.c_str() + star + 1, nullptr, 16));
            }
            g_watch_name[g_watch_count] = "+0x" + entry;
            g_watch_at[g_watch_count++] = at;
            from = to + 1;
        }
    }
    g_watch_arming = on;
    g_watch_armed = on;
    RaiseException(kArmCode, 0, 0, nullptr);
}

bool watch_frame()
{
    // (spot pictures: the landing's updates instead - the first after the placing is 1)
    const int frame = twin_spots::on() ? twin_spots::landing_update() : g_frame;
    return !g_options.watch.empty() && (g_phase == Phase::kRecording || twin_spots::on()) &&
           frame >= g_options.watch_from && frame <= g_options.watch_to;
}

void __fastcall t3_update(void* skater)
{
    if (!twin_skater_update(skater, 0xC0)) {
        return; // (the twin's start gate: not before both games are there)
    }
    if (g_t34_random_row != SIZE_MAX) {
        put_replay_random(g_t34_random_row); // (a scripted pad: only the streams the run's next update found)
        g_t34_random_row = SIZE_MAX;
    }
    note_random(kT3Random);
    const bool watch = watch_frame();
    if (watch && (!g_options.watch_span || g_frame == g_options.watch_from)) {
        set_watch(skater, true);
    }
    g_in_update = true;
    reinterpret_cast<UpdateFn>(kT3Update)(skater);
    g_in_update = false;
    twin_spots::skater_updated(reinterpret_cast<uintptr_t>(skater));
    if (watch && (!g_options.watch_span || g_frame == g_options.watch_to)) {
        set_watch(skater, false);
    }
    after_update(skater);
}
void __fastcall t4_update(void* skater)
{
    if (!twin_skater_update(skater, 0xDC)) {
        return; // (the twin's start gate: not before both games are there)
    }
    if (g_t34_random_row != SIZE_MAX) {
        put_replay_random(g_t34_random_row); // (a scripted pad: only the streams the run's next update found)
        g_t34_random_row = SIZE_MAX;
    }
    note_random(kT4Random);
    const bool watch = watch_frame();
    if (watch && (!g_options.watch_span || g_frame == g_options.watch_from)) {
        set_watch(skater, true);
    }
    g_in_update = true;
    reinterpret_cast<UpdateFn>(kT4Update)(skater);
    g_in_update = false;
    twin_spots::skater_updated(reinterpret_cast<uintptr_t>(skater));
    if (watch && (!g_options.watch_span || g_frame == g_options.watch_to)) {
        set_watch(skater, false);
    }
    after_update(skater);
}

// --- THUG2 ---
using T2PullFn = void(__fastcall*)(void* device, void* edx, int unused);
// The skater's frame (the adjust-physics component's update, the last of its physics: the ground feeler that keeps it
// over the ground), then the row.
void __fastcall t2_update(void* component, void* edx)
{
    reinterpret_cast<UpdateFn>(kT2Update)(component);
    (void)edx;
    // (the local skater only: the component's object is the one port 0's skater - the first seen once the level is up
    // is it in free skate; peds have no skater components)
    after_update(component);
}
// The skater's core physics (its balance, its moves): the random streams as it finds them.
int g_t2_random_tick = -1; // the frame end count the streams were last noted at
void t2_frame_begins()
{
    if (g_t2_random_row != SIZE_MAX) {
        put_replay_random(g_t2_random_row);
        g_t2_random_row = SIZE_MAX;
    }
    note_random(g_game == Game::kThug1 ? kT1Random : kT2Random);
    g_t2_random_tick = g_ticks;
}
void __fastcall t2_core_update(void* component, void* edx)
{
    t2_frame_begins();
    (void)edx;
    reinterpret_cast<UpdateFn>(kT2CoreUpdate)(component);
}
// A walking skater's frame: begun and ended here unless its core physics / adjust physics did this frame.
void __fastcall t2_walk_update(void* component, void* edx)
{
    (void)edx;
    const bool begin = g_t2_random_tick != g_ticks;
    if (begin) {
        t2_frame_begins();
    }
    reinterpret_cast<UpdateFn>(kT2WalkUpdate)(component);
    if (g_skater != nullptr && g_last_update_tick != g_ticks) {
        after_update(g_skater);
    }
}
// Port 0's pad: the device's read (0x005BD200 - it returns early, leaving the data as it was, when no pad is present
// or a menu has the keyboard), then the script's step written over its control data as a pad would set it - the
// buttons in the PS2 pad's two bytes (a bit clear while down), the sticks, a pressure for each pressure button - and
// the device marked connected. The control data as the skater will read it kept for the row.
// (round T1TWIN: THUG1's port is THUG2's - its step 0x00581A20 the same states, the same control data)
void pad_read_done(uintptr_t port)
{
    if (read<int>(port + kT2PortNumber) != 0) {
        return;
    }
    auto* data = reinterpret_cast<uint8_t*>(port + kT2ControlData);
    if (g_game == Game::kThug1 && twin_side::on()) {
        // (a twin session: the host's pad - twin_side.cpp)
        if (twin_side::pad_polled(data)) {
            *reinterpret_cast<uint8_t*>(port + kT2Usable) = 1;
            *reinterpret_cast<uint8_t*>(port + kT2Connected) = 1;
            *reinterpret_cast<uint8_t*>(port + kT2HeldDown) = (data[2] & data[3]) != 0xFF ? 1 : 0;
        }
        ++g_inputs;
        std::memcpy(g_payload.data(), data, 0x20);
        g_have_payload = true;
        return;
    }
    if (!g_script.empty() && (g_phase == Phase::kRecording || g_phase == Phase::kTail)) {
        const ScriptStep* step = g_phase == Phase::kRecording ? script_step_at(g_frame) : nullptr;
        ScriptStep neutral;
        if (step == nullptr) {
            step = &neutral;
        }
        // wire bit -> pressure byte (sio's: 8 right, 9 left, 10 up, 11 down, 12 triangle, 13 circle, 14 cross,
        // 15 square, 16 L1, 17 R1, 18 L2, 19 R2)
        constexpr int kPressure[16] = {-1, -1, -1, -1, 10, 8, 11, 9, 18, 19, 16, 17, 12, 13, 14, 15};
        data[0] = 0;
        data[1] = 0x70;
        data[2] = static_cast<uint8_t>(~(step->wire & 0xFFU));
        data[3] = static_cast<uint8_t>(~(step->wire >> 8));
        data[4] = step->rx;
        data[5] = step->ry;
        data[6] = step->lx;
        data[7] = step->ly;
        for (int i = 8; i <= 19; ++i) {
            data[i] = 0;
        }
        for (int i = 0; i < 16; ++i) {
            if (kPressure[i] >= 0 && (step->wire & (1U << i)) != 0U) {
                data[kPressure[i]] = 0xFF;
            }
        }
        data[20] = static_cast<uint8_t>((step->wire >> 16) & 3U); // (the extra buttons byte: black, white)
        *reinterpret_cast<uint8_t*>(port + kT2Usable) = 1;
        *reinterpret_cast<uint8_t*>(port + kT2Connected) = 1;
        *reinterpret_cast<uint8_t*>(port + kT2HeldDown) = step->wire != 0 ? 1 : 0;
    }
    ++g_inputs;
    std::memcpy(g_payload.data(), data, 0x20);
    g_have_payload = true;
}
void __fastcall t2_pull(void* device, void* edx, int unused)
{
    reinterpret_cast<T2PullFn>(kT2Pull)(device, edx, unused);
    pad_read_done(reinterpret_cast<uintptr_t>(device));
}
void __fastcall t1_pull(void* device, void* edx, int unused)
{
    if (g_game == Game::kThug1 && twin_side::on() && read<int>(reinterpret_cast<uintptr_t>(device) + kT2PortNumber) == 0) {
        twin_side::neutralize(reinterpret_cast<uint8_t*>(reinterpret_cast<uintptr_t>(device) + kT2ControlData));
    }
    reinterpret_cast<T2PullFn>(kT1Pull)(device, edx, unused);
    pad_read_done(reinterpret_cast<uintptr_t>(device));
}
void frame_end();
// The main loop's pass (0x0044EEF0: the vblank counted, then the frame's work): the frame's end hooks first.
void __cdecl t2_refresh()
{
    reinterpret_cast<VoidFn>(kT2Refresh)();
    *reinterpret_cast<uint8_t*>(kT2AppActive) = 1; // (behind the user's windows: the game runs on)
    frame_end();
}

// --- THUG1 (round T1TWIN) ---
// The loop's pass ends (its frame length 0x00582AD0, the loop body's last call): the frame's end hooks.
uintptr_t g_t1_skater = 0; // the local skater's object (id 0), found each pass
int g_t1_updates = 0;               // object updates since the last status line
std::vector<uintptr_t> g_t1_seen;   // (the status line: the first objects updated, their ids)
void __cdecl t1_pass_end()
{
    reinterpret_cast<VoidFn>(kT1PassEnd)();
    twin_side::pass_end();
    twin_spots::pass_end(); // (round TWINSPOT: the spot pictures' step - off unless [spots] on=1)
    frame_end();
}
// The loop's message pump (PartyMod's): then the window counted active - the game runs on behind other windows (the
// loop sleeps while the byte is clear, and PartyMod clears it when its window loses the focus).
void __cdecl t1_pump()
{
    reinterpret_cast<VoidFn>(kT1Pump)();
    *reinterpret_cast<uint8_t*>(kT1AppActive) = 1;
}
// A composite object's update: the local skater's - not paused - begins the recorder's frame (the random streams
// noted, put in a replay) and ends it (the row).
void __fastcall t1_object_update(void* object, void* edx)
{
    const auto o = reinterpret_cast<uintptr_t>(object);
    ++g_t1_updates;
    if (read<uint32_t>(o + 0x14) < 0x100U && g_t1_seen.size() < 12 &&
        std::find(g_t1_seen.begin(), g_t1_seen.end(), o) == g_t1_seen.end()) {
        g_t1_seen.push_back(o);
    }
    // (the local skater: the object id 0 - the manager's lookup 0x0041FBB0 doesn't find it; its update does)
    const bool skater = o != 0 && read<uint32_t>(o + kT1ObjectId) == 0U && (read<uint32_t>(o + kT1ObjectFlags) & 1U) == 0U;
    if (skater) {
        g_t1_skater = o;
    }
    if (skater) {
        twin_side::skater_updating(o);
        if (!twin_side::skater_may_update()) {
            return; // (round T1TWIN3: the start gate - not before both games are there; the attempt is counted)
        }
        t2_frame_begins();
    }
    twin_side::object_update(o, true);
    reinterpret_cast<ThisFn>(kT1ObjectUpdate)(object, edx);
    twin_side::object_update(o, false);
    if (skater) {
        after_update(object);
    }
}

// The window: the reference build's is full screen, topmost, and takes the foreground. Here: a 640 x 480 window, never
// topmost, shown without activation (frame_end's place_window puts it on the second monitor, behind) - its device made
// windowed (below). The original's calls go through these (its import table's entries).
using CreateWindowExAFn = HWND(WINAPI*)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
using ShowWindowFn = BOOL(WINAPI*)(HWND, int);
using FindWindowExAFn = HWND(WINAPI*)(HWND, HWND, LPCSTR, LPCSTR);
CreateWindowExAFn g_create_window = nullptr;
ShowWindowFn g_show_window = nullptr;
HWND WINAPI t2_create_window(DWORD ex_style, LPCSTR class_name, LPCSTR title, DWORD style, int x, int y, int width,
                             int height, HWND parent, HMENU menu, HINSTANCE instance, LPVOID param)
{
    if (parent == nullptr && (style & WS_POPUP) != 0U) {
        ex_style &= ~static_cast<DWORD>(WS_EX_TOPMOST);
        style &= ~static_cast<DWORD>(WS_VISIBLE);
        width = 640;
        height = 480;
        logf("THUG2: its window made 640 x 480, not topmost, hidden until shown without activation");
    }
    return g_create_window(ex_style, class_name, title, style, x, y, width, height, parent, menu, instance, param);
}
BOOL WINAPI t2_show_window(HWND window, int how)
{
    if (window == read<HWND>(kT2Window) || read<HWND>(kT2Window) == nullptr) {
        if (how == SW_MINIMIZE || how == SW_MAXIMIZE || how == SW_SHOWMINIMIZED || how == SW_HIDE) {
            return TRUE; // (the window proc's activation changes - patched out too - and nothing else)
        }
        how = SW_SHOWNOACTIVATE;
    }
    return g_show_window(window, how);
}
BOOL WINAPI t2_no_foreground(HWND /*window*/) { return TRUE; }
HWND WINAPI t2_find_window(HWND /*parent*/, HWND /*after*/, LPCSTR /*class_name*/, LPCSTR /*title*/)
{
    return nullptr; // (the game's "already running" test: the user's THUG2 window isn't this one)
}

// An imported function's entry in the exe's import table, replaced.
void* hook_import(const char* dll, const char* name, const void* to)
{
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    const void* target = reinterpret_cast<const void*>(GetProcAddress(GetModuleHandleA(dll), name));
    for (auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); desc->Name != 0;
         ++desc) {
        if (_stricmp(reinterpret_cast<const char*>(base + desc->Name), dll) != 0) {
            continue;
        }
        for (auto* thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(base + desc->FirstThunk); thunk->u1.Function != 0;
             ++thunk) {
            if (reinterpret_cast<const void*>(thunk->u1.Function) == target) {
                void* old = reinterpret_cast<void*>(thunk->u1.Function);
                const auto to_value = static_cast<DWORD>(reinterpret_cast<uintptr_t>(to));
                write_code(reinterpret_cast<uintptr_t>(&thunk->u1.Function), &to_value, 4);
                return old;
            }
        }
    }
    logf("import %s!%s not found in the exe's table", dll, name);
    return nullptr;
}

// Bytes at `at` replaced, if they are `expected`.
bool patch_bytes(uintptr_t at, const std::vector<uint8_t>& expected, const std::vector<uint8_t>& to, const char* what)
{
    std::vector<uint8_t> have(expected.size());
    if (!read_bytes(at, have.data(), have.size()) || have != expected) {
        logf("patch refused: %s at 0x%08X has other bytes", what, static_cast<unsigned>(at));
        return false;
    }
    return write_code(at, to.data(), to.size());
}

struct ExeImage {
    uintptr_t code = 0;
    uintptr_t code_end = 0;
};
using Image = ExeImage;
ExeImage exe_image()
{
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + static_cast<uintptr_t>(dos->e_lfanew));
    return {base + nt->OptionalHeader.BaseOfCode, base + nt->OptionalHeader.BaseOfCode + nt->OptionalHeader.SizeOfCode};
}

bool install_thug2()
{
    bool ok = true;
    // the device windowed (0x004D871F: MOV [Windowed], EBX -> EAX, which holds 1), at the smallest size of its list -
    // 640 x 480 (0x004D8710: SUB ESI, EDX -> MOV ESI, ESI: the list's start 3 whatever the registry's resolution), and
    // the window not moved over the screen (0x004D8891-0x004D889E: SetWindowPos(HWND_TOP...) with its pushes, gone)
    ok = patch_bytes(0x004D8720, {0x1D}, {0x05}, "the device's Windowed") && ok;
    ok = patch_bytes(0x004D8710, {0x2B, 0xF2}, {0x8B, 0xF6}, "the device's size") && ok;
    ok = patch_bytes(0x004D8891, {0x6A, 0x04, 0x50, 0x51, 0x53, 0x53, 0x53, 0x52, 0xFF, 0x15, 0x20, 0x52, 0x64, 0x00},
                     std::vector<uint8_t>(14, 0x90), "the window's SetWindowPos") &&
         ok;
    // the window proc (0x004E16B0): WM_ACTIVATE no longer minimises / maximises the window, clears the active byte or
    // marks the device lost - the game runs behind the user's windows (0x004E1718 -> 0x004E1740, 0x004E1745 -> 0x004E1754)
    ok = patch_bytes(0x004E1718, {0xA1, 0x28, 0x6A, 0x7D, 0x00}, {0xEB, 0x26, 0x90, 0x90, 0x90}, "WM_ACTIVATE (inactive)") &&
         ok;
    ok = patch_bytes(0x004E1745, {0x8B, 0x0D, 0x28, 0x6A, 0x7D, 0x00}, {0xEB, 0x0D, 0x90, 0x90, 0x90, 0x90},
                     "WM_ACTIVATE (active)") &&
         ok;
    g_create_window = reinterpret_cast<CreateWindowExAFn>(
        hook_import("user32.dll", "CreateWindowExA", reinterpret_cast<const void*>(&t2_create_window)));
    g_show_window = reinterpret_cast<ShowWindowFn>(
        hook_import("user32.dll", "ShowWindow", reinterpret_cast<const void*>(&t2_show_window)));
    hook_import("user32.dll", "SetForegroundWindow", reinterpret_cast<const void*>(&t2_no_foreground));
    hook_import("user32.dll", "BringWindowToTop", reinterpret_cast<const void*>(&t2_no_foreground));
    hook_import("user32.dll", "FindWindowExA", reinterpret_cast<const void*>(&t2_find_window));
    ok = ok && g_create_window != nullptr && g_show_window != nullptr;
    *reinterpret_cast<uint8_t*>(kT2AppActive) = 1;
    // the recorder's own hooks
    const uintptr_t slot = kT2UpdateSlot;
    if (read<uintptr_t>(slot) != kT2Update) {
        logf("patch refused: the adjust-physics update's vtable slot 0x%08X isn't 0x%08X", static_cast<unsigned>(slot),
             static_cast<unsigned>(kT2Update));
        return false;
    }
    const auto to = static_cast<DWORD>(reinterpret_cast<uintptr_t>(&t2_update));
    ok = write_code(slot, &to, 4) && ok;
    if (read<uintptr_t>(kT2CoreUpdateSlot) != kT2CoreUpdate) {
        logf("patch refused: the core physics update's vtable slot 0x%08X isn't 0x%08X",
             static_cast<unsigned>(kT2CoreUpdateSlot), static_cast<unsigned>(kT2CoreUpdate));
        return false;
    }
    const auto core_to = static_cast<DWORD>(reinterpret_cast<uintptr_t>(&t2_core_update));
    ok = write_code(kT2CoreUpdateSlot, &core_to, 4) && ok;
    if (read<uintptr_t>(kT2WalkUpdateSlot) != kT2WalkUpdate) {
        logf("patch refused: the walk update's vtable slot 0x%08X isn't 0x%08X",
             static_cast<unsigned>(kT2WalkUpdateSlot), static_cast<unsigned>(kT2WalkUpdate));
        return false;
    }
    const auto walk_to = static_cast<DWORD>(reinterpret_cast<uintptr_t>(&t2_walk_update));
    ok = write_code(kT2WalkUpdateSlot, &walk_to, 4) && ok;
    ok = redirect(kT2PullJump, 0xE9, kT2Pull, reinterpret_cast<const void*>(&t2_pull), "the pad read") && ok;
    ok = redirect(kT2RefreshCall, 0xE8, kT2Refresh, reinterpret_cast<const void*>(&t2_refresh), "the vblank count") && ok;
    return ok;
}

// (round T1TWIN) THUG1: PartyMod makes the window (SDL - partymod.ini [Graphics] Windowed / ResolutionX / ResolutionY:
// the twin's launcher writes them into the copy's ini) - the recorder only keeps the game running unfocused.
bool install_thug1()
{
    bool ok = true;
    for (const uintptr_t call : kT1PullCalls) {
        ok = redirect(call, 0xE8, kT1Pull, reinterpret_cast<const void*>(&t1_pull), "the port's step") && ok;
    }
    ok = redirect(kT1PassEndCall, 0xE8, kT1PassEnd, reinterpret_cast<const void*>(&t1_pass_end), "the pass's end") && ok;
    ok = redirect(kT1PumpCall, 0xE8, kT1Pump, reinterpret_cast<const void*>(&t1_pump), "the message pump") && ok;
    twin_side::set_pump(reinterpret_cast<twin_side::PumpFn>(kT1Pump));
    // (every call of the object update: the object manager's pass and the few that update one object)
    const Image img = exe_image();
    int count = 0;
    for (uintptr_t at = img.code; at + 5 <= img.code_end; ++at) {
        if (*reinterpret_cast<const uint8_t*>(at) == 0xE8 &&
            at + 5 + static_cast<uintptr_t>(read<int32_t>(at + 1)) == kT1ObjectUpdate) {
            const auto rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&t1_object_update) - (at + 5));
            write_code(at + 1, &rel, 4);
            ++count;
        }
    }
    logf("THUG1: %d calls of the object update hooked", count);
    return ok && count > 0;
}

// THPS3's clock under the lock: the counter's start plus 1/60 s per frame end.
LARGE_INTEGER g_qpc_start{};
LARGE_INTEGER g_qpc_frequency{};
uint64_t g_virtual_frames = 0;
LARGE_INTEGER g_last_frame_end{}; // real time of the last frame end
// The clock moves 1/60 s a frame end - but loops that end no game frame (the intro movies, a level load) wait on it
// for real time to pass: past 50 ms with no frame end, it follows real time, and the next frame end keeps what passed.
uint64_t clock_stall(LONGLONG now)
{
    const LONGLONG idle = now - g_last_frame_end.QuadPart;
    const LONGLONG limit = g_qpc_frequency.QuadPart / 20;
    return idle > limit ? static_cast<uint64_t>(idle - limit) : 0U;
}
uint64_t __cdecl t3_clock()
{
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    if (!g_options.lock_60) {
        return static_cast<uint64_t>(now.QuadPart);
    }
    return static_cast<uint64_t>(g_qpc_start.QuadPart) +
           g_virtual_frames * static_cast<uint64_t>(g_qpc_frequency.QuadPart) / 60U + clock_stall(now.QuadPart);
}

// --- the frame's end ---
LARGE_INTEGER g_pace_next{};
void pace_60()
{
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const LONGLONG step = g_qpc_frequency.QuadPart / 60;
    if (g_pace_next.QuadPart == 0 || now.QuadPart - g_pace_next.QuadPart > step * 4) {
        g_pace_next.QuadPart = now.QuadPart;
    }
    g_pace_next.QuadPart += step;
    for (;;) {
        QueryPerformanceCounter(&now);
        const LONGLONG left = g_pace_next.QuadPart - now.QuadPart;
        if (left <= 0) {
            break;
        }
        const LONGLONG ms = left * 1000 / g_qpc_frequency.QuadPart;
        Sleep(ms > 2 ? static_cast<DWORD>(ms - 1) : 0);
    }
}

struct WindowFind {
    DWORD pid;
    HWND found;
};
BOOL CALLBACK find_window(HWND window, LPARAM data)
{
    auto* find = reinterpret_cast<WindowFind*>(data);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid == find->pid && IsWindowVisible(window) && GetWindow(window, GW_OWNER) == nullptr) {
        find->found = window;
        return FALSE;
    }
    return TRUE;
}
BOOL CALLBACK find_monitor(HMONITOR monitor, HDC, LPRECT, LPARAM data)
{
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoA(monitor, &info);
    if ((info.dwFlags & MONITORINFOF_PRIMARY) == 0U) {
        *reinterpret_cast<RECT*>(data) = info.rcWork;
        return FALSE;
    }
    return TRUE;
}
void place_window()
{
    static bool placed = false;
    if (placed || g_options.window_display != 2 || g_ticks % 30 != 0) {
        return;
    }
    WindowFind find{GetCurrentProcessId(), nullptr};
    EnumWindows(find_window, reinterpret_cast<LPARAM>(&find));
    if (find.found == nullptr) {
        return;
    }
    RECT work{};
    EnumDisplayMonitors(nullptr, nullptr, find_monitor, reinterpret_cast<LPARAM>(&work));
    if (work.right > work.left) {
        SetWindowPos(find.found, HWND_BOTTOM, work.left + 40, work.top + 40, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    } else {
        SetWindowPos(find.found, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
    }
    placed = true;
    logf("window placed (second monitor: %s)", work.right > work.left ? "yes" : "none - left where it is, behind");
}

using T2NewStructFn = void*(__cdecl*)();
using T2DeleteStructFn = void(__cdecl*)(void*);
using T2AddChecksumFn = void(__fastcall*)(void* self, void* edx, uint32_t name, uint32_t value);
using T2RunScriptFn = void(__cdecl*)(const char*, void*, void*, bool);
using T2SpawnScriptFn = void*(__cdecl*)(const char*, void*, uint32_t, void*, int, uint32_t, bool, bool, bool, bool);

void start_level_now()
{
    if (g_options.game_type.empty()) {
        g_options.game_type = "freeskate";
    }
    if (g_game == Game::kThug2) {
        // as our game's -level does (game/front_end/start_level.cpp): SetGameType freeskate, SetCurrentGameType, then
        // level_select_change_level level=<the level's load script> spawned
        const auto checksum = reinterpret_cast<ChecksumFn>(kT2Checksum);
        void* params = reinterpret_cast<T2NewStructFn>(kT2NewStruct)();
        reinterpret_cast<T2AddChecksumFn>(kT2AddChecksum)(params, nullptr, 0, checksum("freeskate"));
        reinterpret_cast<T2RunScriptFn>(kT2RunScript)("SetGameType", params, nullptr, false);
        reinterpret_cast<ThisFn>(kT2ClearStruct)(params, nullptr);
        reinterpret_cast<T2DeleteStructFn>(kT2DeleteStruct)(params);
        reinterpret_cast<T2RunScriptFn>(kT2RunScript)("SetCurrentGameType", nullptr, nullptr, false);
        params = reinterpret_cast<T2NewStructFn>(kT2NewStruct)();
        reinterpret_cast<T2AddChecksumFn>(kT2AddChecksum)(params, nullptr, checksum("level"),
                                                          checksum(g_options.level.c_str()));
        reinterpret_cast<T2SpawnScriptFn>(kT2SpawnScript)("level_select_change_level", params, 0, nullptr, 0, 0, false,
                                                          false, false, false);
        reinterpret_cast<ThisFn>(kT2ClearStruct)(params, nullptr);
        reinterpret_cast<T2DeleteStructFn>(kT2DeleteStruct)(params);
        logf("THUG2: SetGameType freeskate, SetCurrentGameType, level_select_change_level level=%s spawned",
             g_options.level.c_str());
        g_started_level = true;
        g_fire_tick = g_ticks;
        return;
    }
    if (g_game == Game::kThug1) {
        // (round T1TWIN) SetGameType, SetCurrentGameType (0x004F7FB0), then THUG1's change_level script with
        // level=<the level's load script> - as its level select runs it (the front end's menus closed by it)
        const uintptr_t skate = read<uintptr_t>(kT1SkateModule);
        const auto checksum = reinterpret_cast<ChecksumFn>(kT1Checksum);
        *reinterpret_cast<uint32_t*>(skate + kT1GameTypeOffset) = checksum(g_options.game_type.c_str());
        reinterpret_cast<ThisFn>(kT1SetCurrentGameType)(reinterpret_cast<void*>(skate), nullptr);
        auto* params = reinterpret_cast<uint32_t*>(reinterpret_cast<void*(__cdecl*)(int)>(kT1Alloc)(4));
        *params = 0; // (the structure's constructor 0x00430620: no first component)
        using AddFn = void(__fastcall*)(void* self, void* edx, const char* name, uint32_t value);
        using RunFn = void(__cdecl*)(const char*, void*, void*, int);
        if (!g_options.skater.empty()) {
            // (round T1SKATER: the twin's skater - the same one our side chooses from THUG1's roster)
            reinterpret_cast<AddFn>(kT1AddChecksum)(params, nullptr, "name", checksum(g_options.skater.c_str()));
            reinterpret_cast<RunFn>(kT1RunScript)("load_pro_skater", params, nullptr, 0);
            reinterpret_cast<ThisFn>(kT1ClearStruct)(params, nullptr);
            logf("THUG1: load_pro_skater name=%s run", g_options.skater.c_str());
        }
        reinterpret_cast<AddFn>(kT1AddChecksum)(params, nullptr, "level", checksum(g_options.level.c_str()));
        reinterpret_cast<RunFn>(kT1RunScript)("change_level", params, nullptr, 0);
        reinterpret_cast<ThisFn>(kT1ClearStruct)(params, nullptr);
        reinterpret_cast<void(__cdecl*)(void*)>(kT1Free)(params);
        logf("THUG1: SetGameType %s, SetCurrentGameType, change_level level=%s run", g_options.game_type.c_str(),
             g_options.level.c_str());
        g_started_level = true;
        g_fire_tick = g_ticks;
        return;
    }
    if (g_game == Game::kThps3) {
        const uintptr_t skate = read<uintptr_t>(kT3SkateModule);
        const auto checksum = reinterpret_cast<ChecksumFn>(kT3Checksum);
        *reinterpret_cast<uint32_t*>(skate + kT3GameTypeOffset) = checksum(g_options.game_type.c_str());
        *reinterpret_cast<uint32_t*>(skate + kT3RequestedLevelOffset) = checksum(g_options.level.c_str());
        // levelmenu.qb's immediately_start_game: request_level, then start_game (set_network_mode no_net_mode,
        // SetServerMode On, setcurrentgametype, setgamestate On, LaunchMenuScreen game_menu not_active)
        reinterpret_cast<T3RunScriptFn>(kT3RunScript)("start_game", nullptr, nullptr, nullptr);
        logf("THPS3: SetGameType %s, request_level %s, start_game run", g_options.game_type.c_str(),
             g_options.level.c_str());
    } else {
        const uintptr_t skate = read<uintptr_t>(kT4SkateModule);
        const auto checksum = reinterpret_cast<ChecksumFn>(kT4Checksum);
        *reinterpret_cast<uint32_t*>(skate + kT4GameTypeOffset) = checksum(g_options.game_type.c_str());
        reinterpret_cast<ThisFn>(kT4SetCurrentGameType)(reinterpret_cast<void*>(skate), nullptr);
        if (!g_options.skater.empty()) {
            // (round TWINTH4: the twin's skater - THPS4's own load_pro_skater name=<skater>, as its skater select runs
            // it - before the level; a script structure is {first, last} components, cleared by 0x004159E0)
            std::array<uint32_t, 2> params{};
            using AddFn = void(__fastcall*)(void* self, void* edx, const char* name, uint32_t value);
            using RunFn = void(__cdecl*)(const char*, void*, void*, int);
            reinterpret_cast<AddFn>(kT4AddChecksum)(params.data(), nullptr, "name", checksum(g_options.skater.c_str()));
            reinterpret_cast<RunFn>(kT4RunScript)("load_pro_skater", params.data(), nullptr, 0);
            reinterpret_cast<ThisFn>(kT4ClearStruct)(params.data(), nullptr);
            logf("THPS4: load_pro_skater name=%s run", g_options.skater.c_str());
        }
        reinterpret_cast<ThisArgFn>(kT4ChangeLevel)(reinterpret_cast<void*>(skate), nullptr,
                                                    checksum(g_options.level.c_str()));
        logf("THPS4: SetGameType %s, SetCurrentGameType, Skate::ChangeLevel %s", g_options.game_type.c_str(),
             g_options.level.c_str());
    }
    g_started_level = true;
    g_fire_tick = g_ticks;
}

void frame_end()
{
    ++g_ticks;
    if (g_ticks % 120 == 0 && g_game == Game::kThug1) {
        const auto o = g_t1_skater;
        logf("status tick %d: %d skater updates, %d pad reads, phase %d, skater 0x%08X id %u pos %.1f %.1f %.1f vel? %.2f "
             "%.2f %.2f level 0x%08x",
             g_ticks, g_updates, g_inputs, static_cast<int>(g_phase), static_cast<unsigned>(o), read<uint32_t>(o + 0x14),
             static_cast<double>(read<float>(o + 0x40)), static_cast<double>(read<float>(o + 0x44)),
             static_cast<double>(read<float>(o + 0x48)), static_cast<double>(read<float>(o + 0xA0)),
             static_cast<double>(read<float>(o + 0xA4)), static_cast<double>(read<float>(o + 0xA8)),
             read<uint32_t>(read<uintptr_t>(kT1SkateModule) + kT1LevelOffset));
        std::string seen;
        for (const uintptr_t object : g_t1_seen) {
            char text[48];
            std::snprintf(text, sizeof(text), " %08X:%08X", static_cast<unsigned>(object), read<uint32_t>(object + 0x14));
            seen += text;
        }
        logf("  %d object updates; objects%s; manager 0x%08X", g_t1_updates, seen.c_str(),
             static_cast<unsigned>(read<uintptr_t>(kT1ObjectManager)));
        g_t1_updates = 0;
        g_t1_seen.clear();
    } else if (g_ticks % 120 == 0 && g_game == Game::kThug2) {
        const uintptr_t object = read<uintptr_t>(reinterpret_cast<uintptr_t>(g_skater) + 0x0C);
        logf("status tick %d: %d skater updates, %d pad reads, phase %d, skater %p pos %.1f %.1f %.1f", g_ticks,
             g_updates, g_inputs, static_cast<int>(g_phase), g_skater,
             static_cast<double>(read<float>(object + 0x4C)), static_cast<double>(read<float>(object + 0x50)),
             static_cast<double>(read<float>(object + 0x54)));
    } else if (g_ticks % 120 == 0) {
        const auto sk = reinterpret_cast<uintptr_t>(g_skater);
        const uintptr_t phys = g_game == Game::kThps4 ? read<uintptr_t>(sk + 0x634) : sk;
        const uint32_t pos_at = g_game == Game::kThps4 ? 0 : 0x18;
        logf("status tick %d: %d skater updates, %d input steps, phase %d, skater %p pos %.1f %.1f %.1f state %d "
             "disp %.1f %.1f %.1f",
             g_ticks, g_updates, g_inputs, static_cast<int>(g_phase), g_skater,
             static_cast<double>(read<float>(phys + pos_at)), static_cast<double>(read<float>(phys + pos_at + 4)),
             static_cast<double>(read<float>(phys + pos_at + 8)),
             read<int>(sk + (g_game == Game::kThps4 ? 0x3520 : 0x8498)), static_cast<double>(read<float>(sk + 0x354)),
             static_cast<double>(read<float>(sk + 0x358)), static_cast<double>(read<float>(sk + 0x35C)));
    }
    if (g_options.mute && g_ticks % 60 == 1 && g_ticks < 60 * 120) {
        waveOutSetVolume(nullptr, 0); // (the process's audio session: its volume)
    }
    place_window();
    // the level, straight from the front end
    // (THUG2: the front end is up once its skater updates - the skate shop's - then start_delay frames on; THUG1: once its
    // skate module has a level - the front end's)
    const uintptr_t skate = g_game == Game::kThug2   ? (g_updates > 0 ? 1U : 0U)
                            : g_game == Game::kThug1 ? (read<uint32_t>(read<uintptr_t>(kT1SkateModule) + kT1LevelOffset) != 0U ? 1U : 0U)
                                                     : read<uintptr_t>(g_game == Game::kThps3 ? kT3SkateModule : kT4SkateModule);
    if (!g_started_level && !g_options.level.empty()) {
        if (skate != 0 && g_skate_seen_tick < 0) {
            g_skate_seen_tick = g_ticks;
        }
        if (g_skate_seen_tick >= 0 && g_ticks - g_skate_seen_tick >= g_options.start_delay) {
            start_level_now();
        }
    }
    // F9: a run started / stopped by hand (record=hotkey)
    static bool f9_was = false;
    const bool f9 = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
    if (f9 && !f9_was && g_options.record == "hotkey" && GetForegroundWindow() != nullptr) {
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        if (pid == GetCurrentProcessId()) {
            if (g_phase == Phase::kRecording) {
                end_run("F9");
                g_phase = Phase::kIdle;
            } else if (g_skater != nullptr) {
                begin_run();
                g_phase = Phase::kRecording;
            }
        }
    }
    f9_was = f9;
    if (g_phase == Phase::kWaitLevel && g_fire_tick >= 0 && g_options.level_wait > 0 &&
        g_ticks - g_fire_tick >= g_options.level_wait) {
        logf("level_wait: %d frames since the level was started - taken as up", g_options.level_wait);
        g_phase = Phase::kSettle;
        g_settle = 0;
    }
    if (g_phase == Phase::kRecording && g_ticks - g_last_update_tick > 600) {
        end_run("the skater stopped updating (level left)");
    }
    // (THUG2 needs no lock: its main loop counts one vblank a pass and its skater's frame is the slow-motion factor x
    // 1/60 s whatever the real time - only paced, so the window isn't run at the monitor's rate)
    if (g_game == Game::kThug1) {
        // (its loop paces itself - kT1PullCalls' comment)
    } else if (g_game == Game::kThug2) {
        if (g_options.lock_60) {
            pace_60();
        }
    } else if (g_options.lock_60) {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        g_qpc_start.QuadPart += static_cast<LONGLONG>(clock_stall(now.QuadPart));
        ++g_virtual_frames;
        if (g_game == Game::kThps3) {
            *reinterpret_cast<uint32_t*>(kT3FrameMs) = kT3FrameMs60;
        } else {
            *reinterpret_cast<float*>(kT4VblankLength) = 4.0F * read<float>(kT4VblankFactor);
        }
        pace_60();
        QueryPerformanceCounter(&g_last_frame_end);
    }
}

// (round TWINTH12) The twin's pass count moved from the frame timer's tail to the loop's first walk: THPS3's render
// callback isn't reached in every pass (a level's start ran several passes' script work - SkatersAreReady's waits,
// RestartLevel, ResetSkaters - inside one counted pass).
void __cdecl t3_frame_tail()
{
    reinterpret_cast<VoidFn>(kT3Timer)();
    frame_end();
}
void __fastcall t3_first_walk(void* loop, void* /*edx*/, int flag)
{
    twin_side::pass_end();
    twin_spots::pass_end(); // (round TWINSPOT: the spot pictures' step - off unless [spots] on=1)
    reinterpret_cast<void(__fastcall*)(void*, void*, int)>(kT3ListWalk)(loop, nullptr, flag);
}
// (round PHYS20) THPS4's vblank count one a frame under lock_60 (kT4VblankStepCall): the count the loop's catch-up
// left replaced by a fixed count at the first pass the hook sees (kT4VblankBase - the recorder comes in a few dozen
// passes after the start-up 0x00543BA0 zeroed it: the count only moves on) plus the passes since, then the game's own
// step. Not from the count then: the ms clock truncates count x 1000 / 60, so the same frames apart from another start
// count differ by a ms now and then (two runs whose counts began 2 apart: a jump held 1 ms longer, its speed 0.3 off at
// t4c_goal's 1797).
constexpr uint64_t kT4VblankBase = 1000;
std::array<uint64_t, 2> g_t4_vblanks{};
void __cdecl t4_vblank_step()
{
    if (g_options.lock_60) {
        auto* counts = reinterpret_cast<uint64_t*>(kT4VblankCount);
        if (g_t4_vblanks[0] == 0) {
            g_t4_vblanks = {kT4VblankBase, kT4VblankBase};
        }
        ++g_t4_vblanks[0];
        ++g_t4_vblanks[1];
        counts[0] = g_t4_vblanks[0];
        counts[1] = g_t4_vblanks[1];
    }
    reinterpret_cast<VoidFn>(kT4VblankStep)();
}

void __cdecl t4_frame_length()
{
    reinterpret_cast<VoidFn>(kT4FrameLength)();
    twin_side::pass_end();
    twin_spots::pass_end(); // (round TWINSPOT: the spot pictures' step - off unless [spots] on=1)
    frame_end();
}

bool load_field_list(const char* file)
{
    const std::string path = g_dll_dir + "\\" + file;
    FILE* in = std::fopen(path.c_str(), "rb");
    if (in == nullptr) {
        logf("can't open %s", path.c_str());
        return false;
    }
    std::string text;
    char buffer[4096];
    size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof(buffer), in)) > 0) {
        text.append(buffer, got);
    }
    std::fclose(in);
    std::string error;
    if (!physrec::parse_fields(text, &g_fields, &error)) {
        logf("%s: %s", path.c_str(), error.c_str());
        return false;
    }
    logf("%s: %zu fields, %zu dumps", file, g_fields.fields.size(), g_fields.dumps.size());
    return true;
}

// (round PHYS10) skip_movies: the game's PlayMovie script command found by its name in the command table (the
// "PlayMovie" string, the table entry pointing at it, the function beside it in the code) and made to return true at
// once (MOV AL,1 / RET - the commands are cdecl, the caller pops): the start-up logos and intros, and any movie a
// level plays, are not shown. In memory only.
bool patch_command(const char* command, const uint8_t* code, size_t bytes);
void skip_movies()
{
    static const uint8_t kTrue[] = {0xB0, 0x01, 0xC3}; // MOV AL,1 / RET
    patch_command("PlayMovie", kTrue, sizeof(kTrue));
}
// (round TWINTH22) skip_intro: ShouldRunIntroScript returns false (XOR AL,AL / RET) - THPS3's level intro not run.
void skip_intro()
{
    static const uint8_t kFalse[] = {0x32, 0xC0, 0xC3};
    patch_command("ShouldRunIntroScript", kFalse, sizeof(kFalse));
}
// A script command found by its name in the command table and its first bytes made `code` (true: patched).
bool patch_command(const char* command, const uint8_t* code, size_t bytes)
{
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + static_cast<uintptr_t>(dos->e_lfanew));
    const uintptr_t end = base + nt->OptionalHeader.SizeOfImage;
    const uintptr_t code_start = base + nt->OptionalHeader.BaseOfCode;
    const uintptr_t code_end = code_start + nt->OptionalHeader.SizeOfCode;
    const size_t name_size = std::strlen(command) + 1;
    const auto readable = [](uintptr_t at) {
        MEMORY_BASIC_INFORMATION info{};
        return VirtualQuery(reinterpret_cast<const void*>(at), &info, sizeof(info)) != 0 && info.State == MEM_COMMIT &&
               (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0U;
    };
    uintptr_t name = 0;
    for (uintptr_t at = base; at + name_size < end && name == 0; at += 0x1000) {
        if (!readable(at)) {
            continue;
        }
        const auto* page = reinterpret_cast<const char*>(at);
        for (size_t i = 0; i + name_size <= 0x1000 && at + i + name_size < end; ++i) {
            if (std::memcmp(page + i, command, name_size) == 0 && (i == 0 || page[i - 1] == '\0')) {
                name = at + i;
                break;
            }
        }
    }
    uintptr_t function = 0;
    for (uintptr_t at = base; name != 0 && function == 0 && at + 8 < end; at += 4) {
        if ((at & 0xFFFU) == 0 && !readable(at)) {
            at += 0x1000 - 4;
            continue;
        }
        if (read<uintptr_t>(at) != name) {
            continue;
        }
        for (const uintptr_t candidate : {read<uintptr_t>(at + 4), read<uintptr_t>(at - 4)}) {
            if (candidate >= code_start && candidate < code_end) {
                function = candidate;
                break;
            }
        }
    }
    if (function == 0) {
        logf("patch_command: the %s command wasn't found - left as it is", command);
        return false;
    }
    const bool done = write_code(function, code, bytes);
    logf(done ? "patch_command: %s (0x%08X) returns at once" : "patch_command: %s (0x%08X) couldn't be patched", command,
         static_cast<unsigned>(function));
    return done;
}

// The ini the twin's [twin] section is read from: PHYSREC_INI's, else physrec.ini beside the DLL.
std::string twin_ini()
{
    std::array<char, 1024> env{};
    return GetEnvironmentVariableA("PHYSREC_INI", env.data(), static_cast<DWORD>(env.size())) > 0 ? std::string(env.data())
                                                                                                  : g_dll_dir + "\\physrec.ini";
}

// (round TWINTH4) THPS3's script update 0x00427940 (fastcall (script)) wrapped: THPS3 keeps no running-script global,
// so the twin's keyed random streams learn the running script here (twin_side::script_running).
constexpr uintptr_t kT3ScriptUpdate = 0x00427940;
constexpr uintptr_t kT3ScriptUpdateJump = 0x004ACFCD; // (its one tail jump - the rest are CALLs)
uint32_t __fastcall t3_script_update(void* script)
{
    twin_side::script_running(reinterpret_cast<uintptr_t>(script), true);
    const uint32_t result = reinterpret_cast<uint32_t(__fastcall*)(void*)>(kT3ScriptUpdate)(script);
    twin_side::script_running(reinterpret_cast<uintptr_t>(script), false);
    return result;
}
// (round TWINTH4) The twin's THPS side: the shared layer with the game's profile, then what it needs of the hooks here.
void install_twin_thps()
{
    const bool t3 = g_game == Game::kThps3;
    // (round TWINSPOT) the spot pictures - their own run, no twin session ([spots] on=1)
    if (twin_spots::install(t3 ? twin_profiles::thps3() : twin_profiles::thps4(), twin_ini(), &logf)) {
        return;
    }
    if (!twin_side::install(t3 ? twin_profiles::thps3() : twin_profiles::thps4(), twin_ini(), g_options.out_dir, &logf)) {
        return;
    }
    if (t3) {
        twin_side::redirect_calls(kT3ScriptUpdate, reinterpret_cast<const void*>(&t3_script_update), "THPS3's script update");
        redirect(kT3ScriptUpdateJump, 0xE9, kT3ScriptUpdate, reinterpret_cast<const void*>(&t3_script_update),
                 "THPS3's script update (its tail jump)");
    }
    // (the object id offset the profile takes - logged at the skater's first update: the skater's id is 0)
}

void install()
{
    if (!g_options.watch.empty()) {
        AddVectoredExceptionHandler(1, watch_handler);
    }
    QueryPerformanceFrequency(&g_qpc_frequency);
    QueryPerformanceCounter(&g_qpc_start);
    g_last_frame_end = g_qpc_start;
    // which game: the skater update's call site
    uint8_t op = 0;
    if (read_bytes(kT3UpdateCall, &op, 1) && op == 0xE8 &&
        kT3UpdateCall + 5 + static_cast<uintptr_t>(read<int32_t>(kT3UpdateCall + 1)) == kT3Update) {
        g_game = Game::kThps3;
    } else if (read_bytes(kT4UpdateCall, &op, 1) && op == 0xE8 &&
               kT4UpdateCall + 5 + static_cast<uintptr_t>(read<int32_t>(kT4UpdateCall + 1)) == kT4Update) {
        g_game = Game::kThps4;
    } else if (read<uintptr_t>(kT2UpdateSlot) == kT2Update && read_bytes(kT2RefreshCall, &op, 1) && op == 0xE8 &&
               kT2RefreshCall + 5 + static_cast<uintptr_t>(read<int32_t>(kT2RefreshCall + 1)) == kT2Refresh) {
        g_game = Game::kThug2;
    } else if (read_bytes(kT1PullCalls[0], &op, 1) && op == 0xE8 &&
               kT1PullCalls[0] + 5 + static_cast<uintptr_t>(read<int32_t>(kT1PullCalls[0] + 1)) == kT1Pull &&
               read<uint32_t>(0x00403405) == 0x12B9B0A1) {
        g_game = Game::kThug1; // (the port step's call, and Rnd's seed 0x00403400 with its mul word)
    }
    if (g_game == Game::kNone) {
        logf("not THPS3.exe, THPS4.exe, THUG2's reference build or THUG1's PartyMod build as known (the skater update differs): nothing patched");
        return;
    }
    logf("game: %s", game_name());
    if (!load_field_list(g_game == Game::kThps3   ? "thps3.fields"
                         : g_game == Game::kThug2 ? "thug2.fields"
                         : g_game == Game::kThug1 ? "thug1.fields"
                                                  : "thps4.fields")) {
        return;
    }
    if (!g_options.replay.empty()) {
        if (!load_replay(g_options.replay)) {
            return;
        }
    } else if (!g_options.script.empty() && !load_script(g_options.script)) {
        return;
    }
    if (!g_options.settle_script.empty() &&
        !load_script_into(g_options.settle_script, &g_settle_script, &g_settle_script_total)) {
        return;
    }
    bool ok = true;
    if (g_options.skip_movies) {
        skip_movies();
    }
    if (g_options.skip_intro && g_game == Game::kThps3) {
        skip_intro();
    }
    if (g_game == Game::kThug2) {
        ok = install_thug2();
    } else if (g_game == Game::kThug1) {
        ok = install_thug1();
        if (!twin_spots::install(twin_profiles::thug1(), twin_ini(), &logf)) { // (round TWINSPOT: refused - no spot pieces)
            twin_side::install(twin_profiles::thug1(), twin_ini(), g_options.out_dir, &logf);
        }
    } else if (g_game == Game::kThps3) {
        ok = ok && redirect(kT3UpdateCall, 0xE8, kT3Update, reinterpret_cast<const void*>(&t3_update), "skater update");
        ok = ok && redirect(kT3InputCall, 0xE8, kT3Input, reinterpret_cast<const void*>(&t3_input), "skater input");
        ok = ok &&
             redirect(kT3DispatchCall, 0xE8, kT3Dispatch, reinterpret_cast<const void*>(&t3_dispatch), "pad handlers");
        ok = ok && redirect(kT3DispatchPlayCall, 0xE8, kT3Dispatch, reinterpret_cast<const void*>(&t3_dispatch),
                            "pad handlers (playback)");
        ok = ok && redirect(kT3TimerJump, 0xE9, kT3Timer, reinterpret_cast<const void*>(&t3_frame_tail), "frame timer");
        ok = ok && redirect(kT3FirstWalkCall, 0xE8, kT3ListWalk, reinterpret_cast<const void*>(&t3_first_walk),
                            "the main loop's first walk");
        ok = ok && replace_function(kT3Clock, {0x83, 0xEC, 0x08, 0x8D, 0x44}, reinterpret_cast<const void*>(&t3_clock),
                                    "clock");
    } else {
        ok = ok && redirect(kT4UpdateCall, 0xE8, kT4Update, reinterpret_cast<const void*>(&t4_update), "skater update");
        ok = ok && redirect(kT4InputCall, 0xE8, kT4Input, reinterpret_cast<const void*>(&t4_input), "skater input");
        ok = ok &&
             redirect(kT4DispatchCall, 0xE8, kT4Dispatch, reinterpret_cast<const void*>(&t4_dispatch), "pad handlers");
        ok = ok && redirect(kT4DispatchPlayCall, 0xE8, kT4Dispatch, reinterpret_cast<const void*>(&t4_dispatch),
                            "pad handlers (playback)");
        ok = ok && redirect(kT4FrameLengthCall, 0xE8, kT4FrameLength, reinterpret_cast<const void*>(&t4_frame_length),
                            "frame length");
        ok = ok && redirect(kT4VblankStepCall, 0xE8, kT4VblankStep, reinterpret_cast<const void*>(&t4_vblank_step),
                            "vblank count");
    }
    if (g_game == Game::kThps3 || g_game == Game::kThps4) {
        install_twin_thps();
    }
    logf(ok ? "hooks in place (record=%s, level=%s, lock_60=%d)"
            : "a hook failed - see above (record=%s level=%s lock=%d)",
         g_options.record.c_str(), g_options.level.c_str(), g_options.lock_60 ? 1 : 0);
    g_phase = g_options.record == "hotkey" ? Phase::kIdle : Phase::kWaitLevel;
}

} // namespace

// (round T1TWIN) the game's faults logged - the first few first-chance access violations and the like (the game may
// handle some itself), with the stack's words that point into the exe or this DLL - and the process's end.
LONG CALLBACK fault_logger(EXCEPTION_POINTERS* info)
{
    static int logged = 0;
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    if ((code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_STACK_OVERFLOW &&
         code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != 0xC0000409U) ||
        logged >= 8) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    ++logged;
    const CONTEXT* c = info->ContextRecord;
    logf("FAULT 0x%08lX at 0x%08lX (address 0x%08lX) eax %08lX ebx %08lX ecx %08lX edx %08lX esi %08lX edi %08lX esp %08lX",
         code, c->Eip,
         info->ExceptionRecord->NumberParameters > 1 ? static_cast<unsigned long>(info->ExceptionRecord->ExceptionInformation[1]) : 0UL,
         c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Esp);
    std::string stack = "  stack:";
    for (int i = 0, found = 0; i < 512 && found < 16; ++i) {
        const auto word = read<uint32_t>(c->Esp + static_cast<uint32_t>(i) * 4U);
        HMODULE module = nullptr;
        if (word > 0x10000 && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                                 reinterpret_cast<LPCSTR>(static_cast<uintptr_t>(word)), &module)) {
            std::array<char, MAX_PATH> name{};
            GetModuleFileNameA(module, name.data(), static_cast<DWORD>(name.size()));
            const char* base = std::strrchr(name.data(), '\\');
            char text[96];
            std::snprintf(text, sizeof(text), " %s+%X", base != nullptr ? base + 1 : name.data(),
                          static_cast<unsigned>(word - reinterpret_cast<uintptr_t>(module)));
            stack += text;
            ++found;
        }
    }
    logf("%s", stack.c_str());
    return EXCEPTION_CONTINUE_SEARCH;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID /*reserved*/)
{
    if (reason == DLL_PROCESS_DETACH) {
        twin_side::process_ends();
        logf("the process ends (tick %d)", g_ticks);
        return TRUE;
    }
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        std::array<char, MAX_PATH> path{};
        GetModuleFileNameA(instance, path.data(), static_cast<DWORD>(path.size()));
        g_dll_dir = path.data();
        g_dll_dir.resize(g_dll_dir.find_last_of("\\/"));
        read_options();
        AddVectoredExceptionHandler(0, fault_logger);
        install();
    }
    return TRUE;
}
