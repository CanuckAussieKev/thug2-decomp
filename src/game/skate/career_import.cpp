// NOT ORIGINAL (round SAVEIMPORT) - a source game's career save read into its ported career (game/skate/career_import.h).

#include "game/skate/career_import.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>

#include "base/core/checksums.h"
#include "base/core/format.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/script/struct_buffer.h"
#include "game/skate/resident_front_end.h"

namespace career_import {

uint32_t level_flag_key(uint32_t load, int bit)
{
    return checksums::hash_from_text(text::format("level_flag:%08x:%d", load, bit).c_str());
}

namespace {

uint32_t name_hash(const char* name) { return checksums::hash_from_text(name); }

// the spec's keys (the career entry's save_import - the content pipeline's ported_careers.ts saveImportText)
const uint32_t kPath = name_hash("path");
const uint32_t kPattern = name_hash("pattern");
const uint32_t kContainer = name_hash("container");
const uint32_t kNameHeader = name_hash("name_header");
const uint32_t kCrcHeader = name_hash("crc_header");
const uint32_t kVersion = name_hash("version");
const uint32_t kNames = name_hash("names");
const uint32_t kCareer = name_hash("career");
const uint32_t kSkaterCareer = name_hash("skater");
const uint32_t kLevelWords = name_hash("level_words");
const uint32_t kSharedFlagsFrom = name_hash("shared_flags_from");
const uint32_t kGlobalFlags = name_hash("global_flags");
const uint32_t kGoalBits = name_hash("goal_bits");
const uint32_t kLevelFlagBits = name_hash("level_flag_bits");
const uint32_t kGoalRecords = name_hash("goal_records");
const uint32_t kTierGoals = name_hash("tier_goals");
const uint32_t kParams = name_hash("params");
const uint32_t kBit = name_hash("bit");
const uint32_t kFlag = name_hash("flag");
const uint32_t kLevel = name_hash("level");
const uint32_t kGoal = name_hash("goal");
const uint32_t kMedal = name_hash("medal");

// the career entry's
const uint32_t kLevels = name_hash("levels");
const uint32_t kGoals = name_hash("goals");
const uint32_t kStatNames = name_hash("stat_names");
const uint32_t kStatName = name_hash("name");
const uint32_t kStatFloor = name_hash("stat_floor");

// the source games' save (docs/careers/save-import.md)
const uint32_t kCurrentSkater = name_hash("CurrentSkater");
const uint32_t kSkaterCareerStruct = name_hash("Career"); // (THPS3: a skater's; the same checksum as `career`)
const uint32_t kGoalFlags = name_hash("GoalFlags");
const uint32_t kLevelFlags = name_hash("LevelFlags");
const uint32_t kGlobalFlagWords = name_hash("GlobalFlags");
const uint32_t kInfo = name_hash("info");
const uint32_t kTrickMapping = name_hash("trick_mapping");
const uint32_t kSpecials = name_hash("specials");
const uint32_t kPointsAvailable = name_hash("points_available");
const uint32_t kGoalManagerParams = name_hash("GoalManagerParams");
const uint32_t kParamsStruct = name_hash("GoalManager_Params");
const uint32_t kHasBeaten = name_hash("hasBeaten");
const uint32_t kIsLocked = name_hash("isLocked");
const uint32_t kHasSeen = name_hash("hasSeen");
const uint32_t kWinRecord = name_hash("win_record");
const uint32_t kGotBronze = name_hash("gotBronze");
const uint32_t kGotGold = name_hash("gotGold");
const uint32_t kGotSilver = name_hash("gotSilver");
const uint32_t kRewardGiven = name_hash("reward_given");

// out's names
const uint32_t kSkaters = name_hash("skaters");

constexpr size_t kCrcHeaderBytes = 20; // THPS4's: five words (0x00512EE0)
constexpr uint32_t kCrcStart = 0xFFFFFFFFU; // (the CRC's start: checksums' own)
constexpr uint32_t kWordBits = 32;
constexpr uint32_t kBitInWord = kWordBits - 1;

uint32_t word_at(std::span<const uint8_t> bytes, size_t at)
{
    uint32_t value = 0;
    std::memcpy(&value, bytes.subspan(at, 4).data(), 4);
    return value;
}

// The structure's bytes inside the container, or none (`why` says).
bool contents_of(script::Struct* spec, std::span<const uint8_t> bytes, std::span<const uint8_t>* out, std::string* why)
{
    uint32_t container = 0;
    spec->read_hash_value(kContainer, &container, 0);
    if (container == kNameHeader) {
        // (THPS3's .opt: the file's title as a C string, then the structure - 0x00414D50)
        const auto end = std::ranges::find(bytes, uint8_t{0});
        if (end == bytes.end()) {
            *why = "no title";
            return false;
        }
        *out = bytes.subspan(static_cast<size_t>(end - bytes.begin()) + 1);
        return true;
    }
    if (container == kCrcHeader) {
        // (THPS4's .CAR - 0x00512EE0 writes it, 0x00515270 checks it: the file's CRC with its own word zeroed, the
        // summary's CRC, the summary's size, the size of what is used, the version; then the summary and the contents)
        if (bytes.size() < kCrcHeaderBytes) {
            *why = "too short";
            return false;
        }
        const uint32_t file_crc = word_at(bytes, 0);
        const uint32_t summary_crc = word_at(bytes, 4);
        const uint32_t summary_size = word_at(bytes, 8);
        const uint32_t used = word_at(bytes, 12);
        const int version = static_cast<int>(word_at(bytes, 16));
        int wanted = 0;
        if (spec->fetch_int_value(kVersion, &wanted, 0) && wanted != version) {
            *why = text::format("version %d, not %d", version, wanted);
            return false;
        }
        if (used < kCrcHeaderBytes + summary_size || used > bytes.size() || summary_size > used) {
            *why = "sizes past the file";
            return false;
        }
        const std::span<const uint8_t> summary = bytes.subspan(kCrcHeaderBytes, summary_size);
        constexpr std::array<uint8_t, 4> kZeroWord{};
        uint32_t crc = checksums::extend_crc_with_buffer(kZeroWord, kCrcStart);
        crc = checksums::extend_crc_with_buffer(bytes.subspan(4, used - 4), crc);
        if (checksums::extend_crc_with_buffer(summary, kCrcStart) != summary_crc || crc != file_crc) {
            *why = "its checksum is wrong (damaged)";
            return false;
        }
        *out = bytes.subspan(kCrcHeaderBytes + summary_size, used - kCrcHeaderBytes - summary_size);
        return true;
    }
    *why = "the career's import names no container";
    return false;
}

bool bit_set(script::Array* words, uint32_t bit)
{
    const uint32_t word = bit >> 5U;
    return words != nullptr && word < words->extent() && words->kind_tag() == script::QbValueKind::kInteger &&
        ((words->fetch_part(word) >> (bit & kBitInWord)) & 1U) != 0U;
}

script::Array* list_in(script::Struct* in, uint32_t name)
{
    script::Array* list = nullptr;
    return in != nullptr && in->fetch_list(name, &list, 0) ? list : nullptr;
}
script::Struct* struct_in(script::Struct* in, uint32_t name)
{
    script::Struct* inner = nullptr;
    return in != nullptr && in->read_sub_struct(name, &inner, 0) ? inner : nullptr;
}

bool in_list(script::Array* list, uint32_t name)
{
    for (uint32_t i = 0; list != nullptr && i < list->extent(); ++i) {
        if (list->fetch_part(i) == name) {
            return true;
        }
    }
    return false;
}

// Every goal of the career (its levels' goal lists).
std::vector<uint32_t> career_goals(script::Struct* entry)
{
    std::vector<uint32_t> out;
    script::Array* levels = list_in(entry, kLevels);
    for (uint32_t i = 0; levels != nullptr && i < levels->extent(); ++i) {
        script::Array* goals = list_in(levels->struct_at(i), kGoals);
        for (uint32_t k = 0; goals != nullptr && k < goals->extent(); ++k) {
            out.push_back(goals->fetch_part(k));
        }
    }
    return out;
}

// (round TWINTH24) A career level by its source game's level number: the number its load script's CareerStartLevel set
// (the level structure's source_career_level - THPS3's LevelNum_<x>, THPS4's / THUG1's level_number), which indexes the
// save's LevelFlags, and its load script, which keys its numbered flags (level_flag_key).
struct NumberedLevel {
    int number = 0;
    uint32_t load = 0;
};
std::vector<NumberedLevel> numbered_levels(script::Struct* entry)
{
    static const uint32_t kLoadScript = name_hash("load_script");
    static const uint32_t kSourceCareerLevel = name_hash("source_career_level");
    std::vector<NumberedLevel> out;
    script::Array* levels = list_in(entry, kLevels);
    for (uint32_t i = 0; levels != nullptr && i < levels->extent(); ++i) {
        script::Struct* level = levels->struct_at(i);
        NumberedLevel one;
        if (level == nullptr || !level->read_hash_value(kLoadScript, &one.load, 0) || one.load == 0U) {
            continue;
        }
        script::Struct* structure = ported_career::resident_front_end::level_structure(one.load);
        if (structure != nullptr && structure->fetch_int_value(kSourceCareerLevel, &one.number, 0) && one.number >= 0) {
            out.push_back(one);
        }
    }
    return out;
}

// A won goal's saved state as the goal manager keeps it (goal_data: Objective::restore_save_block; a competition's
// ContestObjective's - its gotBronze always written: missing, it reads as a medal).
void put_won(CareerPart* out, uint32_t goal, int medal)
{
    if (out->goals->has_entry_named(goal)) {
        return;
    }
    const script::StructPtr data = script::make_struct();
    data->put_int(checksums::Name{kHasBeaten}, 1);
    data->put_int(checksums::Name{kIsLocked}, 0);
    data->put_int(checksums::Name{kHasSeen}, 1);
    data->put_int(checksums::Name{kWinRecord}, medal);
    data->put_int(checksums::Name{kGotBronze}, medal != 0 ? 1 : 0);
    data->put_int(checksums::Name{kRewardGiven}, 1);
    out->goals->put_sub_struct(goal, data.get());
    out->rewarded.emplace_back(goal, medal);
    ++out->goals_beaten;
}

// THPS4's goal manager records (GoalManagerParams.<goal id> - 0x004E8CE0 writes each): a won goal, and a main goal
// the source had opened (a tier goal is never imported open unless won - the career's tiers open them).
void read_goal_records(script::Struct* spec, script::Struct* top, const std::vector<uint32_t>& goals, CareerPart* out)
{
    script::Struct* records = struct_in(top, kGoalManagerParams);
    script::Array* tiers = list_in(spec, kTierGoals);
    for (const uint32_t goal : goals) {
        script::Struct* record = struct_in(records, goal);
        if (record == nullptr) {
            continue;
        }
        int beaten = 0;
        int locked = 1;
        int seen = 0;
        record->fetch_int_value(kHasBeaten, &beaten, 0);
        record->fetch_int_value(kIsLocked, &locked, 0);
        record->fetch_int_value(kHasSeen, &seen, 0);
        if (beaten != 0) {
            // (a competition's place: gotGold / gotSilver are names - 1 when won - and gotBronze an integer, 0x00551970)
            int medal = 0;
            uint32_t got = 0;
            int bronze = 0;
            if (record->read_hash_value(kGotGold, &got, 0) && got != 0U) {
                medal = 1;
            } else if (record->read_hash_value(kGotSilver, &got, 0) && got != 0U) {
                medal = 2;
            } else if (record->has_entry_named(kGotBronze) && record->fetch_int_value(kGotBronze, &bronze, 0) &&
                       bronze != 0) {
                medal = 3;
            }
            put_won(out, goal, medal);
            if (medal == 0) {
                int record_value = 0;
                script::Struct* won = struct_in(out->goals.get(), goal);
                if (won != nullptr && record->fetch_int_value(kWinRecord, &record_value, 0)) {
                    won->put_int(checksums::Name{kWinRecord}, record_value);
                }
            }
        } else if (locked == 0 && !in_list(tiers, goal)) {
            const script::StructPtr data = script::make_struct();
            data->put_int(checksums::Name{kHasBeaten}, 0);
            data->put_int(checksums::Name{kIsLocked}, 0);
            data->put_int(checksums::Name{kHasSeen}, seen != 0 ? 1 : 0);
            data->put_int(checksums::Name{kWinRecord}, 0);
            out->goals->put_sub_struct(goal, data.get());
        }
    }
}

// The source skater's key map ({<key combo>=<trick>} - its named entries; the unnamed are groups the career's default
// map already holds) and specials (the slots' array) for career_profile::overlay_bindings.
void read_bindings(script::Struct* top, uint32_t current, Imported* out)
{
    const script::StructPtr skaters = script::make_struct();
    for (script::Component* part = top->step_to_entry(nullptr); part; part = top->step_to_entry(part)) {
        script::Struct* info = struct_in(struct_in(top, part->name), kInfo);
        script::Struct* mapping = struct_in(info, kTrickMapping);
        if (part->name == 0U || mapping == nullptr) {
            continue;
        }
        const script::StructPtr bindings = script::make_struct();
        const script::StructPtr keys = script::make_struct();
        for (script::Component* key = mapping->step_to_entry(nullptr); key; key = mapping->step_to_entry(key)) {
            uint32_t trick = 0;
            if (key->name != 0U && script::value_kind(*key) == script::QbValueKind::kName &&
                mapping->read_hash_value(key->name, &trick, 0)) {
                keys->put_name_key(checksums::Name{key->name}, trick);
            }
        }
        bindings->put_sub_struct(kTrickMapping, keys.get());
        script::Array* slots = list_in(struct_in(info, kSpecials), 0U);
        if (slots != nullptr && slots->kind_tag() == script::QbValueKind::kStruct) {
            bindings->append_array_value(kSpecials, slots);
        }
        skaters->put_sub_struct(part->name, bindings.get());
    }
    if (current != 0U) {
        out->profile->put_name_key(checksums::Name{kSkaterCareer}, current);
    }
    out->profile->put_sub_struct(kSkaters, skaters.get());
}

// The current skater's stats - the career's stat names - and points_available (raised to the career's stat floor).
void read_stats(script::Struct* entry, script::Struct* skater_info, script::Struct* stats, std::vector<std::string>* notes)
{
    script::Array* names = list_in(entry, kStatNames);
    if (names == nullptr || skater_info == nullptr) {
        return;
    }
    int floor = 0;
    entry->fetch_int_value(kStatFloor, &floor, 0);
    for (uint32_t i = 0; i < names->extent(); ++i) {
        uint32_t stat = 0;
        int value = 0;
        script::Struct* row = names->struct_at(i);
        if (row != nullptr && row->read_hash_value(kStatName, &stat, 0) && skater_info->fetch_int_value(stat, &value, 0)) {
            if (value < floor) {
                notes->push_back(text::format("%s %d raised to the career's floor %d",
                                                  script::find_checksum_name_or_unknown(stat), value, floor));
                value = floor;
            }
            stats->put_int(checksums::Name{stat}, value);
        }
    }
    int points = 0;
    if (skater_info->fetch_int_value(kPointsAvailable, &points, 0)) {
        stats->put_int(checksums::Name{kPointsAvailable}, points);
    }
}

// (round PERSKATER) The bit arrays of one career (`career`: a skater's Career - THPS3 -, or the save's - THPS4) read into
// `out`: its global flags (from shared_from on, the first skater's career's - THPS3, 0x00420FE0), its goals won, its level
// flags.
struct Bits {
    script::Struct* spec = nullptr;
    int level_words = 0;
    int shared_from = -1;
    script::Struct* first_career = nullptr;
    std::vector<NumberedLevel> levels; // (round TWINTH24) the career's levels by their source number
};

// (round TWINTH24) Whether bit `bit` of level `level`'s LevelFlags is one of the spec's named flags (level_flag_bits).
bool named_level_bit(script::Struct* spec, int level, int bit)
{
    script::Array* rows = list_in(spec, kLevelFlagBits);
    for (uint32_t i = 0; rows != nullptr && i < rows->extent(); ++i) {
        script::Struct* row = rows->struct_at(i);
        int its_level = 0;
        int its_bit = 0;
        if (row != nullptr && row->fetch_int_value(kLevel, &its_level, 0) && its_level == level &&
            row->fetch_int_value(kBit, &its_bit, 0) && its_bit == bit) {
            return true;
        }
    }
    return false;
}

// The bits a level has in LevelFlags (level_words words, at most the level's numbered flags).
int level_flag_bits_of(int level_words)
{
    return std::min(level_words * static_cast<int>(kWordBits), kLevelFlagCount);
}

void read_bits(const Bits& b, script::Struct* career, const std::vector<uint32_t>& goals, CareerPart* out)
{
    script::Array* flag_map = list_in(b.spec, kGlobalFlags);
    for (uint32_t i = 0; flag_map != nullptr && i < flag_map->extent(); ++i) {
        script::Struct* row = flag_map->struct_at(i);
        int bit = 0;
        uint32_t flag = 0;
        if (row == nullptr || !row->fetch_int_value(kBit, &bit, 0) || !row->read_hash_value(kFlag, &flag, 0)) {
            continue;
        }
        script::Struct* from = b.shared_from >= 0 && bit >= b.shared_from && b.first_career != nullptr ? b.first_career : career;
        if (bit_set(list_in(from, kGlobalFlagWords), static_cast<uint32_t>(bit))) {
            out->flags.push_back(flag);
        }
    }
    script::Array* goal_bits = list_in(b.spec, kGoalBits);
    for (uint32_t i = 0; goal_bits != nullptr && i < goal_bits->extent(); ++i) {
        script::Struct* row = goal_bits->struct_at(i);
        int level = 0;
        int bit = 0;
        int medal = 0;
        uint32_t goal = 0;
        if (row == nullptr || !row->fetch_int_value(kLevel, &level, 0) || !row->fetch_int_value(kBit, &bit, 0) ||
            !row->read_hash_value(kGoal, &goal, 0)) {
            continue;
        }
        row->fetch_int_value(kMedal, &medal, 0);
        if (bit_set(list_in(career, kGoalFlags), static_cast<uint32_t>((level * b.level_words * static_cast<int>(kWordBits)) + bit)) &&
            std::ranges::find(goals, goal) != goals.end()) {
            put_won(out, goal, medal); // (a competition's medal bits from the best: put_won keeps the first)
        }
    }
    script::Array* level_bits = list_in(b.spec, kLevelFlagBits);
    for (uint32_t i = 0; level_bits != nullptr && i < level_bits->extent(); ++i) {
        script::Struct* row = level_bits->struct_at(i);
        int level = 0;
        int bit = 0;
        uint32_t flag = 0;
        if (row != nullptr && row->fetch_int_value(kLevel, &level, 0) && row->fetch_int_value(kBit, &bit, 0) &&
            row->read_hash_value(kFlag, &flag, 0) &&
            bit_set(list_in(career, kLevelFlags), static_cast<uint32_t>((level * b.level_words * static_cast<int>(kWordBits)) + bit))) {
            out->flags.push_back(flag);
        }
    }
    // (round TWINTH24) every other bit of a career level's LevelFlags: that level's numbered flag - THPS3's SetFlag
    // (0x004BB260) of the career module's level, which the career copy runs as PortedCareer_SetLevelFlag flag=<n>
    // (Foundry's STAT_SET_<x> - the stat point set CreateTrickPoints2 picks once -, CJR_FLAG_GEN_OPEN, the valve peds
    // freed...). Before, only the named bits came across: a THPS3 save's Foundry drew another stat point set and its
    // freed peds stood at their valves.
    const int per_level = level_flag_bits_of(b.level_words);
    for (const NumberedLevel& level : b.levels) {
        for (int bit = 0; bit < per_level; ++bit) {
            const auto at = static_cast<uint32_t>((level.number * b.level_words * static_cast<int>(kWordBits)) + bit);
            if (bit_set(list_in(career, kLevelFlags), at) && !named_level_bit(b.spec, level.number, bit)) {
                out->flags.push_back(level_flag_key(level.load, bit));
            }
        }
    }
}

std::string parent_of(const std::string& path)
{
    const size_t at = path.find_last_of("\\/");
    return at == std::string::npos ? std::string() : path.substr(0, at + 1);
}

} // namespace

// (round T3CHEATS) A goal's won state put in `goals` (goal_data's form) as a source game's own career write sets it -
// THPS3's SetGoal (0x004BAF60), a goal's bit: beaten, seen, unlocked, its rewards counted given; a competition's medal
// (1 gold - 3 bronze) the better of the two when it was won before. Returns true when the goal wasn't beaten before.
bool put_won_goal(script::Struct* goals, uint32_t goal, int medal)
{
    script::Struct* saved = nullptr;
    int beaten = 0;
    if (goals->read_sub_struct(goal, &saved, 0) && saved != nullptr && saved->fetch_int_value(kHasBeaten, &beaten, 0) &&
        beaten != 0) {
        int kept = 0;
        saved->fetch_int_value(kWinRecord, &kept, 0);
        if (medal != 0 && (kept == 0 || medal < kept)) {
            saved->put_int(checksums::Name{kWinRecord}, medal);
            saved->put_int(checksums::Name{kGotBronze}, 1);
        }
        return false;
    }
    goals->erase_module(goal);
    CareerPart part;
    put_won(&part, goal, medal);
    goals->append_structure_if_any(part.goals.get());
    return true;
}

std::string find_save(script::Struct* spec)
{
    const char* path = nullptr;
    if (spec == nullptr || !spec->fetch_text(kPath, &path, 0) || path == nullptr || *path == '\0') {
        return {};
    }
    const char* pattern = nullptr;
    std::string folder;
    std::string wanted;
    if (spec->fetch_text(kPattern, &pattern, 0) && pattern != nullptr) {
        folder = std::string(path) + "\\";
        wanted = folder + pattern;
    } else {
        folder = parent_of(path);
        wanted = path;
    }
    std::string newest;
    uint64_t newest_time = 0;
    fs::list(wanted.c_str(), [&](const fs::Found& found) {
        if (!found.folder && (newest.empty() || found.write_time > newest_time)) {
            newest = folder + found.name;
            newest_time = found.write_time;
        }
        return true;
    });
    return newest;
}

bool read(script::Struct* spec, script::Struct* entry, std::span<const uint8_t> bytes, Imported* out, std::string* why)
{
    std::span<const uint8_t> contents;
    if (spec == nullptr || entry == nullptr || !contents_of(spec, bytes, &contents, why)) {
        return false;
    }
    const script::NameLists names{.short_names = list_in(spec, kNames), .medium_names = nullptr};
    if (!script::struct_buffer_readable(contents, script::BufferSource::kSaveFile, names)) {
        *why = "its structure is damaged";
        return false;
    }
    const script::StructPtr top = script::make_struct();
    script::decode_from_bytes(top.get(), contents.data(), contents.size(), script::BufferSource::kSaveFile, names);
    uint32_t current = 0;
    if (!top->read_hash_value(kCurrentSkater, &current, 0)) {
        *why = "no current skater - not a career save";
        return false;
    }
    script::Struct* skater = struct_in(top.get(), current);

    // the career's bit arrays: the current skater's (THPS3) or the save's (THPS4)
    uint32_t where = 0;
    spec->read_hash_value(kCareer, &where, 0);
    script::Struct* career = where == kSkaterCareer ? struct_in(skater, kSkaterCareerStruct) : struct_in(top.get(), kCareer);
    // (THPS3: global flags from shared_flags_from on are the first skater's career's - 0x00420FE0)
    script::Struct* first_career = nullptr;
    for (script::Component* part = top->step_to_entry(nullptr); part && first_career == nullptr;
         part = top->step_to_entry(part)) {
        first_career = struct_in(struct_in(top.get(), part->name), kSkaterCareerStruct);
    }
    int level_words = 0;
    int shared_from = -1;
    spec->fetch_int_value(kLevelWords, &level_words, 0);
    spec->fetch_int_value(kSharedFlagsFrom, &shared_from, 0);

    const std::vector<uint32_t> goals = career_goals(entry);
    const Bits bits{.spec = spec, .level_words = level_words, .shared_from = shared_from, .first_career = first_career,
                    .levels = numbered_levels(entry)};
    read_bits(bits, career, goals, out);
    int records = 0;
    if (spec->fetch_int_value(kGoalRecords, &records, 0) && records != 0) {
        read_goal_records(spec, top.get(), goals, out);
    }

    // goal points and cash: the save's (THPS4's GoalManager_Params), else the career's points for the goals won
    script::Struct* param_map = struct_in(spec, kParams);
    script::Struct* saved_params = struct_in(struct_in(top.get(), kGoalManagerParams), kParamsStruct);
    for (script::Component* key = param_map != nullptr ? param_map->step_to_entry(nullptr) : nullptr; key;
         key = param_map->step_to_entry(key)) {
        uint32_t field = 0;
        int value = 0;
        if (param_map->read_hash_value(key->name, &field, 0) && saved_params != nullptr &&
            saved_params->fetch_int_value(field, &value, 0)) {
            out->params->put_int(checksums::Name{key->name}, value);
        }
    }
    read_stats(entry, struct_in(skater, kInfo), out->stats.get(), &out->notes);
    read_bindings(top.get(), current, out);

    // (round PERSKATER) every skater's own part: its stats (each skater's `info`), and with career=skater its own Career
    // - shared flags the first skater's, as for the current skater (THPS3.exe 0x004BB370 / 0x00420FE0)
    out->current = current;
    for (script::Component* part = top->step_to_entry(nullptr); part; part = top->step_to_entry(part)) {
        script::Struct* one = struct_in(top.get(), part->name);
        script::Struct* info = struct_in(one, kInfo);
        if (part->name == 0U || info == nullptr) {
            continue;
        }
        SkaterImport own;
        own.skater = part->name;
        std::vector<std::string> unused;
        read_stats(entry, info, own.stats.get(), &unused);
        script::Struct* own_career = where == kSkaterCareer ? struct_in(one, kSkaterCareerStruct) : nullptr;
        if (own_career != nullptr) {
            own.career = true;
            read_bits(bits, own_career, goals, &own);
        }
        out->skaters.push_back(std::move(own));
    }
    return true;
}

bool decode_file(script::Struct* spec, std::span<const uint8_t> bytes, script::Struct* out, std::string* title,
                 std::string* why)
{
    uint32_t container = 0;
    if (spec == nullptr || !spec->read_hash_value(kContainer, &container, 0) || container != kNameHeader) {
        *why = "not a name_header file";
        return false;
    }
    std::span<const uint8_t> contents;
    if (!contents_of(spec, bytes, &contents, why)) {
        return false;
    }
    title->assign(reinterpret_cast<const char*>(bytes.data()), bytes.size() - contents.size() - 1);
    const script::NameLists names{.short_names = list_in(spec, kNames), .medium_names = nullptr};
    if (!script::struct_buffer_readable(contents, script::BufferSource::kSaveFile, names)) {
        *why = "its structure is damaged";
        return false;
    }
    script::decode_from_bytes(out, contents.data(), contents.size(), script::BufferSource::kSaveFile, names);
    return true;
}

std::string encode_file(script::Struct* spec, const char* title, script::Struct* top, uint32_t max_bytes)
{
    const script::NameLists names{.short_names = list_in(spec, kNames), .medium_names = nullptr};
    std::vector<uint8_t> buffer(max_bytes);
    const uint32_t size = script::emit_into_buffer(top, buffer.data(), max_bytes, names);
    if (size == 0U) {
        return {};
    }
    std::string out(title);
    out.push_back('\0');
    out.append(reinterpret_cast<const char*>(buffer.data()), size);
    return out;
}

void read_one_skater(script::Struct* spec, script::Struct* entry, script::Struct* skater, SkaterImport* out)
{
    int level_words = 0;
    spec->fetch_int_value(kLevelWords, &level_words, 0);
    const Bits bits{.spec = spec, .level_words = level_words, .shared_from = -1, .first_career = nullptr,
                    .levels = numbered_levels(entry)};
    script::Struct* career = struct_in(skater, kSkaterCareerStruct);
    if (career != nullptr) {
        out->career = true;
        read_bits(bits, career, career_goals(entry), out);
    }
    std::vector<std::string> notes;
    read_stats(entry, struct_in(skater, kInfo), out->stats.get(), &notes);
}

void read_skater_bindings(script::Struct* top, uint32_t skater, script::Struct* out)
{
    Imported made;
    read_bindings(top, skater, &made);
    out->append_structure_if_any(made.profile.get());
}

namespace {
void set_bit(std::vector<uint32_t>* words, int bit)
{
    const auto word = static_cast<size_t>(bit) >> 5U;
    if (bit >= 0 && word < words->size()) {
        (*words)[word] |= 1U << (static_cast<uint32_t>(bit) & kBitInWord);
    }
}
void put_words(script::Struct* out, uint32_t name, const std::vector<uint32_t>& words)
{
    const script::ArrayPtr array = script::make_array();
    array->configure_size_kind(static_cast<uint32_t>(words.size()), script::QbValueKind::kInteger);
    for (size_t i = 0; i < words.size(); ++i) {
        array->set_element(static_cast<uint32_t>(i), words[i]);
    }
    out->append_array_value(name, array.get());
}
} // namespace

void read_career_words(script::Struct* spec, script::Struct* entry, const CareerWords& words, CareerPart* out)
{
    const script::StructPtr career = script::make_struct();
    put_words(career.get(), kGoalFlags, words.goal_flags);
    put_words(career.get(), kLevelFlags, words.level_flags);
    put_words(career.get(), kGlobalFlagWords, words.global_flags);
    const script::StructPtr first = script::make_struct();
    put_words(first.get(), kGlobalFlagWords, words.first_global_flags);
    int level_words = 0;
    int shared_from = -1;
    spec->fetch_int_value(kLevelWords, &level_words, 0);
    spec->fetch_int_value(kSharedFlagsFrom, &shared_from, 0);
    const Bits bits{.spec = spec, .level_words = level_words, .shared_from = shared_from, .first_career = first.get(),
                    .levels = numbered_levels(entry)};
    read_bits(bits, career.get(), career_goals(entry), out);
}

void write_one_career(script::Struct* spec, script::Struct* entry, const std::map<uint32_t, int>& won,
                      script::Struct* flags, int goal_words, int level_words_total, int global_words, script::Struct* out)
{
    int level_words = 0;
    int shared_from = -1;
    spec->fetch_int_value(kLevelWords, &level_words, 0);
    spec->fetch_int_value(kSharedFlagsFrom, &shared_from, 0);
    std::vector<uint32_t> goal_flags(static_cast<size_t>(std::max(goal_words, 0)));
    std::vector<uint32_t> level_flags(static_cast<size_t>(std::max(level_words_total, 0)));
    std::vector<uint32_t> global_flags(static_cast<size_t>(std::max(global_words, 0)));
    const auto has_flag = [flags](uint32_t flag) {
        int value = 0;
        return flags != nullptr && flags->fetch_int_value(flag, &value, 0) && value != 0;
    };
    script::Array* flag_map = list_in(spec, kGlobalFlags);
    for (uint32_t i = 0; flag_map != nullptr && i < flag_map->extent(); ++i) {
        script::Struct* row = flag_map->struct_at(i);
        int bit = 0;
        uint32_t flag = 0;
        if (row != nullptr && row->fetch_int_value(kBit, &bit, 0) && row->read_hash_value(kFlag, &flag, 0) &&
            (shared_from < 0 || bit < shared_from) && has_flag(flag)) {
            set_bit(&global_flags, bit);
        }
    }
    const int level_bits = level_words * static_cast<int>(kWordBits);
    script::Array* goal_bits = list_in(spec, kGoalBits);
    for (uint32_t i = 0; goal_bits != nullptr && i < goal_bits->extent(); ++i) {
        script::Struct* row = goal_bits->struct_at(i);
        int level = 0;
        int bit = 0;
        int medal = 0;
        uint32_t goal = 0;
        if (row == nullptr || !row->fetch_int_value(kLevel, &level, 0) || !row->fetch_int_value(kBit, &bit, 0) ||
            !row->read_hash_value(kGoal, &goal, 0)) {
            continue;
        }
        row->fetch_int_value(kMedal, &medal, 0);
        const auto found = won.find(goal);
        // (a competition's row per medal: the bit of the medal won)
        if (found != won.end() && found->second == medal) {
            set_bit(&goal_flags, (level * level_bits) + bit);
        }
    }
    script::Array* level_map = list_in(spec, kLevelFlagBits);
    for (uint32_t i = 0; level_map != nullptr && i < level_map->extent(); ++i) {
        script::Struct* row = level_map->struct_at(i);
        int level = 0;
        int bit = 0;
        uint32_t flag = 0;
        if (row != nullptr && row->fetch_int_value(kLevel, &level, 0) && row->fetch_int_value(kBit, &bit, 0) &&
            row->read_hash_value(kFlag, &flag, 0) && has_flag(flag)) {
            set_bit(&level_flags, (level * level_bits) + bit);
        }
    }
    // (round TWINTH24) and each career level's numbered flags its bits (read_bits' rule the other way)
    const int per_level = level_flag_bits_of(level_words);
    for (const NumberedLevel& level : numbered_levels(entry)) {
        for (int bit = 0; bit < per_level; ++bit) {
            if (!named_level_bit(spec, level.number, bit) && has_flag(level_flag_key(level.load, bit))) {
                set_bit(&level_flags, (level.number * level_bits) + bit);
            }
        }
    }
    put_words(out, kGoalFlags, goal_flags);
    put_words(out, kLevelFlags, level_flags);
    put_words(out, kGlobalFlagWords, global_flags);
}

} // namespace career_import
