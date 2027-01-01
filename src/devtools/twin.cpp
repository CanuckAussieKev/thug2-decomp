// NOT ORIGINAL - the twin session's host (devtools/twin.h; round T1TWIN).

#include "devtools/twin.h"

#include <windows.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/down_cast.h"
#include "base/core/format.h"
#include "base/core/parse_number.h"
#include "base/maths/engine_draws.h"
#include "base/maths/random.h"
#include "devtools/fps_counter.h"
#include "devtools/physrec.h"
#include "devtools/screenshot.h"
#include "devtools/twin_channel.h"
#include "engine/ext/extension.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "engine/gfx/screen.h"
#include "engine/objects/compositemgr.h"
#include "engine/objects/dormancy.h"
#include "engine/objects/entity.h"
#include "engine/objects/input_component.h"
#include "engine/objects/motion.h"
#include "engine/objects/movable_contact.h"
#include "engine/objects/rigidbody_component.h"
#include "engine/objects/ride_tracker.h"
#include "engine/pad_input/device.h"
#include "engine/pad_input/input_source.h"
#include "engine/script/cell.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/script/qb.h"
#include "engine/script/script_tables.h"
#include "engine/script/token_reader.h"
#include "engine/script/trace_hooks.h"
#include "engine/sys/game_clock.h"
#include "engine/sys/stopwatch.h"
#include "engine/sys/tool_gate.h"
#include "game/front_end/front_end.h"
#include "game/front_end/start_level.h"
#include "game/rider/balance_trick.h"
#include "game/rider/collision_events.h"
#include "game/rider/controls.h"
#include "game/rider/core_physics.h"
#include "game/rider/rider.h"
#include "game/rider/skater_state.h"
#include "game/skate/career_moves.h"
#include "game/skate/career_profile.h"
#include "game/skate/level_intro_script.h"
#include "game/skate/point_tally.h"
#include "game/skate/ported_career.h"
#include "game/skate/skate_module.h"
#include "game/world/bouncy_object.h"
#include "platform/process_flags.h"
#include "platform/run_log.h"
#include "platform/utf8_text.h"

namespace devtools::twin {
namespace {

constexpr uint32_t kLoadMainMenu = 0xE92ECAFE; // load_mainmenu (the skate module's level in the front end)
constexpr uint32_t kLoadSilenceMs = 300000U; // (a side still loading beats rarely: the gate waits on its process, not its pulse)
constexpr uint32_t kNoOtherMs = 900000U;     // (the other hasn't joined the session at all - its start may take minutes: the gate gives up after 15)
constexpr int kSpinMilliseconds = 12;          // how long a pass waits for THUG1 before it is held (drawn again)
constexpr size_t kValueSize = 2048;
constexpr int kTraceDepth = 3;
constexpr int kMenuSettleFrames = 60; // (the main menu up this long before the twin's level starts - physrec's settle)

struct Options {
    bool on = false;
    std::string session = "default";
    uint32_t seed = 12345;
    uint32_t rng_mode = kRngKeyed;
    std::string trace;
    std::string calls;
    bool rng_log = false;
    std::string record;
    std::string replay;
    int barrier_load_ms = 120000;
    int barrier_ms = 5000;
    int take_ms = 3000; // (the lockstep's wait: logged every take_ms - never given up while THUG1 runs the epoch)
    // the paired shots (twin_channel.h kShotByte): the folder ("" none), every shot_seconds of sim frames, and when the
    // skaters are further apart than shot_distance (then twice the distance of the last such shot)
    std::string shots;
    int shot_seconds = 5;
    float shot_distance = 100.0F;
    // (round T1SKATER) one skater in both games: the level (-twin-level) started by the twin itself, in free skate with
    // a ported career's skater layer (-twin-career: its game's skater scripts, tricks, roster, Create-a-Skater set -
    // ported_career::begin_skater_layer, as the physics replayer's free skate runs) and that roster's skater
    // (-twin-skater: a master_skater_list name - THUG1's side selects the same one)
    std::string level;
    std::string career;
    std::string skater;
    // (round TWINTH21) -twin-career-mode <game mode>: the level started in that ported career's own mode (THPS4's
    // portedcareer: its goals, goal peds and career scripts, as the original's career mode the twin's --career starts)
    // instead of free skate with its skater layer - physrec::begin_career / start_career_level, the replayer's career
    // start. Empty: free skate.
    std::string career_mode;
    // (round TWINTH22) -twin-career-progress: with -twin-career-mode, the original's career progress (twin_channel.h
    // Side::progress, published at its first barrier in its level) made the career's before ours' level starts - the
    // goals won, goal points, flags that decide which goal peds, goal objects and pick-ups the level makes
    // (ported_career::put_replay_progress, as the physics replayer puts a recording's; never saved). -twin-skip-intro:
    // the level's intro not run (level_intro::suppress_for_twin - THPS3's side skips its own: the recorder's skip_intro).
    bool career_progress = false;
    bool skip_intro = false;
    // (round TWIN6) the ported career's numbered flags (-twin-flags: `<number> <name>` lines - tools/game/twin.ts writes
    // them from the career's global_flags.qb): THUG1's profile flags copied into the career's at each epoch's start
    std::string flags;
    // (round TWIN18) the source game's names of our scripts (-twin-names: `<ours> <source>` lines - tools/game/twin.ts
    // writes them from the converted levels: a script a converter put under another name, run in its place)
    std::string names;
    // (round TWINTH4) the original game's name in the notices and the log (-twin-original: THPS4, THPS3; THUG1 the
    // default) - the channel and the trace are the same for each
    std::string original = "THUG1";
    // (round TWINTH10) every moving object's position each sim frame (-twin-objects: O lines, ours alone - a run against
    // another run of ours, to find the first frame a world object parts; twin_compare / twin_bits skip them)
    bool objects = false;
};

struct State {
    Options options;
    bool started = false;
    uint32_t stats_epoch = 0;                    // (round TWINTH5) the epoch the original's stats were put in, and they
    std::array<uint32_t, kStatSlots> stats_put{}; // (copy_stats)
    Shared* shared = nullptr;
    HANDLE other_process = nullptr;
    uint32_t other_pid = 0;
    fs::OwnedStream trace;
    fs::OwnedStream record;
    int lines = 0;
    // the frames
    uint32_t skater_frames_seen = 0; // GameEntity::local_skater_frames at the last pass that ran
    bool decided = false;            // the coming pass's decision made (it holds until the pass runs)
    bool in_sim = false;
    bool need_barrier = false;
    int gap = 1 << 20;
    uint32_t level = 0;
    uint32_t epoch_level = 0;
    uint32_t epoch = 0;
    int epoch_index = -1;
    int frame = -1;          // the sim frame running now (-1: none)
    uint32_t sim_frames = 0; // frames published in the epoch
    DWORD wait_started = 0;
    bool waiting = false;
    // (round TWINTH23) the original's last frame while this game waits for it: since when (0: not watched yet), which
    // frame and at which of its passes (held_at_prompt; a new frame starts the watch again)
    DWORD out_of_frames_since = 0;
    uint32_t out_of_frames_frame = 0;
    uint32_t out_of_frames_passes = 0;
    std::array<uint32_t, 2> draws{};
    // the skater's position at each of the epoch's frames (the pad read's), for the live distance check
    std::vector<std::array<float, 3>> positions;
    float apart_next = 0.0F;
    bool timer_due = false;
    bool apart_due = false;
    float apart_distance = 0.0F;
    int shots_taken = 0;
    // (round TWIN6) the career's flag names by number (-twin-flags), and the score the last T line wrote
    std::vector<std::pair<int, uint32_t>> flag_names;
    // (round TWIN18) the source game's name of a script of ours by its name (-twin-names)
    std::unordered_map<uint32_t, uint32_t> source_names;
    std::array<int, 3> score{};
    bool score_written = false;
    // the replay's pads by (epoch, frame)
    std::unordered_map<uint64_t, std::array<uint8_t, kPadBytes>> replay;
    // the C lines' commands (their checksums) and the names written
    std::unordered_map<uint32_t, std::string> traced_commands;
    std::unordered_set<uint32_t> named;
    // (kRngKeyed) each consumer's streams, seeded at its first draw of an epoch; the last keyed draw's consumer
    struct Keyed {
        maths::RandomStreams streams{};
        bool seeded = false;
        uint32_t epoch = 0;
    };
    std::unordered_map<uint64_t, Keyed> keyed;
    uint32_t key_script = 0;
    uint32_t key_object = kNoObject;
    bool key_set = false;
    // (round T1SKATER) the main menu's frames before the twin's level start (kMenuSettleFrames), and whether it ran
    int menu_frames = 0;
    bool level_started = false;
    // (round T1TWIN3) the start gate: whether this pass was let through (the skater's tick runs only then), what the
    // screen says while it is held, and a version mismatch's notice (the twin is off then - it stays up)
    bool pass_open = false;
    std::string held_text;
    std::string mismatch;
    uint32_t merged_frames = 0; // passes whose pad took THUG1's devices in
};

State& state()
{
    static State twin;
    return twin;
}

std::string from_ini(const char* key)
{
    return platform::ini_text(game_folder_path("thug2-decomp.ini").c_str(), "debug", key, "", kValueSize - 1);
}
std::string option(const char* command_line_option, const char* ini_key)
{
    std::string value = frontend::begin_level::option_value(sys::startup_command_line(), command_line_option);
    return value.empty() ? from_ini(ini_key) : value;
}
bool command_line_switch(const char* name)
{
    const std::string& line = sys::startup_command_line();
    const std::string form = std::string("-") + name;
    for (size_t at = line.find(form); at != std::string::npos; at = line.find(form, at + 1)) {
        const size_t end = at + form.size();
        if ((at == 0 || core::at(line, at - 1) == ' ' || core::at(line, at - 1) == '-') &&
            (end == line.size() || core::at(line, end) == ' ')) {
            return true;
        }
    }
    return false;
}

uint32_t load_word(const uint32_t& word) { return *static_cast<const volatile uint32_t*>(&word); }
void store_word(uint32_t& word, uint32_t value)
{
    MemoryBarrier();
    *static_cast<volatile uint32_t*>(&word) = value;
    MemoryBarrier();
}
Side& me() { return core::at(state().shared->side, kHost); }
Side& other() { return core::at(state().shared->side, kOriginal); }

bool other_alive(uint32_t silence_ms = 15000U)
{
    State& s = state();
    const uint32_t pid = load_word(other().pid);
    if (pid == 0 || load_word(other().ended) != 0) {
        return false;
    }
    if (pid != s.other_pid) {
        if (s.other_process != nullptr) {
            CloseHandle(s.other_process);
        }
        s.other_process = OpenProcess(SYNCHRONIZE, FALSE, pid);
        s.other_pid = pid;
    }
    if (s.other_process != nullptr && WaitForSingleObject(s.other_process, 0) == WAIT_OBJECT_0) {
        return false;
    }
    return GetTickCount() - load_word(other().heartbeat) < silence_ms;
}
void beat() { store_word(me().heartbeat, GetTickCount()); }

// --- the trace ---
void trace_line(const std::string& line)
{
    State& s = state();
    if (!s.trace) {
        return;
    }
    fs::disk().stream_write(s.trace.get(), line.data(), 1, line.size());
    fs::disk().stream_write(s.trace.get(), "\n", 1, 1);
    if (++s.lines % 256 == 0) {
        fs::disk().stream_flush(s.trace.get());
    }
}
std::string stamp(char kind) { return text::format("%c %d %d", kind, state().epoch_index, state().frame); }
// `N <checksum> <name>` the first time a checksum with a known name is written.
void name_line(uint32_t checksum)
{
    State& s = state();
    if (checksum == 0 || !s.named.insert(checksum).second) {
        return;
    }
    const char* name = script::look_up_hash_name(checksum);
    if (name == nullptr && script::script_checksum_names_open()) {
        name = script::find_script_checksum_name(checksum);
    }
    if (name != nullptr) {
        trace_line(text::format("N 0x%08x %s", checksum, name));
    }
}
void append_struct(std::string& out, script::Struct* structure, int depth);
void append_value(std::string& out, script::QbValueKind kind, const script::Cell& cell, int depth)
{
    using script::QbValueKind;
    switch (kind) {
    case QbValueKind::kInteger:
        out += text::format("%d", cell.integer());
        break;
    case QbValueKind::kFloat:
        out += text::format("%.6g", static_cast<double>(cell.real()));
        break;
    case QbValueKind::kName:
        name_line(cell.low_word());
        out += text::format("#0x%08x", cell.low_word());
        break;
    case QbValueKind::kString:
    case QbValueKind::kInlineText: {
        out += '"';
        const char* text = cell.text() != nullptr ? cell.text() : "";
        for (size_t i = 0; i < 160 && text[i] != '\0'; ++i) { // (THUG1's side: the same 160 characters)
            const char c = text[i];
            if (c == '"' || c == '\\') {
                out += '\\';
            }
            out += static_cast<unsigned char>(c) < 0x20 ? ' ' : c;
        }
        out += '"';
        break;
    }
    case QbValueKind::kPair:
        if (const script::Pair* pair = cell.pair()) {
            out += text::format("(%.6g,%.6g)", static_cast<double>(pair->x()), static_cast<double>(pair->y()));
        }
        break;
    case QbValueKind::kVector:
        if (const script::Vector* vector = cell.vector()) {
            out += text::format("(%.6g,%.6g,%.6g)", static_cast<double>(vector->x()), static_cast<double>(vector->y()),
                                static_cast<double>(vector->z()));
        }
        break;
    case QbValueKind::kStruct:
    case QbValueKind::kStructRef:
        if (depth < kTraceDepth) {
            append_struct(out, cell.structure(), depth + 1);
        } else {
            out += "{..}";
        }
        break;
    case QbValueKind::kArray:
    case QbValueKind::kArrayRef:
        out += "[..]";
        break;
    default:
        out += text::format("?%d", static_cast<int>(kind));
        break;
    }
}
void append_struct(std::string& out, script::Struct* structure, int depth)
{
    out += '{';
    bool first = true;
    int count = 0;
    for (script::Component* component = structure != nullptr ? structure->step_to_entry(nullptr) : nullptr;
         component != nullptr && count < 64; component = structure->step_to_entry(component), ++count) {
        if (!first) {
            out += ' ';
        }
        first = false;
        if (component->name != 0U) {
            name_line(component->name);
            out += text::format("0x%08x=", component->name);
        }
        append_value(out, script::value_kind(*component), component->value, depth);
    }
    out += '}';
}

bool matches(const std::string& list, const char* name)
{
    size_t start = 0;
    while (start <= list.size()) {
        size_t end = list.find(',', start);
        if (end == std::string::npos) {
            end = list.size();
        }
        std::string item = list.substr(start, end - start);
        const size_t first = item.find_first_not_of(' ');
        item = first == std::string::npos ? std::string() : item.substr(first, item.find_last_not_of(' ') + 1 - first);
        if (!item.empty()) {
            const bool prefix = item.back() == '*';
            if (prefix) {
                item.pop_back();
            }
            if (prefix ? _strnicmp(name, item.c_str(), item.size()) == 0 : _stricmp(name, item.c_str()) == 0) {
                return true;
            }
        }
        start = end + 1;
    }
    return false;
}

void trace_command(const script::Script* script, script::trace_hooks::CommandKind kind, uint32_t name, uint32_t object,
                   script::Struct* args)
{
    (void)script;
    State& s = state();
    if (!s.trace) {
        return;
    }
    if (kind == script::trace_hooks::CommandKind::kStart) {
        name_line(name);
        std::string line = stamp('S') + text::format(" 0x%08x 0x%08x ", name, object);
        append_struct(line, args, 0);
        trace_line(line);
        return;
    }
    const auto found = s.traced_commands.find(name);
    if (found == s.traced_commands.end()) {
        return;
    }
    if (s.frame < 0) {
        get_log("twin: pass %u: %s", me().passes, found->second.c_str());
    }
    std::string line = stamp('C') + " " + found->second + " ";
    append_struct(line, args, 0);
    trace_line(line);
}

// The draw's consumer: `D <epoch> <frame> <script> <object> <stream> <limit> <result>` (- - for a draw from the game's
// own streams: outside sim frames, or rng mode other than keyed).
void note_draw(int stream, int limit, int result)
{
    State& s = state();
    ++core::at(s.draws, static_cast<size_t>(stream & 1));
    // (round TWINTH9: and a level start's draws, keyed - level_start_epoch)
    if (s.options.rng_log && (s.frame >= 0 || s.key_set)) {
        if (s.key_set) {
            name_line(s.key_script);
            trace_line(stamp('D') + text::format(" 0x%08x 0x%08x %d %d %d", s.key_script, s.key_object, stream, limit,
                                                 result));
        } else {
            trace_line(stamp('D') + text::format(" - - %d %d %d", stream, limit, result));
        }
    }
    s.key_set = false;
}
// (round TWIN18) A consumer's script by the source game's name for it: both games key a consumer by the name THUG1
// knows (twin_thug1.cpp reads THUG1's running script's), so a script of ours that runs THUG1's code under another name
// is keyed by THUG1's - a converter's renamed script (-twin-names) or a career layer's copy, which the layer installs
// under THUG1's name (career_moves.h layer_name_of: thug1_set_BloodOn -> BloodOn). Every other name is THUG1's own.
uint32_t source_name_of(uint32_t script_name)
{
    const State& s = state();
    if (const auto found = s.source_names.find(script_name); found != s.source_names.end()) {
        return found->second;
    }
    const uint32_t installed = ported_career::layer_name_of(script_name);
    if (installed != 0U) {
        return installed;
    }
    // (round TWINTH22) or a career's goal script the converter renamed by the career's script_prefix (thps4_<name>)
    const uint32_t unprefixed = ported_career::unprefixed_source_name(script_name);
    return unprefixed != 0U ? unprefixed : script_name;
}
// (round TWINTH9) Outside the sim frames, in a level this side has come into and has no epoch in yet - its load's frame
// and those before its first sim frame: the epoch that will start there (the shared count's next), else 0. THPS3's and
// THPS4's level objects update in their load's frame (career_physics.h kNewObjectsUpdateSameFrame) - their car
// generators' first picks come before the epoch's frame 0, from each game's own streams they differed. Both sides key
// them by the coming epoch; the epoch's start seeds every consumer again (keyed.clear in pace).
uint32_t level_start_epoch()
{
    const State& s = state();
    const modules::Skate* skate = modules::Skate::sole();
    const uint32_t level = skate != nullptr ? skate->level() : 0U;
    if (!s.options.on || s.shared == nullptr || level == 0U || level == kLoadMainMenu || level == s.epoch_level) {
        return 0U;
    }
    return load_word(s.shared->epoch_seq) + 1U;
}
// The keyed router (kRngKeyed - twin_channel.h): the drawing consumer's streams, in sim frames (and a level start's -
// level_start_epoch).
maths::RandomStreams* keyed_streams()
{
    State& s = state();
    s.key_set = false;
    if (s.shared == nullptr || s.shared->rng_mode != kRngKeyed) {
        return nullptr;
    }
    const uint32_t epoch = s.frame >= 0 ? s.epoch : level_start_epoch();
    if (epoch == 0U) {
        return nullptr;
    }
    uint32_t script_name = 0;
    uint32_t object = kNoObject;
    if (maths::engine_draws()) {
        // (round TWINTH20) the engine's own draws, keyed as the source game's: no script, no object (maths::EngineDraws)
    } else if (const script::Script* running = script::get_running_script()) {
        script_name = source_name_of(running->script_title());
        const objects::Entity* entity = running->entity().get_pull();
        object = entity != nullptr ? entity->ident() : kNoObject;
    } else if (const objects::GameEntity* ticking = objects::GameEntity::ticking()) {
        object = ticking->ident();
    }
    State::Keyed& keyed = s.keyed[(static_cast<uint64_t>(script_name) << 32U) | object];
    if (!keyed.seeded || keyed.epoch != epoch) {
        const uint32_t value = key_seed(s.shared->seed, epoch, script_name, object);
        keyed.streams = {kSeedAdd, kSeedMul, value, kSeedAdd, kSeedMul, value};
        keyed.seeded = true;
        keyed.epoch = epoch;
    }
    s.key_script = script_name;
    s.key_object = object;
    s.key_set = true;
    return &keyed.streams;
}

// (round TWINTH28) The game seeded its streams (maths::set_seed_listener): every keyed consumer starts again - the
// recorder's game_seed does the same where the source game seeds (THPS3's run start), so a consumer's draws before a
// run's start (the level's objects in its load's frames there, in the run's first frame here) count for neither.
void game_seeded(uint32_t seed)
{
    State& s = state();
    if (!s.keyed.empty()) {
        get_log("twin: the game seeded its streams (%08x, frame %d) - %zu keyed consumers start again", seed, s.frame,
                s.keyed.size());
    }
    s.keyed.clear();
}
void seed_streams(uint32_t value)
{
    maths::set_random_streams({kSeedAdd, kSeedMul, value, kSeedAdd, kSeedMul, value});
}

// --- the shared memory ---
bool open_shared()
{
    State& s = state();
    const std::string name = std::string(kNamePrefix) + s.options.session;
    HANDLE mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                        static_cast<DWORD>(sizeof(Shared)), name.c_str());
    if (mapping == nullptr) {
        get_log("twin: the shared memory %s couldn't be made (error %lu)", name.c_str(), GetLastError());
        return false;
    }
    const bool existed = GetLastError() == ERROR_ALREADY_EXISTS;
    s.shared = static_cast<Shared*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
    if (s.shared == nullptr) {
        get_log("twin: the shared memory %s couldn't be mapped (error %lu)", name.c_str(), GetLastError());
        return false;
    }
    if (!existed) {
        s.shared->version = kVersion;
        s.shared->seed = s.options.seed;
        s.shared->rng_mode = s.options.rng_mode;
        store_word(s.shared->magic, kMagic);
    } else {
        for (int i = 0; i < 200 && load_word(s.shared->magic) != kMagic; ++i) {
            Sleep(5);
        }
        if (load_word(s.shared->magic) != kMagic || s.shared->version != kVersion) {
            get_log("twin: the shared memory %s is another version (%u, this game's is %u) - off", name.c_str(),
                    s.shared->version, kVersion);
            s.mismatch = text::format("TWIN OFF: %s's recorder speaks channel version %u, this game %u - rebuild the "
                                      "recorder (tools\\physrec\\build_recorder.cmd) and start again",
                                      s.options.original.c_str(), s.shared->version, kVersion);
            fps_counter::set_notice(s.mismatch);
            s.shared = nullptr;
            return false;
        }
    }
    std::memset(&me(), 0, sizeof(Side));
    store_word(me().heartbeat, GetTickCount()); // (before the pid: a side that has joined is alive from then)
    store_word(me().pid, GetCurrentProcessId());
    get_log("twin: session %s (%s), seed %u, rng mode %u, channel %s", s.options.session.c_str(),
            existed ? "joined" : "made", s.shared->seed, s.shared->rng_mode, kVersionStamp);
    return true;
}

// (round TWINTH19) An idle pad in the replay's format: the port's ID bytes, no button down (bytes 2-3 as the PS2 pad
// sends them, a bit clear while down), the four sticks centred, no pressure.
std::array<uint8_t, kPadBytes> neutral_pad()
{
    std::array<uint8_t, kPadBytes> pad{};
    pad[1] = 0x70;
    pad[sio::kControlButtonsHigh] = 0xFF;
    pad[sio::kControlButtonsLow] = 0xFF;
    for (size_t i = 4; i < 8; ++i) {
        pad[i] = 0x80;
    }
    return pad;
}

void read_replay(const std::string& path)
{
    State& s = state();
    std::string text;
    if (!fs::read_text(path, &text)) {
        get_log("twin: ERROR - the replay %s can't be read", path.c_str());
        return;
    }
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        const std::string line = text.substr(start, end - start);
        start = end + 1;
        // P <epoch> <frame> <hex>
        if (line.size() < 2 || line[0] != 'P' || line[1] != ' ') {
            continue;
        }
        char* after = nullptr;
        const auto epoch = static_cast<uint32_t>(std::strtoul(line.c_str() + 2, &after, 10));
        const auto frame = static_cast<uint32_t>(std::strtoul(after, &after, 10));
        while (*after == ' ') {
            ++after;
        }
        std::array<uint8_t, kPadBytes> pad{};
        for (size_t i = 0; i < kPadBytes && after[2 * i] != '\0' && after[2 * i + 1] != '\0' &&
                           after[2 * i] != '\r';
             ++i) {
            const std::array<char, 3> pair = {after[2 * i], after[2 * i + 1], '\0'};
            pad[i] = static_cast<uint8_t>(std::strtoul(pair.data(), nullptr, 16));
        }
        s.replay[(static_cast<uint64_t>(epoch) << 32U) | frame] = pad;
    }
    get_log("twin: replaying %zu recorded frames from %s", s.replay.size(), path.c_str());
}

// (round TWIN18) The source game's names of our scripts: `<ours> <source>` lines (names as text).
void read_source_names(const std::string& path)
{
    State& s = state();
    std::string text;
    if (!fs::read_text(path, &text)) {
        get_log("twin: ERROR - the source names %s can't be read - renamed scripts keyed by our names", path.c_str());
        return;
    }
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string line = text.substr(start, end - start);
        start = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.pop_back();
        }
        const size_t gap = line.find(' ');
        if (gap == std::string::npos || gap == 0 || gap + 1 >= line.size()) {
            continue;
        }
        // (a name as text, or its checksum as 0x........ where the converted file had no text for it)
        const auto name_of = [](const std::string& word) {
            return word.starts_with("0x") ? static_cast<uint32_t>(std::strtoul(word.c_str() + 2, nullptr, 16))
                                          : checksums::hash_from_text(word.c_str());
        };
        s.source_names[name_of(line.substr(0, gap))] = name_of(line.substr(gap + 1));
    }
    get_log("twin: %zu source names from %s", s.source_names.size(), path.c_str());
}

// (round TWIN6) The career's numbered flags: `<number> <name>` lines.
void read_flag_names(const std::string& path)
{
    State& s = state();
    std::string text;
    if (!fs::read_text(path, &text)) {
        get_log("twin: ERROR - the flag names %s can't be read - %s's flags not copied", path.c_str(),
                s.options.original.c_str());
        return;
    }
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string line = text.substr(start, end - start);
        start = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.pop_back();
        }
        char* after = nullptr;
        const long number = std::strtol(line.c_str(), &after, 10);
        while (after != nullptr && *after == ' ') {
            ++after;
        }
        if (after == nullptr || after == line.c_str() || *after == '\0' || number < 0 ||
            number >= static_cast<long>(kGlobalFlagWords * 32U)) {
            continue;
        }
        s.flag_names.emplace_back(static_cast<int>(number), checksums::hash_from_text(after));
    }
    get_log("twin: %zu flag names from %s", s.flag_names.size(), path.c_str());
}

// (round TWIN6) THUG1's profile flags (published at the barrier: twin_channel.h Side::global_flags) put into the
// ported career's - each name of the career's global_flags.qb set or cleared as its bit is in THUG1's - at the epoch's
// frame 0, so the scripts that read profile state (THUG1's bail tip: TAP_BUTTONS_EXPLAINED) read THUG1's. The twin's
// layer only (the skater layer is never saved).
void copy_flags()
{
    State& s = state();
    if (s.flag_names.empty() || ported_career::active_career() == 0U) {
        return;
    }
    const uint32_t seq = load_word(other().global_flags_seq);
    if (seq + 1U != s.epoch) {
        get_log("twin: epoch %d - %s's flags not published for it (seq %u): the career's stay as they are",
                s.epoch_index, s.options.original.c_str(), seq);
        return;
    }
    std::array<uint32_t, kGlobalFlagWords> words{};
    for (size_t i = 0; i < kGlobalFlagWords; ++i) {
        words.at(i) = load_word(other().global_flags.at(i));
    }
    int set = 0;
    for (const auto& [number, name] : s.flag_names) {
        const bool on = (words.at(static_cast<size_t>(number) / 32U) >> (static_cast<uint32_t>(number) % 32U) & 1U) != 0U;
        ported_career::put_flag(name, on);
        set += on ? 1 : 0;
    }
    get_log("twin: epoch %d - %s's profile flags copied into the career's (%d of %zu names set)", s.epoch_index,
            s.options.original.c_str(), set,
            s.flag_names.size());
}

// (round TWINTH5) The original's skater's stats (twin_channel.h Side::stats - published by the skater that updates in
// the epoch) put on ours' at each sim frame where they are new, as the physics replayer puts a recording's (physrec.cpp
// put_stats): its save's skater, whatever stats it has there, where ours' skater layer would start the career's own
// (THPS4's hawk: ollie 3 against 5). The twin's skater only: not saved (the skater layer never is).
void copy_stats()
{
    State& s = state();
    const uint32_t count = load_word(other().stats_count);
    if (load_word(other().stats_seq) + 1U != s.epoch || count == 0U) {
        return; // (THUG1 publishes none: ours keeps its career's)
    }
    std::array<uint32_t, kStatSlots> bits{};
    for (size_t i = 0; i < kStatSlots; ++i) {
        bits.at(i) = load_word(other().stats.at(i));
    }
    if (load_word(other().stats_count) != count || (s.stats_epoch == s.epoch && s.stats_put == bits)) {
        return; // (changing while read, or put already)
    }
    objects::Entity* object = objects::find_object(0);
    if (object == nullptr) {
        return;
    }
    auto* rider = core::down_cast<objects::Rider>(object);
    std::string text;
    for (uint32_t i = 0; i < count && i < kStatSlots; ++i) {
        float value = 0.0F;
        std::memcpy(&value, &bits.at(i), sizeof(value));
        rider->set_stat_override(static_cast<int>(i), value);
        text += (i == 0 ? "" : ",") + text::format("%g", static_cast<double>(value));
    }
    s.stats_epoch = s.epoch;
    s.stats_put = bits;
    get_log("twin: epoch %d frame %d - %s's skater's %u stats put on ours (%s)", s.epoch_index, s.frame,
            s.options.original.c_str(), count, text.c_str());
}

// (round TWIN6) The skater's score as THUG1's recorder writes it: `T <epoch> <frame> <total> <pot> <last landed>` - the
// total, the score pot (base x multiplier, as SkaterGetScoreInfo's scorepot) and the last trick landed's score - at a
// sim frame's pad read whenever one of them changed.
void score_line()
{
    State& s = state();
    objects::Entity* object = objects::find_object(0);
    if (object == nullptr) {
        return;
    }
    modules::PointTally* score = core::down_cast<objects::Rider>(object)->get_points_total();
    if (score == nullptr) {
        return;
    }
    const double pot = static_cast<double>(score->pot()) * score->multiplier();
    const std::array<int, 3> now = {score->get_total_score(), static_cast<int>(static_cast<int64_t>(pot)),
                                    score->pot_score()};
    if (s.score_written && now == s.score) {
        return;
    }
    s.score = now;
    s.score_written = true;
    trace_line(stamp('T') + text::format(" %d %d %d", now[0], now[1], now[2]));
}

// The game quits (TwinExtension::game_quitting): the trace and the pads written out, THUG1 told (it closes too - twin_thug1.cpp).
void shut_down()
{
    State& s = state();
    if (s.shared != nullptr) {
        store_word(me().ended, 1);
        store_word(me().in_sim, 0);
    }
    if (s.trace) {
        trace_line(text::format("# ended: epoch %d, %u frames published, %d shots, %u passes with %s's input", s.epoch_index,
                                s.sim_frames, s.shots_taken, s.merged_frames, s.options.original.c_str()));
        fs::disk().stream_flush(s.trace.get());
    }
    if (s.record) {
        fs::disk().stream_flush(s.record.get());
    }
}

// (round T1TWIN4) THUG1 has gone in the middle of the session (its window closed, its process ended or silent): the
// session is over here too - the trace ends where THUG1's did, with no frame THUG1 never ran (the user's session of
// 2026-12-22: THUG1 closed at its frame 37480 and this game ran 143 more frames alone before it was closed, so the
// traces' frame counts differed). This game plays on as an ordinary game: the gate open, the random numbers its own.
void end_without_thug1(const char* why)
{
    State& s = state();
    get_log("twin: %s has gone (%s) at its frame %u of epoch %u - the session ends here (this game published %u of epoch "
            "%d); the game plays on without the twin",
            s.options.original.c_str(), why, load_word(other().sim_frames), load_word(other().epoch), s.sim_frames, s.epoch_index);
    store_word(me().in_sim, 0);
    store_word(me().ended, 1);
    if (s.trace) {
        trace_line(text::format("# ended: %s has gone (%s) at its frame %u; epoch %d, %u frames published, %d shots, "
                                "%u passes with %s's input",
                                s.options.original.c_str(), why, load_word(other().sim_frames), s.epoch_index,
                                s.sim_frames, s.shots_taken, s.merged_frames, s.options.original.c_str()));
        fs::disk().stream_flush(s.trace.get());
        s.trace.reset();
    }
    if (s.record) {
        fs::disk().stream_flush(s.record.get());
        s.record.reset();
    }
    s.frame = -1; // (no keyed random numbers from here: note_draw / keyed_streams route only inside a twin frame)
    s.pass_open = false;
    s.options.on = false; // (the gate opens: skater_gate lets every tick run)
    skater::force_source_input_rules(false); // (the player's own rules again)
    sys::tool_gate::hold_shut(false);        // (round TWIN5: our tools again)
    fps_counter::set_notice(text::format("TWIN OVER: %s closed - the traces end here", s.options.original.c_str()));
}

// The paired shot for frame k (twin_channel.h kShotByte): its reason, or kShotNone - asked of our screenshot writer
// first (one picture at a time: a shot it can't take now stays due for the next frame).
uint8_t shot_for(uint32_t k, const std::array<float, 3>& at)
{
    State& s = state();
    if (s.options.shots.empty()) {
        return kShotNone;
    }
    if (k == 0) {
        s.positions.clear(); // (an epoch's own frames: THUG1's skater_frame is compared with this epoch's)
    }
    if (k >= s.positions.size()) {
        s.positions.resize(k + 1);
    }
    core::at(s.positions, k) = at;
    if (k == 0) {
        s.apart_next = s.options.shot_distance;
        s.timer_due = false;
        s.apart_due = false;
    }
    const auto every = static_cast<uint32_t>(s.options.shot_seconds) * 60U;
    if (every != 0U && k != 0U && k % every == 0U) {
        s.timer_due = true;
    }
    // (THUG1's skater as it published it - at its frame f's pad read, ours at the same frame's in positions)
    const uint32_t f = load_word(other().skater_frame);
    if (s.options.shot_distance > 0.0F && load_word(other().epoch) == s.epoch && f < s.positions.size() && f <= k) {
        std::array<float, 3> them{};
        for (size_t c = 0; c < 3; ++c) {
            const uint32_t bits = load_word(core::at(other().skater, c));
            std::memcpy(&core::at(them, c), &bits, sizeof(float));
        }
        const std::array<float, 3>& mine = core::at(s.positions, f);
        const float dx = mine[0] - them[0];
        const float dy = mine[1] - them[1];
        const float dz = mine[2] - them[2];
        const float apart = std::sqrt((dx * dx) + (dy * dy) + (dz * dz));
        if (apart > s.apart_next) {
            s.apart_due = true;
            s.apart_distance = apart;
            s.apart_next = apart * 2.0F;
        }
    }
    const uint8_t reason = k == 0U ? kShotFirst : s.apart_due ? kShotApart : s.timer_due ? kShotTimer : kShotNone;
    if (reason == kShotNone) {
        return kShotNone;
    }
    const std::string path =
        s.options.shots + text::format("e%d_f%05u_%s_ours.png", s.epoch_index, k, shot_reason(reason));
    const std::string note = reason == kShotApart ? text::format("twin shot %d.%u (%.0f apart)", s.epoch_index, k,
                                                                 static_cast<double>(s.apart_distance))
                                                  : text::format("twin shot %d.%u", s.epoch_index, k);
    if (!sys::screenshot::request_event_shot(note, path)) {
        return kShotNone;
    }
    if (reason == kShotApart) {
        s.apart_due = false;
    } else if (reason == kShotTimer) {
        s.timer_due = false;
    }
    ++s.shots_taken;
    trace_line(stamp('P') + text::format(" %s e%d_f%05u_%s", shot_reason(reason), s.epoch_index, k, shot_reason(reason)));
    return reason;
}

// (round TWIN9) What can hold the skater's speed: OverrideLimits' limits (time, max, max max, friction, gravity), the
// speed override's factor, the velocity lock, the ride (1: riding a moving object) and the frame's length; then, with
// [debug] collision_events=1, the horizontal speed at each checkpoint of the frame (ck=label:speed ...). THUG1's
// tracer writes the same fields from THUG.exe's core physics (tools/physrec/recorder/twin_thug1.cpp).
std::string speed_hold_text(const skater::SkaterPhysicsModule* core)
{
    const auto& limits = core->speed_limits();
    const objects::MovingSurfaceModule* contact = core->ride();
    const bool riding = contact != nullptr && contact->ride() != nullptr;
    std::string text = text::format(" limits=%.4g,%.6g,%.6g,%.4g,%.4g override=%.4g lock=%u ride=%d dt=%.6g",
                                    static_cast<double>(limits.time), static_cast<double>(limits.max),
                                    static_cast<double>(limits.max_max), static_cast<double>(limits.friction),
                                    static_cast<double>(limits.gravity), static_cast<double>(core->speed_override()),
                                    core->lock_velocity(), riding ? 1 : 0, static_cast<double>(core->frame_length()));
    // (round TWIN11) the ridden object: its id and where it is (the wall-ahead hit's object id to compare with)
    if (riding) {
        if (const objects::GameEntity* ridden = contact->ride()->entity().get_pull(); ridden != nullptr) {
            const maths::Vec4& at = ridden->at_point();
            text += text::format(" ride_obj=%08x@%.4f,%.4f,%.4f", ridden->ident(), static_cast<double>(at.x),
                                 static_cast<double>(at.y), static_cast<double>(at.z));
        }
    }
    // (round TWIN13) the vert air: its flags (vert air, on the wall, left the vert), the record (takeoff, wall normal,
    // the feeler's step) and, with [debug] collision_events=1, what the wall feeler found this frame (vw=)
    if (const objects::RiderPoseState* flags = core->state(); flags != nullptr) {
        const maths::Vec4& to = core->vert_takeoff();
        const maths::Vec4& wn = core->vert_wall_normal();
        text += text::format(" vert=%u%u%u to=%.4f,%.4f,%.4f wn=%.5f,%.5f,%.5f step=%.4g",
                             static_cast<unsigned>(flags->is_on(objects::PoseFlag::kVertAir)),
                             static_cast<unsigned>(flags->is_on(objects::PoseFlag::kVertWall)),
                             static_cast<unsigned>(flags->is_on(objects::PoseFlag::kLeftVert)), static_cast<double>(to.x),
                             static_cast<double>(to.y), static_cast<double>(to.z), static_cast<double>(wn.x),
                             static_cast<double>(wn.y), static_cast<double>(wn.z), static_cast<double>(core->vert_step()));
    }
    if (const std::string wall = skater::collision_events::take_vert_wall_notes(); !wall.empty()) {
        text += " vw=" + wall;
    }
    if (const std::string marks = skater::collision_events::frame_marks_text(); !marks.empty()) {
        text += " ck=" + marks;
    }
    return text;
}

// (round T1TWIN2) The skater's physics this frame - what decides its pushing and its speed: the K line.
std::string physics_line()
{
    modules::Skate* skate = modules::Skate::sole();
    objects::Rider* rider = skate != nullptr ? skate->get_skater_at(0) : nullptr;
    skater::SkaterPhysicsModule* core = rider != nullptr ? rider->core_physics() : nullptr;
    if (core == nullptr || core->state() == nullptr) {
        return {};
    }
    constexpr int kStatsSpeed = 3;
    constexpr uint32_t kKickoffSpeed = 0x4610C2E3; // Skater_Max_Standing_Kick_Speed_Stat
    constexpr uint32_t kPush = 0x5F9B864D;         // Physics_Standing_Acceleration_Stat
    const bool crouched = core->state()->is_on(objects::PoseFlag::kCrouched) != 0U;
    return text::format(" speed_stat=%.2g kick_speed=%.1f push=%.1f auto_kick=%u no_kick=%u crouched=%d state=%d "
                        "can_push=%d rolling=%.3g down=%u can_brake=%u braking=%u balance=%08x triggers=%s",
                        static_cast<double>(rider->fetch_tally(kStatsSpeed)),
                        static_cast<double>(rider->get_scaled_physics(kKickoffSpeed)),
                        static_cast<double>(rider->get_scaled_physics(kPush)), core->auto_kick(), core->no_kick(),
                        static_cast<int>(crouched), core->state()->cur_phase(), static_cast<int>(core->can_push_off()),
                        static_cast<double>(core->rolling_friction()),
                        // (round T1BRAKE) what decides braking: down held, CanBrakeOn / Off, the brake's flag, the
                        // balance trick (0 = none: the brake test runs)
                        core->input() != nullptr ? core->input()->pad_primary().btn_down().held_down() : 0U,
                        core->can_brake(), core->braking(),
                        core->balance() != nullptr ? core->balance()->trick() : 0U,
                        // (round T1TWININPUT) the trigger tests' rules: "both" (L2 + R2) or "either" (PartyMod's PS2)
                        skater::triggers_either() ? "either" : "both") +
           speed_hold_text(core) +
           // (round TWIN14) the position, up and facing rows as float bits (THUG1's K line: object +0x40 / +0x70 /
           // +0x80), the drift the %.6g of the F line hides
           " pb=" + skater::collision_events::bits_text(rider->at_point()) +
           " ub=" + skater::collision_events::bits_text(::core::at(rider->basis_frame().row, 1)) +
           " fb=" + skater::collision_events::bits_text(::core::at(rider->basis_frame().row, 2)) +
           // (round TWINTH12) and the velocity's (the THPS sides' vl=: twin_bits compares it where the original writes it)
           " vl=" + skater::collision_events::bits_text(rider->vel()) +
           // (round THPS4DRIFT) where the far objects are measured from this frame (THPS4's recorder writes its own)
           " view=" + (skate->no_camera() ? "none" : skater::collision_events::bits_text(skate->viewer_pos()));
}

// (round TWINTH10) -twin-objects: `O <epoch> <frame> <id> <x> <y> <z>` (float bits) for each object with a motion or
// rigid body component (round TWINTH27: or THPS3's and THPS4's bouncy object), in the object list's order, as the frame's pad is read.
void object_line(objects::Entity* object, void* /*data*/)
{
    auto* composite = core::down_cast<objects::GameEntity>(object);
    if (composite->fetch_module(objects::KinematicsModule::kType) == nullptr &&
        composite->fetch_module(objects::BodyDynamicsModule::kType) == nullptr &&
        composite->fetch_module(objects::BouncyObjectModule::kType) == nullptr) {
        return;
    }
    const maths::Vec4& at = composite->at_point();
    std::string line = stamp('O') + text::format(" 0x%08x %08x %08x %08x", composite->ident(), std::bit_cast<uint32_t>(at.x),
                                                 std::bit_cast<uint32_t>(at.y), std::bit_cast<uint32_t>(at.z));
    // (round TWINTH28) and the first-frames counter of a source game's far test (THPS4's +0x2A4: c=, as its O lines)
    if (objects::suspend_as_source()) {
        if (const int counter = objects::source_far_counter(composite); counter >= 0) {
            line += text::format(" c=%d", counter);
        }
    }
    trace_line(line);
}
void object_lines()
{
    if (objects::EntityHub* manager = objects::object_hub_slot().get()) {
        manager->for_each(object_line, nullptr);
    }
}

// The start gate (GameEntity::set_skater_gate): the skater's tick runs only in a pass that pace() let through as a sim
// frame - past the barrier with THUG1 - in a level that is a game's (not the front end's). The tick the gate refuses is
// still counted by GameEntity::local_skater_frames: it is what tells the next pass's decide() that the skater is ready.
bool skater_gate()
{
    const State& s = state();
    if (!s.options.on || s.shared == nullptr) {
        return true;
    }
    const modules::Skate* skate = modules::Skate::sole();
    const uint32_t level = skate != nullptr ? skate->level() : 0U;
    const bool runs =
        level == 0U || level == kLoadMainMenu || s.pass_open || (!s.options.level.empty() && !s.level_started);
    // (round TWINTH7) the skater's first tick in a level, with the main loop's pass - the original's side logs the same
    // (twin_side.cpp skater_updating), and both the passes of the traced commands outside sim frames (trace_command)
    static uint32_t noted_level = 0;
    if (runs && level != noted_level) {
        noted_level = level;
        get_log("twin: pass %u: the skater's first update in level 0x%08x", me().passes, level);
    }
    return runs;
}

void start()
{
    State& s = state();
    s.started = true;
    Options& o = s.options;
    o.on = command_line_switch("twin") || from_ini("twin") == "1";
    if (!o.on) {
        return;
    }
    const auto text_or = [](const std::string& value, const char* fallback) { return value.empty() ? fallback : value; };
    o.session = text_or(option("twin-session", "twin_session"), "default");
    o.seed = static_cast<uint32_t>(std::strtoul(text_or(option("twin-seed", "twin_seed"), "12345").c_str(), nullptr, 10));
    const std::string rng = text_or(option("twin-rng", "twin_rng"), "keyed");
    o.rng_mode = rng == "off" ? kRngOff : rng == "epoch" ? kRngEpoch : rng == "frame" ? kRngFrame : kRngKeyed;
    o.trace = text_or(option("twin-trace", "twin_trace"), "");
    if (o.trace.empty()) {
        o.trace = game_folder_path("twin-ours.trace");
    }
    o.calls = text_or(option("twin-calls", "twin_calls"), kDefaultCalls);
    if (o.calls == "none") {
        o.calls.clear();
    }
    o.rng_log = !command_line_switch("twin-no-rng-log") && from_ini("twin_rng_log") != "0";
    o.record = option("twin-record", "twin_record");
    o.replay = option("twin-replay", "twin_replay");
    o.shots = option("twin-shots", "twin_shots");
    if (!o.shots.empty() && o.shots.back() != '\\' && o.shots.back() != '/') {
        o.shots += '\\';
    }
    if (const std::string every = option("twin-shot-seconds", "twin_shot_seconds"); !every.empty()) {
        o.shot_seconds = std::max(0, std::atoi(every.c_str()));
    }
    if (const std::string apart = option("twin-shot-distance", "twin_shot_distance"); !apart.empty()) {
        o.shot_distance = static_cast<float>(std::atof(apart.c_str()));
    }
    o.level = option("twin-level", "twin_level");
    o.career = option("twin-career", "twin_career");
    o.skater = option("twin-skater", "twin_skater");
    o.career_mode = option("twin-career-mode", "twin_career_mode");
    o.career_progress = command_line_switch("twin-career-progress") || from_ini("twin_career_progress") == "1";
    o.skip_intro = command_line_switch("twin-skip-intro") || from_ini("twin_skip_intro") == "1";
    ported_career::level_intro::suppress_for_twin(o.skip_intro);
    o.flags = option("twin-flags", "twin_flags");
    o.names = option("twin-names", "twin_names");
    o.original = text_or(option("twin-original", "twin_original"), "THUG1");
    o.objects = command_line_switch("twin-objects") || from_ini("twin_objects") == "1";
    if (!open_shared()) {
        o.on = false;
        return;
    }
    s.trace = fs::open_stream(o.trace.c_str(), "wb");
    if (s.trace) {
        fs::print_to(s.trace.get(), "# twin-trace 1 game=ours session=%s seed=%u rng=%s calls=%s\n", o.session.c_str(),
                     s.shared->seed, rng.c_str(), o.calls.c_str());
        fs::disk().stream_flush(s.trace.get());
    } else {
        get_log("twin: ERROR - can't write %s", o.trace.c_str());
    }
    if (!o.record.empty()) {
        s.record = fs::open_stream(o.record.c_str(), "wb");
        if (s.record) {
            fs::print_to(s.record.get(), "# twin-pads 1 session=%s seed=%u rng=%s\n", o.session.c_str(),
                         s.shared->seed, rng.c_str());
        }
    }
    if (!o.replay.empty()) {
        read_replay(o.replay);
    }
    if (!o.flags.empty()) {
        read_flag_names(o.flags);
    }
    if (!o.names.empty()) {
        read_source_names(o.names);
    }
    if (!o.calls.empty()) {
        for (const script::NativeCommand& command : script::cfunction_table()) {
            if (command.name != nullptr && matches(o.calls, command.name)) {
                s.traced_commands.emplace(checksums::hash_from_text(command.name), command.name);
            }
        }
        // (round TWIN6) a name given whole is traced whatever it is - a member function (the skater's StartGap /
        // EndGap / FirstTimeOnThisRail, which the command table hasn't), a script called as a statement; a `Name*`
        // prefix stays the command table's
        size_t from = 0;
        while (from <= o.calls.size()) {
            size_t to = o.calls.find(',', from);
            if (to == std::string::npos) {
                to = o.calls.size();
            }
            std::string item = o.calls.substr(from, to - from);
            from = to + 1;
            const size_t first = item.find_first_not_of(' ');
            item = first == std::string::npos ? std::string() : item.substr(first, item.find_last_not_of(' ') + 1 - first);
            if (!item.empty() && item.back() != '*') {
                s.traced_commands.emplace(checksums::hash_from_text(item.c_str()), item);
            }
        }
    }
    script::trace_hooks::hooks().twin = &trace_command;
    // (round T1TWININPUT) like with like: the ported career's trigger tests as its game's own exe has them
    // (skater::source_input_rules) - THUG1 runs without PartyMod's PS2 trigger patch (tools/game/twin.ts).
    skater::force_source_input_rules(true);
    // (round TWIN5) and none of our tools - THUG1 has none: debug mode's CD the disc build's (no viewer, no DEBUG
    // OPTIONS), no THAW BMX bike in the level (sys/tool_gate.h hold_shut)
    sys::tool_gate::hold_shut(true);
    objects::GameEntity::set_skater_gate(&skater_gate);
    maths::set_draw_listener(&note_draw);
    maths::set_keyed_router(&keyed_streams);
    maths::set_seed_listener(&game_seeded);
    get_log("twin: the host's part is on (trace %s, %zu script commands traced%s%s%s%s)", o.trace.c_str(),
            s.traced_commands.size(), o.record.empty() ? "" : ", recording the pads", o.replay.empty() ? "" : ", replaying",
            o.shots.empty() ? "" : ", paired shots in ", o.shots.c_str());
}

bool on()
{
    State& s = state();
    if (!s.started) {
        start();
    }
    return s.options.on && s.shared != nullptr;
}

// --- the passes ---
// The coming pass's decision (made once, at the first loop_pace after the last pass that ran): a sim frame if the
// last pass ran the local skater's tick in a level.
void decide()
{
    State& s = state();
    const uint32_t frames = objects::GameEntity::local_skater_frames();
    const bool updated = frames != s.skater_frames_seen;
    s.skater_frames_seen = frames;
    s.level = modules::Skate::sole() != nullptr ? modules::Skate::sole()->level() : 0U;
    store_word(me().level, s.level);
    // (round T1TWIN3: with the twin's own level start pending - the menu's frames count towards it, and a held pass runs none
    // - the front end isn't a sim whatever its shop level's skater does)
    const bool start_pending = !s.options.level.empty() && !s.level_started;
    s.in_sim = updated && s.level != 0U && s.level != kLoadMainMenu && !start_pending;
    if (!s.in_sim) {
        ++s.gap;
        s.need_barrier = false;
        return;
    }
    // (and when THUG1 waits at the barrier for a new epoch - it came into a level, or out of a pause, while this side
    // played on: both start one together, the resync)
    const bool other_waits = load_word(other().want) != 0 && load_word(other().want_seq) == load_word(s.shared->epoch_seq);
    s.need_barrier = s.gap >= kGapPasses || s.epoch_index < 0 || s.level != s.epoch_level || other_waits;
    s.gap = 0;
}

// (round TWINTH23) The original held outside its sim frames for good while this game waits for it: its passes run on
// (it lives, its main loop turns) but no new frame of the epoch comes for kPromptHoldMs and kPromptHoldPasses - a prompt
// waiting for a button nobody presses (THPS3's "All Goals Complete - Press X to Continue": a goal got mid-run completing
// the level - GoalViewAllGoalCompleteCheck -> EndGameGoalsComplete's WaitForControllerPressedXNoDebounce, which no
// recorded pad answers). A pause or load in the same level is shorter. True: the session ends (no pair left waiting).
constexpr DWORD kPromptHoldMs = 20000;
constexpr uint32_t kPromptHoldPasses = 600;
bool held_at_prompt()
{
    State& s = state();
    const uint32_t frame = load_word(other().sim_frames);
    const uint32_t passes = load_word(other().passes);
    if (s.out_of_frames_since == 0 || frame != s.out_of_frames_frame) {
        s.out_of_frames_since = GetTickCount();
        s.out_of_frames_frame = frame;
        s.out_of_frames_passes = passes;
        return false;
    }
    return GetTickCount() - s.out_of_frames_since > kPromptHoldMs && passes - s.out_of_frames_passes > kPromptHoldPasses;
}

// The barrier (twin_channel.h): true once this side is through it.
bool barrier_step(bool* synced)
{
    State& s = state();
    Shared& shared = *s.shared;
    if (!s.waiting) {
        s.waiting = true;
        s.wait_started = GetTickCount();
        store_word(me().in_sim, 0);
        store_word(me().want_seq, load_word(shared.epoch_seq));
        store_word(me().want, 1);
        store_word(me().gate, 1);
    }
    const uint32_t seq = load_word(me().want_seq);
    const DWORD spin_start = GetTickCount();
    for (;;) {
        const uint32_t now = load_word(shared.epoch_seq);
        bool through = false;
        *synced = true;
        if (now != seq) {
            s.epoch = now;
            through = true;
        } else if (load_word(other().want) != 0 && load_word(other().want_seq) == seq) {
            InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(&shared.epoch_seq), static_cast<LONG>(seq + 1),
                                       static_cast<LONG>(seq));
            s.epoch = load_word(shared.epoch_seq);
            through = true;
        } else if (!other_alive(kLoadSilenceMs) &&
                   (load_word(other().pid) != 0U || GetTickCount() - s.wait_started > kNoOtherMs)) {
            // (round T1TWIN3: the only way through alone - the other has gone, or never came; a long load isn't gone:
            // its process is alive and the gate holds for as long as it takes)
            InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(&shared.epoch_seq), static_cast<LONG>(seq + 1),
                                       static_cast<LONG>(seq));
            s.epoch = load_word(shared.epoch_seq);
            *synced = false;
            through = true;
        }
        if (through) {
            s.waiting = false;
            store_word(me().epoch, s.epoch);
            store_word(me().sim_frames, 0);
            store_word(me().in_sim, 1);
            store_word(me().want, 0);
            store_word(me().gate, 0);
            return true;
        }
        if (static_cast<int>(GetTickCount() - spin_start) > kSpinMilliseconds) {
            s.held_text = load_word(other().epoch) == 0U && load_word(other().passes) == 0U
                              ? text::format("TWIN: waiting for %s to start", s.options.original.c_str())
                              : text::format("TWIN: loaded - waiting for %s to load", s.options.original.c_str());
            return false;
        }
        Sleep(1);
    }
}

// Whether frame k may run: THUG1 (in this epoch, in sim, alive) has taken frame k - 1 - waited for a moment here, then
// the pass held (drawn again) and asked again.
bool lockstep_ready()
{
    State& s = state();
    if (s.sim_frames == 0) {
        return true;
    }
    const DWORD spin_start = GetTickCount();
    for (;;) {
        // (THUG1 in its sim frames, or in a gap in the same level - a moment's hold, a pause: waited for)
        const bool other_in_sim = load_word(other().in_sim) != 0;
        const bool behind = load_word(other().epoch) == s.epoch && load_word(other().sim_frames) < s.sim_frames &&
                            (other_in_sim || load_word(other().level) == s.level);
        if (behind && load_word(other().want) != 0) {
            return true; // (THUG1 begins a new epoch: pace's next pass starts it here too)
        }
        if (!behind) {
            s.waiting = false;
            s.out_of_frames_since = 0;
            return true;
        }
        // (round T1TWIN4: THUG1 behind and gone or silent - no frame without it; held until it beats again or pace() ends
        // the session - before, this ran the frame alone)
        if (held_at_prompt()) {
            end_without_thug1("it holds outside its frames - a prompt waits for a button");
            return false;
        }
        if (!other_alive()) {
            state().held_text = text::format("TWIN: %s doesn't answer", s.options.original.c_str());
            return false;
        }
        if (!s.waiting) {
            s.waiting = true;
            s.wait_started = GetTickCount();
            store_word(me().waits, me().waits + 1);
        }
        // (no giving up while THUG1 runs this epoch: a frame run without it is a frame the traces can't compare - round
        // T1TWIN2, where THUG1's 3 s timeouts let the games part. Logged now and then; the pass is held, drawn again.)
        if (static_cast<int>(GetTickCount() - s.wait_started) > s.options.take_ms) {
            get_log("twin: frame %d.%u waits for %s (it has taken %u, in_sim %u) for %u ms", s.epoch_index, s.sim_frames,
                    s.options.original.c_str(),
                    load_word(other().sim_frames), load_word(other().in_sim), GetTickCount() - s.wait_started);
            s.wait_started = GetTickCount();
        }
        if (static_cast<int>(GetTickCount() - spin_start) > kSpinMilliseconds) {
            state().held_text = text::format("TWIN: waiting for %s", s.options.original.c_str());
            return false;
        }
        Sleep(0);
    }
}

bool pace(ext::LoopPace* pace)
{
    if (!on()) {
        return false;
    }
    State& s = state();
    // (round T1TWIN4) THUG1 joined, played an epoch with this game and has gone: the session ends here too (a THUG1
    // that never joined leaves the barrier's own "alone" path as it was)
    if (s.epoch_index >= 0 && load_word(other().pid) != 0U && !other_alive(kLoadSilenceMs)) {
        end_without_thug1(load_word(other().ended) != 0U ? "it closed" : "its process ended or went silent");
        return false;
    }
    beat();
    store_word(me().passes, me().passes + 1);
    // (round TWIN8) a loop the level cover holds (engine/gfx/level_cover.h: the level's first frames under the loading
    // screen) is no pass: no simulation step runs in it - the skater's tick neither, so a decision made here took the
    // first loop after the cover for a gap (not a sim frame: its world stepped, the skater gated) - one world step more
    // than THUG1's, which has no cover: NJ's cars a frame ahead from the level's start (session 20261224-100811, the
    // skitch 3 frames late at 1910). Nothing decided, counted or let through here; the decision waits for the loop
    // that steps.
    if (pace->covered) {
        return false;
    }
    if (!s.decided) {
        decide();
        s.decided = true;
    }
    bool hold = false;
    s.held_text.clear();
    if (s.in_sim) {
        // (THUG1 waits at the barrier for a new epoch - asked again while this pass is held)
        if (!s.need_barrier && load_word(other().want) != 0 &&
            load_word(other().want_seq) == load_word(s.shared->epoch_seq)) {
            s.need_barrier = true;
            s.waiting = false;
        }
        if (s.need_barrier) {
            bool synced = false;
            if (barrier_step(&synced)) {
                s.need_barrier = false;
                ++s.epoch_index;
                s.epoch_level = s.level;
                s.sim_frames = 0;
                s.keyed.clear();
                trace_line(text::format("E %d %u %s level=0x%08x pass=%u", s.epoch_index, s.epoch,
                                        synced ? "synced" : "alone", s.level, me().passes));
                if (s.trace) {
                    fs::disk().stream_flush(s.trace.get());
                }
                get_log("twin: epoch %d (%u) %s, level %08x", s.epoch_index, s.epoch,
                        synced ? "synced with the original" : "ALONE", s.level);
                if (s.shared->rng_mode == kRngEpoch) {
                    seed_streams(frame_seed(s.shared->seed, s.epoch, 0));
                }
            } else {
                hold = true;
            }
        }
        if (!hold && !lockstep_ready()) {
            hold = true;
        }
    } else {
        store_word(me().in_sim, 0);
    }
    fps_counter::set_notice(hold ? s.held_text : (s.mismatch.empty() ? std::string() : s.mismatch));
    if (hold) {
        s.pass_open = false;
        pace->hold = true;
        return true;
    }
    s.pass_open = s.in_sim; // (the start gate: only a sim frame, past the barrier, lets the skater's tick run)
    s.decided = false;      // (this pass runs: the next one decides again)
    return false;
}

// (round T1TURNMS) The epoch's frame 0: this game's vblank count put at THUG1's (published at its barrier - the count
// of the pass that runs its frame 0; both count one a pass from there, before the pass reads the pad). The ms clock is
// the count x 1000 / 60 truncated at 24 bits - a ms dropped every third count - so a button held n frames reads a time
// that depends on where the count was: THUG1's first turning frame (the sharp turn's 600 ms ramp, braking with the
// stick) read 16 ms, ours 17, and the heading parted by 0.0001 a frame. The game clock carried on unbroken (its offset
// takes the jump: what was pressed before still reads its time), only the count's phase - and so each new press's ms -
// follows THUG1's. Session 2's epoch 2 frame 530 (round T1WALK's record). (THUG1's own clock is never moved.)
void align_clock()
{
    State& s = state();
    const uint32_t seq = load_word(other().vblanks_seq);
    if (seq + 1U != s.epoch) {
        get_log("twin: epoch %d - %s's vblank count not published for it (seq %u): the clocks stay as they are",
                s.epoch_index, s.options.original.c_str(), seq);
        return;
    }
    const uint64_t theirs =
        (static_cast<uint64_t>(load_word(other().vblanks_hi)) << 32U) | load_word(other().vblanks_lo);
    const uint64_t ours = frame_clock::vblanks_since_reset();
    const int game_time = frame_clock::game_clock_time();
    frame_clock::GameClockSnapshot clock = frame_clock::game_clock_snapshot();
    frame_clock::set_vblanks_since_reset(theirs);
    clock.last_change = frame_clock::get_time();
    clock.offset = game_time;
    frame_clock::set_game_clock_snapshot(clock);
    get_log("twin: epoch %d - the vblank count put at %s's %llu (was %llu; game clock %d ms, unbroken)",
            s.epoch_index, s.options.original.c_str(), static_cast<unsigned long long>(theirs), static_cast<unsigned long long>(ours), game_time);
}

// Port 0's poll (the last source): the pad published - a sim frame's for THUG1's same frame, every pass's as the latest.
void polled(input::PortPoll& poll)
{
    if (poll.port != 0 || !on()) {
        return;
    }
    State& s = state();
    // (the bytes as the poll leaves them: the buttons' bits inverted, clear while down)
    std::array<uint8_t, kPadBytes> pad{};
    const size_t bytes = std::min(poll.data.size(), static_cast<size_t>(0x15));
    std::memcpy(pad.data(), poll.data.data(), bytes);
    pad[sio::kControlButtonsHigh] = static_cast<uint8_t>(~pad[sio::kControlButtonsHigh]);
    pad[sio::kControlButtonsLow] = static_cast<uint8_t>(~pad[sio::kControlButtonsLow]);
    // (the frame's number moves on here, at the pad read - as THUG1's: twin_thug1.cpp; what draws before it in the pass
    // counts as the frame before, in both)
    s.frame = -1;
    // (round T1TWIN3) THUG1's own devices' pad (published each pass while its window has the focus) merged into this
    // frame's: one pad, decided here, for both games - a recording's replay is left as it is
    if (s.replay.empty() && load_word(other().input_active) != 0U) {
        std::array<uint8_t, kPadBytes> theirs{};
        uint32_t before = 0;
        uint32_t after = 0;
        do {
            before = load_word(other().input_seq);
            theirs = other().input;
            after = load_word(other().input_seq);
        } while (before != after);
        pad = merge_pads(pad, theirs);
        std::memcpy(poll.data.data(), pad.data(), bytes);
        poll.data[sio::kControlButtonsHigh] = static_cast<uint8_t>(~pad[sio::kControlButtonsHigh]);
        poll.data[sio::kControlButtonsLow] = static_cast<uint8_t>(~pad[sio::kControlButtonsLow]);
        poll.connected = true;
        ++s.merged_frames;
    }
    if (s.in_sim) {
        const uint32_t k = s.sim_frames;
        s.frame = static_cast<int>(k);
        if (k == 0) {
            align_clock();
            copy_flags();
        }
        copy_stats();
        if (!s.replay.empty()) {
            // (round TWINTH19) past the replay's last frame a neutral pad - no button, the sticks centred, as the
            // recorder writes an idle pad - never this machine's own devices: a controller in use elsewhere (sch's K
            // 11264: a stick pushed in another game while the twin ran on) would steer both games
            const auto found = s.replay.find((static_cast<uint64_t>(s.epoch_index) << 32U) | k);
            pad = found != s.replay.end() ? found->second : neutral_pad();
            std::memcpy(poll.data.data(), pad.data(), bytes);
            poll.data[sio::kControlButtonsHigh] = static_cast<uint8_t>(~pad[sio::kControlButtonsHigh]);
            poll.data[sio::kControlButtonsLow] = static_cast<uint8_t>(~pad[sio::kControlButtonsLow]);
            poll.connected = true;
        }
        std::array<float, 3> at{};
        std::array<float, 3> velocity{};
        std::array<float, 3> forward{};
        if (objects::Entity* object = objects::find_object(0)) {
            auto* skater_object = core::down_cast<objects::GameEntity>(object);
            const maths::Vec4& point = skater_object->at_point();
            const maths::Vec4& vel = skater_object->vel();
            at = {point.x, point.y, point.z};
            velocity = {vel.x, vel.y, vel.z};
            const maths::Vec4& ahead = core::at(skater_object->basis_frame().row, 2);
            forward = {ahead.x, ahead.y, ahead.z};
        }
        Pad& slot = core::at(s.shared->ring, k % kRingFrames);
        slot.data = pad;
        core::at(slot.data, kShotByte) = shot_for(k, at);
        store_word(slot.epoch, s.epoch);
        store_word(slot.frame, k);
        store_word(me().sim_frames, k + 1);
        s.sim_frames = k + 1;
        if (s.shared->rng_mode == kRngFrame) {
            seed_streams(frame_seed(s.shared->seed, s.epoch, k));
        }
        if (s.record) {
            std::string hex;
            for (size_t i = 0; i < 0x15; ++i) {
                hex += text::format("%02x", pad[i]);
            }
            fs::print_to(s.record.get(), "P %d %u %s\n", s.epoch_index, k, hex.c_str());
            if (k % 60 == 0) {
                fs::disk().stream_flush(s.record.get());
            }
        }
        if (s.trace) {
            const uint32_t wire = static_cast<uint16_t>(~(pad[2] | (pad[3] << 8U))) | ((pad[20] & 3U) << 16U);
            // (v= the velocity, units a second; the sticks' bytes 4..7 as hex - round T1TWIN2; fwd= the object's
            // forward row - round T1WALK; ms= the ms clock the button times read - round T1TURNMS)
            trace_line(stamp('F') +
                       text::format(" %.6g %.6g %.6g %04x %u %u v=%.6g,%.6g,%.6g sticks=%02x%02x%02x%02x"
                                    " fwd=%.6g,%.6g,%.6g ms=%d",
                                    static_cast<double>(at[0]), static_cast<double>(at[1]), static_cast<double>(at[2]),
                                    wire, s.draws[0], s.draws[1], static_cast<double>(velocity[0]),
                                    static_cast<double>(velocity[1]), static_cast<double>(velocity[2]), pad[4], pad[5],
                                    pad[6], pad[7], static_cast<double>(forward[0]), static_cast<double>(forward[1]),
                                    static_cast<double>(forward[2]), static_cast<int>(frame_clock::get_time())));
            s.draws = {};
            if (const std::string physics = physics_line(); !physics.empty()) {
                trace_line(stamp('K') + physics);
            }
            score_line();
            if (s.options.objects) {
                object_lines();
            }
        }
    }
    Pad& latest = s.shared->latest;
    latest.data = pad;
    store_word(latest.epoch, s.epoch);
    store_word(latest.frame, s.sim_frames);
    store_word(s.shared->latest_seq, s.shared->latest_seq + 1);
}

} // namespace

bool choose_career_skater(const std::string& career, const std::string& skater, bool source_levels, std::string* why)
{
    if (!career.empty()) {
        // (round TWIN18) `source_levels`, the twin's: with its levels in their source form
        // (ported_career::plays_source_levels): the source game's free skate plays its levels as written, so ours plays
        // the career's form of them - the career .qb and nodes, the `_career` collision and scene - not free skate's (a
        // compatibility profile's edits, THUG2's ped AI: port decision D-144). The career mode itself (its goals, intros,
        // saves) stays off.
        if (!ported_career::begin_skater_layer(checksums::hash_from_text(career.c_str()), source_levels)) {
            *why = "career " + career + "'s skater layer didn't begin";
            return false;
        }
        get_log("twin: career %s's skater layer in free skate (its skater scripts, tricks and roster; its levels in "
                "%s)",
                career.c_str(), source_levels ? "their source form" : "their free-skate form");
    }
    if (!skater.empty()) {
        const uint32_t name = checksums::hash_from_text(skater.c_str());
        const script::StructPtr record = script::make_struct();
        const script::StructPtr skaters = script::make_struct();
        const script::StructPtr given = script::make_struct();
        skaters->put_sub_struct(name, given.get());
        record->put_name_key(checksums::Name{checksums::hash_from_text("skater")}, name);
        record->put_sub_struct(checksums::hash_from_text("skaters"), skaters.get());
        career_profile::overlay_bindings(record.get());
        if (career_profile::current_skater() != name) {
            *why = "the skater " + skater + " isn't one of the roster's";
            return false;
        }
        career_profile::refresh_skater();
    }
    return true;
}

namespace {

// (round TWINTH22) -twin-career-progress: whether the original has published its career's progress (Side::progress_seq
// - at its first barrier in its level). Logged once a while it waits.
bool original_progress_ready()
{
    State& s = state();
    if (s.shared == nullptr || load_word(other().progress_seq) != 0U) {
        return true;
    }
    static uint32_t waited = 0;
    if (waited++ % 600U == 0U) {
        get_log("twin: waiting for %s's career progress (published as its level is up) before ours' level starts",
                s.options.original.c_str());
    }
    return false;
}

// The original's career progress made the active career's (ported_career::put_replay_progress - never saved).
void put_original_progress()
{
    State& s = state();
    const Side& side = other();
    const uint32_t kind = load_word(side.progress_kind);
    const auto count = std::min<size_t>(load_word(side.progress_count), kProgressSlots);
    std::vector<uint32_t> words(count);
    for (size_t i = 0; i < count; ++i) {
        core::at(words, i) = load_word(side.progress.at(i));
    }
    ported_career::ReplayProgress progress;
    if (kind == kProgressGoals) {
        progress.won = words;
        progress.goal_points = static_cast<int32_t>(load_word(reinterpret_cast<const uint32_t&>(side.goal_points)));
        progress.total_goal_points =
            static_cast<int32_t>(load_word(reinterpret_cast<const uint32_t&>(side.total_goal_points)));
    } else if (kind == kProgressWords &&
               count == kProgressGoalWords + kProgressLevelWords + (2 * kProgressGlobalWords)) {
        progress.has_words = true;
        auto at = words.begin();
        const auto take = [&at](std::vector<uint32_t>* out, size_t n) {
            out->assign(at, at + static_cast<std::ptrdiff_t>(n));
            at += static_cast<std::ptrdiff_t>(n);
        };
        take(&progress.words.goal_flags, kProgressGoalWords);
        take(&progress.words.level_flags, kProgressLevelWords);
        take(&progress.words.global_flags, kProgressGlobalWords);
        take(&progress.words.first_global_flags, kProgressGlobalWords);
    } else {
        get_log("twin: ERROR - %s's career progress isn't one ours reads (kind %u, %zu words) - the save's plays",
                s.options.original.c_str(), kind, count);
        return;
    }
    if (!ported_career::put_replay_progress(progress)) {
        get_log("twin: ERROR - %s's career progress not put (no active career)", s.options.original.c_str());
        return;
    }
    get_log("twin: %s's career progress made the career's (%s, %zu words) - not saved", s.options.original.c_str(),
            kind == kProgressGoals ? "goals won" : "career words", count);
}

// (round T1SKATER) The twin's own level start (-twin-level): once the main menu has run kMenuSettleFrames, the career's
// skater layer begun (-twin-career; the physics replayer's free skate start - devtools/physrec.cpp), its roster's skater
// chosen (-twin-skater, as a recorded skater is put: career_profile::overlay_bindings), then the level in free skate as
// -level starts it. Each step logged; a step that fails leaves the next undone (the menu stays).
void menu_tick(modules::FrontEnd* front_end)
{
    State& s = state();
    if (!on() || s.level_started || s.options.level.empty()) {
        return;
    }
    const bool menu = render::current_level() == 0 && !(front_end != nullptr && front_end->is_paused()) &&
                      script::resolve_symbol(checksums::hash_from_text("main_menu_skate_now")) != nullptr;
    s.menu_frames = menu ? s.menu_frames + 1 : 0;
    if (s.menu_frames < kMenuSettleFrames) {
        return;
    }
    s.level_started = true;
    const Options& o = s.options;
    std::string why;
    if (!o.career_mode.empty() && !o.career.empty()) {
        // (round TWINTH21) the career's own mode: begun, its roster's skater chosen, then the level in that mode
        std::string load = o.level;
        if (load.rfind("load_", 0) != 0 && load.rfind("Load_", 0) != 0) {
            load = "Load_" + load;
        }
        if (o.career_progress && !original_progress_ready()) {
            s.level_started = false; // (asked again next frame)
            return;
        }
        physrec::begin_career(checksums::hash_from_text(o.career.c_str()));
        if (!choose_career_skater("", o.skater, false, &why)) {
            get_log("twin: ERROR - %s - the level isn't started", why.c_str());
            return;
        }
        if (o.career_progress) {
            put_original_progress();
        }
        physrec::start_career_level(checksums::hash_from_text(o.career_mode.c_str()), load);
        get_log("twin: career %s in its own mode %s, the skater %s, level %s (%s's side in its career mode)",
                o.career.c_str(), o.career_mode.c_str(), o.skater.c_str(), load.c_str(), o.original.c_str());
        return;
    }
    if (!choose_career_skater(o.career, o.skater, true, &why)) {
        get_log("twin: ERROR - %s - the level isn't started", why.c_str());
        return;
    }
    if (!o.skater.empty()) {
        get_log("twin: the skater %s chosen (%s's side chooses the same)", o.skater.c_str(), o.original.c_str());
    }
    if (!frontend::begin_level::read_in(o.level.c_str(), &why)) {
        get_log("twin: ERROR - the level %s didn't start (%s)", o.level.c_str(), why.c_str());
    }
}

class TwinExtension final : public ext::Extension {
public:
    void menu_frame(modules::FrontEnd* front_end, bool /*game_owned*/) override { menu_tick(front_end); }
    bool loop_pace(ext::LoopPace* pace_out) override { return pace(pace_out); }
    void held_frame() override
    {
        if (on()) {
            beat();
        }
    }
    bool draws_unfocused() override { return on(); }
    void game_quitting() override
    {
        if (on()) {
            shut_down();
        }
    }
};

class TwinSource final : public input::Source {
public:
    void poll_port(input::PortPoll& poll) override { polled(poll); }
};

} // namespace

ext::Extension& extension()
{
    static TwinExtension twin;
    return twin;
}

input::Source& input_source()
{
    static TwinSource source;
    return source;
}

} // namespace devtools::twin
