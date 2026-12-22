// The twin session's THUG1 side (twin_thug1.h; round T1TWIN). THUGPM.exe's addresses (the PartyMod build of THUG.exe -
// the one PartyMod's patcher makes; partymod.dll replaces its window, its message pump and its pad read, not what is
// hooked here). Every patch site's bytes are checked first; nothing is written to disk.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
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
constexpr uint32_t kObjectId = 0x14;
// A script's SetScript (0x0040F8B0, thiscall (script, name, code, params, object), RET 0x10 - RunScript 0x0040FD00,
// the spawns and the objects' scripts all start through it)
constexpr uintptr_t kSetScript = 0x0040F8B0;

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
            TLOG("twin: the shared memory %s is another version (%u) - off", name.c_str(), g_shared->version);
            g_shared = nullptr;
            return false;
        }
    }
    std::memset(&me(), 0, sizeof(tw::Side));
    store(me().pid, GetCurrentProcessId());
    TLOG("twin: session %s (%s), seed %u, rng mode %u", g_options.session.c_str(), existed ? "joined" : "made",
         g_shared->seed, g_shared->rng_mode);
    return true;
}
// The host is there: its process alive and its heartbeat recent.
bool host_alive()
{
    const uint32_t pid = load(host().pid);
    if (pid == 0) {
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
    return GetTickCount() - load(host().heartbeat) < 15000U;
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

// --- the frames ---
uint32_t g_skater_updates = 0;
uint32_t g_updates_at_poll = 0;
int g_gap = 1 << 20;
uint32_t g_epoch_level = 0;
uintptr_t g_skater = 0;
PumpFn g_pump = nullptr;
uint32_t g_latest_seen = 0;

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
uint32_t barrier(int timeout_ms, bool* synced)
{
    const uint32_t seq = load(g_shared->epoch_seq);
    store(me().want_seq, seq);
    store(me().want, 1);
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
        if (!host_alive() || static_cast<int>(GetTickCount() - started) > timeout_ms) {
            InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(&g_shared->epoch_seq), static_cast<LONG>(seq + 1),
                                       static_cast<LONG>(seq));
            epoch = load(g_shared->epoch_seq);
            *synced = false;
            break;
        }
        wait_step(started);
    }
    store(me().epoch, epoch);
    store(me().sim_frames, 0);
    store(me().want, 0);
    return epoch;
}
uint16_t wire_of(const uint8_t* data)
{
    return static_cast<uint16_t>(~(data[2] | (data[3] << 8)) & 0xFFFF);
}

} // namespace

bool on() { return g_options.on && g_shared != nullptr; }
bool pad_decided(uint8_t* data);
void set_pump(PumpFn pump) { g_pump = pump; }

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
    if (!o.calls.empty()) {
        wrap_commands();
    }
    TLOG("twin: THUG1 side %s (trace %s)", ok ? "in place" : "partly in place - see above", o.trace.c_str());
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
    last_replaced = pad_decided(data);
    std::memcpy(last_data.data(), data, last_data.size());
    return last_replaced;
}

bool pad_decided(uint8_t* data)
{
    const bool updated = g_skater_updates != g_updates_at_poll;
    g_updates_at_poll = g_skater_updates;
    const uint32_t level = current_level();
    store(me().level, level);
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
            const int limit = coming ? g_options.take_ms : host_here ? g_options.barrier_load_ms : 0;
            if (!host_alive() || static_cast<int>(GetTickCount() - started) > limit) {
                break;
            }
            waited = true;
            wait_step(started);
        }
        if (!need_barrier) {
            break;
        }
    }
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
    store(me().sim_frames, k + 1);
    if (g_shared->rng_mode == tw::kRngFrame) {
        seed_streams(tw::frame_seed(g_shared->seed, g_epoch, k));
    }
    if (g_trace != nullptr) {
        const uintptr_t skater = g_skater;
        std::string line = stamp('F') + " ";
        for (int c = 0; c < 3; ++c) {
            append_float(line, read<float>(skater + kObjectPosition + static_cast<uintptr_t>(c) * 4U));
            line += ' ';
        }
        char text[64];
        std::snprintf(text, sizeof(text), "%04x %u %u%s", wire_of(data) | ((data[20] & 3U) << 16), g_draws[0],
                      g_draws[1], have ? "" : " unsynced");
        line += text;
        g_draws = {};
        trace_line(line);
    }
    return true;
}

} // namespace twin_thug1
