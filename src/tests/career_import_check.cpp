// NOT ORIGINAL (round SAVEIMPORT) - thug2_career_import_check.exe: a source game's career save read for its ported
// career (game/skate/career_import.h) without the game - synthetic saves in THPS3's and THPS4's containers (made here,
// no user data): the containers' checks (THPS4's checksums and version, THPS3's title), names read through the save's
// own short-name list, the global / goal / level flag bits mapped (THPS3's shared flags from the first skater), THPS4's
// goal records (a won goal, a competition's medal, an open main goal, a tier goal never opened), the goal manager's
// parameters, the stats (raised to the floor) and the key bindings (named entries only).
//   thug2_career_import_check   (exit 0: all passed)
//   thug2_career_import_check --read <career> <save>   a real save read with a career's spec - <career>: the career's
//       entry (its save_import, levels' goals, stat_names, stat_floor) in the struct-buffer format with whole names - what
//       imports printed, one fact a line (names as checksums), for comparing with the
//       converters' reading of the same save (the player's save is only read).

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <span>
#include <string>
#include <vector>

#include "base/core/checksums.h"
#include "engine/memory/manager.h"
#include "engine/memory/memory_sizes.h"
#include "engine/memory/slab_bank.h"
#include "engine/script/cell.h"
#include "engine/script/param_struct.h"
#include "engine/script/qb.h"
#include "engine/script/struct_buffer.h"
#include "game/skate/career_import.h"
#include "tests/no_error_dialogs.h"

namespace {

int g_checks = 0;
int g_failures = 0;
void check(bool condition, const std::string& what)
{
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

uint32_t h(const char* name) { return checksums::hash_from_text(name); }

script::Array* name_array(const std::vector<const char*>& names)
{
    script::Array* array = script::new_array();
    array->configure_size_kind(static_cast<uint32_t>(names.size()), script::QbValueKind::kName);
    for (uint32_t i = 0; i < names.size(); ++i) {
        array->set_element(i, h(names[i]));
    }
    return array;
}
script::Array* int_array(const std::vector<uint32_t>& words)
{
    script::Array* array = script::new_array();
    array->configure_size_kind(static_cast<uint32_t>(words.size()), script::QbValueKind::kInteger);
    for (uint32_t i = 0; i < words.size(); ++i) {
        array->set_element(i, words[i]);
    }
    return array;
}
script::Array* struct_array(const std::vector<script::Struct*>& rows)
{
    script::Array* array = script::new_array();
    array->configure_size_kind(static_cast<uint32_t>(rows.size()), script::QbValueKind::kStruct);
    for (uint32_t i = 0; i < rows.size(); ++i) {
        array->set_struct(i, rows[i]);
    }
    return array;
}
script::Struct* row(std::initializer_list<std::pair<const char*, int>> ints,
                    std::initializer_list<std::pair<const char*, const char*>> names = {})
{
    script::Struct* out = script::new_struct();
    for (const auto& [key, value] : ints) {
        out->put_int(key, value);
    }
    for (const auto& [key, value] : names) {
        out->put_name_key(key, h(value));
    }
    return out;
}

std::vector<uint8_t> emit(script::Struct* structure)
{
    std::vector<uint8_t> bytes(1 << 16);
    const uint32_t size = script::emit_into_buffer(structure, bytes.data(), static_cast<uint32_t>(bytes.size()), false, nullptr);
    bytes.resize(size);
    return bytes;
}

void put_word(std::vector<uint8_t>* bytes, size_t at, uint32_t value) { std::memcpy(bytes->data() + at, &value, 4); }

// THPS4's container (0x00512EE0): five words, the summary, the contents, padding.
std::vector<uint8_t> crc_container(const std::vector<uint8_t>& summary, const std::vector<uint8_t>& contents, int version)
{
    std::vector<uint8_t> file(20);
    file.insert(file.end(), summary.begin(), summary.end());
    file.insert(file.end(), contents.begin(), contents.end());
    const auto used = static_cast<uint32_t>(file.size());
    file.resize(file.size() + 64, 0x69);
    put_word(&file, 8, static_cast<uint32_t>(summary.size()));
    put_word(&file, 12, used);
    put_word(&file, 16, static_cast<uint32_t>(version));
    put_word(&file, 4, checksums::extend_crc_with_buffer(summary, 0xFFFFFFFFU));
    put_word(&file, 0, checksums::extend_crc_with_buffer(std::span<const uint8_t>(file.data(), used), 0xFFFFFFFFU));
    return file;
}

bool has_flag(const career_import::Imported& imported, const char* flag)
{
    for (const uint32_t f : imported.flags) {
        if (f == h(flag)) {
            return true;
        }
    }
    return false;
}
int goal_value(const career_import::Imported& imported, const char* goal, const char* key, int missing = -99)
{
    script::Struct* data = nullptr;
    int value = missing;
    if (imported.goals->read_sub_struct(h(goal), &data, 0) && data != nullptr) {
        data->fetch_int_value(h(key), &value, 0);
    }
    return value;
}
int medal_of(const career_import::CareerPart& imported, const char* goal)
{
    for (const auto& [g, medal] : imported.rewarded) {
        if (g == h(goal)) {
            return medal;
        }
    }
    return -1;
}

script::Struct* career_entry(const std::vector<const char*>& goals, const char* load = nullptr)
{
    script::Struct* entry = script::new_struct();
    script::Struct* level = script::new_struct();
    level->append_array_ref(h("goals"), name_array(goals));
    if (load != nullptr) {
        level->put_name_key("load_script", h(load));
    }
    entry->append_array_ref(h("levels"), struct_array({level}));
    entry->append_array_ref(h("stat_names"), struct_array({row({}, {{"name", "air"}}), row({}, {{"name", "ollie"}})}));
    entry->put_int("stat_floor", 5);
    entry->put_int("per_goal", 1);
    return entry;
}

// THPS4: the goal manager's records, the global flags of the top-level career, the container's checks.
void thps4()
{
    script::Struct* top = script::new_struct();
    top->put_name_key("CurrentSkater", h("Hawk"));
    script::Struct* info = row({{"Air", 7}, {"Ollie", 3}, {"points_available", 2}});
    script::Struct* mapping = script::new_struct();
    mapping->put_name_key("Air_SquareU", h("Trick_Impossible"));
    mapping->put_name_key(checksums::Name{0}, h("HawkLip")); // (a group: left out)
    mapping->put_int("compressed", 0);
    info->append_struct_ref(h("trick_mapping"), mapping);
    script::Struct* specials = script::new_struct();
    specials->append_array_ref(0U, struct_array({row({}, {{"trickslot", "SpAir_R_L_Circle"}, {"trickname", "Trick_360VarialMcTwist"}})}));
    info->append_struct_ref(h("specials"), specials);
    script::Struct* hawk = script::new_struct();
    hawk->append_struct_ref(h("info"), info);
    top->append_struct_ref(h("Hawk"), hawk);
    script::Struct* career = script::new_struct();
    career->append_array_ref(h("GoalFlags"), int_array(std::vector<uint32_t>(128, 0)));
    std::vector<uint32_t> global(16, 0);
    global[101 >> 5] |= 1U << (101 & 31); // LEVEL_UNLOCKED_SCH
    global[200 >> 5] |= 1U << (200 & 31); // a board
    career->append_array_ref(h("GlobalFlags"), int_array(global));
    top->append_struct_ref(h("career"), career);
    script::Struct* params = script::new_struct();
    params->append_struct_ref(h("GoalManager_Params"),
                              row({{"goalPoints", 1}, {"totalGoalPointsEarned", 3}, {"cash", 250}, {"isPro", 0}}));
    params->append_struct_ref(h("sch_goal_gaps2"), row({{"hasBeaten", 1}, {"isLocked", 0}, {"hasSeen", 1}, {"win_record", 25580}}));
    script::Struct* comp = row({{"hasBeaten", 1}, {"isLocked", 0}, {"gotBronze", 1}});
    comp->put_name_key("gotSilver", 1U);
    comp->put_name_key("gotGold", 0U);
    params->append_struct_ref(h("sch_goal_comp"), comp);
    params->append_struct_ref(h("sch_goal_race"), row({{"hasBeaten", 0}, {"isLocked", 0}, {"hasSeen", 1}}));
    params->append_struct_ref(h("sch_goal_horse"), row({{"hasBeaten", 0}, {"isLocked", 0}}));
    params->append_struct_ref(h("sch_goal_kill"), row({{"hasBeaten", 0}, {"isLocked", 1}}));
    params->append_struct_ref(h("zoo_goal_other"), row({{"hasBeaten", 1}, {"isLocked", 0}}));
    top->append_struct_ref(h("GoalManagerParams"), params);

    script::Struct* spec = script::new_struct();
    spec->put_name_key("container", h("crc_header"));
    spec->put_int("version", 24);
    spec->append_array_ref(h("names"), name_array({"Air"}));
    spec->put_name_key("career", h("top"));
    spec->put_int("level_words", 8);
    spec->append_array_ref(h("global_flags"), struct_array({row({{"bit", 101}}, {{"flag", "ported_career_open_sch"}}),
                                                            row({{"bit", 102}}, {{"flag", "ported_career_open_sf2"}}),
                                                            row({{"bit", 200}}, {{"flag", "BOARD_UNLOCKED_1"}})}));
    spec->put_int("goal_records", 1);
    spec->append_array_ref(h("tier_goals"), name_array({"sch_goal_horse"}));
    script::Struct* param_map = script::new_struct();
    param_map->put_name_key("goal_points", h("goalPoints"));
    param_map->put_name_key("total_goal_points", h("totalGoalPointsEarned"));
    param_map->put_name_key("cash", h("cash"));
    spec->append_struct_ref(h("params"), param_map);
    script::Struct* entry =
        career_entry({"sch_goal_gaps2", "sch_goal_comp", "sch_goal_race", "sch_goal_horse", "sch_goal_kill"});

    const std::vector<uint8_t> summary = emit(row({{"cash", 250}}));
    const std::vector<uint8_t> file = crc_container(summary, emit(top), 24);
    career_import::Imported imported;
    std::string why;
    check(career_import::read(spec, entry, file, &imported, &why), "THPS4: a good save reads (" + why + ")");
    check(goal_value(imported, "sch_goal_gaps2", "hasBeaten") == 1 && goal_value(imported, "sch_goal_gaps2", "isLocked") == 0,
          "THPS4: a won goal is won and open");
    check(goal_value(imported, "sch_goal_gaps2", "win_record") == 25580, "THPS4: a won goal keeps its record");
    check(medal_of(imported, "sch_goal_comp") == 2, "THPS4: a competition's silver (gotSilver a name) is place 2");
    check(goal_value(imported, "sch_goal_comp", "gotBronze") == 1, "THPS4: a competition's medal written as gotBronze");
    check(medal_of(imported, "sch_goal_gaps2") == 0, "THPS4: a goal that isn't a competition has no medal");
    check(goal_value(imported, "sch_goal_race", "isLocked") == 0 && goal_value(imported, "sch_goal_race", "hasBeaten") == 0,
          "THPS4: an open main goal is imported open, unwon");
    check(goal_value(imported, "sch_goal_horse", "isLocked") == -99, "THPS4: an open tier goal not won: no record");
    check(goal_value(imported, "sch_goal_kill", "isLocked") == -99, "THPS4: a locked goal: no record");
    check(goal_value(imported, "zoo_goal_other", "hasBeaten") == -99, "THPS4: a goal the career hasn't: left out");
    check(imported.goals_beaten == 2, "THPS4: two goals won");
    check(has_flag(imported, "ported_career_open_sch") && has_flag(imported, "BOARD_UNLOCKED_1") &&
              !has_flag(imported, "ported_career_open_sf2"),
          "THPS4: the global flags set, only those");
    int value = 0;
    check(imported.params->fetch_int_value(h("goal_points"), &value, 0) && value == 1, "THPS4: goal points");
    check(imported.params->fetch_int_value(h("total_goal_points"), &value, 0) && value == 3, "THPS4: goal points earned");
    check(imported.params->fetch_int_value(h("cash"), &value, 0) && value == 250, "THPS4: cash");
    check(imported.stats->fetch_int_value(h("air"), &value, 0) && value == 7, "THPS4: the current skater's stat");
    check(imported.stats->fetch_int_value(h("ollie"), &value, 0) && value == 5, "THPS4: a stat below the floor raised to it");
    check(imported.stats->fetch_int_value(h("points_available"), &value, 0) && value == 2, "THPS4: stat points");
    script::Struct* skaters = nullptr;
    script::Struct* bindings = nullptr;
    script::Struct* keys = nullptr;
    script::Array* slots = nullptr;
    uint32_t trick = 0;
    uint32_t chosen = 0;
    check(imported.profile->read_hash_value(h("skater"), &chosen, 0) && chosen == h("Hawk"), "THPS4: the skater chosen");
    check(imported.profile->read_sub_struct(h("skaters"), &skaters, 0) && skaters->read_sub_struct(h("Hawk"), &bindings, 0) &&
              bindings->read_sub_struct(h("trick_mapping"), &keys, 0) &&
              keys->read_hash_value(h("Air_SquareU"), &trick, 0) && trick == h("Trick_Impossible"),
          "THPS4: a key binding");
    int components = 0;
    for (script::Component* c = keys != nullptr ? keys->step_to_entry(nullptr) : nullptr; c; c = keys->step_to_entry(c)) {
        ++components;
    }
    check(components == 1, "THPS4: only the named key bindings (no group, no compressed)");
    check(bindings != nullptr && bindings->fetch_list(h("specials"), &slots, 0) && slots->extent() == 1,
          "THPS4: the specials");

    // the container's checks
    std::vector<uint8_t> damaged = file;
    damaged[40] ^= 1U;
    career_import::Imported none;
    check(!career_import::read(spec, entry, damaged, &none, &why), "THPS4: a damaged save refused");
    check(!career_import::read(spec, entry, crc_container(summary, emit(top), 23), &none, &why),
          "THPS4: another version refused");
    check(!career_import::read(spec, entry, std::span<const uint8_t>(file.data(), 10), &none, &why),
          "THPS4: a short file refused");
}

// THPS3: one career per skater, the shared flags the first skater's, goal bits (a competition's medal bits), level
// flag bits, a short name through the save's list.
void thps3()
{
    script::Struct* top = script::new_struct();
    auto skater = [](std::vector<uint32_t> goals, std::vector<uint32_t> levels, std::vector<uint32_t> global) {
        script::Struct* s = script::new_struct();
        script::Struct* career = script::new_struct();
        career->append_array_ref(h("GoalFlags"), int_array(goals));
        career->append_array_ref(h("LevelFlags"), int_array(levels));
        career->append_array_ref(h("GlobalFlags"), int_array(global));
        s->append_struct_ref(h("Career"), career);
        s->append_struct_ref(h("info"), row({{"air", 6}}));
        return s;
    };
    std::vector<uint32_t> goals(32, 0);
    goals[1 * 2] = 0x3U;      // Foundry (level 1): goals 0, 1
    goals[3 * 2] = 0x6U;      // Rio (level 3): silver and gold bits
    std::vector<uint32_t> levels(32, 0);
    levels[(2 * 2) + 1] = 1U << (51 - 32); // Canada's GOAL_STAT_POINT5
    // (round TWINTH24) Foundry's own numbered flags 15 and 53 (a THPS3 save's STAT_SET / valve flags); 55 its named
    // stat point
    levels[1 * 2] = 1U << 15;
    levels[(1 * 2) + 1] = (1U << (53 - 32)) | (1U << (55 - 32));
    // hawk (the first): flag 100 (shared) set; flag 10 not. The current skater (burnquist): 10 set, 100 not.
    // (round PERSKATER: hawk has a goal of its own - Foundry's goal 2, which the current skater hasn't won)
    std::vector<uint32_t> hawk_goals(32, 0);
    hawk_goals[1 * 2] = 0x4U;
    top->append_struct_ref(h("hawk"), skater(hawk_goals, std::vector<uint32_t>(32, 0), {0, 0, 0, 1U << 4, 0, 0, 0, 0}));
    top->append_struct_ref(h("burnquist"), skater(goals, levels, {1U << 10, 0, 0, 0, 0, 0, 0, 0}));
    top->put_name_key("CurrentSkater", h("burnquist"));
    std::vector<uint8_t> contents = emit(top);
    // (a component with a short name from the save's list - index 0, "DisplayName" here: 0x83 - a string - index 0)
    contents.pop_back();
    for (const uint8_t b : {uint8_t{0x83}, uint8_t{0}, uint8_t{'x'}, uint8_t{0}, uint8_t{0}}) {
        contents.push_back(b);
    }
    std::vector<uint8_t> file = {'O', 'p', 't', 0};
    file.insert(file.end(), contents.begin(), contents.end());

    script::Struct* spec = script::new_struct();
    spec->put_name_key("container", h("name_header"));
    spec->append_array_ref(h("names"), name_array({"DisplayName"}));
    spec->put_name_key("career", h("skater"));
    spec->put_int("level_words", 2);
    spec->put_int("shared_flags_from", 100);
    spec->append_array_ref(h("global_flags"), struct_array({row({{"bit", 10}}, {{"flag", "ported_career_open_can"}}),
                                                            row({{"bit", 100}}, {{"flag", "LEVEL_UNLOCKED_WAREHOUSE"}})}));
    spec->append_array_ref(h("goal_bits"),
                           struct_array({row({{"level", 1}, {"bit", 0}}, {{"goal", "foun_classic_goal_HighScore"}}),
                                         row({{"level", 1}, {"bit", 1}}, {{"goal", "foun_classic_goal_ProScore"}}),
                                         row({{"level", 1}, {"bit", 2}}, {{"goal", "foun_classic_goal_SickScore"}}),
                                         row({{"level", 3}, {"bit", 2}, {"medal", 1}}, {{"goal", "rio_classic_goal_Competition"}}),
                                         row({{"level", 3}, {"bit", 1}, {"medal", 2}}, {{"goal", "rio_classic_goal_Competition"}}),
                                         row({{"level", 3}, {"bit", 0}, {"medal", 3}}, {{"goal", "rio_classic_goal_Competition"}})}));
    spec->append_array_ref(h("level_flag_bits"), struct_array({row({{"level", 2}, {"bit", 51}}, {{"flag", "can_stat_point_5"}}),
                                                               row({{"level", 1}, {"bit", 55}}, {{"flag", "foun_stat_point_1"}})}));
    // (round TWINTH24) Foundry's level structure: its load script, its source level number (THPS3's LevelNum_Foundry)
    script::Struct* foundry = script::new_struct();
    foundry->put_name_key("load_script", h("Load_foun"));
    foundry->put_int("source_career_level", 1);
    script::SymbolTableEntry* level_symbol = script::create_symbol(h("Level_foun"));
    level_symbol->set_type(script::QbValueKind::kStruct);
    level_symbol->value() = script::Cell::of(foundry);
    script::Struct* entry = career_entry({"foun_classic_goal_HighScore", "foun_classic_goal_ProScore",
                                          "foun_classic_goal_SickScore", "rio_classic_goal_Competition"},
                                         "Load_foun");
    career_import::Imported imported;
    std::string why;
    check(career_import::read(spec, entry, file, &imported, &why), "THPS3: a good save reads (" + why + ")");
    check(imported.goals_beaten == 3, "THPS3: the current skater's goals won (2 + the competition)");
    check(goal_value(imported, "foun_classic_goal_SickScore", "hasBeaten") == -99, "THPS3: a goal bit clear: not won");
    check(medal_of(imported, "rio_classic_goal_Competition") == 1, "THPS3: a competition's best medal (gold)");
    check(has_flag(imported, "ported_career_open_can"), "THPS3: a flag below 100 from the current skater's career");
    check(has_flag(imported, "LEVEL_UNLOCKED_WAREHOUSE"), "THPS3: a flag from 100 on from the first skater's career");
    check(has_flag(imported, "can_stat_point_5"), "THPS3: a level flag bit");
    check(has_flag(imported, "foun_stat_point_1"), "THPS3: a career level's named flag bit");
    const auto has_numbered = [&imported](int bit) {
        return std::ranges::find(imported.flags, career_import::level_flag_key(h("Load_foun"), bit)) != imported.flags.end();
    };
    check(has_numbered(15) && has_numbered(53), "THPS3: a career level's other LevelFlags bits its numbered flags");
    check(!has_numbered(55) && !has_numbered(16), "THPS3: a named bit no numbered flag, a clear bit none");
    int value = 0;
    check(imported.stats->fetch_int_value(h("air"), &value, 0) && value == 6, "THPS3: the current skater's stats");
    check(imported.params->is_vacant(), "THPS3: no goal manager parameters");
    // (round PERSKATER: every skater's own part - its own Career, the shared flags the first skater's)
    check(imported.current == h("burnquist") && imported.skaters.size() == 2, "THPS3: both skaters' own parts read");
    const career_import::SkaterImport* hawk = nullptr;
    const career_import::SkaterImport* burnquist = nullptr;
    for (const career_import::SkaterImport& one : imported.skaters) {
        (one.skater == h("hawk") ? hawk : burnquist) = &one;
    }
    const auto part_has = [](const career_import::CareerPart* part, const char* flag) {
        return part != nullptr && std::ranges::find(part->flags, h(flag)) != part->flags.end();
    };
    script::Struct* won = nullptr;
    check(hawk != nullptr && hawk->career && hawk->goals_beaten == 1 &&
              hawk->goals->read_sub_struct(h("foun_classic_goal_SickScore"), &won, 0),
          "THPS3: another skater's own goals won");
    check(part_has(hawk, "LEVEL_UNLOCKED_WAREHOUSE") && !part_has(hawk, "ported_career_open_can"),
          "THPS3: another skater's own flags (and the shared ones)");
    check(burnquist != nullptr && burnquist->goals_beaten == 3 && part_has(burnquist, "ported_career_open_can"),
          "THPS3: the current skater's part is its career");
    check(hawk != nullptr && hawk->stats->fetch_int_value(h("air"), &value, 0) && value == 6, "THPS3: another skater's stats");
    std::vector<uint8_t> untitled(file.begin() + 4, file.end());
    untitled.erase(std::remove(untitled.begin(), untitled.end(), uint8_t{0}), untitled.end());
    check(!career_import::read(spec, entry, untitled, &imported, &why), "THPS3: a file without its title refused");

    // (round T3LOAD) a saved skater file (THPS3's .cas): its Career written from a skater's own part and read back, the
    // file's title and structure through the container
    const std::map<uint32_t, int> won_goals = {{h("foun_classic_goal_HighScore"), 0}, {h("rio_classic_goal_Competition"), 1}};
    const script::StructPtr own_flags = script::make_struct();
    own_flags->put_int("ported_career_open_can", 1);
    own_flags->put_int("LEVEL_UNLOCKED_WAREHOUSE", 1);
    own_flags->put_int(checksums::Name{career_import::level_flag_key(h("Load_foun"), 15)}, 1);
    script::Struct* written = script::new_struct();
    career_import::write_one_career(spec, entry, won_goals, own_flags.get(), 32, 32, 8, written);
    script::Array* level_words = nullptr;
    check(written->fetch_list(h("LevelFlags"), &level_words, 0) && level_words->extent() == 32 &&
              level_words->fetch_part(1 * 2) == (1U << 15) && level_words->fetch_part((1 * 2) + 1) == 0U,
          "THPS3 .cas: a career level's numbered flag its LevelFlags bit");
    script::Array* goal_words = nullptr;
    script::Array* global_words = nullptr;
    check(written->fetch_list(h("GoalFlags"), &goal_words, 0) && goal_words->extent() == 32 &&
              goal_words->fetch_part(1 * 2) == 0x1U && goal_words->fetch_part(3 * 2) == 0x4U,
          "THPS3 .cas: a won goal's bit, a competition's medal's bit");
    check(written->fetch_list(h("GlobalFlags"), &global_words, 0) && global_words->extent() == 8 &&
              global_words->fetch_part(0) == (1U << 10) && global_words->fetch_part(3) == 0U,
          "THPS3 .cas: an own flag written, a shared one (from 100) not");
    script::Struct* one = script::new_struct();
    one->put_int("version_number", 1);
    one->append_struct_ref(h("Career"), written);
    one->append_struct_ref(h("info"), row({{"air", 7}}));
    script::Struct* cas_top = script::new_struct();
    cas_top->append_struct_ref(h("custom"), one);
    const std::string cas = career_import::encode_file(spec, "Kev", cas_top, 1U << 16);
    check(cas.size() > 4 && cas.compare(0, 4, std::string("Kev\0", 4)) == 0, "THPS3 .cas: the name typed as its title");
    const script::StructPtr decoded = script::make_struct();
    std::string title;
    check(career_import::decode_file(spec, std::span(reinterpret_cast<const uint8_t*>(cas.data()), cas.size()),
                                     decoded.get(), &title, &why) &&
              title == "Kev",
          "THPS3 .cas: the file read back (" + why + ")");
    script::Struct* custom = nullptr;
    career_import::SkaterImport part;
    check(decoded->read_sub_struct(h("custom"), &custom, 0) && custom != nullptr, "THPS3 .cas: the custom skater in it");
    if (custom != nullptr) {
        career_import::read_one_skater(spec, entry, custom, &part);
    }
    check(part.career && part.goals_beaten == 2 && medal_of(part, "rio_classic_goal_Competition") == 1,
          "THPS3 .cas: its goals won read back (the competition's gold)");
    check(std::ranges::find(part.flags, h("ported_career_open_can")) != part.flags.end() &&
              std::ranges::find(part.flags, h("LEVEL_UNLOCKED_WAREHOUSE")) == part.flags.end(),
          "THPS3 .cas: its own flags read back, no shared one");
    check(part.stats->fetch_int_value(h("air"), &value, 0) && value == 7, "THPS3 .cas: its stats read back");
}

void set_up()
{
    memory::ensure_manager();
    memory::Hub::get_pull()->init_standard_heaps();
    script::create_symbol_table();
    memory::slot_pool_setup::set_up({.index = 0, .count = memory::sizes::at_hand().hash_items_});
    script::create_script_pools();
    // (THUG2's two name lists, empty: the synthetic saves are written with whole names - the reader's lists are the
    // spec's)
    for (const uint32_t list : {0x35115A20U, 0x25231F42U}) {
        script::SymbolTableEntry* entry = script::create_symbol(list);
        entry->set_type(script::QbValueKind::kArray);
        entry->value() = script::Cell::of(script::new_array());
    }
}

} // namespace

std::vector<uint8_t> file_bytes(const char* path)
{
    std::vector<uint8_t> out;
    if (std::FILE* file = std::fopen(path, "rb")) {
        std::array<uint8_t, 4096> chunk{};
        for (size_t got = 0; (got = std::fread(chunk.data(), 1, chunk.size(), file)) > 0;) {
            out.insert(out.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(got));
        }
        std::fclose(file);
    }
    return out;
}

std::string hex(uint32_t name)
{
    std::array<char, 16> text{};
    std::snprintf(text.data(), text.size(), "%08x", name);
    return text.data();
}

int read_real(const char* career_path, const char* save_path)
{
    const std::vector<uint8_t> career_bytes = file_bytes(career_path);
    const script::StructPtr entry = script::make_struct();
    script::decode_from_bytes(entry.get(), career_bytes.data(), career_bytes.size(), script::BufferSource::kSaveFile);
    script::Struct* spec = nullptr;
    if (!entry->read_sub_struct(h("save_import"), &spec, 0) || spec == nullptr) {
        std::printf("%s: no save_import\n", career_path);
        return 1;
    }
    career_import::Imported imported;
    std::string why;
    if (!career_import::read(spec, entry.get(), file_bytes(save_path), &imported, &why)) {
        std::printf("not read: %s\n", why.c_str());
        return 1;
    }
    std::vector<std::string> lines;
    for (const auto& [goal, medal] : imported.rewarded) {
        lines.push_back("won " + hex(goal) + " " + std::to_string(medal));
    }
    for (script::Component* goal = imported.goals->step_to_entry(nullptr); goal; goal = imported.goals->step_to_entry(goal)) {
        int beaten = 0;
        script::Struct* data = nullptr;
        imported.goals->read_sub_struct(goal->name, &data, 0);
        if (data != nullptr && data->fetch_int_value(h("hasBeaten"), &beaten, 0) && beaten == 0) {
            lines.push_back("open " + hex(goal->name));
        }
    }
    for (const uint32_t flag : imported.flags) {
        lines.push_back("flag " + hex(flag));
    }
    for (script::Struct* part : {imported.params.get(), imported.stats.get()}) {
        for (script::Component* c = part->step_to_entry(nullptr); c; c = part->step_to_entry(c)) {
            int value = 0;
            part->fetch_int_value(c->name, &value, 0);
            lines.push_back("value " + hex(c->name) + " " +
                            std::to_string(value));
        }
    }
    uint32_t skater = 0;
    imported.profile->read_hash_value(h("skater"), &skater, 0);
    lines.push_back("skater " + hex(skater));
    std::sort(lines.begin(), lines.end());
    for (const std::string& line : lines) {
        std::printf("%s\n", line.c_str());
    }
    return 0;
}

int main(int argc, char** argv)
{
    tests::no_error_dialogs();
    set_up();
    const std::span<char*> args(argv, static_cast<size_t>(argc));
    if (args.size() == 4 && std::strcmp(args[1], "--read") == 0) {
        return read_real(args[2], args[3]);
    }
    thps4();
    thps3();
    std::printf("career import check: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
