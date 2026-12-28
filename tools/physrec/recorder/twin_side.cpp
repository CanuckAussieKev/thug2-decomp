// The twin session's original-game side (twin_side.h; round T1TWIN, one layer for every game since round TWINTH4). The
// game's addresses come from its Profile (twin_thug1.cpp, twin_thps.cpp); every patch site's bytes are checked first;
// nothing is written to disk.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincodec.h>
#include <intrin.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "twin_channel.h"
#include "twin_side.h"

namespace twin_side {
namespace {

namespace tw = devtools::twin;

Profile g_profile;
LogFn g_log = nullptr;

struct Options {
    bool on = false;
    std::string session = "default";
    uint32_t seed = 12345;
    uint32_t rng_mode = tw::kRngKeyed; // (tw::Shared::rng_mode)
    std::string trace;     // the trace file (default <out_dir>\twin-<game>.trace)
    std::string calls;     // the script commands traced (comma separated, `*` at the end: a prefix)
    bool rng_log = false;  // every random draw a D line (else counts on the F lines)
    int take_ms = 3000;
    std::vector<uint32_t> front_end_levels;
    bool mirror_menus = true;
    // (round T1TWIN2) the paired shots' folder (the host decides which frames: twin_channel.h kShotByte), the window's
    // client area (x, y, w, h in desktop pixels; w 0: left where the game puts it) and whether this game closes when
    // the host has gone (else it runs on alone)
    std::string shots;
    std::array<int, 4> window_rect{};
    bool window_behind = false; // (a workspace's: placed behind the user's windows)
    bool end_with_host = true;
    bool objects = false; // (round TWINTH12) an O line per object each sim frame (Profile::object_lines)
    // (round T1TWIN3) test only: publish a made-up pad of this side's own devices (the left stick up, X) on the sim
    // frames fake_from .. fake_to of each epoch - what the proof of "input in the original's window drives both" uses
    int load_delay_ms = 0; // (test only: this side's level load made slower - the first pass in a level sleeps this long)
    int fake_from = -1;
    int fake_to = -1;
};
Options g_options;

} // namespace

// --- memory and patching (shared with the per-game modules) ---
void log(const char* format, ...)
{
    if (g_log == nullptr) {
        return;
    }
    char text[2048];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    g_log("%s", text);
}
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

namespace {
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
} // namespace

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
    log("twin: %s - %d calls of 0x%08X redirected", what, count, static_cast<unsigned>(target));
    return count;
}
bool redirect_call_at(uintptr_t at, uintptr_t target, const void* to, const char* what)
{
    uint8_t opcode = 0;
    int32_t rel = 0;
    if (!read_bytes(at, &opcode, 1) || !read_bytes(at + 1, &rel, 4) || opcode != 0xE8 ||
        at + 5 + static_cast<uintptr_t>(rel) != target) {
        log("twin: patch refused - %s at 0x%08X is not a call of 0x%08X", what, static_cast<unsigned>(at),
            static_cast<unsigned>(target));
        return false;
    }
    const auto new_rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(to) - (at + 5));
    return write_code(at + 1, &new_rel, 4);
}
bool jump_from(uintptr_t at, const uint8_t* expected, size_t count, const void* to, const char* what)
{
    std::vector<uint8_t> have(count);
    if (!read_bytes(at, have.data(), have.size()) || std::memcmp(have.data(), expected, count) != 0) {
        log("twin: patch refused - %s at 0x%08X has other bytes", what, static_cast<unsigned>(at));
        return false;
    }
    std::array<uint8_t, 5> code{0xE9};
    const auto rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(to) - (at + 5));
    std::memcpy(&code[1], &rel, 4);
    return write_code(at, code.data(), code.size());
}
uint32_t checksum(const char* name)
{
    return reinterpret_cast<uint32_t(__cdecl*)(const char*)>(g_profile.checksum)(name);
}

namespace {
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
        log("twin: the shared memory %s couldn't be made (error %lu)", name.c_str(), GetLastError());
        return false;
    }
    const bool existed = GetLastError() == ERROR_ALREADY_EXISTS;
    g_shared = static_cast<tw::Shared*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(tw::Shared)));
    if (g_shared == nullptr) {
        log("twin: the shared memory %s couldn't be mapped (error %lu)", name.c_str(), GetLastError());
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
            log("twin: the shared memory %s is another version (%u, this recorder's is %u) - off", name.c_str(),
                g_shared->version, tw::kVersion);
            g_shared = nullptr;
            return false;
        }
    }
    std::memset(&me(), 0, sizeof(tw::Side));
    store(me().heartbeat, GetTickCount());
    store(me().pid, GetCurrentProcessId());
    log("twin: session %s (%s), seed %u, rng mode %u", g_options.session.c_str(), existed ? "joined" : "made",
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
uint32_t g_epoch_level = 0; // the level of the epoch (its first sim frame's)
uint32_t current_level() { return g_profile.level != nullptr ? g_profile.level() : 0U; }
bool front_end_level(uint32_t level)
{
    return level == 0 || std::find(g_options.front_end_levels.begin(), g_options.front_end_levels.end(), level) !=
                             g_options.front_end_levels.end();
}
std::array<uint32_t, 2> g_draws{};
int g_lines = 0;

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
} // namespace

bool tracing() { return g_trace != nullptr; }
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
// A script structure (THUG1's / THPS4's: {first component}; a component {u8 type, name +4, value +8, next +0xC}) as
// the trace writes one on both sides: {name=value ...}, a name as its checksum. A game whose layout isn't known writes
// {?} (Profile::params_readable): its lines compare by name, not by parameters.
void append_struct(std::string& out, uintptr_t structure, int depth)
{
    if (!g_profile.params_readable) {
        out += "{?}";
        return;
    }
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
std::string vec_text(uintptr_t at)
{
    char text[96];
    std::snprintf(text, sizeof(text), "%.5f,%.5f,%.5f", static_cast<double>(read<float>(at)),
                  static_cast<double>(read<float>(at + 4)), static_cast<double>(read<float>(at + 8)));
    return text;
}

namespace {
// --- the random streams ---
uint32_t step(uint32_t& add, uint32_t& mul, uint32_t& value)
{
    value = mul * value + add;
    const auto v = static_cast<int32_t>(value);
    mul = (mul ^ value) + static_cast<uint32_t>(v >> 4);
    add = add - 0x10101010U + static_cast<uint32_t>(v >> 3);
    return value & 0xFFFFU;
}

// (tw::kRngKeyed) each consumer's streams - the running script (its name, its object's id) or the object updating -
// seeded at its first draw of an epoch
struct Keyed {
    std::array<uint32_t, 6> streams{};
    bool seeded = false;
    uint32_t epoch = 0;
};
struct KeyHash {
    size_t operator()(uint64_t key) const { return static_cast<size_t>(key ^ (key >> 29U)); }
};
std::unordered_map<uint64_t, Keyed, KeyHash> g_keyed;
uintptr_t g_updating = 0;       // the object whose update runs now (innermost)
uintptr_t g_own_running = 0;    // (Profile::running_script 0) the script whose update runs now (innermost)
uint32_t g_key_script = 0;
uint32_t g_key_object = tw::kNoObject;
bool g_key_set = false;

uintptr_t running_script()
{
    return g_profile.running_script != 0 ? read<uintptr_t>(g_profile.running_script) : g_own_running;
}
// (round TWINTH9) Outside the sim frames, in a level this side has come into and has no epoch in yet (the level its
// skate module asks for - the load's frame and those before the first sim frame): the epoch that will start there (the
// shared count's next), else 0. THPS3's and THPS4's level objects update in their load's frame - the car generators'
// first picks, before the epoch's frame 0 - and ours does so too in their careers: both sides key those draws by the
// coming epoch, its start seeds every consumer again (g_keyed.clear at the barrier). The host's twin.cpp
// level_start_epoch is the same rule.
uint32_t level_start_epoch()
{
    if (g_shared == nullptr) {
        return 0;
    }
    const uint32_t level = current_level();
    if (level == 0 || front_end_level(level) || level == g_epoch_level) {
        return 0;
    }
    return load(g_shared->epoch_seq) + 1U;
}
uint32_t* keyed_streams()
{
    g_key_set = false;
    if (g_shared == nullptr || g_shared->rng_mode != tw::kRngKeyed) {
        return nullptr;
    }
    const uint32_t epoch = g_frame >= 0 ? g_epoch : level_start_epoch();
    if (epoch == 0) {
        return nullptr;
    }
    uint32_t script_name = 0;
    uint32_t object = tw::kNoObject;
    if (const auto script = running_script()) {
        script_name = read<uint32_t>(script + g_profile.script_name);
        const auto o = read<uintptr_t>(script + g_profile.script_object);
        object = o != 0 ? read<uint32_t>(o + g_profile.object_id) : tw::kNoObject;
    } else if (g_updating != 0) {
        object = read<uint32_t>(g_updating + g_profile.object_id);
    }
    Keyed& keyed = g_keyed[(static_cast<uint64_t>(script_name) << 32U) | object];
    if (!keyed.seeded || keyed.epoch != epoch) {
        const uint32_t value = tw::key_seed(g_shared->seed, epoch, script_name, object);
        keyed.streams = {tw::kSeedAdd, tw::kSeedMul, value, tw::kSeedAdd, tw::kSeedMul, value};
        keyed.seeded = true;
        keyed.epoch = epoch;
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
    const Stream& s = g_profile.streams[static_cast<size_t>(which)];
    return step(*reinterpret_cast<uint32_t*>(s.add), *reinterpret_cast<uint32_t*>(s.mul),
                *reinterpret_cast<uint32_t*>(s.value));
}
int scale(uint32_t sample, int limit) { return static_cast<int>(sample * static_cast<uint32_t>(limit)) >> 16; }
// (the host's D lines: the consumer, or - - for a draw from the game's own streams; round TWINTH28: then @<caller>,
// the address the draw returns to - twin_compare ignores it)
uintptr_t g_draw_caller = 0;
void note_draw(int stream, int limit, int result)
{
    ++g_draws[static_cast<size_t>(stream)];
    // (round TWINTH9: and a level start's draws, keyed - level_start_epoch)
    if (g_options.rng_log && g_trace != nullptr && (g_frame >= 0 || g_key_set)) {
        std::string line = stamp('D') + " ";
        if (g_key_set) {
            append_hex(line, g_key_script);
            line += ' ';
            append_hex(line, g_key_object);
        } else {
            line += "- -";
        }
        line += " " + std::to_string(stream) + " " + std::to_string(limit) + " " + std::to_string(result) + " @";
        append_hex(line, static_cast<uint32_t>(g_draw_caller));
        trace_line(line);
    }
    g_key_set = false;
}
// The games' Rnd / Rnd2 (the same instructions' results: the sample times the limit, a signed shift)
int __cdecl keyed_rnd(int limit)
{
    g_draw_caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
    const int result = scale(next_sample(0), limit);
    note_draw(0, limit, result);
    return result;
}
int __cdecl keyed_rnd2(int limit)
{
    g_draw_caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
    const int result = scale(next_sample(1), limit);
    note_draw(1, limit, result);
    return result;
}
void seed_streams(uint32_t value)
{
    for (const Stream& s : g_profile.streams) {
        *reinterpret_cast<uint32_t*>(s.add) = tw::kSeedAdd;
        *reinterpret_cast<uint32_t*>(s.mul) = tw::kSeedMul;
        *reinterpret_cast<uint32_t*>(s.value) = value;
    }
}
// (round TWINTH28) The game's own seed (Profile::seed): its stores, then every keyed consumer starts again.
void __cdecl game_seed(uint32_t value)
{
    seed_streams(value);
    if (!g_keyed.empty()) {
        log("twin: the game seeded its streams (%08X, epoch %u frame %d) - %u keyed consumers start again", value,
            g_epoch, g_frame, static_cast<unsigned>(g_keyed.size()));
    }
    g_keyed.clear();
}
} // namespace

} // namespace twin_side

// The spread's sample (0 .. 9999 from the first stream, as the games' inlined spreads take it) - for the per-game
// spread replacements.
extern "C" int __cdecl twin_side_spread_sample()
{
    using namespace twin_side;
    const int sample = scale(next_sample(0), 10000);
    note_draw(0, 10000, sample);
    return sample;
}

namespace twin_side {
namespace {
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
    // (round TWINTH7) outside the sim frames (a C line's stamp is then -1 -1) the main loop's pass, for the order of a
    // level's start in both games: the load, the run's reset, the skater's first update (skater_updating)
    if (g_frame < 0 && g_shared != nullptr) {
        log("twin: pass %u: %s", me().passes, w.name.c_str());
    }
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
// (round TWINTH7) The commands the game registered before the recorder came in. THPS3 and THPS4 are injected after
// their start (only THUG1's recorder goes in at the entry point), by then their start-up has copied each command's
// function from the table into its script symbol, and the interpreter calls the symbol's copy. With only the table
// patched, no C lines were written in those games (TWINTH4-6's traces had none). So every other copy of a wrapped
// command's function pointer in the process's writable memory, with the command name's checksum in the 16 bytes
// either side (a symbol entry's name), is pointed at the same thunk (THPS4: one each). A game whose symbols keep only part
// of the checksum names the slot itself (Profile::command_slot - THPS3). Under THUG1 nothing is registered yet: none.
void wrap_registered_commands(const uint8_t* thunks)
{
    if (g_wrapped.empty() || g_profile.checksum == 0) {
        return;
    }
    std::vector<std::pair<uintptr_t, size_t>> by_function; // (function, index), sorted
    std::vector<uint32_t> names(g_wrapped.size());
    for (size_t i = 0; i < g_wrapped.size(); ++i) {
        by_function.emplace_back(g_wrapped[i].original, i);
        names[i] = checksum(g_wrapped[i].name.c_str());
    }
    if (g_profile.command_slot != nullptr) {
        int put = 0;
        for (size_t i = 0; i < g_wrapped.size(); ++i) {
            const uintptr_t slot = g_profile.command_slot(names[i]);
            if (slot != 0 && read<uintptr_t>(slot) == g_wrapped[i].original) {
                const auto to = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(thunks + i * 16));
                SIZE_T written = 0;
                if (WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(slot), &to, 4, &written) != 0 &&
                    written == 4) {
                    ++put;
                }
            }
        }
        log("twin: %d of the traced commands' symbols pointed at their wrappers", put);
        return;
    }
    std::sort(by_function.begin(), by_function.end());
    const uintptr_t lowest = by_function.front().first;
    const uintptr_t highest = by_function.back().first;
    // (this search's own lists aren't symbols)
    const auto own = [&](const void* word) {
        const auto* p = static_cast<const uint8_t*>(word);
        const auto* f = reinterpret_cast<const uint8_t*>(by_function.data());
        const auto* n = reinterpret_cast<const uint8_t*>(names.data());
        return (p >= f && p < f + by_function.size() * sizeof(by_function[0])) || (p >= n && p < n + names.size() * 4);
    };
    const auto own_copy = [](const void* word, const std::vector<uint32_t>& copy) {
        const auto* p = static_cast<const uint8_t*>(word);
        const auto* c = reinterpret_cast<const uint8_t*>(copy.data());
        return p >= c && p < c + copy.size() * 4;
    };
    const HANDLE self = GetCurrentProcess();
    int patched = 0;
    MEMORY_BASIC_INFORMATION region{};
    for (uintptr_t at = 0x10000; at < 0x7FFF0000 && VirtualQuery(reinterpret_cast<const void*>(at), &region, sizeof(region)) != 0;
         at = reinterpret_cast<uintptr_t>(region.BaseAddress) + region.RegionSize) {
        const DWORD protect = region.Protect & 0xFF;
        if (region.State != MEM_COMMIT || (region.Protect & PAGE_GUARD) != 0 ||
            (protect != PAGE_READWRITE && protect != PAGE_WRITECOPY)) {
            continue;
        }
        // (read through copies, a megabyte at a time with 8 words over: a region freed meanwhile only fails the read)
        const auto base = reinterpret_cast<uintptr_t>(region.BaseAddress);
        const size_t total = region.RegionSize / 4;
        constexpr size_t kChunk = 1U << 18;
        std::vector<uint32_t> copy(kChunk + 8);
        for (size_t from = 0; from < total; from += kChunk) {
            const size_t count = (std::min)(total - from, kChunk + 8);
            SIZE_T got = 0;
            if (ReadProcessMemory(self, reinterpret_cast<const void*>(base + from * 4), copy.data(), count * 4, &got) == 0 ||
                got != count * 4) {
                continue;
            }
            for (size_t i = 4; i + 4 < count; ++i) {
                const uintptr_t value = copy[i];
                auto* word = reinterpret_cast<uint32_t*>(base + (from + i) * 4);
                if (value < lowest || value > highest || own(word) || own_copy(word, copy)) {
                    continue;
                }
                const auto found =
                    std::lower_bound(by_function.begin(), by_function.end(), std::make_pair(value, size_t{0}));
                for (auto match = found; match != by_function.end() && match->first == value; ++match) {
                    const uint32_t name = names[match->second];
                    bool named = false;
                    for (size_t other = i - 4; other <= i + 4 && !named; ++other) {
                        named = other != i && copy[other] == name;
                    }
                    if (named) {
                        const auto to = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(thunks + match->second * 16));
                        SIZE_T written = 0;
                        if (WriteProcessMemory(self, word, &to, 4, &written) != 0 && written == 4) {
                            ++patched;
                        }
                        break;
                    }
                }
            }
        }
    }
    log("twin: %d registered copies of the traced commands pointed at their wrappers", patched);
}

// The command table: {name, function} pairs around PlayMovie's (the same search as skip_movies in physrec_hook.cpp) -
// the same table form in THPS3, THPS4 and THUG1.
void wrap_commands()
{
    const Image img = image();
    static const char kName[] = "PlayMovie";
    uintptr_t name_at = 0;
    for (uintptr_t at = img.base; at + sizeof(kName) < img.end && name_at == 0; ++at) {
        char probe[sizeof(kName) + 1] = {};
        if (read_bytes(at - 1, probe, sizeof(probe)) && probe[0] == '\0' && std::memcmp(probe + 1, kName, sizeof(kName)) == 0) {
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
        log("twin: the script command table wasn't found - no C lines");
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
    log("twin: the command table at 0x%08X (%zu commands): %zu traced", static_cast<unsigned>(first), count,
        chosen.size());
    wrap_registered_commands(thunks);
}

// (round TWINTH22) The run's end (Profile::run_end_script started in an epoch): the trace ends there and this game closes
// - the host's session ends with it ("it closed") - before the run's end screen waits for a button.
void end_at_run_end(uint32_t name)
{
    if (g_profile.run_end_script == 0U || name != g_profile.run_end_script || g_epoch_index < 0 ||
        load(me().ended) != 0) {
        return;
    }
    log("twin: %s's run ended (its run-end script 0x%08X started at frame %u of epoch %d) - %s closes, the session ends",
        g_profile.game, name, load(me().sim_frames), g_epoch_index, g_profile.game);
    if (g_trace != nullptr) {
        std::fprintf(g_trace, "# ended: the run ended (0x%08x), epoch %d, %u frames\n", name, g_epoch_index,
                     load(me().sim_frames));
        std::fflush(g_trace);
    }
    store(me().in_sim, 0);
    store(me().ended, 1);
    Sleep(500); // (a shot's thread finishing its file)
    TerminateProcess(GetCurrentProcess(), 0);
}

// --- the script starts (S lines) ---
void script_start_line(uint32_t name, void* params, void* object)
{
    if (g_trace == nullptr) {
        end_at_run_end(name);
        return;
    }
    std::string line = stamp('S') + " ";
    append_hex(line, name);
    line += ' ';
    const auto o = reinterpret_cast<uintptr_t>(object);
    append_hex(line, o != 0 ? read<uint32_t>(o + g_profile.object_id) : 0U); // (ours writes 0 for no object too)
    line += ' ';
    append_struct(line, reinterpret_cast<uintptr_t>(params), 0);
    trace_line(line);
    end_at_run_end(name);
}
using SetScript4Fn = void(__fastcall*)(void* script, void* edx, uint32_t name, void* code, void* params, void* object);
void __fastcall set_script4(void* script, void* edx, uint32_t name, void* code, void* params, void* object)
{
    script_start_line(name, params, object);
    reinterpret_cast<SetScript4Fn>(g_profile.set_script)(script, edx, name, code, params, object);
}
using SetScript3Fn = void(__fastcall*)(void* script, void* edx, uint32_t name, void* params, void* object);
void __fastcall set_script3(void* script, void* edx, uint32_t name, void* params, void* object)
{
    script_start_line(name, params, object);
    reinterpret_cast<SetScript3Fn>(g_profile.set_script)(script, edx, name, params, object);
}

// --- the frames ---
uint32_t g_skater_updates = 0;
// (round TWINTH5) the level as the skater's last update found it: a pass is a sim frame of the level it updated in -
// THPS3's front-end skater updates in the pass whose start asks for the level (the level read is the one asked for),
// which made that pass the epoch's frame 0 (the shop's skater's position and stats, one frame before THPS3's own)
uint32_t g_level_at_update = 0;
uint32_t g_updates_at_poll = 0;
int g_gap = 1 << 20;
uintptr_t g_skater = 0;
PumpFn g_pump = nullptr;
bool g_pass_open = false; // (round T1TWIN3) this pass was let through the start gate: the skater's update may run

bool own_window_focused()
{
    DWORD pid = 0;
    HWND foreground = GetForegroundWindow();
    return foreground != nullptr && GetWindowThreadProcessId(foreground, &pid) != 0 && pid == GetCurrentProcessId();
}
void beat() { store(me().heartbeat, GetTickCount()); }
// A game with no pump of its own given (set_pump): this thread's window messages - a quit put back for the game's loop.
void plain_pump()
{
    MSG message{};
    while (PeekMessageA(&message, nullptr, 0, 0, PM_REMOVE) != FALSE) {
        if (message.message == WM_QUIT) {
            PostQuitMessage(static_cast<int>(message.wParam));
            return;
        }
        TranslateMessage(&message);
        DispatchMessageA(&message);
    }
}
void set_waiting(const char* text);
// A wait's step: the heartbeat, the window's messages now and then, a short sleep.
void wait_step(DWORD started)
{
    beat();
    if ((GetTickCount() - started) % 50U < 2U) {
        if (g_pump != nullptr) {
            g_pump();
        } else {
            plain_pump();
        }
    }
    Sleep(1);
}
// The barrier at an epoch's start (twin_channel.h): the epoch both sides start together, or the one this side starts
// alone (synced false) - only when the host has gone or never joined (round T1TWIN3: no timeout while it lives).
uint32_t barrier(bool* synced)
{
    const uint32_t seq = load(g_shared->epoch_seq);
    store(me().want_seq, seq);
    // (round T1TURNMS) this pass's vblank count, before `want`: the host takes its clock there at frame 0
    if (uint64_t count = 0; g_profile.vblanks != nullptr && g_profile.vblanks(&count)) {
        store(me().vblanks_lo, static_cast<uint32_t>(count));
        store(me().vblanks_hi, static_cast<uint32_t>(count >> 32U));
        store(me().vblanks_seq, seq);
    }
    // (round TWIN6) the profile's global flags, before `want`: the host copies them into its career's at frame 0
    if (std::array<uint32_t, 16> words{}; g_profile.global_flags != nullptr && g_profile.global_flags(&words)) {
        for (size_t i = 0; i < tw::kGlobalFlagWords && i < words.size(); ++i) {
            store(me().global_flags[i], words[i]);
        }
        store(me().global_flags_seq, seq);
    }
    // (round TWINTH22) the career's progress, before `want`: with --career the host makes it its career's before its
    // level starts (it waits for it at this side's first barrier in its level)
    if (CareerProgress progress; g_profile.career_progress != nullptr && g_profile.career_progress(&progress)) {
        store(me().progress_seq, 0);
        const size_t count = (std::min)(progress.words.size(), tw::kProgressSlots);
        store(me().progress_kind, progress.kind);
        store(me().progress_count, static_cast<uint32_t>(count));
        store(reinterpret_cast<uint32_t&>(me().goal_points), static_cast<uint32_t>(progress.goal_points));
        store(reinterpret_cast<uint32_t&>(me().total_goal_points), static_cast<uint32_t>(progress.total_goal_points));
        for (size_t i = 0; i < count; ++i) {
            store(me().progress[i], progress.words[i]);
        }
        store(me().progress_seq, seq + 1);
        log("twin: the career's progress published (%s: %u words, %d goal points, total %d)",
            progress.kind == tw::kProgressGoals ? "goals won" : "career words", static_cast<unsigned>(count),
            progress.goal_points, progress.total_goal_points);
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
        if (!host_alive(300000U) && (load(host().pid) != 0U || static_cast<int>(GetTickCount() - started) > 900000)) {
            InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(&g_shared->epoch_seq), static_cast<LONG>(seq + 1),
                                       static_cast<LONG>(seq));
            epoch = load(g_shared->epoch_seq);
            *synced = false;
            log("twin: the gate goes alone: host pid %u, ended %u, heartbeat %u ms ago, waited %lu ms", load(host().pid),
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
uint16_t wire_of(const uint8_t* data) { return static_cast<uint16_t>(~(data[2] | (data[3] << 8)) & 0xFFFF); }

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
// its device): the frame's size measured, not assumed. (round TWINSPOT: the spot run's rect too - keep_window_at)
void place_window_at(const std::array<int, 4>& r, bool behind)
{
    static int tries = 0;
    static uint32_t passes = 0;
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
    SetWindowPos(window, behind ? HWND_BOTTOM : nullptr, r[0] - (origin.x - outer.left), r[1] - (origin.y - outer.top),
                 width, height, SWP_NOACTIVATE | (behind ? 0U : static_cast<UINT>(SWP_NOZORDER)));
    log("twin: the window's client area put at %d,%d %dx%d (it was %ld,%ld %ldx%ld)", r[0], r[1], r[2], r[3], origin.x,
        origin.y, client.right, client.bottom);
}
void place_window() { place_window_at(g_options.window_rect, g_options.window_behind); }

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
        log("twin: the shot %s couldn't be written", path.c_str());
    }
}
#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif
// The window's client area as it shows now (PrintWindow with the composed content - a Direct3D window's too), written
// as a PNG by a thread of its own.
bool grab_client(int* out_width, int* out_height, std::vector<uint8_t>* out_bgr);
void capture_window(const std::string& path)
{
    int width = 0;
    int height = 0;
    std::vector<uint8_t> bgr;
    if (!grab_client(&width, &height, &bgr)) {
        log("twin: no window for the shot %s", path.c_str());
        return;
    }
    std::thread(write_png, path, width, height, std::move(bgr)).detach();
}
// The client area's pixels (24-bit BGR rows, top down) as the window shows them now.
bool grab_client(int* out_width, int* out_height, std::vector<uint8_t>* out_bgr)
{
    HWND window = own_window();
    RECT client{};
    if (window == nullptr || GetClientRect(window, &client) == FALSE || client.right <= 0 || client.bottom <= 0) {
        return false;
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
    if (bgr.empty()) {
        return false;
    }
    *out_width = width;
    *out_height = height;
    *out_bgr = std::move(bgr);
    return true;
}
std::string g_shot_path; // (the frame's shot, taken at the pass's end - after the frame is drawn and presented)
std::string g_shot_suffix; // "_thug1.png" / "_thps4.png"...

// The host has gone (closed, or stopped beating): this game closes too - its trace ends where the host's does, and a
// frame is never run without the host's pad (end_with_host=0: it runs on alone).
void end_with_host(const char* why)
{
    if (!g_options.end_with_host || !g_host_seen) {
        return;
    }
    log("twin: the host has gone (%s) - %s closes with it (epoch %d, %u frames)", why, g_profile.game, g_epoch_index,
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

bool pad_decided(uint8_t* data);

uint32_t g_input_frames = 0;
// (round T1TWIN3) This pass's read of this game's own devices (`data`: the port's control bytes as the device left them)
// published for the host to merge into the frame's pad, while this window has the focus.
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

void trace_frame(const uint8_t* data, bool have)
{
    SkaterView view;
    if (g_profile.skater_view != nullptr && g_skater != 0) {
        g_profile.skater_view(g_skater, &view);
    }
    std::string line = stamp('F') + " ";
    for (const float c : {view.pos.x, view.pos.y, view.pos.z}) {
        append_float(line, c);
        line += ' ';
    }
    char text[256];
    std::snprintf(text, sizeof(text), "%04x %u %u%s v=%g,%g,%g sticks=%02x%02x%02x%02x fwd=%g,%g,%g ms=%d",
                  wire_of(data) | ((data[20] & 3U) << 16), g_draws[0], g_draws[1], have ? "" : " unsynced",
                  static_cast<double>(view.vel.x), static_cast<double>(view.vel.y), static_cast<double>(view.vel.z),
                  data[4], data[5], data[6], data[7], static_cast<double>(view.fwd.x), static_cast<double>(view.fwd.y),
                  static_cast<double>(view.fwd.z), g_profile.clock_ms != nullptr ? g_profile.clock_ms() : 0);
    line += text;
    g_draws = {};
    trace_line(line);
    if (g_profile.physics_line != nullptr && g_skater != 0) {
        if (const std::string physics = g_profile.physics_line(g_skater); !physics.empty()) {
            trace_line(stamp('K') + physics);
        }
    }
    if (g_options.objects && g_profile.object_lines != nullptr) {
        g_profile.object_lines();
    }
    // (round TWIN6) the score when it changed: `T <epoch> <frame> <total> <pot> <last landed>` (the host's too)
    static int last_epoch = -1;
    static std::array<int32_t, 3> last{};
    if (std::array<int32_t, 3> now{}; g_profile.score != nullptr && g_skater != 0 && g_profile.score(g_skater, &now)) {
        if (last_epoch != g_epoch_index || now != last) {
            last_epoch = g_epoch_index;
            last = now;
            std::snprintf(text, sizeof(text), " %d %d %d", now[0], now[1], now[2]);
            trace_line(stamp('T') + text);
        }
    }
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
            log("twin: test - this side's load made %d ms slower", g_options.load_delay_ms);
            for (int waited = 0; waited < g_options.load_delay_ms; waited += 50) {
                wait_step(GetTickCount()); // (heartbeat + pump, as a load would not - the other holds at its gate)
                Sleep(49);
            }
        }
    }
    const bool in_sim = updated && !front_end_level(level) && g_level_at_update == level;
    if (!in_sim) {
        ++g_gap;
        store(me().in_sim, 0);
        g_frame = -1;
        // (menus, pauses: the host's latest pad as it is - unless this window has the focus: then its own devices)
        const uint32_t seq = load(g_shared->latest_seq);
        if (g_options.mirror_menus && seq != 0 && host_alive() && !own_window_focused()) {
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
            g_epoch = barrier(&synced);
            level_changed = false;
            ++g_epoch_index;
            g_epoch_level = level;
            char text[160];
            std::snprintf(text, sizeof(text), "E %d %u %s level=0x%08x pass=%u", g_epoch_index, g_epoch,
                          synced ? "synced" : "alone", level, me().passes);
            trace_line(text);
            std::fflush(g_trace);
            log("twin: epoch %d (%u) %s, level 0x%08x", g_epoch_index, g_epoch, synced ? "synced with the host" : "ALONE",
                level);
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
                    std::snprintf(name, sizeof(name), "e%d_f%05u_%s", g_epoch_index, k, tw::shot_reason(shot));
                    g_shot_path = g_options.shots + name + g_shot_suffix;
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
            // doesn't run a frame without its pad)
            const bool host_here = in_epoch && load(host().level) == level;
            if (!host_alive()) {
                end_with_host("waiting for its pad");
                break;
            }
            if (!coming && !host_here) {
                break;
            }
            if (static_cast<int>(GetTickCount() - started) > g_options.take_ms && (GetTickCount() - started) % 3000U < 2U) {
                log("twin: frame %d.%u waits for the host's pad (host epoch %u, frames %u, in_sim %u) for %lu ms",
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
            log("twin: frame %d.%u without the host's pad (host epoch %u, frames %u) - %u so far", g_epoch_index, k,
                load(host().epoch), load(host().sim_frames), me().unsynced);
        }
    }
    // (the skater as this frame starts: the host's live distance check - twin_channel.h Side::skater)
    SkaterView view;
    if (g_profile.skater_view != nullptr && g_skater != 0) {
        g_profile.skater_view(g_skater, &view);
    }
    for (int c = 0; c < 3; ++c) {
        const float value = c == 0 ? view.pos.x : c == 1 ? view.pos.y : view.pos.z;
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
        trace_frame(data, have);
    }
    return true;
}

} // namespace

void process_ends()
{
    if (!on() || load(me().ended) != 0) {
        return;
    }
    log("twin: %s closes (epoch %d, %u frames) - the host's session ends with it", g_profile.game, g_epoch_index,
        load(me().sim_frames));
    if (g_trace != nullptr) {
        std::fprintf(g_trace, "# ended: %s closed, epoch %d, %u frames\n", g_profile.game, g_epoch_index,
                     load(me().sim_frames));
        std::fflush(g_trace);
    }
    store(me().in_sim, 0);
    store(me().ended, 1);
}

bool on() { return g_options.on && g_shared != nullptr; }
void set_pump(PumpFn pump) { g_pump = pump; }

bool install(const Profile& profile, const std::string& ini_path, const std::string& out_dir, LogFn log_fn)
{
    g_profile = profile;
    g_log = log_fn;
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
    std::string game_lower = profile.game;
    std::transform(game_lower.begin(), game_lower.end(), game_lower.begin(),
                   [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    g_shot_suffix = "_" + game_lower + ".png";
    o.session = text("session", "default");
    o.seed = static_cast<uint32_t>(number("seed", 12345));
    const std::string rng = text("rng", "keyed");
    o.rng_mode = rng == "off"     ? tw::kRngOff
                 : rng == "epoch" ? tw::kRngEpoch
                 : rng == "frame" ? tw::kRngFrame
                                  : tw::kRngKeyed;
    o.trace = text("trace", "");
    if (o.trace.empty()) {
        o.trace = out_dir + "\\twin-" + game_lower + ".trace";
    }
    o.calls = text("calls", tw::kDefaultCalls);
    if (o.calls == "none") {
        o.calls.clear();
    }
    o.rng_log = number("rng_log", 1) != 0;
    o.mirror_menus = number("mirror_menus", 1) != 0;
    o.shots = text("shots", "");
    if (!o.shots.empty() && o.shots.back() != '\\' && o.shots.back() != '/') {
        o.shots += '\\';
    }
    if (!o.shots.empty()) {
        CreateDirectoryA(o.shots.c_str(), nullptr);
    }
    o.end_with_host = number("end_with_host", 1) != 0;
    o.objects = number("objects", 0) != 0;
    o.load_delay_ms = number("test_load_delay_ms", 0);
    o.fake_from = number("fake_input_from", -1);
    o.fake_to = number("fake_input_to", -1);
    o.window_behind = number("window_behind", 0) != 0;
    {
        const std::string rect = text("window_rect", "");
        std::array<int, 4> r{};
        if (std::sscanf(rect.c_str(), "%d,%d,%d,%d", &r[0], &r[1], &r[2], &r[3]) == 4 && r[2] > 0 && r[3] > 0) {
            o.window_rect = r;
            // (the window in desktop pixels, as the host's: per-monitor DPI aware before the game makes it)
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
        std::fprintf(g_trace, "# twin-trace 1 game=%s session=%s seed=%u rng=%s calls=%s\n", profile.game,
                     o.session.c_str(), g_shared->seed, rng.c_str(), o.calls.c_str());
        std::fflush(g_trace);
    } else {
        log("twin: can't write %s", o.trace.c_str());
    }
    bool ok = true;
    ok = jump_from(profile.rnd[0], profile.rnd_head[0].data(), 5, reinterpret_cast<const void*>(&keyed_rnd), "Rnd") && ok;
    ok = jump_from(profile.rnd[1], profile.rnd_head[1].data(), 5, reinterpret_cast<const void*>(&keyed_rnd2), "Rnd2") && ok;
    if (profile.spread != 0) {
        ok = jump_from(profile.spread, profile.spread_head.data(), 5, profile.spread_impl, "the spread") && ok;
    }
    if (profile.seed != 0) {
        ok = jump_from(profile.seed, profile.seed_head.data(), 5, reinterpret_cast<const void*>(&game_seed), "the seed") && ok;
    }
    if (profile.set_script != 0) {
        const void* wrapper = profile.set_script_args == 3 ? reinterpret_cast<const void*>(&set_script3)
                                                           : reinterpret_cast<const void*>(&set_script4);
        ok = redirect_calls(profile.set_script, wrapper, "the script start") > 0 && ok;
    }
    if (!o.calls.empty()) {
        wrap_commands();
    }
    if (profile.install_extras != nullptr) {
        ok = profile.install_extras(o.calls) && ok;
    }
    log("twin: %s side %s (trace %s), channel %s", profile.game, ok ? "in place" : "partly in place - see above",
        o.trace.c_str(), tw::kVersionStamp);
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
void script_running(uintptr_t script, bool begins)
{
    static std::vector<uintptr_t> stack;
    if (begins) {
        stack.push_back(g_own_running);
        g_own_running = script;
    } else if (!stack.empty()) {
        g_own_running = stack.back();
        stack.pop_back();
    }
}

bool skater_may_update() { return !on() || front_end_level(current_level()) || g_pass_open; }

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

// (round TWINTH5) The skater's stats published (twin_channel.h Side::stats) by the skater that updates in the epoch -
// not at the barrier: THPS3 meets it with the front end's skater still updating (the level is the one asked for), the
// level's own skater made after it (its stats read there were all 0). Again whenever another skater updates in the
// epoch or its stats change; the host puts what it finds on its skater at each sim frame (twin.cpp copy_stats).
void publish_stats(uintptr_t skater)
{
    if (!on() || g_profile.stats == nullptr || g_epoch == 0) {
        return;
    }
    std::array<float, 16> stats{};
    const int count = g_profile.stats(skater, &stats);
    if (count <= 0) {
        return;
    }
    bool same = load(me().stats_seq) == g_epoch - 1U && load(me().stats_count) == static_cast<uint32_t>(count);
    std::array<uint32_t, tw::kStatSlots> bits{};
    for (size_t i = 0; i < tw::kStatSlots && i < stats.size(); ++i) {
        std::memcpy(&bits[i], &stats[i], 4);
        same = same && load(me().stats[i]) == bits[i];
    }
    if (same) {
        return;
    }
    store(me().stats_count, 0); // (the host takes none while they change)
    for (size_t i = 0; i < tw::kStatSlots; ++i) {
        store(me().stats[i], bits[i]);
    }
    store(me().stats_seq, g_epoch - 1U);
    store(me().stats_count, static_cast<uint32_t>(count));
}

void skater_updating(uintptr_t skater)
{
    // (round TWINTH7) a skater's first update in a level, with the pass (the load and reset's passes: command_called)
    static uintptr_t noted_skater = 0;
    static uint32_t noted_level = 0;
    const uint32_t level = current_level();
    if ((skater != noted_skater || level != noted_level) && g_shared != nullptr) {
        noted_skater = skater;
        noted_level = level;
        log("twin: pass %u: the skater 0x%08X's first update in level 0x%08x", me().passes, static_cast<unsigned>(skater),
            level);
    }
    g_skater = skater;
    ++g_skater_updates;
    g_level_at_update = level;
    publish_stats(skater);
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

bool capture_png_now(const std::string& path)
{
    int width = 0;
    int height = 0;
    std::vector<uint8_t> bgr;
    if (!grab_client(&width, &height, &bgr)) {
        return false;
    }
    write_png(path, width, height, bgr);
    return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

void keep_window_at(const std::array<int, 4>& rect, bool behind) { place_window_at(rect, behind); }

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

} // namespace twin_side
