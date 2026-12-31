// NOT ORIGINAL - the editor mode's Import Level window (level_editor_import.h).

#include "editor/level_editor_import.h"
#include "editor/level_editor_lang.h"
#include "editor/level_editor_log_panel.h"
#include "editor/level_editor_ui_rules.h"
#include "editor/level_editor_counted.h"
#include "editor/level_editor_content.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/no_destroy.h"
#include "editor/level_editor_gui_text.h"
#include "editor/level_editor_level_props.h"
#include "editor/level_editor_shell.h"
#include "editor/level_editor_ui_theme.h"
#include "editor/level_editor_ux3.h"
#include "engine/file/disk.h"
#include "engine/script/param_struct.h"
#include "engine/script/load.h"
#include "imgui.h"
#include "platform/child_process.h"
#include "platform/folder_dialog.h"
#include "platform/run_log.h"

namespace frontend::level_editor::import {

namespace {

constexpr std::size_t kMostLines = 4000;          // the output kept in the window
constexpr std::size_t kMostStepOutput = std::size_t{64} * 1024; // a step's own output kept (for its error line)
constexpr std::size_t kSettingSize = 1024;
constexpr float kWindowPart = 0.7F;
constexpr float kHalf = 0.5F;
constexpr float kOutputLines = 9.0F;
constexpr float kButtonWidth = 120.0F;
constexpr float kWideButtonWidth = 200.0F;
constexpr float kPlaceWeight = 1.6F;
constexpr float kLeastTableLines = 4.0F;
constexpr float kStatusWidth = 130.0F; // the table's fixed columns, at scale 1
constexpr float kRetailWidth = 80.0F;
constexpr float kOpenWidth = 56.0F;
constexpr float kRetailRowGaps = 2.0F; // (the gaps in the Retail install row, around its Browse button)
constexpr int kTableColumns = 6;
// A listing's lines' fields: "level <id> <title> <place> <flags> <load> <retail>", "game <key> <title> <folder>".
constexpr std::size_t kId = 1;
constexpr std::size_t kTitle = 2;
constexpr std::size_t kPlace = 3;
constexpr std::size_t kFlags = 4;
constexpr std::size_t kLoad = 5;
constexpr std::size_t kRetail = 6;
// The retail row's tick: whether exports install the retail-limits DLL (editor-tools\retail_limits\dinput8.dll).
constexpr const char* kLimitsTick = "Install the limits DLL";
constexpr const char* kLimitsDll = "retail_limits\\dinput8.dll";
constexpr std::size_t kLevelFields = 7;
constexpr std::size_t kGameFields = 4;
// The new level tool's line: "made <load script> <level> <title>" (import_levels.ts new).
constexpr std::size_t kMadeFields = 4;
// (round EDIMPORT) The park tool's line of what the level leaves behind: "left <2 gaps, 5 goals>" (import_levels.ts park).
constexpr std::string_view kLeftLine = "left\t";
// The parks New Level offers: the player's saved ones (Save\<name>.PRK) and the game's premade ones
// (Data\CustomParks\custom<n>.prk, named by the script list premade_parks_info as the park editor names them).
constexpr const char* kSavedParks = "Save";
constexpr const char* kPremadeParks = R"(Data\CustomParks)";
constexpr std::string_view kPremadePrefix = "custom";
constexpr std::string_view kParkExtension = ".prk";
// (round EDIMPORT) The models Import Model and New Level read (import_levels.ts mesh: glTF 2.0 and Wavefront OBJ), as
// the file dialog's filter; the tool's line for models made into pieces: "models <name> <pieces> <title>".
constexpr const char* kModelExtensions = "gltf;glb;obj";
constexpr const char* kStartExtensions = "prk;gltf;glb;obj";
constexpr std::string_view kModelsLine = "models\t";
constexpr std::size_t kNewTitleSize = 64;
constexpr float kNewWindowWidth = 420.0F;
constexpr const char* kIniSection = "editor";
constexpr const char* kTool = R"(editor_import\import_levels.ts)";
// The overlay's level list scripts (make_menu_level.ts writes both), read again after an import.
constexpr auto kListScripts =
    std::to_array<const char*>({R"(scripts\game\levels.qb)", R"(scripts\game\menu\gamemenu_levelselect.qb)"});
// The games make_menu_level reads loading pictures from (import_levels.ts LOADING_ART_GAMES): their folders, when
// remembered, go with the overlay step.
constexpr auto kLoadingArtGames = std::to_array<const char*>({"thps2", "thps3", "thps4", "thug1", "thaw", "thp8"});

enum class Phase : uint8_t { kIdle, kListing, kConverting, kBuilding, kExporting, kFailed, kDone, kChecking, kMaking };
enum class Waiting : uint8_t { kNone, kList, kImport, kNew };

// What New Level starts from besides an empty lot: a park (.prk) or a model (.gltf / .glb / .obj).
struct Park {
    std::string path; // (UTF-8)
    std::string title;
};

struct Level {
    std::string id;
    std::string title;
    std::string place;
    std::string load;   // (imported: its load script)
    std::string retail; // (the checker's verdict as shown: "OK", "Too big: <limit>", or empty: not checked)
    bool by_default = false;
    bool imported = false;
    bool missing = false;
    bool checked = false;
};

// (the larger members first)
struct ImportState {
    std::vector<Level> levels;
    std::vector<std::string> lines; // (the output shown)
    std::vector<std::string> converting; // (the levels of the import under way)
    std::vector<uint8_t> started;        // (each of them named in the converter's output yet: the progress figure)
    std::string folder;       // the folder field
    std::string listed;       // the folder holding the game's files (the listing's)
    std::string game;         // its key (thps3) and title
    std::string game_title;
    std::string partial;      // (a line not ended yet)
    std::string step_output;  // (the running step's, for its error line)
    std::string message;      // the last outcome
    std::string done_message; // (said once the list after an import is in)
    std::string dialog_why;
    std::string retail_folder; // the retail THUG2 folder (thug2-decomp.ini [editor] retail_folder)
    std::string export_verb;   // (the retail step under way: install or uninstall)
    // (round EDMAKE3) File > New Level: the title typed, and the level made (its load script and title - opened once
    // the level list is made again)
    std::array<char, kNewTitleSize> new_title{};
    std::string made_load;
    std::string made_title;
    std::string made_left; // (round EDIMPORT: what of a park the level leaves behind - the park tool's left line)
    std::vector<Park> parks; // (New Level's parks: listed when the window opens)
    int park = -1;           // the one picked (-1: an empty lot)
    int child = 0;
    Phase phase = Phase::kIdle;
    Waiting waiting = Waiting::kNone;
    bool open = false;
    bool appearing = false;
    bool relisting = false; // (the list again after an import: the output kept)
    bool cancelled = false;
    bool scroll = false;
    bool failed = false; // (the last outcome was a failure)
    bool settings_read = false;
    bool raised_limits = false; // "Limits DLL installed" ([editor] retail_raised_limits)
    bool check_wanted = false;  // the budget checker is to run (once nothing else does)
    bool dialog_retail = false; // the folder dialog open is the retail folder's
    bool dialog_park = false;   // the file dialog open is New Level's park or model
    bool dialog_model = false;  // the file dialog open is Import Model's
    bool new_open = false;      // (the New Level window)
    bool new_appearing = false;
};

ImportState& import_state()
{
    static core::NoDestroy<ImportState> state;
    return state.get();
}

std::string lowered(std::string text)
{
    std::ranges::transform(text, text.begin(),
                           [](char character) { return static_cast<char>(std::tolower(static_cast<unsigned char>(character))); });
    return text;
}

// --- settings (thug2-decomp.ini [editor], UTF-8 paths) ---------------------------------------------------------------

std::wstring widened(std::string_view text)
{
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(static_cast<std::size_t>(std::max(length, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
    return wide;
}

std::string narrowed(std::wstring_view text)
{
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string narrow(static_cast<std::size_t>(std::max(length, 0)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), narrow.data(), length, nullptr, nullptr);
    return narrow;
}

std::wstring ini_file() { return widened(game_folder_path("thug2-decomp.ini")); }

std::string setting(const std::string& key)
{
    std::array<wchar_t, kSettingSize> value{};
    const DWORD length = GetPrivateProfileStringW(widened(kIniSection).c_str(), widened(key).c_str(), L"", value.data(),
                                                  static_cast<DWORD>(value.size()), ini_file().c_str());
    return narrowed(std::wstring_view(value.data(), length));
}

void set_setting(const std::string& key, const std::string& value)
{
    WritePrivateProfileStringW(widened(kIniSection).c_str(), widened(key).c_str(), widened(value).c_str(), ini_file().c_str());
}

std::string without_last_slash(std::string folder)
{
    while (folder.size() > 3 && (folder.back() == '\\' || folder.back() == '/')) {
        folder.pop_back();
    }
    return folder;
}

// (round EDIMPORT) A path's parts: its folder (no slash at the end), its file name, the name without its extension, and
// its extension (from the dot; empty when it has none).
std::string folder_of(const std::string& path)
{
    const std::size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}
std::string file_of(const std::string& path)
{
    const std::size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}
std::string extension_of(const std::string& path)
{
    const std::string file = file_of(path);
    const std::size_t dot = file.rfind('.');
    return dot == std::string::npos || dot == 0 ? std::string() : file.substr(dot);
}
std::string stem_of(const std::string& path)
{
    const std::string file = file_of(path);
    return file.substr(0, file.size() - extension_of(file).size());
}

// The files of a folder whose names `pattern` matches (the file system's wildcards), by name.
std::vector<std::string> files_in(const std::string& folder, const char* pattern)
{
    struct Names final : fs::FoundVisitor {
        std::vector<std::string> names;
        bool found(const fs::Found& file) override
        {
            if (!file.folder && file.name != nullptr) {
                names.emplace_back(file.name);
            }
            return true;
        }
    } names;
    fs::disk().list((folder + "\\" + pattern).c_str(), names);
    return std::move(names.names);
}

// New Level's Name field set to `title` (cut to fit).
void pick_title(const std::string& title)
{
    std::array<char, kNewTitleSize>& field = import_state().new_title;
    const std::size_t length = std::min(title.size(), field.size() - 1);
    std::copy_n(title.begin(), length, field.begin());
    core::at(field, length) = '\0';
}

std::string in_tools(const char* name) { return tools_folder() + "\\" + name; }

bool tools_installed()
{
    return fs::disk().kind(in_tools("node.exe").c_str()) == fs::PathKind::kFile &&
           fs::disk().kind(in_tools("pipeline\\editor_import\\import_levels.ts").c_str()) == fs::PathKind::kFile;
}

bool export_installed()
{
    std::string tool = kRetailExportTool;
    std::ranges::replace(tool, '/', '\\');
    return fs::disk().kind((in_tools("pipeline\\") + tool).c_str()) == fs::PathKind::kFile;
}

// --- the steps ---------------------------------------------------------------------------------------------------

bool busy_phase(Phase phase)
{
    return phase == Phase::kListing || phase == Phase::kConverting || phase == Phase::kBuilding ||
           phase == Phase::kExporting || phase == Phase::kChecking || phase == Phase::kMaking;
}

void add_line(std::string line)
{
    ImportState& state = import_state();
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    // (the converter names each level as it begins it: the progress figure's levels begun)
    if (state.phase == Phase::kConverting && !line.starts_with(">")) {
        state.started.resize(state.converting.size());
        for (std::size_t i = 0; i < state.converting.size(); ++i) {
            if (core::at(state.started, i) == 0U && ui_rules::holds(line, core::at(state.converting, i))) {
                core::at(state.started, i) = 1U;
            }
        }
    }
    state.lines.push_back(std::move(line));
    if (state.lines.size() > kMostLines) {
        state.lines.erase(state.lines.begin(), state.lines.begin() + static_cast<std::ptrdiff_t>(state.lines.size() - kMostLines));
    }
    state.scroll = true;
}

void add_output(const std::string& text)
{
    ImportState& state = import_state();
    if (text.empty()) {
        return;
    }
    state.step_output += text;
    if (state.step_output.size() > kMostStepOutput) {
        state.step_output.erase(0, state.step_output.size() - kMostStepOutput);
    }
    if (state.phase == Phase::kListing || state.phase == Phase::kChecking) {
        return; // (the list and the verdicts are the window's table, not its output)
    }
    state.partial += text;
    std::size_t end = 0;
    while ((end = state.partial.find('\n')) != std::string::npos) {
        add_line(state.partial.substr(0, end));
        state.partial.erase(0, end + 1);
    }
}

// The lines of a step's output.
std::vector<std::string> lines_of(const std::string& text)
{
    std::vector<std::string> lines;
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string line = text.substr(at, end - at);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(std::move(line));
        at = end + 1;
    }
    return lines;
}

// Why a step failed: its last line naming an error, else its last line.
std::string error_line(const std::string& output)
{
    const std::vector<std::string> lines = lines_of(output);
    std::string last;
    for (const std::string& line : lines) {
        if (line.find_first_not_of(" \t") == std::string::npos) {
            continue;
        }
        last = line;
    }
    for (const std::string& line : std::views::reverse(lines)) {
        if (lowered(line).find("error") != std::string::npos) {
            return line;
        }
    }
    return last.empty() ? std::string("no output") : last;
}

bool start_step(Phase phase, std::vector<std::string> arguments)
{
    ImportState& state = import_state();
    if (!tools_installed()) {
        state.phase = Phase::kFailed;
        state.failed = true;
        state.message = "The import tools aren't installed (" + tools_folder() + ")";
        return false;
    }
    sys::child_process::Command command;
    command.program = in_tools("node.exe");
    arguments.insert(arguments.begin(), in_tools("pipeline\\") + kTool);
    command.arguments = std::move(arguments);
    command.folder = tools_folder();
    command.environment = {{"NEVERSCRIPT", in_tools("ns.exe")}, {"NO_COLOR", "1"}, {"NODE_NO_WARNINGS", "1"}};
    std::string why;
    state.step_output.clear();
    state.partial.clear();
    state.cancelled = false;
    state.child = sys::child_process::start(command, &why);
    if (state.child == 0) {
        state.phase = Phase::kFailed;
        state.failed = true;
        state.message = "Couldn't start the import tools - " + why;
        get_log("level import: %s", state.message.c_str());
        return false;
    }
    state.phase = phase;
    return true;
}

void start_listing(bool again)
{
    ImportState& state = import_state();
    state.relisting = again;
    if (!again) {
        state.lines.clear();
        state.message.clear();
        state.failed = false;
        state.levels.clear();
        state.game.clear();
        state.game_title.clear();
    }
    state.folder = without_last_slash(state.folder);
    if (state.folder.empty()) {
        return;
    }
    get_log("level import: listing %s", state.folder.c_str());
    start_step(Phase::kListing, {"list", state.folder, "--thug2", output_folder()});
}

void start_import()
{
    ImportState& state = import_state();
    state.converting.clear();
    state.started.clear();
    for (const Level& level : state.levels) {
        if (level.checked) {
            state.converting.push_back(level.id);
        }
    }
    if (state.converting.empty() || state.game.empty()) {
        return;
    }
    state.message.clear();
    state.failed = false;
    std::vector<std::string> arguments = {"convert", state.listed};
    arguments.insert(arguments.end(), state.converting.begin(), state.converting.end());
    arguments.insert(arguments.end(), {"--game", state.game, "--thug2", output_folder()});
    add_line("> Converting " + level_editor::counted(state.converting.size(), "level", "levels") + " from " + state.game_title);
    get_log("level import: converting %zu level(s) of %s from %s into %s", state.converting.size(), state.game.c_str(),
            state.listed.c_str(), output_folder().c_str());
    start_step(Phase::kConverting, std::move(arguments));
}

void start_overlay()
{
    std::vector<std::string> arguments = {"overlay", "--thug2", output_folder()};
    for (const char* game : kLoadingArtGames) {
        const std::string folder = setting(std::string("import_") + game);
        if (!folder.empty()) {
            arguments.insert(arguments.end(), {std::string("--") + game, folder});
        }
    }
    add_line("> Building the level list");
    start_step(Phase::kBuilding, std::move(arguments));
}

// (round EDMAKE3) File > New Level: the empty lot made (import_levels.ts new), then the level list (start_overlay);
// step_finished opens it.
void start_new_level(const std::string& title)
{
    ImportState& state = import_state();
    state.message.clear();
    state.failed = false;
    state.made_load.clear();
    state.made_title = title;
    add_line("> Making " + title);
    get_log("level editor: making a new level \"%s\" in %s", title.c_str(), output_folder().c_str());
    start_step(Phase::kMaking, {"new", title, "--thug2", output_folder()});
}

// (round EDIMPORT) New Level from a park: the park made into a level (import_levels.ts park - its pieces from the game
// folder's files), then the level list, then the level opened, as an empty lot's. `title` empty: the park's own name.
bool is_park(const std::string& file) { return lowered(extension_of(file)) == kParkExtension; }

void start_park_level(const std::string& park, const std::string& title)
{
    ImportState& state = import_state();
    state.message.clear();
    state.failed = false;
    state.made_load.clear();
    state.made_left.clear();
    state.made_title = title.empty() ? stem_of(park) : title;
    add_line("> Making " + state.made_title + " from " + park);
    get_log("level editor: making a level from %s in %s", park.c_str(), output_folder().c_str());
    // (a park: from the game's own park pieces; a model: its own geometry and pictures)
    std::vector<std::string> arguments =
        is_park(park) ? std::vector<std::string>{"park", park, "--game", without_last_slash(game_folder_path("")), "--thug2", output_folder()}
                      : std::vector<std::string>{"mesh", park, "--as", "level", "--thug2", output_folder()};
    if (!title.empty()) {
        arguments.insert(arguments.end(), {"--title", title});
    }
    start_step(Phase::kMaking, std::move(arguments));
}

// (round EDIMPORT) File > Import Model: the model's parts made pieces the Content Browser places (import_levels.ts mesh
// --as props); the browser's catalogue made again once it's done.
void start_model_props(const std::string& model)
{
    ImportState& state = import_state();
    state.message.clear();
    state.failed = false;
    state.made_load.clear();
    state.made_left.clear();
    state.made_title = stem_of(model);
    add_line("> Adding " + state.made_title + " to the Content Browser");
    get_log("level editor: importing the model %s as pieces", model.c_str());
    set_setting("model_last", folder_of(model));
    start_step(Phase::kMaking, {"mesh", model, "--as", "props", "--thug2", output_folder()});
}

// The mesh tool's models line: its source's name and how many pieces (false: none).
bool read_models(const std::string& output, std::string* name, int* pieces)
{
    for (const std::string& line : lines_of(output)) {
        if (!line.starts_with(kModelsLine)) {
            continue;
        }
        const std::string rest = line.substr(kModelsLine.size());
        const std::size_t tab = rest.find('\t');
        *name = rest.substr(0, tab);
        *pieces = 0;
        if (tab != std::string::npos) {
            const std::string_view count = std::string_view(rest).substr(tab + 1);
            std::from_chars(count.data(), count.data() + count.size(), *pieces);
        }
        return true;
    }
    return false;
}

// The park tool's left line ("" without one).
std::string read_left(const std::string& output)
{
    for (const std::string& line : lines_of(output)) {
        if (line.starts_with(kLeftLine)) {
            return line.substr(kLeftLine.size());
        }
    }
    return {};
}

// A premade park's name: premade_parks_info's for its slot (ParkLayout::transfer_park_file's), else empty.
std::string premade_name(int slot)
{
    script::Array* premade = script::fetch_list("premade_parks_info");
    if (premade == nullptr) {
        return {};
    }
    for (uint32_t i = 0; i < premade->extent(); ++i) {
        script::Struct* info = premade->struct_at(i);
        int info_slot = 0;
        const char* name = nullptr;
        if (info != nullptr && info->fetch_int_value(checksums::hash_from_text("slot"), &info_slot, 0) && info_slot == slot &&
            info->fetch_text(checksums::hash_from_text("name"), &name, 0) && name != nullptr) {
            return name;
        }
    }
    return {};
}

// New Level's parks: the saved ones (by their file's name), then the premade ones (by slot).
std::vector<Park> list_parks()
{
    std::vector<Park> saved;
    std::vector<std::pair<int, Park>> premade;
    for (const bool premade_folder : {false, true}) {
        const std::string folder = without_last_slash(game_folder_path(premade_folder ? kPremadeParks : kSavedParks));
        for (const std::string& name : files_in(folder, "*.*")) {
            if (lowered(extension_of(name)) != kParkExtension) {
                continue;
            }
            const std::string path = folder + "\\" + name;
            const std::string stem = stem_of(name);
            if (!premade_folder) {
                saved.push_back({.path = path, .title = stem});
                continue;
            }
            const std::string lower = lowered(stem);
            if (!lower.starts_with(kPremadePrefix)) {
                continue;
            }
            int slot = 0;
            const std::string_view number = std::string_view(lower).substr(kPremadePrefix.size());
            if (std::from_chars(number.data(), number.data() + number.size(), slot).ec != std::errc{}) {
                continue;
            }
            const std::string title = premade_name(slot);
            premade.emplace_back(slot, Park{.path = path, .title = title.empty() ? stem : title});
        }
    }
    std::ranges::sort(saved, {}, [](const Park& park) { return lowered(park.title); });
    std::ranges::sort(premade, {}, [](const auto& park) { return park.first; });
    for (auto& park : premade) {
        saved.push_back(std::move(park.second));
    }
    return saved;
}

// The made line's load script and title (false: the tool said none).
bool read_made(const std::string& output, std::string* load, std::string* title)
{
    for (const std::string& line : lines_of(output)) {
        std::vector<std::string> fields;
        std::size_t at = 0;
        while (at <= line.size()) {
            const std::size_t end = std::min(line.find('\t', at), line.size());
            fields.push_back(line.substr(at, end - at));
            at = end + 1;
        }
        if (fields.size() == kMadeFields && fields.front() == "made") {
            *load = core::at(fields, 1);
            *title = core::at(fields, kMadeFields - 1);
            return true;
        }
    }
    return false;
}

// A level's key for the retail tool's --levels: its load script without the "Load_".
std::string retail_key(const Level& level)
{
    constexpr std::string_view kPrefix = "Load_";
    std::string key = level.load;
    if (key.starts_with(kPrefix)) {
        key.erase(0, kPrefix.size());
    }
    return key;
}

// The folder given as --retail: the retail install chosen, else the output folder (a game folder too - enough for the
// checker, which only reads the converted levels).
std::string retail_target()
{
    const ImportState& state = import_state();
    return state.retail_folder.empty() ? output_folder() : state.retail_folder;
}

// Starts the pipeline's retail tool (kRetailExportTool: install | uninstall | check) as a step of its own.
bool start_retail(Phase phase, const char* verb, const std::vector<std::string>& levels)
{
    ImportState& state = import_state();
    sys::child_process::Command command;
    command.program = in_tools("node.exe");
    command.arguments = {in_tools("pipeline\\") + kRetailExportTool, verb, "--retail", retail_target(), "--from", output_folder()};
    if (!levels.empty()) {
        std::string joined;
        for (const std::string& key : levels) {
            joined += (joined.empty() ? "" : ",") + key;
        }
        command.arguments.insert(command.arguments.end(), {"--levels", joined});
    }
    if (state.raised_limits) {
        // (with the limits DLL: checked against its limits, and installed with the levels - an install without the tick
        // takes it out again)
        command.arguments.insert(command.arguments.end(), {"--raised-limits", "--limits-dll", in_tools(kLimitsDll)});
    }
    if (phase == Phase::kExporting && state.export_verb == "install") {
        // (the layouts of THUG2's own levels: baked whole into the levels' own files - the tools folder's copy of the
        // bake, kBakeTool; a tools folder without it exports them as before, prop packs and rails only)
        std::string bake = in_tools("pipeline\\") + kBakeTool;
        std::ranges::replace(bake, '/', '\\');
        if (fs::disk().kind(bake.c_str()) == fs::PathKind::kFile) {
            command.arguments.insert(command.arguments.end(), {"--bake", bake});
        }
        for (const char* game : kLoadingArtGames) {
            const std::string folder = setting(std::string("import_") + game);
            if (!folder.empty()) {
                command.arguments.insert(command.arguments.end(), {std::string("--") + game, folder});
            }
        }
    }
    command.folder = tools_folder();
    command.environment = {{"NEVERSCRIPT", in_tools("ns.exe")}, {"NO_COLOR", "1"}, {"NODE_NO_WARNINGS", "1"}};
    std::string why;
    state.step_output.clear();
    state.partial.clear();
    state.cancelled = false;
    state.child = sys::child_process::start(command, &why);
    if (state.child == 0) {
        state.phase = Phase::kFailed;
        state.failed = true;
        state.message = "Couldn't start the retail tool - " + why;
        get_log("level import: %s", state.message.c_str());
        return false;
    }
    state.phase = phase;
    return true;
}

void start_export(bool install)
{
    ImportState& state = import_state();
    std::vector<std::string> keys;
    if (install) {
        for (const Level& level : state.levels) {
            if (level.checked && level.imported) {
                keys.push_back(retail_key(level));
            }
        }
        if (keys.empty()) {
            // (none checked: the prop packs placed in THUG2's levels alone - level_editor_props.h; the levels already
            // in the install kept)
            keys.emplace_back("none");
        }
    }
    if (!export_installed() || state.retail_folder.empty()) {
        return;
    }
    state.message.clear();
    state.failed = false;
    state.export_verb = install ? "install" : "uninstall";
    const bool props_only = keys.size() == 1 && keys.front() == "none";
    if (!install) {
        add_line("> Taking the exported levels out of " + state.retail_folder);
    } else if (props_only) {
        add_line("> Exporting the placed prop packs into " + state.retail_folder);
    } else {
        add_line("> Installing " + level_editor::counted(keys.size(), "level", "levels") + " into " + state.retail_folder);
    }
    get_log("level import: retail %s into %s", state.export_verb.c_str(), state.retail_folder.c_str());
    start_retail(Phase::kExporting, state.export_verb.c_str(), keys);
}

// The budget checker over the imported levels (the Retail column): one line each, "<level>: retail OK (...)" or
// "<level>: too big for retail: <limit> 104% (...), ...".
void start_check()
{
    ImportState& state = import_state();
    state.check_wanted = false;
    std::vector<std::string> keys;
    for (Level& level : state.levels) {
        if (level.imported && !level.load.empty()) {
            keys.push_back(retail_key(level));
        } else {
            level.retail.clear();
        }
    }
    if (keys.empty() || !export_installed() || !tools_installed()) {
        return;
    }
    if (!start_retail(Phase::kChecking, "check", keys)) {
        state.phase = Phase::kIdle; // (the column stays empty; no message for it)
        state.failed = false;
        state.message.clear();
    }
}

void read_check(const std::string& output)
{
    ImportState& state = import_state();
    constexpr std::string_view kOk = "retail OK";
    constexpr std::string_view kBig = "too big for retail: ";
    for (const std::string& line : lines_of(output)) {
        const std::size_t colon = line.find(": ");
        if (colon == std::string::npos) {
            continue;
        }
        const std::string key = lowered(line.substr(0, colon));
        const std::string_view verdict = std::string_view(line).substr(colon + 2);
        std::string shown;
        if (verdict.starts_with(kOk)) {
            shown = "OK";
        } else if (verdict.starts_with(kBig)) {
            const std::string_view limits = verdict.substr(kBig.size());
            shown = "Too big: " + std::string(limits.substr(0, limits.find(' ')));
        } else {
            continue;
        }
        for (Level& level : state.levels) {
            if (level.imported && (lowered(retail_key(level)) == key || lowered(level.id) == key)) {
                level.retail = shown;
            }
        }
    }
}

// The level list scripts read again (the game's own loader: the overlay's files are read first) - at once, whatever
// level is up (round EDMAKE4: put off until no level was up, it never came in the editor mode - a level stays up
// under the Start page and while the next one is asked for -, so a level made or imported there couldn't be opened).
// The loader replaces each definition; what kept a pointer into them across frames lets go first or keeps an id
// instead (the edited copy's properties written into a level structure - level_props::restore_structure; the front
// end's career look - ported_career::shown_career); running scripts whose code changed are restarted by the loader.
void reload_lists()
{
    const std::string overlay = output_folder() + "\\thug2-decomp-data\\";
    for (const char* script : kListScripts) {
        if (fs::disk().kind((overlay + script).c_str()) != fs::PathKind::kFile) {
            get_log("level import: %s%s isn't there - the level list not read again", overlay.c_str(), script);
            return;
        }
    }
    level_props::restore_structure();
    for (const char* script : kListScripts) {
        script::load_qb(script, 0, 0);
    }
    get_log("level import: the level list read again");
    shell::levels_changed();
}

// The listing's lines: "game <key> <title> <folder>", "level <id> <title> <place> <flags> <load> <retail>".
void read_listing(const std::string& output)
{
    ImportState& state = import_state();
    std::vector<Level> levels;
    for (const std::string& line : lines_of(output)) {
        std::vector<std::string> fields;
        std::size_t at = 0;
        while (at <= line.size()) {
            const std::size_t end = std::min(line.find('\t', at), line.size());
            std::string field = line.substr(at, end - at);
            fields.push_back(field == "-" ? std::string() : std::move(field));
            at = end + 1;
        }
        if (fields.size() == kGameFields && fields.front() == "game") {
            state.game = core::at(fields, kId);
            state.game_title = core::at(fields, kTitle);
            state.listed = core::at(fields, kPlace);
        } else if (fields.size() == kLevelFields && fields.front() == "level") {
            Level level;
            level.id = core::at(fields, kId);
            level.title = core::at(fields, kTitle);
            level.place = core::at(fields, kPlace);
            const std::string flags = "," + core::at(fields, kFlags) + ",";
            level.by_default = flags.find(",default,") != std::string::npos;
            level.imported = flags.find(",imported,") != std::string::npos;
            level.missing = flags.find(",missing,") != std::string::npos;
            level.load = core::at(fields, kLoad);
            level.retail = core::at(fields, kRetail);
            // (checked as before when listed again, and the verdict kept until the checker says it again; otherwise
            // nothing is)
            for (const Level& known : state.levels) {
                if (known.id == level.id) {
                    level.checked = known.checked && !level.imported;
                    if (level.retail.empty() && level.imported) {
                        level.retail = known.retail;
                    }
                }
            }
            levels.push_back(std::move(level));
        }
    }
    state.levels = std::move(levels);
}

// The step that stopped, in words (the failure's message and dialog).
std::string failed_step_text(Phase phase)
{
    const ImportState& state = import_state();
    switch (phase) {
    case Phase::kListing:
        return "Couldn't read " + (state.folder.empty() ? std::string("the game folder") : state.folder);
    case Phase::kConverting:
        return "Converting stopped";
    case Phase::kBuilding:
        return "Building the level list stopped";
    case Phase::kExporting:
        return state.export_verb == "install" ? "Installing stopped" : "Removing stopped";
    case Phase::kChecking:
        return "The limits check stopped";
    case Phase::kMaking:
        return "Making the level stopped";
    case Phase::kIdle:
    case Phase::kFailed:
    case Phase::kDone:
        break;
    }
    return "The import stopped";
}

// The progress figure: the import's two steps (converting, then the level list), converting's part the levels the
// converter has begun (the one under way counted half). Nothing (no figure) for the other steps.
ui_rules::ImportProgress progress_now()
{
    const ImportState& state = import_state();
    if (state.phase == Phase::kConverting && !state.converting.empty()) {
        const auto begun = static_cast<float>(std::ranges::count(state.started, uint8_t{1}));
        const float half_done = begun > 0.0F ? begun - 0.5F : 0.0F;
        return {.step = 1, .steps = 2, .part = half_done / static_cast<float>(state.converting.size())};
    }
    if (state.phase == Phase::kMaking) {
        return {.step = 1, .steps = 2, .part = 0.0F};
    }
    if (state.phase == Phase::kBuilding) {
        return {.step = 2, .steps = 2, .part = 0.0F};
    }
    return {};
}

void step_finished(int exit_code)
{
    ImportState& state = import_state();
    sys::child_process::release(state.child);
    state.child = 0;
    if (!state.partial.empty()) {
        add_line(std::exchange(state.partial, {}));
    }
    const Phase phase = state.phase;
    if (phase == Phase::kChecking) {
        if (exit_code == 0) {
            read_check(state.step_output);
        } else {
            get_log("level import: the retail check failed (exit code %d): %s", exit_code, error_line(state.step_output).c_str());
        }
        state.phase = Phase::kIdle;
        return;
    }
    if (exit_code != 0) {
        state.phase = Phase::kFailed;
        state.failed = true;
        // (round EDUI: the step that stopped and its reason - the converter's own error line - not just its last line;
        // and a dialog, unless it was cancelled)
        const std::string step = failed_step_text(phase);
        state.message = state.cancelled ? std::string("Cancelled") : step + " - " + error_line(state.step_output);
        if (phase == Phase::kListing && !state.relisting) {
            state.levels.clear();
        }
        get_log("level import: %s (exit code %d)", state.message.c_str(), exit_code);
        if (!state.cancelled) {
            log_panel::error("Import failed",
                             step + ": " + error_line(state.step_output) +
                                 (phase == Phase::kConverting || phase == Phase::kBuilding
                                      ? ". Your levels and menus are as they were."
                                      : "."));
        }
        state.made_load.clear();
        return;
    }
    switch (phase) {
    case Phase::kListing:
        read_listing(state.step_output);
        if (!state.game.empty()) {
            set_setting("import_" + state.game, state.folder);
            set_setting("import_last", state.folder);
        }
        state.phase = state.relisting ? Phase::kDone : Phase::kIdle;
        state.message = state.relisting ? state.done_message : std::string();
        state.relisting = false;
        state.check_wanted = true;
        break;
    case Phase::kConverting:
        start_overlay();
        break;
    case Phase::kMaking: {
        std::string load;
        std::string title;
        std::string models;
        int pieces = 0;
        if (read_models(state.step_output, &models, &pieces)) {
            // (round EDIMPORT: a model's pieces - in the Content Browser once its catalogue is made again)
            state.phase = Phase::kDone;
            state.message = "Added " + state.made_title + " to the Content Browser: " +
                            level_editor::counted(static_cast<std::size_t>(pieces), "piece", "pieces");
            get_log("level editor: the model %s is %s (%d pieces)", state.made_title.c_str(), models.c_str(), pieces);
            content::catalogue_again();
            break;
        }
        if (!read_made(state.step_output, &load, &title)) {
            state.phase = Phase::kFailed;
            state.failed = true;
            state.message = failed_step_text(phase) + " - " + error_line(state.step_output);
            log_panel::error("New level failed", state.message + ".");
            break;
        }
        state.made_load = load;
        state.made_title = title;
        state.made_left = read_left(state.step_output);
        start_overlay();
        break;
    }
    case Phase::kBuilding:
        if (!state.made_load.empty()) {
            // (round EDMAKE3: the new level, in the level list now - opened in the editor)
            state.phase = Phase::kDone;
            state.message = "Made " + state.made_title;
            if (!state.made_left.empty()) {
                // (round EDIMPORT: a park's gaps and goals are the park editor's own)
                state.message += ". Not carried over: " + state.made_left;
                get_log("level editor: %s - not carried over from the park: %s", state.made_title.c_str(), state.made_left.c_str());
            }
            get_log("level editor: made %s (%s) - opening it", state.made_title.c_str(), state.made_load.c_str());
            reload_lists();
            state.new_open = false;
            shell::open_imported(std::exchange(state.made_load, {}));
            break;
        }
        state.done_message = "Imported " + level_editor::counted(state.converting.size(), "level", "levels");
        get_log("level import: %s", state.done_message.c_str());
        reload_lists();
        start_listing(true);
        break;
    case Phase::kExporting:
        state.phase = Phase::kDone;
        state.message = state.export_verb == "install" ? "Installed into the retail install"
                                                       : "Took the exported levels out of the retail install";
        break;
    case Phase::kChecking:
    case Phase::kIdle:
    case Phase::kFailed:
    case Phase::kDone:
        break;
    }
}

void tick()
{
    ImportState& state = import_state();
    sys::folder_dialog::Answer answer;
    if (sys::folder_dialog::take_answer(&answer)) {
        state.dialog_why = answer.why;
        const bool for_retail = std::exchange(state.dialog_retail, false);
        const bool for_park = std::exchange(state.dialog_park, false);
        const bool for_model = std::exchange(state.dialog_model, false);
        if (!answer.folder.empty() && !busy_phase(state.phase)) {
            if (for_model) {
                start_model_props(answer.folder);
            } else if (for_park) {
                // (a park from anywhere: added to New Level's list and picked)
                const std::string stem = stem_of(answer.folder);
                state.parks.insert(state.parks.begin(), Park{.path = answer.folder, .title = stem});
                state.park = 0;
                pick_title(state.parks.front().title);
            } else if (for_retail) {
                state.retail_folder = answer.folder;
                set_setting("retail_folder", state.retail_folder);
                state.check_wanted = true;
            } else {
                state.folder = answer.folder;
                start_listing(false);
            }
        }
    }
    if (state.child == 0) {
        if (state.check_wanted && !busy_phase(state.phase) && !state.levels.empty()) {
            start_check();
        }
        return;
    }
    add_output(sys::child_process::take_output(state.child));
    int exit_code = 0;
    if (sys::child_process::finished(state.child, &exit_code)) {
        add_output(sys::child_process::take_output(state.child));
        step_finished(exit_code);
    }
}

// --- the window -------------------------------------------------------------------------------------------------------

std::string step_text()
{
    const ImportState& state = import_state();
    const std::size_t count = state.converting.size();
    switch (state.phase) {
    case Phase::kListing:
        return state.relisting ? "Updating the level list" : "Reading " + state.folder;
    case Phase::kConverting:
        return "Converting " + std::to_string(count) + (count == 1 ? " level" : " levels") + " - " +
               ui_rules::progress_text(progress_now());
    case Phase::kBuilding:
        return "Building the level list - " + ui_rules::progress_text(progress_now());
    case Phase::kExporting:
        return state.export_verb == "install" ? "Installing into the retail install" : "Taking the levels out of the retail install";
    case Phase::kChecking:
        return "Checking the levels against the retail limits";
    case Phase::kMaking:
        return "Making " + state.made_title + " - " + ui_rules::progress_text(progress_now());
    case Phase::kIdle:
    case Phase::kFailed:
    case Phase::kDone:
        break;
    }
    return {};
}

void folder_row(float scale, bool busy_now)
{
    ImportState& state = import_state();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(lang::tr("Game folder"));
    ImGui::SameLine();
    std::string buffer = state.folder;
    buffer.resize(std::max<std::size_t>(buffer.size() + 1, kSettingSize));
    const float browse_width = kButtonWidth * scale;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - browse_width - ImGui::GetStyle().ItemSpacing.x);
    ImGui::BeginDisabled(busy_now);
    if (ImGui::InputTextWithHint("##import_folder", lang::tr("The other game's install folder"), buffer.data(), buffer.size(),
                                 ImGuiInputTextFlags_EnterReturnsTrue)) {
        state.folder = buffer.substr(0, buffer.find('\0'));
        start_listing(false);
    } else if (ImGui::IsItemDeactivatedAfterEdit()) {
        state.folder = buffer.substr(0, buffer.find('\0'));
    }
    ImGui::SameLine();
    if (ImGui::Button(lang::tr("Browse..."), ImVec2(browse_width, 0.0F)) && !sys::folder_dialog::is_open()) {
        sys::folder_dialog::open(state.folder);
    }
    ImGui::EndDisabled();
    if (!state.game_title.empty()) {
        gui::text_disabled("%s - %s", state.game_title.c_str(), level_editor::counted(static_cast<std::size_t>(state.levels.size()), "level", "levels").c_str());
    } else if (state.phase == Phase::kIdle && state.folder.empty()) {
        gui::text_disabled("%s", "THPS2, THPS3, THPS4, THUG, THAW, Project 8 or Proving Ground");
    } else {
        ImGui::NewLine();
    }
    if (!state.dialog_why.empty()) {
        gui::text_colored(ui_theme::kWarningColour, "%s", state.dialog_why.c_str());
    }
}

void retail_row(float scale, bool busy_now)
{
    ImportState& state = import_state();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(lang::tr("Retail install"));
    ImGui::SameLine();
    std::string buffer = state.retail_folder;
    buffer.resize(std::max<std::size_t>(buffer.size() + 1, kSettingSize));
    const float browse_width = kButtonWidth * scale;
    const ImGuiStyle& style = ImGui::GetStyle();
    const float tick_width = ImGui::GetFrameHeight() + ImGui::CalcTextSize(kLimitsTick).x + (style.ItemInnerSpacing.x * 2.0F);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - browse_width - tick_width - (style.ItemSpacing.x * kRetailRowGaps));
    ImGui::BeginDisabled(busy_now);
    const bool entered = ImGui::InputTextWithHint("##retail_folder", lang::tr("A THUG2 folder to install the levels into"), buffer.data(),
                                                  buffer.size(), ImGuiInputTextFlags_EnterReturnsTrue);
    if (entered || ImGui::IsItemDeactivatedAfterEdit()) {
        const std::string chosen = without_last_slash(buffer.substr(0, buffer.find('\0')));
        if (chosen != state.retail_folder) {
            state.retail_folder = chosen;
            set_setting("retail_folder", chosen);
            state.check_wanted = true;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(lang::tr("Browse...##retail"), ImVec2(browse_width, 0.0F)) && !sys::folder_dialog::is_open()) {
        state.dialog_retail = true;
        sys::folder_dialog::open(state.retail_folder);
    }
    ImGui::SameLine();
    if (ImGui::Checkbox(kLimitsTick, &state.raised_limits)) {
        set_setting("retail_raised_limits", state.raised_limits ? "1" : "0");
        state.check_wanted = true;
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        gui::tooltip("%s", lang::tr("For levels too big for the original game. Untick to take it out again"));
    }
}

const char* retail_text(const Level& level) { return level.retail.c_str(); }

void level_table(float height, bool busy_now, float scale)
{
    ImportState& state = import_state();
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY |
                                  ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp |
                                  ImGuiTableFlags_NoSavedSettings;
    if (!ImGui::BeginTable("##import_levels", kTableColumns, flags, ImVec2(0.0F, height))) {
        return;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("##check", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn("Level", ImGuiTableColumnFlags_WidthStretch, 1.0F);
    ImGui::TableSetupColumn("Place", ImGuiTableColumnFlags_WidthStretch, kPlaceWeight);
    ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, kStatusWidth * scale);
    ImGui::TableSetupColumn("Retail", ImGuiTableColumnFlags_WidthFixed, kRetailWidth * scale);
    ImGui::TableSetupColumn("##open", ImGuiTableColumnFlags_WidthFixed, kOpenWidth * scale);
    ImGui::TableHeadersRow();
    ImGui::BeginDisabled(busy_now);
    for (std::size_t i = 0; i < state.levels.size(); ++i) {
        Level& level = core::at(state.levels, i);
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::BeginDisabled(level.missing);
        ImGui::Checkbox("##checked", &level.checked);
        ImGui::EndDisabled();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(level.title.c_str());
        if (ImGui::IsItemHovered()) {
            gui::tooltip("%s", level.id.c_str());
        }
        ImGui::TableNextColumn();
        gui::text_disabled("%s", level.place.c_str());
        ImGui::TableNextColumn();
        if (level.missing) {
            gui::text_colored(ui_theme::kWarningColour, "%s", "Not in this install");
        } else if (level.imported) {
            ImGui::TextUnformatted(lang::tr("Imported"));
        } else {
            gui::text_disabled("%s", "Not imported");
        }
        ImGui::TableNextColumn();
        if (level.retail.starts_with("Too big")) {
            gui::text_colored(ui_theme::kWarningColour, "%s", retail_text(level));
        } else {
            ImGui::TextUnformatted(retail_text(level));
        }
        ImGui::TableNextColumn();
        if (level.imported && !level.load.empty() && ImGui::SmallButton(lang::tr("Open"))) {
            shell::open_imported(level.load);
        }
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    ImGui::EndTable();
}

void output_panel(const ux3::Fonts& fonts, float height)
{
    ImportState& state = import_state();
    if (!ImGui::BeginChild("##import_output", ImVec2(0.0F, height), ImGuiChildFlags_Borders)) {
        ImGui::EndChild();
        return;
    }
    if (fonts.mono != nullptr) {
        ImGui::PushFont(fonts.mono);
    }
    const bool at_end = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0F;
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(state.lines.size()));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            ImGui::TextUnformatted(core::at(state.lines, static_cast<std::size_t>(i)).c_str());
        }
    }
    if (state.scroll && at_end) {
        ImGui::SetScrollHereY(1.0F);
    }
    state.scroll = false;
    if (fonts.mono != nullptr) {
        ImGui::PopFont();
    }
    ImGui::EndChild();
}

void button_row(float scale, bool busy_now)
{
    ImportState& state = import_state();
    const ImVec2 button(kButtonWidth * scale, 0.0F);
    const auto checked = std::ranges::count_if(state.levels, [](const Level& level) { return level.checked; });
    const bool any_imported_checked = std::ranges::any_of(state.levels, [](const Level& level) { return level.checked && level.imported; });
    ImGui::BeginDisabled(busy_now || checked == 0);
    if (ImGui::Button(lang::tr("Import"), button)) {
        start_import();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!busy_now);
    if (ImGui::Button(lang::tr("Cancel"), button) && state.child != 0) {
        state.cancelled = true;
        sys::child_process::stop(state.child);
        get_log("level import: cancelled");
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(busy_now || state.levels.empty());
    if (ImGui::Button(lang::tr("Select All"))) {
        for (Level& level : state.levels) {
            level.checked = !level.missing;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(lang::tr("Select None"))) {
        for (Level& level : state.levels) {
            level.checked = false;
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    gui::text_disabled("%d selected", static_cast<int>(checked));

    // (Export, Uninstall and Close on the right)
    const float right = ((kWideButtonWidth + (kButtonWidth * 2.0F)) * scale) + (ImGui::GetStyle().ItemSpacing.x * 2.0F);
    ImGui::SameLine();
    const float room = ImGui::GetContentRegionAvail().x;
    if (room > right) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + room - right);
    }
    const bool can_export = export_installed();
    const bool has_folder = !state.retail_folder.empty();
    // (with no level checked it exports the prop packs placed in THUG2's own levels - the Content Browser's)
    ImGui::BeginDisabled(busy_now || !can_export || !has_folder || (checked > 0 && !any_imported_checked));
    if (ImGui::Button(lang::tr("Export to Retail Install..."), ImVec2(kWideButtonWidth * scale, 0.0F))) {
        start_export(true);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (!can_export) {
            gui::tooltip("%s", lang::tr("Not in this version"));
        } else if (!has_folder) {
            gui::tooltip("%s", "Choose the retail THUG2 folder first");
        }
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(busy_now || !can_export || !has_folder);
    if (ImGui::Button(lang::tr("Uninstall"), button)) {
        ImGui::OpenPopup("Uninstall from Retail Install");
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        gui::tooltip("%s", "Takes everything the export installed out of the retail install again");
    }
    // (asked first: it changes the retail install)
    if (ImGui::BeginPopupModal("Uninstall from Retail Install", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        gui::text("Remove every exported level from %s?", state.retail_folder.c_str());
        gui::text_disabled("%s", lang::tr("Your own script changes stay."));
        if (ImGui::Button(lang::tr("Uninstall"), button)) {
            start_export(false);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(lang::tr("Cancel"), button) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(lang::tr("Close"), button)) {
        state.open = false;
    }
}

// (round EDMAKE3) File > New Level's window: the level's name, Make; the steps' progress below.
void new_level_window(const ux3::Fonts& fonts)
{
    ImportState& state = import_state();
    if (!state.new_open) {
        return;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + (viewport->WorkSize.x * kHalf),
                                   viewport->WorkPos.y + (viewport->WorkSize.y * kHalf)),
                            ImGuiCond_Appearing, ImVec2(kHalf, kHalf));
    ImGui::SetNextWindowSize(ImVec2(kNewWindowWidth * fonts.scale, 0.0F), ImGuiCond_Appearing);
    if (std::exchange(state.new_appearing, false)) {
        ImGui::SetNextWindowFocus();
    }
    if (!ImGui::Begin("New Level", &state.new_open,
                      ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    const bool busy_now = busy_phase(state.phase);
    if (!tools_installed()) {
        gui::text_colored(ui_theme::kWarningColour, "The level tools aren't installed: %s", tools_folder().c_str());
    }
    // (round EDIMPORT) what it starts from: an empty lot, or a park (a saved one, a premade one, or one browsed for)
    const bool from_park = state.park >= 0 && std::cmp_less(state.park, state.parks.size());
    const bool park_picked = from_park && is_park(core::at(state.parks, static_cast<std::size_t>(state.park)).path);
    gui::text_disabled("%s", !from_park     ? lang::tr("An empty lot to build on.")
                             : park_picked ? lang::tr("A Create-A-Park park, made into a level.")
                                           : lang::tr("A model, made into a level."));
    ImGui::BeginDisabled(busy_now);
    ImGui::SetNextItemWidth(kNewWindowWidth * fonts.scale * kWindowPart);
    const std::string picked = from_park ? core::at(state.parks, static_cast<std::size_t>(state.park)).title : lang::tr("Empty lot");
    if (ImGui::BeginCombo(lang::tr("Start from"), picked.c_str())) {
        if (ImGui::Selectable(lang::tr("Empty lot"), !from_park)) {
            state.park = -1;
        }
        for (std::size_t i = 0; i < state.parks.size(); ++i) {
            const Park& park = core::at(state.parks, i);
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(park.title.c_str(), std::cmp_equal(state.park, i))) {
                state.park = static_cast<int>(i);
                pick_title(park.title);
            }
            if (ImGui::IsItemHovered()) {
                gui::tooltip("%s", park.path.c_str());
            }
            ImGui::PopID();
        }
        if (ImGui::Selectable(lang::tr("Browse..."), false)) {
            state.dialog_park = true;
            sys::folder_dialog::open_file(game_folder_path(kSavedParks), lang::tr("Parks and models"), kStartExtensions);
        }
        ImGui::EndCombo();
    }
    ImGui::SetNextItemWidth(kNewWindowWidth * fonts.scale * kWindowPart);
    const bool entered = ImGui::InputText(lang::tr("Name"), state.new_title.data(), state.new_title.size(),
                                          ImGuiInputTextFlags_EnterReturnsTrue);
    const std::string title(state.new_title.data());
    ImGui::EndDisabled();
    ImGui::BeginDisabled(busy_now || title.find_first_not_of(' ') == std::string::npos);
    if (ImGui::Button(lang::tr("Make"), ImVec2(kButtonWidth * fonts.scale, 0.0F)) || (entered && !busy_now)) {
        if (title.find_first_not_of(' ') != std::string::npos) {
            if (from_park) {
                start_park_level(core::at(state.parks, static_cast<std::size_t>(state.park)).path, title);
            } else {
                start_new_level(title);
            }
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(lang::tr("Close"), ImVec2(kButtonWidth * fonts.scale, 0.0F))) {
        state.new_open = false;
    }
    if (state.phase == Phase::kMaking || (state.phase == Phase::kBuilding && !state.made_load.empty())) {
        const std::string text = lang::tr(step_text());
        ImGui::ProgressBar(static_cast<float>(ui_rules::progress_percent(progress_now())) / 100.0F, ImVec2(-1.0F, 0.0F),
                           text.c_str());
    } else if (state.failed && !state.message.empty()) {
        gui::text_colored(ui_theme::kWarningColour, "%s", state.message.c_str());
    }
    ImGui::End();
}

} // namespace

std::string tools_folder()
{
    const std::string folder = setting("tools_folder");
    return without_last_slash(folder.empty() ? game_folder_path("editor-tools") : folder);
}

std::string output_folder()
{
    const std::string folder = setting("import_output");
    return without_last_slash(folder.empty() ? game_folder_path("") : folder);
}

void open_window(const std::string& folder)
{
    ImportState& state = import_state();
    if (!state.settings_read) {
        state.settings_read = true;
        state.retail_folder = setting("retail_folder");
        state.raised_limits = setting("retail_raised_limits") == "1";
    }
    if (!state.open) {
        state.appearing = true;
    }
    state.open = true;
    if (busy_phase(state.phase)) {
        return;
    }
    std::string start = folder;
    if (start.empty()) {
        start = state.folder.empty() ? setting("import_last") : state.folder;
    }
    if (start != state.folder || state.levels.empty()) {
        state.folder = start;
        start_listing(false);
    }
}

bool busy() { return busy_phase(import_state().phase); }

void say_busy(const std::string& why)
{
    open_window({});
    add_line("> " + why);
    get_log("level import: %s", why.c_str());
}

void window(const ux3::Fonts& fonts)
{
    ImportState& state = import_state();
    tick();
    new_level_window(fonts);
    if (!state.open) {
        return;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + (viewport->WorkSize.x * kHalf),
                                   viewport->WorkPos.y + (viewport->WorkSize.y * kHalf)),
                            ImGuiCond_Appearing, ImVec2(kHalf, kHalf));
    ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x * kWindowPart, viewport->WorkSize.y * kWindowPart),
                             ImGuiCond_Appearing);
    if (state.appearing) {
        ImGui::SetNextWindowFocus();
        state.appearing = false;
    }
    if (!ImGui::Begin("Import Level", &state.open, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }
    const bool busy_now = busy_phase(state.phase);
    const float scale = fonts.scale;
    if (!tools_installed()) {
        gui::text_colored(ui_theme::kWarningColour, "The import tools aren't installed: %s", tools_folder().c_str());
    }
    folder_row(scale, busy_now);
    retail_row(scale, busy_now);
    ImGui::Spacing();

    const ImGuiStyle& style = ImGui::GetStyle();
    const float line = ImGui::GetTextLineHeightWithSpacing();
    const float output_height = (line * kOutputLines) + (style.WindowPadding.y * 2.0F);
    const float below = output_height + (ImGui::GetFrameHeightWithSpacing() * 4.0F) + (line * 2.0F);
    level_table(std::max(line * kLeastTableLines, ImGui::GetContentRegionAvail().y - below), busy_now, scale);

    ImGui::Spacing();
    if (busy_now) {
        const std::string text = lang::tr(step_text());
        const ui_rules::ImportProgress progress = progress_now();
        // (a figure where the step has one; else the bar runs to say it's busy)
        const float fraction = progress.steps > 0 ? static_cast<float>(ui_rules::progress_percent(progress)) / 100.0F
                                                  : -static_cast<float>(ImGui::GetTime());
        ImGui::ProgressBar(fraction, ImVec2(-1.0F, 0.0F), text.c_str());
    } else if (!state.message.empty()) {
        if (state.failed) {
            gui::text_colored(ui_theme::kWarningColour, "%s", state.message.c_str());
        } else {
            gui::text("%s", state.message.c_str());
        }
    } else {
        gui::text_disabled("Levels are imported into %s", output_folder().c_str());
    }
    output_panel(fonts, output_height);
    ImGui::Spacing();
    button_row(scale, busy_now);
    ImGui::End();
}

void open_new_level()
{
    ImportState& state = import_state();
    if (!state.new_open) {
        state.new_appearing = true;
        // (round EDIMPORT: the parks there are now - a park saved since shows)
        state.parks = list_parks();
        state.park = -1;
    }
    state.new_open = true;
}

void automation_new_level(const std::string& title)
{
    ImportState& state = import_state();
    state.waiting = Waiting::kNew;
    if (busy_phase(state.phase)) {
        state.waiting = Waiting::kNone;
        return;
    }
    start_new_level(title);
}

void open_model()
{
    ImportState& state = import_state();
    if (busy_phase(state.phase) || sys::folder_dialog::is_open()) {
        return;
    }
    state.dialog_model = true;
    sys::folder_dialog::open_file(setting("model_last"), lang::tr("Models"), kModelExtensions);
}

void automation_model_props(const std::string& model)
{
    ImportState& state = import_state();
    state.waiting = Waiting::kNew;
    if (busy_phase(state.phase)) {
        state.waiting = Waiting::kNone;
        return;
    }
    start_model_props(model);
}

void automation_park_level(const std::string& park)
{
    ImportState& state = import_state();
    state.waiting = Waiting::kNew;
    if (busy_phase(state.phase)) {
        state.waiting = Waiting::kNone;
        return;
    }
    start_park_level(park, {});
}

void automation_list(const std::string& folder)
{
    ImportState& state = import_state();
    state.waiting = Waiting::kList;
    state.open = true;
    state.folder = folder;
    if (!busy_phase(state.phase)) {
        start_listing(false);
    }
}

void automation_import(const std::vector<std::string>& levels)
{
    ImportState& state = import_state();
    state.waiting = Waiting::kImport;
    for (Level& level : state.levels) {
        level.checked = std::ranges::any_of(levels, [&level](const std::string& id) { return lowered(id) == lowered(level.id); });
    }
    if (busy_phase(state.phase)) {
        return;
    }
    start_import();
    if (!busy_phase(state.phase) && !state.failed) {
        state.phase = Phase::kFailed;
        state.failed = true;
        state.message = "None of those levels is in the list";
    }
}

bool automation_done(std::string* result)
{
    ImportState& state = import_state();
    tick(); // (the window may be shut: the steps go on)
    if (state.waiting == Waiting::kNone || busy_phase(state.phase)) {
        return false;
    }
    if (state.failed) {
        *result = "error: " + state.message;
    } else if (state.waiting == Waiting::kNew && state.phase != Phase::kDone) {
        *result = "error: busy";
    } else if (state.waiting == Waiting::kList) {
        *result = "ok " + state.game + " " + std::to_string(state.levels.size()) + " levels";
    } else {
        *result = "ok " + state.message;
    }
    state.waiting = Waiting::kNone;
    return true;
}

const char* phase_name()
{
    static constexpr auto kNames = std::to_array<const char*>({"idle", "listing", "converting", "building", "exporting", "failed", "done", "checking", "making"});
    return core::at(kNames, static_cast<std::size_t>(import_state().phase));
}

} // namespace frontend::level_editor::import
