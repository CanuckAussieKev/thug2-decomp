// NOT ORIGINAL - the ported careers' engine state (game/skate/ported_career.h).

#include "game/skate/ported_career.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/down_cast.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "engine/audio/music_player.h"
#include "engine/audio/stream.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "engine/file/data_overlay.h"
#include "engine/gfx/engine_parts.h"
#include "engine/gfx/font.h"
#include "engine/gfx/engine_texture.h"
#include "engine/gfx/texture_dict.h"
#include "engine/media/movie.h"
#include "engine/memory/memory_report.h"
#include "engine/objects/path_manager.h"
#include "engine/objects/signal.h"
#include "engine/objects/stream_component.h"
#include "engine/script/cell.h"
#include "engine/script/context.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/node_manager.h"
#include "engine/script/node_prefixes.h"
#include "engine/script/nodes.h"
#include "engine/script/param_struct.h"
#include "engine/script/qb.h"
#include "engine/script/struct_buffer.h"
#include "engine/ui/model_widget.h"
#include "engine/ui/sprite_element.h"
#include <gsl/pointers>
#include "game/commands/game_cfuncs.h"
#include "game/goals/goal_manager.h"
#include "game/goals/objective.h"
#include "game/online/net_game_state.h"
#include "game/rider/balance_trick.h"
#include "game/rider/career_physics.h"
#include "game/rider/rider.h"
#include "game/skate/profile_manager.h"
#include "game/skate/career.h"
#include "game/skate/career_cas_file.h"
#include "game/skate/career_cheats.h"
#include "game/skate/career_particles.h"
#include "game/skate/career_profile.h"
#include "game/goals/goal_minigame.h"
#include "game/skate/career_hud.h"
#include "game/skate/career_import.h"
#include "game/skate/career_rewards.h"
#include "game/skate/game_mode.h"
#include "game/skate/level_intro_script.h"
#include "game/skate/ported_level_queries.h"
#include "game/skate/source_commands.h"
#include "game/skate/gap_checklist.h"
#include "game/skate/point_tally.h"
#include "game/skate/preload_cfuncs.h"
#include "game/skate/skate_module.h"
#include "game/skate/career_moves.h"
#include "game/skate/career_rules.h"
#include "game/skate/ported_career_story.h"
#include "platform/run_log.h"

namespace ported_career {

namespace {

uint32_t name_hash(const char* name) { return checksums::hash_from_text(name); }

const uint32_t kCareer = name_hash("career");
const uint32_t kFlag = name_hash("flag");
const uint32_t kGoalId = name_hash("goal_id");
const uint32_t kRewardPoints = name_hash("reward_points");
const uint32_t kGoalWonScript = name_hash("ported_career_goal_won");
const uint32_t kNodes = name_hash("nodes");
const uint32_t kName = name_hash("name");
const uint32_t kPosition = name_hash("position");
const uint32_t kPos = name_hash("pos");
// The file's structure.
const uint32_t kVersion = name_hash("version");
const uint32_t kGoals = name_hash("goals");
const uint32_t kPoints = name_hash("goal_points");
const uint32_t kTotalPoints = name_hash("total_goal_points");
const uint32_t kBeaten = name_hash("goals_beaten");
const uint32_t kPro = name_hash("pro");
const uint32_t kFlags = name_hash("flags");
const uint32_t kStats = name_hash("stats");
const uint32_t kCareers = name_hash("ported_careers");
const uint32_t kRewarded = name_hash("rewarded");
const uint32_t kCashKey = name_hash("cash");
const uint32_t kTricks = name_hash("tricks"); // (round GOALTRICKS 2 - version 4 files) the career's key bindings
const uint32_t kProfile = name_hash("profile"); // (round CAREERPROFILE - version 5) the career's skater profile
const uint32_t kSkaterProfile = name_hash("skater_profile"); // a career entry's profile defaults
const uint32_t kGoalCash = name_hash("goal_cash");
const uint32_t kShowCashScript = name_hash("ported_career_show_cash");
// (round CAREERUI) what the career's screens show besides its progress, under `extras` in its file (no version: a file
// without it has none yet): level_gaps={<load script>={total=<n> found={<gap>=1 ..}}} - each level's gaps as last seen
// there and every one ever landed; level_records={<load script>={high_score best_combo longest_combo longest_grind
// longest_manual longest_lip}}; cash_earned - every dollar the career paid (THPS4's TOTAL CASH)
const uint32_t kExtrasKey = name_hash("extras");
const uint32_t kLevelGapsKey = name_hash("level_gaps");
const uint32_t kLevelRecordsKey = name_hash("level_records");
const uint32_t kCashEarnedKey = name_hash("cash_earned");
// (round CAREERPLAYLIST) the player's playlist choices in the career's soundtrack, `playlist` in extras: the four words
// of the soundtrack's masks of tracks switched off (a source game saved its playlist's off flags in its own save - THPS3 one
// mask, THPS4 two words, THUG1 four as THUG2); a file without it plays every song on
const uint32_t kPlaylistKey = name_hash("playlist");
const std::array<uint32_t, 4> kPlaylistWords = {name_hash("off_1"), name_hash("off_2"), name_hash("off_3"),
                                                name_hash("off_4")};
// (a goal's saved state - Objective::capture_save_block: beaten; a competition's - ContestObjective's: its medals and
// the best place as its record)
const uint32_t kHasBeaten = name_hash("hasBeaten");
const uint32_t kGotBronze = name_hash("gotBronze");
const uint32_t kWinRecord = name_hash("win_record");
// (version 2, round C3STATS: + stats; a version 1 file is read, its career's stats then the starting ones)
// (version 3, round CAREERRESET: + rewarded - goal id -> its best medal, 0 none: the goals whose rewards were given;
// an older file's record is its beaten goals - career_rewards::from_saved_goals)
// (version 4, round C4CASH: + cash - the career's money (THPS4's: its goals' and cash icons' pay). A version 3 file's
// cash is what its rewarded goals paid: the career entry's goal_cash table, summed over its reward record)
// (version 5, round CAREERPROFILE: + profile - the career's own skater profile, game/skate/career_profile.h's record. An
// older file's career gets a new one - the game's new skaters, the career's defaults - with the file's stats and the key
// bindings a version 4 file kept (`tricks`) on its skater)
// (version 6, round CAREERRULES: + rules - the career's rules switched on ({<rule>=1 ...}: career_rules.h) - and
// stats_to_set - stat points the THUG2 Physics rule gave back, not yet spent. An older file's career has every rule off)
// (version 7, round PERSKATER: + skater - whose progress the file's top-level fields are -, skaters={<skater>={goals
// goal_points total_goal_points goals_beaten pro flags rewarded cash stats stats_to_set thug2_stats}} - the other
// skaters' own parts -, points_to_all - stat points given to every skater - and skater_marks. An older file's progress
// is the skater chosen in it - its profile's `current`, the skater it was last played with)
// (version 8, round T1STORY: + story - a career with a story: its chapter, stage and chapter status
// (ported_career_story.h) -, sponsor and team - the goal manager's, THUG1's +0x44 / +0x48: the career's own, THUG2's put
// aside. Its difficulty levels are the goal manager's parameters, in `goals` as every version kept them. An older file
// has no story: a new one)
constexpr int kFileVersion = 8;
const uint32_t kStoryKey = name_hash("story");
const uint32_t kSponsorKey = name_hash("sponsor");
const uint32_t kTeamKey = name_hash("team");
constexpr int kFirstReadVersion = 1;
// THUG2's skater stats (stat_names - classic mode reads them from the career's info, Rider::set_stats_from_profile
// 0x00580BE0), by stat index (physics.qb STATS_AIR = 0 ... STATS_MANUAL = 9), and the stat points to spend on them.
const std::vector<uint32_t> kThug2Stats = {
    name_hash("air"),         name_hash("run"),    name_hash("ollie"),        name_hash("speed"),
    name_hash("spin"),        name_hash("flip_speed"), name_hash("switch"),   name_hash("rail_balance"),
    name_hash("lip_balance"), name_hash("manual_balance")};
const uint32_t kPointsAvailable = name_hash("points_available");
// (round CAREERPHYSICS) a career's own stats - its entry's stat_names: [{name=<stat> string=".." stat_index=<n>}], the
// source game's stats in its stats screen's order, each with its index in the source game's physics.qb (STATS_*: the
// index its stat ranges name) - and its game's physics (its entry's `physics`: game/rider/career_physics.h).
const uint32_t kStatNamesKey = name_hash("stat_names");
const uint32_t kIndex = name_hash("stat_index");
const uint32_t kPhysics = name_hash("physics");
// (round CAREERRULES) the career's rules (career_rules.h) in its file, the stat points they gave back to set, and its
// stat floor (its entry's stat_floor: the lowest any of the career's stats may be lowered to)
const uint32_t kRulesKey = name_hash("rules");
const uint32_t kStatsToSet = name_hash("stats_to_set");
const uint32_t kStatFloorKey = name_hash("stat_floor");
constexpr int kStatSlots = 10; // (the skater's stat overrides: objects::kStatOverrideCount)
// The most a career's file may hold (its goals' states: a few hundred small structures).
constexpr uint32_t kFileBytes = 1U << 20U;

const char* const kFolder = "Save\\thug2-decomp-careers";

// What the goal manager keeps between levels: the progress a career owns.
struct Progress {
    script::StructPtr goals = script::make_struct();
    int points = 0;
    int total_points = 0;
    int beaten = 0;
    bool pro = false;
    script::StructPtr stats = script::make_struct(); // the skater stats (by name; empty: none kept)
    career_rewards::Record rewards;                   // (a career's: its goals rewarded - none for THUG2's)
    int cash = 0;                                     // (a career's money)
    // (round CAREERPROFILE) the skater profile (career_profile.h's record; empty: none kept - a new one) and, from a
    // version 4 file, the key bindings it kept instead ({trick_mapping={...} specials={...}})
    script::StructPtr profile = script::make_struct();
    script::StructPtr old_bindings = script::make_struct();
    script::StructPtr rules = script::make_struct(); // (round CAREERRULES: the rules on - none: all off)
    bool stats_to_set = false;
    // (round T1STORY) the goal manager's own state besides its goals: its parameters (the difficulty level by game mode -
    // GoalManager_SetDifficultyLevel), the sponsor and the team (GoalManager_SetSponsor / SetTeamMember) - THUG1's career
    // keeps them as its own (THUG1's goal manager +0x44 / +0x48), THUG2's story its own
    script::StructPtr manager_args = script::make_struct();
    uint32_t sponsor = 0;
    script::StructPtr team = script::make_struct();
};

// (round PERSKATER) One skater's own part of a career whose entry keeps progress per skater (its `per_skater`): put aside
// while another skater is the career's, put back when the skater is chosen again. With per_skater progress: the goals'
// states, goal points, goals beaten, the reward record, cash and the skater's own flags (THPS3: each skater's Career -
// GoalFlags, LevelFlags and the global flags under FIRST_SHARED_GLOBAL_FLAG, THPS3.exe 0x004BB370 / 0x00420FE0); with
// per_skater stats: the stats and stat points (THPS3's and THPS4's skaters each have their own `info`).
struct SkaterCareer {
    Progress progress;                                // (its stats in progress.stats, stats_to_set in progress.stats_to_set)
    script::StructPtr flags = script::make_struct(); // its own flags (none of the shared ones)
    career_rewards::Record rewards;
    int cash = 0;
    bool thug2_stats = false; // its stats are in THUG2's set (the THUG2 Physics rule was on when they were put aside)
};

// (round PERSKATER) What a career keeps per skater - its entry's per_skater (the converter's, from the source game's
// save code): progress=1 (each skater its own goals, points, rewards, cash and flags but shared_flags), stats=1 (each
// skater its own stats and points; a new one starts from start.<skater>, else the career's `stats`), points_to_all=1 (a
// stat point given goes to every skater - THPS4's goal_give_rewards gives it over master_skater_list).
struct PerSkater {
    bool progress = false;
    bool stats = false;
    bool points_to_all = false;
    std::vector<uint32_t> shared_flags;
};

struct State {
    uint32_t career = 0;          // the active career, 0: none
    uint32_t shown = 0;           // (round CAREERUI2) the career whose menu is up before it begins (PortedCareer_ShowMenu)
    bool skater_only = false;     // (round PHYS6) begun by begin_skater_layer: no career mode, never saved
    bool source_levels = false;   // (round TWIN18) begun by begin_skater_layer with its levels' source form
    bool replayed = false;        // (round PHYS20) its progress the physics replayer's (put_replay_progress): never saved
    bool own_stats = false;       // the active career has stats of its own (its entry's `stats`)
    // (round CAREERPHYSICS) the active career's stats - its stat_names' names - and the stat at each stat index (0:
    // none); (round CAREERRULES) its game's own, and the set in use: its own, or THUG2's ten under its THUG2 Physics rule
    std::vector<uint32_t> own_names;
    std::array<uint32_t, kStatSlots> own_at{};
    std::vector<uint32_t> stats;
    std::array<uint32_t, kStatSlots> stat_at{};
    bool stats_to_set = false; // (round CAREERRULES) stat points the THUG2 Physics rule gave back wait to be set
    Progress thug2;               // THUG2's, put aside while a career is active (its skater profile in thug2.profile)
    script::StructPtr flags = script::make_struct(); // the active career's flags (name -> 1)
    career_rewards::Record rewards;                   // the active career's goals whose rewards were given
    int cash = 0;                                     // (round C4CASH) the active career's money
    // (round PERSKATER) the career's per-skater keeping: the skater whose part is live (the skater chosen - 0: none, or
    // a career that keeps nothing per skater), the other skaters' parts, the stat points given to every skater so far
    // (a skater first chosen after starts with them) and the skaters marked as having won their own tier goal
    // (THPS4's GoalManager_MarkProSpecificChallengeBeaten - its save's proSpecificChallenges)
    PerSkater per;
    uint32_t skater = 0;
    std::map<uint32_t, SkaterCareer> skaters;
    int points_to_all_given = 0;
    script::StructPtr marks = script::make_struct();
    // (round CAREERUI) the file's `extras` (kExtrasKey): the levels' gaps and records, the cash ever earned
    script::StructPtr extras = script::make_struct();
    // (round T1FLAGS3) the flags a new career keeps (its entry's new_career - cfunc_reset), for the career not yet begun:
    // its first begin without a file starts with them
    uint32_t kept_for = 0;
    script::StructPtr kept = script::make_struct();
};

State& state()
{
    static core::NoDestroy<State> instance;
    return instance.get();
}

std::string file_of(uint32_t career) { return text::format("%s\\%08x.sav", kFolder, career); }

// The goal manager's progress taken into `out` (a copy), or put back from `from`.
void take(Progress* out)
{
    goals::GoalManager* manager = goals::get_objective_board();
    out->goals->get_clear();
    out->goals->append_structure_if_any(manager->goal_data());
    out->points = manager->objective_score();
    out->total_points = manager->total_goal_points();
    out->beaten = manager->goals_beaten();
    out->pro = manager->all_unlocked();
    out->manager_args->get_clear();
    out->manager_args->append_structure_if_any(manager->args());
    out->sponsor = manager->backer();
    out->team->get_clear();
    out->team->append_structure_if_any(manager->team());
}
void put(const Progress& from)
{
    goals::GoalManager* manager = goals::get_objective_board();
    manager->goal_data()->get_clear();
    manager->goal_data()->append_structure_if_any(from.goals.get());
    manager->objective_score() = from.points;
    manager->total_goal_points() = from.total_points;
    manager->goals_beaten() = from.beaten;
    manager->set_all_unlocked(from.pro);
    manager->restore_goal_data(); // (the level's goals, if any, given their states)
    // (round T1STORY: after restore_goal_data, which puts back the parameters a level unload kept in the goals - the
    // ones held now are newer)
    manager->args()->get_clear();
    manager->args()->append_structure_if_any(from.manager_args.get());
    manager->set_backer(from.sponsor);
    manager->team()->get_clear();
    manager->team()->append_structure_if_any(from.team.get());
}

// The skater stats a career owns: the career's info's (RiderStoryProgress - THUG2's classic stats, saved in THUG2's
// save with its career, CareerInfo) taken into `out`, or put back from `from` (only the stats it has) and onto the
// local skater.
// `names`: the stats kept (THUG2's, or a career's own), points_available with them.
void take_stats(script::Struct* out, const std::vector<uint32_t>& names)
{
    objects::RiderStoryProgress* info = modules::Skate::sole()->career().get();
    out->get_clear();
    for (const uint32_t stat : names) {
        out->put_int(checksums::Name{stat}, info->get_info_integer(stat));
    }
    out->put_int(checksums::Name{kPointsAvailable}, info->get_info_integer(kPointsAvailable));
}
void put_stats(script::Struct* from, const std::vector<uint32_t>& names)
{
    modules::Skate* skate = modules::Skate::sole();
    objects::RiderStoryProgress* info = skate->career().get();
    int written = 0;
    std::vector<uint32_t> all = names;
    all.push_back(kPointsAvailable);
    for (const uint32_t stat : all) {
        int value = 0;
        if (from->fetch_int_value(stat, &value, 0)) {
            info->set_info_integer(stat, value);
            ++written;
        }
    }
    if (written == 0) {
        return;
    }
    // (as UpdateSkaterStats player=0 - 0x005AFAA0: a classic-rules mode reads them from the career's info)
    if (auto* skater = core::down_cast<objects::Rider>(skate->get_rider_at(0))) {
        skater->set_stats_from_profile(modules::Skate::fetch_account(0));
    }
}

// The stats as the log shows them: "air 5 hangtime 5 ..., 0 points" (`names`' order).
std::string stats_text(script::Struct* stats, const std::vector<uint32_t>& names)
{
    std::string out;
    for (const uint32_t stat : names) {
        int value = 0;
        stats->fetch_int_value(stat, &value, 0);
        out += (out.empty() ? "" : " ") + std::string(script::find_checksum_name_or_unknown(stat)) + " " + std::to_string(value);
    }
    int points = 0;
    stats->fetch_int_value(kPointsAvailable, &points, 0);
    return out + ", " + std::to_string(points) + " points";
}

// The career's entry in the overlay's ported_careers global (make_menu_level), null when it has none.
script::Struct* career_entry(uint32_t career)
{
    script::Array* careers = script::fetch_list(kCareers);
    for (uint32_t i = 0; careers && i < careers->extent(); ++i) {
        script::Struct* entry = careers->struct_at(i);
        uint32_t id = 0;
        if (entry && entry->read_hash_value(kCareer, &id, 0) && id == career) {
            return entry;
        }
    }
    return nullptr;
}

// NOT ORIGINAL (round T1FLAGS3) - one flag per bit. A source game that numbers its global flags keeps a flag as its bit:
// THUG1's global_flags.qb gives LEVEL_UNLOCKED_SCH and ten other names the number 101, so setting SCH opens NJ's level.
// The career keeps its flags by name; its entry's `flag_names={<another name>=<the bit's name> ...}` (the pipeline's
// career_flags.ts flagBits) names, for each such bit, the one name it is kept by - every set, unset and read of another
// name (its layers', the converter's story scripts', its start flags', its cheats') is that name's flag.
uint32_t bit_flag(uint32_t career, uint32_t flag)
{
    static const uint32_t kFlagNames = name_hash("flag_names");
    script::Struct* entry = career == 0U || flag == 0U ? nullptr : career_entry(career);
    script::Struct* names = nullptr;
    uint32_t to = 0;
    if (entry != nullptr && entry->read_sub_struct(kFlagNames, &names, 0) && names != nullptr &&
        names->read_hash_value(flag, &to, 0) && to != 0U) {
        return to;
    }
    return flag;
}

// (round T1FLAGS3) A career's flags as one per bit: each set under another name of its bit moved to the bit's name (a
// file written before the career's entry had flag_names).
void fold_bit_flags(uint32_t career, script::Struct* flags)
{
    static const uint32_t kFlagNames = name_hash("flag_names");
    script::Struct* entry = career_entry(career);
    script::Struct* names = nullptr;
    if (entry == nullptr || flags == nullptr || !entry->read_sub_struct(kFlagNames, &names, 0) || names == nullptr) {
        return;
    }
    for (script::Component* one = names->step_to_entry(nullptr); one; one = names->step_to_entry(one)) {
        uint32_t to = 0;
        int value = 0;
        if (names->read_hash_value(one->name, &to, 0) && to != 0U && flags->fetch_int_value(one->name, &value, 0)) {
            flags->erase_module(one->name);
            if (value != 0) {
                flags->put_int(checksums::Name{to}, value);
            }
        }
    }
}

// (round BATCH8) The career's movies: its game's own, or none - its entry's `movies` (its game's name, the pipeline's
// ported_careers.ts) made the movie source (engine/media/movie.h): PlayMovie then plays data\movies\bik\<movies>_<name>.bik
// only, never THUG2's movie of the base name. An entry without it: no movie of its own - every movie it names unplayed.
void use_career_movies(uint32_t career)
{
    static const uint32_t kMovies = name_hash("movies");
    const char* movies = nullptr;
    script::Struct* entry = career_entry(career);
    if (entry == nullptr || !entry->fetch_text(kMovies, &movies, 0) || movies == nullptr || *movies == '\0') {
        movies = "none";
    }
    media::set_movie_source(movies);
    get_log("ported career %08x: its movies are %s's own (movies\\bik\\%s_<name> - the overlay's .bik / .mpg, else the game's .bik)",
            career, movies, movies);
}

// (round T4GOALS3) The meta button map the career's text reads its \m tags through - its entry's `meta_button_map`, the
// map its source game's PC executable read (THPS4 PC: meta_button_map_xbox - the string beside "ButtonsXbox" in it),
// whatever the glyph style picks for THUG2's own text: the career's scripts chose their buttons as that PC game did (its
// IsXbox true - THPS4's baseball quits on Circle), so its prompts name the same ones (port decision D-102). A career
// without one reads THUG2's.
void use_career_meta_buttons(uint32_t career)
{
    static const uint32_t kMetaButtonMap = name_hash("meta_button_map");
    const char* map = nullptr;
    script::Struct* entry = career_entry(career);
    if (entry == nullptr || !entry->fetch_text(kMetaButtonMap, &map, 0) || map == nullptr || *map == '\0') {
        map = nullptr;
    }
    render::use_meta_button_map(map);
    get_log("ported career %08x: its button tags read through %s", career, map != nullptr ? map : render::meta_button_map_name());
}

// (round T1VOICE) The career's own streams first: its entry's `stream_packs` (the folders of thug2-decomp-data\streams
// its game's converter wrote - make_menu_level's ported_careers.ts) looked up before THUG2's own streams and the other
// ported games' packs while it runs (engine/audio/stream.h prefer_stream_packs) - a name its game shares with THUG2 or
// with another ported game plays its own game's recording, and its lip sync with it. A career without one: as before.
void use_career_streams(uint32_t career)
{
    static const uint32_t kStreamPacks = name_hash("stream_packs");
    std::vector<std::string> packs;
    script::Struct* entry = career_entry(career);
    script::Array* list = nullptr;
    if (entry != nullptr && entry->fetch_list(kStreamPacks, &list, 0) && list != nullptr) {
        for (uint32_t i = 0; i < list->extent(); ++i) {
            if (const char* folder = list->fetch_text(i); folder != nullptr && *folder != '\0') {
                packs.emplace_back(folder);
            }
        }
    }
    get_log("ported career %08x: %zu stream pack(s) of its own", career, packs.size());
    audio::prefer_stream_packs(packs);
}

// (round T1GAP5) The career's own fonts under the names its HUD's scripts give: its entry's `fonts`, each {name=<the
// name drawn> font="<the overlay's font file>" [char_spacing=n] [space_spacing=n]} - the font loaded (LoadFont's
// load_font; a loaded one only updated) and drawn for the name while the career runs (render::set_font_alias). THUG1's
// HUD clock (its create_panel_stuff's the_time, font=newtimerfont) in THUG1's newtimerfont, not THUG2's. Cleared in
// end_active.
void use_career_fonts(uint32_t career)
{
    static const uint32_t kFontsKey = name_hash("fonts");
    static const uint32_t kNameKey = name_hash("name");
    static const uint32_t kFontKey = name_hash("font");
    static const uint32_t kCharSpacing = name_hash("char_spacing");
    static const uint32_t kSpaceSpacing = name_hash("space_spacing");
    static const uint32_t kColorTabKey = name_hash("color_tab");
    constexpr size_t kCareerFontColours = 16; // (LoadFont's colour table size, engine/gfx/font.cpp)
    render::clear_font_aliases();
    script::Struct* entry = career_entry(career);
    script::Array* list = nullptr;
    int count = 0;
    if (entry != nullptr && entry->fetch_list(kFontsKey, &list, 0) && list != nullptr) {
        for (uint32_t i = 0; i < list->extent(); ++i) {
            script::Struct* font = list->struct_at(i);
            uint32_t name = 0;
            const char* file = nullptr;
            if (font == nullptr || !font->read_hash_value(kNameKey, &name, 0) || !font->fetch_text(kFontKey, &file, 0) ||
                file == nullptr || *file == '\0') {
                continue;
            }
            float glyph_gap = 0.0F;
            float blank_gap = 0.0F;
            font->fetch_float(kCharSpacing, &glyph_gap, 0);
            font->fetch_float(kSpaceSpacing, &blank_gap, 0);
            // its colour table (the game's own LoadFont colour table: the theme's font colours, the trick font's)
            std::array<uint32_t, kCareerFontColours> colors = {};
            script::Array* table = nullptr;
            const bool coloured = font->fetch_list(kColorTabKey, &table, 0) && table != nullptr;
            render::read_color_table(font, colors.data());
            render::load_font(file, static_cast<int>(glyph_gap), static_cast<int>(blank_gap),
                              coloured ? colors.data() : nullptr, false);
            render::set_font_alias(name, name_hash(file));
            ++count;
        }
    }
    get_log("ported career %08x: %d font(s) of its own", career, count);
}

// (round C4MUSIC) The career's soundtrack - its entry's `music`, the source game's songs as playlist_tracks holds
// THUG2's (the converter's careers json, make_menu_level) - played in place of THUG2's while it runs
// (engine/audio/music_player.h use_soundtrack); a career without one plays THUG2's.
void use_career_soundtrack(uint32_t career)
{
    static const uint32_t kMusic = name_hash("music");
    script::Struct* entry = career_entry(career);
    script::Array* music = nullptr;
    if (entry == nullptr || !entry->fetch_list(kMusic, &music, 0) || music == nullptr || music->extent() == 0U) {
        get_log("ported career %08x: no soundtrack of its own - THUG2's music", career);
        return;
    }
    audio::use_soundtrack(career, music);
    // (round CAREERPLAYLIST) the player's choices of the last session: the tracks it switched off
    if (audio::soundtrack_in_use() == career) {
        script::Struct* words = nullptr;
        if (state().extras->read_sub_struct(kPlaylistKey, &words, 0) && words != nullptr) {
            std::array<uint32_t, 4> got{};
            for (size_t i = 0; i < got.size(); ++i) {
                int value = 0;
                words->fetch_int_value(kPlaylistWords[i], &value, 0);
                got[i] = static_cast<uint32_t>(value);
            }
            const uint64_t low = (static_cast<uint64_t>(got[0]) << 32) | got[1];
            const uint64_t high = (static_cast<uint64_t>(got[2]) << 32) | got[3];
            audio::set_soundtrack_tracks_off(low, high);
            get_log("ported career %08x: its playlist as the player left it (tracks off %016llx %016llx)", career,
                    static_cast<unsigned long long>(low), static_cast<unsigned long long>(high));
        }
    }
    // (round T1MUSIC) a song's `locked_by`: the career flag its source game's song loader waited for - off until the
    // flag is set (THUG1's LoadPermSongs: its KISS songs until KISS_SONGS_UNLOCKED; its level scripts that set the flag
    // switch them on, ChangeTrackState by their places). A song already on stays as the player left it.
    static const uint32_t kLockedBy = name_hash("locked_by");
    if (audio::soundtrack_in_use() != career) {
        return;
    }
    for (uint32_t i = 0; i < music->extent(); ++i) {
        script::Struct* song = music->struct_at(i);
        uint32_t flag = 0;
        if (song == nullptr || !song->read_hash_value(kLockedBy, &flag, 0) || flag == 0U) {
            continue;
        }
        int value = 0;
        if (state().flags->fetch_int_value(flag, &value, 0) && value != 0) {
            continue;
        }
        audio::change_track_state(static_cast<int>(i), true, 0);
        get_log("ported career %08x: music track %u off until the career's flag %s", career, i,
                script::find_checksum_name_or_unknown(flag));
    }
}

// A new career's stats (its entry's `stats`: the source game's starting stats and stat points) into `out`; false
// (`out` empty) when the career has none of its own - it plays on THUG2's.
bool start_stats(uint32_t career, script::Struct* out)
{
    out->get_clear();
    script::Struct* entry = career_entry(career);
    script::Struct* stats = nullptr;
    if (!entry || !entry->read_sub_struct(kStats, &stats, 0) || !stats) {
        return false;
    }
    out->append_structure_if_any(stats);
    return true;
}

// --- (round PERSKATER) what a career keeps per skater ----------------------------------------------------------------

const uint32_t kPerSkaterKey = name_hash("per_skater");
const uint32_t kProgressKey = name_hash("progress");
const uint32_t kSharedFlagsKey = name_hash("shared_flags");
const uint32_t kPointsToAllKey = name_hash("points_to_all");
const uint32_t kStartKey = name_hash("start");
const uint32_t kSkaterKey = name_hash("skater");
const uint32_t kSkatersKey = name_hash("skaters");
const uint32_t kThug2StatsKey = name_hash("thug2_stats");
const uint32_t kMarksKey = name_hash("skater_marks");

script::Struct* per_skater_spec(uint32_t career)
{
    script::Struct* entry = career_entry(career);
    script::Struct* spec = nullptr;
    return entry != nullptr && entry->read_sub_struct(kPerSkaterKey, &spec, 0) ? spec : nullptr;
}

PerSkater read_per_skater(uint32_t career)
{
    PerSkater per;
    script::Struct* spec = per_skater_spec(career);
    if (spec == nullptr) {
        return per;
    }
    const auto on = [spec](uint32_t key) {
        int value = 0;
        return spec->fetch_int_value(key, &value, 0) && value != 0;
    };
    per.progress = on(kProgressKey);
    per.stats = on(kStats);
    per.points_to_all = on(kPointsToAllKey);
    script::Array* shared = nullptr;
    for (uint32_t i = 0; spec->fetch_list(kSharedFlagsKey, &shared, 0) && shared != nullptr && i < shared->extent(); ++i) {
        per.shared_flags.push_back(shared->fetch_part(i));
    }
    return per;
}

// A skater's starting stats in career `career` into `out`: the career's (`stats` - its starting stat points with them),
// each stat the skater has a start of its own for (the entry's per_skater start.<skater>: the source game's roster's own
// stats) its own, raised to the career's stat floor. False (`out` empty) for a career without stats of its own.
bool skater_start_stats(uint32_t career, uint32_t skater, script::Struct* out)
{
    if (!start_stats(career, out)) {
        return false;
    }
    script::Struct* spec = per_skater_spec(career);
    script::Struct* starts = nullptr;
    script::Struct* own = nullptr;
    if (skater == 0U || spec == nullptr || !spec->read_sub_struct(kStartKey, &starts, 0) || starts == nullptr ||
        !starts->read_sub_struct(skater, &own, 0) || own == nullptr) {
        return true;
    }
    int floor = 0;
    career_entry(career)->fetch_int_value(name_hash("stat_floor"), &floor, 0);
    for (script::Component* stat = own->step_to_entry(nullptr); stat; stat = own->step_to_entry(stat)) {
        int value = 0;
        if (stat->name != 0U && own->fetch_int_value(stat->name, &value, 0)) {
            out->put_int(checksums::Name{stat->name}, stat->name == kPointsAvailable ? value : std::max(value, floor));
        }
    }
    return true;
}

// (round CAREERPHYSICS) A career's own stats: its entry's stat_names (each {name stat_index}) into `names` (their order) and
// `at` (the stat at each stat index); THUG2's ten when it has none (a career made before careers had their own).
void read_stat_names(uint32_t career, std::vector<uint32_t>* names, std::array<uint32_t, kStatSlots>* at)
{
    names->clear();
    at->fill(0U);
    script::Struct* entry = career_entry(career);
    script::Array* list = nullptr;
    if (entry == nullptr || !entry->fetch_list(kStatNamesKey, &list, 0) || list == nullptr) {
        *names = kThug2Stats;
        for (int i = 0; i < kStatSlots; ++i) {
            core::at(*at, static_cast<size_t>(i)) = core::at(kThug2Stats, static_cast<size_t>(i));
        }
        return;
    }
    for (uint32_t i = 0; i < list->extent(); ++i) {
        script::Struct* stat = list->struct_at(i);
        uint32_t name = 0;
        int index = -1;
        if (stat == nullptr || !stat->read_hash_value(kName, &name, 0) || !stat->fetch_int_value(kIndex, &index, 0)) {
            continue;
        }
        names->push_back(name);
        if (index >= 0 && index < kStatSlots) {
            core::at(*at, static_cast<size_t>(index)) = name;
        }
    }
}

// (round CAREERPHYSICS) The career's game's skater physics (its entry's `physics`) put in use - none: THUG2's. (round
// CAREERRULES) Its THUG2 Physics rule on: THUG2's.
void use_career_physics(uint32_t career)
{
    script::Struct* entry = career_entry(career);
    script::Struct* physics = nullptr;
    if (entry == nullptr || !entry->read_sub_struct(kPhysics, &physics, 0) || physics == nullptr) {
        get_log("ported career %08x: no physics of its own - THUG2's skater physics", career);
        return;
    }
    if (rules::on(rules::thug2_physics())) {
        if (skater::career_physics::profile() != nullptr) {
            skater::career_physics::use(nullptr, 0);
        }
        get_log("ported career %08x: THUG2's skater physics - its THUG2 Physics rule is on", career);
        return;
    }
    skater::career_physics::use(physics, career);
}

// --- (round CAREERRULES) the career's stat set and its rules ---------------------------------------------------------

// The stat set in use by the career's rules: THUG2's ten (THUG2 Physics on), else its game's own.
void active_stat_set(std::vector<uint32_t>* names, std::array<uint32_t, kStatSlots>* at)
{
    const State& s = state();
    if (rules::on(rules::thug2_physics())) {
        *names = kThug2Stats;
        for (size_t i = 0; i < kThug2Stats.size(); ++i) {
            core::at(*at, i) = core::at(kThug2Stats, i);
        }
        return;
    }
    *names = s.own_names;
    *at = s.own_at;
}

// A stat's base in career `career`: its starting value (the entry's stats), or for a stat its game hadn't (THUG2's
// flip_speed in THPS3's career) the mean of its starting stats, rounded - as a career's stats began from THUG2's
// (round C3STATS).
int stat_base(uint32_t career, uint32_t stat)
{
    const script::StructPtr start = script::make_struct();
    // (round PERSKATER: the live skater's own start - a pro's own stats)
    if (!skater_start_stats(career, state().skater, start.get())) {
        return 0;
    }
    int value = 0;
    if (start->fetch_int_value(stat, &value, 0)) {
        return value;
    }
    int sum = 0;
    int count = 0;
    for (const uint32_t own : state().own_names) {
        if (start->fetch_int_value(own, &value, 0)) {
            sum += value;
            ++count;
        }
    }
    return count > 0 ? (sum + count / 2) / count : 0;
}

int index_of(const std::array<uint32_t, kStatSlots>& at, uint32_t stat)
{
    const auto it = std::ranges::find(at, stat);
    return stat != 0U && it != at.end() ? static_cast<int>(it - at.begin()) : -1;
}

// The career's stats moved to the set `names` / `at` (its THUG2 Physics rule switched): a stat both sets have keeps its
// value; a stat at a stat index the other set has another stat at gives that stat its value (THPS3's and THPS4's
// hangtime and THUG2's run, both index 1); a stat the new set has no place for gives the points it has above its base
// back to the stats points to spend (THUG2's flip_speed going back to THPS3's nine); a stat new to the set starts at its
// base. No point is made or lost. The points given back are returned.
int convert_stats(const std::vector<uint32_t>& names, const std::array<uint32_t, kStatSlots>& at)
{
    State& s = state();
    modules::Skate* skate = modules::Skate::sole();
    objects::RiderStoryProgress* info = skate->career().get();
    const auto has = [](const std::vector<uint32_t>& set, uint32_t stat) { return std::ranges::find(set, stat) != set.end(); };
    std::vector<std::pair<uint32_t, int>> next;
    const auto given = [&next](uint32_t stat) {
        return std::ranges::any_of(next, [stat](const std::pair<uint32_t, int>& p) { return p.first == stat; });
    };
    int returned = 0;
    std::string moved;
    for (const uint32_t from : s.stats) {
        const int value = info->get_info_integer(from);
        const int index = index_of(s.stat_at, from);
        uint32_t to = 0;
        if (has(names, from)) {
            to = from;
        } else if (index >= 0) {
            to = core::at(at, static_cast<size_t>(index));
        }
        if (to != 0U && !given(to)) {
            next.emplace_back(to, value);
            if (to != from) {
                // (each name its own string: the name lookup's text is one buffer)
                const std::string from_name = script::find_checksum_name_or_unknown(from);
                moved += text::format("%s%s %d -> %s", moved.empty() ? "" : ", ", from_name.c_str(), value,
                                      script::find_checksum_name_or_unknown(to));
            }
            continue;
        }
        const int back = value - stat_base(s.career, from);
        returned += back;
        moved += text::format("%s%s %d: %d points back", moved.empty() ? "" : ", ",
                              script::find_checksum_name_or_unknown(from), value, back);
    }
    for (const uint32_t to : names) {
        if (!given(to)) {
            next.emplace_back(to, stat_base(s.career, to));
            moved += text::format("%s%s new at %d", moved.empty() ? "" : ", ", script::find_checksum_name_or_unknown(to),
                                  next.back().second);
        }
    }
    for (const uint32_t from : s.stats) {
        if (!has(names, from)) {
            info->remove_info(from);
        }
    }
    for (const auto& [stat, value] : next) {
        info->set_info_integer(stat, value);
    }
    int pool = info->get_info_integer(kPointsAvailable) + returned;
    if (pool < 0) {
        // (a stat the set loses below its base: its points were given back when it was lowered - none are taken twice)
        get_log("ported career %08x: the stat points would be %d - kept at 0", s.career, pool);
        pool = 0;
    }
    info->set_info_integer(kPointsAvailable, pool);
    s.stats = names;
    s.stat_at = at;
    if (auto* skater = core::down_cast<objects::Rider>(skate->get_rider_at(0))) {
        skater->set_stats_from_profile(modules::Skate::fetch_account(0));
    }
    get_log("ported career %08x: its stats moved to %s's set (%s) - %s", s.career,
            rules::on(rules::thug2_physics()) ? "THUG2" : "its game", moved.empty() ? "every stat kept" : moved.c_str(),
            [&] {
                const script::StructPtr now = script::make_struct();
                take_stats(now.get(), s.stats);
                return stats_text(now.get(), s.stats);
            }()
                .c_str());
    return returned;
}

// (round PERSKATER) A skater's own part as the file keeps it (under `skaters`), and read back.
void write_skater(const SkaterCareer& from, script::Struct* out)
{
    out->put_sub_struct(kGoals, from.progress.goals.get());
    out->put_int(checksums::Name{kPoints}, from.progress.points);
    out->put_int(checksums::Name{kTotalPoints}, from.progress.total_points);
    out->put_int(checksums::Name{kBeaten}, from.progress.beaten);
    out->put_int(checksums::Name{kPro}, from.progress.pro ? 1 : 0);
    out->put_sub_struct(kFlags, from.flags.get());
    const script::StructPtr rewarded = script::make_struct();
    for (const auto& [goal, medal] : from.rewards.goals()) {
        rewarded->put_int(checksums::Name{goal}, medal);
    }
    out->put_sub_struct(kRewarded, rewarded.get());
    out->put_int(checksums::Name{kCashKey}, from.cash);
    out->put_sub_struct(kStats, from.progress.stats.get());
    out->put_int(checksums::Name{kStatsToSet}, from.progress.stats_to_set ? 1 : 0);
    out->put_int(checksums::Name{kThug2StatsKey}, from.thug2_stats ? 1 : 0);
}
SkaterCareer read_skater(script::Struct* in)
{
    SkaterCareer out;
    script::Struct* part = nullptr;
    if (in->read_sub_struct(kGoals, &part, 0) && part) {
        out.progress.goals->append_structure_if_any(part);
    }
    in->fetch_int_value(kPoints, &out.progress.points, 0);
    in->fetch_int_value(kTotalPoints, &out.progress.total_points, 0);
    in->fetch_int_value(kBeaten, &out.progress.beaten, 0);
    int value = 0;
    out.progress.pro = in->fetch_int_value(kPro, &value, 0) && value != 0;
    if (in->read_sub_struct(kFlags, &part, 0) && part) {
        out.flags->append_structure_if_any(part);
    }
    if (in->read_sub_struct(kRewarded, &part, 0) && part) {
        for (script::Component* goal = part->step_to_entry(nullptr); goal; goal = part->step_to_entry(goal)) {
            int medal = 0;
            part->fetch_int_value(goal->name, &medal, 0);
            out.rewards.put(goal->name, medal);
        }
    }
    in->fetch_int_value(kCashKey, &out.cash, 0);
    if (in->read_sub_struct(kStats, &part, 0) && part) {
        out.progress.stats->append_structure_if_any(part);
    }
    value = 0;
    out.progress.stats_to_set = in->fetch_int_value(kStatsToSet, &value, 0) && value != 0;
    value = 0;
    out.thug2_stats = in->fetch_int_value(kThug2StatsKey, &value, 0) && value != 0;
    return out;
}

// (round CAREERUI) The active career's level entry whose load script is `load_script` (null: none of its levels).
script::Struct* career_level(uint32_t load_script)
{
    static const uint32_t kLevels = name_hash("levels");
    static const uint32_t kLoadScript = name_hash("load_script");
    script::Struct* entry = career_entry(state().career);
    script::Array* levels = nullptr;
    if (entry == nullptr || load_script == 0U || !entry->fetch_list(kLevels, &levels, 0) || levels == nullptr) {
        return nullptr;
    }
    for (uint32_t i = 0; i < levels->extent(); ++i) {
        script::Struct* level = levels->struct_at(i);
        uint32_t load = 0;
        if (level != nullptr && level->read_hash_value(kLoadScript, &load, 0) && load == load_script) {
            return level;
        }
    }
    return nullptr;
}

// `extras`' sub-structure `key` (made when it isn't there).
script::Struct* extras_part(uint32_t key)
{
    script::Struct* part = nullptr;
    if (!state().extras->read_sub_struct(key, &part, 0) || part == nullptr) {
        const script::StructPtr made = script::make_struct();
        state().extras->put_sub_struct(key, made.get());
        state().extras->read_sub_struct(key, &part, 0);
    }
    return part;
}

// (round CAREERUI) The loaded career level's gaps noted in the career's extras: how many the level has (the skate module's
// checklist - every EndGap its scripts reach, built at its load) and every gap landed there, kept by name (a ported
// level has no slot of its own in the career's gap checklists - those are THUG2's 21 levels' -, so the career keeps
// them). Nothing without a career level loaded or before its checklist is built.
void note_level_gaps()
{
    State& s = state();
    const uint32_t level = modules::Skate::sole()->pending_level();
    auto* gaps = static_cast<goals::GapTally*>(modules::Skate::sole()->fetch_gap_list());
    if (s.career == 0U || career_level(level) == nullptr || gaps == nullptr || !gaps->built()) {
        return;
    }
    static const uint32_t kTotal = name_hash("total");
    static const uint32_t kFound = name_hash("found");
    script::Struct* all = extras_part(kLevelGapsKey);
    script::Struct* noted = nullptr;
    if (!all->read_sub_struct(level, &noted, 0) || noted == nullptr) {
        const script::StructPtr made = script::make_struct();
        all->put_sub_struct(level, made.get());
        all->read_sub_struct(level, &noted, 0);
    }
    const int total = gaps->total_of();
    noted->put_int(checksums::Name{kTotal}, total);
    const script::StructPtr found = script::make_struct();
    script::Struct* before = nullptr;
    if (noted->read_sub_struct(kFound, &before, 0) && before != nullptr) {
        found->append_structure_if_any(before);
    }
    for (int i = 0; i < total; ++i) {
        const char* gap = gaps->get_gap_title(i);
        if (gap != nullptr && *gap != '\0' && gaps->count_gaps_found(i) > 0) {
            found->put_int(checksums::Name{name_hash(gap)}, 1);
        }
    }
    noted->put_sub_struct(kFound, found.get());
}

// (round CAREERPLAYLIST) The soundtrack's tracks switched off noted in the career's extras for its file - only while the
// career's soundtrack is the one playing (no soundtrack, or the music off: what the file holds stays).
void note_playlist()
{
    uint64_t low = 0;
    uint64_t high = 0;
    if (audio::soundtrack_in_use() != state().career || !audio::get_soundtrack_tracks_off(&low, &high)) {
        return;
    }
    const script::StructPtr words = script::make_struct();
    words->put_int(checksums::Name{kPlaylistWords[0]}, static_cast<int>(static_cast<uint32_t>(low >> 32)));
    words->put_int(checksums::Name{kPlaylistWords[1]}, static_cast<int>(static_cast<uint32_t>(low)));
    words->put_int(checksums::Name{kPlaylistWords[2]}, static_cast<int>(static_cast<uint32_t>(high >> 32)));
    words->put_int(checksums::Name{kPlaylistWords[3]}, static_cast<int>(static_cast<uint32_t>(high)));
    state().extras->put_sub_struct(kPlaylistKey, words.get());
}

// The active career's progress written to its file.
bool write_file()
{
    State& s = state();
    if (s.career == 0U) {
        return false;
    }
    if (s.replayed) {
        return true; // (round PHYS20: put_replay_progress - the recording's progress stays out of the player's file)
    }
    if (s.skater_only) {
        // (round PHYS8) the physics replayer's skater layer is never saved - every writer (a flag, a goal's win, a
        // script's save) comes here: the replayed skater and what the run does stay out of the player's file
        return true;
    }
    // (round GOALFLOW: the write's time in the log - it runs on the game's thread, after every win and flag)
    const auto began = std::chrono::steady_clock::now();
    goals::get_objective_board()->level_unload(); // (the level's goals' states into goal_data - a snapshot)
    Progress now;
    take(&now);
    const script::StructPtr file = script::make_struct();
    file->put_int(checksums::Name{kVersion}, kFileVersion);
    file->put_name_key(checksums::Name{kCareer}, s.career);
    file->put_sub_struct(kGoals, now.goals.get());
    file->put_int(checksums::Name{kPoints}, now.points);
    file->put_int(checksums::Name{kTotalPoints}, now.total_points);
    file->put_int(checksums::Name{kBeaten}, now.beaten);
    file->put_int(checksums::Name{kPro}, now.pro ? 1 : 0);
    file->put_sub_struct(kFlags, s.flags.get());
    const script::StructPtr rewarded = script::make_struct();
    for (const auto& [goal, medal] : s.rewards.goals()) {
        rewarded->put_int(checksums::Name{goal}, medal);
    }
    file->put_sub_struct(kRewarded, rewarded.get());
    file->put_int(checksums::Name{kCashKey}, s.cash);
    if (s.own_stats) {
        take_stats(now.stats.get(), s.stats);
        file->put_sub_struct(kStats, now.stats.get());
    }
    career_profile::write_record(now.profile.get());
    file->put_sub_struct(kProfile, now.profile.get());
    rules::write(now.rules.get());
    file->put_sub_struct(kRulesKey, now.rules.get());
    file->put_int(checksums::Name{kStatsToSet}, s.stats_to_set ? 1 : 0);
    // (round PERSKATER: whose the fields above are, and every other skater's own part)
    if (s.skater != 0U) {
        file->put_name_key(checksums::Name{kSkaterKey}, s.skater);
    }
    if (!s.skaters.empty()) {
        const script::StructPtr others = script::make_struct();
        for (const auto& [skater, record] : s.skaters) {
            const script::StructPtr one = script::make_struct();
            write_skater(record, one.get());
            others->put_sub_struct(skater, one.get());
        }
        file->put_sub_struct(kSkatersKey, others.get());
    }
    file->put_int(checksums::Name{kPointsToAllKey}, s.points_to_all_given);
    file->put_sub_struct(kMarksKey, s.marks.get());
    note_level_gaps();
    note_playlist();
    file->put_sub_struct(kExtrasKey, s.extras.get());
    // (round T1STORY) the sponsor, the team and the story
    file->put_name_key(checksums::Name{kSponsorKey}, now.sponsor);
    file->put_sub_struct(kTeamKey, now.team.get());
    story::write(file.get());
    const uint32_t profile_print = career_profile::current_fingerprint();
    std::vector<uint8_t> bytes(kFileBytes);
    const uint32_t size = script::emit_into_buffer(file.get(), bytes.data(), kFileBytes, false, nullptr);
    if (size == 0U) {
        get_log("ported career %08x: its progress doesn't fit %u bytes - not saved", s.career, kFileBytes);
        return false;
    }
    fs::disk().make_folders(kFolder);
    const std::string path = file_of(s.career);
    const fs::Written written =
        fs::write_text(path, std::string_view(reinterpret_cast<const char*>(bytes.data()), size));
    if (!written.written || !written.closed) {
        get_log("ported career %08x: %s not written", s.career, path.c_str());
        return false;
    }
    const auto took =
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - began).count();
    // (the skater's name a copy: the stats' names, looked up in the same call, reuse the lookup's buffer)
    const std::string skater_name = s.skater != 0U ? script::find_checksum_name_or_unknown(s.skater) : "(one career)";
    const std::string stats_now = s.own_stats ? stats_text(now.stats.get(), s.stats) : "";
    get_log("ported career %08x: saved (%u bytes, %d goal points, %d goals beaten, %zu rewarded, $%d%s%s; profile %08x; "
            "skater %s, %zu other skaters kept) in %.1f ms",
            s.career, size, now.points, now.beaten, s.rewards.goals().size(), s.cash, s.own_stats ? "; stats " : "",
            stats_now.c_str(), profile_print, skater_name.c_str(), s.skaters.size(),
            static_cast<double>(took) / 1000.0);
    return true;
}

// The goals' saved states (goal_data: a structure by goal id) as the reward record reads an older file: beaten, and a
// competition's best place (its win_record, a medal when 1-3).
std::vector<career_rewards::SavedGoal> saved_goals(script::Struct* goals)
{
    std::vector<career_rewards::SavedGoal> out;
    for (script::Component* goal = goals->step_to_entry(nullptr); goal; goal = goals->step_to_entry(goal)) {
        script::Struct* data = nullptr;
        if (!goals->read_sub_struct(goal->name, &data, 0) || !data) {
            continue;
        }
        career_rewards::SavedGoal saved;
        saved.id = goal->name;
        int beaten = 0;
        data->fetch_int_value(kHasBeaten, &beaten, 0);
        saved.beaten = beaten != 0;
        int place = 0;
        if (data->has_entry_named(kGotBronze) && data->fetch_int_value(kWinRecord, &place, 0)) {
            saved.medal = career_rewards::is_medal(place) ? place : career_rewards::kNoMedal;
        }
        out.push_back(saved);
    }
    return out;
}

// (round C4CASH) What a goal pays in the career's cash: its entry's goal_cash table (goal id -> amount); 0 for a goal
// not in it, and for a career without cash.
int goal_cash(uint32_t career, uint32_t goal)
{
    script::Struct* entry = career_entry(career);
    script::Struct* table = nullptr;
    int amount = 0;
    if (entry && entry->read_sub_struct(kGoalCash, &table, 0) && table) {
        table->fetch_int_value(goal, &amount, 0);
    }
    return amount;
}

// (round PERSKATER) What a file keeps per skater besides the live part: whose the live part is (0: a file from before -
// the skater chosen in it), the other skaters' parts, the stat points given to all, the skater marks.
struct SavedSkaters {
    uint32_t skater = 0;
    std::map<uint32_t, SkaterCareer> others;
    int points_to_all_given = 0;
    script::StructPtr marks = script::make_struct();
    script::StructPtr extras = script::make_struct(); // (round CAREERUI)
    script::StructPtr story = script::make_struct();  // (round T1STORY: the file's story, when has_story)
    bool has_story = false;
    int version = 0; // (the file's - 0: no file read, a new career)
};

// The career's progress read from its file (an empty one when there is none or it can't be read).
Progress read_file(uint32_t career, script::Struct* flags, SavedSkaters* saved)
{
    Progress progress;
    flags->get_clear();
    *saved = SavedSkaters{};
    std::string text;
    if (!fs::read_text(file_of(career), &text) || text.empty()) {
        get_log("ported career %08x: no save - a new career", career);
        return progress;
    }
    const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(text.data()), text.size());
    if (!script::struct_buffer_readable(bytes, script::BufferSource::kSaveFile)) {
        get_log("ported career %08x: %s can't be read - a new career", career, file_of(career).c_str());
        return progress;
    }
    const script::StructPtr file = script::make_struct();
    script::decode_from_bytes(file.get(), bytes.data(), bytes.size(), script::BufferSource::kSaveFile);
    int version = 0;
    uint32_t saved_career = 0;
    file->fetch_int_value(kVersion, &version, 0);
    file->read_hash_value(kCareer, &saved_career, 0);
    if (version < kFirstReadVersion || version > kFileVersion || saved_career != career) {
        get_log("ported career %08x: %s is another version or career - a new career", career,
                file_of(career).c_str());
        return progress;
    }
    saved->version = version;
    script::Struct* goals = nullptr;
    if (file->read_sub_struct(kGoals, &goals, 0)) {
        progress.goals->append_structure_if_any(goals);
    }
    // (round T1STORY: the goal manager's parameters as the goals kept them - GoalManagerParams' difficulty_levels, which
    // GoalManager::level_unload writes - and the sponsor and team)
    {
        static const uint32_t kGoalManagerParams = name_hash("GoalManagerParams");
        static const uint32_t kDifficultyLevels = name_hash("difficulty_levels");
        script::Struct* own = nullptr;
        script::Struct* levels = nullptr;
        if (progress.goals->read_sub_struct(kGoalManagerParams, &own, 0) && own != nullptr &&
            own->read_sub_struct(kDifficultyLevels, &levels, 0) && levels != nullptr) {
            progress.manager_args->append_structure_if_any(levels);
        }
        file->read_hash_value(kSponsorKey, &progress.sponsor, 0);
        script::Struct* team = nullptr;
        if (file->read_sub_struct(kTeamKey, &team, 0) && team != nullptr) {
            progress.team->append_structure_if_any(team);
        }
        script::Struct* story = nullptr;
        if (file->read_sub_struct(kStoryKey, &story, 0) && story != nullptr) {
            saved->story->append_structure_if_any(story);
            saved->has_story = true;
        }
    }
    file->fetch_int_value(kPoints, &progress.points, 0);
    file->fetch_int_value(kTotalPoints, &progress.total_points, 0);
    file->fetch_int_value(kBeaten, &progress.beaten, 0);
    int pro = 0;
    file->fetch_int_value(kPro, &pro, 0);
    progress.pro = pro != 0;
    script::Struct* saved_flags = nullptr;
    if (file->read_sub_struct(kFlags, &saved_flags, 0)) {
        flags->append_structure_if_any(saved_flags);
        fold_bit_flags(career, flags); // (round T1FLAGS3)
    }
    // (none in a version 1 file, or for a career without stats of its own: begin() gives it its starting ones)
    script::Struct* stats = nullptr;
    if (file->read_sub_struct(kStats, &stats, 0) && stats) {
        progress.stats->append_structure_if_any(stats);
    }
    script::Struct* profile = nullptr; // (none in a file from before round CAREERPROFILE: a new one is made)
    if (file->read_sub_struct(kProfile, &profile, 0) && profile) {
        progress.profile->append_structure_if_any(profile);
    }
    script::Struct* rules_on = nullptr; // (round CAREERRULES - version 6)
    if (version >= 6 && file->read_sub_struct(kRulesKey, &rules_on, 0) && rules_on) {
        progress.rules->append_structure_if_any(rules_on);
    }
    int to_set = 0;
    file->fetch_int_value(kStatsToSet, &to_set, 0);
    progress.stats_to_set = to_set != 0;
    script::Struct* tricks = nullptr; // (a version 4 file's key bindings - none before round GOALTRICKS 2)
    if (version < 5 && file->read_sub_struct(kTricks, &tricks, 0) && tricks) {
        progress.old_bindings->append_structure_if_any(tricks);
    }
    script::Struct* rewarded = nullptr;
    if (version >= 3 && file->read_sub_struct(kRewarded, &rewarded, 0) && rewarded) {
        for (script::Component* goal = rewarded->step_to_entry(nullptr); goal; goal = rewarded->step_to_entry(goal)) {
            int medal = 0;
            rewarded->fetch_int_value(goal->name, &medal, 0);
            progress.rewards.put(goal->name, medal);
        }
    } else {
        progress.rewards = career_rewards::from_saved_goals(saved_goals(progress.goals.get()));
        get_log("ported career %08x: a file without its reward record - its %zu beaten goals count as rewarded", career,
                progress.rewards.goals().size());
    }
    if (version >= 4) {
        file->fetch_int_value(kCashKey, &progress.cash, 0);
    } else {
        // (a file from before the career had cash: what its rewarded goals paid, paid now - once, the file then written
        // as version 4)
        for (const auto& [goal, medal] : progress.rewards.goals()) {
            progress.cash += goal_cash(career, goal);
        }
        if (progress.cash != 0) {
            get_log("ported career %08x: a version %d file - its %zu rewarded goals pay $%d now", career, version,
                    progress.rewards.goals().size(), progress.cash);
        }
    }
    if (version >= 7) {
        file->read_hash_value(kSkaterKey, &saved->skater, 0);
        script::Struct* others = nullptr;
        if (file->read_sub_struct(kSkatersKey, &others, 0) && others) {
            for (script::Component* one = others->step_to_entry(nullptr); one; one = others->step_to_entry(one)) {
                script::Struct* record = nullptr;
                if (one->name != 0U && others->read_sub_struct(one->name, &record, 0) && record) {
                    saved->others[one->name] = read_skater(record);
                }
            }
        }
        file->fetch_int_value(kPointsToAllKey, &saved->points_to_all_given, 0);
        script::Struct* marks = nullptr;
        if (file->read_sub_struct(kMarksKey, &marks, 0) && marks) {
            saved->marks->append_structure_if_any(marks);
        }
    }
    script::Struct* extras = nullptr;
    if (file->read_sub_struct(kExtrasKey, &extras, 0) && extras) {
        saved->extras->append_structure_if_any(extras);
    } else if (progress.cash > 0) {
        // (a file from before the career kept what it earned: its money in hand, at least)
        saved->extras->put_int(checksums::Name{kCashEarnedKey}, progress.cash);
    }
    get_log("ported career %08x: loaded (version %d, %d goal points, %d goals beaten, %zu rewarded, $%d; skater %s, %zu "
            "other skaters)",
            career, version, progress.points, progress.beaten, progress.rewards.goals().size(), progress.cash,
            saved->skater != 0U ? script::find_checksum_name_or_unknown(saved->skater) : "(not named)",
            saved->others.size());
    return progress;
}

// (round GOALTRICKS 2, round CAREERSPRITES) The career's own screen pictures. A career's screens name their pictures
// (`texture=dialog_frame`); the game finds a picture by its name. While a career with pictures of its own runs, a picture
// the career has of that name - images\<the entry's `pictures`>\<name>, make_menu_level's copy of the source game's, every
// picture of its images folder (ported_career_hud.ts writeCareerPictures) - is the one a screen element draws, THUG2's
// own of that name (the dictionary's) only where the career has none: THPS4's speech box drew `dialog_frame` THUG2's
// silver, not its steel blue. One lookup for every screen element the career's scripts, THUG2's scripts the career
// still runs and the engine make (the picture elements' find_texture asks supply_career_picture first).
// The pictures are the career's own copies, loaded by file and kept outside the texture dictionary - the dictionary's
// texture of the same name stays as it is, for the game outside the career. Kept for as long as the same pictures
// folder is the career's (a screen's elements may still hold one when a career ends; the next career's folder, or
// none, replaces them when that screen is gone). PortedCareer_LoadTexture / PortedCareer_UnloadTexture are the source
// game's AddTextureToVram / RemoveTextureFromVram, stubs on its PC (the converter's thps4_pictures.ts): Load makes the
// career's picture ready, Unload does nothing.
struct CareerPicture {
    uint32_t key = 0;
    render::BitmapTexture* texture = nullptr;
};
struct CareerPictures {
    std::string folder;                        // the pictures folder the textures and names are of
    std::map<uint32_t, std::string> names;     // the checksum of each picture's name -> its file name
    std::vector<CareerPicture> loaded;         // the career's pictures loaded so far
};
CareerPictures& career_pictures()
{
    static core::NoDestroy<CareerPictures> pictures;
    return pictures.get();
}

const char* picture_param(script::Struct* params)
{
    const char* name = nullptr;
    if (!params->fetch_text(0U, &name, 0) || name == nullptr || *name == '\0') {
        return nullptr;
    }
    return name;
}

// The career's pictures folder (its entry's `pictures`), null when it has none.
const char* pictures_folder()
{
    static const uint32_t kPictures = name_hash("pictures");
    script::Struct* entry = career_entry(state().career);
    const char* folder = nullptr;
    if (entry == nullptr || !entry->fetch_text(kPictures, &folder, 0) || folder == nullptr || *folder == '\0') {
        return nullptr;
    }
    return folder;
}

// The pictures of `folder` made known: every overlay file images\<folder>\<name>.img.xbx by its name's checksum (read
// once; another folder drops what the last one loaded).
CareerPictures& pictures_of(const char* folder)
{
    CareerPictures& at = career_pictures();
    if (at.folder == folder) {
        return at;
    }
    render::TextureSet* dictionary = render::engine_parts().game_texture_dict();
    for (const CareerPicture& picture : at.loaded) {
        dictionary->destroy_texture(picture.texture); // (not unload_texture: the dictionary's entry of the name is THUG2's)
    }
    at.loaded.clear();
    at.folder = folder;
    at.names.clear();
    struct Names final : fs::FoundVisitor {
        std::map<uint32_t, std::string>* names = nullptr;
        bool found(const fs::Found& file) override
        {
            constexpr std::string_view kSuffix = ".img.xbx";
            std::string base = file.name;
            std::string lower = base;
            std::ranges::transform(lower, lower.begin(),
                                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (!file.folder && lower.size() > kSuffix.size() && lower.ends_with(kSuffix)) {
                base.resize(base.size() - kSuffix.size());
                names->emplace(name_hash(base.c_str()), base);
            }
            return true;
        }
    } visitor;
    visitor.names = &at.names;
    const std::string pattern =
        text::format("%s\\images\\%s\\*.img.xbx", frontend::data_overlay::get_folder().c_str(), folder);
    fs::disk().list(pattern.c_str(), visitor);
    get_log("ported career %08x: its screens' pictures by name - %zu in images\\%s", state().career, at.names.size(), folder);
    return at;
}

// The career's picture of the name with this checksum, loaded now (once): null when the career has none of that name.
void* supply_career_picture(uint32_t key)
{
    const char* folder = pictures_folder();
    if (folder == nullptr) {
        return nullptr;
    }
    CareerPictures& at = pictures_of(folder);
    const auto loaded = std::ranges::find(at.loaded, key, &CareerPicture::key);
    if (loaded != at.loaded.end()) {
        return loaded->texture;
    }
    const auto found = at.names.find(key);
    if (found == at.names.end()) {
        return nullptr;
    }
    render::TextureSet* dictionary = render::engine_parts().game_texture_dict();
    const std::string file = text::format("%s/%s", folder, found->second.c_str());
    render::BitmapTexture* texture = dictionary->load_texture_file(file.c_str(), 1U, 1U);
    if (texture != nullptr && render::texels_across(texture) == 0U) { // (no such file: the texture made empty)
        dictionary->destroy_texture(texture);
        texture = nullptr;
    }
    if (texture == nullptr) {
        get_log("ported career %08x: ERROR - no picture images\\%s - not loaded", state().career, file.c_str());
        return nullptr;
    }
    texture->pin_resident(false);
    at.loaded.push_back({.key = key, .texture = texture});
    return texture;
}

bool cfunc_load_picture(script::Struct* params, script::Context /*context*/)
{
    const char* name = picture_param(params);
    if (name == nullptr) {
        return false;
    }
    if (supply_career_picture(name_hash(name)) != nullptr) {
        return true;
    }
    if (render::engine_parts().game_texture_dict()->fetch_skin(name_hash(name)) != nullptr) {
        return true; // (a picture THUG2 has and the career's game hasn't: THUG2's, as the lookup finds it)
    }
    if (pictures_folder() == nullptr) {
        get_log("ported career %08x: ERROR - the career has no pictures of its own: %s not loaded", state().career, name);
    }
    return false;
}

// RemoveTextureFromVram: a stub on the source game's PC.
bool cfunc_unload_picture(script::Struct* /*params*/, script::Context /*context*/) { return true; }

// (round CAREERPROFILE) The career's own skater profile made the live one (career_profile.h; THUG2's put aside first -
// begin): every skater made new as the game makes them, the career's defaults over them (its entry's skater_profile: the skater chosen,
// the source game's key bindings), then what the career saved over that - its whole profile (version 5), or the key
// bindings a version 4 file kept - (round T4FIX) of its saved looks only those its Create-a-Skater set can build
// (career_profile::read_record). The skater is given it after the career's stats and physics are in place.
void put_career_profile(uint32_t career, const Progress& progress)
{
    career_profile::make_new();
    script::Struct* entry = career_entry(career);
    script::Struct* defaults = nullptr;
    int bound = 0;
    if (entry != nullptr && entry->read_sub_struct(kSkaterProfile, &defaults, 0) && defaults != nullptr) {
        bound = career_profile::apply_defaults(defaults);
    }
    int saved = 0;
    if (!progress.profile->is_vacant()) {
        saved = career_profile::read_record(progress.profile.get(), true);
    } else {
        career_profile::apply_bindings(progress.old_bindings.get());
    }
    // (round SPECIALS) only its game's tricks in its bindings - a saved profile's THUG2 tricks (a round GOALTRICKS file
    // took the THUG2 skater's) given the source game's default of their key / slot (the career's trick set is in use)
    const int kept = career_profile::keep_to_career_tricks(defaults);
    get_log("ported career %08x: its own skater profile in use (%s: %d skaters saved, %d given the career's bindings; "
            "%s chosen, profile %08x; %d binding(s) of tricks not its game's replaced), THUG2's put aside",
            career, saved > 0 ? "saved" : progress.old_bindings->is_vacant() ? "new" : "new, its saved bindings", saved,
            bound, script::find_checksum_name_or_unknown(career_profile::current_skater()),
            career_profile::current_fingerprint(), kept);
}

// --- (round PERSKATER) the skater's own part of the career ------------------------------------------------------------

bool shared_flag(uint32_t flag)
{
    const std::vector<uint32_t>& shared = state().per.shared_flags;
    return std::ranges::find(shared, flag) != shared.end();
}

// `stats` (a skater's, in THUG2's set when `thug2_set`, else the career's own) made the live skater's: put in the set
// they are in, then moved to the set the career's rules use now (convert_stats: no point made or lost) when it differs.
void put_skater_stats(script::Struct* stats, bool thug2_set)
{
    State& s = state();
    const bool thug2_now = rules::on(rules::thug2_physics());
    if (thug2_set == thug2_now) {
        put_stats(stats, s.stats);
        return;
    }
    const std::vector<uint32_t> now_names = s.stats;
    const std::array<uint32_t, kStatSlots> now_at = s.stat_at;
    if (thug2_set) {
        s.stats = kThug2Stats;
        for (size_t i = 0; i < kThug2Stats.size(); ++i) {
            core::at(s.stat_at, i) = core::at(kThug2Stats, i);
        }
    } else {
        s.stats = s.own_names;
        s.stat_at = s.own_at;
    }
    put_stats(stats, s.stats);
    if (convert_stats(now_names, now_at) > 0) {
        s.stats_to_set = true;
    }
}

// The live skater's own part put aside under its name (the level's goals' states taken first).
void stash_skater()
{
    State& s = state();
    if (s.skater == 0U) {
        return;
    }
    SkaterCareer record;
    if (s.per.progress) {
        goals::get_objective_board()->level_unload();
        take(&record.progress);
        record.rewards = s.rewards;
        record.cash = s.cash;
        std::vector<uint32_t> own;
        for (script::Component* flag = s.flags->step_to_entry(nullptr); flag; flag = s.flags->step_to_entry(flag)) {
            if (flag->name != 0U && !shared_flag(flag->name)) {
                own.push_back(flag->name);
            }
        }
        for (const uint32_t flag : own) {
            int value = 0;
            s.flags->fetch_int_value(flag, &value, 0);
            record.flags->put_int(checksums::Name{flag}, value);
            s.flags->erase_module(flag);
        }
    }
    if (s.per.stats && s.own_stats) {
        take_stats(record.progress.stats.get(), s.stats);
        record.progress.stats_to_set = s.stats_to_set;
        record.thug2_stats = rules::on(rules::thug2_physics());
    }
    s.skaters[s.skater] = std::move(record);
}

// Skater `skater`'s own part made the live one - the one put aside for it, or a new skater's: no progress, its own
// starting stats with every stat point given to all skaters so far.
void unstash_skater(uint32_t skater)
{
    State& s = state();
    const auto found = s.skaters.find(skater);
    const bool known = found != s.skaters.end();
    SkaterCareer record;
    if (known) {
        record = std::move(found->second);
        s.skaters.erase(found);
    }
    s.skater = skater;
    if (s.per.progress) {
        put(record.progress);
        s.rewards = record.rewards;
        s.cash = record.cash;
        s.flags->append_structure_if_any(record.flags.get());
    }
    if (s.per.stats && s.own_stats) {
        const script::StructPtr stats = script::make_struct();
        bool thug2_set = record.thug2_stats;
        if (known && !record.progress.stats->is_vacant()) {
            stats->append_structure_if_any(record.progress.stats.get());
            s.stats_to_set = record.progress.stats_to_set;
        } else {
            skater_start_stats(s.career, skater, stats.get());
            int points = 0;
            stats->fetch_int_value(kPointsAvailable, &points, 0);
            stats->put_int(checksums::Name{kPointsAvailable}, points + (s.per.points_to_all ? s.points_to_all_given : 0));
            s.stats_to_set = false;
            thug2_set = false; // (a start is in the career's own set)
        }
        put_skater_stats(stats.get(), thug2_set);
    }
    std::string stats_now;
    if (s.own_stats) {
        const script::StructPtr now = script::make_struct();
        take_stats(now.get(), s.stats);
        stats_now = "; stats " + stats_text(now.get(), s.stats);
    }
    const std::string name = script::find_checksum_name_or_unknown(skater);
    get_log("ported career %08x: %s's own career in use (%s%s)", s.career, name.c_str(), known ? "kept" : "new",
            stats_now.c_str());
}

bool keeps_per_skater()
{
    const State& s = state();
    return s.per.progress || (s.per.stats && s.own_stats);
}

// The career's live part made the skater chosen's, when another skater is chosen (SelectCurrentSkater - skater_chosen):
// the last skater's put aside, the chosen one's put in its place. A career with per-skater progress drops the level's
// goals (they are the last skater's; the level's next load makes them for this one); every career's goal tiers are
// opened again for the skater (a tier of a skater's own goals - THPS4's pro challenges).
void follow_skater()
{
    State& s = state();
    const uint32_t now = career_profile::current_skater();
    if (s.career == 0U || !keeps_per_skater() || now == 0U || now == s.skater) {
        return;
    }
    const uint32_t was = s.skater;
    stash_skater();
    goals::GoalManager* manager = goals::get_objective_board();
    const int loaded = manager->goals().num();
    if (s.per.progress && loaded > 0) {
        manager->disengage_every_objective(false);
        manager->wipe_objectives();
        get_log("ported career %08x: the level's %d goals dropped - %s's are made at the level's next load", s.career,
                loaded, script::find_checksum_name_or_unknown(now));
    }
    unstash_skater(now);
    open_goal_tiers(false);
    const std::string now_name = script::find_checksum_name_or_unknown(now);
    const std::string was_name = was != 0U ? script::find_checksum_name_or_unknown(was) : "no skater";
    get_log("ported career %08x: skater %s chosen - %s's career put aside", s.career, now_name.c_str(), was_name.c_str());
    modules::career_hud::refresh();
    write_file();
}

// (round B17FIX) A file from before careers were kept per skater: its stats were made from the career's one start (its
// entry's `stats` - every skater started there) and the points spent on it since. Per skater, a skater starts from its
// own (skater_start_stats - THPS3's pros their roster stats, as THPS3 started each skater's career): the skater it
// becomes is put on its own start with the old file's spending on top - each stat's change from the old start added to
// the skater's own -, a raise past the stats' top (Edit Stats' 10 bars) given back as stat points, so nothing earned
// is lost. (The old start was the same for every skater: Hawk's Edit Stats showed THPS3's 5s on a migrated file where
// the select screen showed his own 7s and 8s.)
void rebase_old_stats(uint32_t skater)
{
    State& s = state();
    if (!s.per.stats || !s.own_stats || s.stats != s.own_names) {
        return; // (stats not per skater, or not in the career's own set now - left as the file had them)
    }
    const script::StructPtr now = script::make_struct();
    take_stats(now.get(), s.stats);
    const script::StructPtr old_start = script::make_struct();
    const script::StructPtr own = script::make_struct();
    if (!start_stats(s.career, old_start.get()) || !skater_start_stats(s.career, skater, own.get())) {
        return;
    }
    constexpr int kStatTop = 10; // (Edit Stats' bars)
    int points = 0;
    int old_points = 0;
    int own_points = 0;
    now->fetch_int_value(kPointsAvailable, &points, 0);
    old_start->fetch_int_value(kPointsAvailable, &old_points, 0);
    own->fetch_int_value(kPointsAvailable, &own_points, 0);
    points += own_points - old_points; // (the start's points: the skater's own instead of the old start's)
    const script::StructPtr stats = script::make_struct();
    for (const uint32_t stat : s.stats) {
        int had = 0;
        int started = 0;
        int value = 0;
        if (!now->fetch_int_value(stat, &had, 0)) {
            continue;
        }
        if (!own->fetch_int_value(stat, &value, 0)) {
            value = had;
        } else if (old_start->fetch_int_value(stat, &started, 0)) {
            value += had - started;
        }
        if (value > kStatTop) {
            points += value - kStatTop;
            value = kStatTop;
        }
        stats->put_int(checksums::Name{stat}, value);
    }
    stats->put_int(checksums::Name{kPointsAvailable}, std::max(points, 0));
    put_skater_stats(stats.get(), false);
    s.stats_to_set = false;
    get_log("ported career %08x: %s's own start stats with the old file's spending on them (%s)", s.career,
            std::string(script::find_checksum_name_or_unknown(skater)).c_str(), stats_text(stats.get(), s.stats).c_str());
}

// The career's live part given its skater as the career begins (its profile in place): a new career's is the skater
// chosen's own start; a file's is the skater it names (the skater chosen then, unless the profile names another - that
// one's part put in); a file from before careers were kept per skater (version 6 and older) is the skater chosen in it -
// its profile's `current`, the skater it was last saved with: its progress becomes that skater's, nothing is lost.
void begin_skater(const SavedSkaters& saved)
{
    State& s = state();
    const uint32_t chosen = career_profile::current_skater();
    if (!keeps_per_skater() || chosen == 0U) {
        return;
    }
    if (saved.version == 0) {
        unstash_skater(chosen);
        return;
    }
    if (saved.skater == 0U) {
        s.skater = chosen;
        const std::string name = script::find_checksum_name_or_unknown(chosen);
        get_log("ported career %08x: a file from before careers were kept per skater (version %d) - its progress is %s's, "
                "the skater chosen in it",
                s.career, saved.version, name.c_str());
        rebase_old_stats(chosen);
        return;
    }
    s.skater = saved.skater;
    follow_skater();
}

void end_active()
{
    State& s = state();
    if (s.career == 0U) {
        return;
    }
    if (!s.skater_only) {
        write_file();
    }
    s.skater_only = false;
    s.source_levels = false;
    s.replayed = false;
    get_log("ported career %08x: ended - THUG2's progress back", s.career);
    story::end(); // (round T1STORY)
    const uint32_t ended = s.career;
    s.career = 0;
    s.flags->get_clear();
    s.rewards.clear();
    s.cash = 0;
    s.per = PerSkater{}; // (round PERSKATER)
    s.skater = 0;
    s.skaters.clear();
    s.points_to_all_given = 0;
    s.marks->get_clear();
    s.extras->get_clear();
    // (the level's goals are the career's: dropped as the level change's Cleanup drops them - 0x0059FE50 -, so a later
    // GoalManager_LevelUnload - skutils' change_level after the game mode changed - can't write their states into
    // THUG2's)
    goals::get_objective_board()->disengage_every_objective(false);
    goals::get_objective_board()->wipe_objectives();
    put(s.thug2);
    s.thug2.goals->get_clear();
    if (s.own_stats) {
        put_stats(s.thug2.stats.get(), kThug2Stats);
        // (the career's stats THUG2 hasn't - THPS3's and THPS4's hangtime - out of THUG2's career info again)
        objects::RiderStoryProgress* info = modules::Skate::sole()->career().get();
        for (const uint32_t stat : s.stats) {
            if (std::find(kThug2Stats.begin(), kThug2Stats.end(), stat) == kThug2Stats.end()) {
                info->remove_info(stat);
            }
        }
        get_log("ported career: THUG2's stats back (%s)", stats_text(s.thug2.stats.get(), kThug2Stats).c_str());
    }
    s.own_stats = false;
    s.stats.clear();
    s.stat_at.fill(0U);
    s.own_names.clear();
    s.own_at.fill(0U);
    s.stats_to_set = false;
    rules::clear(); // (round CAREERRULES: none of its rules outside it)
    skater::career_physics::use(nullptr, ended);
    s.thug2.stats->get_clear();
    // (round CAREERPROFILE) THUG2's skater profile back - every skater, the one chosen, the graphic's layers - in place of
    // the career's (written into its file above)
    career_profile::drop_career_roster(); // (round CAREERCAS: THUG2's roster back first - the record names its skaters)
    const int skaters = career_profile::read_record(s.thug2.profile.get());
    s.thug2.profile->get_clear();
    get_log("ported career: THUG2's skater profile back (%d skaters, %s chosen, profile %08x)", skaters,
            script::find_checksum_name_or_unknown(career_profile::current_skater()), career_profile::current_fingerprint());
    audio::use_soundtrack(0, nullptr); // (THUG2's music back)
    audio::prefer_stream_packs({}); // (round T1VOICE: THUG2's streams first again)
    render::clear_font_aliases(); // (round T1GAP5: THUG2's fonts again)
    media::set_movie_source({}); // (round BATCH8: THUG2's movies back)
    render::use_meta_button_map(nullptr); // (round T4GOALS3: THUG2's button tags back)
    drop_career_moves(); // (round CAREERMOVES: THUG2's moves and tricks back - after its key bindings, which name them)
    career_profile::refresh_skater(); // (the skater in THUG2's looks, stats and bindings again)
    modules::career_hud::refresh(); // (round CAREERHUD: THUG2's HUD data back)
}

uint32_t career_param(script::Struct* params)
{
    uint32_t career = 0;
    params->read_hash_value(kCareer, &career, 0);
    return career;
}
uint32_t flag_param(script::Struct* params)
{
    uint32_t flag = 0;
    params->read_hash_value(kFlag, &flag, 0);
    return bit_flag(state().career, flag); // (round T1FLAGS3: its bit's name)
}

} // namespace

uint32_t active_career() { return state().career; }

bool is_front_end_level(uint32_t load)
{
    static const uint32_t kFrontEnd = name_hash("front_end");
    script::Array* careers = script::fetch_list(kCareers);
    for (uint32_t i = 0; careers && load != 0U && i < careers->extent(); ++i) {
        script::Struct* entry = careers->struct_at(i);
        uint32_t front_end = 0;
        if (entry && entry->read_hash_value(kFrontEnd, &front_end, 0) && front_end == load) {
            return true;
        }
    }
    return false;
}

bool is_career_front_end(uint32_t load)
{
    static const uint32_t kLevels = name_hash("levels");
    static const uint32_t kStory = name_hash("story");
    static const uint32_t kNewStory = name_hash("new_story");
    static const uint32_t kLoadScript = name_hash("load_script");
    static const uint32_t kFrontEndLevel = name_hash("frontend_level");
    script::Struct* entry = active_entry();
    if (entry == nullptr || load == 0U) {
        return false;
    }
    // (the career's levels, and its new story's start levels - THUG1's CAS room is one: story.new_story.levels)
    const auto listed = [&](script::Struct* holder) {
        script::Array* levels = nullptr;
        if (holder == nullptr || !holder->fetch_list(kLevels, &levels, 0) || levels == nullptr) {
            return false;
        }
        for (uint32_t i = 0; i < levels->extent(); ++i) {
            script::Struct* level = levels->struct_at(i);
            uint32_t level_load = 0;
            int front_end = 0;
            if (level != nullptr && level->read_hash_value(kLoadScript, &level_load, 0) && level_load == load) {
                return level->fetch_int_value(kFrontEndLevel, &front_end, 0) && front_end != 0;
            }
        }
        return false;
    };
    script::Struct* story = nullptr;
    script::Struct* new_story = nullptr;
    if (entry->read_sub_struct(kStory, &story, 0) && story != nullptr) {
        story->read_sub_struct(kNewStory, &new_story, 0);
    }
    return listed(entry) || listed(new_story);
}

Thug2ProfileInPlace::Thug2ProfileInPlace()
{
    State& s = state();
    if (s.career == 0U) {
        return;
    }
    career_ = script::make_struct();
    career_profile::write_record(career_.get());
    career_profile::thug2_roster_in_place(true); // (round CAREERCAS: THUG2's skaters, when the career has its own)
    career_profile::read_record(s.thug2.profile.get());
    get_log("ported career %08x: THUG2's skater profile in place for THUG2's save", s.career);
}

Thug2ProfileInPlace::~Thug2ProfileInPlace()
{
    if (career_) {
        career_profile::thug2_roster_in_place(false);
        career_profile::read_record(career_.get());
    }
}

void thug2_save_loading() { end_active(); }

// (round T3TUT2: flags changed from outside a career - cfunc_set_flag's comment)
namespace {
std::map<uint32_t, script::StructPtr>& outside_flags();
uint32_t outside_career(script::Struct* params); // (round TWINTH29: cfunc_goals_won_more_than)
} // namespace
void flush_outside_flags(uint32_t career);
void flush_all_outside_flags();

void game_quitting()
{
    flush_all_outside_flags(); // (round T3TUT2)
    if (state().career != 0U) {
        write_file();
    }
}

script::Struct* active_entry() { return state().career != 0U ? career_entry(state().career) : nullptr; }

bool goal_clock_shows_time_limit()
{
    static const uint32_t kGoalClock = name_hash("goal_clock");
    static const uint32_t kTimeLimit = name_hash("time_limit");
    script::Struct* entry = active_entry();
    uint32_t rule = 0;
    return entry != nullptr && entry->read_hash_value(kGoalClock, &rule, 0) && rule == kTimeLimit;
}

uint32_t shown_career()
{
    const State& s = state();
    return s.career != 0U ? s.career : s.shown;
}

script::Struct* shown_entry() { return entry_of(shown_career()); }

bool cfunc_show_menu(script::Struct* params, script::Context /*context*/)
{
    State& s = state();
    const uint32_t career = career_param(params);
    if (career != s.shown) {
        get_log("ported career: %s", career != 0U ? "its menu is up (its screens' look)" : "its menu is gone");
    }
    s.shown = career;
    return true;
}

namespace {

const uint32_t kTriggerObjId = name_hash("trigger_obj_id");

// NOT ORIGINAL (round GOALOUTRO): a ported career's ambient speech only in free play. THPS3's and THPS4's level scripts
// play their people's and animals' lines (Obj_PlayStream: SF's seal heckler's random lines, Hawaii's mob guy, London's
// coppers...) without regard to the goals - THPS4 had two voice channels, its goal givers' lines then often the only
// ones heard; ours has three, and the level's chatter talked over every goal's intro, its run and its success.
// (round GOALFLOW) Who may speak during a goal is the goal's cast: its giver (trigger_obj_id, whose speech is the
// goal's - goal_play_stream) and the objects its own scripts create, command or name (goal_cast: the converter's list
// for each goal - the nodes named by the scripts the goal's registration names, and by the scripts they call - so
// SF's seals and shark, the Zoo's gorilla, Hawaii's mob guy, London's Stompy talk in their goals). The goals whose cast
// counts: the running ones (operative); while none runs but the goal flow is held (GoalManager_SetCanStartGoal 0 - an
// offer's speech box, the success camera animation and speech after a win), the last goal's and every giver (the one
// whose goal is being offered). A goal without a giver - THPS3's, a two-minute run's - holds nobody's speech: the
// level's people talk through its runs as they did in THPS3. THUG2's own career is left as it was.
struct CastCheck {
    bool gated = false;  // a goal with a giver decides
    bool in_cast = false; // the object is in its cast
};
void check_cast(goals::Objective* goal, uint32_t object, CastCheck* check)
{
    static const uint32_t kGoalCast = name_hash("goal_cast");
    script::Struct* args = goal->fetch_args();
    uint32_t trigger = 0;
    if (!args->read_hash_value(kTriggerObjId, &trigger, 0) || trigger == 0U) {
        return;
    }
    check->gated = true;
    if (trigger == object) {
        check->in_cast = true;
        return;
    }
    script::Array* cast = nullptr;
    if (args->fetch_list(kGoalCast, &cast, 0) && cast != nullptr) {
        for (uint32_t i = 0; i < cast->extent(); ++i) {
            if (cast->fetch_part(i) == object) {
                check->in_cast = true;
                return;
            }
        }
    }
}
bool ambient_stream_allowed(uint32_t object)
{
    if (state().career == 0U) {
        return true;
    }
    goals::GoalManager* manager = goals::get_objective_board();
    CastCheck check;
    bool running = false;
    for (int i = 0; i < manager->goals().num(); ++i) {
        goals::Objective* goal = manager->goals().get_by_index(i);
        if (goal->is_operative()) {
            running = true;
            check_cast(goal, object, &check);
        }
    }
    if (!running && !manager->start_allowed()) {
        if (goals::Objective* last = manager->get_goal(manager->previous_objective(), 0)) {
            check_cast(last, object, &check);
        }
        for (int i = 0; i < manager->goals().num(); ++i) {
            uint32_t trigger = 0;
            if (manager->goals().get_by_index(i)->fetch_args()->read_hash_value(kTriggerObjId, &trigger, 0) &&
                trigger == object) {
                check.in_cast = true;
            }
        }
    }
    return !check.gated || check.in_cast;
}

// (round GOALFLOW) The 3D models floating over a goal's giver (its arrow: THPS4's goal_add_ped_arrow, an Element3D
// whose ParentParams name the giver) are shown only while that goal may be offered (goal_offer_held).
bool anchored_model_shown(uint32_t object)
{
    if (state().career == 0U || object == 0U) {
        return true;
    }
    goals::GoalManager* manager = goals::get_objective_board();
    for (int i = 0; i < manager->goals().num(); ++i) {
        goals::Objective* goal = manager->goals().get_by_index(i);
        uint32_t trigger = 0;
        if (goal->fetch_args()->read_hash_value(kTriggerObjId, &trigger, 0) && trigger == object &&
            goal_offer_held(goal->get_objective_key())) {
            return false;
        }
    }
    return true;
}

} // namespace

// (round C4RACE) The goal scripts the engine starts by name - the race's next waypoint, the horse's next spot, the
// counter's update... - as the active career brings them: its entry's script_prefix + the name, when that script exists.
uint32_t hook_script(const char* name, uint32_t original)
{
    static const uint32_t kScriptPrefix = name_hash("script_prefix");
    const uint32_t career = state().career;
    script::Struct* entry = career != 0U ? career_entry(career) : nullptr;
    const char* prefix = nullptr;
    if (entry == nullptr || !entry->fetch_text(kScriptPrefix, &prefix, 0) || prefix == nullptr || prefix[0] == '\0') {
        return original;
    }
    const uint32_t brought = name_hash((std::string(prefix) + name).c_str());
    return script::script_exists(brought) ? brought : original;
}

uint32_t unprefixed_source_name(uint32_t script)
{
    static const uint32_t kScriptPrefix = name_hash("script_prefix");
    const uint32_t career = state().career;
    script::Struct* entry = career != 0U ? career_entry(career) : nullptr;
    const char* prefix = nullptr;
    if (entry == nullptr || !entry->fetch_text(kScriptPrefix, &prefix, 0) || prefix == nullptr || prefix[0] == '\0') {
        return 0U;
    }
    const char* name = script::look_up_hash_name(script);
    const std::size_t length = std::strlen(prefix);
    if (name == nullptr || std::strlen(name) <= length || std::strncmp(name, prefix, length) != 0) {
        return 0U;
    }
    return name_hash(name + length);
}

script::Struct* thug2_goal_data()
{
    State& s = state();
    return s.career != 0U ? s.thug2.goals.get() : goals::get_objective_board()->goal_data();
}

script::StructPtr thug2_career_info(script::Struct* info)
{
    State& s = state();
    if (s.career == 0U || !s.own_stats) {
        return nullptr;
    }
    script::StructPtr copy = script::make_struct();
    copy->append_structure_if_any(info);
    // (the career's own stats THUG2 hasn't - hangtime - left out of THUG2's save)
    for (const uint32_t stat : s.stats) {
        copy->erase_module(stat);
    }
    std::vector<uint32_t> all = kThug2Stats;
    all.push_back(kPointsAvailable);
    for (const uint32_t stat : all) {
        int value = 0;
        if (s.thug2.stats->fetch_int_value(stat, &value, 0)) {
            copy->put_int(checksums::Name{stat}, value);
        }
    }
    return copy;
}

uint32_t stat_at(int index)
{
    const State& s = state();
    if (index < 0 || index >= kStatSlots) {
        return 0U;
    }
    if (s.career == 0U || !s.own_stats) {
        return core::at(kThug2Stats, static_cast<size_t>(index));
    }
    return core::at(s.stat_at, static_cast<size_t>(index));
}

bool reward_given(uint32_t goal_id)
{
    const State& s = state();
    return s.career != 0U && s.rewards.given(goal_id);
}

bool ever_won(uint32_t goal_id)
{
    const State& s = state();
    const bool beaten = static_cast<uint8_t>(goals::get_objective_board()->has_beaten_goal(goal_id)) != 0;
    return s.career != 0U && career_rewards::ever_won(s.rewards, goal_id, beaten);
}

// --- the goal tiers (rounds PROGOALS, PERSKATER) ----------------------------------------------------------------------

namespace {

const uint32_t kGoalTiers = name_hash("goal_tiers");
const uint32_t kSpendable = name_hash("spendable");
const uint32_t kTier = name_hash("tier");
const uint32_t kOpenFlag = name_hash("open_flag");
const uint32_t kSkaterParam = name_hash("skater_param");
const uint32_t kSkaterNames = name_hash("skater_names");

// The active career's tiers after the main one (its entry's goal_tiers), null when it has none.
script::Array* active_goal_tiers()
{
    const State& s = state();
    script::Struct* entry = s.career != 0U ? career_entry(s.career) : nullptr;
    script::Array* tiers = nullptr;
    if (entry == nullptr || !entry->fetch_list(kGoalTiers, &tiers, 0) || tiers == nullptr) {
        return nullptr;
    }
    return tiers;
}

// Tier `tier`'s entry (1: the first after the main tier), null for the main tier or none.
script::Struct* tier_entry(int tier)
{
    script::Array* tiers = active_goal_tiers();
    if (tiers == nullptr || tier < 1 || static_cast<uint32_t>(tier) > tiers->extent()) {
        return nullptr;
    }
    return tiers->struct_at(static_cast<uint32_t>(tier - 1));
}

// (round B17FIX) The goals of a skater-own tier (one with skater_param - THPS4's pro challenges) in a level's entry
// (`tier_goals`, a list per tier): each is one skater's own, so a skater's count of the career's goals has its own one of
// them, not every skater's. skater_own_tiers: how many such tiers the career has - a skater's own goal in each (THPS4:
// one pro challenge a skater - its game progress lists each skater's Complete / Not Finished; TOTAL GOALS n / 190 is its
// nine levels' num_goals of 21 and the skater's one challenge - game_progress_menu.qb, gamemenu.qb).
std::vector<uint32_t> skater_own_goals(script::Struct* level)
{
    static const uint32_t kTierGoals = name_hash("tier_goals");
    std::vector<uint32_t> out;
    script::Array* tier_goals = nullptr;
    if (level == nullptr || !level->fetch_list(kTierGoals, &tier_goals, 0) || tier_goals == nullptr) {
        return out;
    }
    for (uint32_t k = 0; k < tier_goals->extent(); ++k) {
        script::Struct* tier = tier_entry(static_cast<int>(k) + 1);
        script::Struct* listed = tier_goals->struct_at(k);
        script::Array* ids = nullptr;
        if (tier == nullptr || !tier->has_entry_named(kSkaterParam) || listed == nullptr ||
            !listed->fetch_list(kGoals, &ids, 0) || ids == nullptr) {
            continue;
        }
        for (uint32_t i = 0; i < ids->extent(); ++i) {
            out.push_back(ids->fetch_part(i));
        }
    }
    return out;
}
int skater_own_tiers()
{
    script::Array* tiers = active_goal_tiers();
    int count = 0;
    for (uint32_t k = 0; tiers != nullptr && k < tiers->extent(); ++k) {
        script::Struct* tier = tiers->struct_at(k);
        count += tier != nullptr && tier->has_entry_named(kSkaterParam) ? 1 : 0;
    }
    return count;
}

// Whether a goal of tier `tier` gives spendable points (the main tier always; a later one when its entry says so).
bool tier_spendable(int tier)
{
    script::Struct* entry = tier_entry(tier);
    int spendable = 1;
    if (entry != nullptr) {
        entry->fetch_int_value(kSpendable, &spendable, 0);
    }
    return spendable != 0;
}

// Whether tier `tier` is open: the career's flag its entry names (open_flag) is set.
bool tier_open(int tier)
{
    script::Struct* entry = tier_entry(tier);
    uint32_t flag = 0;
    int value = 0;
    return entry != nullptr && entry->read_hash_value(kOpenFlag, &flag, 0) && flag != 0U &&
           state().flags->fetch_int_value(flag, &value, 0) && value != 0;
}

// Whether a goal of tier `tier` (its registration `params`) is the skater chosen's own: a tier without skater_param has
// no owner (every goal of it is); else the goal's parameter of that name (THPS4's pro_challenge_pro_name "Bam") looked up
// in the global struct skater_names names (THPS4's goal_pro_last_name_checksums: bam = Margera) is the skater chosen's
// name - THPS4's UnlockProSpecificChallenges 0x004F1E70 and its level load 0x004EBD40 compare the same.
bool own_goal(int tier, script::Struct* params)
{
    script::Struct* entry = tier_entry(tier);
    uint32_t param = 0;
    if (entry == nullptr || !entry->read_hash_value(kSkaterParam, &param, 0) || param == 0U) {
        return true;
    }
    const char* text = nullptr;
    uint32_t key = 0;
    if (params->fetch_text(param, &text, 0) && text != nullptr) {
        key = name_hash(text);
    } else if (!params->read_hash_value(param, &key, 0)) {
        return true; // (a goal of the tier without an owner)
    }
    uint32_t table = 0;
    uint32_t skater = key;
    script::Struct* names = nullptr;
    if (entry->read_hash_value(kSkaterNames, &table, 0) && table != 0U) {
        names = script::read_sub_struct(table);
    }
    if (names != nullptr) {
        names->read_hash_value(key, &skater, 0);
    }
    return skater == career_profile::current_skater();
}

} // namespace

int goal_tier(script::Struct* goal_params)
{
    script::Array* tiers = goal_params != nullptr ? active_goal_tiers() : nullptr;
    for (uint32_t i = 0; tiers != nullptr && i < tiers->extent(); ++i) {
        script::Struct* tier = tiers->struct_at(i);
        uint32_t flag = 0;
        if (tier != nullptr && tier->read_hash_value(kFlag, &flag, 0) && flag != 0U &&
            goal_params->has_bare_flag(flag)) {
            return static_cast<int>(i) + 1;
        }
    }
    return 0;
}

void open_goal_tiers(bool initialize)
{
    script::Array* tiers = active_goal_tiers();
    if (tiers == nullptr || tiers->extent() == 0U) {
        return;
    }
    // (a goal of a tier: won - by anyone: THPS4 opened a won pro challenge for every skater -, or its tier open and the
    // goal the skater's own, unlocked; otherwise locked again - at a level's load or a skater chosen, never while
    // `initialize` opens what a command opened)
    int opened = 0;
    int closed = 0;
    lists::TypedLookupTable<goals::Objective>& all = goals::get_objective_board()->goals();
    for (int i = 0; i < all.num(); ++i) {
        goals::Objective* goal = all.get_by_index(i);
        const int tier = goal_tier(goal->fetch_args());
        if (tier == 0) {
            continue;
        }
        const bool open = ever_won(goal->get_objective_key()) || (tier_open(tier) && own_goal(tier, goal->fetch_args()));
        if (open && goal->is_latched()) {
            if (initialize) {
                goal->get_unlock();
            } else {
                goal->drop_lock();
            }
            ++opened;
        } else if (!open && !goal->is_latched() && !initialize && !goal->is_operative()) {
            goal->set_lock();
            ++closed;
        }
    }
    if (opened != 0 || closed != 0) {
        get_log("ported career %08x: goal tiers - %d goals unlocked, %d locked%s", state().career, opened, closed,
                initialize ? "" : " (level load / skater chosen)");
    }
}

// (round PERSKATER) PortedCareer_OpenGoalTier tier=<n>: tier n opened - its open_flag set, with every earlier tier's
// (THPS4's GoalManager_TurnPro 0x004F0440 sets proChallengesUnlocked with isPro) - and the loaded level's goals of it
// unlocked as the tier rules say (the skater's own; get_unlock: their triggers made). Saved. False without a career or
// such a tier. THPS4's GoalManager_UnlockProSpecificChallenges (tier 1) and GoalManager_TurnPro (tier 2), translated.
bool cfunc_open_goal_tier(script::Struct* params, script::Context /*context*/)
{
    State& s = state();
    int tier = 0;
    params->fetch_int_value(kTier, &tier, 0);
    if (s.career == 0U || tier_entry(tier) == nullptr) {
        get_log("ported career %08x: ERROR - no goal tier %d to open", s.career, tier);
        return false;
    }
    for (int t = 1; t <= tier; ++t) {
        uint32_t flag = 0;
        if (tier_entry(t)->read_hash_value(kOpenFlag, &flag, 0) && flag != 0U) {
            s.flags->put_int(checksums::Name{flag}, 1);
        }
    }
    get_log("ported career %08x: goal tier %d opened", s.career, tier);
    open_goal_tiers(true);
    write_file();
    return true;
}

// PortedCareer_GoalTierOpen tier=<n> - condition: tier n is open (THPS4's GoalManager_ProSpecificChallengesUnlocked,
// GoalManager_IsPro).
bool cfunc_goal_tier_open(script::Struct* params, script::Context /*context*/)
{
    int tier = 0;
    params->fetch_int_value(kTier, &tier, 0);
    return state().career != 0U && tier_open(tier);
}

// (round T4GOALS3) PortedCareer_ViewGoalsLists name=<goal> - condition: the pause menu's VIEW GOALS lists the goal, as
// THPS4's list did (GoalManager_AddViewGoalsList 0x004EC440: a goal with a view_goals_text, not a net goal - its `net`
// flag -, of the main tier or of an open one - pro_goal once the skater is pro, pro_specific_challenge once the pro
// challenges are open -, and of a skater-own tier (pro_specific_challenge) the skater's own or a won one unless a later
// tier is open too - every pro's once the skater is pro). The goals screen's count is of the goals listed. True without a
// career, or for a goal not found (the script's other checks decide).
bool cfunc_view_goals_lists(script::Struct* params, script::Context /*context*/)
{
    static const uint32_t kNet = name_hash("net");
    uint32_t id = 0;
    params->read_hash_value(kName, &id, 0);
    goals::Objective* goal = id != 0U ? goals::get_objective_board()->goals().get_pull(id) : nullptr;
    if (state().career == 0U || goal == nullptr) {
        return true;
    }
    script::Struct* args = goal->fetch_args();
    if (args->has_bare_flag(kNet)) {
        return false;
    }
    const int tier = goal_tier(args);
    if (tier == 0) {
        return true;
    }
    if (!tier_open(tier)) {
        return false;
    }
    script::Struct* entry = tier_entry(tier);
    if (entry == nullptr || !entry->has_entry_named(kSkaterParam) || goal->has_won() || ever_won(id) ||
        own_goal(tier, args)) {
        return true;
    }
    script::Array* tiers = active_goal_tiers();
    for (uint32_t later = static_cast<uint32_t>(tier) + 1U; tiers != nullptr && later <= tiers->extent(); ++later) {
        if (tier_open(static_cast<int>(later))) {
            return true;
        }
    }
    return false;
}

// PortedCareer_MarkSkaterWon skater=<name>: the skater marked as having won its own tier goal (THPS4's
// GoalManager_MarkProSpecificChallengeBeaten 0x004F2480 - its save's proSpecificChallenges {<pro>=1}). Saved.
bool cfunc_mark_skater_won(script::Struct* params, script::Context /*context*/)
{
    State& s = state();
    uint32_t skater = 0;
    params->read_hash_value(kSkaterKey, &skater, 0);
    if (s.career == 0U || skater == 0U) {
        return false;
    }
    s.marks->put_int(checksums::Name{skater}, 1);
    write_file();
    return true;
}

bool cfunc_count_won_goal(script::Struct* /*params*/, script::Context /*context*/)
{
    ++goals::get_objective_board()->total_goal_points();
    return true;
}

bool cfunc_get_goal_total(script::Struct* /*params*/, script::Context context)
{
    static const uint32_t kGoalTotal = name_hash("goal_total");
    static const uint32_t kLevels = name_hash("levels");
    State& s = state();
    script::Struct* entry = s.career != 0U ? career_entry(s.career) : nullptr;
    if (entry == nullptr) {
        return false;
    }
    script::Array* levels = nullptr;
    entry->fetch_list(kLevels, &levels, 0);
    // (round T4MINI2) The career's count: every goal of every level - with one career's goals for all skaters (THPS4's) every
    // skater's own tier goal among them: THPS4's TOTAL GOALS n / 190 is its levels' 175 goals (num_goals 21, Carnival and
    // Chicago 14) and its 15 pros' challenges (game_progress_menu.qb; goal_utilities.qb's GOT_ALL_GOALS at 190). With
    // progress kept per skater, the skater's own one in each tier (round B17FIX).
    const bool per_skater = state().per.progress; // (goals kept per skater - not its stats alone)
    int total = per_skater ? skater_own_tiers() : 0;
    for (uint32_t i = 0; levels != nullptr && i < levels->extent(); ++i) {
        script::Struct* level = levels->struct_at(i);
        script::Array* goal_ids = nullptr;
        if (level != nullptr && level->fetch_list(kGoals, &goal_ids, 0) && goal_ids != nullptr) {
            const std::vector<uint32_t> own = per_skater ? skater_own_goals(level) : std::vector<uint32_t>{};
            for (uint32_t g = 0; g < goal_ids->extent(); ++g) {
                total += std::ranges::find(own, goal_ids->fetch_part(g)) == own.end() ? 1 : 0;
            }
        }
    }
    context.args()->put_int(checksums::Name{kGoalTotal}, total);
    return true;
}

// PortedCareer_GoalsWonMoreThan <n> [competitions] (round T3CAS5): whether the goals ever won in the career's levels that
// aren't competitions (or, with competitions, in its competition levels - their one goal is the medal) are more than n.
// THPS3's GoalsGreaterThan (THPS3.exe 0x0041C760: the goals got in the levels without a competition) and
// MedalsGreaterThan (0x0041C8E0: the competition levels with a medal) - its unlock tests, as the converter writes them
// into the career's scripts. A level's entry says competition=1 when it is one.
// (round TWINTH29) With career=<id> another career's, while it isn't the active one (outside_career): THPS3's
// MedalsGreaterThan reads the current skater's career whatever the mode (0x0041C8E0 -> 0x004BB0E0 on 0x00438B10's
// career), as its flag commands do - its levels' free skate copy of EndRun_CheckForLevelsOpen / Goal_CheckProVideoUnlock.
// That career's goals won are those its file records as rewarded (read_file).
bool cfunc_goals_won_more_than(script::Struct* params, script::Context /*context*/)
{
    static const uint32_t kCompetitions = name_hash("competitions");
    static const uint32_t kCompetition = name_hash("competition");
    static const uint32_t kLevelsList = name_hash("levels");
    State& s = state();
    const uint32_t outside = outside_career(params);
    const uint32_t career = outside != 0U ? outside : s.career;
    script::Struct* entry = career != 0U ? career_entry(career) : nullptr;
    if (entry == nullptr) {
        return false;
    }
    std::optional<career_rewards::Record> outside_rewards;
    if (outside != 0U) {
        const script::StructPtr flags = script::make_struct();
        SavedSkaters saved;
        outside_rewards = read_file(outside, flags.get(), &saved).rewards;
    }
    const auto won_goal = [&](uint32_t goal) {
        return outside_rewards ? outside_rewards->given(goal) : ever_won(goal);
    };
    int more_than = 0;
    params->fetch_int_value(0U, &more_than, 0);
    const bool competitions = params->has_bare_flag(kCompetitions);
    script::Array* levels = nullptr;
    entry->fetch_list(kLevelsList, &levels, 0);
    int won = 0;
    for (uint32_t i = 0; levels != nullptr && i < levels->extent(); ++i) {
        script::Struct* level = levels->struct_at(i);
        if (level == nullptr) {
            continue;
        }
        int competition = 0;
        level->fetch_int_value(kCompetition, &competition, 0);
        if ((competition != 0) != competitions) {
            continue;
        }
        script::Array* goal_ids = nullptr;
        level->fetch_list(kGoals, &goal_ids, 0);
        for (uint32_t g = 0; goal_ids != nullptr && g < goal_ids->extent(); ++g) {
            if (won_goal(goal_ids->fetch_part(g))) {
                ++won;
            }
        }
    }
    return won > more_than;
}

bool goal_offer_held(uint32_t goal)
{
    if (state().career == 0U) {
        return false;
    }
    goals::GoalManager* manager = goals::get_objective_board();
    for (int i = 0; i < manager->goals().num(); ++i) {
        goals::Objective* other = manager->goals().get_by_index(i);
        if (other->is_operative() && other->counts_as_running_goal() && other->get_objective_key() != goal) {
            return true;
        }
    }
    return false;
}

void goal_won(uint32_t goal_id, int reward_points, int place)
{
    State& s = state();
    if (s.career == 0U) {
        return;
    }
    const career_rewards::WinOutcome outcome = s.rewards.win(goal_id, place);
    if (outcome.rewarded) {
        const script::StructPtr params = script::make_struct();
        params->put_name_key(checksums::Name{kGoalId}, goal_id);
        params->put_int(checksums::Name{kRewardPoints}, reward_points);
        params->put_name_key(checksums::Name{kCareer}, s.career);
        // (round PROGOALS: whether its points are spendable - a goal of a tier that pays none counts only as won)
        goals::Objective* goal = goals::get_objective_board()->get_goal(goal_id, 0);
        const int tier = goal != nullptr ? goal_tier(goal->fetch_args()) : 0;
        params->put_int(checksums::Name{kTier}, tier);
        params->put_int(checksums::Name{kSpendable}, tier_spendable(tier) ? 1 : 0);
        script::launch_script(kGoalWonScript, params.get(), nullptr, false, nullptr);
        get_log("ported career %08x: goal %08x won - rewarded (its first win)%s", s.career, goal_id,
                career_rewards::is_medal(place) ? text::format(", medal %d", place).c_str() : "");
    } else if (outcome.better_medal) {
        get_log("ported career %08x: goal %08x won again - rewarded before, no reward; its better medal kept (%d, was "
                "%d)",
                s.career, goal_id, place, outcome.medal_before);
    } else if (career_rewards::is_medal(place) || career_rewards::is_medal(outcome.medal_before)) {
        get_log("ported career %08x: goal %08x won again - rewarded before, no reward; medal %d, the kept one %d "
                "stays",
                s.career, goal_id, place, outcome.medal_before);
    } else {
        get_log("ported career %08x: goal %08x won again - rewarded before, no reward", s.career, goal_id);
    }
    write_file();
}

// (round T3CHEATS) A goal of the active career set won by its game's own career write - THPS3's SetGoal (0x004BAF60: the
// goal's bit of the career's level set, nothing else run - its cheats' ClearALevel / ClearACompLevel): the goal's saved
// state beaten (a competition's medal: the better kept), its rewards counted given (as an imported save's - SetGoal
// gives none: the cheat scripts give the stat points themselves), counted beaten with its goal points once, saved.
void goal_set_won(uint32_t goal_id, int medal)
{
    static const uint32_t kPerGoal = name_hash("per_goal");
    State& s = state();
    if (s.career == 0U || goal_id == 0U) {
        return;
    }
    goals::GoalManager* manager = goals::get_objective_board();
    const bool first = career_import::put_won_goal(manager->goal_data(), goal_id, medal);
    s.rewards.put(goal_id, medal);
    if (first) {
        int per_goal = 0;
        if (script::Struct* entry = career_entry(s.career)) {
            entry->fetch_int_value(kPerGoal, &per_goal, 0);
        }
        ++manager->goals_beaten();
        manager->objective_score() += per_goal;
        manager->total_goal_points() += per_goal;
    }
    manager->restore_goal_data();
    get_log("ported career %08x: goal %08x set won by the career's own write%s%s", s.career, goal_id,
            career_rewards::is_medal(medal) ? text::format(" (medal %d)", medal).c_str() : "", first ? "" : " - won before");
    write_file();
}

void goal_won_again(uint32_t goal_id)
{
    get_log("ported career %08x: goal %08x won again (already beaten) - no reward, still beaten", state().career, goal_id);
}

void skater_chosen() { follow_skater(); }

void stat_points_given(int points)
{
    State& s = state();
    if (s.career == 0U || !s.per.stats || !s.per.points_to_all || points <= 0) {
        return;
    }
    s.points_to_all_given += points;
    for (auto& [skater, record] : s.skaters) {
        if (record.progress.stats->is_vacant()) {
            continue; // (none kept yet: its start gets every point given so far)
        }
        int have = 0;
        record.progress.stats->fetch_int_value(kPointsAvailable, &have, 0);
        record.progress.stats->put_int(checksums::Name{kPointsAvailable}, have + points);
    }
    get_log("ported career %08x: %d stat point(s) given to every skater (%d so far)", s.career, points,
            s.points_to_all_given);
}

namespace {

// The front end's levels (the main menu and Create-a-Skater, as Skate::in_front_end_or_net_mode - 0x00565700 - names
// them): no career's goals, scripts or level objects in them.
constexpr uint32_t kLoadMainMenu = 0xE92ECAFEU; // Load_MainMenu
constexpr uint32_t kLoadCas = 0xA368B4F1U;      // load_cas

// A level the career runs is loaded (not the front end's).
bool in_career_level()
{
    const uint32_t level = modules::Skate::sole()->level();
    return level != 0U && level != kLoadMainMenu && level != kLoadCas;
}

// The current game mode is a ported career's.
bool mode_is_ported()
{
    static const uint32_t kIsPortedCareer = name_hash("is_ported_career");
    return goals::game_mode()->is_true(kIsPortedCareer);
}

} // namespace

// (round B17FIX) The original's career mode keeps its level's goals until the level change's Cleanup drops them
// (0x0059FE50): SetGameType changes no goal, and the scripts still running in the level until then - the quit's own
// change_level, a goal's or the end of a run's spawned scripts (PlayClassicIntroCameras asking GoalManager_GetGoalParams
// for its goals), the peds' and the skater's - find them all. A ported career ending at SetGameType took its goals,
// stats, moves, roster and physics away under them (the trace of a THPS3 quit: change_level's GoalManager_LevelUnload,
// Game_Update's GoalManager_UpdateAllGoals and create_panel_stuff's PortedCareer_HudScript all ran after the end).
// So the career ends with its level: the mode changed in a level, it stays until that level's Cleanup (level_cleanup);
// in the front end, where none of its level is loaded, at once.
void game_mode_changed(bool ported)
{
    State& s = state();
    if (ported || s.career == 0U || s.skater_only) {
        return;
    }
    if (in_career_level()) {
        get_log("ported career %08x: the game mode is no career's now - it ends with the level", s.career);
        return;
    }
    end_active();
}

void level_cleanup()
{
    story::level_leaving(); // (round T1STORY: the chapter status the level's scripts changed, before its .qb goes)
    flush_all_outside_flags(); // (round T3TUT2)
    if (state().career != 0U && !state().skater_only && !mode_is_ported()) {
        end_active();
    }
}

bool cfunc_begin(script::Struct* params, script::Context /*context*/)
{
    const uint32_t career = career_param(params);
    if (career == 0U) {
        return false;
    }
    State& s = state();
    s.shown = 0; // (round CAREERUI2: begun - the active career's look from now on)
    if (s.career == career) {
        return true;
    }
    end_active();
    take(&s.thug2);
    flush_outside_flags(career); // (round T3TUT2: what its game's levels changed outside it, into its file first)
    s.career = career;
    SavedSkaters saved;
    Progress progress = read_file(career, s.flags.get(), &saved);
    if (const auto held = outside_flags().find(career); held != outside_flags().end()) {
        // (round T3TUT2: no file yet - a new career begins with the flags set outside it)
        if (saved.version == 0 && held->second) {
            for (script::Component* one = held->second->step_to_entry(nullptr); one;
                 one = held->second->step_to_entry(one)) {
                int value = 0;
                if (held->second->fetch_int_value(one->name, &value, 0) && value != 0) {
                    s.flags->put_int(checksums::Name{one->name}, 1);
                }
            }
        }
        outside_flags().erase(held);
    }
    if (s.kept_for == career) {
        // (round T1FLAGS3: a new career - its file removed by cfunc_reset - starts with the flags its game keeps)
        if (saved.version == 0) {
            s.flags->append_structure_if_any(s.kept.get());
        }
        s.kept_for = 0;
        s.kept->get_clear();
    }
    // (round PERSKATER: what the career keeps per skater, and the other skaters' parts its file kept)
    s.per = read_per_skater(career);
    s.skaters = std::move(saved.others);
    s.points_to_all_given = saved.points_to_all_given;
    s.marks->get_clear();
    s.marks->append_structure_if_any(saved.marks.get());
    s.extras->get_clear();
    s.extras->append_structure_if_any(saved.extras.get());
    s.skater = 0;
    story::begin(career_entry(career), saved.has_story ? saved.story.get() : nullptr); // (round T1STORY)
    put(progress);
    s.rewards = progress.rewards;
    s.cash = progress.cash;
    // The career's own stats (round C3STATS): THUG2's put aside, the career's saved ones - or, new (or saved before
    // careers kept stats), its starting ones - put on the skater.
    const script::StructPtr start = script::make_struct();
    s.own_stats = start_stats(career, start.get());
    // (round CAREERRULES) its rules as it saved them - before its stats, physics, moves and HUD, which follow them
    rules::use(career_entry(career), progress.rules.get());
    s.stats_to_set = progress.stats_to_set;
    if (s.own_stats) {
        read_stat_names(career, &s.own_names, &s.own_at);
        active_stat_set(&s.stats, &s.stat_at);
        take_stats(s.thug2.stats.get(), kThug2Stats);
        // (round CAREERPHYSICS) the career's stats: its starting ones, each it had saved carried over by name - a file
        // from before the career had its game's own stats keeps the values of the stats both have, a stat new to it
        // (THPS3's and THPS4's hangtime) starts at its starting value, one it no longer has (run) is dropped. (round
        // CAREERRULES: the set its rules choose - saved in it; a stat neither the file nor the start has, at its base)
        const script::StructPtr stats = script::make_struct();
        std::vector<uint32_t> all = s.stats;
        all.push_back(kPointsAvailable);
        for (const uint32_t stat : all) {
            int value = 0;
            if (progress.stats->fetch_int_value(stat, &value, 0) || start->fetch_int_value(stat, &value, 0)) {
                stats->put_int(checksums::Name{stat}, value);
            } else if (stat != kPointsAvailable) {
                stats->put_int(checksums::Name{stat}, stat_base(career, stat));
            }
        }
        put_stats(stats.get(), s.stats);
        get_log("ported career %08x: its stats on the skater (%s), THUG2's put aside (%s)", career,
                stats_text(stats.get(), s.stats).c_str(), stats_text(s.thug2.stats.get(), kThug2Stats).c_str());
    }
    // (round CAREERPROFILE: THUG2's skater profile put aside)
    career_profile::write_record(s.thug2.profile.get());
    get_log("ported career %08x: THUG2's skater profile put aside (%s chosen, profile %08x)", career,
            script::find_checksum_name_or_unknown(career_profile::current_skater()), career_profile::current_fingerprint());
    // (round CAREERMOVES) the career's moves and trick set - its game's tricks in THUG2's place while it runs; (round
    // SPECIALS) before its profile, which is kept to the set's tricks
    use_career_moves(career_entry(career), career);
    career_profile::use_career_roster(); // (round CAREERCAS: its game's roster, when its Create-a-Skater is in use)
    put_career_profile(career, progress);
    use_career_physics(career);
    begin_skater(saved);
    get_log("ported career %08x: begun - THUG2's progress put aside", career);
    use_career_soundtrack(career);
    use_career_streams(career); // (round T1VOICE)
    use_career_fonts(career); // (round T1GAP5)
    use_career_movies(career);
    use_career_meta_buttons(career);
    career_profile::refresh_skater(); // (round CAREERPROFILE: the skater in the career's looks, stats and bindings)
    modules::career_hud::refresh(); // (round CAREERHUD: its game's HUD data)
    return true;
}

bool begin_skater_layer(uint32_t career, bool source_levels)
{
    const script::StructPtr params = script::make_struct();
    params->put_name_key(checksums::Name{name_hash("career")}, career);
    end_active();
    if (!cfunc_begin(params.get(), script::Context{})) {
        return false;
    }
    state().skater_only = true;
    state().source_levels = source_levels;
    get_log("ported career %08x: its skater only - no career mode, not saved (%s)", career,
            source_levels ? "its levels in their source form" : "the physics replayer");
    return true;
}

bool plays_source_levels()
{
    const State& s = state();
    return (goals::game_mode() != nullptr && mode_is_ported()) || (s.career != 0U && s.source_levels);
}

bool put_replay_progress(const ReplayProgress& progress)
{
    State& s = state();
    if (s.career == 0U) {
        return false;
    }
    s.replayed = true; // (first: nothing below writes the file)
    put(Progress{});
    s.rewards.clear();
    s.flags->get_clear();
    s.cash = 0;
    goals::GoalManager* manager = goals::get_objective_board();
    if (progress.has_words) {
        // (round PHYS21: THPS3's career bits, mapped as an imported save's - goal_set_won counts each goal's points)
        static const uint32_t kSaveImport = name_hash("save_import");
        script::Struct* entry = career_entry(s.career);
        script::Struct* spec = nullptr;
        if (entry == nullptr || !entry->read_sub_struct(kSaveImport, &spec, 0) || spec == nullptr) {
            get_log("ported career %08x: ERROR - the recording's career bits, but the career has no save_import",
                    s.career);
            return false;
        }
        career_import::CareerPart part;
        career_import::read_career_words(spec, entry, progress.words, &part);
        for (const auto& [goal, medal] : part.rewarded) {
            goal_set_won(goal, medal);
        }
        for (const uint32_t flag : part.flags) {
            s.flags->put_int(checksums::Name{flag}, 1);
        }
        get_log("ported career %08x: the recording's career bits - %d goals won, %zu flags, %d goal points; not saved",
                s.career, part.goals_beaten, part.flags.size(), manager->objective_score());
        return true;
    }
    for (const uint32_t goal : progress.won) {
        goal_set_won(goal, 0);
    }
    manager->objective_score() = progress.goal_points;
    manager->total_goal_points() = progress.total_goal_points;
    get_log("ported career %08x: the recording's progress - %zu goals won, %d goal points (total %d); not saved", s.career,
            progress.won.size(), progress.goal_points, progress.total_goal_points);
    return true;
}

void end_skater_layer()
{
    if (state().skater_only) {
        end_active();
    }
}

bool cfunc_end(script::Struct* /*params*/, script::Context /*context*/)
{
    end_active();
    state().shown = 0; // (round CAREERUI2: THUG2's own screens - the main menu, its CAREER menu - no career's look)
    return true;
}

bool cfunc_save(script::Struct* /*params*/, script::Context /*context*/) { return write_file(); }

// PortedCareer_Active [career=<id>] [source_levels]: whether a career (that one) is active - with source_levels, also
// whether its levels play in their source form (round TWIN18: plays_source_levels).
bool cfunc_active(script::Struct* params, script::Context /*context*/)
{
    static const uint32_t kSourceLevels = name_hash("source_levels");
    const uint32_t career = career_param(params);
    const uint32_t active = state().career;
    const bool is_active = active != 0U && (career == 0U || career == active);
    return is_active && (!params->has_bare_flag(kSourceLevels) || plays_source_levels());
}

void open_flag(uint32_t flag)
{
    if (state().career != 0U && flag != 0U) {
        state().flags->put_int(checksums::Name{bit_flag(state().career, flag)}, 1);
    }
}

namespace {
script::StructPtr quiet_file(uint32_t career, int* version);

// NOT ORIGINAL (round T3TUT2) - a career's flags from outside its own game: `career=<id>` on the flag commands names the
// career whose flags they are while it isn't the active one - its game's levels in free skate. A source game kept its
// global and level flags in the current skater's career whatever the mode: THPS3.exe's SetFlag (0x00420BF0), GetFlag
// (0x00420D30) and SetGlobalFlag (0x00420FA0) all take the skater's Career (0x00438B10) - the tutorials' "has seen the
// tutorials" read and set in free skate, the career's levels' own flags. Here those are the career's flags: a change is
// held per career (name -> 1 set, 0 cleared) and written into its file when the level ends (flush_outside_flags) - its
// file read for any flag not changed; a career with no file yet begins with the ones set.
std::map<uint32_t, script::StructPtr>& outside_flags()
{
    static core::NoDestroy<std::map<uint32_t, script::StructPtr>> held;
    return held.get();
}

// The career named by `career=` when it isn't the active one (0: none named, or it is the active career - whose own
// flags the commands change as before).
uint32_t outside_career(script::Struct* params)
{
    const uint32_t career = career_param(params);
    return career != 0U && career != state().career ? career : 0U;
}

void put_outside_flag(uint32_t career, uint32_t name, bool on)
{
    script::StructPtr& held = outside_flags()[career];
    if (!held) {
        held = script::make_struct();
    }
    int was = -1;
    if (!held->fetch_int_value(name, &was, 0) || was != (on ? 1 : 0)) {
        get_log("ported career %08x: flag %08x %s from outside its career (held for its file)", career, name,
                on ? "set" : "cleared");
    }
    held->put_int(checksums::Name{name}, on ? 1 : 0);
}

bool outside_flag(uint32_t career, uint32_t name)
{
    const auto found = outside_flags().find(career);
    int value = 0;
    if (found != outside_flags().end() && found->second && found->second->fetch_int_value(name, &value, 0)) {
        return value != 0;
    }
    return saved_flag(career, name, false);
}

// (JustGotFlag's: set since the level loaded - held set, and not in its file)
bool outside_just_got(uint32_t career, uint32_t name)
{
    const auto found = outside_flags().find(career);
    int value = 0;
    return found != outside_flags().end() && found->second && found->second->fetch_int_value(name, &value, 0) &&
           value != 0 && !saved_flag(career, name, false);
}
} // namespace

// (round T3TUT2) The flags changed from outside career `career` written into its file (none: kept until it has one -
// cfunc_begin begins a new career with them). Quietly unless something was written.
void flush_outside_flags(uint32_t career)
{
    const auto found = outside_flags().find(career);
    if (found == outside_flags().end() || !found->second) {
        return;
    }
    int version = 0;
    const script::StructPtr file = quiet_file(career, &version);
    if (file == nullptr) {
        return;
    }
    script::Struct* flags = nullptr;
    const script::StructPtr made = script::make_struct();
    const bool fresh = !file->read_sub_struct(kFlags, &flags, 0) || flags == nullptr;
    if (fresh) {
        flags = made.get();
    }
    int count = 0;
    for (script::Component* one = found->second->step_to_entry(nullptr); one; one = found->second->step_to_entry(one)) {
        int value = 0;
        found->second->fetch_int_value(one->name, &value, 0);
        if (value != 0) {
            flags->put_int(checksums::Name{one->name}, 1);
        } else {
            flags->erase_module(one->name);
        }
        ++count;
    }
    if (fresh) {
        file->put_sub_struct(kFlags, flags);
    }
    std::vector<uint8_t> bytes(kFileBytes);
    const uint32_t size = script::emit_into_buffer(file.get(), bytes.data(), kFileBytes, false, nullptr);
    const fs::Written written =
        size == 0U ? fs::Written{}
                   : fs::write_text(file_of(career), std::string_view(reinterpret_cast<const char*>(bytes.data()), size));
    get_log("ported career %08x: %d flags changed outside the career %s its file", career, count,
            written.written && written.closed ? "written into" : "NOT written into");
    outside_flags().erase(found);
}

void flush_all_outside_flags()
{
    std::vector<uint32_t> careers;
    for (const auto& [career, held] : outside_flags()) {
        careers.push_back(career);
    }
    for (const uint32_t career : careers) {
        flush_outside_flags(career);
    }
}

bool cfunc_set_flag(script::Struct* params, script::Context /*context*/)
{
    if (const uint32_t career = outside_career(params); career != 0U) { // (round T3TUT2)
        uint32_t raw = 0;
        params->read_hash_value(kFlag, &raw, 0);
        if (raw == 0U) {
            return false;
        }
        put_outside_flag(career, bit_flag(career, raw), true);
        return true;
    }
    const uint32_t flag = flag_param(params);
    if (state().career == 0U || flag == 0U) {
        return false;
    }
    int was = 0;
    if (!state().flags->fetch_int_value(flag, &was, 0) || was == 0) {
        get_log("ported career %08x: flag %08x set", state().career, flag); // (a pick-up, a goal's step - once each)
    }
    state().flags->put_int(checksums::Name{flag}, 1);
    write_file();
    return true;
}

void put_flag(uint32_t flag, bool on)
{
    State& s = state();
    flag = bit_flag(s.career, flag);
    if (s.career == 0U || flag == 0U) {
        return;
    }
    if (on) {
        s.flags->put_int(checksums::Name{flag}, 1);
    } else {
        s.flags->erase_module(flag);
    }
}

bool cfunc_unset_flag(script::Struct* params, script::Context /*context*/)
{
    if (const uint32_t career = outside_career(params); career != 0U) { // (round T3TUT2)
        uint32_t raw = 0;
        params->read_hash_value(kFlag, &raw, 0);
        if (raw == 0U) {
            return false;
        }
        put_outside_flag(career, bit_flag(career, raw), false);
        return true;
    }
    const uint32_t flag = flag_param(params);
    if (state().career == 0U || flag == 0U) {
        return false;
    }
    state().flags->erase_module(flag);
    write_file();
    return true;
}

bool cfunc_get_flag(script::Struct* params, script::Context /*context*/)
{
    if (const uint32_t career = outside_career(params); career != 0U) { // (round T3TUT2)
        uint32_t raw = 0;
        params->read_hash_value(kFlag, &raw, 0);
        return raw != 0U && outside_flag(career, bit_flag(career, raw));
    }
    const uint32_t flag = flag_param(params);
    int value = 0;
    return state().career != 0U && flag != 0U && state().flags->fetch_int_value(flag, &value, 0) && value != 0;
}

namespace {
// (round T1BRING) THUG1's level flags: SetFlag / UnsetFlag / GetFlag flag=<n> - one bit of the level being played (THUG1's
// level flag words: 256 bits each level; its ResetLevelFlags clears the first 64 as each level loads). THUG2's commands
// of those names read the level number of THUG2's own career, which a ported level hasn't. The career keeps each as an
// entry of its flags - saved with the next write of its file, not at every change: a script sets some by every trick.
// level= asks for another level's flag by its number, as THUG2's own GetFlag / UnSetFlag do. (round TWINTH24: the key is
// career_import's level_flag_key - a save import's LevelFlags bits and an export write the same flags)
constexpr int kLevelFlagBits = career_import::kLevelFlagCount;

bool level_flag_param(script::Struct* params, uint32_t* name)
{
    int flag = 0;
    // (round T3TUT2: with career=<id> another career's - outside_career - without the active one)
    if ((state().career == 0U && outside_career(params) == 0U) || !params->fetch_int_value(kFlag, &flag, 0) ||
        flag < 0 || flag >= kLevelFlagBits) {
        return false;
    }
    int level = -1;
    static const uint32_t kLevelParam = name_hash("level");
    params->fetch_int_value(kLevelParam, &level, 0);
    const uint32_t where = level >= 0 ? static_cast<uint32_t>(level) : modules::Skate::sole()->pending_level();
    *name = career_import::level_flag_key(where, flag);
    return true;
}
} // namespace

bool cfunc_set_level_flag(script::Struct* params, script::Context /*context*/)
{
    uint32_t name = 0;
    if (!level_flag_param(params, &name)) {
        return false;
    }
    if (const uint32_t career = outside_career(params); career != 0U) { // (round T3TUT2)
        put_outside_flag(career, name, true);
        return true;
    }
    int was = 0;
    if (!state().flags->fetch_int_value(name, &was, 0) || was == 0) {
        get_log("ported career %08x: level flag %08x set", state().career, name);
    }
    state().flags->put_int(checksums::Name{name}, 1);
    return true;
}

bool cfunc_unset_level_flag(script::Struct* params, script::Context /*context*/)
{
    uint32_t name = 0;
    if (!level_flag_param(params, &name)) {
        return false;
    }
    if (const uint32_t career = outside_career(params); career != 0U) { // (round T3TUT2)
        put_outside_flag(career, name, false);
        return true;
    }
    state().flags->erase_module(name);
    return true;
}

bool cfunc_get_level_flag(script::Struct* params, script::Context /*context*/)
{
    uint32_t name = 0;
    int value = 0;
    if (!level_flag_param(params, &name)) {
        return false;
    }
    if (const uint32_t career = outside_career(params); career != 0U) { // (round T3TUT2)
        return outside_flag(career, name);
    }
    return state().flags->fetch_int_value(name, &value, 0) && value != 0;
}

// --- (round REACH-T3GOALS, port decision D-146) THPS3's career goal commands (ported_career.h) -------------------------

namespace {

constexpr int kScoreGoalSlots = 64; // (THPS3's table: 0x40 slots of 12 bytes from +0x15C - ClearScoreGoals' loop)

struct ScoreGoal {
    int score = 0; // 0: the slot is empty (THPS3's ClearScoreGoals zeroes the scores)
    uint32_t script = 0;
    uint32_t goal = 0;
};

struct GoalLayer {
    // (round T3CEND2) THPS3's one note of the level's flags and goals (0x004BAEF0: the career's +0x104 goal words and
    // +0x10C level-flag words), which its CareerStartLevel (0x004205E0, the level's load script) and RestartLevel
    // (0x00422400 -> 0x00438C60, every run's start: GameFlow_Startup, a retry) both take, and every JustGotFlag
    // (0x004BB330) / JustGotGoal (0x004BB030) compares with. Before, JustGotFlag / JustGotGoal compared with the level's
    // load only, and GameFlow_End's JustGotFlag with a second note of the run's restart.
    script::StructPtr flags_noted = script::make_struct(); // the career's flags as noted
    std::vector<uint32_t> won_since_noted;                 // goals first set won since then
    std::vector<ScoreGoal> score_goals;                      // in the order set (THPS3: by goal number)
    int last_total = 0;                                      // the run's total score at the last test
};

GoalLayer& goal_layer()
{
    static core::NoDestroy<GoalLayer> instance;
    return instance.get();
}

uint32_t named_goal(script::Struct* params)
{
    static const uint32_t kNameParam = name_hash("name");
    uint32_t goal = 0;
    params->read_hash_value(kNameParam, &goal, 0);
    return goal;
}

bool set_when_noted(uint32_t name)
{
    int value = 0;
    return goal_layer().flags_noted->fetch_int_value(name, &value, 0) && value != 0;
}

bool set_now(uint32_t name)
{
    int value = 0;
    return state().flags->fetch_int_value(name, &value, 0) && value != 0;
}

bool goal_beaten(uint32_t goal)
{
    return goal != 0U && static_cast<uint8_t>(goals::get_objective_board()->has_beaten_goal(goal)) != 0;
}

// THPS3's SetGoal of the career's goal `goal`: set won (nothing when it was already), noted as got since the load.
void set_goal_won(uint32_t goal)
{
    if (state().career == 0U || goal == 0U || goal_beaten(goal)) {
        return;
    }
    goal_set_won(goal, 0);
    goal_layer().won_since_noted.push_back(goal);
}

} // namespace

void level_launched()
{
    GoalLayer& layer = goal_layer();
    level_restarted();
    layer.score_goals.clear();
    layer.last_total = 0;
}

void level_restarted()
{
    GoalLayer& layer = goal_layer();
    layer.flags_noted->get_clear();
    layer.flags_noted->append_structure_if_any(state().flags.get());
    layer.won_since_noted.clear();
}

void tick_score_goals()
{
    GoalLayer& layer = goal_layer();
    if (state().career == 0U || layer.score_goals.empty()) {
        return;
    }
    objects::Rider* skater = modules::Skate::sole()->get_home_rider();
    if (skater == nullptr) {
        return;
    }
    const int total = skater->get_points_total()->get_total_score();
    const int before = layer.last_total;
    layer.last_total = total;
    if (total <= before) {
        return; // (the score went down - a new run - or didn't change: THPS3 tests only a change it adds to)
    }
    for (const ScoreGoal& goal : std::vector<ScoreGoal>(layer.score_goals)) {
        if (goal.score == 0 || !(before < goal.score && goal.score <= total) || goal_beaten(goal.goal)) {
            continue;
        }
        get_log("ported career %08x: score goal %08x reached (%d) - set, %08x spawned", state().career, goal.goal,
                goal.score, goal.script);
        set_goal_won(goal.goal);
        if (goal.script != 0U && script::script_exists(goal.script)) {
            script::spawn_script(goal.script, nullptr);
        }
    }
}

bool cfunc_set_goal_won(script::Struct* params, script::Context /*context*/)
{
    const uint32_t goal = named_goal(params);
    if (state().career == 0U || goal == 0U) {
        return false;
    }
    set_goal_won(goal);
    return true;
}

bool cfunc_just_got_goal(script::Struct* params, script::Context /*context*/)
{
    const uint32_t goal = named_goal(params);
    const std::vector<uint32_t>& got = goal_layer().won_since_noted;
    const bool just = state().career != 0U && goal_beaten(goal) && std::find(got.begin(), got.end(), goal) != got.end();
    if (just) {
        get_log("ported career %08x: goal %08x got since the level's flags were noted (the run's end)", state().career, goal);
    }
    return just;
}

bool cfunc_just_got_flag(script::Struct* params, script::Context /*context*/)
{
    if (const uint32_t career = outside_career(params); career != 0U) { // (round T3TUT2)
        uint32_t raw = 0;
        params->read_hash_value(kFlag, &raw, 0);
        return raw != 0U && outside_just_got(career, bit_flag(career, raw));
    }
    const uint32_t flag = flag_param(params);
    return state().career != 0U && flag != 0U && set_now(flag) && !set_when_noted(flag);
}

bool cfunc_just_got_level_flag(script::Struct* params, script::Context /*context*/)
{
    uint32_t name = 0;
    if (!level_flag_param(params, &name)) {
        return false;
    }
    if (const uint32_t career = outside_career(params); career != 0U) { // (round T3TUT2)
        return outside_just_got(career, name);
    }
    return set_now(name) && !set_when_noted(name);
}

bool cfunc_set_score_goal(script::Struct* params, script::Context /*context*/)
{
    static const uint32_t kScore = name_hash("score");
    static const uint32_t kGoalScript = name_hash("GoalScript");
    static const uint32_t kGoal = name_hash("goal");
    ScoreGoal goal;
    params->fetch_int_value(kScore, &goal.score, 0);
    params->read_hash_value(kGoalScript, &goal.script, 0);
    goal.goal = named_goal(params);
    GoalLayer& layer = goal_layer();
    if (state().career == 0U) {
        // (round T3INTRO2) Outside a career - a THPS3 level's free skate, its StartRunScript (the THPS3 converter's
        // freeSkateCareerStateRewrites): THPS3's slot of the goal number (`goal=`) written, as its SetScoreGoal does in
        // every mode. Its score test (0x0049A420) returns at once outside the career mode, so it is never tested
        // (tick_score_goals: no career) - THPS3's state, nothing shown.
        int number = 0;
        params->fetch_int_value(kGoal, &number, 0);
        goal.goal = static_cast<uint32_t>(number);
        auto slot = std::find_if(layer.score_goals.begin(), layer.score_goals.end(),
                                 [&](const ScoreGoal& g) { return g.goal == goal.goal; });
        if (slot != layer.score_goals.end()) {
            *slot = goal;
        } else if (static_cast<int>(layer.score_goals.size()) < kScoreGoalSlots) {
            layer.score_goals.push_back(goal);
        }
        get_log("score goal: goal %d at %d set (free skate - THPS3 tests it only in its career)", number, goal.score);
        return true;
    }
    if (goal.goal == 0U) {
        return false;
    }
    auto same = std::find_if(layer.score_goals.begin(), layer.score_goals.end(),
                             [&](const ScoreGoal& g) { return g.goal == goal.goal; });
    if (same != layer.score_goals.end()) {
        *same = goal; // (THPS3: the goal number's slot written again)
    } else if (static_cast<int>(layer.score_goals.size()) < kScoreGoalSlots) {
        layer.score_goals.push_back(goal);
    }
    // (the test counts from the score as it is now - THPS3 tests the changes after this)
    if (objects::Rider* skater = modules::Skate::sole()->get_home_rider()) {
        layer.last_total = skater->get_points_total()->get_total_score();
    }
    return true;
}

bool cfunc_clear_score_goals(script::Struct* /*params*/, script::Context /*context*/)
{
    get_log("ported career %08x: score goals cleared (the level's start-of-run script)", state().career);
    for (ScoreGoal& goal : goal_layer().score_goals) {
        goal.score = 0;
    }
    return true;
}

namespace {
// NOT ORIGINAL (round T1FLAGS3) - what a new career keeps, as its game's own new career did: the entry's
// `new_career={keep=[...] listed=[...] unless=[...]}` (the pipeline's career_flags.ts newCareerFlags, read from THUG1's
// skateshop.qb reset_career): each `keep` flag set in `from` stays, but a `listed` one (THUG1's CLEAR_GLOBAL_FLAGS) only
// while one of the `unless` flags (its GAME_COMPLETED_*) is set; the flags it unsets outright, every level flag and the
// port's own bookkeeping are in no list - gone. An entry without new_career (THPS3, THPS4: their games have no new-career
// script - a new game is a new save) keeps nothing. Returns how many were kept, -1: the entry has no new_career.
int kept_flags(uint32_t career, script::Struct* from, script::Struct* out)
{
    static const uint32_t kNewCareer = name_hash("new_career");
    static const uint32_t kKeep = name_hash("keep");
    static const uint32_t kListed = name_hash("listed");
    static const uint32_t kUnless = name_hash("unless");
    script::Struct* entry = career_entry(career);
    script::Struct* rule = nullptr;
    if (entry == nullptr || !entry->read_sub_struct(kNewCareer, &rule, 0) || rule == nullptr) {
        return -1;
    }
    const auto set = [from](uint32_t flag) {
        int value = 0;
        return from != nullptr && from->fetch_int_value(flag, &value, 0) && value != 0;
    };
    const auto names = [rule](uint32_t key) {
        std::vector<uint32_t> out_names;
        script::Array* list = nullptr;
        if (rule->fetch_list(key, &list, 0) && list != nullptr) {
            for (uint32_t i = 0; i < list->extent(); ++i) {
                out_names.push_back(list->fetch_part(i));
            }
        }
        return out_names;
    };
    const std::vector<uint32_t> listed = names(kListed);
    const std::vector<uint32_t> unless = names(kUnless);
    const bool completed = std::ranges::any_of(unless, set);
    int kept = 0;
    std::string kept_names;
    std::string cleared_names;
    for (const uint32_t flag : names(kKeep)) {
        if (!set(flag)) {
            continue;
        }
        if (!completed && std::ranges::find(listed, flag) != listed.end()) {
            cleared_names += text::format(" %08x", flag);
            continue;
        }
        out->put_int(checksums::Name{flag}, 1);
        kept_names += text::format(" %08x", flag);
        ++kept;
    }
    get_log("ported career %08x: a new career keeps %d of its flags (%s: its list's %zu %s) - kept:%s; cleared:%s",
            career, kept, completed ? "its game completed" : "its game not completed", listed.size(),
            completed ? "kept too" : "cleared", kept_names.c_str(), cleared_names.c_str());
    return kept;
}
} // namespace

bool cfunc_reset(script::Struct* params, script::Context /*context*/)
{
    const uint32_t career = career_param(params);
    if (career == 0U) {
        return false;
    }
    State& s = state();
    // (round T1FLAGS3) the flags its game keeps for a new career - from the live career's, or its file's
    const script::StructPtr kept = script::make_struct();
    if (s.career == career) {
        kept_flags(career, s.flags.get(), kept.get());
    } else {
        const script::StructPtr from = script::make_struct();
        SavedSkaters saved_skaters;
        read_file(career, from.get(), &saved_skaters);
        if (kept_flags(career, from.get(), kept.get()) >= 0) {
            s.kept_for = career;
            s.kept->get_clear();
            s.kept->append_structure_if_any(kept.get());
        }
    }
    fs::disk().remove(file_of(career).c_str());
    if (s.career == career) {
        // (round CAREERRULES: a new career's rules are all off - its stats back in its own set first)
        rules::use(career_entry(career), nullptr);
        s.stats_to_set = false;
        if (s.own_stats && s.stats != s.own_names) {
            convert_stats(s.own_names, s.own_at);
        }
        use_career_physics(career);
        modules::career_hud::refresh();
        s.flags->get_clear();
        s.flags->append_structure_if_any(kept.get()); // (round T1FLAGS3: what its game keeps)
        s.rewards.clear();
        s.cash = 0;
        put(Progress{});
        const script::StructPtr start = script::make_struct();
        if (s.own_stats && start_stats(career, start.get())) {
            put_stats(start.get(), s.stats);
        }
        put_career_profile(career, Progress{}); // (round CAREERPROFILE: its skater profile new too)
        // (round PERSKATER: every skater's own part gone; the skater chosen starts new)
        s.skaters.clear();
        s.points_to_all_given = 0;
        s.marks->get_clear();
        s.extras->get_clear();
        story::begin(career_entry(career), nullptr); // (round T1STORY: a new story)
        s.skater = 0;
        const uint32_t chosen = career_profile::current_skater();
        if (keeps_per_skater() && chosen != 0U) {
            unstash_skater(chosen);
        }
        career_profile::refresh_skater();
    }
    get_log("ported career %08x: reset", career);
    return true;
}

bool adds_nodes(uint32_t load_script)
{
    static const uint32_t kCareerNodes = name_hash("career_nodes");
    script::Struct* level = career_level(load_script);
    return level != nullptr && level->has_entry_named(kCareerNodes);
}

bool has_save(uint32_t career)
{
    std::string text;
    return career != 0U && fs::read_text(file_of(career), &text) && !text.empty();
}

bool cfunc_has_save(script::Struct* params, script::Context /*context*/)
{
    return has_save(career_param(params));
}

// NOT ORIGINAL (round T1BRING2) - THUG1's AllowPause (0x00521040) and SwitchToReplayIdleMode (0x00529020) in its career scripts
// (DisablePause, goal_success): both are stubs there - AllowPause logs "ScriptAllowPause is STUBBED" and answers true,
// SwitchToReplayIdleMode answers true - so the ported scripts' calls do what THUG1's did: nothing.
bool cfunc_do_nothing_true(script::Struct* /*params*/, script::Context /*context*/)
{
    return true;
}

// NOT ORIGINAL (round T3TUT4) - THPS4's and THUG1's RunningReplay: whether a replay is playing back - THPS4's 0x0053C880
// (its replay module's mode, 0x00B1EDB4, is 2: playback), THUG1's 0x00526720 (false always: its replays were gone).
// THUG2 plays no replays, so false - THPS4's when none plays. Their game flows' GameFlow_PlayRun binds the pause key
// under it (`if NOT RunningReplay { ... restore_start_key_binding }`); left out, that condition was decided false and
// Start never paused in THPS4's levels.
bool cfunc_running_replay(script::Struct* /*params*/, script::Context /*context*/)
{
    return false;
}

// (the first file version with `skaters` - round PERSKATER)
constexpr int kSkatersVersion = 7;

namespace {
// The career's file as read_file reads it, quietly (no log: asked as often as a level select lists its levels or a
// level script reads the story); null when there is none, or one of another version or career.
script::StructPtr quiet_file(uint32_t career, int* version)
{
    std::string text;
    if (career == 0U || !fs::read_text(file_of(career), &text) || text.empty()) {
        return nullptr;
    }
    const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(text.data()), text.size());
    if (!script::struct_buffer_readable(bytes, script::BufferSource::kSaveFile)) {
        return nullptr;
    }
    script::StructPtr file = script::make_struct();
    script::decode_from_bytes(file.get(), bytes.data(), bytes.size(), script::BufferSource::kSaveFile);
    uint32_t saved_career = 0;
    file->fetch_int_value(kVersion, version, 0);
    file->read_hash_value(kCareer, &saved_career, 0);
    if (*version < kFirstReadVersion || *version > kFileVersion || saved_career != career) {
        return nullptr;
    }
    return file;
}
} // namespace

bool in_career_mode_of(uint32_t career)
{
    const State& live = state();
    return career != 0U && live.career == career && !live.skater_only;
}

script::Struct* entry_of(uint32_t career) { return career_entry(career); }

bool saved_story(uint32_t career, script::Struct* out)
{
    int version = 0;
    const script::StructPtr file = quiet_file(career, &version);
    script::Struct* story = nullptr;
    if (file == nullptr || !file->read_sub_struct(kStoryKey, &story, 0) || story == nullptr) {
        return false;
    }
    out->append_structure_if_any(story);
    return true;
}

bool saved_flag(uint32_t career, uint32_t flag, bool any_skater)
{
    if (career == 0U || flag == 0U) {
        return false;
    }
    flag = bit_flag(career, flag); // (round T1FLAGS3)
    const auto has = [flag](script::Struct* flags) {
        int value = 0;
        return flags != nullptr && flags->fetch_int_value(flag, &value, 0) && value != 0;
    };
    const State& live = state();
    if (live.career == career && !live.skater_only) {
        if (has(live.flags.get())) {
            return true;
        }
        return any_skater &&
               std::ranges::any_of(live.skaters, [&has](const auto& one) { return has(one.second.flags.get()); });
    }
    // (the file as read_file reads it - its top-level flags the current skater's, `skaters` the others' - quietly: the
    // level select asks each time it lists the levels)
    int version = 0;
    const script::StructPtr file = quiet_file(career, &version);
    if (file == nullptr) {
        return false;
    }
    script::Struct* flags = nullptr;
    if (file->read_sub_struct(kFlags, &flags, 0) && has(flags)) {
        return true;
    }
    script::Struct* others = nullptr;
    if (!any_skater || version < kSkatersVersion || !file->read_sub_struct(kSkatersKey, &others, 0) ||
        others == nullptr) {
        return false;
    }
    for (script::Component* one = others->step_to_entry(nullptr); one; one = others->step_to_entry(one)) {
        script::Struct* record = nullptr;
        script::Struct* own = nullptr;
        if (one->name != 0U && others->read_sub_struct(one->name, &record, 0) && record &&
            record->read_sub_struct(kFlags, &own, 0) && has(own)) {
            return true;
        }
    }
    return false;
}

// (round SAVEIMPORT) Importing the source game's own save (game/skate/career_import.h): PortedCareer_CanImportSave
// career=<id> - the career's entry has a save_import and the save it names is there; PortedCareer_ImportSave
// career=<id> - the save read first (nothing changes when it can't be: false, logged), then the career begun, made new
// (as NEW CAREER) and given what the save holds - its goals won (rewards counted as given: the save's cash already
// holds what they paid), the flags, goal points and cash, the current skater's stats, every skater's key bindings and
// specials and the skater chosen - and saved.
namespace {
const uint32_t kSaveImport = name_hash("save_import");
script::Struct* import_spec(uint32_t career)
{
    script::Struct* entry = career_entry(career);
    script::Struct* spec = nullptr;
    return entry != nullptr && entry->read_sub_struct(kSaveImport, &spec, 0) ? spec : nullptr;
}
} // namespace

namespace {
// (round PERSKATER) An imported save's other skaters' own parts kept for them (the live skater's is the save's current
// one, already in place): with per-skater progress each one's own career (THPS3's every skater's Career - its goals won,
// their medals, its own flags; goal points per goal won), with per-skater stats each one's stats. Returns the skaters kept.
size_t import_other_skaters(const career_import::Imported& imported, int per_goal)
{
    State& s = state();
    if (!keeps_per_skater()) {
        return 0;
    }
    for (const career_import::SkaterImport& own : imported.skaters) {
        if (own.skater == s.skater || own.skater == 0U) {
            continue;
        }
        SkaterCareer record;
        if (s.per.progress && own.career) {
            record.progress.goals->append_structure_if_any(own.goals.get());
            record.progress.beaten = own.goals_beaten;
            record.progress.points = own.goals_beaten * per_goal;
            record.progress.total_points = record.progress.points;
            for (const auto& [goal, medal] : own.rewarded) {
                record.rewards.put(goal, medal);
            }
            for (const uint32_t flag : own.flags) {
                if (!shared_flag(flag)) {
                    record.flags->put_int(checksums::Name{flag}, 1);
                }
            }
        }
        if (s.per.stats && s.own_stats && !own.stats->is_vacant()) {
            record.progress.stats->append_structure_if_any(own.stats.get());
        }
        s.skaters[own.skater] = std::move(record);
        const std::string name = script::find_checksum_name_or_unknown(own.skater);
        get_log("ported career %08x: import - %s's own career: %d goals won, %zu flags%s", s.career, name.c_str(),
                own.goals_beaten, own.flags.size(), own.stats->is_vacant() ? "" : ", its stats");
    }
    return s.skaters.size();
}
} // namespace

// (round T3LOAD) A saved skater file's part (career_cas_file.h) - the live skater's own career replaced by it: with
// per-skater progress its goals won (rewards counted given, goal points per goal won), its own flags (the shared ones
// kept), no cash; with per-skater stats its stats. Saved, the HUD told.
void put_loaded_skater(const career_import::SkaterImport& part)
{
    static const uint32_t kPerGoal = name_hash("per_goal");
    State& s = state();
    if (s.career == 0U) {
        return;
    }
    if (s.per.progress && part.career) {
        int per_goal = 0;
        career_entry(s.career)->fetch_int_value(kPerGoal, &per_goal, 0);
        Progress progress;
        progress.goals->append_structure_if_any(part.goals.get());
        progress.beaten = part.goals_beaten;
        progress.points = part.goals_beaten * per_goal;
        progress.total_points = progress.points;
        put(progress);
        s.rewards.clear();
        for (const auto& [goal, medal] : part.rewarded) {
            s.rewards.put(goal, medal);
        }
        std::vector<uint32_t> own;
        for (script::Component* flag = s.flags->step_to_entry(nullptr); flag; flag = s.flags->step_to_entry(flag)) {
            if (flag->name != 0U && !shared_flag(flag->name)) {
                own.push_back(flag->name);
            }
        }
        for (const uint32_t flag : own) {
            s.flags->erase_module(flag);
        }
        for (const uint32_t flag : part.flags) {
            if (!shared_flag(flag)) {
                s.flags->put_int(checksums::Name{flag}, 1);
            }
        }
        s.cash = 0;
    }
    if (s.per.stats && s.own_stats && !part.stats->is_vacant()) {
        put_skater_stats(part.stats.get(), false);
        s.stats_to_set = false;
    }
    open_goal_tiers(false);
    const std::string stats_now = s.own_stats ? "; stats " + stats_text(part.stats.get(), s.stats) : "";
    get_log("ported career %08x: a saved skater's career in use - %d goals won, %zu flags%s", s.career,
            part.goals_beaten, part.flags.size(), stats_now.c_str());
    write_file();
    modules::career_hud::refresh();
}

void live_skater_part(std::map<uint32_t, int>* won, script::Struct* flags, script::Struct* stats)
{
    State& s = state();
    for (const auto& [goal, medal] : s.rewards.goals()) {
        (*won)[goal] = medal;
    }
    for (script::Component* flag = s.flags->step_to_entry(nullptr); flag; flag = s.flags->step_to_entry(flag)) {
        int value = 0;
        if (flag->name != 0U && !shared_flag(flag->name) && s.flags->fetch_int_value(flag->name, &value, 0) &&
            value != 0) {
            flags->put_int(checksums::Name{flag->name}, 1);
        }
    }
    if (s.own_stats) {
        take_stats(stats, s.stats);
    }
}

bool cfunc_can_import_save(script::Struct* params, script::Context /*context*/)
{
    return !career_import::find_save(import_spec(career_param(params))).empty();
}

bool cfunc_import_save(script::Struct* params, script::Context context)
{
    static const uint32_t kGoalPointsKey = name_hash("goal_points");
    static const uint32_t kTotalKey = name_hash("total_goal_points");
    static const uint32_t kPerGoal = name_hash("per_goal");
    const uint32_t career = career_param(params);
    script::Struct* spec = import_spec(career);
    const std::string path = career_import::find_save(spec);
    if (path.empty()) {
        get_log("ported career %08x: no save to import", career);
        return false;
    }
    std::string text;
    career_import::Imported imported;
    std::string why;
    if (!fs::read_text(path, &text) ||
        !career_import::read(spec, career_entry(career),
                             std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), text.size()),
                             &imported, &why)) {
        get_log("ported career %08x: ERROR - %s not imported: %s", career, path.c_str(), why.empty() ? "unread" : why.c_str());
        return false;
    }
    cfunc_begin(params, context);
    cfunc_reset(params, context);
    State& s = state();
    if (s.career != career) {
        return false;
    }
    // (round PERSKATER: the save's skater chosen first - the bindings put it in place -, its part the live one)
    const int bound = career_profile::overlay_bindings(imported.profile.get());
    if (keeps_per_skater() && career_profile::current_skater() != 0U) {
        s.skater = career_profile::current_skater();
    }
    Progress progress;
    progress.goals->append_structure_if_any(imported.goals.get());
    progress.beaten = imported.goals_beaten;
    int per_goal = 0;
    career_entry(career)->fetch_int_value(kPerGoal, &per_goal, 0);
    progress.points = imported.goals_beaten * per_goal;
    progress.total_points = progress.points;
    imported.params->fetch_int_value(kGoalPointsKey, &progress.points, 0);
    imported.params->fetch_int_value(kTotalKey, &progress.total_points, 0);
    put(progress);
    for (const auto& [goal, medal] : imported.rewarded) {
        s.rewards.put(goal, medal);
    }
    for (const uint32_t flag : imported.flags) {
        s.flags->put_int(checksums::Name{flag}, 1);
    }
    // (round PERSKATER: a goal tier the save had open - THPS4's proChallengesUnlocked / isPro, the import's params under
    // the tier's open_flag)
    for (int tier = 1; tier_entry(tier) != nullptr; ++tier) {
        uint32_t flag = 0;
        int open = 0;
        if (tier_entry(tier)->read_hash_value(kOpenFlag, &flag, 0) && flag != 0U &&
            imported.params->fetch_int_value(flag, &open, 0) && open != 0) {
            s.flags->put_int(checksums::Name{flag}, 1);
        }
    }
    imported.params->fetch_int_value(kCashKey, &s.cash, 0);
    if (s.own_stats && !imported.stats->is_vacant()) {
        put_stats(imported.stats.get(), s.stats);
    }
    const size_t others = import_other_skaters(imported, per_goal);
    script::Struct* defaults = nullptr;
    career_entry(career)->read_sub_struct(kSkaterProfile, &defaults, 0);
    const int kept = career_profile::keep_to_career_tricks(defaults);
    for (const std::string& note : imported.notes) {
        get_log("ported career %08x: import - %s", career, note.c_str());
    }
    get_log("ported career %08x: imported %s - %d goals won, %zu flags, %d goal points (%d earned), $%d, stats %s, %d "
            "skaters' bindings (%d not the career's tricks replaced), %s chosen; %zu other skaters' own careers",
            career, path.c_str(), imported.goals_beaten, imported.flags.size(), progress.points, progress.total_points,
            s.cash, s.own_stats ? stats_text(imported.stats.get(), s.stats).c_str() : "(none of its own)", bound, kept,
            script::find_checksum_name_or_unknown(career_profile::current_skater()), others);
    write_file();
    career_profile::refresh_skater();
    modules::career_hud::refresh();
    return true;
}

bool cfunc_reset_level_goals(script::Struct* /*params*/, script::Context /*context*/)
{
    State& s = state();
    if (s.career == 0U) {
        return false;
    }
    goals::GoalManager* manager = goals::get_objective_board();
    std::vector<uint32_t> ids;
    for (int i = 0; i < manager->goals().num(); ++i) {
        if (goals::Objective* goal = manager->goals().get_by_index(i)) {
            ids.push_back(goal->get_objective_key());
        }
    }
    // (the level's goals dropped without their states saved - as a level's Cleanup drops them -, then their saved
    // states: the level's next load creates them as on a first visit. What the career keeps - its reward record, its
    // points, the goals beaten counted, its flags (levels opened, stat points picked up) - is not touched)
    manager->disengage_every_objective(false);
    manager->wipe_objectives();
    int rewarded = 0;
    for (const uint32_t id : ids) {
        manager->goal_data()->erase_module(id);
        rewarded += s.rewards.given(id) ? 1 : 0;
    }
    write_file();
    get_log("ported career %08x: the level's %zu goals reset (%d of them rewarded before - not again)", s.career,
            ids.size(), rewarded);
    return true;
}

bool cfunc_unset_goal(script::Struct* params, script::Context /*context*/)
{
    static const uint32_t kPerGoal = name_hash("per_goal");
    State& s = state();
    uint32_t id = 0;
    params->read_hash_value(kName, &id, 0);
    if (s.career == 0U || id == 0U) {
        return false;
    }
    goals::GoalManager* manager = goals::get_objective_board();
    bool beaten = false;
    if (goals::Objective* goal = manager->get_goal(id, 0)) {
        beaten = goal->un_beat();
    }
    script::Struct* saved = nullptr;
    int was = 0;
    if (manager->goal_data()->read_sub_struct(id, &saved, 0) && saved != nullptr &&
        saved->fetch_int_value(kHasBeaten, &was, 0) && was != 0) {
        beaten = true;
    }
    manager->goal_data()->erase_module(id);
    // (round CAREERSHOP4) Its game's unset makes the goal not won in the career - its game kept one state per goal, which
    // its level list and its run's end screen both read (THPS3's level menu and its end-of-run goals list): the reward
    // record forgets it too, or the level list (ever_won) kept counting a goal the run's end screen showed open
    // (Foundry 9/9 there, 0/9 at the run's end after THPS3's Reset Level Goals). Won again, it pays again, as in its game.
    const bool rewarded = s.rewards.forget(id);
    if (rewarded && !beaten) {
        write_file();
    }
    if (beaten) {
        int per_goal = 0;
        if (script::Struct* entry = career_entry(s.career)) {
            entry->fetch_int_value(kPerGoal, &per_goal, 0);
        }
        --manager->goals_beaten();
        manager->objective_score() -= per_goal;
        manager->total_goal_points() -= per_goal;
        write_file();
        modules::career_hud::refresh();
    }
    get_log("ported career %08x: goal %08x unset%s%s", s.career, id, beaten ? "" : " - it wasn't beaten",
            rewarded ? ", its rewards to be given again" : "");
    return beaten;
}

// (round C4CASH) The career's money: THPS4's goals pay it (goal_give_rewards - the engine's reward struct carries `cash`
// from a goal's reward_cash) and its cash icons (the level's pick-ups). Added once and saved at once; the overlay's
// ported_career_show_cash then redraws the HUD's cash.
bool cfunc_add_cash(script::Struct* params, script::Context /*context*/)
{
    int amount = 0;
    params->fetch_int_value(0U, &amount, 1);
    return add_cash(amount);
}

bool add_cash(int amount)
{
    State& s = state();
    if (s.career == 0U || amount <= 0) {
        return false;
    }
    s.cash += amount;
    int earned = 0;
    s.extras->fetch_int_value(kCashEarnedKey, &earned, 0);
    s.extras->put_int(checksums::Name{kCashEarnedKey}, earned + amount);
    get_log("ported career %08x: $%d added - $%d now", s.career, amount, s.cash);
    write_file();
    if (script::script_exists(kShowCashScript)) {
        script::launch_script(kShowCashScript, nullptr, nullptr, false, nullptr);
    }
    return true;
}

// (round C4CASHLVL) PortedCareer_SpendCash <amount> [flag=<name>] - condition: the career has the money. Spends it (one
// write, with the flag when given: a level bought in the career's list - THPS4's Carnival and Chicago, $15000 each, from
// its secrets shop's price list) and redraws the HUD's cash; with less cash than the amount nothing happens and it is false.
bool cfunc_spend_cash(script::Struct* params, script::Context /*context*/)
{
    State& s = state();
    int amount = 0;
    params->fetch_int_value(0U, &amount, 1);
    if (s.career == 0U || amount <= 0 || s.cash < amount) {
        get_log("ported career %08x: $%d not spent - $%d in hand", s.career, amount, s.cash);
        return false;
    }
    s.cash -= amount;
    const uint32_t flag = flag_param(params);
    if (flag != 0U) {
        s.flags->put_int(checksums::Name{flag}, 1);
    }
    get_log("ported career %08x: $%d spent%s - $%d left", s.career, amount, flag != 0U ? " (a level bought)" : "", s.cash);
    write_file();
    if (script::script_exists(kShowCashScript)) {
        script::launch_script(kShowCashScript, nullptr, nullptr, false, nullptr);
    }
    return true;
}

bool add_debug_cash(int amount)
{
    State& s = state();
    if (s.career == 0U || amount <= 0 || !read_progress().value_or(CareerProgress{}).has_cash) {
        return false;
    }
    s.cash += amount;
    get_log("ported career %08x: debug cash hotkey - $%d added, $%d now", s.career, amount, s.cash);
    write_file();
    if (script::script_exists(kShowCashScript)) {
        script::launch_script(kShowCashScript, nullptr, nullptr, false, nullptr);
    }
    return true;
}

int career_cash() { return state().cash; }

// The career's money into the script's `cash` (the way GoalManager_GetNumberOfGoalPoints gives goal_points).
bool cfunc_get_cash(script::Struct* params, script::Context context)
{
    // (round CAREERUI: `total` - the cash ever earned, as THPS4's GoalManager_GetCash total)
    static const uint32_t kTotal = name_hash("total");
    int cash = state().cash;
    if (params->has_bare_flag(kTotal)) {
        cash = 0;
        state().extras->fetch_int_value(kCashEarnedKey, &cash, 0);
    }
    context.args()->put_int(checksums::Name{kCashKey}, cash);
    // (round CAREERHUD: true only for a career with money - its entry's goal_cash -, the condition the HUD's cash panel
    // is made on; THPS3's career, which has none, showed THPS4's CASH / PRO PTS. panel)
    script::Struct* entry = active_entry();
    return entry != nullptr && entry->has_entry_named(kGoalCash);
}

// (round C4REPLAY) Whether a goal can be started from the pause menu's VIEW GOALS (REPLAY GOAL until round C4SPINE): a ported career is running, no
// network game, no competition under way (its heats are a run of their own) and the goal manager lets a goal start (it
// doesn't while a goal's start is being played).
static bool can_replay_goals()
{
    if (state().career == 0U || online::online_hub()->in_net_game()) {
        return false;
    }
    goals::GoalManager* manager = goals::get_objective_board();
    return manager->start_allowed() && manager->get_active_competition() == nullptr;
}

bool cfunc_can_replay_goals(script::Struct* /*params*/, script::Context /*context*/) { return can_replay_goals(); }

// A goal VIEW GOALS can start: unlocked (THPS4's own unlock rules - the goal manager's latch) and found - beaten, or
// seen at its giver (the goals screen's NOT FOUND ones are not offered yet).
static goals::Objective* replayable_goal(uint32_t id)
{
    if (id == 0U || !can_replay_goals()) {
        return nullptr;
    }
    goals::Objective* goal = goals::get_objective_board()->goals().get_pull(id);
    return goal != nullptr && !goal->is_latched() && (goal->has_won() || goal->has_seen()) ? goal : nullptr;
}

static uint32_t goal_name_param(script::Struct* params)
{
    static const uint32_t kNameParam = name_hash("name");
    uint32_t id = 0;
    params->read_hash_value(kNameParam, &id, 0);
    return id;
}

// PortedCareer_CanReplayGoal name=<goal id> - condition: the goal can be replayed now (the goal list shows the others
// as locked / not found, not focusable).
bool cfunc_can_replay_goal(script::Struct* params, script::Context /*context*/)
{
    return replayable_goal(goal_name_param(params)) != nullptr;
}

// PortedCareer_PickReplayGoal name=<goal id>: the goal the pause menu's VIEW GOALS chose becomes the career's last goal,
// so the game's own retry (the career's RetryCurrentGoal: required tricks, every goal deactivated, the goal started
// again by the same path as RETRY LAST GOAL) starts it. False - nothing changed - when it can't be replayed now. The
// reward record (ported_career_goal_won) is not touched: a goal that gave its rewards doesn't give them again.
bool cfunc_pick_replay_goal(script::Struct* params, script::Context /*context*/)
{
    const uint32_t id = goal_name_param(params);
    goals::Objective* goal = replayable_goal(id);
    if (goal == nullptr) {
        get_log("ported career: replay of goal %08x refused (not now, locked, not found or no such goal)", id);
        return false;
    }
    goals::get_objective_board()->set_previous_objective(id);
    get_log("ported career: goal %08x chosen to replay (%s)", id, goal->has_won() ? "beaten" : "not beaten");
    return true;
}

bool cfunc_goal_ever_won(script::Struct* params, script::Context /*context*/)
{
    static const uint32_t kNameParam = name_hash("name");
    uint32_t goal = 0;
    params->read_hash_value(kNameParam, &goal, 0);
    return goal != 0U && ever_won(goal);
}

// A career node made a level node's form, as add_node_array does to a node array's nodes: position= becomes pos= with
// z negated.
void as_level_node(script::Struct* node)
{
    script::VectorValue position = {.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    if (node->fetch_vec(kPosition, &position, 0)) {
        node->erase_module(kPosition);
        node->put_vec3(checksums::Name{kPos}, {.x = position.x, .y = position.y, .z = -position.z});
    }
}

// What PreloadModels did for the level's nodes before the career's were added (round FLOATS): the vehicles' and game
// objects' models with their collision - a model's collision is loaded nowhere else, and a career Vehicle of a model no
// level node used was made without any (College's parade floats, which the skater fell through). After the prefixes
// are made: a vehicle model's .qb loaded here is a node array whose loading frees the .qb names' table
// (NodeTableResource::finish_loading) that the career's prefixes are cut from.
static void preload_models(const std::vector<script::Struct*>& nodes)
{
    for (script::Struct* node : nodes) {
        commands::preload_node_model(node);
    }
}

bool cfunc_add_nodes(script::Struct* params, script::Context /*context*/)
{
    commands::note_nodes_added(); // (round RESUMELIVE)
    uint32_t global = 0;
    params->read_hash_value(kNodes, &global, 0);
    script::Array* source = global != 0U ? script::fetch_list(global) : nullptr;
    script::Array* nodes = level_nodes::get_node_owner_nodes();
    level_nodes::NodeManager* manager = level_nodes::node_manager_instance().get();
    if (state().career == 0U || !source || !nodes || !manager) {
        get_log("ported career: PortedCareer_AddNodes %08x - no career, nodes or level node array: nothing added", global);
        return false;
    }
    // (the level's node array: the owner's - its name is the node manager's entry holding the owner's array. Not the
    // last array added, as AddGoalEditorNodesToLevelNodeArray takes it (park_editing/goal_editor_nodes.cpp): a ported
    // level's vehicle models load node arrays of their own after the level's - CAREER4c, College's veh_*.qb - and the
    // nodes hashed under one of those were looked up past its end)
    uint32_t array_name = 0;
    for (uint32_t i = 0; i < manager->num(); ++i) {
        if (core::at(manager->arrays(), i).node_entries_ == nodes) {
            array_name = core::at(manager->arrays(), i).label_;
        }
    }
    if (array_name == 0U) {
        get_log("ported career: PortedCareer_AddNodes %08x - the level's node array isn't the node manager's: nothing "
                "added",
                global);
        return false;
    }
    uint32_t count = nodes->extent();
    const uint32_t first_added = count;
    std::vector<script::Struct*> added;
    added.reserve(source->extent());
    uint32_t replaced = 0;
    std::vector<script::Struct*> preload; // (the added and the replaced nodes: preload_models below)
    for (uint32_t i = 0; i < source->extent(); ++i) {
        script::Struct* from = source->struct_at(i);
        uint32_t name = 0;
        from->read_hash_value(kName, &name, 0);
        if (name == 0U) {
            get_log("ported career: career node %u has no name - left out", i);
            continue;
        }
        // (career-framework R7, CAREER3c: a career node of a name the level has replaces that node in place - the same
        // structure at the same index, so the hash and the links to and from it stay (links are names once a node array
        // is loaded: NodeManager::resolve_links). The converter writes such copies only for nodes the career changes -
        // THPS3's goal peds with their own TriggerScripts in place of free skate's ped AI. Free skate and network games
        // never load the career .qb.)
        if (script::Struct* there = manager->fetch_vertex(name, false)) {
            there->get_clear();
            there->append_structure_if_any(from);
            as_level_node(there);
            preload.push_back(there); // (its model may not be the level node's)
            ++replaced;
            get_log("ported career: career node %08x replaces the level's", name);
            continue;
        }
        added.push_back(from);
    }
    if (added.empty()) {
        script::free_script_checksum_names();
        if (replaced != 0U) {
            objects::PathManager::sole()->number_paths();
        }
        preload_models(preload);
        get_log("ported career: %u level nodes replaced, none added", replaced);
        return true;
    }
    if (count == 0U) {
        nodes->configure_size_kind(static_cast<uint32_t>(added.size()), script::QbValueKind::kStruct);
    } else {
        nodes->rescale(count + static_cast<uint32_t>(added.size()));
    }
    for (script::Struct* from : added) {
        gsl::owner<script::Struct*> node = script::new_struct(); // (the node array's from now on)
        node->append_structure_if_any(from);
        as_level_node(node);
        nodes->set_cell(count, script::Cell::of(node));
        manager->hash_node_in(checksums::Name{array_name}, count, node);
        preload.push_back(node);
        ++count;
    }
    // (Create / Kill prefix= look the names up in the array's prefix tables: the added nodes get a table of their own,
    // the level's is kept - a replaced node has the name and the index it had. Round SUBHOUSES: the level's table made
    // again here lost every level name whose text the script tables no longer hold - Suburbia's career `Kill
    // prefix="BOARDED_"` found nothing and the houses stayed boarded)
    // (round C4CAR: the prefixes are cut from the nodes' names in the .qb names' table - a level's node array keeps
    // its file's names there while its prefixes are made (NodeTableResource::finish_loading); the career's file keeps
    // its own the same way: LoadQB "<career qb>" KeepNames just before this. A file loaded without them gave its nodes
    // no prefixes at all: College's `create prefix="TRG_Gap3_Car_Viper"` made no car, `TRG_GAP3_Thief` no thieves)
    uint32_t unnamed = 0;
    for (script::Struct* node : added) {
        uint32_t name = 0;
        node->read_hash_value(kName, &name, 0);
        const char* text = script::find_script_checksum_name(name);
        if (!text || *text == '\0') {
            ++unnamed;
        }
    }
    if (unnamed != 0U) {
        get_log("ported career: PortedCareer_AddNodes %08x - %u of the %zu career nodes have no name in the .qb names' "
                "table (the career's file not loaded with LoadQB KeepNames): Create / Kill prefix= won't find them",
                global, unnamed, added.size());
    }
    level_nodes::add_node_array_prefixes(array_name, first_added);
    script::free_script_checksum_names(); // (as finish_loading does once a node array's prefixes are made)
    objects::PathManager::sole()->number_paths();
    preload_models(preload);
    get_log("ported career: %zu career nodes added to the level's node array (%u nodes now), %u level nodes replaced",
            added.size(), count, replaced);
    // (what the career costs the script pools and heaps, its .qb and nodes loaded: the same lines start_level logs
    // for a level - tools/game/heap_report.ts reads them)
    script::log_script_pool_use("in the ported career's level");
    memory::log_memory_use("in the ported career's level");
    return true;
}

// --- (round CAREERUI) what the career's screens show besides the counts --------------------------------------------------

namespace {

const uint32_t kLevelKey = name_hash("level");
const uint32_t kLoadScriptKey = name_hash("load_script");
const uint32_t kTitleKey = name_hash("title");
const uint32_t kLevelsKey = name_hash("levels");
const uint32_t kCompetitionKey = name_hash("competition");

// Whether a career flag is set.
bool flag_set(uint32_t flag)
{
    int value = 0;
    return flag != 0U && state().flags->fetch_int_value(bit_flag(state().career, flag), &value, 0) && value != 0;
}

// The level of `levels` whose `level` is `name` (a unlock rule's from / open_levels name), null: none.
script::Struct* level_named(script::Array* levels, const char* name)
{
    for (uint32_t i = 0; levels != nullptr && name != nullptr && i < levels->extent(); ++i) {
        script::Struct* level = levels->struct_at(i);
        const char* own = nullptr;
        if (level != nullptr && level->fetch_text(kLevelKey, &own, 0) && own != nullptr &&
            checksums::hash_from_text(own) == checksums::hash_from_text(name)) {
            return level;
        }
    }
    return nullptr;
}

// The goals won (ever: ported_career_level_open counts them so) over the levels a rule part names (`from`), and whether
// those levels are all competitions (then each goal won is a medal - THPS3's).
struct WonOver {
    int won = 0;
    bool competitions = true;
};
WonOver won_over(script::Array* levels, script::Array* from)
{
    WonOver out;
    out.competitions = from != nullptr && from->extent() > 0U;
    for (uint32_t i = 0; from != nullptr && i < from->extent(); ++i) {
        script::Struct* level = level_named(levels, from->fetch_text(i));
        if (level == nullptr) {
            continue;
        }
        int competition = 0;
        level->fetch_int_value(kCompetitionKey, &competition, 0);
        out.competitions = out.competitions && competition != 0;
        script::Array* goal_ids = nullptr;
        level->fetch_list(kGoals, &goal_ids, 0);
        for (uint32_t g = 0; goal_ids != nullptr && g < goal_ids->extent(); ++g) {
            out.won += ever_won(goal_ids->fetch_part(g)) ? 1 : 0;
        }
    }
    return out;
}

// One part of a closed level's unlock rule (unlock=goals / levels_open / points / cash) put into its reasons.
void reason_of_part(script::Struct* part, script::Array* levels, LevelProgress* row)
{
    static const uint32_t kUnlock = name_hash("unlock");
    static const uint32_t kGoalsKind = name_hash("goals");
    static const uint32_t kLevelsOpenKind = name_hash("levels_open");
    static const uint32_t kCashKind = name_hash("cash");
    static const uint32_t kGoalsNeeded = name_hash("goals_needed");
    static const uint32_t kFrom = name_hash("from");
    static const uint32_t kOpenLevels = name_hash("open_levels");
    static const uint32_t kOpenFlagOfLevel = name_hash("flag");
    uint32_t kind = 0;
    part->read_hash_value(kUnlock, &kind, 0);
    if (kind == kGoalsKind) {
        int needed = 0;
        part->fetch_int_value(kGoalsNeeded, &needed, 0);
        script::Array* from = nullptr;
        part->fetch_list(kFrom, &from, 0);
        const WonOver over = won_over(levels, from);
        const int left = std::max(0, needed - over.won);
        if (over.competitions) {
            if (left >= row->medals_needed) {
                row->medals_needed = left;
                row->medals_rule = needed;
            }
        } else {
            row->goals_needed = std::max(row->goals_needed, left);
        }
    } else if (kind == kLevelsOpenKind) {
        script::Array* names = nullptr;
        part->fetch_list(kOpenLevels, &names, 0);
        for (uint32_t i = 0; names != nullptr && i < names->extent(); ++i) {
            script::Struct* level = level_named(levels, names->fetch_text(i));
            uint32_t flag = 0;
            const char* title = nullptr;
            if (level != nullptr && level->read_hash_value(kOpenFlagOfLevel, &flag, 0) && !flag_set(flag) &&
                level->fetch_text(kTitleKey, &title, 0) && title != nullptr) {
                row->levels_first.emplace_back(title);
            }
        }
    } else if (kind == kCashKind) {
        row->in_shop = active_entry() != nullptr && active_entry()->has_entry_named(name_hash("shop"));
    }
}

// How many of a level's flag list (`key`: stat_points, cash_icons) are set.
void count_flags(script::Struct* level, uint32_t key, int* got, int* total)
{
    script::Array* flags = nullptr;
    if (!level->fetch_list(key, &flags, 0) || flags == nullptr) {
        return;
    }
    *total = static_cast<int>(flags->extent());
    for (uint32_t i = 0; i < flags->extent(); ++i) {
        *got += flag_set(flags->fetch_part(i)) ? 1 : 0;
    }
}

// A goal list's goals (`ids`) as a set.
std::vector<uint32_t> ids_of(script::Array* ids)
{
    std::vector<uint32_t> out;
    for (uint32_t i = 0; ids != nullptr && i < ids->extent(); ++i) {
        out.push_back(ids->fetch_part(i));
    }
    return out;
}

} // namespace

static void describe_level(script::Struct* level, script::Array* levels, LevelProgress* row)
{
    static const uint32_t kUnlock = name_hash("unlock");
    static const uint32_t kAll = name_hash("all");
    static const uint32_t kParts = name_hash("parts");
    static const uint32_t kLockedText = name_hash("locked_text");
    static const uint32_t kStatPoints = name_hash("stat_points");
    static const uint32_t kCashIcons = name_hash("cash_icons");
    static const uint32_t kDeckFlag = name_hash("deck_flag");
    static const uint32_t kTierGoals = name_hash("tier_goals");
    static const uint32_t kTotal = name_hash("total");
    static const uint32_t kFound = name_hash("found");
    State& s = state();
    // why it is closed
    if (!row->open) {
        uint32_t kind = 0;
        level->read_hash_value(kUnlock, &kind, 0);
        script::Array* parts = nullptr;
        if (kind == kAll && level->fetch_list(kParts, &parts, 0) && parts != nullptr) {
            for (uint32_t i = 0; i < parts->extent(); ++i) {
                if (script::Struct* part = parts->struct_at(i)) {
                    reason_of_part(part, levels, row);
                }
            }
        } else {
            reason_of_part(level, levels, row);
        }
        const char* text = nullptr;
        if (!row->levels_first.empty() && level->fetch_text(kLockedText, &text, 0) && text != nullptr) {
            row->locked_text = text;
        }
    }
    // its goals by tier: the main goals alone, and the full count (the tiers whose goals aren't one skater's own -
    // THPS4's num_am_goals / num_goals)
    script::Array* tier_goals = nullptr;
    script::Array* tiers = active_goal_tiers();
    if (tiers != nullptr && level->fetch_list(kTierGoals, &tier_goals, 0) && tier_goals != nullptr) {
        script::Array* goal_ids = nullptr;
        level->fetch_list(kGoals, &goal_ids, 0);
        std::vector<uint32_t> in_tiers;
        std::vector<uint32_t> skater_own;
        for (uint32_t k = 0; k < tier_goals->extent(); ++k) {
            script::Struct* tier_list = tier_goals->struct_at(k);
            script::Array* ids = nullptr;
            if (tier_list == nullptr || !tier_list->fetch_list(kGoals, &ids, 0)) {
                continue;
            }
            const std::vector<uint32_t> listed = ids_of(ids);
            in_tiers.insert(in_tiers.end(), listed.begin(), listed.end());
            script::Struct* tier = tier_entry(static_cast<int>(k) + 1);
            if (tier != nullptr && tier->has_entry_named(kSkaterParam)) {
                skater_own.insert(skater_own.end(), listed.begin(), listed.end());
            }
        }
        row->am_goals_total = 0;
        int full_won = 0;
        int full_total = 0;
        for (uint32_t g = 0; goal_ids != nullptr && g < goal_ids->extent(); ++g) {
            const uint32_t goal = goal_ids->fetch_part(g);
            const bool won = ever_won(goal);
            if (std::ranges::find(skater_own, goal) != skater_own.end()) {
                continue;
            }
            ++full_total;
            full_won += won ? 1 : 0;
            if (std::ranges::find(in_tiers, goal) == in_tiers.end()) {
                ++row->am_goals_total;
                row->am_goals_won += won ? 1 : 0;
            }
        }
        row->goals_won = full_won;
        row->goals_total = full_total;
    }
    // a competition's best medal
    int competition = 0;
    level->fetch_int_value(kCompetitionKey, &competition, 0);
    row->competition = competition != 0;
    if (row->competition) {
        script::Array* goal_ids = nullptr;
        level->fetch_list(kGoals, &goal_ids, 0);
        for (uint32_t g = 0; goal_ids != nullptr && g < goal_ids->extent(); ++g) {
            const int medal = s.rewards.medal(goal_ids->fetch_part(g));
            if (career_rewards::is_medal(medal) && (row->medal == 0 || medal < row->medal)) {
                row->medal = medal;
            }
        }
    }
    count_flags(level, kStatPoints, &row->stat_points_got, &row->stat_points_total);
    count_flags(level, kCashIcons, &row->cash_icons_got, &row->cash_icons_total);
    uint32_t deck = 0;
    if (level->read_hash_value(kDeckFlag, &deck, 0) && deck != 0U) {
        row->deck_known = true;
        row->deck_got = flag_set(deck);
    }
    // its gaps and records, as the career noted them
    uint32_t load = 0;
    level->read_hash_value(kLoadScriptKey, &load, 0);
    script::Struct* gaps = nullptr;
    script::Struct* noted = nullptr;
    if (load != 0U && s.extras->read_sub_struct(kLevelGapsKey, &gaps, 0) && gaps != nullptr &&
        gaps->read_sub_struct(load, &noted, 0) && noted != nullptr) {
        noted->fetch_int_value(kTotal, &row->gaps_total, 0);
        script::Struct* found = nullptr;
        if (noted->read_sub_struct(kFound, &found, 0) && found != nullptr) {
            for (script::Component* gap = found->step_to_entry(nullptr); gap; gap = found->step_to_entry(gap)) {
                ++row->gaps_found;
            }
        }
    }
    script::Struct* records = nullptr;
    script::Struct* mine = nullptr;
    if (load != 0U && s.extras->read_sub_struct(kLevelRecordsKey, &records, 0) && records != nullptr &&
        records->read_sub_struct(load, &mine, 0) && mine != nullptr) {
        row->records.any = true;
        mine->fetch_int_value(name_hash("high_score"), &row->records.high_score, 0);
        mine->fetch_int_value(name_hash("best_combo"), &row->records.best_combo, 0);
        mine->fetch_int_value(name_hash("longest_combo"), &row->records.longest_combo, 0);
        mine->fetch_int_value(name_hash("longest_grind"), &row->records.longest_grind, 0);
        mine->fetch_int_value(name_hash("longest_manual"), &row->records.longest_manual, 0);
        mine->fetch_int_value(name_hash("longest_lip"), &row->records.longest_lip, 0);
    }
}

namespace {

// A roster skater's progress as the career keeps it: the live progress for the skater chosen (or for every skater
// when the career is one for all), else its stashed part.
SkaterProgress progress_of(uint32_t skater, script::Struct* details, script::Array* levels)
{
    static const uint32_t kIsSecret = name_hash("is_secret");
    static const uint32_t kDisplayName = name_hash("display_name");
    State& s = state();
    SkaterProgress out;
    out.name = skater;
    const char* display = nullptr;
    if (details != nullptr && details->fetch_text(kDisplayName, &display, 0) && display != nullptr) {
        out.display = display;
    }
    out.secret = details != nullptr && details->has_entry_named(kIsSecret);
    out.current = skater == career_profile::current_skater();
    const auto stashed = s.skaters.find(skater);
    const bool own = keeps_per_skater() && !out.current;
    const career_rewards::Record* record =
        own ? (stashed != s.skaters.end() ? &stashed->second.rewards : nullptr) : &s.rewards;
    static const career_rewards::Record kNone;
    if (record == nullptr) {
        record = &kNone;
    }
    for (uint32_t i = 0; levels != nullptr && i < levels->extent(); ++i) {
        script::Struct* level = levels->struct_at(i);
        if (level == nullptr) {
            continue;
        }
        int competition = 0;
        level->fetch_int_value(kCompetitionKey, &competition, 0);
        script::Array* goal_ids = nullptr;
        level->fetch_list(kGoals, &goal_ids, 0);
        int best = 0;
        // (round B17FIX: with progress per skater, the skater-own tiers' goals counted below, its own one; with one
        // career for all - THPS4's - every skater's among the goals: round T4MINI2, cfunc_get_goal_total)
        const std::vector<uint32_t> skaters_own =
            s.per.progress ? skater_own_goals(level) : std::vector<uint32_t>{};
        for (uint32_t g = 0; goal_ids != nullptr && g < goal_ids->extent(); ++g) {
            const uint32_t goal = goal_ids->fetch_part(g);
            if (std::ranges::find(skaters_own, goal) != skaters_own.end()) {
                continue;
            }
            const bool won = own ? record->given(goal) : ever_won(goal);
            if (competition != 0) {
                const int medal = record->medal(goal);
                if (career_rewards::is_medal(medal) && (best == 0 || medal < best)) {
                    best = medal;
                }
            } else {
                ++out.goals_total;
                out.goals_won += won ? 1 : 0;
            }
        }
        const char* title = nullptr;
        if (competition != 0 && level->fetch_text(kTitleKey, &title, 0) && title != nullptr) {
            out.medals.emplace_back(title, best);
        }
    }
    // its own tier goal (a tier with skater_param: THPS4's pro challenge) - complete when marked
    script::Array* tiers = active_goal_tiers();
    for (uint32_t k = 0; tiers != nullptr && k < tiers->extent(); ++k) {
        script::Struct* tier = tiers->struct_at(k);
        if (tier != nullptr && tier->has_entry_named(kSkaterParam) && !out.secret) {
            int marked = 0;
            out.own_goal = s.marks->fetch_int_value(skater, &marked, 0) && marked != 0 ? 1 : 0;
            if (s.per.progress) {
                ++out.goals_total; // (round B17FIX: its own goal of the tier among its goals)
                out.goals_won += out.own_goal;
            }
        }
    }
    return out;
}

} // namespace

static void describe_career(script::Struct* entry, script::Array* levels, CareerProgress* progress)
{
    static const uint32_t kPointsToOpen = name_hash("points_to_open");
    static const uint32_t kPlaces = name_hash("places");
    static const uint32_t kPointsKey = name_hash("points");
    State& s = state();
    goals::GoalManager* manager = goals::get_objective_board();
    progress->total_goal_points = manager->total_goal_points();
    s.extras->fetch_int_value(kCashEarnedKey, &progress->cash_earned, 0);
    // the tiers
    script::Array* tiers = active_goal_tiers();
    for (uint32_t k = 0; tiers != nullptr && k < tiers->extent(); ++k) {
        script::Struct* tier = tiers->struct_at(k);
        if (tier == nullptr) {
            continue;
        }
        TierProgress row;
        const char* title = nullptr;
        if (tier->fetch_text(kTitleKey, &title, 0) && title != nullptr) {
            row.title = title;
        }
        row.open = tier_open(static_cast<int>(k) + 1);
        progress->tiers.push_back(row);
        if (tier->has_entry_named(kSkaterParam)) {
            // the skater chosen's own goal of the tier (THPS4's pro challenge on its level select)
            ProChallenge& pro = progress->pro_challenge;
            pro.has = true;
            pro.open = row.open;
            int marked = 0;
            pro.done = s.marks->fetch_int_value(career_profile::current_skater(), &marked, 0) && marked != 0;
            int points = 0;
            tier->fetch_int_value(kPointsToOpen, &points, 0);
            pro.points_to_go = std::max(0, points - progress->total_goal_points);
            script::Struct* places = nullptr;
            const char* where = nullptr;
            if (tier->read_sub_struct(kPlaces, &places, 0) && places != nullptr &&
                places->fetch_text(career_profile::current_skater(), &where, 0) && where != nullptr) {
                pro.where = where;
            }
        }
    }
    progress->pro = !progress->tiers.empty() && progress->tiers.back().open;
    (void)kPointsKey;
    (void)entry;
    // the roster
    objects::ProfileRoster* roster = objects::profile_roster();
    for (int i = 0; roster != nullptr && i < roster->templates().num(); ++i) {
        // (by its key in the roster - what the skater select's items and get_template name it by; its info's name
        // differs for some skaters - THPS3's custom skater)
        uint32_t key = 0;
        objects::RiderIdentity* profile = roster->templates().get_by_index(i, &key);
        if (profile == nullptr) {
            continue;
        }
        SkaterProgress one = progress_of(key, profile->details_params(), levels);
        if (one.current) {
            progress->skater = one.display;
            progress->pro_challenge.pro = one.display;
        }
        progress->skaters.push_back(std::move(one));
    }
}

std::optional<CareerShop> read_shop()
{
    static const uint32_t kShop = name_hash("shop");
    static const uint32_t kLists = name_hash("lists");
    static const uint32_t kItems = name_hash("items");
    static const uint32_t kName2 = name_hash("name2");
    static const uint32_t kTotalCash = name_hash("total_cash");
    static const uint32_t kPrice = name_hash("price");
    static const uint32_t kDescription = name_hash("description");
    static const uint32_t kKind = name_hash("kind");
    static const uint32_t kNone = name_hash("none");
    script::Struct* entry = active_entry();
    script::Struct* shop = nullptr;
    if (entry == nullptr || !entry->read_sub_struct(kShop, &shop, 0) || shop == nullptr) {
        return std::nullopt;
    }
    State& s = state();
    CareerShop out;
    out.cash = s.cash;
    int earned = 0;
    s.extras->fetch_int_value(kCashEarnedKey, &earned, 0);
    const char* text = nullptr;
    if (shop->fetch_text(kTitleKey, &text, 0) && text != nullptr) {
        out.title = text;
    }
    script::Array* lists = nullptr;
    shop->fetch_list(kLists, &lists, 0);
    for (uint32_t k = 0; lists != nullptr && k < lists->extent(); ++k) {
        script::Struct* list = lists->struct_at(k);
        if (list == nullptr) {
            continue;
        }
        ShopList one;
        if (list->fetch_text(kTitleKey, &text, 0) && text != nullptr) {
            one.title = text;
        }
        script::Array* items = nullptr;
        list->fetch_list(kItems, &items, 0);
        for (uint32_t n = 0; items != nullptr && n < items->extent(); ++n) {
            script::Struct* item = items->struct_at(n);
            if (item == nullptr) {
                continue;
            }
            ShopItem row;
            if (item->fetch_text(name_hash("name"), &text, 0) && text != nullptr) {
                row.name = text;
            }
            item->fetch_int_value(kPrice, &row.price, 0);
            if (item->fetch_text(kDescription, &text, 0) && text != nullptr) {
                row.description = text;
            }
            uint32_t kind = 0;
            item->read_hash_value(kKind, &kind, 0);
            uint32_t flag = 0;
            row.bought = item->read_hash_value(kFlag, &flag, 0) && flag_set(flag);
            int total = 0;
            const bool short_of = item->fetch_int_value(kTotalCash, &total, 0) && earned < total;
            if (short_of && item->fetch_text(kName2, &text, 0) && text != nullptr) {
                row.name = text;
            }
            row.for_sale = kind != kNone && !row.bought && !short_of;
            one.items.push_back(std::move(row));
        }
        out.lists.push_back(std::move(one));
    }
    return out;
}

std::optional<SkaterProgress> skater_progress(uint32_t skater)
{
    const std::optional<CareerProgress> progress = read_progress();
    if (!progress) {
        return std::nullopt;
    }
    for (const SkaterProgress& one : progress->skaters) {
        if (one.name == skater) {
            return one;
        }
    }
    return std::nullopt;
}

namespace {

using RunValues = std::array<std::pair<const char*, int>, 6>;

// The run's values a level's records keep (LevelRecords' fields), from the home skater's score and balance tricks;
// none without a skater.
std::optional<RunValues> run_values()
{
    static const uint32_t kBalance = 0x589E5FB3; // SkaterBalanceTrick
    objects::Rider* skater = modules::Skate::sole()->get_home_rider();
    if (skater == nullptr) {
        return std::nullopt;
    }
    modules::PointTally* score = skater->get_points_total();
    auto* balance = core::down_cast<objects::RiderTeeterMoves>(skater->fetch_module(kBalance));
    const auto hundredths = [](float seconds) { return static_cast<int>(static_cast<double>(seconds) * 100.0); };
    // (round CAREERFIX) longest_combo as THPS3 kept it: the most tricks in one of the run's combos (its score's trick
    // count, the multiplier - 0x00435805 counts each trick, 0x00456300 keeps the most at the combo's end, 0x0043A8A0
    // records it), which its level screen shows as hundredths of a second (0x00445CDF: "Longest combo %3.2f secs")
    return RunValues{{
        {"high_score", score->get_total_score()},
        {"best_combo", score->top_chain()},
        {"longest_combo", score->best_tricks()},
        {"longest_grind", hundredths(balance->grind().best_time())},
        {"longest_manual", hundredths(balance->manual().best_time())},
        {"longest_lip", hundredths(balance->lip().best_time())},
    }};
}

} // namespace

// PortedCareer_RecordRun: the run's records into the loaded career level's (each the best so far), saved.
bool cfunc_record_run(script::Struct* /*params*/, script::Context /*context*/)
{
    State& s = state();
    const uint32_t level = modules::Skate::sole()->pending_level();
    const std::optional<RunValues> values = run_values();
    if (s.career == 0U || career_level(level) == nullptr || !values) {
        return false;
    }
    const RunValues& run = *values;
    script::Struct* all = extras_part(kLevelRecordsKey);
    script::Struct* mine = nullptr;
    if (!all->read_sub_struct(level, &mine, 0) || mine == nullptr) {
        const script::StructPtr made = script::make_struct();
        all->put_sub_struct(level, made.get());
        all->read_sub_struct(level, &mine, 0);
    }
    bool better = false;
    for (const auto& [key, value] : run) {
        int best = 0;
        const bool had = mine->fetch_int_value(name_hash(key), &best, 0);
        if (!had || value > best) {
            mine->put_int(checksums::Name{name_hash(key)}, value);
            better = better || value > best;
        }
    }
    if (better) {
        write_file();
    }
    return true;
}

// --- THPS3's level records (round T3CEND2) - ported_career.h ----------------------------------------------------------

namespace {

constexpr std::size_t kTableEntries = 5;      // (0x00497BC0: each table 5 entries)
constexpr int kTableDefault = 1000;           // (0x004975C0: an entry's value at first)
constexpr const char* kNoInitials = "XXX";    // (0x005C4490: an entry's initials at first, a new entry's)
constexpr const char* kDefaultInitials = "ABC"; // (0x005C455C: DefaultInitials)
constexpr std::size_t kInitialsChars = 3;     // (0x004975A0: three characters kept)
const uint32_t kInitialsKey = name_hash("initials");
const uint32_t kValueKey = name_hash("value");

struct Record {
    std::string initials = kNoInitials;
    int value = 0;
    bool fresh = false;
};
using Table = std::array<Record, kTableEntries>;
// The level's records as THPS3's records module held them (0x00497BC0: the two tables, then the four longest).
struct LevelTables {
    Table high_scores;
    Table best_combos;
    std::array<Record, 4> longest; // grind, manual, lip, combo (UpdateRecords' order)
};
constexpr std::array<const char*, 2> kTableKeys = {"high_scores", "best_combos"};
constexpr std::array<const char*, 4> kLongestKeys = {"longest_grind", "longest_manual", "longest_lip", "longest_combo"};

// The new marks of the last UpdateRecords (THPS3 keeps them with its entries, never saved): the level, the entries.
struct FreshMarks {
    uint32_t level = 0;
    std::array<std::array<bool, kTableEntries>, 2> tables{};
    std::array<bool, 4> longest{};
    bool any = false;
};
FreshMarks& fresh_marks()
{
    static core::NoDestroy<FreshMarks> marks;
    return marks.get();
}

std::string career_initials()
{
    const char* text = nullptr;
    if (state().extras->fetch_text(kInitialsKey, &text, 0) && text != nullptr) {
        return text;
    }
    return kDefaultInitials;
}

script::Struct* level_records_of(uint32_t level, bool make)
{
    script::Struct* all = extras_part(kLevelRecordsKey);
    script::Struct* mine = nullptr;
    if ((!all->read_sub_struct(level, &mine, 0) || mine == nullptr) && make) {
        const script::StructPtr made = script::make_struct();
        all->put_sub_struct(level, made.get());
        all->read_sub_struct(level, &mine, 0);
    }
    return mine;
}

LevelTables read_tables(uint32_t level)
{
    LevelTables tables;
    for (Table* table : {&tables.high_scores, &tables.best_combos}) {
        for (Record& entry : *table) {
            entry.value = kTableDefault;
        }
    }
    script::Struct* mine = level_records_of(level, false);
    const FreshMarks& marks = fresh_marks();
    const bool marked = marks.level == level;
    for (std::size_t t = 0; t < kTableKeys.size(); ++t) {
        Table& table = t == 0 ? tables.high_scores : tables.best_combos;
        script::Struct* saved = nullptr;
        const bool has = mine != nullptr && mine->read_sub_struct(name_hash(core::at(kTableKeys, t)), &saved, 0) && saved;
        for (std::size_t k = 0; k < table.size(); ++k) {
            Record& entry = core::at(table, k);
            script::Struct* row = nullptr;
            if (has && saved->read_sub_struct(name_hash(text::format("rank_%d", static_cast<int>(k) + 1).c_str()), &row, 0) &&
                row != nullptr) {
                const char* initials = nullptr;
                if (row->fetch_text(kInitialsKey, &initials, 0) && initials != nullptr) {
                    entry.initials = initials;
                }
                row->fetch_int_value(kValueKey, &entry.value, 0);
            }
            entry.fresh = marked && core::at(core::at(marks.tables, t), k);
        }
    }
    for (std::size_t k = 0; k < kLongestKeys.size(); ++k) {
        Record& entry = core::at(tables.longest, k);
        if (mine != nullptr) {
            mine->fetch_int_value(name_hash(core::at(kLongestKeys, k)), &entry.value, 0);
            const char* initials = nullptr;
            if (mine->fetch_text(name_hash(text::format("%s_initials", core::at(kLongestKeys, k)).c_str()), &initials, 0) &&
                initials != nullptr) {
                entry.initials = initials;
            }
        }
        entry.fresh = marked && core::at(marks.longest, k);
    }
    return tables;
}

void write_tables(uint32_t level, const LevelTables& tables)
{
    script::Struct* mine = level_records_of(level, true);
    for (std::size_t t = 0; t < kTableKeys.size(); ++t) {
        const Table& table = t == 0 ? tables.high_scores : tables.best_combos;
        const script::StructPtr saved = script::make_struct();
        for (std::size_t k = 0; k < table.size(); ++k) {
            const script::StructPtr row = script::make_struct();
            row->append_word(kInitialsKey, core::at(table, k).initials.c_str());
            row->put_int(checksums::Name{kValueKey}, core::at(table, k).value);
            saved->put_sub_struct(name_hash(text::format("rank_%d", static_cast<int>(k) + 1).c_str()), row.get());
        }
        mine->put_sub_struct(name_hash(core::at(kTableKeys, t)), saved.get());
    }
    for (std::size_t k = 0; k < kLongestKeys.size(); ++k) {
        mine->append_word(name_hash(text::format("%s_initials", core::at(kLongestKeys, k)).c_str()),
                          core::at(tables.longest, k).initials.c_str());
    }
}

// THPS3's 0x00497980: every mark cleared; `value` above the first entry with less, the entries from there moved down
// (the last let go), its initials "XXX", marked. Whether the table took it.
bool table_insert(Table& table, int value)
{
    for (Record& entry : table) {
        entry.fresh = false;
    }
    for (std::size_t i = 0; i < table.size(); ++i) {
        if (core::at(table, i).value < value) {
            for (std::size_t k = table.size() - 1; k > i; --k) {
                core::at(table, k) = core::at(table, k - 1);
            }
            core::at(table, i) = Record{.initials = kNoInitials, .value = value, .fresh = true};
            return true;
        }
    }
    return false;
}

// THPS3's 0x00497720: the value kept when more than the entry's (its initials left), marked; else the mark cleared.
bool longest_beaten(Record& entry, int value)
{
    entry.fresh = entry.value < value;
    if (entry.fresh) {
        entry.value = value;
    }
    return entry.fresh;
}

// THPS3's FUN_004103D0: a number with a comma between each three digits ("1,234,567"; "-" before a negative one).
std::string with_commas(int value)
{
    const std::string digits = std::to_string(value < 0 ? -static_cast<int64_t>(value) : static_cast<int64_t>(value));
    std::string out = value < 0 ? "-" : "";
    for (std::size_t i = 0; i < digits.size(); ++i) {
        out += core::at(digits, i);
        const std::size_t left = digits.size() - i - 1;
        if (left > 0 && left % 3 == 0) {
            out += ',';
        }
    }
    return out;
}

std::string seconds_text(int hundredths) { return text::format("%3.2f secs", static_cast<double>(hundredths) / 100.0); }

} // namespace

bool cfunc_update_records(script::Struct* params, script::Context context)
{
    State& s = state();
    const uint32_t level = modules::Skate::sole()->pending_level();
    const std::optional<RunValues> run = run_values();
    if (s.career == 0U || career_level(level) == nullptr || !run) {
        return false;
    }
    LevelTables tables = read_tables(level); // (before the bests below: the longest are the same values)
    cfunc_record_run(params, context);       // (LevelRecords' bests, which the career's level screens show)
    const auto value_of = [&](const char* key) {
        for (const auto& [name, value] : *run) {
            if (std::string_view(name) == key) {
                return value;
            }
        }
        return 0;
    };
    FreshMarks marks;
    marks.level = level;
    bool any = table_insert(tables.high_scores, value_of("high_score"));
    any = table_insert(tables.best_combos, value_of("best_combo")) || any;
    for (std::size_t k = 0; k < kLongestKeys.size(); ++k) {
        any = longest_beaten(core::at(tables.longest, k), value_of(core::at(kLongestKeys, k))) || any;
    }
    for (std::size_t k = 0; k < kTableEntries; ++k) {
        core::at(core::at(marks.tables, 0), k) = core::at(tables.high_scores, k).fresh;
        core::at(core::at(marks.tables, 1), k) = core::at(tables.best_combos, k).fresh;
    }
    for (std::size_t k = 0; k < kLongestKeys.size(); ++k) {
        core::at(marks.longest, k) = core::at(tables.longest, k).fresh;
    }
    marks.any = any;
    fresh_marks() = marks;
    write_tables(level, tables);
    write_file();
    get_log("ported career %08x: the run's records (UpdateRecords) - %s", s.career, any ? "a new record" : "no new record");
    return true;
}

bool cfunc_new_record(script::Struct* /*params*/, script::Context /*context*/)
{
    const FreshMarks& marks = fresh_marks();
    return state().career != 0U && marks.any && marks.level == modules::Skate::sole()->pending_level();
}

bool cfunc_get_initials(script::Struct* /*params*/, script::Context context)
{
    if (state().career == 0U) {
        return false;
    }
    context.args()->append_word(name_hash("string"), career_initials().c_str());
    return true;
}

bool cfunc_set_initials(script::Struct* params, script::Context /*context*/)
{
    const char* text = nullptr;
    if (state().career == 0U || !params->fetch_text(name_hash("string"), &text, 0) || text == nullptr) {
        return false;
    }
    const std::string initials = std::string(text).substr(0, kInitialsChars);
    state().extras->append_word(kInitialsKey, initials.c_str());
    return true;
}

bool cfunc_update_initials(script::Struct* /*params*/, script::Context /*context*/)
{
    const uint32_t level = modules::Skate::sole()->pending_level();
    if (state().career == 0U || career_level(level) == nullptr) {
        return false;
    }
    LevelTables tables = read_tables(level);
    const std::string initials = career_initials();
    for (Table* table : {&tables.high_scores, &tables.best_combos}) {
        for (Record& entry : *table) {
            if (entry.fresh) {
                entry.initials = initials;
            }
        }
    }
    for (Record& entry : tables.longest) {
        if (entry.fresh) {
            entry.initials = initials;
        }
    }
    write_tables(level, tables);
    write_file();
    return true;
}

std::optional<RunRecords> run_records()
{
    const uint32_t level = modules::Skate::sole()->pending_level();
    const std::optional<RunValues> run = run_values();
    objects::Rider* skater = modules::Skate::sole()->get_home_rider();
    if (state().career == 0U || career_level(level) == nullptr || !run || skater == nullptr) {
        return std::nullopt;
    }
    const auto value_of = [&](const char* key) {
        for (const auto& [name, value] : *run) {
            if (std::string_view(name) == key) {
                return value;
            }
        }
        return 0;
    };
    const LevelTables tables = read_tables(level);
    RunRecords out;
    out.best_combo_tricks = skater->get_points_total()->best_combo_tricks();
    // (GetRecordText's texts 0-6, in statistics_display's order)
    out.statistics = {
        {.label = "Total Score", .value = with_commas(value_of("high_score"))},
        {.label = "High Score", .value = with_commas(tables.high_scores.front().value)},
        {.label = "Longest Grind", .value = seconds_text(value_of("longest_grind"))},
        {.label = "Longest Manual", .value = seconds_text(value_of("longest_manual"))},
        {.label = "Longest Lip", .value = seconds_text(value_of("longest_lip"))},
        {.label = "Longest Combo", .value = text::format("%d tricks", value_of("longest_combo"))},
        {.label = "Best Combo",
         .value = text::format("%s points in %d tricks", with_commas(value_of("best_combo")).c_str(),
                               static_cast<int>(out.best_combo_tricks.size()))},
    };
    // (records_display: the tables' rank, initials and number - 0x0043A7C0 -; the four longest - 0x0043AF30, the combo's
    // 0x0043A7C0: its number of tricks with commas)
    constexpr std::array<const char*, kTableEntries> kRanks = {"1st", "2nd", "3rd", "4th", "5th"};
    for (std::size_t k = 0; k < kTableEntries; ++k) {
        const Record& high = core::at(tables.high_scores, k);
        const Record& combo = core::at(tables.best_combos, k);
        out.high_scores.push_back({.label = core::at(kRanks, k), .initials = high.initials, .value = with_commas(high.value), .fresh = high.fresh});
        out.best_combos.push_back({.label = core::at(kRanks, k), .initials = combo.initials, .value = with_commas(combo.value), .fresh = combo.fresh});
    }
    constexpr std::array<const char*, 4> kLongestLabels = {"Longest Grind", "Longest Manual", "Longest Lip", "Longest Combo"};
    for (std::size_t k = 0; k < kLongestLabels.size(); ++k) {
        const Record& entry = core::at(tables.longest, k);
        out.longest.push_back({.label = core::at(kLongestLabels, k),
                               .initials = entry.initials,
                               .value = k + 1 < kLongestLabels.size() ? seconds_text(entry.value) : with_commas(entry.value),
                               .fresh = entry.fresh});
    }
    return out;
}

// --- the active career's data, scoped (round CAREERMENU) ---------------------------------------------------------------

// (round T4GOALS4) ported_career.h
bool view_goals_counted()
{
    static const uint32_t kViewGoalsCount = name_hash("view_goals_count");
    script::Struct* entry = state().career != 0U ? career_entry(state().career) : nullptr;
    int counted = 1;
    if (entry != nullptr) {
        entry->fetch_int_value(kViewGoalsCount, &counted, 0);
    }
    return counted != 0;
}

std::optional<CareerProgress> read_progress()
{
    State& s = state();
    script::Struct* entry = s.career != 0U ? career_entry(s.career) : nullptr;
    if (!entry) {
        return std::nullopt;
    }
    static const uint32_t kTitle = name_hash("title");
    static const uint32_t kLevels = name_hash("levels");
    static const uint32_t kPerGoal = name_hash("per_goal");
    static const uint32_t kLevelOpen = name_hash("ported_career_level_open");
    static const uint32_t kOpen = name_hash("open");
    static const uint32_t kPointsAvailable = name_hash("points_available");
    CareerProgress progress;
    const char* title = nullptr;
    if (entry->fetch_text(kTitle, &title, 0) && title) {
        progress.title = title;
    }
    entry->fetch_int_value(kPerGoal, &progress.per_goal, 0);
    goals::GoalManager* manager = goals::get_objective_board();
    progress.goal_points = manager->objective_score();
    progress.has_cash = entry->has_entry_named(kGoalCash);
    progress.cash = s.cash;
    progress.own_stats = s.own_stats;
    if (s.own_stats) {
        objects::RiderStoryProgress* info = modules::Skate::sole()->career().get();
        progress.stat_points_left = info->get_info_integer(kPointsAvailable);
    }
    script::Array* levels = nullptr;
    entry->fetch_list(kLevels, &levels, 0);
    // (a level's open test and price are the overlay's scripts over the career's rules: loops over its levels and goals,
    // some 10-20 ms each in the interpreter - a list read every frame took the frame time to 40 ms. Their answers are a
    // function of what they read - each level's flag and the goals ever won - so they are made again only when that
    // changes: `inputs` holds exactly those bits, level by level)
    static const uint32_t kPrice = name_hash("price");
    static const uint32_t kCashPrice = name_hash("cash_price");
    static const uint32_t kPriceScript = name_hash("ported_career_price");
    struct Decided {
        bool open = false;
        int points_price = 0;
    };
    struct Memo {
        uint32_t career = 0;
        std::vector<uint8_t> inputs;
        std::vector<Decided> decided;
    };
    static core::NoDestroy<Memo> memo_holder;
    Memo& memo = memo_holder.get();
    std::vector<uint8_t> inputs;
    for (uint32_t i = 0; levels && i < levels->extent(); ++i) {
        script::Struct* level = levels->struct_at(i);
        if (!level) {
            continue;
        }
        uint32_t flag = 0;
        level->read_hash_value(kFlag, &flag, 0);
        int flag_value = 0;
        inputs.push_back(flag != 0U && s.flags->fetch_int_value(flag, &flag_value, 0) && flag_value != 0 ? 1 : 0);
        script::Array* goal_ids = nullptr;
        level->fetch_list(kGoals, &goal_ids, 0);
        for (uint32_t g = 0; goal_ids && g < goal_ids->extent(); ++g) {
            inputs.push_back(ever_won(goal_ids->fetch_part(g)) ? 1 : 0);
        }
    }
    const bool remade = memo.career != s.career || memo.inputs != inputs;
    if (remade) {
        memo.career = s.career;
        memo.inputs = std::move(inputs);
        memo.decided.clear();
    }
    size_t level_index = 0;
    for (uint32_t i = 0; levels && i < levels->extent(); ++i) {
        script::Struct* level = levels->struct_at(i);
        if (!level) {
            continue;
        }
        LevelProgress row;
        if (level->fetch_text(kTitle, &title, 0) && title) {
            row.title = title;
        }
        script::Array* goal_ids = nullptr;
        level->fetch_list(kGoals, &goal_ids, 0);
        for (uint32_t g = 0; goal_ids && g < goal_ids->extent(); ++g) {
            ++row.goals_total;
            if (ever_won(goal_ids->fetch_part(g))) {
                ++row.goals_won;
            }
        }
        if (remade) {
            // (open as the career's level list decides it: the overlay's ported_career_level_open - its flag, or its
            // unlock rule holding now - called as that list calls it, with the career's levels and the level's own entry;
            // round CAREERLAYOUT: the lock's cost, as the career's level list reads it - the overlay's
            // ported_career_price for points)
            const script::StructPtr params = script::make_struct();
            params->append_array_value(kLevels, levels);
            params->append_structure_if_any(level);
            const script::StructPtr results = script::make_struct();
            if (script::script_exists(kLevelOpen)) {
                script::run_script_once(kLevelOpen, params.get(), nullptr, results.get());
            }
            Decided decided;
            int open = 0;
            results->fetch_int_value(kOpen, &open, 0);
            decided.open = open != 0;
            if (!decided.open && script::script_exists(kPriceScript)) {
                const script::StructPtr priced = script::make_struct();
                script::run_script_once(kPriceScript, params.get(), nullptr, priced.get());
                priced->fetch_int_value(kPrice, &decided.points_price, 0);
            }
            memo.decided.push_back(decided);
        }
        const Decided& decided = core::at(memo.decided, level_index++);
        row.open = decided.open;
        if (!row.open) {
            row.points_price = decided.points_price;
            level->fetch_int_value(kCashPrice, &row.cash_price, 0);
        }
        describe_level(level, levels, &row);
        progress.levels.push_back(std::move(row));
    }
    describe_career(entry, levels, &progress);
    return progress;
}

bool cfunc_career_has(script::Struct* params, script::Context /*context*/)
{
    static const uint32_t kItem = name_hash("item");
    static const uint32_t kProgressItem = name_hash("progress");
    static const uint32_t kStatsItem = name_hash("stats");
    static const uint32_t kResetGoalsItem = name_hash("reset_goals");
    static const uint32_t kIsPortedCareer = name_hash("is_ported_career");
    uint32_t item = 0;
    params->read_hash_value(kItem, &item, 0);
    static const uint32_t kRulesItem = name_hash("rules");
    if (item == kRulesItem) {
        // (round CAREERRULES: CAREER RULES - a ported career whose entry lists rules)
        return state().career != 0U && goals::game_mode()->is_true(kIsPortedCareer) &&
               rules::listed(active_entry()) != nullptr;
    }
    if (!goals::in_career_mode() || (item != kProgressItem && item != kStatsItem && item != kResetGoalsItem)) {
        return false;
    }
    goals::MatchRules* mode = goals::game_mode();
    if (!mode->is_true(kIsPortedCareer)) {
        // (THUG2's story / classic: their own progress and stats, as the game has them; no RESET LEVEL GOALS - their
        // rewards are their saves' own, with no record of what was given)
        return item != kResetGoalsItem;
    }
    if (item == kResetGoalsItem) {
        return state().career != 0U;
    }
    // (a ported career: its own progress screen; stats only when it has its own - else the skater's would be THUG2's)
    State& s = state();
    return s.career != 0U && (item == kProgressItem || s.own_stats);
}

bool stats_in_career()
{
    static const uint32_t kIsClassic = name_hash("is_classic");
    const State& s = state();
    return goals::game_mode()->is_true(kIsClassic) || (s.career != 0U && s.own_stats);
}

bool cfunc_stats_in_career(script::Struct* /*params*/, script::Context /*context*/) { return stats_in_career(); }

// (round CAREERPHYSICS) The skater's stat set's names (ported_career.h stat_names).
script::Array* stat_names()
{
    const State& s = state();
    // (round CAREERRULES: under its THUG2 Physics rule the career's stats are THUG2's - THUG2's rows)
    script::Struct* entry = s.career != 0U && s.own_stats && !rules::on(rules::thug2_physics()) ? career_entry(s.career)
                                                                                              : nullptr;
    script::Array* list = nullptr;
    if (entry == nullptr || !entry->fetch_list(kStatNamesKey, &list, 0) || list == nullptr) {
        list = script::fetch_list(kStatNamesKey);
    }
    return list;
}

// PortedCareer_StatNames: the stats screen's rows as stat_list (stat_names).
bool cfunc_stat_names(script::Struct* /*params*/, script::Context context)
{
    static const uint32_t kStatList = name_hash("stat_list");
    script::Array* list = stat_names();
    if (list == nullptr) {
        return false;
    }
    context.args()->append_array_value(kStatList, list);
    return true;
}

// --- (round CAREERRULES) the CAREER RULES screen's commands --------------------------------------------------------------

namespace {
const uint32_t kRuleParam = name_hash("rule");
uint32_t rule_param(script::Struct* params)
{
    uint32_t rule = 0;
    params->read_hash_value(kRuleParam, &rule, 0);
    return rule;
}
} // namespace

bool cfunc_rule_on(script::Struct* params, script::Context /*context*/)
{
    return state().career != 0U && rules::on(rule_param(params));
}

bool cfunc_set_rule(script::Struct* params, script::Context context)
{
    static const uint32_t kOn = name_hash("on");
    static const uint32_t kPointsReturned = name_hash("points_returned");
    static const uint32_t kRebuildHud = name_hash("rebuild_hud");
    State& s = state();
    const uint32_t rule = rule_param(params);
    if (s.career == 0U || !rules::lists(active_entry(), rule)) {
        get_log("career rules: ERROR - %s isn't a rule of the active career", script::find_checksum_name_or_unknown(rule));
        return false;
    }
    int value = rules::on(rule) ? 0 : 1; // (no on=: the switch flipped)
    params->fetch_int_value(kOn, &value, 0);
    int returned = 0;
    if ((value != 0) != rules::on(rule)) {
        rules::set(rule, value != 0);
        if (rule == rules::thug2_physics()) {
            use_career_physics(s.career);
            if (s.own_stats) {
                std::vector<uint32_t> names;
                std::array<uint32_t, kStatSlots> at{};
                active_stat_set(&names, &at);
                returned = convert_stats(names, at);
                if (returned > 0) {
                    s.stats_to_set = true;
                }
            }
        } else if (rule == rules::thug2_hud()) {
            modules::career_hud::refresh();
            context.args()->put_int(checksums::Name{kRebuildHud}, 1); // (the panel made again by its HUD's scripts)
        }
        write_file();
    }
    context.args()->put_int(checksums::Name{kPointsReturned}, std::max(returned, 0));
    return true;
}

// NOT ORIGINAL (round CAREERSKATER2) - THPS3's / THPS4's skater member IsGrind (THPS3.exe 0x004B1EA5, THPS4.exe
// 0x004D4E15): whether its parameters hold the bare flag Grind - their Grind script's `if IsGrind <type>` (sparks on a
// grind, none on a slide). A command THUG2 hasn't: only the careers' skater scripts call it (the pipeline's
// career_tricks.ts CAREER_ENGINE_COMMANDS keeps their calls).
bool cfunc_is_grind(script::Struct* params, script::Context /*context*/)
{
    static const uint32_t kGrind = name_hash("Grind");
    return params->has_bare_flag(kGrind);
}

bool cfunc_stat_floor(script::Struct* params, script::Context context)
{
    static const uint32_t kStatFloor = name_hash("stat_floor");
    const State& s = state();
    uint32_t stat = 0;
    params->read_hash_value(kName, &stat, 0);
    int floor = 0; // (THUG2's stats screen's: stats_change_menu_left lowers to 0)
    if (s.career != 0U && s.own_stats && stat != 0U) {
        // (every stat of the career, under its game's physics or THUG2's: its entry's stat_floor - the career's data,
        // the converters' STAT_FLOOR)
        script::Struct* entry = active_entry();
        if (entry != nullptr) {
            entry->fetch_int_value(kStatFloorKey, &floor, 0);
        }
        const int index = index_of(s.stat_at, stat);
        const bool own = std::ranges::find(s.own_names, stat) != s.own_names.end() ||
                         (index >= 0 && core::at(s.own_at, static_cast<size_t>(index)) != 0U);
        if (!own) {
            // (a stat its game hadn't - THUG2's flip_speed in THPS3's career: never below the base it was given at
            // either, so lowering it makes no points)
            floor = std::max(floor, stat_base(s.career, stat));
        }
    }
    context.args()->put_int(checksums::Name{kStatFloor}, floor);
    return true;
}

bool cfunc_stats_to_set(script::Struct* /*params*/, script::Context context)
{
    static const uint32_t kPoints = name_hash("points");
    State& s = state();
    if (s.career == 0U || !s.own_stats || !s.stats_to_set) {
        return false;
    }
    const int points = modules::Skate::sole()->career().get()->get_info_integer(kPointsAvailable);
    if (points <= 0) {
        s.stats_to_set = false; // (spent: the reminders end; the file keeps it at its next write)
        get_log("ported career %08x: the stat points the rules gave back are set", s.career);
        return false;
    }
    context.args()->put_int(checksums::Name{kPoints}, points);
    return true;
}

// NOT ORIGINAL (round T3SHOP2) - PortedCareer_RunStarted: a ported career's run started (gameflow.qb GameFlow_StartRun,
// put there by the pipeline - career_menus.ts addStatsReminder): the career's game's random streams at a run's start
// (skater::career_physics::run_started - THPS3's ReplayInit). Always true.
// (round TWINTH22) Then, in a career whose game had kLevelResetAtRunStart, the level's objects reset as its
// GameFlow_StartRun's ResetLevel did after ReplayInit (modules::Skate::reset_level_objects - THPS3.exe 0x004397A0).
bool cfunc_run_started(script::Struct* /*params*/, script::Context context)
{
    skater::career_physics::run_started();
    if (skater::career_physics::differs(skater::career_physics::EngineDifference::kLevelResetAtRunStart)) {
        get_log("ported career: the level reset at the run's start (its game's ResetLevel)");
        modules::Skate::reset_level_objects_from_script(context);
    }
    return true;
}

void register_script_functions()
{
    static const auto kFunctions = std::to_array<script::NativeCommand>({
        {.name = "AllowPause", .function = &cfunc_do_nothing_true}, // (round T1BRING2: THUG1's stubs)
        {.name = "SwitchToReplayIdleMode", .function = &cfunc_do_nothing_true},
        // (round T3INTRO: THPS3's level intro script - level_intro_script.h)
        {.name = "ShouldRunIntroScript", .function = &level_intro::cfunc_should_run_intro_script},
        {.name = "SpawnLevelScript", .function = &level_intro::cfunc_spawn_level_script},
        {.name = "IntroScriptFinished", .function = &level_intro::cfunc_intro_script_finished},
        {.name = "RunningReplay", .function = &cfunc_running_replay}, // (round T3TUT4: THPS4's / THUG1's)
        {.name = "PortedCareer_Begin", .function = &cfunc_begin},
        {.name = "PortedCareer_End", .function = &cfunc_end},
        {.name = "PortedCareer_Save", .function = &cfunc_save},
        {.name = "PortedCareer_Active", .function = &cfunc_active},
        {.name = "PortedCareer_SetFlag", .function = &cfunc_set_flag},
        {.name = "PortedCareer_UnSetFlag", .function = &cfunc_unset_flag},
        {.name = "PortedCareer_GetFlag", .function = &cfunc_get_flag},
        {.name = "PortedCareer_SetLevelFlag", .function = &cfunc_set_level_flag}, // (round T1BRING)
        {.name = "PortedCareer_UnSetLevelFlag", .function = &cfunc_unset_level_flag},
        {.name = "PortedCareer_GetLevelFlag", .function = &cfunc_get_level_flag},
        {.name = "PortedCareer_SetGoalWon", .function = &cfunc_set_goal_won}, // (round REACH-T3GOALS)
        {.name = "PortedCareer_JustGotGoal", .function = &cfunc_just_got_goal},
        {.name = "PortedCareer_JustGotFlag", .function = &cfunc_just_got_flag},
        {.name = "PortedCareer_JustGotLevelFlag", .function = &cfunc_just_got_level_flag},
        {.name = "PortedCareer_SetScoreGoal", .function = &cfunc_set_score_goal},
        {.name = "PortedCareer_ClearScoreGoals", .function = &cfunc_clear_score_goals},
        {.name = "PortedCareer_Reset", .function = &cfunc_reset},
        {.name = "PortedCareer_AddNodes", .function = &cfunc_add_nodes},
        {.name = "PortedCareer_HasSave", .function = &cfunc_has_save},
        {.name = "PortedCareer_ShowMenu", .function = &cfunc_show_menu}, // (round CAREERUI2)
        {.name = "PortedCareer_CanImportSave", .function = &cfunc_can_import_save}, // (round SAVEIMPORT)
        {.name = "PortedCareer_ImportSave", .function = &cfunc_import_save},
        {.name = "PortedCareer_ResetLevelGoals", .function = &cfunc_reset_level_goals},
        {.name = "PortedCareer_UnSetGoal", .function = &cfunc_unset_goal},
        {.name = "PortedCareer_GoalEverWon", .function = &cfunc_goal_ever_won},
        {.name = "PortedCareer_CanReplayGoals", .function = &cfunc_can_replay_goals}, // (round C4REPLAY)
        {.name = "PortedCareer_CanReplayGoal", .function = &cfunc_can_replay_goal},
        {.name = "PortedCareer_PickReplayGoal", .function = &cfunc_pick_replay_goal},
        {.name = "PortedCareer_AddCash", .function = &cfunc_add_cash},
        {.name = "PortedCareer_GetCash", .function = &cfunc_get_cash},
        {.name = "PortedCareer_SpendCash", .function = &cfunc_spend_cash}, // (round C4CASHLVL)
        {.name = "PortedCareer_CountWonGoal", .function = &cfunc_count_won_goal}, // (round PROGOALS)
        {.name = "PortedCareer_OpenGoalTier", .function = &cfunc_open_goal_tier}, // (round PERSKATER)
        {.name = "PortedCareer_GoalTierOpen", .function = &cfunc_goal_tier_open},
        {.name = "PortedCareer_ViewGoalsLists", .function = &cfunc_view_goals_lists}, // (round T4GOALS3)
        {.name = "PortedCareer_MarkSkaterWon", .function = &cfunc_mark_skater_won},
        {.name = "PortedCareer_RecordRun", .function = &cfunc_record_run}, // (round CAREERUI)
        {.name = "PortedCareer_UpdateRecords", .function = &cfunc_update_records}, // (round T3CEND2)
        {.name = "PortedCareer_NewRecord", .function = &cfunc_new_record},
        {.name = "PortedCareer_GetInitials", .function = &cfunc_get_initials},
        {.name = "PortedCareer_SetInitials", .function = &cfunc_set_initials},
        {.name = "PortedCareer_UpdateInitials", .function = &cfunc_update_initials},
        {.name = "PortedCareer_GetGoalTotal", .function = &cfunc_get_goal_total}, // (round GOALFLOW)
        {.name = "PortedCareer_GoalsWonMoreThan", .function = &cfunc_goals_won_more_than}, // (round T3CAS5)
        {.name = "PortedCareer_LoadTexture", .function = &cfunc_load_picture}, // (round GOALTRICKS 2)
        {.name = "PortedCareer_UnloadTexture", .function = &cfunc_unload_picture},
        {.name = "Career_Has", .function = &cfunc_career_has},
        {.name = "StatsInCareer", .function = &cfunc_stats_in_career},
        {.name = "PortedCareer_StatNames", .function = &cfunc_stat_names}, // (round CAREERPHYSICS)
        {.name = "PortedCareer_HudScript", .function = &modules::career_hud::cfunc_hud_script}, // (round CAREERHUD)
        {.name = "PortedCareer_RuleOn", .function = &cfunc_rule_on}, // (round CAREERRULES)
        {.name = "PortedCareer_SetRule", .function = &cfunc_set_rule},
        {.name = "PortedCareer_StatFloor", .function = &cfunc_stat_floor},
        {.name = "PortedCareer_StatsToSet", .function = &cfunc_stats_to_set},
        {.name = "PortedCareer_RunStarted", .function = &cfunc_run_started}, // (round T3SHOP2)
        {.name = "IsGrind", .function = &cfunc_is_grind}, // (round CAREERSKATER2)
        {.name = "PortedCareer_CasFiles", .function = &career_cas_file::cfunc_cas_files}, // (round T3LOAD)
        {.name = "PortedCareer_CasFileExists", .function = &career_cas_file::cfunc_cas_file_exists},
        {.name = "PortedCareer_SaveCas", .function = &career_cas_file::cfunc_save_cas},
        {.name = "PortedCareer_LoadCas", .function = &career_cas_file::cfunc_load_cas},
        {.name = "PortedCareer_ResetAppearance", .function = &career_cas_file::cfunc_reset_appearance}, // (round T3LOAD2)
        {.name = "PortedCareer_RandomizeAppearance", .function = &career_cas_file::cfunc_randomize_appearance},
        {.name = "PortedCareer_ApplyAppearance", .function = &career_cas_file::cfunc_apply_appearance},
        {.name = "PortedCareer_SetNeversoftSkater", .function = &career_cas_file::cfunc_set_neversoft_skater},
        {.name = "PortedCareer_DeckUnlocked", .function = &career_cas_file::cfunc_deck_unlocked}, // (round T3LOAD3)
        {.name = "PortedCareer_AllSkatersUnlocked", .function = &career_cas_file::cfunc_all_skaters_unlocked},
        {.name = "PortedCareer_TryCheatString", .function = &career_cheats::cfunc_try_cheat_string}, // (round T3CHEATS)
        {.name = "PortedCareer_CareerStartLevel", .function = &career_cheats::cfunc_career_start_level},
        {.name = "PortedCareer_CareerLevelIs", .function = &career_cheats::cfunc_career_level_is}, // (round T3INTRO2)
        {.name = "PortedCareer_SetGoalBit", .function = &career_cheats::cfunc_set_goal_bit},
        {.name = "PortedCareer_SetLevelFlagBit", .function = &career_cheats::cfunc_set_level_flag_bit},
        {.name = "PortedCareer_GetLevelFlagBit", .function = &career_cheats::cfunc_get_level_flag_bit},
        {.name = "PortedCareer_JustGotLevelFlagBit", .function = &career_cheats::cfunc_just_got_level_flag_bit}, // (round T3CEND)
        // (round T4MINI) THPS4's minigame and betting guy commands - goal_minigame.h
        {.name = "PortedCareer_AwardMinigameCash", .function = &goals::cfunc_award_minigame_cash},
        {.name = "PortedCareer_AddMinigameTime", .function = &goals::cfunc_add_minigame_time},
        {.name = "PortedCareer_CheckMinigameRecord", .function = &goals::cfunc_check_minigame_record},
        {.name = "PortedCareer_InitializeAllMinigames", .function = &goals::cfunc_initialize_all_minigames},
        {.name = "PortedCareer_DeactivateAllMinigames", .function = &goals::cfunc_deactivate_all_minigames},
        {.name = "PortedCareer_BetIsActive", .function = &goals::cfunc_bet_is_active},
        {.name = "PortedCareer_BetOffered", .function = &goals::cfunc_bet_offered},
        {.name = "PortedCareer_BetAccepted", .function = &goals::cfunc_bet_accepted},
        {.name = "PortedCareer_BetRefused", .function = &goals::cfunc_bet_refused},
        {.name = "PortedCareer_MoveBettingGuyNow", .function = &goals::cfunc_move_betting_guy_now},
        {.name = "PortedCareer_WinBet", .function = &goals::cfunc_win_bet},
        {.name = "PortedCareer_StartBetAttempt", .function = &goals::cfunc_start_bet_attempt},
        {.name = "PortedCareer_EndBetAttempt", .function = &goals::cfunc_end_bet_attempt},
    });
    script::install_script_functions(kFunctions);
    // (round T3TUT3: the ported levels' skater member - THPS3's SetSlotTrick, MoveExecutor's PortedSetSlotTrick in
    // game/rider/trick_member_functions.cpp)
    static const auto kMembers = std::to_array<const char*>({"PortedSetSlotTrick"});
    script::publish_method_table(kMembers);
    career_particles::register_script_functions(); // (round SKATERUI2: THPS4's particle commands)
    level_queries::register_script_functions();    // (round PORTGAP: THP8's / THPG's engine tests)
    source_commands::register_script_functions(); // (round TWINTH29: THPS3's / THPS4's own commands)
    story::register_script_functions();            // (round T1STORY: THUG1's chapter / stage commands)
    objects::set_object_stream_gate(&ambient_stream_allowed); // (round GOALOUTRO)
    objects::set_exception_hook(&objects::RiderTeeterMoves::end_balance_at_exception); // (round CAREERSKATER2)
    frontend::set_anchored_model_gate(&anchored_model_shown); // (round GOALFLOW)
    frontend::set_picture_supplier(&supply_career_picture); // (round CAREERSHOP3, round CAREERSPRITES)
}

} // namespace ported_career
