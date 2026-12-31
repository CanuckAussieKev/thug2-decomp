// NOT ORIGINAL - the Look panel (look_panel.h).
#include "render_pc/look_panel.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "engine/config/settings_live.h"
#include "engine/config/settings_look.h"
#include "engine/config/settings_model.h"
#include "engine/config/settings_state.h"
#include "engine/ext/extension.h"
#include "engine/file/disk.h"
#include "engine/file/disk_files.h"
#include "engine/gfx/day_clock.h"
#include "engine/gfx/light_file.h"
#include "engine/gfx/look_panel.h"
#include "engine/gfx/rt_daylight.h"
#include "engine/pad_input/input_event.h"
#include "engine/pad_input/input_source.h"
#include "engine/sys/tool_gate.h"
#include "engine/ui/ui_backend.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"
#include "platform/screenshot_files.h"
#include "platform/sdl_keys.h"
#include "render_pc/overlay_context.h"
#include "render_pc/rt_light_world.h"

namespace render::look_panel {

namespace {

using config::look::Knob;
using config::look::Look;
using config::look::Shape;
using Value = std::optional<std::string>; // (none: put back - the setting's own value under it)

constexpr const char* kGraphics = "Graphics";
constexpr const char* kViewKey = "rt_debug_view";
constexpr std::size_t kMostUndo = 200;
constexpr std::size_t kSearchBytes = 48;
constexpr std::size_t kKeyBytes = 32;
constexpr float kPanelWidth = 400.0F;
constexpr float kLabelShare = 0.40F; // (of a row: the setting's name)
constexpr ImU32 kOwnColour = IM_COL32(255, 176, 48, 255); // (a value that is the level's own, or not the default)

enum class What : uint8_t {
    kSet,  // one setting: `key` = `value`
    kLook, // the level's whole look: `look`
    kUndo,
};

// One change asked for: by a control (`last` false while it is still held) or the console. Done in the order asked.
struct Change {
    What what = What::kSet;
    Look look;
    bool level = false; // (kSet) the level's look, else the player's settings
    std::string key;
    Value value;
    bool last = true;
};

// What a change replaced: the level's whole look, or one of the player's settings.
struct Undo {
    bool level = false;
    Look look;
    std::string key;
    Value value;
};

struct OtherLook {
    std::string name;
    Look look;
};

struct State {
    bool on = false;
    Host host = Host::kGame;
    bool photo = false;
    int key = SDL_SCANCODE_F5;
    int cursor_before = -1;
    OverlayContext overlay;
    // the level's look: the file's reading it came from, as it is now, and before the control now held moved it
    uint32_t level = 0;
    uint64_t reading = 0;
    Look look;
    std::optional<Look> look_before;
    // the player's settings a control now held moves: run over the ini's until it is let go
    config::IniValues held;
    config::IniValues opened; // (every knob's value when the panel opened: HOLD FOR BEFORE)
    config::IniValues previewed; // (what set_preview has now)
    std::vector<Change> asked;
    std::vector<Undo> undo;
    std::vector<OtherLook> others;
    std::string view = "off";
    std::string message;
    std::array<char, kSearchBytes> search{};
    bool every_level = false; // (the scope)
    bool before = false;      // (HOLD FOR BEFORE held)
    bool before_asked = false; // (the console's `before on`)
    bool lamps = false;
};

State& state()
{
    static core::NoDestroy<State> made;
    return made.get();
}

std::string lower(std::string text)
{
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string upper(std::string text)
{
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return text;
}

std::string slot_of(const std::string& key) { return config::ini_slot(kGraphics, key.c_str()); }

const config::Setting& setting_of(const Knob& knob)
{
    return core::at(config::settings(), static_cast<std::size_t>(config::find(kGraphics, knob.key)));
}

const std::string* own_value(const Look& look, const std::string& key)
{
    const auto found = std::ranges::find_if(look, [&key](const auto& each) { return each.first == key; });
    return found == look.end() ? nullptr : &found->second;
}

// The value a knob shows: the one it is held at, else what it runs with (as asked: whether or not it is in effect). A
// setting a level's load reads isn't run while it is held: shown from what runs, its slider went back under the hand and
// the old value was written when it was let go.
const std::string& value_now(const Knob& knob)
{
    const State& st = state();
    const auto held = st.held.find(slot_of(knob.key));
    return held != st.held.end() ? held->second : config::running().at(kGraphics, knob.key).asked;
}

// The player's own value, as thug2-decomp.ini has it (none: not in it).
Value ini_value(const std::string& key)
{
    const config::IniValues ini = config::file_values();
    const auto found = ini.find(slot_of(key));
    return found == ini.end() ? Value() : Value(found->second);
}

std::string number_text(float value)
{
    std::string text = text::format("%.3f", static_cast<double>(value));
    text.erase(text.find_last_not_of('0') + 1);
    if (text.ends_with('.')) {
        text.pop_back();
    }
    return text == "-0" ? "0" : text;
}

// --- the changes put to use (before the world is drawn: never while a frame is being recorded) ---

void remember(Undo step)
{
    State& st = state();
    st.undo.push_back(std::move(step));
    if (st.undo.size() > kMostUndo) {
        st.undo.erase(st.undo.begin());
    }
}

void run_level_look(bool quietly)
{
    config::live::set_quiet(quietly);
    config::live::level_look(config::look::slots(state().look));
    config::live::set_quiet(false);
}

void save_level_look()
{
    State& st = state();
    if (!rt_light_world::edit_level_look(st.look)) {
        st.message = "NO LEVEL";
        return;
    }
    const std::string why = rt_light_world::save_light_file();
    st.message = why.empty() ? "SAVED FOR THIS LEVEL" : "NOT SAVED: " + why;
}

void take_level_change(const Change& change)
{
    State& st = state();
    if (!st.look_before.has_value()) {
        st.look_before = st.look;
    }
    Look wanted = st.look;
    std::erase_if(wanted, [&change](const auto& each) { return each.first == change.key; });
    if (change.value.has_value()) {
        wanted.emplace_back(change.key, *change.value);
    }
    std::string dropped;
    wanted = config::look::checked(wanted, &dropped);
    if (!dropped.empty()) {
        st.message = dropped;
    }
    if (wanted != st.look) {
        st.look = std::move(wanted);
        run_level_look(!change.last);
    }
    if (change.last) {
        const Look before = *std::exchange(st.look_before, std::nullopt);
        if (before != st.look) {
            remember({.level = true, .look = before, .key = {}, .value = {}});
            save_level_look();
        }
    }
}

// The player's setting written (none: its line removed). What a level's load reads is only written: the level played isn't
// loaded again under the player's hands.
void write_player_setting(const std::string& key, const Value& value)
{
    State& st = state();
    const int index = config::find(kGraphics, key.c_str());
    if (index < 0) {
        st.message = key + ": no such setting";
        return;
    }
    const config::Setting& setting = core::at(config::settings(), static_cast<std::size_t>(index));
    if (setting.apply == config::Apply::kReload) {
        std::string normal;
        std::string why;
        if (value.has_value() && !config::live::check_value(setting, *value, &normal, &why)) {
            st.message = why;
            return;
        }
        const bool written = config::live::write({{.setting = index, .value = normal, .remove = !value.has_value()}});
        config::refresh_running();
        st.message = written ? "SAVED: IN WITH THE NEXT LEVEL LOAD" : "NOT SAVED";
        return;
    }
    const std::string name = std::string(kGraphics) + "/" + key;
    const config::live::Result result = value.has_value() ? config::live::set(name, *value) : config::live::reset(name);
    st.message = result.ok ? "SAVED FOR EVERY LEVEL" : result.text;
}

void take_player_change(const Change& change)
{
    State& st = state();
    if (!change.last && change.value.has_value()) {
        st.held[slot_of(change.key)] = *change.value;
        return;
    }
    const Value before = ini_value(change.key);
    if (before != change.value) {
        remember({.level = false, .look = {}, .key = change.key, .value = before});
        write_player_setting(change.key, change.value);
    }
    st.held.erase(slot_of(change.key)); // (written: the preview lets it go)
}

void undo_last()
{
    State& st = state();
    if (st.undo.empty()) {
        return;
    }
    const Undo step = std::move(st.undo.back());
    st.undo.pop_back();
    if (step.level) {
        st.look = step.look;
        run_level_look(false);
        save_level_look();
    } else {
        write_player_setting(step.key, step.value);
    }
    st.message = "UNDONE";
}

void replace_look(Look look)
{
    State& st = state();
    if (look == st.look) {
        return;
    }
    remember({.level = true, .look = st.look, .key = {}, .value = {}});
    st.look = std::move(look);
    run_level_look(false);
    save_level_look();
}

void note_opened()
{
    State& st = state();
    st.opened.clear();
    for (const Knob& knob : config::look::knobs()) {
        if (setting_of(knob).apply == config::Apply::kLive) {
            st.opened[slot_of(knob.key)] = value_now(knob);
        }
    }
}

// The level's look read with its light file: a level arrived, or its file was read again.
void follow_level()
{
    State& st = state();
    const rt_light_world::FileNow now = rt_light_world::light_file_now();
    if (now.level == st.level && now.reading == st.reading) {
        return;
    }
    st.level = now.level;
    st.reading = now.reading;
    st.undo.clear();
    st.look_before.reset();
    std::string dropped;
    Look look = now.file != nullptr && now.found ? config::look::checked(now.file->look, &dropped) : Look{};
    if (!dropped.empty()) {
        get_log("look: level %08x - left out of its look: %s", now.level, dropped.c_str());
    }
    if (look != st.look) {
        st.look = std::move(look);
        run_level_look(false);
        std::string told;
        for (const auto& [key, value] : st.look) {
            told += " " + key + "=" + value;
        }
        get_log("look: level %08x - %s%s", now.level, st.look.empty() ? "no look of its own" : "its own look:", told.c_str());
    }
    if (st.on) {
        note_opened();
    }
}

void put_to_use()
{
    State& st = state();
    follow_level();
    for (const Change& change : std::exchange(st.asked, {})) {
        if (change.what == What::kUndo) {
            undo_last();
        } else if (change.what == What::kLook) {
            replace_look(change.look);
        } else if (change.level) {
            take_level_change(change);
        } else {
            take_player_change(change);
        }
    }
    config::IniValues wanted = st.held;
    if (st.on && (st.before || st.before_asked)) {
        wanted = st.opened;
    }
    if (st.on && st.view != "off") {
        wanted[config::ini_slot("debug", kViewKey)] = st.view;
    }
    if (wanted != st.previewed) {
        st.previewed = wanted;
        config::live::set_quiet(true);
        config::live::preview(std::move(wanted));
        config::live::set_quiet(false);
    }
}

// --- the other levels' looks ---

class LookFiles final : public fs::FoundVisitor {
public:
    bool found(const fs::Found& file) override
    {
        if (!file.folder && file.name != nullptr) {
            names.emplace_back(file.name);
        }
        return true;
    }
    std::vector<std::string> names;
};

void list_others()
{
    State& st = state();
    st.others.clear();
    const std::string folder = std::string(build_info::executable_directory()) + rt::kLightFileFolder + "\\";
    LookFiles files;
    (void)fs::disk().list((folder + "*.json").c_str(), files);
    for (const std::string& name : files.names) {
        std::string text;
        rt::LightFile file;
        if (!fs::read_text(folder + name, &text) || !rt::read_light_file(text, &file, nullptr) || file.scene == st.level) {
            continue;
        }
        Look look = config::look::checked(file.look, nullptr);
        if (!look.empty()) {
            st.others.push_back({.name = file.level.empty() ? name : file.level, .look = std::move(look)});
        }
    }
}

// --- the panel ---

void ask(bool level, const Knob& knob, Value value, bool last)
{
    state().asked.push_back({.what = What::kSet, .look = {}, .level = level, .key = knob.key, .value = std::move(value), .last = last});
}

void ask_look(Look look)
{
    state().asked.push_back({.what = What::kLook, .look = std::move(look), .level = true, .key = {}, .value = {}, .last = true});
}

void ask_undo()
{
    state().asked.push_back({.what = What::kUndo, .look = {}, .level = false, .key = {}, .value = {}, .last = true});
}

bool parse_colour(const std::string& text, std::array<float, 3>* out)
{
    std::istringstream in(text);
    std::string part;
    for (float& channel : *out) {
        if (!std::getline(in, part, ',')) {
            return false;
        }
        char* end = nullptr;
        channel = std::strtof(part.c_str(), &end);
        if (end == part.c_str()) {
            return false;
        }
    }
    if (std::ranges::any_of(*out, [](float channel) { return channel > 1.0F; })) {
        constexpr float kMostByte = 255.0F; // (0 - 255 is read too: README rt_cel_shadow_colour)
        for (float& channel : *out) {
            channel /= kMostByte;
        }
    }
    return true;
}

struct Row {
    const Knob* knob;
    const config::Setting* setting;
    const config::Resolved* resolved;
    bool level; // edits the level's look
};

void choices_list(const Row& row, const std::string& now)
{
    const config::Setting& setting = *row.setting;
    const int at = config::match_choice(setting, now);
    const char* shown = at >= 0 && core::at(setting.choices, static_cast<std::size_t>(at)).label != nullptr
                            ? core::at(setting.choices, static_cast<std::size_t>(at)).label
                            : now.c_str();
    if (!ImGui::BeginCombo("##choice", shown)) {
        return;
    }
    for (std::size_t i = 0; i < setting.choices.size(); ++i) {
        const config::Choice& choice = core::at(setting.choices, i);
        if (choice.label == nullptr) {
            continue;
        }
        const bool blocked = i < row.resolved->blocked.size() && !core::at(row.resolved->blocked, i).empty();
        if (ImGui::Selectable(choice.label, std::cmp_equal(at, i), blocked ? ImGuiSelectableFlags_Disabled : 0)) {
            ask(row.level, *row.knob, choice.value, true);
        }
    }
    ImGui::EndCombo();
}

void slider(const Row& row, const std::string& now)
{
    const Knob& knob = *row.knob;
    char* end = nullptr;
    float value = std::strtof(now.c_str(), &end);
    if (end == now.c_str()) {
        value = knob.least;
    }
    constexpr float kWideRange = 100.0F; // (a range this wide from nothing: finer near its low end)
    const bool whole = knob.shape == Shape::kSteps;
    const ImGuiSliderFlags flags =
        ImGuiSliderFlags_AlwaysClamp | (!whole && knob.most >= kWideRange ? ImGuiSliderFlags_Logarithmic : 0);
    const bool moved = ImGui::SliderFloat("##slider", &value, knob.least, knob.most, whole ? "%.0f" : "%.2f", flags);
    const std::string text = number_text(whole ? std::round(value) : value);
    if (moved) {
        ask(row.level, knob, text, false);
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        ask(row.level, knob, text, true);
    }
}

void colour(const Row& row, const std::string& now)
{
    std::array<float, 3> rgb{0.5F, 0.5F, 0.5F};
    (void)parse_colour(now, &rgb);
    const bool moved = ImGui::ColorEdit3("##colour", rgb.data(), ImGuiColorEditFlags_Float);
    const std::string text = number_text(rgb[0]) + "," + number_text(rgb[1]) + "," + number_text(rgb[2]);
    if (moved) {
        ask(row.level, *row.knob, text, false);
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        ask(row.level, *row.knob, text, true);
    }
}

// The time of day: the named times, and the clock itself under them.
void time_of_day(const Row& row, const std::string& now)
{
    choices_list(row, now);
    constexpr int kMinutesAnHour = 60;
    constexpr int kLastMinute = (24 * kMinutesAnHour) - 1;
    constexpr int kNoon = 12 * kMinutesAnHour;
    int minutes = kNoon;
    const std::size_t colon = now.find(':');
    const bool clock = colon != std::string::npos;
    if (clock) {
        minutes = std::clamp((std::atoi(now.c_str()) * kMinutesAnHour) + std::atoi(now.c_str() + colon + 1), 0, kLastMinute);
    }
    const auto text_of = [](int at) { return text::format("%02d:%02d", at / kMinutesAnHour, at % kMinutesAnHour); };
    ImGui::SetNextItemWidth(-1.0F);
    const bool moved = ImGui::SliderInt("##clock", &minutes, 0, kLastMinute, clock ? text_of(minutes).c_str() : "SET A TIME",
                                        ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoInput);
    if (moved) {
        ask(row.level, *row.knob, text_of(minutes), false);
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        ask(row.level, *row.knob, text_of(minutes), true);
    }
}

void control(const Row& row, float width)
{
    const std::string now = value_now(*row.knob);
    const Shape shape = row.knob->shape;
    if (shape == Shape::kAutoSlider || shape == Shape::kAutoColour) {
        bool automatic = now == "auto";
        if (ImGui::Checkbox("AUTO", &automatic)) {
            ask(row.level, *row.knob,
                automatic ? std::string("auto") : (shape == Shape::kAutoColour ? "0.2,0.35,0.4" : number_text(row.knob->least)), true);
        }
        if (automatic) {
            return;
        }
        ImGui::SameLine();
        width = -1.0F;
    }
    ImGui::SetNextItemWidth(width);
    switch (shape) {
    case Shape::kPlain:
        if (row.setting->kind == config::Kind::kSwitch) {
            bool on = config::truthy(now);
            if (ImGui::Checkbox("##switch", &on)) {
                ask(row.level, *row.knob, on ? "1" : "0", true);
            }
        } else {
            choices_list(row, now);
        }
        break;
    case Shape::kSlider:
    case Shape::kAutoSlider:
    case Shape::kSteps:
        slider(row, now);
        break;
    case Shape::kColour:
    case Shape::kAutoColour:
        colour(row, now);
        break;
    case Shape::kTime:
        time_of_day(row, now);
        break;
    }
}

std::string name_of(const Knob& knob)
{
    return upper(knob.label != nullptr ? knob.label : setting_of(knob).label);
}

void row_of(const Knob& knob)
{
    const State& st = state();
    const config::Setting& setting = setting_of(knob);
    const bool level = knob.per_level && !st.every_level && st.level != 0;
    const Row row{.knob = &knob, .setting = &setting, .resolved = &config::running().at(kGraphics, knob.key), .level = level};
    const bool level_has = own_value(st.look, knob.key) != nullptr;
    const bool hidden_by_level = level_has && !level; // (EVERY LEVEL's value isn't what this level shows)
    const bool changed = level ? level_has : row.resolved->set && row.resolved->asked != setting.fallback;
    ImGui::PushID(knob.key);
    ImGui::AlignTextToFramePadding();
    const bool marked = changed && (level || st.every_level || st.level == 0); // (THIS LEVEL marks the level's own only)
    if (marked) {
        ImGui::PushStyleColor(ImGuiCol_Text, kOwnColour);
    }
    ImGui::BeginGroup();
    ImGui::TextUnformatted(name_of(knob).c_str());
    ImGui::EndGroup();
    if (marked) {
        ImGui::PopStyleColor();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0F);
        ImGui::TextUnformatted(setting.help);
        if (!row.resolved->in_effect && !row.resolved->reason.empty()) {
            ImGui::TextDisabled("%s", row.resolved->reason.c_str());
        }
        if (hidden_by_level) {
            ImGui::TextUnformatted("This level has its own. Pick THIS LEVEL to change it.");
        } else if (!level && !st.every_level) {
            ImGui::TextUnformatted("The same for every level.");
        }
        if (setting.apply == config::Apply::kReload) {
            ImGui::TextUnformatted("Changes with the next level load.");
        }
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    const float across = ImGui::GetContentRegionAvail().x;
    const float reset = ImGui::GetFrameHeight();
    ImGui::SameLine(across * kLabelShare);
    ImGui::BeginDisabled(!row.resolved->in_effect || hidden_by_level);
    ImGui::BeginGroup();
    control(row, (across * (1.0F - kLabelShare)) - reset - ImGui::GetStyle().ItemSpacing.x);
    ImGui::EndGroup();
    ImGui::EndDisabled();
    if (changed && !hidden_by_level) {
        ImGui::SameLine(across - reset);
        if (ImGui::Button("X", ImVec2(reset, 0.0F))) {
            ask(level, knob, {}, true);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", level ? "Back to your own setting" : "Back to the default");
        }
    }
    ImGui::PopID();
}

bool matches(const Knob& knob, const std::string& wanted)
{
    return wanted.empty() || lower(name_of(knob)).find(wanted) != std::string::npos ||
           lower(knob.key).find(wanted) != std::string::npos ||
           lower(config::look::section_name(knob.section)).find(wanted) != std::string::npos;
}

void sections()
{
    const std::string wanted = lower(state().search.data());
    for (int i = 0; i < config::look::kSectionCount; ++i) {
        const auto section = static_cast<config::look::Section>(i);
        std::vector<const Knob*> rows;
        for (const Knob& knob : config::look::knobs()) {
            // (each style has knobs of its own: only the style shown's)
            const bool idle_style = section == config::look::Section::kStyle && !config::running().at(kGraphics, knob.key).in_effect;
            if (knob.section == section && !idle_style && matches(knob, wanted)) {
                rows.push_back(&knob);
            }
        }
        if (rows.empty()) {
            continue;
        }
        if (!wanted.empty()) {
            ImGui::SetNextItemOpen(true);
        }
        if (ImGui::CollapsingHeader(config::look::section_name(section))) {
            // (THIS LEVEL: what the level can have for itself first, what is the same for every level under it)
            const bool split = !state().every_level && state().level != 0;
            const auto shared = std::ranges::stable_partition(rows, [split](const Knob* knob) { return !split || knob->per_level; });
            for (auto it = rows.begin(); it != rows.end(); ++it) {
                if (it == shared.begin()) {
                    ImGui::SeparatorText("EVERY LEVEL");
                }
                row_of(**it);
            }
        }
    }
}

void scope_row()
{
    State& st = state();
    ImGui::BeginDisabled(st.level == 0);
    if (ImGui::RadioButton("THIS LEVEL", !st.every_level)) {
        st.every_level = false;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::RadioButton("EVERY LEVEL", st.every_level)) {
        st.every_level = true;
    }
}

void view_list()
{
    State& st = state();
    const int index = config::find("debug", kViewKey);
    if (index < 0) {
        return;
    }
    const config::Setting& setting = core::at(config::settings(), static_cast<std::size_t>(index));
    const int at = config::match_choice(setting, st.view);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("VIEW");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.0F);
    if (ImGui::BeginCombo("##view", at > 0 ? upper(core::at(setting.choices, static_cast<std::size_t>(at)).label).c_str()
                                                 : "THE GAME")) {
        for (std::size_t i = 0; i < setting.choices.size(); ++i) {
            const config::Choice& choice = core::at(setting.choices, i);
            if (ImGui::Selectable(i == 0 ? "THE GAME" : upper(choice.label).c_str(), std::cmp_equal(at, i))) {
                st.view = choice.value;
            }
        }
        ImGui::EndCombo();
    }
}

void look_row()
{
    State& st = state();
    ImGui::Button("HOLD FOR BEFORE");
    st.before = ImGui::IsItemActive();
    ImGui::SameLine();
    ImGui::BeginDisabled(st.undo.empty());
    if (ImGui::Button("UNDO")) {
        ask_undo();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("LAMPS")) {
        st.lamps = true;
    }
    ImGui::BeginDisabled(st.level == 0);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.55F);
    if (ImGui::BeginCombo("##copy", "COPY FROM A LEVEL")) {
        if (ImGui::IsWindowAppearing()) {
            list_others();
        }
        if (st.others.empty()) {
            ImGui::TextDisabled("NO OTHER LEVEL HAS A LOOK YET");
        }
        for (const OtherLook& other : st.others) {
            if (ImGui::Selectable(other.name.c_str())) {
                ask_look(other.look);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(st.look.empty());
    if (ImGui::Button("CLEAR THIS LEVEL")) {
        ask_look({});
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
}

void body()
{
    State& st = state();
    scope_row();
    view_list();
    look_row();
    ImGui::SetNextItemWidth(-1.0F);
    ImGui::InputTextWithHint("##search", "SEARCH", st.search.data(), st.search.size());
    if (!st.message.empty()) {
        ImGui::TextDisabled("%s", st.message.c_str());
    }
    ImGui::Separator();
    if (ImGui::BeginChild("rows")) {
        sections();
    }
    ImGui::EndChild();
}

// --- the console's (devtools/console.cpp `look ...`) ---

std::string told_look()
{
    const State& st = state();
    std::string told = text::format("look: level %08x -", st.level);
    for (const auto& [key, value] : st.look) {
        told += " " + key + "=" + value;
    }
    return told + (st.look.empty() ? " none of its own" : "") + (st.message.empty() ? "" : " (" + st.message + ")");
}

std::string console(const std::string& args)
{
    State& st = state();
    std::istringstream in(args);
    std::string verb;
    std::string key;
    std::string value;
    in >> verb >> key >> value;
    if (verb.empty()) {
        return told_look();
    }
    if (verb == "undo") {
        ask_undo();
        return st.undo.empty() ? "look: nothing to undo" : "look: the last change taken back";
    }
    if (verb == "view") {
        const int index = config::find("debug", kViewKey);
        const int at = config::match_choice(core::at(config::settings(), static_cast<std::size_t>(index)), key);
        if (at < 0) {
            return "look: no view " + key;
        }
        st.view = key;
        return "look: view " + key + (st.on ? "" : " (with the panel open)");
    }
    if (verb == "before") {
        st.before_asked = key != "off";
        return st.before_asked ? "look: as it was when the panel opened" : "look: as it is";
    }
    if (verb == "scope") {
        st.every_level = key == "every";
        return st.every_level ? "look: every level" : "look: this level";
    }
    if (verb == "show") { // (the search box)
        const std::size_t length = std::min(key.size(), st.search.size() - 1);
        st.search.fill('\0');
        std::copy_n(key.begin(), length, st.search.begin());
        return "look: showing " + (key.empty() ? std::string("every section") : key);
    }
    if (verb == "clear" && key.empty()) {
        ask_look({});
        return "look: this level's cleared";
    }
    const Knob* knob = config::look::knob_of(key);
    if ((verb == "level" || verb == "every" || verb == "drag" || verb == "clear" || verb == "default") && knob == nullptr) {
        return "look: no setting " + key;
    }
    if (verb == "level" || verb == "every" || verb == "drag") {
        ask(verb == "level" || (verb == "drag" && knob->per_level), *knob, value, verb != "drag");
        return "look: " + verb + " " + knob->key + "=" + value;
    }
    if (verb == "clear" || verb == "default") {
        ask(verb == "clear", *knob, {}, true);
        return "look: " + std::string(knob->key) + " put back";
    }
    return "look | look panel on | off | level <key> <value> | every <key> <value> | drag <key> <value> | clear [<key>] | "
           "default <key> | view <name> | before on | off | show <text> | scope level | every | undo";
}

class LookPanel final : public Panel {
public:
    [[nodiscard]] bool on() const override { return state().on; }
    [[nodiscard]] Host host() const override { return state().host; }
    void set_on(bool on, Host host) override
    {
        State& st = state();
        if (on == st.on && host == st.host) {
            return;
        }
        if (st.on && st.host == Host::kGame && st.cursor_before == 0) {
            input::show_cursor(0);
        }
        // (a control held as it closes: what it moved stands, written as if let go)
        if (st.look_before.has_value() && !st.look.empty()) {
            const auto& [key, value] = st.look.back();
            st.asked.push_back({.what = What::kSet, .look = {}, .level = true, .key = key, .value = value, .last = true});
        }
        for (const auto& [slot, value] : st.held) {
            if (const Knob* knob = config::look::knob_of(slot.substr(slot.find('/') + 1)); knob != nullptr) {
                st.asked.push_back({.what = What::kSet, .look = {}, .level = false, .key = knob->key, .value = value, .last = true});
            }
        }
        st.on = on;
        st.host = host;
        st.before = false;
        st.before_asked = false;
        st.view = "off";
        st.message.clear();
        if (on) {
            if (host == Host::kGame) {
                st.cursor_before = input::show_cursor(-1);
                input::show_cursor(1);
            }
            note_opened();
        }
        get_log("look panel: %s (%s)", on ? "on" : "off",
                host == Host::kPhoto ? "photo mode" : host == Host::kEditor ? "the level editor" : "over the game");
    }
    void photo_mode(bool on) override
    {
        State& st = state();
        st.photo = on;
        if (st.on && st.host != Host::kEditor) {
            set_on(false, st.host);
        }
    }
    [[nodiscard]] int key() const override { return state().key; }
    void window(float scale) override
    {
        const State& st = state();
        if (!st.on) {
            return;
        }
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const float edge = 12.0F * scale;
        const float top = 68.0F * scale; // (under the FPS counter's corner)
        const ImVec2 origin = st.host == Host::kEditor ? ImGui::GetMainViewport()->WorkPos : ImVec2(0.0F, 0.0F);
        ImGui::SetNextWindowPos(ImVec2(origin.x + display.x - edge, origin.y + top), ImGuiCond_FirstUseEver, ImVec2(1.0F, 0.0F));
        ImGui::SetNextWindowSize(ImVec2(kPanelWidth * scale, display.y * 0.8F), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSizeConstraints(ImVec2(300.0F * scale, 200.0F * scale), display);
        if (st.host != Host::kEditor) {
            ImGui::SetNextWindowBgAlpha(0.9F);
        }
        bool open = true;
        if (ImGui::Begin("LOOK", &open, ImGuiWindowFlags_NoCollapse)) {
            body();
        }
        ImGui::End();
        if (!open) {
            set_on(false, st.host);
        }
    }
    [[nodiscard]] bool has_mouse() const override
    {
        return own_frame([](const ImGuiIO& io) { return io.WantCaptureMouse; });
    }
    [[nodiscard]] bool has_keyboard() const override
    {
        return own_frame([](const ImGuiIO& io) { return io.WantTextInput; });
    }
    bool take_lamps_request() override { return std::exchange(state().lamps, false); }
    std::string command(const std::string& args) override { return console(args); }

private:
    template <typename Test>
    static bool own_frame(Test test)
    {
        const State& st = state();
        if (!st.on || st.host == Host::kEditor || st.overlay.context == nullptr) {
            return false;
        }
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(st.overlay.context);
        const bool has = test(ImGui::GetIO());
        ImGui::SetCurrentContext(previous);
        return has;
    }
};

LookPanel& the_panel()
{
    static core::NoDestroy<LookPanel> made;
    return made.get();
}

void handle_event(const input::Event& event)
{
    State& st = state();
    if (event.type == input::EventType::kKeyDown && !event.repeat && event.key == st.key && !st.photo &&
        ext::game_owner() == nullptr) {
        if (st.on) {
            the_panel().set_on(false, Host::kGame);
        } else if (sys::tool_gate::key_allowed("the look panel (F5)")) {
            if (st.level != 0) {
                the_panel().set_on(true, Host::kGame);
            } else {
                get_log("look panel: not now - no ray-traced level");
            }
        }
        return;
    }
    if (event.native != nullptr && st.on && st.host != Host::kEditor && st.overlay.context != nullptr) {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(st.overlay.context);
        frontend::ui_backend::process_event(event.native);
        ImGui::SetCurrentContext(previous);
    }
}

// The game's and photo mode's: the panel's own frame.
void draw_own_frame()
{
    State& st = state();
    if (!st.on || st.host == Host::kEditor || ext::picture_wanted()) {
        return;
    }
    ImGuiContext* previous = nullptr;
    if (!begin_overlay(&st.overlay, "look panel", &previous)) {
        return;
    }
    frontend::ui_backend::new_frame();
    ImGui::NewFrame();
    the_panel().window(st.overlay.scale);
    ImGui::Render();
    frontend::ui_backend::render();
    ImGui::SetCurrentContext(previous);
    ext::note_drawn_over_picture();
}

class LookPanelExtension final : public ext::Extension {
public:
    void prepare_input() override
    {
        std::array<char, kKeyBytes> setting = {""};
        build_info::fetch_text(build_info::kKeybinds, "LookPanel", "", setting.data(), setting.size());
        state().key = sys::screenshot::parse_key(setting.data(), SDL_SCANCODE_F5, platform::scancode_from_name,
                                                 platform::scancode_from_sdl2);
        input::add_event_handler(handle_event);
    }
    void before_draw_world() override
    {
        State& st = state();
        // (the level left, a career begun or the editor opened under it)
        if (st.on && st.host == Host::kGame && (st.level == 0 || !sys::tool_gate::tools_allowed() || ext::game_owner() != nullptr)) {
            the_panel().set_on(false, Host::kGame);
        }
        put_to_use();
    }
    // (photo mode: no step's frame, so no before_draw_world - and no clock's step: one for a time of day just changed)
    void held_frame() override
    {
        const uint64_t before = rt::tod_settings_serial();
        put_to_use();
        if (rt::tod_settings_serial() != before) {
            day_clock::step();
        }
    }
    bool blocks_game_input() override { return state().host == Host::kGame && the_panel().has_keyboard(); }
    void draw_over_frame() override { draw_own_frame(); }
    bool draws_over_clean_picture() override { return state().on && state().host == Host::kPhoto; }
    void device_lost() override
    {
        const State& st = state();
        if (st.overlay.context == nullptr) {
            return;
        }
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(st.overlay.context);
        frontend::ui_backend::invalidate_context_objects();
        ImGui::SetCurrentContext(previous);
    }
};

} // namespace

ext::Extension& extension()
{
    static core::NoDestroy<LookPanelExtension> made;
    set_panel(&the_panel());
    return made.get();
}

} // namespace render::look_panel
