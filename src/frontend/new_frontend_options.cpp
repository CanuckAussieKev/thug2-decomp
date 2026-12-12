// NOT ORIGINAL - the new front end's Options screen's settings: a view of the settings model (new_frontend_options.h).

#include "frontend/new_frontend_options.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "engine/config/settings_levels.h"
#include "engine/config/settings_model.h"
#include "engine/config/settings_recommend.h"
#include "engine/config/settings_text.h"
#include "frontend/new_frontend_text.h"

namespace frontend::new_frontend::options {

namespace {

bool get_same(const std::string& a, const std::string& b)
{
    return a.size() == b.size() && _stricmp(a.c_str(), b.c_str()) == 0;
}

// The setting whose key is `key`: its index, -1 if none.
int find_key(const char* key)
{
    const std::vector<Spec>& specs = get_specs();
    for (size_t i = 0; i < specs.size(); ++i) {
        if (get_same(core::at(specs, i).key, key)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

} // namespace

namespace {

bool graphics_family(config::Group group)
{
    return group == config::Group::kGraphics || group == config::Group::kLighting || group == config::Group::kSurfaces ||
           group == config::Group::kSky || group == config::Group::kColour || group == config::Group::kCamera ||
           group == config::Group::kStyle || group == config::Group::kUpscaling;
}

// The tab a spec is shown in (the graphics families are one tab: Graphics).
config::Group tab_of(const Spec& spec)
{
    if (spec.setting < 0) {
        return config::Group::kGraphics;
    }
    const config::Group group = core::at(config::settings(), spec.setting).group;
    return graphics_family(group) ? config::Group::kGraphics : group;
}

struct GraphicsIndex {
    int guided = -1;
    int look = -1;
    std::vector<int> head;                 // per levels group
    std::vector<std::vector<int>> members; // per levels group: its settings' specs, in its order
};

const GraphicsIndex& graphics_index()
{
    static const GraphicsIndex kIndex = [] {
        GraphicsIndex index;
        const std::vector<Spec>& specs = get_specs();
        const std::vector<config::levels::Group>& groups = config::levels::groups();
        index.head.assign(groups.size(), -1);
        index.members.assign(groups.size(), {});
        for (size_t i = 0; i < specs.size(); ++i) {
            const Spec& spec = core::at(specs, i);
            if (spec.role == Role::kGuided) {
                index.guided = static_cast<int>(i);
            } else if (spec.role == Role::kLook) {
                index.look = static_cast<int>(i);
            } else if (spec.role == Role::kHead) {
                core::at(index.head, spec.level_group) = static_cast<int>(i);
            }
        }
        for (size_t g = 0; g < groups.size(); ++g) {
            for (const char* member : core::at(groups, g).members) {
                const int found = get_find("Graphics", member);
                if (found >= 0) {
                    core::at(index.members, g).push_back(found);
                }
            }
        }
        return index;
    }();
    return kIndex;
}

} // namespace

const std::vector<Spec>& get_specs()
{
    // (the model's settings that have a tab, in its order - then the Graphics tab's rows of its own)
    static const std::vector<Spec> kSpecs = [] {
        std::vector<Spec> specs;
        const std::vector<config::Setting>& all = config::settings();
        const std::vector<config::levels::Group>& groups = config::levels::groups();
        for (size_t i = 0; i < all.size(); ++i) {
            const config::Setting& setting = core::at(all, i);
            if (setting.group == config::Group::kNone) {
                continue;
            }
            const int fallback = config::match_choice(setting, setting.fallback);
            Spec spec{.section = setting.section,
                      .key = setting.key,
                      .label = setting.label,
                      .help = setting.help,
                      .choices = setting.choices,
                      .fallback = fallback < 0 ? 0 : fallback,
                      .apply = setting.apply,
                      .setting = static_cast<int>(i)};
            if (std::string_view(setting.section) == "Graphics" && graphics_family(setting.group)) {
                if (std::string_view(setting.key) == config::levels::kLookKey) {
                    spec.role = Role::kLook;
                } else {
                    spec.level_group = config::levels::group_of(setting.key);
                    for (size_t g = 0; g < groups.size(); ++g) {
                        if (core::at(groups, g).level_key != nullptr &&
                            std::string_view(core::at(groups, g).level_key) == setting.key) {
                            spec.role = Role::kHead;
                            spec.level_group = static_cast<int>(g);
                        }
                    }
                }
            }
            specs.push_back(std::move(spec));
        }
        // (the guided setup's entry, and the head of each group without levels: rows with no key of their own)
        specs.push_back({.section = "Graphics",
                         .key = "guided_setup",
                         .label = text_tools::kGuidedSetup,
                         .help = text_tools::kGuidedSetupHelp,
                         .choices = {{.value = "", .label = text_tools::kGuidedStart}},
                         .fallback = 0,
                         .apply = Apply::kLive,
                         .setting = -1,
                         .level_group = -1,
                         .role = Role::kGuided});
        for (size_t g = 0; g < groups.size(); ++g) {
            if (core::at(groups, g).level_key == nullptr) {
                specs.push_back({.section = "Graphics",
                                 .key = core::at(groups, g).id,
                                 .label = core::at(groups, g).name,
                                 .help = "",
                                 .choices = {{.value = "", .label = ""}},
                                 .fallback = 0,
                                 .apply = Apply::kLive,
                                 .setting = -1,
                                 .level_group = static_cast<int>(g),
                                 .role = Role::kHead});
            }
        }
        return specs;
    }();
    return kSpecs;
}

std::string check_tables()
{
    std::string problems = config::check_model() + config::levels::check_tables();
    const auto add = [&problems](const std::string& line) { problems += line + "\n"; };
    for (const config::GroupInfo& group : config::groups()) {
        bool any = false;
        for (const Spec& spec : get_specs()) {
            any = any || tab_of(spec) == group.group;
        }
        if (!any) {
            add(std::string("group ") + group.id + " has no rows");
        }
    }
    for (const Spec& spec : get_specs()) {
        if (spec.setting >= 0 && graphics_family(core::at(config::settings(), spec.setting).group) &&
            spec.role == Role::kPlain && spec.level_group < 0) {
            add(std::string("graphics row ") + spec.key + " is in no group of the Graphics tab");
        }
    }
    for (int choice = 1; choice < 4; ++choice) {
        for (const PresetValue& set : preset_values(choice)) {
            if (get_find("Graphics", set.key) < 0) {
                add(std::string("preset ") + std::to_string(choice) + ": " + set.key + " isn't offered by the screen");
            }
        }
    }
    return problems;
}

const std::vector<GroupSet>& bunches()
{
    // (resolved from the model once: a setting's tab and place are its declaration's)
    static const std::vector<GroupSet> kGroups = [] {
        std::vector<GroupSet> groups;
        const std::vector<Spec>& specs = get_specs();
        for (const config::GroupInfo& info : config::groups()) {
            GroupSet group{.id = info.id, .name = info.name, .rows = {}};
            for (size_t i = 0; i < specs.size(); ++i) {
                if (tab_of(core::at(specs, i)) == info.group) {
                    group.rows.push_back(static_cast<int>(i));
                }
            }
            groups.push_back(std::move(group));
        }
        assert(check_tables().empty() && "the settings model: see check_tables()");
        return groups;
    }();
    return kGroups;
}

std::vector<RowState> row_states(const config::Resolution& resolution, const std::vector<int>& choices)
{
    const std::vector<Spec>& specs = get_specs();
    std::vector<RowState> rows(specs.size());
    for (size_t i = 0; i < specs.size(); ++i) {
        const Spec& spec = core::at(specs, i);
        RowState& row = core::at(rows, i);
        row.possible.assign(spec.choices.size(), true);
        if (spec.role == Role::kHead && spec.setting >= 0 && spec.choices.size() > static_cast<size_t>(kCustomChoice)) {
            // (Custom is what the values say, never a thing to pick)
            core::at(row.possible, kCustomChoice) = std::cmp_less(i, choices.size()) && core::at(choices, i) == kCustomChoice;
        }
        if (spec.apply == Apply::kPreset || spec.setting < 0 || std::cmp_greater_equal(spec.setting, resolution.items.size())) {
            continue;
        }
        const config::Resolved& item = core::at(resolution.items, spec.setting);
        const config::Setting& setting = core::at(config::settings(), spec.setting);
        row.in_effect = item.in_effect;
        row.forced = item.forced;
        row.reason = item.reason;
        if (row.reason.empty() && !item.limits.empty()) {
            row.reason = item.limits.front(); // (in effect, only in part: the time of day online)
        }
        if (!item.conflicts.empty()) {
            row.conflict = item.conflicts.front();
        }
        for (size_t choice = 0; choice < spec.choices.size() && choice < item.blocked.size(); ++choice) {
            core::at(row.possible, choice) = core::at(item.blocked, choice).empty();
        }
        // (the value in use, where it isn't the one asked and is in effect: forced, or a choice not possible here)
        if (item.in_effect && item.value != item.asked) {
            row.shown = config::match_choice(setting, item.value);
        }
    }
    return rows;
}

const std::vector<PresetValue>& preset_values(int choice) { return config::preset_values(choice); }

int preset_of(const std::string& text)
{
    const std::vector<Spec>& specs = get_specs();
    constexpr int kPresets = 4; // (Custom, Original, High, Ultra)
    for (int choice = 1; choice < kPresets; ++choice) {
        bool all = true;
        for (const PresetValue& set : preset_values(choice)) {
            const int found = find_key(set.key);
            if (found < 0) {
                all = false;
                break;
            }
            const Spec& spec = core::at(specs, found);
            std::string value;
            const bool present = ini_get(text, {.section = spec.section, .key = spec.key}, &value);
            if (choice_of(spec, value, present) != choice_of(spec, set.value, true)) {
                all = false;
                break;
            }
        }
        if (all) {
            return choice;
        }
    }
    return 0;
}

int get_find(const std::string& section, const std::string& key)
{
    const std::vector<Spec>& specs = get_specs();
    for (size_t i = 0; i < specs.size(); ++i) {
        if (get_same(core::at(specs, i).section, section) && get_same(core::at(specs, i).key, key)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int choice_of(const Spec& spec, const std::string& value, bool present)
{
    if (!present) {
        return spec.fallback;
    }
    if (spec.setting < 0) {
        return spec.fallback;
    }
    // (an empty value is the game's default; a value between the choices: the fallback as well)
    const config::Setting& setting = core::at(config::settings(), spec.setting);
    std::string read = value;
    for (const config::Alias& alias : setting.aliases) {
        if (get_same(read, alias.from)) {
            read = alias.to;
        }
    }
    const int matched = config::match_choice(setting, read);
    return matched >= 0 ? matched : spec.fallback;
}

// --- the Graphics tab ---

std::vector<int> graphics_rows(const std::vector<bool>& open)
{
    const GraphicsIndex& index = graphics_index();
    std::vector<int> rows = {index.guided, index.look};
    for (size_t g = 0; g < index.head.size(); ++g) {
        rows.push_back(core::at(index.head, g));
        if (std::cmp_less(g, open.size()) && core::at(open, g)) {
            for (const int member : core::at(index.members, g)) {
                rows.push_back(member);
            }
        }
    }
    return rows;
}

bool is_child(const Spec& spec) { return spec.role == Role::kPlain && spec.level_group >= 0; }

int level_choice(const Spec& spec, const config::IniValues& ini)
{
    if (spec.role == Role::kLook) {
        return config::levels::look_of(ini);
    }
    if (spec.role == Role::kHead && spec.level_group >= 0) {
        const config::levels::Group& group = core::at(config::levels::groups(), spec.level_group);
        if (group.level_key == nullptr) {
            return -1;
        }
        const int level = config::levels::level_of(group, ini);
        return level < 0 ? kCustomChoice : level;
    }
    return -1;
}

namespace {

void add_writes(std::vector<std::pair<int, std::string>>* out, const config::levels::Writes& made)
{
    for (const auto& [key, value] : made) {
        const int found = config::find("Graphics", key.c_str());
        if (found >= 0) {
            out->emplace_back(found, value);
        }
    }
}

} // namespace

std::vector<std::pair<int, std::string>> writes_for(int option, int choice, const config::IniValues& ini,
                                                    const config::Capabilities& caps)
{
    std::vector<std::pair<int, std::string>> out;
    const std::vector<Spec>& specs = get_specs();
    if (option < 0 || std::cmp_greater_equal(option, specs.size())) {
        return out;
    }
    const Spec& spec = core::at(specs, option);
    if (choice < 0 || std::cmp_greater_equal(choice, spec.choices.size())) {
        return out;
    }
    const char* value = core::at(spec.choices, choice).value;
    if (spec.role == Role::kHead) {
        if (spec.level_group >= 0 && choice < config::levels::kLevelCount &&
            core::at(config::levels::groups(), spec.level_group).level_key != nullptr) {
            add_writes(&out, config::levels::choose_level(ini, core::at(config::levels::groups(), spec.level_group), choice));
        }
        return out;
    }
    if (spec.role == Role::kLook) {
        if (config::levels::look_of(ini) == choice) {
            return out;
        }
        if (choice == 0) {
            add_writes(&out, config::levels::choose_classic(ini));
        } else {
            const int level = std::max(config::levels::kLow, config::recommend::recommended_level(config::recommend::machine_of(caps)));
            add_writes(&out, config::levels::choose_enhanced(ini, level));
        }
        return out;
    }
    if (spec.role == Role::kGuided || spec.setting < 0) {
        return out;
    }
    if (spec.level_group >= 0) {
        add_writes(&out, config::levels::change_setting(ini, spec.key, value));
    } else {
        out.emplace_back(spec.setting, value);
    }
    return out;
}

bool first_run(const config::IniValues& ini)
{
    // (the guided setup was done, or the installer's recommendation - or the player - already chose)
    for (const char* key : {"look", "ray_tracing", "graphics_preset", "upscaler"}) {
        if (ini.contains(config::ini_slot("Graphics", key))) {
            return false;
        }
    }
    return true;
}

// --- the guided setup ---

std::vector<GuidedChoice> guided_choices(GuidedStep step, const config::Capabilities& caps)
{
    namespace tt = text_tools;
    const config::recommend::Machine machine = config::recommend::machine_of(caps);
    const int recommended = config::recommend::recommended_level(machine);
    switch (step) {
    case GuidedStep::kLook:
        return {{.name = config::text::kLookClassic, .line = tt::kGuidedLookClassicLine, .recommended = recommended == 0},
                {.name = config::text::kLookEnhanced, .line = tt::kGuidedLookEnhancedLine, .recommended = recommended > 0}};
    case GuidedStep::kQuality: {
        const int pick = std::max(config::levels::kLow, recommended);
        return {{.name = config::text::kLow, .line = tt::kGuidedLevelLow, .recommended = pick == config::levels::kLow},
                {.name = config::text::kMedium, .line = tt::kGuidedLevelMedium, .recommended = pick == config::levels::kMedium},
                {.name = config::text::kHigh, .line = tt::kGuidedLevelHigh, .recommended = pick == config::levels::kHigh},
                {.name = config::text::kGfxUltra, .line = tt::kGuidedLevelUltra, .recommended = pick == config::levels::kUltra}};
    }
    case GuidedStep::kUpscaling: {
        const char* quality = config::recommend::recommended_upscale_quality(machine);
        const auto is = [quality](const char* mode) { return quality != nullptr && std::string_view(quality) == mode; };
        return {{.name = tt::kGuidedUpscaleNameOff, .line = tt::kGuidedUpscaleOff, .recommended = quality == nullptr},
                {.name = tt::kGuidedUpscaleNameNative, .line = tt::kGuidedUpscaleNative, .recommended = is("dlaa")},
                {.name = tt::kGuidedUpscaleNameQuality, .line = tt::kGuidedUpscaleQuality, .recommended = is("quality")},
                {.name = tt::kGuidedUpscaleNameBalanced, .line = tt::kGuidedUpscaleBalanced, .recommended = is("balanced")},
                {.name = tt::kGuidedUpscaleNamePerformance, .line = tt::kGuidedUpscalePerformance,
                 .recommended = is("performance") || is("ultra")}};
    }
    case GuidedStep::kNone:
        break;
    }
    return {};
}

GuidedStep guided_next(GuidedStep step, int choice, const config::Capabilities& caps)
{
    switch (step) {
    case GuidedStep::kLook:
        return choice == 0 ? GuidedStep::kNone : GuidedStep::kQuality;
    case GuidedStep::kQuality:
        return caps.vulkan && caps.x64 ? GuidedStep::kUpscaling : GuidedStep::kNone;
    default:
        return GuidedStep::kNone;
    }
}

std::vector<std::pair<int, std::string>> guided_writes(GuidedStep step, int choice, const config::IniValues& ini,
                                                       const config::Capabilities& caps)
{
    std::vector<std::pair<int, std::string>> out;
    switch (step) {
    case GuidedStep::kLook:
        if (choice == 0) {
            add_writes(&out, config::levels::choose_classic(ini));
        }
        break;
    case GuidedStep::kQuality:
        add_writes(&out, config::levels::choose_enhanced(ini, config::levels::kLow + std::clamp(choice, 0, 3)));
        break;
    case GuidedStep::kUpscaling: {
        static constexpr std::array<const char*, 5> kModes = {nullptr, "dlaa", "quality", "balanced", "performance"};
        const char* quality = core::at(kModes, static_cast<size_t>(std::clamp(choice, 0, 4)));
        config::levels::Writes made;
        for (const auto& [key, value] : config::recommend::upscaling_writes(config::recommend::machine_of(caps), quality)) {
            made.emplace_back(key, value);
        }
        add_writes(&out, config::levels::change_settings(ini, made));
        break;
    }
    case GuidedStep::kNone:
        break;
    }
    return out;
}


} // namespace frontend::new_frontend::options
