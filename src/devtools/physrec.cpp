// NOT ORIGINAL - devtools/physrec.h: the physics validation's replayer.

#include "devtools/physrec.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/down_cast.h"
#include "base/maths/mat4.h"
#include "base/maths/random.h"
#include "base/maths/vec4.h"
#include "base/maths/x87.h"
#include "devtools/automation.h"
#include "engine/ext/extension.h"
#include "engine/file/disk_files.h"
#include "engine/gfx/screen.h"
#include "engine/objects/anim_blender.h"
#include "engine/objects/entity.h"
#include "engine/objects/rail_manager.h"
#include "engine/pad_input/device.h"
#include "engine/pad_input/input_source.h"
#include "engine/script/context.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/script/qb.h"
#include "engine/script/script_cfuncs.h"
#include "engine/script/token_reader.h"
#include "engine/sys/stopwatch.h"
#include "game/front_end/front_end.h"
#include "game/front_end/start_level.h"
#include "game/rider/balance_trick.h"
#include "game/rider/career_physics.h"
#include "game/rider/core_physics.h"
#include "game/rider/physics_observer.h"
#include "game/rider/rider.h"
#include "game/rider/skater_camera_component.h"
#include "game/rider/rider_stat_overrides.h"
#include "game/rider/skater_state.h"
#include "game/skate/career_profile.h"
#include "game/skate/point_tally.h"
#include "game/skate/ported_career.h"
#include "game/skate/skate_module.h"
#include "platform/process_flags.h"
#include "platform/run_log.h"
#include "platform/utf8_text.h"

namespace devtools::physrec {

namespace {

constexpr uint32_t kSkater = 0x5B8AB877;  // Skater (the local skater's alias)
constexpr int kRailState = 4;                     // the physics state on a rail
constexpr int kGroundState = 0;
constexpr int kAirState = 1;
constexpr uint32_t kKickSpeedStanding = 0x4610C2E3; // Skater_Max_Standing_Kick_Speed_Stat
constexpr uint32_t kAnimBlender = 0x7149B753;       // animblender (a component)
constexpr uint32_t kSkaterCameraModule = 0x5E43A604; // SkaterCamera (the camera object's component)
constexpr int kMenuSettleFrames = 60;     // the main menu runs this long before the career starts
constexpr int kLevelSettleFrames = 120;   // skater updates in the level before the run starts
constexpr float kPlacedDistance = 300.0F; // (x + y + z) a move in one update this long: the skater put somewhere
constexpr int kStatCount = 16;            // (stat.0 ... as many as the recording has)
constexpr std::size_t kValueSize = 260;
constexpr double kFramesPerSecond = 60.0;
constexpr int kWireBits = 16;
constexpr int kNoPressure = -1;
// PS2 wire order (the recording's in.buttons: 0 select, 1 L3, 2 R3, 3 start, 4 up, 5 right, 6 down, 7 left, 8 L2, 9 R2,
// 10 L1, 11 R1, 12 triangle, 13 circle, 14 cross, 15 square) -> the control data's pressure byte.
constexpr std::array<int, kWireBits> kPressureOf = {kNoPressure,
                                                    kNoPressure,
                                                    kNoPressure,
                                                    kNoPressure,
                                                    sio::kPressureUp,
                                                    sio::kPressureRight,
                                                    sio::kPressureDown,
                                                    sio::kPressureLeft,
                                                    sio::kPressureL2,
                                                    sio::kPressureR2,
                                                    sio::kPressureL1,
                                                    sio::kPressureR1,
                                                    sio::kPressureTriangle,
                                                    sio::kPressureCircle,
                                                    sio::kPressureCross,
                                                    sio::kPressureSquare};
constexpr int kByteBits = 8;
constexpr uint32_t kByteMask = 0xFFU;

enum class Phase { kOff, kWaitMenu, kWaitLevel, kSettle, kPlaying, kDone };
enum class DtMode { kOriginal, kFixed };

struct Recording {
    std::string game;
    std::string level;
    std::string game_type; // the recorder's game type when the run began (freeskate, career...; "" before it said)
    // (round PHYS10) where the recorder noted rng.*: "core_physics" - at the start of the skater's core physics update
    // (THUG2's runs since then); "" - at the start of the skater's whole update (THPS3 / THPS4), or for older THUG2 runs at
    // the adjust-physics update's start, after the frame's balance shake (their draws one behind: re-record them)
    std::string rng_at;
    int settle_frames = -1; // the recorder's: skater updates in the level before frame 0 (-1: not said - a hotkey run)
    // (round PHYS8) the header's "skater": the recorded game's skater - its profile's name (0: not said - a run from
    // before the recorder wrote it) and its trick set, key combo -> trick, in the order the game's structure held them
    uint32_t skater = 0;
    std::vector<std::pair<uint32_t, uint32_t>> trick_set;
    // (round PHYS20) the header's "career": the recorded career's goal progress as the run began (absent: not said - the
    // career's save plays it)
    bool has_career = false;
    ported_career::ReplayProgress career;
    std::vector<std::string> columns;
    std::map<std::string, int> column;
    std::vector<std::vector<std::string>> rows;

    [[nodiscard]] double value(size_t row, const char* name) const
    {
        const auto found = column.find(name);
        if (found == column.end() || row >= rows.size()) {
            return NAN;
        }
        const std::vector<std::string>& cells = core::at(rows, row);
        if (static_cast<size_t>(found->second) >= cells.size()) {
            return NAN;
        }
        const std::string& cell = core::at(cells, static_cast<size_t>(found->second));
        if (cell.empty()) {
            return NAN;
        }
        return std::strtod(cell.c_str(), nullptr);
    }
    [[nodiscard]] bool has(const char* name) const { return column.contains(name); }
};

struct State {
    Phase phase = Phase::kOff;
    bool free_skate = true; // the run played in free skate with the career's skater (else in the career itself)
    // (round PHYS9) a run of THUG2's reference build: played in THUG2's own free skate - no career, the skater the game
    // has (its stats put as recorded) - and the game thread's x87 precision as physrec_x87 says (on: 24 bits, off: the
    // decompiled code's 53; empty: the game's own rule)
    bool thug2 = false;
    std::string x87;
    DtMode dt = DtMode::kOriginal;
    double segment_seconds = 0.0;
    bool quit_at_end = false;
    bool quit_sent = false;
    std::string file;
    std::string out_file;
    Recording run;
    int menu_frames = 0;
    int settle = 0;
    int settle_frames = kLevelSettleFrames; // skater updates in the level before frame 0
    bool auto_kick = true;                  // the replay's auto kick (physrec_autokick)
    bool settle_auto_kick = true;           // (round PHYS28) the auto kick through the settle (physrec_settle_autokick)
    uint64_t random_put_at = ~0ULL;         // (round PHYS10) the vblank the random streams were last put at
    uint64_t row_written_at = ~0ULL;        // (round PHYS10) the vblank the skater's frame last ended at
    bool player_auto_kick = false;          // the player's, put back at the end
    maths::Vec4 last{};                     // (the skater's position at its last update, while waiting for the level)
    bool have_last = false;
    size_t next = 0; // the recorded frame the next skater update plays
    int stats = 0;   // how many stat.n the recording has
    std::string out; // ours, written when the run ends
    bool writing = false;
    // (round PHYS19) physrec_draws: every draw from the random streams while the run plays - `<run>.draws.txt`
    bool draws = false;
    std::string draws_out;
};

State& state()
{
    static State run;
    return run;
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

bool switch_on(const char* command_line_option, const char* ini_key)
{
    const std::string& line = sys::startup_command_line();
    const std::string form = std::string("-") + command_line_option;
    for (size_t at = line.find(form); at != std::string::npos; at = line.find(form, at + 1)) {
        const size_t end = at + form.size();
        if ((at == 0 || core::at(line, at - 1) == ' ' || core::at(line, at - 1) == '-') &&
            (end == line.size() || core::at(line, end) == ' ' || core::at(line, end) == '"')) {
            return true;
        }
    }
    return from_ini(ini_key) == "1";
}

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

// A JSON header's "<key>":"<text>" (the recorder writes no escapes in these).
std::string header_text(const std::string& header, const char* key)
{
    const std::string form = std::string("\"") + key + "\":\"";
    const size_t at = header.find(form);
    if (at == std::string::npos) {
        return {};
    }
    const size_t start = at + form.size();
    const size_t end = header.find('"', start);
    return header.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

// (round PHYS8) The header's "skater":{"name":"0x..","goofy":n,"trick_mapping":{"0x<key>":"0x<trick>",...}} (the
// recorder's skater_json): the name and the trick set.
void read_skater(const std::string& header, Recording* run)
{
    const size_t at = header.find("\"skater\":{");
    if (at == std::string::npos) {
        return;
    }
    run->skater = static_cast<uint32_t>(std::strtoul(header_text(header.substr(at), "name").c_str(), nullptr, 16));
    const size_t mapping = header.find("\"trick_mapping\":{", at);
    if (mapping == std::string::npos) {
        return;
    }
    const size_t end = header.find('}', mapping);
    for (size_t pos = header.find('"', mapping + std::strlen("\"trick_mapping\":{")); pos != std::string::npos && pos < end;) {
        char* next = nullptr;
        const auto key = static_cast<uint32_t>(std::strtoul(header.c_str() + pos + 1, &next, 16));
        const size_t value_at = header.find('"', header.find(':', pos));
        if (value_at == std::string::npos || value_at > end) {
            break;
        }
        const auto trick = static_cast<uint32_t>(std::strtoul(header.c_str() + value_at + 1, nullptr, 16));
        run->trick_set.emplace_back(key, trick);
        pos = header.find('"', header.find('"', value_at + 1) + 1);
    }
}

// A JSON header's "<key>":<integer> (0 if absent).
int header_int(const std::string& header, const char* key)
{
    const std::string form = std::string("\"") + key + "\":";
    const size_t at = header.find(form);
    return at == std::string::npos ? 0 : static_cast<int>(std::strtol(header.c_str() + at + form.size(), nullptr, 10));
}

// (round PHYS21) A word list of the header's career, "<key>":[n,...] (none: empty).
std::vector<uint32_t> career_words(const std::string& career, const char* key)
{
    std::vector<uint32_t> out;
    const std::string form = std::string("\"") + key + "\":[";
    const size_t at = career.find(form);
    if (at == std::string::npos) {
        return out;
    }
    const size_t end = career.find(']', at);
    for (size_t pos = at + form.size(); pos < end;) {
        char* stop = nullptr;
        out.push_back(static_cast<uint32_t>(std::strtoul(career.c_str() + pos, &stop, 10)));
        pos = static_cast<size_t>(stop - career.c_str());
        if (pos < end && career[pos] == ',') {
            ++pos;
        } else {
            break;
        }
    }
    return out;
}

// (round PHYS20) The header's "career":{"goal_points":n,"total_goal_points":n,"won":["0x..",...],"not_won":[...]} (the
// recorder's career_json): the goals won and the points. (round PHYS21) THPS3's: {"goal_flags":[..],"level_flags":[..],
// "global_flags":[..],"first_global_flags":[..]} - its current skater's Career words (ported_career maps them).
void read_career(const std::string& header, Recording* run)
{
    const size_t at = header.find("\"career\":{");
    if (at == std::string::npos) {
        return;
    }
    const size_t end = header.find('}', at);
    const std::string career = header.substr(at, end == std::string::npos ? std::string::npos : end - at);
    run->has_career = true;
    if (career.find("\"goal_flags\":[") != std::string::npos) {
        run->career.has_words = true;
        run->career.words.goal_flags = career_words(career, "goal_flags");
        run->career.words.level_flags = career_words(career, "level_flags");
        run->career.words.global_flags = career_words(career, "global_flags");
        run->career.words.first_global_flags = career_words(career, "first_global_flags");
        return;
    }
    run->career.goal_points = header_int(career, "goal_points");
    run->career.total_goal_points = header_int(career, "total_goal_points");
    const size_t won = career.find("\"won\":[");
    const size_t won_end = won == std::string::npos ? won : career.find(']', won);
    for (size_t pos = won == std::string::npos ? won : career.find('"', won + std::strlen("\"won\":["));
         pos != std::string::npos && pos < won_end; pos = career.find('"', career.find('"', pos + 1) + 1)) {
        run->career.won.push_back(static_cast<uint32_t>(std::strtoul(career.c_str() + pos + 1, nullptr, 16)));
    }
}

bool load(const std::string& file, Recording* run, std::string* why)
{
    std::string text;
    if (!fs::read_text(file, &text)) {
        *why = "can't be read";
        return false;
    }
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
    if (lines.size() < 3 || core::at(lines, 0).rfind("physrec 1", 0) != 0) {
        *why = "isn't a physrec 1 file";
        return false;
    }
    run->game = header_text(core::at(lines, 1), "game");
    run->level = header_text(core::at(lines, 1), "level");
    run->game_type = header_text(core::at(lines, 1), "game_type");
    run->rng_at = header_text(core::at(lines, 1), "rng_at");
    if (run->rng_at.empty() && run->game != "THUG2") {
        // (round PHYS18) THPS3 / THPS4: the recorder notes the streams at the start of the skater's whole update
        // (0x004A8620 / 0x004C8ED0), before its trick checks, its script and its physics draw - ours' counterpart is
        // the start of the Trick component's update (skater_update_begins; the career's script runs there, after the
        // tricks: career_physics.h kScriptAfterTricks). Put at the end of the row before instead, they reached the
        // skater after every object updated between - the draws of THUG2's ped AI (driving the port's people) shifted
        // the skater's balance draws.
        run->rng_at = "skater_update";
    }
    read_skater(core::at(lines, 1), run);
    read_career(core::at(lines, 1), run);
    if (const size_t at = core::at(lines, 1).find("\"settle_frames\":"); at != std::string::npos) {
        run->settle_frames = std::atoi(core::at(lines, 1).c_str() + at + std::strlen("\"settle_frames\":"));
    }
    run->columns = split_tabs(core::at(lines, 2));
    for (size_t i = 0; i < run->columns.size(); ++i) {
        run->column[core::at(run->columns, i)] = static_cast<int>(i);
    }
    for (size_t i = 3; i < lines.size(); ++i) {
        const std::string& line = core::at(lines, i);
        if (!line.empty() && line.front() != '#') {
            run->rows.push_back(split_tabs(line));
        }
    }
    if (run->rows.empty() || !run->has("pos.x") || !run->has("in.buttons")) {
        *why = "has no frames (or no pos / in.buttons columns)";
        return false;
    }
    return true;
}

// The career that plays the recorded game, and its game mode (the overlay's ported_careers: THPS3's is portedclassic,
// THPS4's portedcareer).
struct Career {
    const char* id;
    const char* mode;
};
bool career_of(const std::string& game, Career* out)
{
    if (game == "THPS3") {
        *out = {.id = "THPS3", .mode = "portedclassic"};
        return true;
    }
    if (game == "THPS4") {
        *out = {.id = "THPS4", .mode = "portedcareer"};
        return true;
    }
    return false;
}

uint32_t name_hash(const char* name) { return checksums::hash_from_text(name); }

bool is_script(uint32_t name)
{
    const script::SymbolTableEntry* symbol = script::resolve_symbol(name);
    return (symbol != nullptr) && symbol->type() == script::QbValueKind::kScriptBody;
}

// (round PHYS8) The recorded skater made the career's chosen one, with the recorded trick set (a key combo the skater's
// key map has goes into it, any other is a special slot, in the recorded order): the run skates the skater it was
// recorded with, whatever the career's save chose (career_profile::overlay_bindings, then the skater built from that
// profile). A run without the header's skater keeps the save's - logged. False (no replay) when the recorded skater
// isn't one of the career's.
bool put_recorded_skater()
{
    const Recording& rec = state().run;
    if (rec.skater == 0U) {
        get_log("physrec: the run doesn't say its skater (recorded before the recorder wrote it) - the career's saved "
                "skater %s plays it", script::find_checksum_name_or_unknown(career_profile::current_skater()));
        return true;
    }
    const script::StructPtr record = script::make_struct();
    const script::StructPtr given = script::make_struct();
    const script::StructPtr mapping = script::make_struct();
    std::vector<std::pair<uint32_t, uint32_t>> slots;
    script::Struct* held = career_profile::skater_trick_mapping(rec.skater);
    for (const auto& [key, trick] : rec.trick_set) {
        uint32_t existing = 0;
        if (held != nullptr && held->read_hash_value(key, &existing, 0)) {
            mapping->put_name_key(checksums::Name{key}, trick);
        } else {
            slots.emplace_back(key, trick);
        }
    }
    given->put_sub_struct(name_hash("trick_mapping"), mapping.get());
    if (!slots.empty()) {
        const script::ArrayPtr specials = script::make_array();
        specials->configure_size_kind(static_cast<uint32_t>(slots.size()), script::QbValueKind::kStruct);
        for (size_t i = 0; i < slots.size(); ++i) {
            gsl::owner<script::Struct*> slot = script::new_struct();
            slot->put_name_key(checksums::Name{name_hash("trickslot")}, core::at(slots, i).first);
            slot->put_name_key(checksums::Name{name_hash("trickname")}, core::at(slots, i).second);
            specials->set_struct(static_cast<uint32_t>(i), slot);
        }
        given->append_array_value(name_hash("specials"), specials.get());
    }
    const script::StructPtr skaters = script::make_struct();
    skaters->put_sub_struct(rec.skater, given.get());
    record->put_name_key(checksums::Name{name_hash("skater")}, rec.skater);
    record->put_sub_struct(name_hash("skaters"), skaters.get());
    const int bound = career_profile::overlay_bindings(record.get());
    if (bound == 0 || career_profile::current_skater() != rec.skater) {
        get_log("physrec: the recorded skater %s isn't one of the career's - no replay",
                script::find_checksum_name_or_unknown(rec.skater));
        state().phase = Phase::kDone;
        return false;
    }
    career_profile::refresh_skater();
    get_log("physrec: the recorded skater %s plays it (%zu key combos, %zu special slots from the recording)",
            script::find_checksum_name_or_unknown(rec.skater), rec.trick_set.size() - slots.size(), slots.size());
    return true;
}

void start_career()
{
    State& run = state();
    Career career{};
    career_of(run.run.game, &career);
    std::string level = run.run.level;
    if (level.rfind("load_", 0) == 0 || level.rfind("Load_", 0) == 0) {
        level = level.substr(frontend::begin_level::kLoadPrefixLength);
    }
    const std::string load = "Load_" + level;
    if (run.thug2) {
        // (round PHYS9) THUG2's own: the level as -level starts it, free skate, THUG2's skater physics
        get_log("physrec: THUG2's free skate in %s - the level as -level starts it", load.c_str());
        if (modules::Skate* skate = modules::Skate::sole()) {
            run.player_auto_kick = core::at(skate->participants(), 0).auto_kick_ != 0;
            skate->set_auto_eject(0, run.auto_kick);
        }
        std::string why;
        if (!frontend::begin_level::read_in(load.c_str(), &why)) {
            get_log("physrec: the level didn't start (%s) - no replay", why.c_str());
            run.phase = Phase::kDone;
        }
        return;
    }
    if (modules::Skate* skate = modules::Skate::sole()) {
        run.player_auto_kick = core::at(skate->participants(), 0).auto_kick_ != 0;
        skate->set_auto_eject(0, run.settle_auto_kick);
    }
    if (run.free_skate) {
        // (round PHYS6) a free skate run - the recorder's level= start, a hotkey run in free skate - plays in free skate
        // with the career's skater (its physics, stats, moves), as the original's free skate had its game's skater: no
        // career mode, so no first-visit intro or goal holds the skater (ported_career::begin_skater_layer)
        get_log("physrec: %s's skater (career %s) in free skate, %s - begin_skater_layer, then the level as -level starts it",
                run.run.game.c_str(), career.id, load.c_str());
        std::string why;
        if (!ported_career::begin_skater_layer(name_hash(career.id)) || !put_recorded_skater() ||
            !frontend::begin_level::read_in(load.c_str(), &why)) {
            get_log("physrec: the free skate start failed (%s) - no replay", why.c_str());
            run.phase = Phase::kDone;
        }
        return;
    }
    get_log("physrec: %s's career %s (%s) in %s - PortedCareer_Begin, change_gamemode_portedcareer, "
            "level_select_change_level",
            run.run.game.c_str(), career.id, career.mode, load.c_str());
    begin_career(name_hash(career.id));
    put_recorded_skater();
    // (round PHYS20) the career's goal progress the recording's - what decides whether a goal starts (THPS4's
    // goal_got_trigger gives no goal already won; College's intro ped runs at no goal points) -, never saved
    if (run.run.has_career) {
        ported_career::put_replay_progress(run.run.career);
    } else {
        get_log("physrec: the run doesn't say its career's progress (recorded before the recorder wrote it) - the career's "
                "save plays it");
    }
    start_career_level(name_hash(career.mode), load);
}

// --- the skater ---

objects::Rider* local_rider() { return core::down_cast<objects::Rider>(objects::find_object(kSkater)); }

// The recorded frame's state put on the skater: position (and the last frame's, the same), velocity, the matrix's
// right / up / at rows.
// (round PHYS6) The recorded physics state too, where ours is in another: into the air or onto the ground
// (set_physics_state, as the state steps change it), or onto the rail under the skater - the frame's move taken as the
// last (old position = position - velocity x frame) and a grind looked for along it as in the air (try_grind; the
// recorded pad holds the grind button on a rail), which starts it as landing on the rail does (its balance from the
// start: the original's balance time and lean are not recorded). What a state holds beyond that - the push's timing,
// a manual's balance, a lip trick - is the skater's own from there.
void put_physics_state(skater::SkaterPhysicsModule* skater, size_t row)
{
    const Recording& rec = state().run;
    const double recorded = rec.value(row, "state");
    if (std::isnan(recorded)) {
        return;
    }
    const auto want = static_cast<int>(recorded);
    const int ours = skater->state()->cur_phase();
    if (want == ours) {
        return;
    }
    objects::GameEntity* entity = skater->entity();
    if (want == kRailState) {
        const double dt = rec.value(row, "dt");
        const auto frame = static_cast<float>(std::isnan(dt) || dt <= 0.0 ? 1.0 / kFramesPerSecond : dt);
        const maths::Vec4& v = entity->vel();
        entity->old_pos() = maths::Vec4{entity->at_point().x - (v.x * frame), entity->at_point().y - (v.y * frame),
                                        entity->at_point().z - (v.z * frame), 1.0F};
        skater->set_physics_state(kAirState);
        skater->try_grind(true);
        entity->old_pos() = entity->at_point();
        get_log("physrec: frame %zu on a rail in the original - ours %s", row,
                skater->state()->cur_phase() == kRailState ? "put on the rail under it" : "found no rail (left in the air)");
        return;
    }
    if (want == kAirState || want == kGroundState) {
        skater->set_physics_state(want);
        get_log("physrec: frame %zu in state %d in the original - ours from %d", row, want, ours);
    }
}

void put_state(skater::SkaterPhysicsModule* skater, size_t row)
{
    const Recording& rec = state().run;
    objects::GameEntity* entity = skater->entity();
    const auto at = [&](const char* name) { return static_cast<float>(rec.value(row, name)); };
    entity->at_point() = maths::Vec4{at("pos.x"), at("pos.y"), at("pos.z"), 1.0F};
    entity->old_pos() = entity->at_point();
    entity->vel() = maths::Vec4{at("vel.x"), at("vel.y"), at("vel.z"), 0.0F};
    if (rec.has("mat.0.0")) {
        std::array<char, 16> name = {};
        for (int r = 0; r < 3; ++r) {
            maths::Vec4& out = core::at(entity->basis_frame().row, static_cast<size_t>(r));
            std::array<float, 3> v = {};
            for (int c = 0; c < 3; ++c) {
                std::snprintf(name.data(), name.size(), "mat.%d.%d", r, c);
                core::at(v, static_cast<size_t>(c)) = at(name.data());
            }
            out = maths::Vec4{v[0], v[1], v[2], 0.0F};
        }
    }
    // (the originals kick on their own: THPS3 always, THPS4 with its Autokick option - on in the recordings, a kick every
    // 6 frames below the kick speed)
    skater->set_auto_kick(state().auto_kick ? 1U : 0U);
    // (the recorded skater's stance: which way round riding is switch - 0x0049F530 / 0x004BC790 scale by the switch
    // stat when flipped == goofy)
    const double goofy = rec.value(row, "goofy");
    if (!std::isnan(goofy)) {
        core::down_cast<objects::Rider>(entity)->traits().set_goofy(goofy != 0.0);
    }
    const double flipped = rec.value(row, "flipped");
    if (!std::isnan(flipped)) {
        skater->state()->set_flag(objects::PoseFlag::kFlipped, flipped != 0.0 ? 1U : 0U);
    }
    put_physics_state(skater, row);
}

std::string state_text(skater::SkaterPhysicsModule* skater)
{
    objects::GameEntity* entity = skater->entity();
    const auto vec = [](const maths::Vec4& v) {
        std::array<char, 96> text = {};
        std::snprintf(text.data(), text.size(), "(%.4f, %.4f, %.4f)", static_cast<double>(v.x),
                      static_cast<double>(v.y), static_cast<double>(v.z));
        return std::string(text.data());
    };
    const maths::Mat4& m = entity->basis_frame();
    return "pos " + vec(entity->at_point()) + " vel " + vec(entity->vel()) + " right " + vec(core::at(m.row, 0)) +
           " up " + vec(core::at(m.row, 1)) + " at " + vec(core::at(m.row, 2)) + " flipped " +
           std::to_string(skater->state()->is_on(objects::PoseFlag::kFlipped)) + " state " +
           std::to_string(skater->state()->cur_phase());
}

// The random streams as the original's skater update found them at that row (the recorder's rng.0-5: stream 1's add,
// mul, value, then stream 2's), put before ours - its balance's shake draws from stream 1. Put at the end of the row
// before's physics: whatever ours draws between then and the next row's balance tick shifts the draws.
void put_random(size_t row)
{
    const Recording& r = state().run;
    if (!r.has("rng.0") || row >= r.rows.size()) {
        return;
    }
    maths::RandomStreams streams{};
    for (size_t i = 0; i < streams.size(); ++i) {
        const std::string name = "rng." + std::to_string(i);
        core::at(streams, i) = static_cast<uint32_t>(r.value(row, name.c_str()));
    }
    maths::set_random_streams(streams);
}

void put_stats()
{
    State& run = state();
    objects::Rider* rider = local_rider();
    if (rider == nullptr) {
        return;
    }
    std::array<char, 16> name = {};
    for (int i = 0; i < run.stats; ++i) {
        std::snprintf(name.data(), name.size(), "stat.%d", i);
        const auto value = static_cast<float>(run.run.value(0, name.data()));
        if (run.thug2 && value < 0.0F) {
            continue; // (THUG2's recorder writes the profile's stat: -1, none - the default stats then, as ours)
        }
        rider->set_stat_override(i, value);
    }
}

void set_frame_length(size_t row)
{
    State& run = state();
    if (run.dt != DtMode::kOriginal) {
        frame_clock::set_slomo(1.0F);
        return;
    }
    const double dt = run.run.value(row, "dt");
    if (std::isnan(dt) || dt <= 0.0) {
        frame_clock::set_slomo(1.0F);
        return;
    }
    // (get_slomo_frame_seconds: slow motion times a 1/60 s frame as a float)
    frame_clock::set_slomo(static_cast<float>(dt / static_cast<double>(1.0F / static_cast<float>(kFramesPerSecond))));
}

void write_row(skater::SkaterPhysicsModule* skater, size_t frame)
{
    State& run = state();
    objects::GameEntity* entity = skater->entity();
    const objects::RiderPoseState* pose = skater->state();
    std::string row = std::to_string(frame);
    std::array<char, 64> text = {};
    const auto add = [&](double value) {
        std::snprintf(text.data(), text.size(), "\t%.9g", value);
        row += text.data();
    };
    add(static_cast<double>(frame) / kFramesPerSecond);
    for (const char* name : {"in.buttons", "in.lx", "in.ly", "in.rx", "in.ry"}) {
        add(run.run.value(frame, name));
    }
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            add(static_cast<double>(core::at(entity->basis_frame().row, static_cast<size_t>(r)).data()[c]));
        }
    }
    const maths::Vec4& pos = entity->at_point();
    const maths::Vec4& vel = entity->vel();
    for (const float v : {pos.x, pos.y, pos.z, vel.x, vel.y, vel.z}) {
        add(static_cast<double>(v));
    }
    add(static_cast<double>(pose->cur_phase()));
    add(static_cast<double>(static_cast<float>(frame_clock::get_slomo_frame_seconds())));
    add(static_cast<double>(pose->is_on(objects::PoseFlag::kFlipped)));
    objects::Rider* rider = local_rider();
    add(rider != nullptr && rider->traits().goofy() ? 1.0 : 0.0);
    for (int i = 0; i < run.stats; ++i) {
        // (the base, as the originals' fields hold it - the special's bonus is added where a stat is read)
        add(rider != nullptr ? static_cast<double>(rider->base_stat(i)) : NAN);
    }
    // (round PHYS18) the special on - the originals' `special` (it adds its bonus to every stat read)
    {
        const modules::PointTally* tally = rider != nullptr ? rider->get_points_total() : nullptr;
        add(tally != nullptr ? (tally->special_active() ? 1.0 : 0.0) : NAN);
    }
    // ours.* - our skater's own values the originals have no column for (what decides a push), for reading a difference
    add(static_cast<double>(skater->auto_kick()));
    add(static_cast<double>(skater->no_kick()));
    add(skater->can_push_off() ? 1.0 : 0.0);
    add(rider != nullptr ? rider->get_scaled_physics(kKickSpeedStanding) : NAN);
    // (the balance kind: a checksum, written whole)
    std::snprintf(text.data(), text.size(), "\t%u", skater->balance() != nullptr ? skater->balance()->trick() : 0U);
    row += text.data();
    // the rail node ground on and the next (their points; empty off a rail)
    const objects::GrindPoint* rail = skater->rail_node();
    const objects::GrindPoint* rail_next = rail != nullptr ? rail->succ() : nullptr;
    for (const objects::GrindPoint* node : std::array<const objects::GrindPoint*, 2>{rail, rail_next}) {
        for (int i = 0; i < 3; ++i) {
            add(node != nullptr && pose->cur_phase() == kRailState ? static_cast<double>(node->at_point().data()[i]) : NAN);
        }
    }
    // (round PHYS6) on vert ground, in vert air - THPS3's +0x8340 / +0x8320 (t3.flags bits 7 / 5)
    add(pose->is_on(objects::PoseFlag::kOnVert) ? 1.0 : 0.0);
    add(pose->is_on(objects::PoseFlag::kVertAir) ? 1.0 : 0.0);
    // (round PHYS11) the skater's camera object (skatercam0 / 1), as the recorder's cam_* (its update comes after the
    // skater's: as the last frame left it)
    objects::Entity* camera = rider != nullptr ? rider->get_skater_camera() : nullptr;
    const objects::GameEntity* camera_object =
        camera != nullptr ? core::down_cast<objects::GameEntity>(camera) : nullptr;
    for (int i = 0; i < 3; ++i) {
        add(camera_object != nullptr ? static_cast<double>(camera_object->at_point().data()[i]) : NAN);
    }
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            add(camera_object != nullptr
                    ? static_cast<double>(core::at(camera_object->basis_frame().row, static_cast<size_t>(r)).data()[c])
                    : NAN);
        }
    }
    // (round PHYS12) the playing animation's time and end (the first channel's - what WaitAnim / WaitAnimFinished wait
    // on - as the row is taken, before this frame's animation update), and the skater's script: what it waits on (its
    // BlockReason) and its script's name
    auto* blender = core::down_cast<objects::AnimBlenderComponent>(entity->fetch_module(kAnimBlender));
    gfx::BlendChannel* channel = blender != nullptr ? blender->first_channel() : nullptr;
    float anim_start = NAN;
    float anim_time = NAN;
    float anim_end = NAN;
    if (channel != nullptr) {
        objects::get_channel_times(channel, &anim_start, &anim_time, &anim_end);
    }
    add(static_cast<double>(anim_time));
    add(static_cast<double>(anim_end));
    const script::Script* own = entity->own_script();
    add(own != nullptr ? static_cast<double>(static_cast<int>(own->suspend_reason())) : NAN);
    std::snprintf(text.data(), text.size(), "\t%u", own != nullptr ? own->script_title() : 0U);
    row += text.data();
    // (round PHYS25) the rolling friction the ground step's wheel drag uses (SetRollingFriction's; THPS4's skater
    // +0x37B4)
    add(static_cast<double>(skater->rolling_friction()));
    run.out += row + '\n';
}

// (round PHYS19) physrec_draws' line for one draw: the recorded frame being played, the stream (0 the first, 1 the
// second), the limit and the result, the running script (its current level's name) and its object, and the code's
// return addresses (module offsets - tools/symbolize.ts names them).
void note_draw(int stream, int limit, int result)
{
    State& run = state();
    if (run.phase != Phase::kPlaying) {
        return;
    }
    const script::Script* script = script::get_running_script();
    const objects::Entity* object = script != nullptr ? script->entity().get_pull() : nullptr;
    std::array<char, kValueSize> line = {};
    std::snprintf(line.data(), line.size(), "%zu rnd%d %d -> %d %08x@%08x at", run.next, stream, limit, result,
                  script != nullptr ? script->script_title() : 0U, object != nullptr ? object->ident() : 0U);
    run.draws_out += line.data();
    constexpr ULONG kSkipped = 2; // (this and the generator)
    constexpr ULONG kCallers = 6;
    std::array<void*, kCallers> frames{};
    const USHORT count = RtlCaptureStackBackTrace(kSkipped, kCallers, frames.data(), nullptr);
    const auto base = std::bit_cast<uintptr_t>(GetModuleHandleW(nullptr));
    for (USHORT i = 0; i < count; ++i) {
        std::snprintf(line.data(), line.size(), " %llx",
                      static_cast<unsigned long long>(std::bit_cast<uintptr_t>(core::at(frames, i)) - base));
        run.draws_out += line.data();
    }
    run.draws_out += '\n';
}

bool open_output()
{
    State& run = state();
    std::string base = run.file;
    const size_t dot = base.rfind(".physrec");
    if (dot != std::string::npos) {
        base.resize(dot);
    }
    run.out_file = base + (run.dt == DtMode::kOriginal ? ".ours-original.physrec" : ".ours-fixed.physrec");
    run.out.clear();
    run.writing = true;
    // (round PHYS13: game_type - the mode ours ran the run in, free skate or the career, which compare.ts checks against the
    // recording's: a level's scripts differ between the two)
    std::array<char, kValueSize * 2> header = {};
    std::snprintf(header.data(), header.size(),
                  "physrec 1\n{\"format\":\"physrec\",\"version\":1,\"game\":\"THUG2\",\"replay_of\":\"%s\","
                  "\"level\":\"%s\",\"dt\":\"%s\",\"segment\":%g,\"game_type\":\"%s\"}\n",
                  run.run.game.c_str(), run.run.level.c_str(), run.dt == DtMode::kOriginal ? "original" : "fixed",
                  run.segment_seconds, run.free_skate ? "freeskate" : "career");
    run.out += header.data();
    std::string columns = "frame\ttime\tin.buttons\tin.lx\tin.ly\tin.rx\tin.ry";
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            columns += "\tmat." + std::to_string(r) + "." + std::to_string(c);
        }
    }
    columns += "\tpos.x\tpos.y\tpos.z\tvel.x\tvel.y\tvel.z\tstate\tdt\tflipped\tgoofy";
    for (int i = 0; i < run.stats; ++i) {
        columns += "\tstat." + std::to_string(i);
    }
    columns += "\tspecial";
    columns += "\tours.auto_kick\tours.no_kick\tours.can_push\tours.kick_limit\tbalance\tours.rail.x\tours.rail.y\tours.rail.z\tours.rail_next.x\tours.rail_next.y\tours.rail_next.z\tours.on_vert\tours.vert_air";
    columns += "\tcam_pos.x\tcam_pos.y\tcam_pos.z";
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            columns += "\tcam_mat." + std::to_string(r) + "." + std::to_string(c);
        }
    }
    columns += "\tours.anim_t\tours.anim_end\tours.wait\tours.script\tours.rolling";
    run.out += columns + '\n';
    return true;
}

void finish(const char* why)
{
    State& run = state();
    if (run.writing) {
        run.writing = false;
        run.out += "# end frames=" + std::to_string(run.next) + " why=" + why + '\n';
        const fs::Written written = fs::write_text(run.out_file, run.out);
        get_log("physrec: replay %s: %s (%zu frames, %s)", written.written && written.closed ? "saved" : "NOT SAVED",
                run.out_file.c_str(), run.next, why);
        if (run.draws) {
            maths::set_draw_listener(nullptr);
            std::string draws_file = run.out_file;
            draws_file.replace(draws_file.rfind(".physrec"), std::string(".physrec").size(), ".draws.txt");
            fs::write_text(draws_file, run.draws_out);
            get_log("physrec: the run's draws from the random streams: %s", draws_file.c_str());
        }
    }
    frame_clock::set_slomo(1.0F);
    skater::career_physics::keep_recorded_streams(false);
    if (modules::Skate* skate = modules::Skate::sole()) {
        skate->set_auto_eject(0, run.player_auto_kick);
    }
    if (run.free_skate && !run.thug2 && !run.quit_at_end) {
        ported_career::end_skater_layer(); // (THUG2's skater back; quitting, the game's end ends it)
    }
    run.phase = Phase::kDone;
}

bool segment_start(size_t frame)
{
    const State& run = state();
    if (run.segment_seconds <= 0.0) {
        return false;
    }
    const auto every = static_cast<size_t>(std::lround(run.segment_seconds * kFramesPerSecond));
    return every > 0 && frame % every == 0;
}

// At the end of every skater update.
void skater_frame(skater::SkaterPhysicsModule* skater)
{
    State& run = state();
    if (skater->entity() != static_cast<objects::GameEntity*>(local_rider())) {
        return;
    }
    run.row_written_at = frame_clock::fetch_retrace_count();
    if (run.phase == Phase::kWaitLevel) {
        // (the level is up at the update that puts the skater at the level's start - it moves further than a frame's
        // motion can take it: the recorder's own test, tools/physrec/recorder)
        const maths::Vec4& p = skater->entity()->at_point();
        const bool placed =
            run.have_last &&
            std::fabs(p.x - run.last.x) + std::fabs(p.y - run.last.y) + std::fabs(p.z - run.last.z) > kPlacedDistance;
        run.last = p;
        run.have_last = true;
        if (!placed) {
            return;
        }
        run.phase = Phase::kSettle;
        run.settle = 0;
        get_log(
            "physrec: the skater is put at the level's start (%.1f, %.1f, %.1f) (the recording's frame 0, %d updates "
            "later: %.1f, %.1f, %.1f)",
            static_cast<double>(p.x), static_cast<double>(p.y), static_cast<double>(p.z), run.settle_frames,
            run.run.value(0, "pos.x"), run.run.value(0, "pos.y"), run.run.value(0, "pos.z"));
        return;
    }
    if (run.phase == Phase::kSettle) {
        if (++run.settle < run.settle_frames) {
            return;
        }
        if (!open_output()) {
            run.phase = Phase::kDone;
            return;
        }
        get_log("physrec: ours before the run: %s", state_text(skater).c_str());
        put_stats();
        // (round PHYS28) the run's auto kick from frame 0 on - the option too, which a bail's script puts back on the
        // skater - after a settle that had the recording's (physrec_settle_autokick)
        if (modules::Skate* skate = modules::Skate::sole()) {
            skate->set_auto_eject(0, run.auto_kick);
        }
        const maths::Vec4 started = skater->entity()->at_point();
        put_state(skater, 0);
        // (round PHYS12) a skater put far from where the level started it: the skater camera put behind it at once (its
        // 3 instant frames, as when it was bound) - the camera's follow dragged it there through the level, the
        // replay's pictures dark (the camera inside the floor). Near (the recordings that start where the level does):
        // left to follow, as the recording's camera did.
        const maths::Vec4& put = skater->entity()->at_point();
        const bool put_far = std::fabs(put.x - started.x) + std::fabs(put.y - started.y) + std::fabs(put.z - started.z) >
                         kPlacedDistance;
        if (objects::Rider* rider = local_rider(); rider != nullptr && put_far) {
            if (objects::Entity* camera = rider->get_skater_camera(); camera != nullptr) {
                auto* view = core::down_cast<objects::RiderChaseView>(
                    core::down_cast<objects::GameEntity>(camera)->fetch_module(kSkaterCameraModule));
                if (view != nullptr) {
                    view->bind_rider(rider);
                }
            }
        }
        if (!run.x87.empty()) {
            // (round PHYS9) the game thread's x87 maths at 24 bits or 53 for the run (base/maths/x87.h)
            maths::set_x87_single(run.x87 == "on");
            get_log("physrec: the game thread's x87 precision %s for the run", run.x87 == "on" ? "24 bits" : "53 bits");
        }
        // (round PHYS26) the vblank count the ms clock reads put at the recording's: its truncation drops a
        // millisecond every third vblank (frame_clock::get_time at 24 bits), so a button held N frames reads a time
        // that depends on where the count was - the original's, recorded (t4.vblanks, t2.vblanks; THPS3's button clock
        // is its own). One vblank a frame from here, as the recorder locked it.
        for (const char* column : {"t4.vblanks", "t2.vblanks"}) {
            if (run.run.has(column)) {
                frame_clock::set_vblanks_since_reset(static_cast<uint64_t>(run.run.value(0, column)));
                get_log("physrec: the vblank count put at the recording's %s (%.0f)", column, run.run.value(0, column));
                break;
            }
        }
        get_log("physrec: put at frame 0: %s", state_text(skater).c_str());
        {
            // (the skater's components updated after its physics, in order - their kind checksums)
            std::string after;
            for (const objects::ObjectModule* c = skater->following(); c != nullptr; c = c->following()) {
                std::array<char, 16> tag = {};
                std::snprintf(tag.data(), tag.size(), " %08X", c->kind_tag());
                after += tag.data();
            }
            get_log("physrec: components after SkaterCorePhysics:%s", after.c_str());
        }
        write_row(skater, 0);
        if (run.run.rng_at.empty()) {
            put_random(1);
        }
        run.next = 1;
        set_frame_length(1);
        run.phase = Phase::kPlaying;
        get_log("physrec: playing %zu frames of %s (%s), dt %s", run.run.rows.size(), run.file.c_str(),
                run.run.game.c_str(), run.dt == DtMode::kOriginal ? "the original's" : "fixed 1/60 s");
        return;
    }
    if (run.phase != Phase::kPlaying) {
        return;
    }
    const size_t frame = run.next;
    if (segment_start(frame)) {
        // (the segment starts again from the original's state: its first frame is the original's, the differences
        // after it the segment's own - compare.ts --segment)
        get_log("physrec: segment at frame %zu - ours was %s", frame, state_text(skater).c_str());
        put_state(skater, frame);
    }
    write_row(skater, frame);
    if (frame <= 3) {
        get_log("physrec: ours after frame %zu: %s", frame, state_text(skater).c_str());
    }
    put_stats();
    run.next = frame + 1;
    if (run.run.rng_at.empty()) {
        put_random(run.next);
    }
    if (run.next >= run.run.rows.size()) {
        finish("the recording ended");
        return;
    }
    set_frame_length(run.next);
}

// (round PHYS10) At the start of the skater's core physics update: a run that noted its random streams there gets them
// put there - the frame's balance shake then draws what the original's drew. (round PHYS18) A THPS3 / THPS4 run's, noted
// where its skater's update began, are put at skater_update_begins - here only if that didn't run this frame.
void skater_frame_begins(skater::SkaterPhysicsModule* skater)
{
    State& run = state();
    if (run.phase != Phase::kPlaying || (run.run.rng_at != "core_physics" && run.run.rng_at != "skater_update") ||
        skater->entity() != static_cast<objects::GameEntity*>(local_rider())) {
        return;
    }
    if (run.run.rng_at == "skater_update" && run.random_put_at == frame_clock::fetch_retrace_count()) {
        return;
    }
    run.random_put_at = frame_clock::fetch_retrace_count();
    put_random(run.next);
}

// (round PHYS18) Where the skater's update begins as the original's did (its Trick component's update, before the trick
// checks and the script): a THPS3 / THPS4 run's random streams, noted there by the recorder, are put - the script's
// draws (a balance trick's start) and the physics' then draw what the original's drew, whatever the other objects drew
// before (THUG2's ped AI drives the port's people: its draws aren't the original's).
void skater_update_begins(skater::SkaterPhysicsModule* skater)
{
    State& run = state();
    if (run.phase != Phase::kPlaying || run.run.rng_at != "skater_update" ||
        skater->entity() != static_cast<objects::GameEntity*>(local_rider())) {
        return;
    }
    run.random_put_at = frame_clock::fetch_retrace_count();
    put_random(run.next);
}

// (round PHYS10) A walking skater (its core physics and adjust-physics suspended): the Walk component's update begins
// and ends its frame - the random streams put, the row written - unless the skater's own physics did this frame (the
// recorder takes them where the reference build's skater does: tools/physrec/recorder).
void walk_frame_begins(skater::SkaterPhysicsModule* skater)
{
    if (state().random_put_at != frame_clock::fetch_retrace_count()) {
        skater_frame_begins(skater);
    }
}

void walk_frame_ends(skater::SkaterPhysicsModule* skater)
{
    if (state().row_written_at != frame_clock::fetch_retrace_count()) {
        skater_frame(skater);
    }
}
// Port 0's control data: the recorded frame's pad.
void port_polled(input::PortPoll& poll)
{
    const State& run = state();
    if (poll.port != 0 || run.phase != Phase::kPlaying || run.next >= run.run.rows.size() ||
        poll.data.size() <= static_cast<size_t>(sio::kPressureR2) || !frontend::automation::online_refusal().empty()) {
        return;
    }
    const auto wire = static_cast<uint32_t>(run.run.value(run.next, "in.buttons"));
    const auto stick = [&](const char* name) {
        const double v = run.run.value(run.next, name);
        return static_cast<uint8_t>(std::isnan(v) ? 0x80 : static_cast<int>(v));
    };
    std::span<uint8_t> data = poll.data;
    // (while the sources are read a button's bit is set while it is down - the device inverts the bytes after them:
    // engine/pad_input/device.cpp)
    data[sio::kControlButtonsHigh] = static_cast<uint8_t>(wire & kByteMask);
    data[sio::kControlButtonsLow] = static_cast<uint8_t>((wire >> kByteBits) & kByteMask);
    data[sio::kControlRightStickX] = stick("in.rx");
    data[sio::kControlRightStickY] = stick("in.ry");
    data[sio::kControlLeftStickX] = stick("in.lx");
    data[sio::kControlLeftStickY] = stick("in.ly");
    // (bits 16 / 17: the extra buttons byte's black / white - the PC game's step off the board, round PHYS10)
    data[sio::kControlExtraButtons] = static_cast<uint8_t>((wire >> 16U) & 3U);
    for (int bit = 0; bit < kWireBits; ++bit) {
        const int pressure = core::at(kPressureOf, static_cast<size_t>(bit));
        if (pressure != kNoPressure) {
            data[static_cast<size_t>(pressure)] =
                (wire & (1U << static_cast<unsigned>(bit))) != 0U ? static_cast<uint8_t>(sio::kFullPressure) : 0;
        }
    }
    poll.connected = true;
}

void prepare()
{
    State& run = state();
    run.file = option("physrec", "physrec_replay");
    if (run.file.empty()) {
        return;
    }
    const std::string dt = option("physrec-dt", "physrec_dt");
    run.dt = dt == "fixed" ? DtMode::kFixed : DtMode::kOriginal;
    const std::string segment = option("physrec-segment", "physrec_segment");
    run.segment_seconds = segment.empty() ? 0.0 : std::strtod(segment.c_str(), nullptr);
    run.quit_at_end = switch_on("physrec-quit", "physrec_quit");
    const std::string settle = option("physrec-settle", "physrec_settle");
    run.auto_kick = option("physrec-autokick", "physrec_autokick") != "0";
    // (round PHYS28) the settle's auto kick, when the original's settle had another than the run (a recording made with
    // the autokick switched off at frame 0: the skater kicked up to speed in the settle) - default the run's
    const std::string settle_auto_kick = option("physrec-settle-autokick", "physrec_settle_autokick");
    run.settle_auto_kick = settle_auto_kick.empty() ? run.auto_kick : settle_auto_kick != "0";
    const std::string mode = option("physrec-mode", "physrec_mode");
    std::string why;
    if (!load(run.file, &run.run, &why)) {
        get_log("physrec: %s %s - no replay", run.file.c_str(), why.c_str());
        return;
    }
    Career career{};
    run.thug2 = run.run.game == "THUG2";
    run.x87 = option("physrec-x87", "physrec_x87");
    if (!run.thug2 && !career_of(run.run.game, &career)) {
        get_log("physrec: %s was recorded in \"%s\" - only THUG2 / THPS3 / THPS4 recordings are replayed", run.file.c_str(),
                run.run.game.c_str());
        return;
    }
    // (round PHYS6) the game type: physrec_mode=career / freeskate, else the recording's (a run without one was the
    // recorder's level= start or a hotkey run of the first recordings - free skate)
    run.free_skate = !mode.empty() ? mode != "career" : run.run.game_type != "career";
    // (frame 0 as many skater updates into the level as the recorder's - the two games start the level at the same
    // point; at least one)
    run.settle_frames = !settle.empty()              ? std::atoi(settle.c_str())
                        : run.run.settle_frames >= 0 ? run.run.settle_frames
                                                     : kLevelSettleFrames;
    if (run.thug2 && settle.empty() && run.run.settle_frames >= 0) {
        // (round PHYS9: THUG2's recorder takes the level as up at the first skater update after the load's pause - one
        // update before the one that puts the skater at the level's start, which ours waits for)
        --run.settle_frames;
    }
    run.settle_frames = std::max(run.settle_frames, 1);
    for (run.stats = 0; run.stats < kStatCount; ++run.stats) {
        if (!run.run.has(("stat." + std::to_string(run.stats)).c_str())) {
            break;
        }
    }
    if (run.stats > static_cast<int>(objects::kStatOverrideCount)) {
        // (a recording with more stat columns than the skater has stats - the first THPS4 recordings, whose stat.10 was
        // not a stat: thps4.fields)
        get_log("physrec: the recording has %d stats - the skater's first %d set (stat.%d on not compared)", run.stats,
                static_cast<int>(objects::kStatOverrideCount), static_cast<int>(objects::kStatOverrideCount));
        run.stats = static_cast<int>(objects::kStatOverrideCount);
    }
    // (round PHYS19) physrec_draws=1 / -physrec-draws: the run's random draws written beside ours
    run.draws = switch_on("physrec-draws", "physrec_draws");
    if (run.draws) {
        maths::set_draw_listener(&note_draw);
    }
    skater::physics_observer::set(&skater_frame);
    skater::physics_observer::set_begin(&skater_frame_begins);
    skater::physics_observer::set_update_begin(&skater_update_begins);
    skater::physics_observer::set_walk(&walk_frame_begins, &walk_frame_ends);
    // (round T3SHOP2) the career's run start doesn't seed its streams from the clock: the recording's are put (put_random)
    skater::career_physics::keep_recorded_streams(true);
    run.phase = Phase::kWaitMenu;
    get_log("physrec: %s - %zu frames of %s in %s (%s), dt %s, segments %g s%s", run.file.c_str(), run.run.rows.size(),
            run.run.game.c_str(), run.run.level.c_str(), run.free_skate ? "free skate, the career's skater" : "its career",
            dt == "fixed" ? "fixed" : "original", run.segment_seconds, run.quit_at_end ? ", quits at the end" : "");
}

void menu_tick(modules::FrontEnd* front_end)
{
    State& run = state();
    if (run.phase == Phase::kWaitMenu) {
        const bool menu = render::current_level() == 0 && !(front_end != nullptr && front_end->is_paused()) &&
                          is_script(name_hash("main_menu_skate_now"));
        run.menu_frames = menu ? run.menu_frames + 1 : 0;
        if (run.menu_frames >= kMenuSettleFrames) {
            run.phase = Phase::kWaitLevel;
            start_career();
        }
        return;
    }
    if (run.phase == Phase::kDone && run.quit_at_end && !run.quit_sent) {
        run.quit_sent = true;
        get_log("physrec: done - quitting");
        SDL_Event event = {};
        event.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&event);
    }
}

class PhysrecExtension final : public ext::Extension {
public:
    void prepare_input() override { prepare(); }
    void menu_frame(modules::FrontEnd* front_end, bool /*game_owned*/) override { menu_tick(front_end); }
    bool draws_unfocused() override { return state().phase != Phase::kOff && state().phase != Phase::kDone; }
    bool holds_quit() override
    {
        if (state().phase == Phase::kPlaying) {
            finish("the game was closed");
        }
        return false;
    }
};

class PhysrecSource final : public input::Source {
public:
    void poll_port(input::PortPoll& poll) override { port_polled(poll); }
};

} // namespace

void begin_career(uint32_t career)
{
    gsl::owner<script::Struct*> params = script::new_struct();
    params->put_name_key(checksums::Name{name_hash("career")}, career);
    script::launch_script(name_hash("PortedCareer_Begin"), params, nullptr, false, "PortedCareer_Begin");
    script::delete_struct(params);
}

void start_career_level(uint32_t mode, const std::string& load)
{
    gsl::owner<script::Struct*> params = script::new_struct();
    params->put_name_key(checksums::Name{name_hash("mode")}, mode);
    script::launch_script(name_hash("change_gamemode_portedcareer"), params, nullptr, false,
                          "change_gamemode_portedcareer");
    params->get_clear();
    // (round PHYS17) no level intro: the recorder starts the original's level without its menus, so its level runs
    // only the settle before frame 0; the career's first-visit intro cameras (classic_mode_play_intro_cams) hold the
    // skater while the level's scripts run on - Foundry's bucket was ~1600 frames further through its pour cycle at
    // frame 0. Skipped as a retry skips them (classic_mode_skip_intro).
    params->put_int(checksums::Name{name_hash("classic_mode_skip_intro")}, 1);
    commands::cfunc_change(params, script::Context{});
    params->get_clear();
    params->put_name_key(checksums::Name{name_hash("level")}, name_hash(load.c_str()));
    script::spawn_script(name_hash("level_select_change_level"), params);
    script::delete_struct(params);
}

ext::Extension& extension()
{
    static PhysrecExtension physrec;
    return physrec;
}

input::Source& input_source()
{
    static PhysrecSource source;
    return source;
}

} // namespace devtools::physrec
