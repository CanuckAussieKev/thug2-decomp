#pragma once

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "engine/script/param_struct.h"

// NOT ORIGINAL (round SAVEIMPORT) - a source game's own career save read into its ported career
// (game/skate/ported_career.h): THPS3's Data\Settings\OptionsAndPros\main.opt, THPS4's Save\<name>.CAR. The formats are
// in docs/careers/save-import.md (each field with the address of THPS3's / THPS4's reference build that writes it).
//
// Both games save a script structure in the struct-buffer format THUG2 inherited (engine/script/struct_buffer.h), with
// their own short-name list (compress.qb WriteToBuffer_CompressionLookupTable_8 - the same 166 names in both, not
// THUG2's). What differs is data, the career entry's `save_import` (the converter's careers json, made into the overlay's
// ported_careers by the content pipeline):
//   path="<file or folder>" [pattern="*.CAR"]  the save: a file, or a folder's newest file of the pattern;
//   container=name_header | crc_header        a C string then the structure (THPS3's .opt files - 0x00414D50), or a
//                                             20-byte header - its CRC, the summary's CRC, the summary's size, the
//                                             file's size, the version - then the summary and the contents (THPS4's -
//                                             0x00512EE0); version=<n>: the header's version must be it;
//   names=[...]                               the short-name list;
//   career=skater | top                       where the career's bit arrays are: the current skater's profile's
//                                             `Career` (THPS3: one career per skater - 0x004BB370) or the top-level
//                                             `career` (THPS4 - 0x004DCBC0);
//   level_words=<n>                           32-bit words per level in GoalFlags / LevelFlags (THPS3: 2, THPS4: 8);
//   shared_flags_from=<n>                     global flags from n on are the first skater's career's (THPS3 - 0x00420FE0);
//   global_flags=[{bit flag} ...]             a global flag set -> the career's flag of that name;
//   goal_bits=[{level bit goal [medal]} ...]  a GoalFlags bit set -> the goal won (a competition's medal bits: its place);
//   level_flag_bits=[{level bit flag} ...]    a LevelFlags bit set -> the career's flag; (round TWINTH24) every other
//                                             LevelFlags bit of a career level - its level number the level
//                                             structure's source_career_level, as the source's CareerStartLevel -
//                                             is that level's numbered flag (level_flag_key), both ways;
//   goal_records=1                            the goal manager's saved goals (GoalManagerParams: THPS4's, the form THUG2's
//                                             goal manager kept - Objective::restore_save_block) of the career's goals;
//   tier_goals=[...]                          goals whose lock the career's goal tiers decide (never imported unlocked
//                                             unless won);
//   params={<career key>=<field> ...}         GoalManager_Params' fields taken (goal_points, total_goal_points, cash).
// The skater: the save's current skater (CurrentSkater) - its stats (the career's stat names) and points_available, and
// every source skater's key bindings and specials, by name onto THUG2's skater of that name (career_profile.h). (round
// PERSKATER) And every skater's own part - its stats, and with career=skater its own career - for a career kept per
// skater (ported_career.h).
namespace career_import {

// (round T1BRING) A level's own flags by number - THPS3's / THUG1's SetFlag / GetFlag flag=<n> of the level being played,
// which the converters run as PortedCareer_SetLevelFlag... flag=<n> - are career flags of their own: bit `bit` of the
// level whose load script is `load` (ported_career.cpp level_flag_param). kLevelFlagCount bits a level (THUG1's 256).
constexpr int kLevelFlagCount = 256;
[[nodiscard]] uint32_t level_flag_key(uint32_t load, int bit);

// What a career's goal and flag bits gave: the goals won (goal_data's form), their medals, the flags set.
struct CareerPart {
    script::StructPtr goals = script::make_struct(); // goal id -> its saved state (goal_data's form)
    std::vector<std::pair<uint32_t, int>> rewarded;  // the goals won (their medal - 0: none)
    std::vector<uint32_t> flags;                     // the career's flags set
    int goals_beaten = 0;
};

// (round PERSKATER) One source skater's own part: its career (`career` true - THPS3's career=skater: every skater's
// Career, its shared flags the first skater's as for the current one) and its stats (both games: each skater's `info`).
struct SkaterImport : CareerPart {
    uint32_t skater = 0;
    bool career = false;
    script::StructPtr stats = script::make_struct(); // its stats and points_available (empty: none)
};

// The import: the current skater's career (THPS3) or the save's one career (THPS4) in the CareerPart fields, its stats,
// and every skater's own part in `skaters` (the current one's too).
struct Imported : CareerPart {
    script::StructPtr params = script::make_struct();  // goal_points / total_goal_points / cash, those the save has
    script::StructPtr stats = script::make_struct();   // the career's stats and points_available (empty: none)
    script::StructPtr profile = script::make_struct(); // {skater=<name> skaters={<name>={trick_mapping={..} specials=[..]}}}
    uint32_t current = 0;                              // (round PERSKATER) the save's current skater
    std::vector<SkaterImport> skaters;                 // (round PERSKATER)
    std::string file;
    std::vector<std::string> notes; // what was left out, for the log
};

// The save the career's spec names (its newest file of the pattern, for a folder): its path, "" when there is none.
[[nodiscard]] std::string find_save(script::Struct* spec);

// The save's bytes read and mapped onto the career (`entry`: its ported_careers entry - its levels' goals and its
// stat names). False (`why` says) when the file isn't the spec's format or is damaged.
bool read(script::Struct* spec, script::Struct* entry, std::span<const uint8_t> bytes, Imported* out, std::string* why);

// (round T3LOAD) A file in the spec's container (name_header only - THPS3's: its title, then the structure) decoded with
// the spec's short names into `out`, its title in `title`. False (`why` says) when it isn't the format or is damaged.
bool decode_file(script::Struct* spec, std::span<const uint8_t> bytes, script::Struct* out, std::string* title,
                 std::string* why);
// The other way: `top` as such a file's bytes - `title`, its terminator, then the structure (names shortened with the
// spec's list, as THPS3.exe's 0x0042A070 writes them). Empty when it doesn't fit `max_bytes`.
[[nodiscard]] std::string encode_file(script::Struct* spec, const char* title, script::Struct* top, uint32_t max_bytes);
// (round T3LOAD) One source skater's structure ({version_number Appearance info Career DeckFlags} - THPS3.exe
// 0x004BC950) read as a skater's own part: its Career's bits (career=skater specs) and its info's stats. Every global
// flag is read from its own Career (a saved skater's file holds it alone).
void read_one_skater(script::Struct* spec, script::Struct* entry, script::Struct* skater, SkaterImport* out);

// (round PHYS21) A career's bit arrays as words (THPS3's Career in memory - the physics recorder's header: GoalFlags,
// LevelFlags, GlobalFlags, and the first skater's GlobalFlags for the shared ones) mapped as a save's are: the goals won
// (goals_beaten counted) and the flags set.
struct CareerWords {
    std::vector<uint32_t> goal_flags;
    std::vector<uint32_t> level_flags;
    std::vector<uint32_t> global_flags;
    std::vector<uint32_t> first_global_flags;
};
void read_career_words(script::Struct* spec, script::Struct* entry, const CareerWords& words, CareerPart* out);
// Its key bindings and specials ({trick_mapping specials} of the structure's skater `skater`) in the form
// career_profile::overlay_bindings takes ({skater=<name> skaters={<name>={trick_mapping specials}}}), added to `out`.
void read_skater_bindings(script::Struct* top, uint32_t skater, script::Struct* out);
// The other way: a skater's own part (`won` its goals won - goal id -> a competition's medal, 1 gold to 3 bronze, 0
// otherwise -, `flags` the flags it has set) as its Career ({GoalFlags LevelFlags GlobalFlags}: `goal_words`,
// `level_words_total` and `global_words` 32-bit words - THPS3.exe 0x004BB370 writes 32, 32 and 8) - only the bits the
// spec maps: each goal won its bit (a competition its medal's), each flag its bit. Bits from shared_flags_from on are
// left clear (the first skater's career holds those - 0x00420FE0). (round TWINTH24) `entry`: the career's entry - its
// levels' numbered flags their LevelFlags bits too.
void write_one_career(script::Struct* spec, script::Struct* entry, const std::map<uint32_t, int>& won,
                      script::Struct* flags, int goal_words, int level_words_total, int global_words, script::Struct* out);

// (round T3CHEATS) A goal's won state put in `goals` (goal_data's form) as a source game's career write sets it (THPS3's
// SetGoal 0x004BAF60): beaten, its rewards counted given; a competition's better medal kept. True when it wasn't beaten.
bool put_won_goal(script::Struct* goals, uint32_t goal, int medal);

} // namespace career_import
