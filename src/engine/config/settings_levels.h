#pragma once

// NOT ORIGINAL - the graphics levels: the Options screen's Graphics tab (guided setup and the advanced list) over the
// settings model (settings_model.h). The graphics settings are gathered in GROUPS (Lighting, Shadows, ...). A group with
// levels has a table - one row per setting, its value at each level (Off, Low, Medium, High, Ultra); Off is the original's
// look (every effect off, the original's values) - so a level is nothing but a set of values of the settings it names.
// The level a group is at is found from the values (detect): the level whose every value the settings have, else Custom;
// the ini's `level_<group>` key (written by the screen) only decides between levels that share their values. The look -
// Classic or Enhanced - is found the same way: Classic is every group at Off (and the groups without levels at their
// original values), anything else Enhanced. One set of values; the screens are views of it.
//
// Pure (no files, no game): thug2_options_check holds the tables against the settings model.

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "engine/config/settings_model.h"

namespace config::levels {

// The levels, in order; kCustom: the values match no level.
inline constexpr int kOff = 0;
inline constexpr int kLow = 1;
inline constexpr int kMedium = 2;
inline constexpr int kHigh = 3;
inline constexpr int kUltra = 4;
inline constexpr int kLevelCount = 5;
inline constexpr int kCustom = -1;

const char* level_id(int level);   // "off", "low", "medium", "high", "ultra"; kCustom: "custom"
int level_from_id(const std::string& id); // the id's level; kCustom for "custom" or anything else

// One setting of a group's table: its value at each level (null: none at that level - the setting is left as it is
// there and not compared: a knob of an effect that level has off).
struct Row {
    const char* key;                          // a [Graphics] key
    std::array<const char*, kLevelCount> at;
};

struct Group {
    const char* id;        // "lighting", ...
    const char* name;      // the screen's name
    const char* level_key; // the ini key holding the level ("level_lighting"); null: the group has no levels
    std::vector<Row> rows; // the table (a group without levels: the Off column alone - its original values)
    std::vector<const char*> members; // every setting the group shows, in the screen's order (the table's keys among them)
};

const std::vector<Group>& groups();
// The group whose members include `key`; -1 if none.
int group_of(const char* key);
// A key written when the look is chosen.
inline constexpr const char* kLookKey = "look";

// The settings' values: `key` -> the value as the ini has it (the setting's default when it has none).
using Lookup = std::function<std::string(const char* key)>;
// A lookup over the ini's values (aliases read as their choices).
Lookup lookup_of(const IniValues& ini);

// Whether two values are the same (numbers as numbers: "1.50" is "1.5"; words in any case).
bool same(const std::string& a, const std::string& b);

// The level group `group` is at (kCustom when the values match none). `stored` is the level the ini's key holds (kCustom:
// none): of the levels that match, it, else the lowest.
int detect(const Group& group, const Lookup& value, int stored);
// Whether the group's values are `level`'s.
bool matches(const Group& group, const Lookup& value, int level);
// What choosing `level` for a group writes: its table's values for the level ([Graphics] key, value), without the group's
// own level key.
std::vector<PresetValue> writes(const Group& group, int level);

// Classic: every group at Off (the groups without levels at their original values).
bool is_classic(const Lookup& value);

// --- choosing: what the screen writes ---
// Each returns every [Graphics] key to write and its value - the values chosen and the level keys that follow (the look's
// and each group's: a changed knob turns its group's level to Custom in the ini; the chosen level is kept where several
// levels share the values) - without the ones the ini already has so.
using Writes = std::vector<std::pair<std::string, std::string>>;
Writes choose_level(const IniValues& ini, const Group& group, int level);   // a group at a level (kOff...kUltra)
Writes choose_classic(const IniValues& ini);                                // every group at Off
Writes choose_enhanced(const IniValues& ini, int level);                    // every group with levels at `level`
Writes change_setting(const IniValues& ini, const char* key, const char* value); // one setting changed
Writes change_settings(const IniValues& ini, const Writes& made);                // several

// The ini's level key's level for the group (kCustom: none stored).
int stored_level(const Group& group, const IniValues& ini);

// What the screen reads: the look's choice (0 Classic, 1 Enhanced) and each group's level, from the ini's values.
int look_of(const IniValues& ini);
int level_of(const Group& group, const IniValues& ini);

// --- (round CLASSICLOOK) the look changes as one ---
// The look: the members of the groups with levels and every setting choosing a look writes (the groups without levels'
// Off values: the upscaler, frame generation, the art style, the time and weather). A look setting read only at start-up (ray tracing - the device is
// made for it) changed while the game runs makes the whole look wait for the next start, never half of it.
bool in_look(const Setting& setting);
// What the game runs from the ini's values `now`: the start-up settings as they were at the start (`at_start`), and
// while the look waits for the next start every look setting as it ran when it began to wait - `before`, the running
// values until this read, kept in `held` (empty while the look doesn't wait).
IniValues running_ini(const IniValues& now, const IniValues& at_start, const IniValues& before, std::optional<IniValues>* held);
// Whether `setting`'s value in `now` isn't what it runs with in `running` (it waits for the next start); `running_value`
// (may be null) the value it runs with.
bool waits(const Setting& setting, const IniValues& now, const IniValues& running, std::string* running_value);

// What is wrong with the tables, one line each ("" when nothing): a key that isn't a [Graphics] setting, a value that isn't
// one of its choices, a table key outside the members, a member in two groups, Off and another level with the same values.
std::string check_tables();

} // namespace config::levels
