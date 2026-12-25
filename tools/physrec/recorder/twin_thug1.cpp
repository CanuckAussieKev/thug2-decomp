// The twin session's THUG1 side (twin_thug1.h; round T1TWIN). THUGPM.exe's addresses (the PartyMod build of THUG.exe -
// the one PartyMod's patcher makes; partymod.dll replaces its window, its message pump and its pad read, not what is
// hooked here). Every patch site's bytes are checked first; nothing is written to disk.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincodec.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cfloat>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "twin_channel.h"
#include "twin_thug1.h"

namespace twin_thug1 {
namespace {

namespace tw = devtools::twin;

// --- THUGPM.exe ---
// The random streams (THUG1's Rnd 0x00403440: add 0x00698130, mul 0x00698134, value 0x00698138; its second stream
// 0x00403490: 0x00698124 / 0x00698128 / 0x0069812C; the spread 0x004034E0 draws from the first; seeded by 0x00403400 -
// the same algorithm and seed words as THUG2's, our maths::rnd)
struct Stream {
    uintptr_t add;
    uintptr_t mul;
    uintptr_t value;
};
constexpr Stream kStream1{0x00698130, 0x00698134, 0x00698138};
constexpr Stream kStream2{0x00698124, 0x00698128, 0x0069812C};
constexpr uintptr_t kRnd1 = 0x00403440;
constexpr uintptr_t kRnd2 = 0x00403490;
constexpr uintptr_t kSpread = 0x004034E0;
constexpr uintptr_t kChecksum = 0x00401920; // cdecl (const char*): the name's checksum
// The skate module (0x0076A788 -> the module): its level's load script checksum at +0x398 (Skate::ChangeLevel
// 0x004F90B0 sets it), its game type at +0x74 (SetGameType 0x004F83D0)
constexpr uintptr_t kSkateModule = 0x0076A788;
constexpr uint32_t kLevelOffset = 0x398;
// An object's position at +0x40 (the composite object's debug print 0x0041BFE0 "Obj details: pos" prints +0x40..+0x48),
// its id at +0x14
constexpr uint32_t kObjectPosition = 0x40;
constexpr uint32_t kObjectForward = 0x80; // (round T1WALK) the matrix's forward row (+0x60 right, +0x70 up)
constexpr uint32_t kObjectVelocity = 0xA0; // (its velocity, units a second: +0xA0..+0xA8 - the recorder's status line)
constexpr uint32_t kObjectId = 0x14;
// (round T1TURNMS) The vblank count (a u64: 0x00582A00, the main loop's 0x00421B5F, adds one a pass - before the pass's
// tasks read the pad and update the objects) and the ms clock 0x00582C20 (cdecl, no arguments: the low word x 1000.0 /
// the rate, truncated - the button times, 0x005199E0, read it).
constexpr uintptr_t kVblankCount = 0x007CC868;
constexpr uintptr_t kClockMs = 0x00582C20;
// A script's SetScript (0x0040F8B0, thiscall (script, name, code, params, object), RET 0x10 - RunScript 0x0040FD00,
// the spawns and the objects' scripts all start through it)
constexpr uintptr_t kSetScript = 0x0040F8B0;
// (round TWIN6) A script's member function calls, traced as the host traces them (a C line for a name the calls list
// gives whole: StartGap, EndGap, FirstTimeOnThisRail - the skater's members, which the command table hasn't). Both go
// to the object's CallMemberFunction (vtable +8: (name, params, script)) with the statement's parameters at the script's
// +0x10:
//   0x0040E940 (thiscall (script), RET) - a statement's command: token 0x44 (a member function, its name the next word
//     - 0x0040A8F0 reads it) at the script's pc (+0xC); the other tokens (0x43 a C function...) go on as they were;
//   0x0040DE60 (thiscall (script, name, object), RET 8) - a name the statement found to be a member function, on
//     `object` (null: the script's own, +0xB0) - the "Tried to call member function" path.
constexpr uintptr_t kExecuteCommand = 0x0040E940;
constexpr uintptr_t kCallMember = 0x0040DE60;
constexpr uint32_t kScriptPc = 0xC;
constexpr uint32_t kScriptParams = 0x10;
constexpr uint8_t kMemberToken = 0x44;
// (round TWIN6) THUG1's profile global flags: the career's bit array at [[0x0076A788] + 0x20] + 0x584 (GetGlobalFlag
// 0x00534DB0 -> 0x00519C50: bit n of word n / 32 - twin_channel.h kGlobalFlagWords)
constexpr uint32_t kCareerOffset = 0x20;
constexpr uint32_t kGlobalFlagsOffset = 0x584;
// (round TWIN6) The local skater's score (CSkater +0x274 -> +0x18: 0x005164F0, as SkaterGetScoreInfo 0x005338C0 reads
// it): the total at +4 (its value outside net games - 0x004F4C90), the score pot +0x54 x +0xC (scorepot), the last
// score landed +0x18 (lastscorelanded)
constexpr uint32_t kSkaterScoreHolder = 0x274;
constexpr uint32_t kScoreOf = 0x18;
constexpr uint32_t kScoreTotal = 0x4;
constexpr uint32_t kScorePotBase = 0x54;
constexpr uint32_t kScorePotScale = 0xC;
constexpr uint32_t kScoreLastLanded = 0x18;

LogFn g_log = nullptr;
#define TLOG(...)                                                                                                       \
    do {                                                                                                                \
        if (g_log != nullptr) {                                                                                         \
            g_log(__VA_ARGS__);                                                                                         \
        }                                                                                                               \
    } while (false)

struct Options {
    bool on = false;
    std::string session = "default";
    uint32_t seed = 12345;
    uint32_t rng_mode = tw::kRngKeyed; // (tw::Shared::rng_mode)
    std::string trace;     // the trace file (default <out_dir>\twin-thug1.trace)
    std::string calls;     // the script commands traced (comma separated, `*` at the end: a prefix)
    bool rng_log = false;  // every random draw a D line (else counts on the F lines)
    int barrier_load_ms = 120000;
    int barrier_ms = 5000;
    int take_ms = 3000;
    std::vector<uint32_t> front_end_levels;
    bool mirror_menus = true;
    // (round T1TWIN2) the paired shots' folder (the host decides which frames: twin_channel.h kShotByte), the window's
    // client area (x, y, w, h in desktop pixels; w 0: left where PartyMod puts it) and whether THUG1 closes when the
    // host has gone (else it runs on alone, as before)
    std::string shots;
    std::array<int, 4> window_rect{};
    bool window_behind = false; // (a workspace's: placed behind the user's windows)
    bool end_with_host = true;
    // (round T1TWIN3) test only: publish a made-up pad of THUG1's own devices (the left stick up, X) on the sim frames
    // fake_from .. fake_to of each epoch - what the proof of "input in THUG1's window drives both" uses
    int load_delay_ms = 0; // (test only: this side's level load made slower - the first pass in a level sleeps this long)
    int fake_from = -1;
    int fake_to = -1;
};
Options g_options;

// --- memory ---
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
struct Image {
    uintptr_t base = 0;
    uintptr_t end = 0;
    uintptr_t code = 0;
    uintptr_t code_end = 0;
};
Image image()
{
    Image out;
    out.base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(out.base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(out.base + static_cast<uintptr_t>(dos->e_lfanew));
    out.end = out.base + nt->OptionalHeader.SizeOfImage;
    out.code = out.base + nt->OptionalHeader.BaseOfCode;
    out.code_end = out.code + nt->OptionalHeader.SizeOfCode;
    return out;
}
// Every CALL rel32 in the code to `target` made a call of `to`; how many.
int redirect_calls(uintptr_t target, const void* to, const char* what)
{
    const Image img = image();
    int count = 0;
    for (uintptr_t at = img.code; at + 5 <= img.code_end; ++at) {
        if (*reinterpret_cast<const uint8_t*>(at) != 0xE8) {
            continue;
        }
        int32_t rel = 0;
        std::memcpy(&rel, reinterpret_cast<const void*>(at + 1), 4);
        if (at + 5 + static_cast<uintptr_t>(rel) != target) {
            continue;
        }
        const auto new_rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(to) - (at + 5));
        write_code(at + 1, &new_rel, 4);
        ++count;
    }
    TLOG("twin: %s - %d calls of 0x%08X redirected", what, count, static_cast<unsigned>(target));
    return count;
}
// A function's first bytes (`expected`) made a jump to `to`.
bool jump_from(uintptr_t at, const std::vector<uint8_t>& expected, const void* to, const char* what)
{
    std::vector<uint8_t> have(expected.size());
    if (!read_bytes(at, have.data(), have.size()) || have != expected) {
        TLOG("twin: patch refused - %s at 0x%08X has other bytes", what, static_cast<unsigned>(at));
        return false;
    }
    std::array<uint8_t, 5> code{0xE9};
    const auto rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(to) - (at + 5));
    std::memcpy(&code[1], &rel, 4);
    return write_code(at, code.data(), code.size());
}

uint32_t checksum(const char* name) { return reinterpret_cast<uint32_t(__cdecl*)(const char*)>(kChecksum)(name); }

// --- the shared memory ---
tw::Shared* g_shared = nullptr;
HANDLE g_host_process = nullptr;
uint32_t g_host_pid = 0;

uint32_t load(const uint32_t& word) { return *static_cast<const volatile uint32_t*>(&word); }
void store(uint32_t& word, uint32_t value)
{
    MemoryBarrier();
    *static_cast<volatile uint32_t*>(&word) = value;
    MemoryBarrier();
}
tw::Side& me() { return g_shared->side[tw::kOriginal]; }
tw::Side& host() { return g_shared->side[tw::kHost]; }

bool open_shared()
{
    const std::string name = std::string(tw::kNamePrefix) + g_options.session;
    HANDLE mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                        static_cast<DWORD>(sizeof(tw::Shared)), name.c_str());
    if (mapping == nullptr) {
        TLOG("twin: the shared memory %s couldn't be made (error %lu)", name.c_str(), GetLastError());
        return false;
    }
    const bool existed = GetLastError() == ERROR_ALREADY_EXISTS;
    g_shared = static_cast<tw::Shared*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(tw::Shared)));
    if (g_shared == nullptr) {
        TLOG("twin: the shared memory %s couldn't be mapped (error %lu)", name.c_str(), GetLastError());
        return false;
    }
    if (!existed) {
        g_shared->version = tw::kVersion;
        g_shared->seed = g_options.seed;
        g_shared->rng_mode = g_options.rng_mode;
        store(g_shared->magic, tw::kMagic);
    } else {
        for (int i = 0; i < 200 && load(g_shared->magic) != tw::kMagic; ++i) {
            Sleep(5);
        }
        if (load(g_shared->magic) != tw::kMagic || g_shared->version != tw::kVersion) {
            TLOG("twin: the shared memory %s is another version (%u, this recorder's is %u) - off", name.c_str(),
                 g_shared->version, tw::kVersion);
            g_shared = nullptr;
            return false;
        }
    }
    std::memset(&me(), 0, sizeof(tw::Side));
    store(me().heartbeat, GetTickCount());
    store(me().pid, GetCurrentProcessId());
    TLOG("twin: session %s (%s), seed %u, rng mode %u", g_options.session.c_str(), existed ? "joined" : "made",
         g_shared->seed, g_shared->rng_mode);
    return true;
}
// The host is there: its process alive and its heartbeat recent (and not closing).
bool g_host_seen = false; // (it has been there once: its going away then ends this side - end_with_host)
bool host_alive(uint32_t silence_ms = 15000U)
{
    const uint32_t pid = load(host().pid);
    if (pid == 0 || load(host().ended) != 0) {
        return false;
    }
    if (pid != g_host_pid) {
        if (g_host_process != nullptr) {
            CloseHandle(g_host_process);
        }
        g_host_process = OpenProcess(SYNCHRONIZE, FALSE, pid);
        g_host_pid = pid;
    }
    if (g_host_process != nullptr && WaitForSingleObject(g_host_process, 0) == WAIT_OBJECT_0) {
        return false;
    }
    const bool alive = GetTickCount() - load(host().heartbeat) < silence_ms;
    g_host_seen = g_host_seen || alive;
    return alive;
}

// --- the trace ---
FILE* g_trace = nullptr;
int g_epoch_index = -1; // the session's epochs counted (the trace's)
int g_frame = -1;       // the sim frame in the epoch (-1: not a sim frame)
uint32_t g_epoch = 0;
std::array<uint32_t, 2> g_draws{};
int g_lines = 0;

void trace_line(const std::string& line)
{
    if (g_trace == nullptr) {
        return;
    }
    std::fputs(line.c_str(), g_trace);
    std::fputc('\n', g_trace);
    if (++g_lines % 256 == 0) {
        std::fflush(g_trace);
    }
}
std::string stamp(char kind)
{
    char text[48];
    std::snprintf(text, sizeof(text), "%c %d %d", kind, g_epoch_index, g_frame);
    return text;
}
void append_float(std::string& out, float value)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%.6g", static_cast<double>(value));
    out += text;
}
void append_hex(std::string& out, uint32_t value)
{
    char text[16];
    std::snprintf(text, sizeof(text), "0x%08x", value);
    out += text;
}
void append_text(std::string& out, uintptr_t text)
{
    out += '"';
    for (int i = 0; i < 160; ++i) {
        const char c = read<char>(text + static_cast<uintptr_t>(i));
        if (c == '\0') {
            break;
        }
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += (static_cast<unsigned char>(c) < 0x20) ? ' ' : c;
    }
    out += '"';
}
// A script structure (THUG1's: {first component}; a component {u8 type, name +4, value +8, next +0xC} - 0x004123F0)
// as the trace writes one on both sides: {name=value ...}, a name as its checksum.
void append_struct(std::string& out, uintptr_t structure, int depth)
{
    out += '{';
    uintptr_t component = structure != 0 ? read<uintptr_t>(structure) : 0;
    for (int i = 0; component != 0 && i < 64; ++i) {
        if (i > 0) {
            out += ' ';
        }
        const auto type = read<uint8_t>(component);
        const auto name = read<uint32_t>(component + 4);
        const auto value = read<uint32_t>(component + 8);
        if (name != 0) {
            append_hex(out, name);
            out += '=';
        }
        switch (type) {
        case 1: out += std::to_string(static_cast<int32_t>(value)); break;
        case 2: {
            float f = 0.0F;
            std::memcpy(&f, &value, 4);
            append_float(out, f);
            break;
        }
        case 3:
        case 4: append_text(out, value); break;
        case 5:
        case 6: {
            out += '(';
            for (int c = 0; c < (type == 5 ? 2 : 3); ++c) {
                if (c > 0) {
                    out += ',';
                }
                append_float(out, read<float>(value + static_cast<uintptr_t>(c) * 4U));
            }
            out += ')';
            break;
        }
        case 10:
        case 11:
            if (depth < 3) {
                append_struct(out, value, depth + 1);
            } else {
                out += "{..}";
            }
            break;
        case 12: out += "[..]"; break;
        case 13: out += '#'; append_hex(out, value); break;
        default: out += "?" + std::to_string(type); break;
        }
        component = read<uintptr_t>(component + 0xC);
    }
    out += '}';
}

// --- the random streams ---
uint32_t step(uint32_t& add, uint32_t& mul, uint32_t& value)
{
    value = mul * value + add;
    const auto v = static_cast<int32_t>(value);
    mul = (mul ^ value) + static_cast<uint32_t>(v >> 4);
    add = add - 0x10101010U + static_cast<uint32_t>(v >> 3);
    return value & 0xFFFFU;
}

// (tw::kRngKeyed) each consumer's streams - the running script (THUG1's 0x0069842C, set by the script's update 0x0040F0A0
// while it runs; its name at +0xBC - a called script's while it runs -, its object at +0xB0) and its object's id, or
// the object updating (t1_object_update) - seeded at its first draw of an epoch
constexpr uintptr_t kRunningScript = 0x0069842C;
constexpr uint32_t kScriptName = 0xBC;
constexpr uint32_t kScriptObject = 0xB0;
struct Keyed {
    std::array<uint32_t, 6> streams{};
    bool seeded = false;
    uint32_t epoch = 0;
};
struct KeyHash {
    size_t operator()(uint64_t key) const { return static_cast<size_t>(key ^ (key >> 29U)); }
};
std::unordered_map<uint64_t, Keyed, KeyHash> g_keyed;
uintptr_t g_updating = 0; // the object whose update runs now (innermost)
uint32_t g_key_script = 0;
uint32_t g_key_object = tw::kNoObject;
bool g_key_set = false;

uint32_t* keyed_streams()
{
    g_key_set = false;
    if (g_frame < 0 || g_shared == nullptr || g_shared->rng_mode != tw::kRngKeyed) {
        return nullptr;
    }
    uint32_t script_name = 0;
    uint32_t object = tw::kNoObject;
    if (const auto script = read<uintptr_t>(kRunningScript)) {
        script_name = read<uint32_t>(script + kScriptName);
        const auto o = read<uintptr_t>(script + kScriptObject);
        object = o != 0 ? read<uint32_t>(o + kObjectId) : tw::kNoObject;
    } else if (g_updating != 0) {
        object = read<uint32_t>(g_updating + kObjectId);
    }
    Keyed& keyed = g_keyed[(static_cast<uint64_t>(script_name) << 32U) | object];
    if (!keyed.seeded || keyed.epoch != g_epoch) {
        const uint32_t value = tw::key_seed(g_shared->seed, g_epoch, script_name, object);
        keyed.streams = {tw::kSeedAdd, tw::kSeedMul, value, tw::kSeedAdd, tw::kSeedMul, value};
        keyed.seeded = true;
        keyed.epoch = g_epoch;
    }
    g_key_script = script_name;
    g_key_object = object;
    g_key_set = true;
    return keyed.streams.data();
}

// stream 0 (the first) or 1: the consumer's (keyed) or the game's
uint32_t next_sample(int which)
{
    if (uint32_t* own = keyed_streams()) {
        uint32_t* at = own + which * 3;
        return step(at[0], at[1], at[2]);
    }
    const Stream& s = which == 0 ? kStream1 : kStream2;
    return step(*reinterpret_cast<uint32_t*>(s.add), *reinterpret_cast<uint32_t*>(s.mul),
                *reinterpret_cast<uint32_t*>(s.value));
}
int scale(uint32_t sample, int limit) { return static_cast<int>(sample * static_cast<uint32_t>(limit)) >> 16; }
// (the host's D lines: the consumer, or - - for a draw from the game's own streams)
void note_draw(int stream, int limit, int result)
{
    ++g_draws[static_cast<size_t>(stream)];
    if (g_options.rng_log && g_trace != nullptr && g_frame >= 0) {
        std::string line = stamp('D') + " ";
        if (g_key_set) {
            append_hex(line, g_key_script);
            line += ' ';
            append_hex(line, g_key_object);
        } else {
            line += "- -";
        }
        trace_line(line + " " + std::to_string(stream) + " " + std::to_string(limit) + " " + std::to_string(result));
    }
    g_key_set = false;
}
// THUG1's 0x00403440 / 0x00403490 (the same instructions' results: the sample times the limit, a signed shift)
int __cdecl t1_rnd(int limit)
{
    const int result = scale(next_sample(0), limit);
    note_draw(0, limit, result);
    return result;
}
int __cdecl t1_rnd2(int limit)
{
    const int result = scale(next_sample(1), limit);
    note_draw(1, limit, result);
    return result;
}
int __cdecl t1_spread_sample()
{
    const int sample = scale(next_sample(0), 10000);
    note_draw(0, 10000, sample);
    return sample;
}
const double k5000 = 5000.0;
// THUG1's 0x004034E0 (float (float range)): the sample's x87 steps as the original's, after the stream's step.
__declspec(naked) void t1_spread()
{
    __asm {
        call t1_spread_sample
        push eax
        fild dword ptr [esp]
        fld qword ptr [k5000]
        fsub st(1), st
        fxch st(1)
        fstp dword ptr [esp]
        fld dword ptr [esp]
        fmul dword ptr [esp + 8]
        fdivrp st(1), st
        fstp dword ptr [esp + 8]
        fld dword ptr [esp + 8]
        pop ecx
        ret
    }
}
void seed_streams(uint32_t value)
{
    for (const Stream& s : {kStream1, kStream2}) {
        *reinterpret_cast<uint32_t*>(s.add) = tw::kSeedAdd;
        *reinterpret_cast<uint32_t*>(s.mul) = tw::kSeedMul;
        *reinterpret_cast<uint32_t*>(s.value) = value;
    }
}

// --- the script commands traced: the command table's entries wrapped before the game registers them ---
struct Wrapped {
    std::string name;
    uintptr_t original = 0;
};
std::vector<Wrapped> g_wrapped;

bool matches(const std::string& name)
{
    size_t start = 0;
    const std::string& list = g_options.calls;
    while (start <= list.size()) {
        size_t end = list.find(',', start);
        if (end == std::string::npos) {
            end = list.size();
        }
        std::string item = list.substr(start, end - start);
        item.erase(0, item.find_first_not_of(' '));
        item.erase(item.find_last_not_of(' ') + 1);
        if (!item.empty()) {
            const bool prefix = item.back() == '*';
            if (prefix) {
                item.pop_back();
            }
            if (prefix ? _strnicmp(name.c_str(), item.c_str(), item.size()) == 0 : _stricmp(name.c_str(), item.c_str()) == 0) {
                return true;
            }
        }
        start = end + 1;
    }
    return false;
}

using CommandFn = uint32_t(__cdecl*)(void* params, void* script);
uint32_t __cdecl command_called(uint32_t index, void* params, void* script)
{
    const Wrapped& w = g_wrapped[index];
    if (g_trace != nullptr) {
        std::string line = stamp('C') + " " + w.name + " ";
        append_struct(line, reinterpret_cast<uintptr_t>(params), 0);
        trace_line(line);
    }
    return reinterpret_cast<CommandFn>(w.original)(params, script);
}
// [esp] the entry's index (the thunk's push), [esp + 4] the caller's return, [esp + 8] / [esp + 12] the command's two
// arguments (cdecl: the caller pops them).
__declspec(naked) void command_thunk_common()
{
    __asm {
        pop eax
        push dword ptr [esp + 8]
        push dword ptr [esp + 8]
        push eax
        call command_called
        add esp, 12
        ret
    }
}

bool readable_name(uintptr_t at, std::string* out)
{
    std::string name;
    for (int i = 0; i < 64; ++i) {
        char c = 0;
        if (!read_bytes(at + static_cast<uintptr_t>(i), &c, 1)) {
            return false;
        }
        if (c == '\0') {
            break;
        }
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) {
            return false;
        }
        name += c;
    }
    if (name.empty()) {
        return false;
    }
    *out = name;
    return true;
}
// The command table: {name, function} pairs around PlayMovie's (the same search as skip_movies in physrec_hook.cpp).
void wrap_commands()
{
    const Image img = image();
    static const char kName[] = "PlayMovie";
    uintptr_t name_at = 0;
    for (uintptr_t at = img.base; at + sizeof(kName) < img.end && name_at == 0; ++at) {
        if (std::memcmp(reinterpret_cast<const void*>(at), kName, sizeof(kName)) == 0 &&
            *reinterpret_cast<const char*>(at - 1) == '\0') {
            name_at = at;
        }
    }
    uintptr_t entry = 0;
    for (uintptr_t at = img.base; name_at != 0 && entry == 0 && at + 8 < img.end; at += 4) {
        if (read<uintptr_t>(at) == name_at && read<uintptr_t>(at + 4) >= img.code && read<uintptr_t>(at + 4) < img.code_end) {
            entry = at;
        }
    }
    if (entry == 0) {
        TLOG("twin: the script command table wasn't found - no C lines");
        return;
    }
    const auto valid = [&](uintptr_t at, std::string* name) {
        const auto function = read<uintptr_t>(at + 4);
        return function >= img.code && function < img.code_end && readable_name(read<uintptr_t>(at), name);
    };
    std::string name;
    uintptr_t first = entry;
    while (valid(first - 8, &name)) {
        first -= 8;
    }
    uintptr_t last = entry;
    while (valid(last + 8, &name)) {
        last += 8;
    }
    const size_t count = (last - first) / 8 + 1;
    std::vector<uintptr_t> chosen;
    for (uintptr_t at = first; at <= last; at += 8) {
        if (valid(at, &name) && matches(name)) {
            chosen.push_back(at);
        }
    }
    auto* thunks = static_cast<uint8_t*>(
        VirtualAlloc(nullptr, chosen.size() * 16 + 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (thunks == nullptr) {
        return;
    }
    for (size_t i = 0; i < chosen.size(); ++i) {
        const uintptr_t at = chosen[i];
        readable_name(read<uintptr_t>(at), &name);
        g_wrapped.push_back({name, read<uintptr_t>(at + 4)});
        uint8_t* thunk = thunks + i * 16;
        thunk[0] = 0x68; // PUSH index
        const auto index = static_cast<uint32_t>(i);
        std::memcpy(thunk + 1, &index, 4);
        thunk[5] = 0xE9; // JMP common
        const auto rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&command_thunk_common) -
                                              (reinterpret_cast<uintptr_t>(thunk) + 10));
        std::memcpy(thunk + 6, &rel, 4);
        const auto to = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(thunk));
        write_code(at + 4, &to, 4);
    }
    TLOG("twin: the command table at 0x%08X (%zu commands): %zu traced", static_cast<unsigned>(first), count,
         chosen.size());
}

// --- the script starts ---
using SetScriptFn = void(__fastcall*)(void* script, void* edx, uint32_t name, void* code, void* params, void* object);
void __fastcall t1_set_script(void* script, void* edx, uint32_t name, void* code, void* params, void* object)
{
    if (g_trace != nullptr) {
        std::string line = stamp('S') + " ";
        append_hex(line, name);
        line += ' ';
        const auto o = reinterpret_cast<uintptr_t>(object);
        if (o != 0) {
            append_hex(line, read<uint32_t>(o + kObjectId));
        } else {
            append_hex(line, 0); // (ours writes 0 for no object too)
        }
        line += ' ';
        append_struct(line, reinterpret_cast<uintptr_t>(params), 0);
        trace_line(line);
    }
    reinterpret_cast<SetScriptFn>(kSetScript)(script, edx, name, code, params, object);
}

// --- (round TWIN6) the member function calls ---
std::vector<std::pair<uint32_t, std::string>> g_members; // the calls list's whole names, by checksum
const std::string* member_traced(uint32_t name)
{
    for (const auto& [value, text] : g_members) {
        if (value == name) {
            return &text;
        }
    }
    return nullptr;
}
void member_line(const std::string& name, uintptr_t script)
{
    std::string line = stamp('C') + " " + name + " ";
    append_struct(line, read<uintptr_t>(script + kScriptParams), 0);
    trace_line(line);
}
using ExecuteFn = uint32_t(__fastcall*)(void* script, void* edx);
uint32_t __fastcall t1_execute_command(void* script, void* edx)
{
    const auto at = reinterpret_cast<uintptr_t>(script);
    const std::string* traced = nullptr;
    if (g_trace != nullptr) {
        const uintptr_t pc = read<uintptr_t>(at + kScriptPc);
        if (read<uint8_t>(pc) == kMemberToken) {
            traced = member_traced(read<uint32_t>(pc + 1));
        }
    }
    const uint32_t result = reinterpret_cast<ExecuteFn>(kExecuteCommand)(script, edx);
    // (after the call: its parameters parsed - the host writes its line before the call, the frame is the same)
    if (traced != nullptr) {
        member_line(*traced, at);
    }
    return result;
}
using CallMemberFn = uint32_t(__fastcall*)(void* script, void* edx, uint32_t name, void* object);
uint32_t __fastcall t1_call_member(void* script, void* edx, uint32_t name, void* object)
{
    if (g_trace != nullptr) {
        if (const std::string* traced = member_traced(name)) {
            member_line(*traced, reinterpret_cast<uintptr_t>(script));
        }
    }
    return reinterpret_cast<CallMemberFn>(kCallMember)(script, edx, name, object);
}

// --- the frames ---
uint32_t g_skater_updates = 0;
uint32_t g_updates_at_poll = 0;
int g_gap = 1 << 20;
uint32_t g_epoch_level = 0;
uintptr_t g_skater = 0;
PumpFn g_pump = nullptr;
uint32_t g_latest_seen = 0;
bool g_pass_open = false; // (round T1TWIN3) this pass was let through the start gate: the skater's update may run

uint32_t current_level()
{
    const uintptr_t skate = read<uintptr_t>(kSkateModule);
    return skate != 0 ? read<uint32_t>(skate + kLevelOffset) : 0;
}
bool front_end_level(uint32_t level)
{
    return level == 0 || std::find(g_options.front_end_levels.begin(), g_options.front_end_levels.end(), level) !=
                             g_options.front_end_levels.end();
}
bool own_window_focused()
{
    DWORD pid = 0;
    HWND foreground = GetForegroundWindow();
    return foreground != nullptr && GetWindowThreadProcessId(foreground, &pid) != 0 && pid == GetCurrentProcessId();
}
void beat()
{
    store(me().heartbeat, GetTickCount());
}
void set_waiting(const char* text);
// A wait's step: the heartbeat, the window's messages now and then, a short sleep.
void wait_step(DWORD started)
{
    beat();
    if (g_pump != nullptr && (GetTickCount() - started) % 50U < 2U) {
        g_pump();
    }
    Sleep(1);
}
// The barrier at an epoch's start (twin_channel.h): the epoch both sides start together, or the one this side starts
// alone after `timeout_ms` (synced false).
uint32_t barrier(int /*timeout_ms: round T1TWIN3 - no timeout*/, bool* synced)
{
    const uint32_t seq = load(g_shared->epoch_seq);
    store(me().want_seq, seq);
    // (round T1TURNMS) this pass's vblank count, before `want`: the host takes its clock there at frame 0 (it doesn't
    // move while this pass waits here)
    store(me().vblanks_lo, read<uint32_t>(kVblankCount));
    store(me().vblanks_hi, read<uint32_t>(kVblankCount + 4U));
    store(me().vblanks_seq, seq);
    // (round TWIN6) the profile's global flags, before `want`: the host copies them into its career's at frame 0
    {
        const uintptr_t career = read<uintptr_t>(read<uintptr_t>(kSkateModule) + kCareerOffset);
        for (size_t i = 0; i < tw::kGlobalFlagWords; ++i) {
            store(me().global_flags[i],
                  career != 0 ? read<uint32_t>(career + kGlobalFlagsOffset + static_cast<uintptr_t>(i) * 4U) : 0U);
        }
        store(me().global_flags_seq, seq);
    }
    store(me().want, 1);
    store(me().gate, 1); // (round T1TWIN3: the start gate - this side holds its skater here until the host is too)
    const DWORD started = GetTickCount();
    uint32_t epoch = 0;
    *synced = true;
    for (;;) {
        const uint32_t now = load(g_shared->epoch_seq);
        if (now != seq) {
            epoch = now;
            break;
        }
        if (load(host().want) != 0 && load(host().want_seq) == seq) {
            InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(&g_shared->epoch_seq), static_cast<LONG>(seq + 1),
                                       static_cast<LONG>(seq));
            epoch = seq + 1;
            break;
        }
        // (round T1TWIN3: a hard gate - no timeout while the host's process lives: its load may take as long as it takes;
        // alone only if it has gone, or never joined at all)
        if (!host_alive(300000U) && (load(host().pid) != 0U || static_cast<int>(GetTickCount() - started) > 900000)) {
            InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(&g_shared->epoch_seq), static_cast<LONG>(seq + 1),
                                       static_cast<LONG>(seq));
            epoch = load(g_shared->epoch_seq);
            *synced = false;
            TLOG("twin: the gate goes alone: host pid %u, ended %u, heartbeat %u ms ago, waited %lu ms", load(host().pid),
                 load(host().ended), GetTickCount() - load(host().heartbeat), GetTickCount() - started);
            break;
        }
        set_waiting(load(host().epoch) == 0U && load(host().passes) == 0U ? "TWIN: waiting for ours to start"
                                                                           : "TWIN: loaded - waiting for ours to load");
        wait_step(started);
    }
    set_waiting(nullptr);
    store(me().gate, 0);
    store(me().skater_frame, 0xFFFFFFFFU); // (no frame of the new epoch published yet)
    store(me().epoch, epoch);
    store(me().sim_frames, 0);
    store(me().want, 0);
    return epoch;
}
uint16_t wire_of(const uint8_t* data)
{
    return static_cast<uint16_t>(~(data[2] | (data[3] << 8)) & 0xFFFF);
}

// --- the window and the paired shots (round T1TWIN2) ---
struct OwnWindowFind {
    DWORD pid;
    HWND found;
};
BOOL CALLBACK find_own_window(HWND window, LPARAM data)
{
    auto* find = reinterpret_cast<OwnWindowFind*>(data);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid == find->pid && IsWindowVisible(window) != FALSE && GetWindow(window, GW_OWNER) == nullptr) {
        find->found = window;
        return FALSE;
    }
    return TRUE;
}
HWND own_window()
{
    static HWND window = nullptr;
    if (window == nullptr || IsWindow(window) == FALSE) {
        OwnWindowFind find{GetCurrentProcessId(), nullptr};
        EnumWindows(find_own_window, reinterpret_cast<LPARAM>(&find));
        window = find.found;
    }
    return window;
}
// (round T1TWIN3) The waiting notice: the window's title says what this side waits for (restored when it doesn't).
void set_waiting(const char* text)
{
    static bool shown = false;
    static std::array<char, 256> original{};
    HWND window = own_window();
    if (window == nullptr) {
        return;
    }
    if (text != nullptr) {
        if (!shown) {
            GetWindowTextA(window, original.data(), static_cast<int>(original.size()));
            shown = true;
        }
        const std::string title = std::string(original.data()) + " - " + text;
        SetWindowTextA(window, title.c_str());
    } else if (shown) {
        SetWindowTextA(window, original.data());
        shown = false;
    }
}

// The window's client area put at [twin] window_rect (checked every 60 passes; PartyMod may move it once it has made
// its device): the frame's size measured, not assumed.
void place_window()
{
    static int tries = 0;
    static uint32_t passes = 0;
    const std::array<int, 4>& r = g_options.window_rect;
    if (r[2] <= 0 || tries >= 20 || ++passes % 60 != 0) {
        return;
    }
    HWND window = own_window();
    if (window == nullptr) {
        return;
    }
    RECT outer{};
    RECT client{};
    POINT origin{0, 0};
    GetWindowRect(window, &outer);
    GetClientRect(window, &client);
    ClientToScreen(window, &origin);
    if (origin.x == r[0] && origin.y == r[1] && client.right == r[2] && client.bottom == r[3]) {
        return;
    }
    ++tries;
    const int width = (outer.right - outer.left) + (r[2] - client.right);
    const int height = (outer.bottom - outer.top) + (r[3] - client.bottom);
    SetWindowPos(window, g_options.window_behind ? HWND_BOTTOM : nullptr, r[0] - (origin.x - outer.left),
                 r[1] - (origin.y - outer.top), width, height,
                 SWP_NOACTIVATE | (g_options.window_behind ? 0U : static_cast<UINT>(SWP_NOZORDER)));
    TLOG("twin: the window's client area put at %d,%d %dx%d (it was %ld,%ld %ldx%ld)", r[0], r[1], r[2], r[3], origin.x,
         origin.y, client.right, client.bottom);
}

// A PNG of 24-bit BGR rows (WIC's encoder; on a thread of its own).
void write_png(const std::string& path, int width, int height, const std::vector<uint8_t>& bgr)
{
    const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    IWICImagingFactory* factory = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    std::wstring wide(path.begin(), path.end());
    const UINT stride = static_cast<UINT>(width) * 3U;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
        SUCCEEDED(factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(wide.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
        SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
        SUCCEEDED(frame->SetSize(static_cast<UINT>(width), static_cast<UINT>(height)))) {
        WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
        ok = SUCCEEDED(frame->SetPixelFormat(&format)) && IsEqualGUID(format, GUID_WICPixelFormat24bppBGR) &&
             SUCCEEDED(frame->WritePixels(static_cast<UINT>(height), stride, static_cast<UINT>(bgr.size()),
                                          const_cast<BYTE*>(bgr.data()))) &&
             SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
    }
    if (frame != nullptr) frame->Release();
    if (encoder != nullptr) encoder->Release();
    if (stream != nullptr) stream->Release();
    if (factory != nullptr) factory->Release();
    if (SUCCEEDED(init)) CoUninitialize();
    if (!ok) {
        TLOG("twin: the shot %s couldn't be written", path.c_str());
    }
}
#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif
// The window's client area as it shows now (PrintWindow with the composed content - a Direct3D window's too), written
// as a PNG by a thread of its own.
void capture_window(const std::string& path)
{
    HWND window = own_window();
    RECT client{};
    if (window == nullptr || GetClientRect(window, &client) == FALSE || client.right <= 0 || client.bottom <= 0) {
        TLOG("twin: no window for the shot %s", path.c_str());
        return;
    }
    const int width = client.right;
    const int height = client.bottom;
    HDC window_dc = GetDC(window);
    HDC memory = CreateCompatibleDC(window_dc);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height; // (top-down)
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(window_dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    std::vector<uint8_t> bgr;
    if (dib != nullptr && bits != nullptr) {
        HGDIOBJ old = SelectObject(memory, dib);
        if (PrintWindow(window, memory, PW_CLIENTONLY | PW_RENDERFULLCONTENT) == FALSE) {
            BitBlt(memory, 0, 0, width, height, window_dc, 0, 0, SRCCOPY);
        }
        GdiFlush();
        bgr.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 3U);
        const auto* from = static_cast<const uint8_t*>(bits);
        for (size_t i = 0, n = static_cast<size_t>(width) * static_cast<size_t>(height); i < n; ++i) {
            bgr[i * 3] = from[i * 4];
            bgr[i * 3 + 1] = from[i * 4 + 1];
            bgr[i * 3 + 2] = from[i * 4 + 2];
        }
        SelectObject(memory, old);
        DeleteObject(dib);
    }
    DeleteDC(memory);
    ReleaseDC(window, window_dc);
    if (!bgr.empty()) {
        std::thread(write_png, path, width, height, std::move(bgr)).detach();
    }
}
std::string g_shot_path; // (the frame's shot, taken at the pass's end - after the frame is drawn and presented)

// The host has gone (closed, or stopped beating): THUG1 closes too - its trace ends where the host's does, and a frame
// is never run without the host's pad (end_with_host=0: it runs on alone, as before).
void end_with_host(const char* why)
{
    if (!g_options.end_with_host || !g_host_seen) {
        return;
    }
    TLOG("twin: the host has gone (%s) - THUG1 closes with it (epoch %d, %u frames)", why, g_epoch_index,
         load(me().sim_frames));
    if (g_trace != nullptr) {
        std::fprintf(g_trace, "# ended: the host has gone (%s), epoch %d, %u frames\n", why, g_epoch_index,
                     load(me().sim_frames));
        std::fflush(g_trace);
    }
    store(me().ended, 1);
    Sleep(500); // (a shot's thread finishing its file)
    TerminateProcess(GetCurrentProcess(), 0);
}

} // namespace

void process_ends()
{
    if (!on() || g_shared == nullptr || load(me().ended) != 0) {
        return;
    }
    TLOG("twin: THUG1 closes (epoch %d, %u frames) - the host's session ends with it", g_epoch_index, load(me().sim_frames));
    if (g_trace != nullptr) {
        std::fprintf(g_trace, "# ended: THUG1 closed, epoch %d, %u frames\n", g_epoch_index, load(me().sim_frames));
        std::fflush(g_trace);
    }
    store(me().in_sim, 0);
    store(me().ended, 1);
}

bool on() { return g_options.on && g_shared != nullptr; }
bool pad_decided(uint8_t* data);
void set_pump(PumpFn pump) { g_pump = pump; }

// (round TWIN11) The wall-ahead check (THUG.exe 0x005640D0, fastcall (core), from the ground step 0x0056DF80 only) and
// its bounce (0x00561530, thiscall (core, const normal*), RET 4, from 0x005640D0 only) wrapped: each time they run for
// the K line's skater, what the feeler hit - at the bounce's entry, before the corner feeler reuses it - and the
// velocity before and after, as " wa=" fields of the frame's K line. The feeler (core +0xA8): the hit face's flags
// +0xF8 (u16), its terrain +0xFC, the hit point +0x120, the normal +0x130, the hit object's smart pointer +0x140 (the
// object's id at +0x14); the line probe_touches_zone (0x005602F0) runs along +0x208 -> +0x218; skatable +0x228.
// Raw words +0xE8..+0x11C too: THUG1's hit record isn't laid out quite as THUG2's (its terrain is a word further on).
constexpr uintptr_t kWallAhead = 0x005640D0;
constexpr uintptr_t kBounceOffWallAhead = 0x00561530;
uintptr_t g_traced_core = 0;
std::string g_wall_ahead;
std::string vec_text(uintptr_t at)
{
    char text[96];
    std::snprintf(text, sizeof(text), "%.5f,%.5f,%.5f", static_cast<double>(read<float>(at)),
                  static_cast<double>(read<float>(at + 4)), static_cast<double>(read<float>(at + 8)));
    return text;
}
std::string feeler_text(uintptr_t core)
{
    const uintptr_t hit_object = read<uintptr_t>(core + 0x140);
    char text[256];
    std::snprintf(text, sizeof(text), "flags:0x%04X;terrain:%u;obj:%08x;skatable:%u;n:", read<uint16_t>(core + 0xF8),
                  read<uint32_t>(core + 0xFC), hit_object != 0 ? read<uint32_t>(hit_object + kObjectId) : 0U,
                  read<uint8_t>(core + 0x228));
    std::string out = text;
    out += vec_text(core + 0x130) + ";at:" + vec_text(core + 0x120) + ";ray:" + vec_text(core + 0x208) + ">" +
           vec_text(core + 0x218);
    // (the hit collision object, +0x100: a movable's position at its +0x10, as THUG2's HitMovingMesh; the hit object's
    // own position beside it - a collision placed a frame behind its object shows as the two apart)
    if (const uintptr_t mesh = read<uintptr_t>(core + 0x100); mesh != 0 && hit_object != 0) {
        out += ";mesh_at:" + vec_text(mesh + 0x10) + ";obj_at:" + vec_text(hit_object + kObjectPosition);
    }
    out += ";raw:";
    for (uintptr_t at = 0xE8; at < 0x120; at += 4) {
        std::snprintf(text, sizeof(text), "%s%08x", at == 0xE8 ? "" : ",", read<uint32_t>(core + at));
        out += text;
    }
    return out;
}
std::string bits_text(uintptr_t at, int count);
void __fastcall t1_wall_ahead(uintptr_t core)
{
    const uintptr_t object = read<uintptr_t>(core + 0xC);
    const std::string before = object != 0 ? vec_text(object + kObjectVelocity) : std::string("-");
    // (round TWIN14) the position before and after as float bits, the feeler's line (+0x208 / +0x218), its hit point
    // (+0x120), normal (+0x130) and skatable byte (+0x228) - ours' wa= note (core_ground.cpp) has the same fields
    const std::string position = object != 0 ? bits_text(object + kObjectPosition, 3) : std::string("-");
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kWallAhead)(core);
    if (core == g_traced_core && object != 0) {
        g_wall_ahead += " wa=vel:" + before + ">" + vec_text(object + kObjectVelocity) + ";pos:" + position + ">" +
                        bits_text(object + kObjectPosition, 3) + ";start:" + bits_text(core + 0x208, 3) +
                        ";end:" + bits_text(core + 0x218, 3) + ";hit_at:" + bits_text(core + 0x120, 3) +
                        ";hit_n:" + bits_text(core + 0x130, 3) +
                        ";skatable:" + std::to_string(static_cast<unsigned>(read<uint8_t>(core + 0x228)));
    }
}
void __fastcall t1_bounce_off_wall_ahead(uintptr_t core, void* /*edx*/, const float* normal)
{
    if (core == g_traced_core) {
        g_wall_ahead += " wa_bounce=" + feeler_text(core);
    }
    reinterpret_cast<void(__thiscall*)(uintptr_t, const float*)>(kBounceOffWallAhead)(core, normal);
}

// (round TWIN12) The ground check (THUG.exe 0x00568C80, fastcall (core), the ground step's keep-to-ground) wrapped: for
// the K line's skater, " gc=" with its inputs and outcome as exact float bits - the facing (object +0x80) and up (+0x70),
// the ground normal (core +0x68), the position (+0x40) and last position (+0x50) at entry; the feeler's hit (normal
// +0x130, point +0x120, flags +0xF8, skatable +0x228) and the physics state (state +0x18) after.
constexpr uintptr_t kGroundCheck = 0x00568C80;
std::string g_ground_check; // (round TWIN14: unused - the gc= fields go into g_wall_ahead, in order with wa=)
std::string bits_text(uintptr_t at, int count)
{
    std::string out;
    char text[16];
    for (int i = 0; i < count; ++i) {
        std::snprintf(text, sizeof(text), "%s%08x", i == 0 ? "" : ",", read<uint32_t>(at + (4 * static_cast<uintptr_t>(i))));
        out += text;
    }
    return out;
}
// (round TWIN14) The end-of-frame ground feeler (THUG.exe 0x0055B530, thiscall (the adjust-physics component), called
// only from 0x0055BC52): " fe=" with the position before and after as float bits, its line (+0x208 / +0x218 of the
// core, +0x20 of the component) and its hit (+0x120) - ours' keep_above_ground notes the same fields.
constexpr uintptr_t kFrameEndFeeler = 0x0055B530;
constexpr uintptr_t kFrameEndFeelerCall = 0x0055BC52;
void __fastcall t1_frame_end_feeler(uintptr_t adjust)
{
    const uintptr_t object = read<uintptr_t>(adjust + 0xC);
    const uintptr_t core = read<uintptr_t>(adjust + 0x20);
    const bool traced = core == g_traced_core && object != 0;
    const std::string before = traced ? bits_text(object + 0x40, 3) : std::string();
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kFrameEndFeeler)(adjust);
    if (traced) {
        g_wall_ahead += " fe=pos:" + before + ">" + bits_text(object + 0x40, 3) + ";start:" + bits_text(core + 0x208, 3) +
                        ";end:" + bits_text(core + 0x218, 3) + ";hit_at:" + bits_text(core + 0x120, 3);
    }
}
// (round TWIN15) The velocity as float bits at the points ours' vb= notes are taken (core_update.cpp, core_ground.cpp):
// the speed cap 0x00560CF0 (fastcall (core), from the update 0x0056F931) in / out; the ground step 0x0056DF80's align
// of the velocity to the floor (0x00405B50, thiscall (vector, normal), RET 4, at 0x0056E09F) in / out and its flatten
// of gravity onto the floor (0x00405AD0, the same convention, at 0x0056E118: " gg=" the gravity after and the
// normal); the friction 0x00563B80's entry and the side feelers 0x00563BF0's exit (fastcall (core), the ground step's
// 0x0056E2BF / 0x0056E2C6 only).
constexpr uintptr_t kSpeedCap = 0x00560CF0;
constexpr uintptr_t kAlignToPlane = 0x00405B50;
constexpr uintptr_t kAlignVelocityCall = 0x0056E09F;
constexpr uintptr_t kFlattenOntoPlane = 0x00405AD0;
constexpr uintptr_t kFlattenGravityCall = 0x0056E118;
constexpr uintptr_t kGroundFriction = 0x00563B80;
constexpr uintptr_t kSideFeelers = 0x00563BF0;
void note_velocity(uintptr_t core, const char* label)
{
    const uintptr_t object = read<uintptr_t>(core + 0xC);
    if (core == g_traced_core && object != 0) {
        g_wall_ahead += std::string(" vb=") + label + ":" + bits_text(object + kObjectVelocity, 3);
    }
}
void __fastcall t1_speed_cap(uintptr_t core)
{
    note_velocity(core, "cap_in");
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kSpeedCap)(core);
    note_velocity(core, "cap_out");
}
bool traced_velocity(uintptr_t vector)
{
    const uintptr_t object = g_traced_core != 0 ? read<uintptr_t>(g_traced_core + 0xC) : 0;
    return object != 0 && vector == object + kObjectVelocity;
}
void __fastcall t1_align_velocity(uintptr_t vector, void* /*edx*/, const float* normal)
{
    const bool traced = traced_velocity(vector);
    if (traced) {
        note_velocity(g_traced_core, "align_in");
    }
    reinterpret_cast<void(__thiscall*)(uintptr_t, const float*)>(kAlignToPlane)(vector, normal);
    if (traced) {
        note_velocity(g_traced_core, "aligned");
    }
}
void __fastcall t1_flatten_gravity(uintptr_t vector, void* /*edx*/, const float* normal)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t, const float*)>(kFlattenOntoPlane)(vector, normal);
    if (g_traced_core != 0 && reinterpret_cast<uintptr_t>(normal) == g_traced_core + 0x68) {
        g_wall_ahead += " gg=g:" + bits_text(vector, 3) + ";n:" + bits_text(reinterpret_cast<uintptr_t>(normal), 3);
    }
}
void __fastcall t1_ground_friction(uintptr_t core)
{
    note_velocity(core, "gravity");
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kGroundFriction)(core);
}
void __fastcall t1_side_feelers(uintptr_t core)
{
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kSideFeelers)(core);
    note_velocity(core, "fsf");
}
// (round TWIN16) The skitch (THUG.exe 0x005610E0, fastcall (core), from the ground step at 0x0056E3AA and 0x005672D0
// at 0x0056730F) and its hook point (0x0044E330, thiscall (the car's skitch handler, out*, index), RET 8, at
// 0x00561304): " sk=" the hook point, the car's position (+0x40) and axes (+0x60 / +0x70 / +0x80) as float bits, and,
// from the ground step's call, a second " sk=" with the skater's position after it - ours' sk= notes
// (core_physics_skitch.cpp, core_ground.cpp) have the same fields.
constexpr uintptr_t kSkitch = 0x005610E0;
constexpr uintptr_t kSkitchGroundCall = 0x0056E3AA;
constexpr uintptr_t kSkitchOtherCall = 0x0056730F;
constexpr uintptr_t kHookPoint = 0x0044E330;
constexpr uintptr_t kHookPointCall = 0x00561304;
uintptr_t g_skitching_core = 0;
uintptr_t g_noted_car = 0; // (round TWIN17) the car the traced skater last skitched (pf= notes)
bool __fastcall t1_hook_point(uintptr_t handler, void* /*edx*/, float* out, int index)
{
    const bool found = reinterpret_cast<bool(__thiscall*)(uintptr_t, float*, int)>(kHookPoint)(handler, out, index);
    const uintptr_t car = read<uintptr_t>(handler + 0xC);
    if (found && g_skitching_core != 0 && g_skitching_core == g_traced_core && car != 0) {
        g_noted_car = car;
        g_wall_ahead += " sk=hook:" + bits_text(reinterpret_cast<uintptr_t>(out), 3) + ";car:" +
                        bits_text(car + kObjectPosition, 3) + ";r0:" + bits_text(car + 0x60, 3) +
                        ";r1:" + bits_text(car + 0x70, 3) + ";r2:" + bits_text(car + 0x80, 3);
    }
    return found;
}
void __fastcall t1_skitch_other(uintptr_t core)
{
    g_skitching_core = core;
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kSkitch)(core);
    g_skitching_core = 0;
}
void __fastcall t1_skitch_ground(uintptr_t core)
{
    t1_skitch_other(core);
    const uintptr_t object = read<uintptr_t>(core + 0xC);
    if (core == g_traced_core && object != 0) {
        g_wall_ahead += " sk=pos:" + bits_text(object + kObjectPosition, 3);
    }
}
// (round TWIN17) The path follower's step (THUG.exe 0x005107A0, thiscall (follower, float distance, const Vec4*
// direction), RET 8, from the motion component's path update at 0x0043EF1A): for the car the traced skater skitched,
// " pf=" the phase (+0xDC) before and after, the distance asked for, the direction, the distance along (+0xA4) before
// and after, the segment's length (+0xA0), the position (+0x04) and heading (+0x38) after - ours' pf= note
// (core_physics_skitch.cpp note_car_path_step) has the same fields. The owner is at +0x14.
constexpr uintptr_t kPathStep = 0x005107A0;
constexpr uintptr_t kPathStepCall = 0x0043EF1A;
bool __fastcall t1_path_step(uintptr_t follower, void* /*edx*/, float distance, const float* direction)
{
    const int phase_before = read<int>(follower + 0xDC);
    const uint32_t along_before = read<uint32_t>(follower + 0xA4);
    const bool done =
        reinterpret_cast<bool(__thiscall*)(uintptr_t, float, const float*)>(kPathStep)(follower, distance, direction);
    if (g_noted_car != 0 && read<uintptr_t>(follower + 0x14) == g_noted_car) {
        char head[64];
        uint32_t distance_bits = 0;
        std::memcpy(&distance_bits, &distance, sizeof(distance_bits));
        std::snprintf(head, sizeof(head), " pf=ph:%d>%d;d:%08x;dir:", phase_before, read<int>(follower + 0xDC),
                      distance_bits);
        char along[40];
        std::snprintf(along, sizeof(along), ";along:%08x>%08x;len:", along_before, read<uint32_t>(follower + 0xA4));
        g_wall_ahead += std::string(head) +
                        (direction != nullptr ? bits_text(reinterpret_cast<uintptr_t>(direction), 3) : std::string("-")) +
                        along + bits_text(follower + 0xA0, 1) + ";at:" + bits_text(follower + 0x04, 3) +
                        ";h:" + bits_text(follower + 0x38, 3);
    }
    return done;
}
// (round TWIN17) The deflection off a wall (THUG.exe 0x0055ED10, thiscall (core, const Vec4* normal, float* turn, float
// scale), RET 0xC, returns the angle): " dw=" the side row before (+0x60), the normal, the turn, the angle, the facing
// (+0x80) and the velocity after - ours' dw= note (core_physics_turning.cpp deflect_from_wall) has the same fields.
constexpr uintptr_t kDeflectFromWall = 0x0055ED10;
float __fastcall t1_deflect_from_wall(uintptr_t core, void* /*edx*/, const float* normal, float* turn, float scale)
{
    const uintptr_t object = read<uintptr_t>(core + 0xC);
    const std::string side = object != 0 ? bits_text(object + 0x60, 3) : std::string("-");
    const float angle = reinterpret_cast<float(__thiscall*)(uintptr_t, const float*, float*, float)>(kDeflectFromWall)(
        core, normal, turn, scale);
    if (core == g_traced_core && object != 0) {
        uint32_t angle_bits = 0;
        std::memcpy(&angle_bits, &angle, sizeof(angle_bits));
        char text[24];
        std::snprintf(text, sizeof(text), ";angle:%08x;f:", angle_bits);
        g_wall_ahead += " dw=side:" + side + ";n:" + bits_text(reinterpret_cast<uintptr_t>(normal), 3) +
                        ";turn:" + bits_text(reinterpret_cast<uintptr_t>(turn), 1) + text +
                        bits_text(object + 0x80, 3) + ";v:" + bits_text(object + kObjectVelocity, 3);
    }
    return angle;
}
// (round TWIN19) The turn step's rotation (THUG.exe 0x00404BB0, cdecl (Mat4* out, int axis, float angle), from the
// rotate component's step 0x005774A0 at 0x00577534 - only skaters have that component): " rt=" the axis and the angle
// as float bits - ours' rt= note (rotate_component.cpp step_turns) has the same fields.
constexpr uintptr_t kTurnMatrix = 0x00404BB0;
constexpr uintptr_t kTurnMatrixCall = 0x00577534;
float* __cdecl t1_turn_matrix(float* out, int axis, float angle)
{
    float* const made = reinterpret_cast<float*(__cdecl*)(float*, int, float)>(kTurnMatrix)(out, axis, angle);
    uint32_t angle_bits = 0;
    std::memcpy(&angle_bits, &angle, sizeof(angle_bits));
    char text[40];
    std::snprintf(text, sizeof(text), " rt=ax:%d;a:%08x", axis, angle_bits);
    g_wall_ahead += text;
    return made;
}
// (round TWIN19) The skater's matrix as its finalize component (0x00570070) squares it up (0x00404C60, thiscall
// (Mat4*, int axis), called at 0x00570148): " sq=" its three rows before, as float bits - ours' finalize notes the same.
constexpr uintptr_t kSquareUp = 0x00404C60;
constexpr uintptr_t kSquareUpCall = 0x00570148;
uintptr_t __fastcall t1_square_up(uintptr_t matrix, uintptr_t /*edx*/, int axis)
{
    g_wall_ahead += " sq=" + bits_text(matrix, 3) + "/" + bits_text(matrix + 16, 3) + "/" + bits_text(matrix + 32, 3);
    return reinterpret_cast<uintptr_t(__thiscall*)(uintptr_t, int)>(kSquareUp)(matrix, axis);
}
// (round TWIN19) The air step's turns (0x0056BAD0): its spin 0x0055F050 (from 0x0056BB46), lean 0x0055F6A0 (0x0056BB4D)
// and recover 0x0055F920 (0x0056BB7C), each thiscall (the core) without arguments: " ar=" a letter and the skater's up
// and facing rows (its object +0x0C, rows +0x70 / +0x80) after - ours' do_air_physics notes the same.
constexpr uintptr_t kAirSpin = 0x0055F050, kAirSpinCall = 0x0056BB46;
constexpr uintptr_t kAirLean = 0x0055F6A0, kAirLeanCall = 0x0056BB4D;
constexpr uintptr_t kAirRecover = 0x0055F920, kAirRecoverCall = 0x0056BB7C;
void note_air_turn(uintptr_t core, const char* tag)
{
    const auto object = read<uintptr_t>(core + 0x0C);
    g_wall_ahead += std::string(" ar=") + tag + ":" + bits_text(object + 0x70, 3) + "/" + bits_text(object + 0x80, 3);
}
void __fastcall t1_air_spin(uintptr_t core)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t)>(kAirSpin)(core);
    note_air_turn(core, "s");
}
void __fastcall t1_air_lean(uintptr_t core)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t)>(kAirLean)(core);
    note_air_turn(core, "l");
}
constexpr uintptr_t kAirAcid = 0x0055F810, kAirAcidCall = 0x0056BB54;
constexpr uintptr_t kAirStep = 0x0056BAD0, kAirStepCall = 0x0056F9C6;
void __fastcall t1_air_acid(uintptr_t core)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t)>(kAirAcid)(core);
    note_air_turn(core, "a");
}
void __fastcall t1_air_step(uintptr_t core)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t)>(kAirStep)(core);
    note_air_turn(core, "e");
}
void __fastcall t1_air_recover(uintptr_t core)
{
    reinterpret_cast<void(__thiscall*)(uintptr_t)>(kAirRecover)(core);
    note_air_turn(core, "r");
}
int restore_wrapped_calls();
void __fastcall t1_ground_check(uintptr_t core)
{
    // (PartyMod wraps its calls after the recorder is installed - checked again at the first ground check.)
    static const int restored_late = restore_wrapped_calls();
    (void)restored_late;
    // (round TWIN14) the game thread's x87 precision at its ground check, once (_PC_24 0x20000, _PC_53 0x10000, _PC_64
    // 0) - THUG.exe makes its Direct3D 9 device with 0x44 / 0x24 (0x004B79C5...), no FPU-preserve
    static const bool word_logged = [] {
        unsigned int x87 = 0;
        unsigned int sse = 0;
        __control87_2(0, 0, &x87, &sse);
        TLOG("twin: THUG1's x87 precision at the ground check: 0x%05X", x87 & _MCW_PC);
        return true;
    }();
    (void)word_logged;
    const uintptr_t object = read<uintptr_t>(core + 0xC);
    const bool traced = core == g_traced_core && object != 0;
    std::string entry;
    if (traced) {
        entry = " gc=facing:" + bits_text(object + 0x80, 3) + ";up:" + bits_text(object + 0x70, 3) +
                ";ground_n:" + bits_text(core + 0x68, 3) + ";pos:" + bits_text(object + 0x40, 3) +
                ";old:" + bits_text(object + 0x50, 3);
    }
    reinterpret_cast<void(__fastcall*)(uintptr_t)>(kGroundCheck)(core);
    if (traced) {
        const uintptr_t state = read<uintptr_t>(core + 0x4D0);
        char text[96];
        std::snprintf(text, sizeof(text), ";skatable:%u;state:%d", read<uint8_t>(core + 0x228),
                      state != 0 ? read<int32_t>(state + 0x18) : -1);
        g_wall_ahead += entry + ";hit_n:" + bits_text(core + 0x130, 3) + ";hit_at:" + bits_text(core + 0x120, 3) +
                          ";flags:" + bits_text(core + 0xF8, 1) + text + ";now:" + bits_text(object + 0x40, 3) +
                          ";start:" + bits_text(core + 0x208, 3) + ";end:" + bits_text(core + 0x218, 3) + ";facing_now:" + bits_text(object + 0x80, 3); // (TWIN14)
    }
}

// (round TWIN12) The twin's THUG1 runs THUG.exe's own calls where a DLL wrapped them. PartyMod (partymod.dll, loaded by
// THUGPM.exe) points some CALL rel32 of the exe at code of its own that ends by calling the call's original target
// (`push <target>` in its first bytes - its acos clamp, partymod.dll +0x11F0, for the ground check's acos at
// 0x00569081 and the net skater's at 0x005746FB). That clamp's jumps read the CPU's flags of its own SUB ESP, 8, not
// the FPU's compare, so it always hands acos 1: the reach became Physics_Ground_Snap_Down alone, which THUG.exe never
// did (its acos of a turn past 1 is NaN - kGroundSnapAcosUnclamped). The rule: every CALL in the code whose bytes on
// disk called X, now calling into another module (not this recorder) whose first 64 bytes push X, is given its disk
// bytes back. Calls a DLL replaced outright (no push of the original) are left alone - PartyMod's window / input work.
int restore_wrapped_calls()
{
    char exe_path[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe_path, MAX_PATH);
    FILE* file = std::fopen(exe_path, "rb");
    if (file == nullptr) {
        TLOG("twin: wrapped calls not checked - the exe can't be read");
        return -1;
    }
    const Image img = image();
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(img.base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(img.base + static_cast<uintptr_t>(dos->e_lfanew));
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    long raw = -1;
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section) {
        if (img.base + section->VirtualAddress == img.code) {
            raw = static_cast<long>(section->PointerToRawData);
        }
    }
    std::vector<uint8_t> disk(img.code_end - img.code);
    size_t got = 0;
    if (raw >= 0 && std::fseek(file, raw, SEEK_SET) == 0) {
        got = std::fread(disk.data(), 1, disk.size(), file);
    }
    std::fclose(file);
    HMODULE self = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(&restore_wrapped_calls), &self);
    int restored = 0;
    for (size_t i = 0; i + 5 <= got; ++i) {
        const uintptr_t at = img.code + i;
        if (disk[i] != 0xE8 || *reinterpret_cast<const uint8_t*>(at) != 0xE8 ||
            std::memcmp(reinterpret_cast<const void*>(at + 1), &disk[i + 1], 4) == 0) {
            continue;
        }
        int32_t was_rel = 0;
        int32_t now_rel = 0;
        std::memcpy(&was_rel, &disk[i + 1], 4);
        std::memcpy(&now_rel, reinterpret_cast<const void*>(at + 1), 4);
        const uintptr_t was = at + 5 + static_cast<uintptr_t>(was_rel);
        const uintptr_t now = at + 5 + static_cast<uintptr_t>(now_rel);
        HMODULE owner = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(now), &owner) == 0 ||
            owner == self || owner == GetModuleHandleA(nullptr)) {
            continue;
        }
        std::array<uint8_t, 64> head{};
        if (!read_bytes(now, head.data(), head.size())) {
            continue;
        }
        bool pushes = false;
        for (size_t k = 0; k + 5 <= head.size() && !pushes; ++k) {
            uint32_t value = 0;
            std::memcpy(&value, &head[k + 1], 4);
            pushes = head[k] == 0x68 && value == was;
        }
        if (!pushes) {
            continue;
        }
        char name[MAX_PATH] = "?";
        GetModuleFileNameA(owner, name, MAX_PATH);
        const char* base_name = std::strrchr(name, '\\');
        write_code(at + 1, &disk[i + 1], 4);
        TLOG("twin: the call at 0x%08X to 0x%08X given back (%s +0x%X wrapped it)", static_cast<unsigned>(at),
             static_cast<unsigned>(was), base_name != nullptr ? base_name + 1 : name,
             static_cast<unsigned>(now - reinterpret_cast<uintptr_t>(owner)));
        ++restored;
        i += 4;
    }
    TLOG("twin: %d wrapped calls given back to THUG.exe's own targets", restored);
    return restored;
}

// (round TWIN13) The vert air's wall feeler (the air step 0x0056BAD0 follows the vert wall with probe_touches_zone
// 0x005602F0, thiscall (core, ignore, require), RET 8): its three calls there - the try a step up (0x0056C1E3), at the
// takeoff's height (0x0056C22C) and each try lower down (0x0056C266) - wrapped, so the K line's vw= fields say what
// each found: the try, whether it hit, the face and the dot of its normal with the wall's (x, z), which 0x0056C2DC
// takes the root of with no fabs (a face turned away from the wall: no root, the wall lost). As ours'
// (collision_events::note_vert_wall), the wall normal read before the hit replaces it.
constexpr uintptr_t kProbeTouchesZone = 0x005602F0;
constexpr uintptr_t kVertWallStepped = 0x0056C1E3;
constexpr uintptr_t kVertWallLevel = 0x0056C22C;
constexpr uintptr_t kVertWallLowered = 0x0056C266;
std::string g_vert_wall;
bool vert_wall_probe(uintptr_t core, uint32_t ignore, uint32_t require, const char* stage)
{
    const float wall_x = read<float>(core + 0x278);
    const float wall_z = read<float>(core + 0x280);
    const bool hit =
        reinterpret_cast<bool(__thiscall*)(uintptr_t, uint32_t, uint32_t)>(kProbeTouchesZone)(core, ignore, require);
    if (core == g_traced_core) {
        const double dot = (static_cast<double>(wall_z) * read<float>(core + 0x138)) +
                           (static_cast<double>(wall_x) * read<float>(core + 0x130));
        char text[96];
        std::snprintf(text, sizeof(text), "%s%s;hit:%d;dot:%.6f;", g_vert_wall.empty() ? "" : " ", stage, hit ? 1 : 0, dot);
        g_vert_wall += text;
        g_vert_wall += feeler_text(core);
    }
    return hit;
}
bool __fastcall t1_vert_wall_stepped(uintptr_t core, void* /*edx*/, uint32_t ignore, uint32_t require)
{
    return vert_wall_probe(core, ignore, require, "stepped");
}
bool __fastcall t1_vert_wall_level(uintptr_t core, void* /*edx*/, uint32_t ignore, uint32_t require)
{
    return vert_wall_probe(core, ignore, require, "level");
}
bool __fastcall t1_vert_wall_lowered(uintptr_t core, void* /*edx*/, uint32_t ignore, uint32_t require)
{
    return vert_wall_probe(core, ignore, require, "lowered");
}
// One CALL rel32 at `at`, if it calls `target`, made a call of `to`.
bool redirect_call_at(uintptr_t at, uintptr_t target, const void* to, const char* what)
{
    uint8_t opcode = 0;
    int32_t rel = 0;
    if (!read_bytes(at, &opcode, 1) || !read_bytes(at + 1, &rel, 4) || opcode != 0xE8 ||
        at + 5 + static_cast<uintptr_t>(rel) != target) {
        TLOG("twin: patch refused - %s at 0x%08X is not a call of 0x%08X", what, static_cast<unsigned>(at),
             static_cast<unsigned>(target));
        return false;
    }
    const auto new_rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(to) - (at + 5));
    return write_code(at + 1, &new_rel, 4);
}

bool install(const std::string& ini_path, const std::string& out_dir, LogFn log)
{
    g_log = log;
    const auto text = [&](const char* key, const char* fallback) {
        std::array<char, 2048> value{};
        GetPrivateProfileStringA("twin", key, fallback, value.data(), static_cast<DWORD>(value.size()), ini_path.c_str());
        return std::string(value.data());
    };
    const auto number = [&](const char* key, int fallback) {
        return static_cast<int>(GetPrivateProfileIntA("twin", key, fallback, ini_path.c_str()));
    };
    Options& o = g_options;
    o.on = number("on", 0) != 0;
    if (!o.on) {
        return false;
    }
    o.session = text("session", "default");
    o.seed = static_cast<uint32_t>(number("seed", 12345));
    const std::string rng = text("rng", "keyed");
    o.rng_mode = rng == "off"     ? tw::kRngOff
                 : rng == "epoch" ? tw::kRngEpoch
                 : rng == "frame" ? tw::kRngFrame
                                  : tw::kRngKeyed;
    o.trace = text("trace", "");
    if (o.trace.empty()) {
        o.trace = out_dir + "\\twin-thug1.trace";
    }
    o.calls = text("calls", tw::kDefaultCalls);
    if (o.calls == "none") {
        o.calls.clear();
    }
    o.rng_log = number("rng_log", 1) != 0;
    o.barrier_load_ms = number("barrier_load_seconds", 120) * 1000;
    o.barrier_ms = number("barrier_seconds", 5) * 1000;
    o.mirror_menus = number("mirror_menus", 1) != 0;
    o.shots = text("shots", "");
    if (!o.shots.empty() && o.shots.back() != '\\' && o.shots.back() != '/') {
        o.shots += '\\';
    }
    if (!o.shots.empty()) {
        CreateDirectoryA(o.shots.c_str(), nullptr);
    }
    o.end_with_host = number("end_with_host", 1) != 0;
    o.load_delay_ms = number("test_load_delay_ms", 0);
    o.fake_from = number("fake_input_from", -1);
    o.fake_to = number("fake_input_to", -1);
    o.window_behind = number("window_behind", 0) != 0;
    {
        const std::string rect = text("window_rect", "");
        std::array<int, 4> r{};
        if (std::sscanf(rect.c_str(), "%d,%d,%d,%d", &r[0], &r[1], &r[2], &r[3]) == 4 && r[2] > 0 && r[3] > 0) {
            o.window_rect = r;
            // (the window in desktop pixels, as the host's: per-monitor DPI aware before PartyMod makes it)
            using SetContextFn = BOOL(WINAPI*)(HANDLE);
            if (auto set = reinterpret_cast<SetContextFn>(
                    GetProcAddress(GetModuleHandleA("user32.dll"), "SetProcessDpiAwarenessContext"))) {
                set(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4))); // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
            }
        }
    }
    if (!open_shared()) {
        o.on = false;
        return false;
    }
    std::string levels = text("front_end_levels", "load_skateshop,load_mainmenu,load_cas,load_bedroom");
    size_t start = 0;
    while (start < levels.size()) {
        size_t end = levels.find(',', start);
        if (end == std::string::npos) {
            end = levels.size();
        }
        if (end > start) {
            o.front_end_levels.push_back(checksum(levels.substr(start, end - start).c_str()));
        }
        start = end + 1;
    }
    g_trace = std::fopen(o.trace.c_str(), "w");
    if (g_trace != nullptr) {
        std::setvbuf(g_trace, nullptr, _IOFBF, 1 << 16);
        std::fprintf(g_trace, "# twin-trace 1 game=THUG1 session=%s seed=%u rng=%s calls=%s\n", o.session.c_str(),
                     g_shared->seed, rng.c_str(), o.calls.c_str());
        std::fflush(g_trace);
    } else {
        TLOG("twin: can't write %s", o.trace.c_str());
    }
    bool ok = jump_from(kRnd1, {0x8B, 0x0D, 0x34, 0x81, 0x69}, reinterpret_cast<const void*>(&t1_rnd), "Rnd");
    ok = jump_from(kRnd2, {0x8B, 0x0D, 0x28, 0x81, 0x69}, reinterpret_cast<const void*>(&t1_rnd2), "Rnd2") && ok;
    ok = jump_from(kSpread, {0x51, 0x8B, 0x0D, 0x34, 0x81}, reinterpret_cast<const void*>(&t1_spread), "the spread") && ok;
    ok = redirect_calls(kSetScript, reinterpret_cast<const void*>(&t1_set_script), "SetScript") > 0 && ok;
    // (round TWIN11) the wall-ahead check and its bounce, for the K line's wa= fields
    ok = redirect_calls(kWallAhead, reinterpret_cast<const void*>(&t1_wall_ahead), "the wall-ahead check") > 0 && ok;
    ok = redirect_calls(kBounceOffWallAhead, reinterpret_cast<const void*>(&t1_bounce_off_wall_ahead),
                        "the wall-ahead bounce") > 0 &&
         ok;
    // (round TWIN12) the ground check, for the K line's gc= fields; THUG.exe's own calls where a DLL wrapped them
    ok = redirect_calls(kGroundCheck, reinterpret_cast<const void*>(&t1_ground_check), "the ground check") > 0 && ok;
    restore_wrapped_calls();
    // (round TWIN14) the end-of-frame ground feeler, for the K line's fe= fields
    ok = redirect_call_at(kFrameEndFeelerCall, kFrameEndFeeler, reinterpret_cast<const void*>(&t1_frame_end_feeler),
                          "the end-of-frame ground feeler") &&
         ok;
    // (round TWIN15) the velocity's bits at the speed cap, the floor align, gravity, friction and side feelers (vb=, gg=)
    ok = redirect_calls(kSpeedCap, reinterpret_cast<const void*>(&t1_speed_cap), "the speed cap") > 0 && ok;
    ok = redirect_call_at(kAlignVelocityCall, kAlignToPlane, reinterpret_cast<const void*>(&t1_align_velocity),
                          "the ground step's velocity align") &&
         ok;
    ok = redirect_call_at(kFlattenGravityCall, kFlattenOntoPlane, reinterpret_cast<const void*>(&t1_flatten_gravity),
                          "the ground step's gravity flatten") &&
         ok;
    ok = redirect_calls(kGroundFriction, reinterpret_cast<const void*>(&t1_ground_friction), "the ground friction") > 0 &&
         ok;
    ok = redirect_calls(kSideFeelers, reinterpret_cast<const void*>(&t1_side_feelers), "the side feelers") > 0 && ok;
    // (round TWIN16) the skitch's hook point and the position after it (sk=)
    ok = redirect_call_at(kSkitchGroundCall, kSkitch, reinterpret_cast<const void*>(&t1_skitch_ground),
                          "the ground step's skitch") &&
         ok;
    ok = redirect_call_at(kSkitchOtherCall, kSkitch, reinterpret_cast<const void*>(&t1_skitch_other), "the other skitch call") &&
         ok;
    ok = redirect_call_at(kHookPointCall, kHookPoint, reinterpret_cast<const void*>(&t1_hook_point),
                          "the skitch's hook point") &&
         ok;
    // (round TWIN17) the skitched car's path steps (pf=) and the deflection off a wall (dw=)
    ok = redirect_call_at(kPathStepCall, kPathStep, reinterpret_cast<const void*>(&t1_path_step), "the path step") && ok;
    ok = redirect_calls(kDeflectFromWall, reinterpret_cast<const void*>(&t1_deflect_from_wall), "the wall deflection") >
             0 &&
         ok;
    // (round TWIN19) the air step's spin, lean and recover (ar=)
    ok = redirect_call_at(kAirSpinCall, kAirSpin, reinterpret_cast<const void*>(&t1_air_spin), "the air spin") && ok;
    ok = redirect_call_at(kAirLeanCall, kAirLean, reinterpret_cast<const void*>(&t1_air_lean), "the air lean") && ok;
    ok = redirect_call_at(kAirAcidCall, kAirAcid, reinterpret_cast<const void*>(&t1_air_acid), "the air acid turn") && ok;
    ok = redirect_call_at(kAirStepCall, kAirStep, reinterpret_cast<const void*>(&t1_air_step), "the air step") && ok;
    ok = redirect_call_at(kAirRecoverCall, kAirRecover, reinterpret_cast<const void*>(&t1_air_recover), "the air recover") &&
         ok;
    // (round TWIN19) the skater's matrix before its finalize squares it up (sq=)
    ok = redirect_call_at(kSquareUpCall, kSquareUp, reinterpret_cast<const void*>(&t1_square_up), "the finalize square-up") &&
         ok;
    // (round TWIN19) the rotate component's turn steps (rt=)
    ok = redirect_call_at(kTurnMatrixCall, kTurnMatrix, reinterpret_cast<const void*>(&t1_turn_matrix), "the turn step") &&
         ok;
    // (round TWIN13) the vert wall feeler's three tries, for the K line's vw= fields
    ok = redirect_call_at(kVertWallStepped, kProbeTouchesZone, reinterpret_cast<const void*>(&t1_vert_wall_stepped),
                          "the vert wall feeler a step up") &&
         ok;
    ok = redirect_call_at(kVertWallLevel, kProbeTouchesZone, reinterpret_cast<const void*>(&t1_vert_wall_level),
                          "the vert wall feeler") &&
         ok;
    ok = redirect_call_at(kVertWallLowered, kProbeTouchesZone, reinterpret_cast<const void*>(&t1_vert_wall_lowered),
                          "the vert wall feeler lower down") &&
         ok;
    if (!o.calls.empty()) {
        wrap_commands();
        // (round TWIN6) the calls list's whole names - the skater's member functions among them - traced on both member
        // call paths
        size_t from = 0;
        while (from <= o.calls.size()) {
            size_t to = o.calls.find(',', from);
            if (to == std::string::npos) {
                to = o.calls.size();
            }
            std::string item = o.calls.substr(from, to - from);
            from = to + 1;
            item.erase(0, item.find_first_not_of(' '));
            item.erase(item.find_last_not_of(' ') + 1);
            if (!item.empty() && item.back() != '*') {
                g_members.emplace_back(checksum(item.c_str()), item);
            }
        }
        ok = redirect_calls(kExecuteCommand, reinterpret_cast<const void*>(&t1_execute_command), "ExecuteCommand") > 0 &&
             ok;
        ok = redirect_calls(kCallMember, reinterpret_cast<const void*>(&t1_call_member), "CallMember") > 0 && ok;
    }
    TLOG("twin: THUG1 side %s (trace %s), channel %s", ok ? "in place" : "partly in place - see above", o.trace.c_str(),
         tw::kVersionStamp);
    return true;
}

void object_update(uintptr_t object, bool begins)
{
    static std::vector<uintptr_t> stack;
    if (begins) {
        stack.push_back(g_updating);
        g_updating = object;
    } else if (!stack.empty()) {
        g_updating = stack.back();
        stack.pop_back();
    }
}

bool skater_may_update()
{
    return !on() || front_end_level(current_level()) || g_pass_open;
}

// The port's control bytes put to neutral before the device is read: a device that returns early (nothing to read)
// would leave the last pad - the merged one this side was handed - and it would come back as this side's own input.
void neutralize(uint8_t* data)
{
    if (!on()) {
        return;
    }
    data[2] = data[3] = 0xFF;
    for (int i = 4; i <= 7; ++i) {
        data[i] = 0x80;
    }
    for (int i = 8; i <= 20; ++i) {
        data[i] = 0;
    }
}

void skater_updating(uintptr_t object)
{
    g_skater = object;
    ++g_skater_updates;
}

void pass_end()
{
    if (!on()) {
        return;
    }
    store(me().passes, me().passes + 1);
    beat();
    place_window();
    if (!g_shot_path.empty()) {
        capture_window(g_shot_path);
        g_shot_path.clear();
    }
    if (me().passes % 30 == 0 && g_host_seen && !host_alive()) {
        end_with_host("between sim frames");
    }
}

uint32_t g_input_frames = 0;
// (round T1TWIN3) This pass's read of THUG1's own devices (`data`: the port's control bytes as the device left them -
// neutral first, see neutralize) published for the host to merge into the frame's pad, while this window has the focus.
void publish_own_input(const uint8_t* data)
{
    bool active = own_window_focused();
    std::array<uint8_t, tw::kPadBytes> mine{};
    std::memcpy(mine.data(), data, 0x15);
    if (g_options.fake_from >= 0 && g_frame >= 0 && static_cast<int>(g_frame) + 1 >= g_options.fake_from &&
        static_cast<int>(g_frame) + 1 <= g_options.fake_to) {
        // (test input: X down, the left stick pushed up)
        mine = {};
        mine[2] = 0xFF;
        mine[3] = 0xFF & ~0x40; // (bit 14 of the wire word: cross)
        mine[4] = mine[5] = mine[6] = 0x80;
        mine[7] = 0x00;
        mine[14] = 0xFF;
        active = true;
    }
    store(me().input_seq, me().input_seq + 1); // (odd while written: the host re-reads)
    me().input = mine;
    store(me().input_active, active ? 1U : 0U);
    store(me().input_seq, me().input_seq + 1);
    ++g_input_frames;
}

bool pad_polled(uint8_t* data)
{
    if (!on()) {
        return false;
    }
    beat();
    // (one decision a pass: a second read in the same pass gets the first's pad)
    static uint32_t last_pass = 0xFFFFFFFFU;
    static std::array<uint8_t, 0x15> last_data{};
    static bool last_replaced = false;
    if (me().passes == last_pass) {
        if (last_replaced) {
            std::memcpy(data, last_data.data(), last_data.size());
        }
        return last_replaced;
    }
    last_pass = me().passes;
    publish_own_input(data);
    last_replaced = pad_decided(data);
    std::memcpy(last_data.data(), data, last_data.size());
    return last_replaced;
}

// (round TWIN9) The K line: the skater's core physics as the host's K line has it (devtools/twin.cpp physics_line,
// speed_hold_text) - what decides its pushing and what can hold its speed. The component: the object's list at +0xF0
// (each +0x4 its type, +0x10 the next - GetComponent 0x0041BDC0), type 0x5BD63B29. Its fields, as THUG.exe's ground
// step 0x0056DF80, the push test 0x0055D410, the push 0x0055D4F0 and the speed cap 0x00560CF0 read them: +0x8C the
// frame's length; +0x2D0 auto kick, +0x2D8 kicking off (no kick), +0x2DC the rolling friction, +0x2EC braking;
// +0x314..+0x324 OverrideLimits' limits (time, max, max max, friction, gravity); +0x34C the velocity lock; +0x36C the
// speed override's factor (0x0055E3B0); +0x4B4 the input (+0x40 down, +0x180 the push button held); +0x4CC the balance
// trick (+0x18 its kind); +0x4D0 the state (+0x18 the physics state, +0x20 crouched); +0x4D4 the movable contact (+0x18
// the ride, null when not riding).
constexpr uint32_t kComponentList = 0xF0;
constexpr uint32_t kComponentType = 0x4;
constexpr uint32_t kComponentNext = 0x10;
constexpr uint32_t kCorePhysicsType = 0x5BD63B29;
uintptr_t component_of(uintptr_t object, uint32_t type)
{
    uintptr_t component = read<uintptr_t>(object + kComponentList);
    for (int guard = 0; component != 0 && guard < 256; ++guard) {
        if (read<uint32_t>(component + kComponentType) == type) {
            return component;
        }
        component = read<uintptr_t>(component + kComponentNext);
    }
    return 0;
}
void trace_physics_line(uintptr_t skater)
{
    const uintptr_t core = component_of(skater, kCorePhysicsType);
    if (core == 0) {
        return;
    }
    g_traced_core = core;
    const uintptr_t input = read<uintptr_t>(core + 0x4B4);
    const uintptr_t balance = read<uintptr_t>(core + 0x4CC);
    const uintptr_t state = read<uintptr_t>(core + 0x4D0);
    const uintptr_t contact = read<uintptr_t>(core + 0x4D4);
    char text[512];
    std::snprintf(text, sizeof(text),
                  " auto_kick=%u no_kick=%u crouched=%u state=%d rolling=%.3g down=%u box=%u braking=%u balance=%08x"
                  " limits=%.4g,%.6g,%.6g,%.4g,%.4g override=%.4g lock=%u ride=%d dt=%.6g",
                  read<uint8_t>(core + 0x2D0), read<uint8_t>(core + 0x2D8), read<uint8_t>(state + 0x20),
                  read<int32_t>(state + 0x18), static_cast<double>(read<float>(core + 0x2DC)),
                  read<uint8_t>(input + 0x40), read<uint8_t>(input + 0x180), read<uint8_t>(core + 0x2EC),
                  balance != 0 ? read<uint32_t>(balance + 0x18) : 0U, static_cast<double>(read<float>(core + 0x314)),
                  static_cast<double>(read<float>(core + 0x318)), static_cast<double>(read<float>(core + 0x31C)),
                  static_cast<double>(read<float>(core + 0x320)), static_cast<double>(read<float>(core + 0x324)),
                  static_cast<double>(read<float>(core + 0x36C)), read<uint8_t>(core + 0x34C),
                  contact != 0 && read<uintptr_t>(contact + 0x18) != 0 ? 1 : 0,
                  static_cast<double>(read<float>(core + 0x8C)));
    // (round TWIN11) the ridden object (the ride tracker's first word: the object), its id and position
    std::string ridden;
    if (contact != 0) {
        const uintptr_t tracker = read<uintptr_t>(contact + 0x18);
        const uintptr_t object = tracker != 0 ? read<uintptr_t>(tracker) : 0;
        if (object != 0) {
            char line[96];
            std::snprintf(line, sizeof(line), " ride_obj=%08x@", read<uint32_t>(object + kObjectId));
            ridden = line;
            char where[96];
            std::snprintf(where, sizeof(where), "%.4f,%.4f,%.4f", static_cast<double>(read<float>(object + kObjectPosition)),
                          static_cast<double>(read<float>(object + kObjectPosition + 4)),
                          static_cast<double>(read<float>(object + kObjectPosition + 8)));
            ridden += where;
        }
    }
    // (round TWIN13) the vert air: its flags (vert air +0x30, on the wall +0x38, left the vert +0x48 of the state), the
    // record (takeoff +0x268, wall normal +0x278, the feeler's step +0x298) and what the wall feeler found (vw=)
    char vert[192];
    std::snprintf(vert, sizeof(vert), " vert=%u%u%u to=%.4f,%.4f,%.4f wn=%.5f,%.5f,%.5f step=%.4g",
                  read<uint8_t>(state + 0x30), read<uint8_t>(state + 0x38), read<uint8_t>(state + 0x48),
                  static_cast<double>(read<float>(core + 0x268)), static_cast<double>(read<float>(core + 0x26C)),
                  static_cast<double>(read<float>(core + 0x270)), static_cast<double>(read<float>(core + 0x278)),
                  static_cast<double>(read<float>(core + 0x27C)), static_cast<double>(read<float>(core + 0x280)),
                  static_cast<double>(read<float>(core + 0x298)));
    std::string wall = g_vert_wall.empty() ? std::string() : " vw=" + g_vert_wall;
    g_vert_wall.clear();
    // (round TWIN14) the position, up and facing rows as float bits - ours' K line pb= / ub= / fb=
    const std::string rows = " pb=" + bits_text(skater + 0x40, 3) + " ub=" + bits_text(skater + 0x70, 3) +
                             " fb=" + bits_text(skater + 0x80, 3);
    trace_line(stamp('K') + text + ridden + vert + wall + rows + g_wall_ahead + g_ground_check);
    g_wall_ahead.clear();
    g_ground_check.clear();
}

bool pad_decided(uint8_t* data)
{
    g_pass_open = false;
    const bool updated = g_skater_updates != g_updates_at_poll;
    g_updates_at_poll = g_skater_updates;
    const uint32_t level = current_level();
    store(me().level, level);
    if (g_options.load_delay_ms > 0 && !front_end_level(level)) {
        static uint32_t delayed_level = 0;
        if (delayed_level != level) {
            delayed_level = level;
            TLOG("twin: test - this side's load made %d ms slower", g_options.load_delay_ms);
            for (int waited = 0; waited < g_options.load_delay_ms; waited += 50) {
                wait_step(GetTickCount()); // (heartbeat + pump, as a load would not - the other holds at its gate)
                Sleep(49);
            }
        }
    }
    const bool in_sim = updated && !front_end_level(level);
    if (!in_sim) {
        ++g_gap;
        store(me().in_sim, 0);
        g_frame = -1;
        // (menus, pauses: the host's latest pad as it is - unless this window has the focus: then its own devices)
        const uint32_t seq = load(g_shared->latest_seq);
        if (g_options.mirror_menus && seq != 0 && host_alive() && !own_window_focused()) {
            g_latest_seen = seq;
            std::memcpy(data, g_shared->latest.data.data(), 0x15);
            return true;
        }
        return false;
    }
    bool level_changed = level != g_epoch_level;
    // (and when the host waits at the barrier for a new epoch: both start one together - the resync)
    bool need_barrier = g_gap >= tw::kGapPasses || g_epoch_index < 0 || level_changed ||
                        (load(host().want) != 0 && load(host().want_seq) == load(g_shared->epoch_seq));
    g_gap = 0;
    bool have = false;
    bool waited = false;
    uint32_t k = 0;
    for (;;) {
        if (need_barrier) {
            need_barrier = false;
            bool synced = false;
            g_epoch = barrier(level_changed ? g_options.barrier_load_ms : g_options.barrier_ms, &synced);
            level_changed = false;
            ++g_epoch_index;
            g_epoch_level = level;
            char text[160];
            std::snprintf(text, sizeof(text), "E %d %u %s level=0x%08x pass=%u", g_epoch_index, g_epoch,
                          synced ? "synced" : "alone", level, me().passes);
            trace_line(text);
            std::fflush(g_trace);
            TLOG("twin: epoch %d (%u) %s, level 0x%08x", g_epoch_index, g_epoch,
                 synced ? "synced with the host" : "ALONE", level);
            g_keyed.clear();
            if (g_shared->rng_mode == tw::kRngEpoch) {
                seed_streams(tw::frame_seed(g_shared->seed, g_epoch, 0));
            }
        }
        store(me().in_sim, 1);
        k = me().sim_frames;
        g_frame = static_cast<int>(k);
        // the host's pad for (epoch, k): it publishes it before running its frame k. Waited for while the host is in
        // this epoch's sim frames, at the barrier that made it, or anywhere else in this epoch's level (a hold, a
        // pause, a hitch) - and if the host then starts a new epoch, this side starts it with it.
        const tw::Pad& slot = g_shared->ring[k % tw::kRingFrames];
        const DWORD started = GetTickCount();
        for (;;) {
            if (load(slot.epoch) == g_epoch && load(slot.frame) == k) {
                MemoryBarrier();
                std::memcpy(data, slot.data.data(), 0x15);
                const uint8_t shot = slot.data[tw::kShotByte];
                if (shot != tw::kShotNone && !g_options.shots.empty()) {
                    char name[96];
                    std::snprintf(name, sizeof(name), "e%d_f%05u_%s_thug1.png", g_epoch_index, k, tw::shot_reason(shot));
                    g_shot_path = g_options.shots + name;
                }
                have = true;
                break;
            }
            if (load(host().want) != 0 && load(host().want_seq) == load(g_shared->epoch_seq)) {
                need_barrier = true; // (the host begins a new epoch)
                break;
            }
            const bool in_epoch = load(host().epoch) == g_epoch;
            const bool coming = (in_epoch && load(host().in_sim) != 0) ||
                                (load(host().want) != 0 && load(host().want_seq) + 1 == g_epoch);
            // (lockstep: while the host plays this epoch in this level - running, held, paused, hitching - this side
            // doesn't run a frame without its pad; a load's length at most)
            const bool host_here = in_epoch && load(host().level) == level;
            if (!host_alive()) {
                end_with_host("waiting for its pad");
                break;
            }
            // (round T1TWIN2: no frame without the host's pad while the host plays or holds this epoch's level - the
            // 3 s timeout let THUG1 run hundreds of frames alone; logged every take_ms)
            if (!coming && !host_here) {
                break;
            }
            if (static_cast<int>(GetTickCount() - started) > g_options.take_ms && (GetTickCount() - started) % 3000U < 2U) {
                TLOG("twin: frame %d.%u waits for the host's pad (host epoch %u, frames %u, in_sim %u) for %lu ms",
                     g_epoch_index, k, load(host().epoch), load(host().sim_frames), load(host().in_sim),
                     GetTickCount() - started);
            }
            waited = true;
            set_waiting("TWIN: waiting for ours");
            wait_step(started);
        }
        if (!need_barrier) {
            break;
        }
    }
    set_waiting(nullptr);
    if (waited) {
        store(me().waits, me().waits + 1);
    }
    if (!have) {
        // (the host's latest pad then - real time - unless this window has the focus: its own devices')
        if (load(g_shared->latest_seq) != 0 && host_alive() && !own_window_focused()) {
            std::memcpy(data, g_shared->latest.data.data(), 0x15);
        }
        store(me().unsynced, me().unsynced + 1);
        if (me().unsynced < 20 || me().unsynced % 600 == 0) {
            TLOG("twin: frame %d.%u without the host's pad (host epoch %u, frames %u) - %u so far", g_epoch_index, k,
                 load(host().epoch), load(host().sim_frames), me().unsynced);
        }
    }
    // (the skater as this frame starts: the host's live distance check - twin_channel.h Side::skater)
    for (int c = 0; c < 3; ++c) {
        const float value = read<float>(g_skater + kObjectPosition + static_cast<uintptr_t>(c) * 4U);
        uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        store(me().skater[static_cast<size_t>(c)], bits);
    }
    store(me().skater_frame, k);
    store(me().sim_frames, k + 1);
    if (g_shared->rng_mode == tw::kRngFrame) {
        seed_streams(tw::frame_seed(g_shared->seed, g_epoch, k));
    }
    g_pass_open = true; // (past the gate and the host's pad: the skater's update of this pass may run)
    if (g_trace != nullptr) {
        const uintptr_t skater = g_skater;
        std::string line = stamp('F') + " ";
        for (int c = 0; c < 3; ++c) {
            append_float(line, read<float>(skater + kObjectPosition + static_cast<uintptr_t>(c) * 4U));
            line += ' ';
        }
        char text[256];
        std::snprintf(text, sizeof(text), "%04x %u %u%s v=%g,%g,%g sticks=%02x%02x%02x%02x fwd=%g,%g,%g ms=%d",
                      wire_of(data) | ((data[20] & 3U) << 16), g_draws[0], g_draws[1], have ? "" : " unsynced",
                      static_cast<double>(read<float>(skater + kObjectVelocity)),
                      static_cast<double>(read<float>(skater + kObjectVelocity + 4U)),
                      static_cast<double>(read<float>(skater + kObjectVelocity + 8U)), data[4], data[5], data[6],
                      data[7], static_cast<double>(read<float>(skater + kObjectForward)),
                      static_cast<double>(read<float>(skater + kObjectForward + 4U)),
                      static_cast<double>(read<float>(skater + kObjectForward + 8U)),
                      reinterpret_cast<int(__cdecl*)()>(kClockMs)());
        line += text;
        g_draws = {};
        trace_line(line);
        trace_physics_line(skater);
        // (round TWIN6) the score when it changed: `T <epoch> <frame> <total> <pot> <last landed>` (the host's too)
        static int last_epoch = -1;
        static std::array<int32_t, 3> last{};
        const uintptr_t score = read<uintptr_t>(read<uintptr_t>(skater + kSkaterScoreHolder) + kScoreOf);
        if (score != 0) {
            const std::array<int32_t, 3> now = {
                read<int32_t>(score + kScoreTotal),
                read<int32_t>(score + kScorePotBase) * read<int32_t>(score + kScorePotScale),
                read<int32_t>(score + kScoreLastLanded)};
            if (last_epoch != g_epoch_index || now != last) {
                last_epoch = g_epoch_index;
                last = now;
                std::snprintf(text, sizeof(text), " %d %d %d", now[0], now[1], now[2]);
                trace_line(stamp('T') + text);
            }
        }
    }
    return true;
}

} // namespace twin_thug1
