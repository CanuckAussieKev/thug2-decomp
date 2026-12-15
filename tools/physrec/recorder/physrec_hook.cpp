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
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <string>
#include <vector>

#include "physrec_fields.h"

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
    std::string name;   // the run's file name (default: <game>_<level>_<date>_<time>)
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
    o.name = ini_text(path, "name", "");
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
enum class Game : uint8_t { kNone, kThps3, kThps4 };
Game g_game = Game::kNone;
const char* game_name() { return g_game == Game::kThps3 ? "THPS3" : g_game == Game::kThps4 ? "THPS4" : "?"; }

// THPS3.exe
constexpr uintptr_t kT3UpdateCall = 0x0049936A, kT3Update = 0x004A8620;
constexpr uintptr_t kT3InputCall = 0x00498F38, kT3Input = 0x00498800;
constexpr uintptr_t kT3TimerJump = 0x004F9462, kT3Timer = 0x00409970;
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
constexpr uintptr_t kT4VblankLength = 0x00B1F310;
constexpr uintptr_t kT4VblankFactor = 0x00589808; // 0x00543CA0: sum of the 4 frames' vblanks x this
constexpr uintptr_t kT4SkateModule = 0x00AB5B48;
constexpr uintptr_t kT4Checksum = 0x00413EB0;           // cdecl (const char*)
constexpr uintptr_t kT4SetCurrentGameType = 0x004FA6F0; // thiscall (skate) - SetCurrentGameType 0x0050DB80
constexpr uintptr_t kT4ChangeLevel = 0x004FA910;        // thiscall (skate, level) - "Skate::ChangeLevel(%d)"
constexpr uint32_t kT4GameTypeOffset = 0x514;           // 0x004FB320 (SetGameType)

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
    uint16_t wire = 0; // PS2 wire order: 0 select, 1 L3, 2 R3, 3 start, 4 up, 5 right, 6 down, 7 left, 8 L2, 9 R2,
                       // 10 L1, 11 R1, 12 triangle, 13 circle, 14 cross, 15 square
    uint8_t lx = 0x80, ly = 0x80, rx = 0x80, ry = 0x80;
};
std::vector<ScriptStep> g_script;
int g_script_total = 0;

int wire_bit(const std::string& name)
{
    static const char* const kNames[16] = {"select", "l3", "r3", "start", "up",       "right",  "down",  "left",
                                           "l2",     "r2", "l1", "r1",    "triangle", "circle", "cross", "square"};
    for (int i = 0; i < 16; ++i) {
        if (name == kNames[i]) {
            return i;
        }
    }
    return -1;
}

bool load_script(const std::string& path)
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
            step.wire = static_cast<uint16_t>(step.wire | (1U << bit));
        }
        g_script.push_back(step);
        g_script_total += step.frames;
    }
    std::fclose(file);
    logf("input script %s: %zu steps, %d frames", path.c_str(), g_script.size(), g_script_total);
    return true;
}
const ScriptStep* script_step_at(int frame)
{
    for (const ScriptStep& step : g_script) {
        if (frame < step.frames) {
            return &step;
        }
        frame -= step.frames;
    }
    return nullptr;
}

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
        step.wire = static_cast<uint16_t>(g_replay.value(r, "in.buttons"));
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
constexpr size_t kPayloadBytes = 0x30;
constexpr uint32_t kPayloadButtons = 0x14;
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
std::array<uint32_t, 6> g_random_before{};
int g_updates = 0;
int g_inputs = 0;
void* g_skater = nullptr;
std::array<uint8_t, kPayloadBytes> g_payload{};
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
    if (const std::string skater = skater_json(); !skater.empty()) {
        header += ",\"skater\":" + skater;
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

void write_row(void* skater)
{
    std::map<std::string, uintptr_t> bases{{"skater", reinterpret_cast<uintptr_t>(skater)}, {"global", 0}};
    std::string row = std::to_string(g_frame);
    char text[48];
    std::snprintf(text, sizeof(text), "\t%.9g", g_time);
    row += text;
    const uint8_t* p = g_payload.data();
    std::snprintf(text, sizeof(text), "\t%u\t%u\t%u\t%u\t%u",
                  static_cast<unsigned>(g_have_payload ? wire_from_payload(p) : 0), static_cast<unsigned>(p[0]),
                  static_cast<unsigned>(p[1]), static_cast<unsigned>(p[2]), static_cast<unsigned>(p[3]));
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
    g_have_payload = payload != 0 && read_bytes(payload, g_payload.data(), g_payload.size());
}

void inject_script(void* handler)
{
    // (replay=: frame 0's pad is not played - the update that makes frame 0 reads the pad before the run, as our
    // replayer's does: the run's state is put after it. Played so, the original itself parts from a hotkey run at its
    // first press that the pad's history before frame 0 decides - user_foundry, round PHYS6.)
    if (g_script.empty() || (g_phase != Phase::kRecording && g_phase != Phase::kTail)) {
        return;
    }
    const ScriptStep* step = g_phase == Phase::kRecording ? script_step_at(g_frame) : nullptr;
    ScriptStep neutral;
    if (step == nullptr) {
        step = &neutral;
    }
    const uintptr_t payload = read<uintptr_t>(reinterpret_cast<uintptr_t>(handler) + 0x18);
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
    const uint32_t buttons = payload_buttons_from_wire(step->wire);
    std::memcpy(p + kPayloadButtons, &buttons, 4);
}

uint32_t __fastcall t3_input(void* skater, void* edx, int mode, void* handler)
{
    inject_script(handler);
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
    inject_script(handler);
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
// The run's random streams as its update `row` found them, put before this game's update `row`.
void put_replay_random(size_t row)
{
    if (!g_replay.has("rng.0")) {
        return;
    }
    const std::array<uintptr_t, 6>& words = g_game == Game::kThps3 ? kT3Random : kT4Random;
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
    if (g_fire_tick >= 0 && g_ticks > g_fire_tick && moved > 300.0F) {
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
        }
        return;
    }
    if (g_phase == Phase::kSettle) {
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
            put_replay_random(source_row); // (a scripted pad: only the streams the run's next update found)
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

void __fastcall t3_update(void* skater)
{
    note_random(kT3Random);
    reinterpret_cast<UpdateFn>(kT3Update)(skater);
    after_update(skater);
}
void __fastcall t4_update(void* skater)
{
    note_random(kT4Random);
    reinterpret_cast<UpdateFn>(kT4Update)(skater);
    after_update(skater);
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

void start_level_now()
{
    if (g_game == Game::kThps3) {
        const uintptr_t skate = read<uintptr_t>(kT3SkateModule);
        const auto checksum = reinterpret_cast<ChecksumFn>(kT3Checksum);
        *reinterpret_cast<uint32_t*>(skate + kT3GameTypeOffset) = checksum("freeskate");
        *reinterpret_cast<uint32_t*>(skate + kT3RequestedLevelOffset) = checksum(g_options.level.c_str());
        // levelmenu.qb's immediately_start_game: request_level, then start_game (set_network_mode no_net_mode,
        // SetServerMode On, setcurrentgametype, setgamestate On, LaunchMenuScreen game_menu not_active)
        reinterpret_cast<T3RunScriptFn>(kT3RunScript)("start_game", nullptr, nullptr, nullptr);
        logf("THPS3: SetGameType freeskate, request_level %s, start_game run", g_options.level.c_str());
    } else {
        const uintptr_t skate = read<uintptr_t>(kT4SkateModule);
        const auto checksum = reinterpret_cast<ChecksumFn>(kT4Checksum);
        *reinterpret_cast<uint32_t*>(skate + kT4GameTypeOffset) = checksum("freeskate");
        reinterpret_cast<ThisFn>(kT4SetCurrentGameType)(reinterpret_cast<void*>(skate), nullptr);
        reinterpret_cast<ThisArgFn>(kT4ChangeLevel)(reinterpret_cast<void*>(skate), nullptr,
                                                    checksum(g_options.level.c_str()));
        logf("THPS4: SetGameType freeskate, SetCurrentGameType, Skate::ChangeLevel %s", g_options.level.c_str());
    }
    g_started_level = true;
    g_fire_tick = g_ticks;
}

void frame_end()
{
    ++g_ticks;
    if (g_ticks % 120 == 0) {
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
    const uintptr_t skate = read<uintptr_t>(g_game == Game::kThps3 ? kT3SkateModule : kT4SkateModule);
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
    if (g_options.lock_60) {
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

void __cdecl t3_frame_tail()
{
    reinterpret_cast<VoidFn>(kT3Timer)();
    frame_end();
}
void __cdecl t4_frame_length()
{
    reinterpret_cast<VoidFn>(kT4FrameLength)();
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

void install()
{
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
    }
    if (g_game == Game::kNone) {
        logf("not THPS3.exe or THPS4.exe as known (the skater update's call site differs): nothing patched");
        return;
    }
    logf("game: %s", game_name());
    if (!load_field_list(g_game == Game::kThps3 ? "thps3.fields" : "thps4.fields")) {
        return;
    }
    if (!g_options.replay.empty()) {
        if (!load_replay(g_options.replay)) {
            return;
        }
    } else if (!g_options.script.empty() && !load_script(g_options.script)) {
        return;
    }
    bool ok = true;
    if (g_game == Game::kThps3) {
        ok = ok && redirect(kT3UpdateCall, 0xE8, kT3Update, reinterpret_cast<const void*>(&t3_update), "skater update");
        ok = ok && redirect(kT3InputCall, 0xE8, kT3Input, reinterpret_cast<const void*>(&t3_input), "skater input");
        ok = ok && redirect(kT3TimerJump, 0xE9, kT3Timer, reinterpret_cast<const void*>(&t3_frame_tail), "frame timer");
        ok = ok && replace_function(kT3Clock, {0x83, 0xEC, 0x08, 0x8D, 0x44}, reinterpret_cast<const void*>(&t3_clock),
                                    "clock");
    } else {
        ok = ok && redirect(kT4UpdateCall, 0xE8, kT4Update, reinterpret_cast<const void*>(&t4_update), "skater update");
        ok = ok && redirect(kT4InputCall, 0xE8, kT4Input, reinterpret_cast<const void*>(&t4_input), "skater input");
        ok = ok && redirect(kT4FrameLengthCall, 0xE8, kT4FrameLength, reinterpret_cast<const void*>(&t4_frame_length),
                            "frame length");
    }
    logf(ok ? "hooks in place (record=%s, level=%s, lock_60=%d)"
            : "a hook failed - see above (record=%s level=%s lock=%d)",
         g_options.record.c_str(), g_options.level.c_str(), g_options.lock_60 ? 1 : 0);
    g_phase = g_options.record == "hotkey" ? Phase::kIdle : Phase::kWaitLevel;
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID /*reserved*/)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        std::array<char, MAX_PATH> path{};
        GetModuleFileNameA(instance, path.data(), static_cast<DWORD>(path.size()));
        g_dll_dir = path.data();
        g_dll_dir.resize(g_dll_dir.find_last_of("\\/"));
        read_options();
        install();
    }
    return TRUE;
}
