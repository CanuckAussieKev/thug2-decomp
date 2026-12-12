#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "engine/config/ini_text.h"
#include "engine/config/settings_levels.h"
#include "engine/config/settings_model.h"

// NOT ORIGINAL - the new front end's Options screen (ours; see new_frontend.h): the settings of thug2-decomp.ini it
// offers - the settings model's (engine/config/settings_model.h: every setting with a tab, in its order) - and how each
// row stands: a setting that isn't in effect is greyed with the model's reason ("Needs Ray tracing"), one another
// setting sets shows the value in use, one that works against another says so. Pure (no files, no game).
namespace frontend::new_frontend::options {

using Apply = config::Apply;
using Choice = config::Choice;
using IniKey = config::IniKey;
using config::ini_get;
using config::ini_set;

// What a row is on the Graphics tab (every other tab's rows are plain): the guided setup's entry, the look, a group's head
// (its level, or - for a group without levels - only its name; opens and closes the group), or a setting.
enum class Role : uint8_t { kPlain, kGuided, kLook, kHead };

struct Spec {
    const char* section; // the ini section ("features", "Graphics", ...)
    const char* key;
    const char* label;
    const char* help;
    std::vector<Choice> choices;
    int fallback; // the choice when the key isn't there (the setting's default)
    Apply apply;
    int setting; // its index in config::settings() (-1: a row of the screen's own - the guided setup, a head without levels)
    // (the graphics levels, settings_levels.h) the group a Graphics row belongs to (-1: none), and its role there
    int level_group = -1;
    Role role = Role::kPlain;
};

struct GroupSet {
    const char* id;        // "graphics", ... (automation)
    const char* name;      // "Graphics"
    std::vector<int> rows; // indices into get_specs(), in the model's order
};

// Every option offered, and the groups (tabs) they are shown in.
const std::vector<Spec>& get_specs();
const std::vector<GroupSet>& bunches();

// --- the Graphics tab (settings_levels.h) ---

// The Graphics tab's rows as shown: the guided setup, the look, then each group - its head, and its settings beneath
// when `open` (one per levels::groups() entry) has it open. Indices into get_specs().
std::vector<int> graphics_rows(const std::vector<bool>& open);
// Whether the spec is a Graphics row below a group's head (drawn indented).
bool is_child(const Spec& spec);
// A head's / the look's / a setting's level as the ini's values say (the choice shown: 0 ... 4 the levels, 5 Custom; the look:
// 0 Classic, 1 Enhanced); -1 for any other row.
int level_choice(const Spec& spec, const config::IniValues& ini);
inline constexpr int kCustomChoice = config::levels::kLevelCount; // (a head's choice index for Custom)
// What choosing `choice` for row `option` writes: ([Graphics] setting index, value) - the row's own, and for a Graphics
// row the level keys that follow (settings_levels.h). The look's Enhanced is the level recommended for the machine.
std::vector<std::pair<int, std::string>> writes_for(int option, int choice, const config::IniValues& ini,
                                                    const config::Capabilities& caps);
// Whether no graphics choice was ever made (the ini has no `look`): the guided setup is offered once.
bool first_run(const config::IniValues& ini);

// --- the guided setup ---

enum class GuidedStep : uint8_t { kNone, kLook, kQuality, kUpscaling };
struct GuidedChoice {
    std::string name;
    std::string line; // what it does, short
    bool recommended = false;
};
// A step's choices on this machine, and the step after `step` when `choice` was made there (kNone: done).
std::vector<GuidedChoice> guided_choices(GuidedStep step, const config::Capabilities& caps);
GuidedStep guided_next(GuidedStep step, int choice, const config::Capabilities& caps);
// What choosing `choice` at `step` writes (setting index, value).
std::vector<std::pair<int, std::string>> guided_writes(GuidedStep step, int choice, const config::IniValues& ini,
                                                       const config::Capabilities& caps);
// What is wrong with the model or the screen's tables, one line each ("" when nothing): config::check_model()'s lines,
// a tab with no rows, a preset's key that isn't offered. (bunches() asserts it is empty; the options check prints it.)
std::string check_tables();

// The option `section`/`key` (any case): its index, -1 if none.
int get_find(const std::string& section, const std::string& key);

// The choice an ini value is (numbers compared as numbers: "1.50" is "1.5"); `present` false: the key isn't in the
// file - the fallback. A value matching no choice: the fallback too (the screen shows what the game uses for it ... as
// near as the choices go).
int choice_of(const Spec& spec, const std::string& value, bool present);

// --- each row as the settings model resolves it ---

struct RowState {
    bool in_effect = true; // greyed when not
    bool forced = false;   // another setting sets its value (`shown` is the one in use)
    std::string reason;    // why it is greyed, forced or not what was asked ("" none)
    std::string conflict;  // what works against it ("" none)
    int shown = -1;        // the choice in use when it isn't the one asked (forced, or not possible here); -1: as asked
    std::vector<bool> possible; // one per choice: offered here (3x on an RTX 50)
};
// One per get_specs() entry. `choices`: the choice each row shows now (a head's Custom is possible only while it is).
std::vector<RowState> row_states(const config::Resolution& resolution, const std::vector<int>& choices = {});

// --- the installer's graphics preset (not a row of the screen any more: the groups' levels replace it) ---

using PresetValue = config::PresetValue;
// What choosing the preset's `choice` writes ([Graphics] keys and values; none for Custom).
const std::vector<PresetValue>& preset_values(int choice);
// The preset the ini text's [Graphics] keys are (Custom, 0, when they are no preset's).
int preset_of(const std::string& text);

} // namespace frontend::new_frontend::options
