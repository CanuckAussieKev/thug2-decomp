// NOT ORIGINAL - the level editor's own application: the editor mode's Start page, its levels, leaving and quitting
// (level_editor_shell.h).

#include "editor/level_editor_names.h"
#include "editor/level_editor_library.h"
#include "editor/level_editor_surfaces.h"
#include "editor/level_editor_organize.h"
#include "editor/level_editor_sets.h"
#include "editor/level_editor_script.h"
#include "editor/level_editor_shell.h"
#include "editor/level_editor_lang.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "editor/level_editor.h"
#include "editor/level_editor_checks.h"
#include "editor/level_editor_actions.h"
#include "editor/level_editor_gui_text.h"
#include "editor/level_editor_content.h"
#include "editor/level_editor_import.h"
#include "editor/level_editor_internal.h"
#include "editor/level_editor_layout.h"
#include "editor/level_editor_levels.h"
#include "editor/level_editor_patterns.h"
#include "editor/level_editor_log_panel.h"
#include "editor/level_editor_make_rules.h"
#include "editor/level_editor_modules.h"
#include "editor/level_editor_open.h"
#include "editor/level_editor_play.h"
#include "editor/level_editor_playtest.h"
#include "editor/level_editor_prefabs.h"
#include "editor/level_editor_prefs.h"
#include "editor/level_editor_scenery.h"
#include "editor/level_editor_split.h"
#include "editor/level_editor_triggers.h"
#include "editor/level_editor_ui.h"
#include "editor/level_editor_ui_app.h"
#include "editor/level_editor_ui_theme.h"
#include "editor/level_editor_ux3.h"
#include "engine/audio/music_player.h"
#include "engine/gfx/engine_parts.h"
#include "engine/gfx/loading_dialog.h"
#include "engine/gfx/screen.h"
#include "engine/objects/entity.h"
#include "engine/script/cscript.h"
#include "engine/script/param_struct.h"
#include "engine/sys/editor_mode.h"
#include "engine/ui/ui_backend.h"
#include "game/front_end/front_end.h"
#include "game/front_end/start_level.h"
#include "imgui.h"
#include "platform/mute_audio.h"
#include "platform/run_log.h"

namespace frontend::level_editor::shell {

namespace {

constexpr std::size_t kHexChecksumDigits = 8; // (`fe editor units 99e6f8e2`: a sector as its checksum)
constexpr int kHexBase = 16;
constexpr int kFrontEndSettleFrames = 60;   // (the main menu up this long before a level may load - as -level waits)
constexpr int kLeaveSettleFrames = 10;      // (the pause menu up after the editor closed, before the level changes)
constexpr int kLeaveMostFrames = 600;       // (the editor didn't close: given up)
constexpr int kOpenMostFrames = 60 * 120;   // (the level didn't come up with the editor in two minutes: given up)
constexpr int kGiveUpFrames = 30;           // (the editor's steps over and the editor not running this long: refused)
constexpr int kNeverLoadedFrames = 60 * 5;  // (-edit's level not asked for this long after the menu settled: unknown)
constexpr int kPicturesPerFrame = 2;        // (level pictures read a frame, as the cards come into view)
constexpr std::size_t kMostPictures = 48;   // (kept; the least lately drawn freed past this)
constexpr int kPictureShrink = 2;           // (the level select pictures - 640x360 - at half size)
constexpr int kCardPictureWidth = 320;      // (a card picture taken in the editor: shrunk to about as wide)
constexpr float kCardWidth = 208.0F;        // a level's card, at scale 1
constexpr float kPictureAspect = 9.0F / 16.0F;
constexpr float kHalf = 0.5F; // (centred)
constexpr float kRecentWidth = 300.0F;      // the Start page's recent levels column
constexpr float kPagePadding = 24.0F;
constexpr float kCardRounding = 4.0F;
constexpr float kCardGap = 12.0F;
constexpr float kDialogPart = 0.75F;        // Open Level's window: this much of the window
constexpr float kPromptWidth = 420.0F;
constexpr float kButtonWidth = 110.0F;
constexpr float kLoadingWidth = 440.0F;     // the loading dialog's box, at scale 1
constexpr std::size_t kFilterSize = 64;
constexpr ImU32 kCardColour = IM_COL32(38, 41, 47, 255);
constexpr ImU32 kCardHoverColour = IM_COL32(54, 58, 66, 255);
constexpr ImU32 kCardEdgeColour = IM_COL32(255, 255, 255, 24);
constexpr ImU32 kPlaceholderText = IM_COL32(150, 156, 166, 255);
constexpr ImVec4 kPageColour{0.075F, 0.08F, 0.09F, 1.0F};

// What the shell is doing.
enum class Phase : uint8_t {
    kStarting, // the game starting underneath (the front end's scripts, its main menu settling)
    kStart,    // the Start page
    kLeaving,  // the editor closing for another level
    kOpening,  // a level loading, then the editor opening there
    kEditing,  // the editor running (or playing from it)
    kTwoPlayers, // (round EDMAKE3) Play > Two Players: the level loading and played with two players, then back
};

// What a question about unsaved changes goes on to.
enum class After : uint8_t { kNone, kQuit, kOpen, kTwoPlayers };

// A level asked for.
struct Wanted {
    uint32_t load = 0;
    uint32_t copy = 0; // (its edited copy's key; 0: as shipped)
    std::string title;
    int players = 1; // (round EDMAKE3: 2 - Play > Two Players)
};

// A level's picture, made when its card is first drawn.
struct Thumb {
    ui_backend::Picture picture;
    uint64_t used = 0;
};

// The automation channel's command waiting.
enum class Waiting : uint8_t { kNone, kStart, kEditor, kPlaying, kImport, kTwoPlayers };

// (the larger members first: no padding between them)
struct ShellState {
    uint64_t frame = 0; // (the pages drawn: the pictures' last use)
    std::vector<layout::CatalogLevel> catalog;
    std::string message; // (the Start page's: why the last level didn't open)
    std::string filter;
    std::string result; // (the automation channel's last answer)
    std::string loading_title; // (what the loading dialog was last told)
    std::string save_failure; // (the unsaved prompt's Save that failed: why - shown in it, it stays up)
    Wanted wanted;      // (the level to open)
    std::unordered_map<std::string, Thumb> pictures;
    int settle_frames = 0;
    int loads_before = 0;
    int phase_frames = 0;
    int failed_frames = 0;
    int loads_this_frame = 0;
    Phase phase = Phase::kStarting;
    bool have_wanted = false;
    bool own_open = false;   // (the shell asked for the load - not -edit's start)
    bool open_begun = false; // (the editor's opening steps started: level_editor_open.h)
    bool leave_asked = false;
    After after = After::kNone; // (the question, the quit)
    bool prompt = false;
    bool quit_after_stop = false;
    bool catalog_made = false;
    bool browser_open = false;
    bool browser_focus = false;
    bool music_held = false; // (the front end's music paused by the shell)
    bool music_logged = false;
    bool seen_split = false; // (round EDMAKE3: Play > Two Players' level came up)
    bool back_asked = false; // (... Stop Playing / the play key asked)
    bool quit_sent = false;  // (... the game's quit to the main menu asked)
    Waiting waiting = Waiting::kNone; // (the automation channel's command)
};

ShellState& shell_state()
{
    static core::NoDestroy<ShellState> state;
    return state.get();
}

std::string lowered(std::string text)
{
    std::ranges::transform(text, text.begin(),
                           [](char character) { return static_cast<char>(std::tolower(static_cast<unsigned char>(character))); });
    return text;
}

bool is_script(const char* name)
{
    const script::SymbolTableEntry* symbol = script::resolve_symbol(checksums::hash_from_text(name));
    return (symbol != nullptr) && symbol->type() == script::QbValueKind::kScriptBody;
}

// Changes the editor would lose: made since the level loaded and not saved.
bool unsaved()
{
    const internal::UnsavedChanges& changes = internal::unsaved_changes();
    return changes.unsaved_ && changes.unsaved_load_ == layout::level_loads();
}

const std::vector<layout::CatalogLevel>& catalog()
{
    ShellState& state = shell_state();
    if (!state.catalog_made) {
        state.catalog = layout::level_catalog();
        state.catalog_made = !state.catalog.empty();
    }
    return state.catalog;
}

const layout::CatalogLevel* find_level(uint32_t load)
{
    for (const layout::CatalogLevel& level : catalog()) {
        if (level.load == load) {
            return &level;
        }
    }
    return nullptr;
}

// A copy's key as the shell keeps it: 1 (a recent list from an older build: "the edited copy") is the level's first.
uint32_t copy_of(const layout::CatalogLevel& level, uint32_t copy) { return copy == 1U ? level.scene : copy; }

std::string title_of(uint32_t load, uint32_t copy)
{
    const layout::CatalogLevel* level = find_level(load);
    if (level == nullptr) {
        return text::format("%08X", load);
    }
    if (copy != 0U) {
        for (const layout::CatalogLevel::Copy& known : level->copies) {
            if (known.key == copy_of(*level, copy)) {
                return known.title;
            }
        }
        return layout::edited_title(level->title.c_str(), "");
    }
    return level->title;
}

// The front end is far enough up for a level to load (as -level waits: the main menu's scripts, a second settled),
// or a level is up.
bool game_ready(modules::FrontEnd* front_end)
{
    if (render::current_level() != 0) {
        return true;
    }
    // (the data overlay's main menu has main_menu_skate_now, the game's own main_menu_exit)
    const bool menu_up = !((front_end != nullptr) && front_end->is_paused()) &&
                         (is_script("main_menu_skate_now") || is_script("main_menu_exit"));
    shell_state().settle_frames = menu_up ? shell_state().settle_frames + 1 : 0;
    return shell_state().settle_frames >= kFrontEndSettleFrames;
}

void quit_now()
{
    get_log("editor mode: quitting");
    if (ImGui::GetCurrentContext() != nullptr) {
        ui::app::save_layout(true);
    }
    render::engine_parts().set_quit_requested(true);
}

void show_start(const std::string& message)
{
    ShellState& state = shell_state();
    state.phase = Phase::kStart;
    state.message = message;
    state.have_wanted = false;
    state.catalog_made = false; // (an edited copy may have been saved or reset meanwhile)
    ui::app::set_window_title({});
    if (!message.empty()) {
        get_log("editor mode: %s", message.c_str());
    }
}

// The level's load asked for (the level select's SKATE NOW underneath, from the main menu or the pause menu).
void start_load()
{
    ShellState& state = shell_state();
    std::string why;
    state.loads_before = layout::level_loads();
    if (!begin_level::read_in_load(state.wanted.load, state.wanted.copy, &why, state.wanted.players)) {
        show_start("Couldn't open " + state.wanted.title + " - " + why);
        return;
    }
    if (state.wanted.players == 2) {
        // (round EDMAKE3: played with two players - no editor until it's one player again: tick_frame's kTwoPlayers)
        get_log("editor mode: two players in %s", state.wanted.title.c_str());
        state.phase = Phase::kTwoPlayers;
        state.phase_frames = 0;
        state.seen_split = false;
        state.back_asked = false;
        state.quit_sent = false;
        state.own_open = false;
        return;
    }
    get_log("editor mode: opening %s", state.wanted.title.c_str());
    state.phase = Phase::kOpening;
    state.phase_frames = 0;
    state.own_open = true;
    state.open_begun = false;
}

// A level to open: now, or once the editor has closed (another level from inside it).
void open_level(const Wanted& wanted)
{
    ShellState& state = shell_state();
    state.wanted = wanted;
    state.have_wanted = true;
    state.browser_open = false;
    state.message.clear();
    if (level_editor::live_now()) {
        state.phase = Phase::kLeaving;
        state.phase_frames = 0;
        state.leave_asked = true;
        get_log("editor mode: closing the editor to open %s", wanted.title.c_str());
        return;
    }
    start_load();
}

// What the question goes on to (the answer given, or no question needed).
void carry_on(After after)
{
    ShellState& state = shell_state();
    state.after = After::kNone;
    if (after == After::kQuit) {
        quit_now();
    } else if (after == After::kOpen || after == After::kTwoPlayers) {
        open_level(state.wanted);
    }
}

// Unsaved changes asked about first; while playing, back to the editor first.
void ask(After after)
{
    ShellState& state = shell_state();
    // (EDSAFE: an import running is waited for - level_editor_import.h)
    if (import::busy()) {
        import::say_busy(after == After::kQuit ? "Importing - cancel it to quit" : "Importing - cancel it to open a level");
        return;
    }
    if (!unsaved()) {
        carry_on(after);
        return;
    }
    if (!level_editor::live_now() && perform::playing(layout::level_loads())) {
        state.quit_after_stop = after == After::kQuit;
        perform::ask_return();
        return;
    }
    state.after = after;
    state.prompt = true;
}

void ask_open(uint32_t load, uint32_t copy)
{
    if (const layout::CatalogLevel* level = find_level(load); level != nullptr) {
        copy = copy_of(*level, copy);
    }
    shell_state().wanted = {.load = load, .copy = copy, .title = title_of(load, copy)};
    ask(After::kOpen);
}

// --- the levels' cards --------------------------------------------------------------------------------------------

const ui_backend::Picture* picture_for(const std::string& name)
{
    ShellState& state = shell_state();
    if (name.empty()) {
        return nullptr;
    }
    auto it = state.pictures.find(name);
    if (it == state.pictures.end()) {
        if (state.loads_this_frame >= kPicturesPerFrame) {
            return nullptr;
        }
        ++state.loads_this_frame;
        if (state.pictures.size() >= kMostPictures) {
            auto oldest = std::ranges::min_element(state.pictures, {}, [](const auto& entry) { return entry.second.used; });
            ui_backend::release_texture(oldest->second.picture.texture);
            state.pictures.erase(oldest);
        }
        // (round EDMAKE2: a copy's card picture is a PNG file - level_editor_layout.h card_picture_path)
        const ui_backend::Picture picture = name.ends_with(".png") ? ui_backend::load_png(name, kCardPictureWidth)
                                                                   : ui_backend::load_picture(name, kPictureShrink);
        it = state.pictures.emplace(name, Thumb{.picture = picture}).first;
    }
    it->second.used = state.frame;
    return it->second.picture.texture != 0U ? &it->second.picture : nullptr;
}

bool matches(const std::string& title, const std::string& filter)
{
    return filter.empty() || lowered(title).find(lowered(filter)) != std::string::npos;
}

// A card's stand-in for a picture: the first letters of the title's first two words ("OLD SCHOOL": OS - each of the
// five "OLD ..." levels read "OL" with the first two letters), a one-word title's first two letters.
std::string initials_of(const std::string& title)
{
    std::string letters;
    bool word_start = true;
    for (const char c : title) {
        if (c == ' ') {
            word_start = true;
        } else if (word_start) {
            letters += c;
            word_start = false;
            if (letters.size() == 2) {
                return letters;
            }
        }
    }
    return title.substr(0, std::min<std::size_t>(title.size(), 2));
}

// A level's card: its picture (or its name's initials) and its title. True when clicked.
bool card(const layout::CatalogLevel& level, uint32_t copy, float width, bool enabled)
{
    const float picture_height = width * kPictureAspect;
    const float height = picture_height + (ImGui::GetTextLineHeightWithSpacing() * 1.6F);
    ImGui::PushID(static_cast<int>(level.load ^ copy));
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("card", ImVec2(width, height)) && enabled;
    const bool hovered = ImGui::IsItemHovered() && enabled;
    ImDrawList* list = ImGui::GetWindowDrawList();
    const ImVec2 end(at.x + width, at.y + height);
    list->AddRectFilled(at, end, hovered ? kCardHoverColour : kCardColour, kCardRounding);
    const ImVec2 picture_end(at.x + width, at.y + picture_height);
    if (ImGui::IsRectVisible(at, end)) {
        // (round EDMAKE: a copy's own loading picture, when its level card names one)
        std::string picture_name = level.picture;
        for (const layout::CatalogLevel::Copy& known : level.copies) {
            if (known.key == copy && !known.picture.empty()) {
                picture_name = known.picture;
            }
        }
        if (const ui_backend::Picture* picture = picture_for(picture_name)) {
            const ImVec2 top_uv(0.0F, picture->bottom_up ? 1.0F : 0.0F);
            const ImVec2 bottom_uv(1.0F, picture->bottom_up ? 0.0F : 1.0F);
            list->AddImageRounded(static_cast<ImTextureID>(picture->texture), at, picture_end, top_uv, bottom_uv,
                                  IM_COL32_WHITE, kCardRounding, ImDrawFlags_RoundCornersTop);
        } else {
            const std::string letters = initials_of(level.title);
            const ImVec2 size = ImGui::CalcTextSize(letters.c_str());
            list->AddText(ImVec2(at.x + ((width - size.x) * kHalf), at.y + ((picture_height - size.y) * kHalf)),
                          kPlaceholderText, letters.c_str());
        }
    }
    const std::string title = title_of(level.load, copy);
    const ImGuiStyle& style = ImGui::GetStyle();
    list->PushClipRect(at, end, true);
    list->AddText(ImVec2(at.x + style.FramePadding.x, picture_end.y + style.FramePadding.y),
                  ImGui::GetColorU32(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled), title.c_str());
    list->PopClipRect();
    list->AddRect(at, end, kCardEdgeColour, kCardRounding);
    if (hovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        // (round EDMAKE: a copy's level card - who made it, what it is)
        for (const layout::CatalogLevel::Copy& known : level.copies) {
            if (known.key == copy && (!known.author.empty() || !known.description.empty())) {
                ImGui::BeginTooltip();
                if (!known.author.empty()) {
                    gui::text_disabled("by %s", known.author.c_str());
                }
                if (!known.description.empty()) {
                    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 20.0F);
                    ImGui::TextUnformatted(known.description.c_str());
                    ImGui::PopTextWrapPos();
                }
                ImGui::EndTooltip();
            }
        }
    }
    ImGui::PopID();
    return clicked;
}

// The cards of the levels that pass the filter, section by section (the edited copies first), wrapped to the width.
void level_grid(float scale, bool enabled)
{
    const ShellState& state = shell_state();
    const float width = kCardWidth * scale;
    const float gap = kCardGap * scale;
    const float room = ImGui::GetContentRegionAvail().x;
    const int columns = std::max(1, static_cast<int>((room + gap) / (width + gap)));
    struct Section {
        const char* name;
        int index; // (-1: the edited copies)
    };
    std::vector<Section> sections = {{.name = "Edited Levels", .index = -1}};
    for (int i = 0; *layout::catalog_section(i) != '\0'; ++i) {
        sections.push_back({.name = layout::catalog_section(i), .index = i});
    }
    const std::vector<layout::CatalogLevel>& levels = catalog();
    // (the level clicked opened after the cards: opening it may make the list again)
    const layout::CatalogLevel* clicked = nullptr;
    uint32_t clicked_copy = 0;
    for (const Section& section : sections) {
        int column = 0;
        bool header = false;
        for (const layout::CatalogLevel& level : levels) {
            const bool edited = section.index < 0;
            if (!edited && level.section != section.index) {
                continue;
            }
            // (the edited copies' section: a card for each copy - round EDMAKE; a level's section: the level as shipped)
            std::vector<uint32_t> keys;
            if (edited) {
                for (const layout::CatalogLevel::Copy& known : level.copies) {
                    keys.push_back(known.key);
                }
            } else {
                keys.push_back(0U);
            }
            for (const uint32_t key : keys) {
                if (!matches(title_of(level.load, key), state.filter)) {
                    continue;
                }
                if (!header) {
                    header = true;
                    ImGui::Spacing();
                    ImGui::SeparatorText(section.name);
                }
                if (column > 0) {
                    ImGui::SameLine(0.0F, gap);
                }
                if (card(level, key, width, enabled)) {
                    clicked = &level;
                    clicked_copy = key;
                }
                // (round EDMAKE: an edited copy's menu - rename, duplicate, export, delete)
                if (key != 0U && enabled && ImGui::BeginPopupContextItem(("copy_menu##" + std::to_string(key)).c_str())) {
                    levels::card_menu(key, title_of(level.load, key));
                    ImGui::EndPopup();
                }
                column = (column + 1) % columns;
            }
        }
    }
    if (clicked != nullptr) {
        ask_open(clicked->load, clicked_copy);
    }
    if (levels.empty()) {
        gui::text_disabled("%s", "No levels yet");
    }
}

void filter_field(float width)
{
    ShellState& state = shell_state();
    std::string buffer = state.filter;
    buffer.resize(kFilterSize);
    ImGui::SetNextItemWidth(width);
    if (state.browser_focus) {
        ImGui::SetKeyboardFocusHere();
        state.browser_focus = false;
    }
    if (ImGui::InputTextWithHint("##filter", lang::tr("Filter levels"), buffer.data(), buffer.size())) {
        state.filter = buffer.substr(0, buffer.find('\0'));
    }
}

void recent_list(bool enabled)
{
    // (a copy: a pick below changes the list)
    const std::vector<ui::app::RecentLevel> recent(ui::app::recent_levels().begin(), ui::app::recent_levels().end());
    if (recent.empty()) {
        gui::text_disabled("%s", "No recent levels");
        return;
    }
    for (const ui::app::RecentLevel& level : recent) {
        if (find_level(level.load) == nullptr) {
            continue;
        }
        const std::string label = title_of(level.load, level.copy) + "##recent" + std::to_string(level.load) + "_" +
                                  std::to_string(level.copy);
        if (ImGui::Selectable(label.c_str(), false, enabled ? 0 : ImGuiSelectableFlags_Disabled)) {
            ask_open(level.load, level.copy);
        }
    }
}

// --- the pages ----------------------------------------------------------------------------------------------------

void menu_bar(bool ready)
{
    if (!ImGui::BeginMainMenuBar()) {
        return;
    }
    if (ImGui::BeginMenu(lang::tr("File"))) {
        if (ImGui::MenuItem(lang::tr("New Level..."), nullptr, false, ready)) {
            import::open_new_level();
        }
        if (ImGui::MenuItem(lang::tr("Import Level..."), nullptr, false, ready)) {
            import::open_window({});
        }
        if (ImGui::MenuItem(lang::tr("Import Model..."), nullptr, false, ready)) {
            import::open_model();
        }
        if (ImGui::BeginMenu(lang::tr("Recent"), ready)) {
            recent_list(ready);
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem(lang::tr("Exit"))) {
            ask(After::kQuit);
        }
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
}

void start_page(const ux3::Fonts& fonts)
{
    const ShellState& state = shell_state();
    const bool ready = state.phase == Phase::kStart;
    menu_bar(ready);
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, kPageColour);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kPagePadding * fonts.scale, kPagePadding * fonts.scale));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
                                   ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("##start_page", nullptr, flags)) {
        ImGui::PushFont(fonts.heading);
        ImGui::TextUnformatted(lang::tr("THUG2 Editor"));
        ImGui::PopFont();
        if (state.phase == Phase::kStarting) {
            gui::text_disabled("%s", "Starting...");
        } else if (!state.message.empty()) {
            gui::text_colored(ui_theme::kWarningColour, "%s", state.message.c_str());
        } else {
            gui::text_disabled("%s", "Open a level to edit");
        }
        ImGui::Spacing();
        ImGui::BeginDisabled(!ready);
        if (ImGui::Button(lang::tr("New Level..."))) {
            import::open_new_level();
        }
        ImGui::SameLine();
        if (ImGui::Button(lang::tr("Import Level..."))) {
            import::open_window({});
        }
        ImGui::EndDisabled();
        ImGui::Spacing();
        const float recent_width = kRecentWidth * fonts.scale;
        if (ImGui::BeginChild("##recent", ImVec2(recent_width, 0.0F))) {
            ImGui::SeparatorText("Recent");
            recent_list(ready);
        }
        ImGui::EndChild();
        ImGui::SameLine(0.0F, kPagePadding * fonts.scale);
        if (ImGui::BeginChild("##levels", ImVec2(0.0F, 0.0F))) {
            filter_field(recent_width);
            level_grid(fonts.scale, ready);
        }
        ImGui::EndChild();
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

// The level being opened, by its name in the level list (-edit's: as it was given when the list hasn't it).
std::string opening_title()
{
    const ShellState& state = shell_state();
    if (state.have_wanted) {
        return state.wanted.title;
    }
    const std::string name = begin_level::get_requested();
    if (name.empty()) {
        return layout::level_title();
    }
    const std::string load = lowered(name.substr(0, begin_level::kLoadPrefixLength)) == "load_" ? name : "Load_" + name;
    const layout::CatalogLevel* level = find_level(checksums::hash_from_text(load.c_str()));
    return level != nullptr ? level->title : name;
}

// The editor's look for the loading dialog the game draws while a level loads (engine/gfx/loading_dialog.h).
gfx::loading_dialog::Look editor_look(const ux3::Fonts& fonts)
{
    const ImGuiStyle& style = ImGui::GetStyle();
    gfx::loading_dialog::Look look;
    look.page = ImGui::ColorConvertFloat4ToU32(kPageColour);
    look.window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    look.border = ImGui::GetColorU32(ImGuiCol_Border);
    look.title_bar = ImGui::GetColorU32(ImGuiCol_TitleBgActive);
    look.text = ImGui::GetColorU32(ImGuiCol_Text);
    look.text_dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    look.frame = ImGui::GetColorU32(ImGuiCol_FrameBg);
    look.accent = ImGui::GetColorU32(ImGuiCol_CheckMark);
    look.warning = ImGui::ColorConvertFloat4ToU32(ui_theme::kWarningColour);
    look.ui_pixels = fonts.ui != nullptr ? fonts.ui->FontSize : ImGui::GetFontSize();
    look.heading_pixels = fonts.heading != nullptr ? fonts.heading->FontSize : ImGui::GetFontSize();
    look.width = kLoadingWidth * fonts.scale;
    look.padding_x = style.WindowPadding.x;
    look.padding_y = style.WindowPadding.y;
    look.frame_padding_x = style.FramePadding.x;
    look.frame_padding_y = style.FramePadding.y;
    look.spacing_y = style.ItemSpacing.y;
    look.rounding = style.FrameRounding;
    return look;
}

// The page over the editor closing, a level loading and the editor opening: the loading dialog, as the game draws it
// during the load itself (the same box in the same place).
void opening_page(const ux3::Fonts& fonts)
{
    const ShellState& state = shell_state();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos);
    ImGui::SetNextWindowSize(viewport->Size);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, kPageColour);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
                                   ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##opening_page", nullptr, flags)) {
        gfx::loading_dialog::BoxText text;
        text.caption = "Open Level";
        text.heading = "Loading " + opening_title() + "...";
        if (state.phase == Phase::kLeaving) {
            text.status = "Closing the editor";
            text.fraction = -static_cast<float>(ImGui::GetTime());
        } else if (state.open_begun) {
            text.status = "Opening the editor";
            text.fraction = 1.0F;
        } else {
            text.status = "Loading";
            text.fraction = -static_cast<float>(ImGui::GetTime());
        }
        gfx::loading_dialog::draw_box(ImGui::GetWindowDrawList(), editor_look(fonts),
                                      {.ui = fonts.ui, .heading = fonts.heading}, text,
                                      {.origin_x = viewport->Pos.x,
                                       .origin_y = viewport->Pos.y,
                                       .width = viewport->Size.x,
                                       .height = viewport->Size.y});
    }
    ImGui::End();
    ImGui::PopStyleColor();
}

// The front end's music kept quiet under the Start page (and under the boot and a load from it, until a level is up):
// paused while so, unpaused once (the level's own music then plays as ever).
void quiet_front_end_music()
{
    ShellState& state = shell_state();
    const bool front_end = state.phase == Phase::kStarting || state.phase == Phase::kStart ||
                           (state.phase == Phase::kOpening && render::current_level() == 0);
    if (front_end) {
        if (!audio::music_is_paused()) {
            audio::pause_music(1);
            if (audio::music_is_paused() && !state.music_logged) {
                state.music_logged = true;
                get_log("editor mode: the front end's music paused (again whenever its scripts unpause it)");
            }
        }
        state.music_held = true;
    } else if (state.music_held) {
        state.music_held = false;
        state.music_logged = false;
        audio::pause_music(0);
        get_log("editor mode: the music unpaused (a level is up)");
    }
}

// The editor is silent: no music and no sound effects except while playing with Preferences' Sound in Play on - the
// process's audio session muted (platform/mute_audio.h; the game's own volume settings left alone). Windows keeps a
// session's mute for the exe's next run: the exe clears it at start-up (app/main.cpp), so the game after the editor
// has its sound.
void quiet_audio()
{
    static bool applied = false;
    const bool playing = (shell_state().phase == Phase::kEditing && !level_editor::live_now() &&
                          perform::playing(layout::level_loads())) ||
                         two_players_up();
    const bool muted = !(playing && prefs::get_pull().play_sound_);
    if (muted != applied && sound::set_audio_session_muted(muted)) {
        applied = muted;
        get_log("editor mode: sound %s", muted ? "off" : "on (playing)");
    }
}

// The level the loading dialog names (engine/gfx/loading_dialog.h), when it changes.
void name_loading_level()
{
    ShellState& state = shell_state();
    const std::string title = state.phase == Phase::kEditing ? layout::level_title() : opening_title();
    if (title != state.loading_title) {
        state.loading_title = title;
        gfx::loading_dialog::set_title(title);
    }
}

void draw_page(const ux3::Fonts& fonts)
{
    ShellState& state = shell_state();
    ++state.frame;
    state.loads_this_frame = 0;
    gfx::loading_dialog::set_look(editor_look(fonts)); // (the box the game draws through a load looks as this one)
    if (state.phase == Phase::kStart || state.phase == Phase::kStarting) {
        start_page(fonts);
    } else {
        opening_page(fonts);
    }
    dialogs(fonts);
}

void open_level_window(const ux3::Fonts& fonts)
{
    ShellState& state = shell_state();
    if (!state.browser_open) {
        return;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + (viewport->WorkSize.x * kHalf),
                                   viewport->WorkPos.y + (viewport->WorkSize.y * kHalf)),
                            ImGuiCond_Appearing, ImVec2(kHalf, kHalf));
    ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x * kDialogPart, viewport->WorkSize.y * kDialogPart),
                             ImGuiCond_Appearing);
    if (ImGui::Begin("Open Level", &state.browser_open, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse)) {
        filter_field(kRecentWidth * fonts.scale);
        if (ImGui::BeginChild("##open_levels", ImVec2(0.0F, 0.0F))) {
            level_grid(fonts.scale, true);
        }
        ImGui::EndChild();
    }
    ImGui::End();
}

void unsaved_prompt(const ux3::Fonts& fonts)
{
    ShellState& state = shell_state();
    constexpr const char* kName = "Unsaved Changes";
    if (state.prompt) {
        state.prompt = false;
        ImGui::OpenPopup(kName);
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + (viewport->WorkSize.x * kHalf),
                                   viewport->WorkPos.y + (viewport->WorkSize.y * kHalf)),
                            ImGuiCond_Appearing, ImVec2(kHalf, kHalf));
    ImGui::SetNextWindowSize(ImVec2(kPromptWidth * fonts.scale, 0.0F));
    if (!ImGui::BeginPopupModal(kName, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        return;
    }
    const std::string level = layout::level_title();
    gui::text_wrapped("Save the changes to %s?", level.empty() ? "this level" : level.c_str());
    gui::text_disabled("%s", state.after == After::kQuit         ? "The editor closes."
                             : state.after == After::kTwoPlayers ? "Two players play the saved level."
                                                                 : "Another level opens.");
    if (!state.save_failure.empty()) {
        ImGui::Spacing();
        gui::text_wrapped("%s", state.save_failure.c_str());
    }
    ImGui::Spacing();
    const ImVec2 button(kButtonWidth * fonts.scale, 0.0F);
    After answered = After::kNone;
    bool cancelled = false;
    if (ImGui::Button(lang::tr("Save"), button)) {
        // (EDSAFE: only a save that worked goes on - a failed one keeps the question up with the reason)
        std::string said;
        if (internal::save_layout(&said)) {
            answered = state.after;
            state.save_failure.clear();
        } else {
            state.save_failure = said;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(lang::tr("Don't Save"), button)) {
        // (the changes thrown away: the autosave deleted and nothing unsaved left to write on the way out - it was
        // offered back on the next visit, as if the editor had crashed)
        std::string ignored;
        (void)layout::discard_autosave(&ignored);
        internal::unsaved_changes().unsaved_ = false;
        answered = state.after;
    }
    ImGui::SameLine();
    if (ImGui::Button(lang::tr("Cancel"), button) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        cancelled = true;
    }
    if (answered != After::kNone || cancelled) {
        ImGui::CloseCurrentPopup();
        state.after = After::kNone;
        state.save_failure.clear();
    }
    ImGui::EndPopup();
    if (answered != After::kNone) {
        carry_on(answered);
    }
}

// --- the automation channel ---------------------------------------------------------------------------------------

std::vector<std::string> words_of(const std::string& line)
{
    std::vector<std::string> words;
    std::size_t at = 0;
    while ((at = line.find_first_not_of(' ', at)) != std::string::npos) {
        const std::size_t end = line.find(' ', at);
        words.push_back(line.substr(at, end == std::string::npos ? std::string::npos : end - at));
        at = end;
    }
    return words;
}

void finish(const std::string& result)
{
    shell_state().waiting = Waiting::kNone;
    shell_state().result = result;
}

// The command waiting, checked once a frame.
void check_waiting()
{
    const ShellState& state = shell_state();
    switch (state.waiting) {
    case Waiting::kStart:
        if (state.phase == Phase::kStart) {
            finish("ok");
        }
        return;
    case Waiting::kEditor:
        if (level_editor::live_now()) {
            finish("ok");
        } else if (state.phase == Phase::kStart && !state.message.empty()) {
            finish("error: " + state.message);
        }
        return;
    case Waiting::kPlaying:
        if (perform::playing(layout::level_loads())) {
            finish("ok");
        }
        return;
    case Waiting::kTwoPlayers:
        if (two_players_up()) {
            finish("ok");
        } else if (state.phase == Phase::kStart && !state.message.empty()) {
            finish("error: " + state.message);
        }
        return;
    case Waiting::kImport: {
        std::string result;
        if (import::automation_done(&result)) {
            finish(result);
        }
        return;
    }
    case Waiting::kNone:
        return;
    }
}

// A skater in the game (the local one's alias).
bool game_has_skater()
{
    constexpr uint32_t kSkater = 0x5B8AB877; // Skater
    return objects::find_object(kSkater) != nullptr;
}

// (round EDMAKE3) Play > Two Players, once a frame: make_rules::two_player_step on what the game is doing.
void two_players_frame(modules::FrontEnd* front_end)
{
    ShellState& state = shell_state();
    const bool level_up = render::current_level() != 0 && game_has_skater();
    const bool split = level_up && layout::current_mode().players > 1;
    const bool menu_up = render::current_level() == 0 && game_ready(front_end);
    // (round EDMAKE4: `loaded` - the mode turns two-player before its level loads: on the editor's level, still up,
    // Two Players was taken as up before its level had loaded - make_rules::two_players_seen)
    make_rules::TwoPlayerNow now{.level_up = level_up,
                                 .split = split,
                                 .loaded = layout::level_loads() != state.loads_before,
                                 .menu_up = menu_up,
                                 .seen_split = state.seen_split,
                                 .back_asked = state.back_asked,
                                 .quit_sent = state.quit_sent,
                                 .frames = state.phase_frames};
    state.seen_split = state.seen_split || make_rules::two_players_seen(now);
    now.seen_split = state.seen_split;
    const make_rules::TwoPlayerStep step = make_rules::two_player_step(now);
    switch (step) {
    case make_rules::TwoPlayerStep::kWait:
        return;
    case make_rules::TwoPlayerStep::kSendQuit: {
        // (the game's own QUIT, as the pause menu's yes runs it: goals put away, the server left and started again
        // with one player, then the main menu - gamemenu.qb's level_select_change_level_quit)
        state.quit_sent = true;
        if (!is_script("level_select_change_level_quit")) {
            show_start("Two players can't be left here - no quit script");
            return;
        }
        get_log("editor mode: two players over - the game's quit to the main menu, then the editor again");
        gsl::owner<script::Struct*> params = script::new_struct();
        params->put_name_key(checksums::Name{checksums::hash_from_text("level")}, checksums::hash_from_text("Load_MainMenu"));
        script::spawn_script(checksums::hash_from_text("level_select_change_level_quit"), params);
        params->get_clear();
        script::delete_struct(params);
        return;
    }
    case make_rules::TwoPlayerStep::kOpenEditor: {
        Wanted back = state.wanted;
        back.players = 1;
        get_log("editor mode: back from two players - %s opens in the editor", back.title.c_str());
        state.wanted = back;
        state.have_wanted = true;
        start_load();
        return;
    }
    case make_rules::TwoPlayerStep::kGiveUp:
        show_start("Two players didn't start in " + state.wanted.title);
        return;
    }
}

} // namespace

bool two_players_up()
{
    const ShellState& state = shell_state();
    return on() && state.phase == Phase::kTwoPlayers && state.seen_split && !state.quit_sent &&
           render::current_level() != 0 && game_has_skater();
}

void stop_two_players()
{
    if (two_players_up()) {
        shell_state().back_asked = true;
    }
}

void play_two_players()
{
    if (!on() || !level_editor::live_now()) {
        return;
    }
    const uint32_t load = layout::loaded_level();
    if (load == 0U) {
        return;
    }
    const uint32_t copy = layout::editing_copy() ? layout::copy_key() : 0U;
    shell_state().wanted = {.load = load, .copy = copy, .title = layout::level_title(), .players = 2};
    ask(After::kTwoPlayers);
}

bool on() { return sys::editor_mode::on(); }

void tick_frame(modules::FrontEnd* front_end)
{
    if (!on()) {
        return;
    }
    ShellState& state = shell_state();
    ++state.phase_frames;
    switch (state.phase) {
    case Phase::kStarting:
        if (*begin_level::get_requested() != '\0') {
            // (-edit <level>: start level loads it and the editor opens there - level_editor_open.h)
            state.phase = Phase::kOpening;
            state.phase_frames = 0;
            state.own_open = false;
        } else if (game_ready(front_end)) {
            show_start({});
            get_log("editor mode: the Start page is up");
        }
        break;
    case Phase::kStart:
        break;
    case Phase::kLeaving: {
        const bool paused = (front_end != nullptr) && front_end->is_paused();
        if (level_editor::live_now() || !paused) {
            if (state.phase_frames > kLeaveMostFrames) {
                show_start("Couldn't leave this level, so " + state.wanted.title + " wasn't opened");
            }
            break;
        }
        if (state.phase_frames > kLeaveSettleFrames) {
            start_load();
        }
        break;
    }
    case Phase::kOpening:
        if (level_editor::live_now()) {
            state.phase = Phase::kEditing;
            state.have_wanted = false;
            ui::app::note_recent({.load = layout::loaded_level(), .copy = layout::editing_copy() ? layout::copy_key() : 0U});
            break;
        }
        if (state.own_open && !state.open_begun && layout::level_loads() != state.loads_before) {
            state.open_begun = true;
            open_in_level::begin(state.wanted.title);
        }
        if (state.own_open && state.open_begun) {
            open_in_level::tick_frame(front_end);
        }
        {
            // (-edit's start: the editor's steps begun by start level - level_editor_open.h)
            if (!state.own_open && !state.open_begun && open_in_level::pending()) {
                state.open_begun = true;
            }
            // Given up: the editor's steps over in the level without the editor (a refusal - logged); -edit's level
            // never loading (an unknown level: start level has had the main menu up long enough to have asked).
            const std::string title = state.have_wanted ? state.wanted.title : std::string(begin_level::get_requested());
            const bool up = render::current_level() != 0;
            const bool steps_over = state.open_begun && !open_in_level::pending() && up;
            state.failed_frames = steps_over ? state.failed_frames + 1 : 0;
            const bool never_asked = !state.own_open && !state.open_begun && !up && game_ready(front_end) &&
                                     state.settle_frames > kFrontEndSettleFrames + kNeverLoadedFrames;
            const std::string& why = open_in_level::failure();
            if (state.failed_frames > kGiveUpFrames) {
                state.failed_frames = 0;
                show_start(title + " didn't open in the editor" + (why.empty() ? std::string() : " - " + why));
            } else if (never_asked) {
                show_start("Couldn't open " + title + " - no level by that name");
            } else if (state.phase_frames > kOpenMostFrames) {
                show_start(title + " took too long to load");
            }
        }
        break;
    case Phase::kEditing:
        if (!level_editor::live_now() && !perform::playing(layout::level_loads())) {
            // (play from here's few frames between the editor and play aside: left some other way - the Start page)
            if (state.phase_frames > kFrontEndSettleFrames) {
                show_start({});
            }
        } else {
            state.phase_frames = 0;
        }
        if (state.quit_after_stop && level_editor::live_now()) {
            state.quit_after_stop = false;
            ask(After::kQuit);
        }
        break;
    case Phase::kTwoPlayers:
        two_players_frame(front_end);
        break;
    }
    quiet_front_end_music();
    quiet_audio();
    name_loading_level();
    check_waiting();
}

bool draw_frame()
{
    if (!on()) {
        return false;
    }
    ui::shell_frame(&draw_page);
    return true;
}

void dialogs(const ux3::Fonts& fonts)
{
    levels::dialogs(fonts); // (Save As, Rename, Share - level_editor_levels.h: the editor's too, outside the editor mode)
    if (!on()) {
        return;
    }
    open_level_window(fonts);
    import::window(fonts);
    unsaved_prompt(fonts);
    log_panel::draw(fonts); // (the Log window and the error dialogs - level_editor_log_panel.h)
}

void file_menu_top()
{
    if (!on()) {
        return;
    }
    if (ImGui::MenuItem(lang::tr("Open Level..."))) {
        shell_state().browser_open = true;
        shell_state().browser_focus = true;
        shell_state().catalog_made = false;
    }
    if (ImGui::MenuItem(lang::tr("New Level..."))) {
        import::open_new_level();
    }
    if (ImGui::MenuItem(lang::tr("Import Level..."))) {
        import::open_window({});
    }
    if (ImGui::MenuItem(lang::tr("Import Model..."))) {
        import::open_model();
    }
    if (ImGui::BeginMenu(lang::tr("Recent"))) {
        recent_list(true);
        ImGui::EndMenu();
    }
    ImGui::Separator();
}

void file_menu_bottom()
{
    if (!on()) {
        return;
    }
    ImGui::Separator();
    if (ImGui::MenuItem(lang::tr("Exit"))) {
        ask(After::kQuit);
    }
}

void play_file_menu()
{
    if (ImGui::MenuItem(lang::tr("Exit"))) {
        ask(After::kQuit);
    }
}

void play_menu_top()
{
    if (!on()) {
        return;
    }
    if (ImGui::MenuItem(lang::tr("Play"))) {
        play_test::play_from_start();
    }
    if (ImGui::MenuItem(lang::tr("Two Players"))) {
        play_two_players();
    }
    // (round EDMAKE3: the skater, as the pause menu's skater select chooses it - level_editor_play.h)
    const char* refused = perform::skater_refusal();
    if (ImGui::BeginMenu(lang::tr("Skater"), refused == nullptr)) {
        for (const perform::SkaterChoice& choice : perform::skater_choices()) {
            if (ImGui::MenuItem(choice.title.c_str(), nullptr, choice.current) && !choice.current) {
                std::string why;
                if (!perform::choose_skater(choice.name, &why)) {
                    get_log("level editor: skater not changed - %s", why.c_str());
                }
            }
        }
        ImGui::EndMenu();
    }
    if (refused != nullptr && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        gui::tooltip("%s", refused);
    }
}

bool blocks_game_input()
{
    if (!on()) {
        return false;
    }
    // (playing: the Scene panel's focus decides - level_editor_ui_app.h; Play > Two Players too)
    return level_editor::live_now() || !(perform::playing(layout::level_loads()) || two_players_up());
}

bool holds_quit()
{
    if (!on()) {
        return false;
    }
    ask(After::kQuit);
    return true;
}

bool take_leave_request()
{
    const bool asked = shell_state().leave_asked;
    shell_state().leave_asked = false;
    return asked;
}

void levels_changed()
{
    shell_state().catalog_made = false;
    // (a card picture taken again keeps its file's name: the PNG pictures read again)
    std::erase_if(shell_state().pictures, [](const auto& entry) {
        if (!entry.first.ends_with(".png")) {
            return false;
        }
        if (entry.second.picture.texture != 0U) {
            ui_backend::release_texture(entry.second.picture.texture);
        }
        return true;
    });
}

void open_imported(const std::string& load)
{
    if (!on() || shell_state().phase == Phase::kStarting || shell_state().phase == Phase::kOpening ||
        shell_state().phase == Phase::kLeaving) {
        return;
    }
    ask_open(checksums::hash_from_text(load.c_str()), 0U);
}

void open_copy(uint32_t load, uint32_t copy)
{
    shell_state().catalog_made = false; // (a copy just made: on the Start page too)
    if (!on() || shell_state().phase == Phase::kStarting || shell_state().phase == Phase::kOpening ||
        shell_state().phase == Phase::kLeaving) {
        return;
    }
    ask_open(load, copy);
}

namespace {

// `fe editor preset <which>`: the Triggers window's presets where the view looks (booster, teleport, twowaygap -
// level_editor_triggers.h).
std::string preset_command(const std::string& which)
{
    if (which == "booster") {
        triggers::get_queue([] { triggers::add_booster(false); });
    } else if (which == "teleport") {
        triggers::get_queue([] { triggers::add_teleport_pair(); });
    } else if (which == "twowaygap") {
        triggers::get_queue([] { triggers::add_two_way_gap(); });
    } else {
        return "error: preset booster|teleport|twowaygap";
    }
    return "ok " + which;
}

// `fe editor save`: as Ctrl+S - saved, the editor has no unsaved changes (no autosave written on leaving).
std::string save_command()
{
    std::string message;
    const bool saved = internal::save_layout(&message);
    return saved ? "ok " + message : "error: " + message;
}

// `fe editor actions [text]`: the registry's actions (those whose id or name hold `text`), a line each in the log -
// id, name, category, keys, whether it can run now and its check; the result their count.
std::string actions_command(const std::string& text)
{
    const auto lower = [](std::string word) {
        std::ranges::transform(word, word.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return word;
    };
    const std::string wanted = lower(text);
    int listed = 0;
    for (int index = 0; index < static_cast<int>(actions::get_all().size()); ++index) {
        const actions::ActStep* action = actions::get_pull(index);
        if (!wanted.empty() && lower(action->id).find(wanted) == std::string::npos &&
            lower(action->name).find(wanted) == std::string::npos) {
            continue;
        }
        const int checked = actions::get_checked(index);
        get_log("level editor: action %s | %s | %s | %s |%s%s", action->id.c_str(), action->name.c_str(),
                action->category.c_str(), actions::get_keys_text(index).c_str(),
                actions::is_switched_on(index) ? " enabled" : " disabled",
                checked < 0 ? "" : (checked == 1 ? " on" : " off"));
        ++listed;
    }
    return "ok " + std::to_string(listed) + " actions (in the log)";
}

// `fe editor action <id>`: the action run as its menu item runs it (actions::get_run: its `run`, else its key's press
// next frame); refused when it can't run now.
std::string action_command(const std::string& id)
{
    const int index = actions::get_find(id);
    if (index < 0) {
        return "error: no action " + id;
    }
    if (!actions::is_switched_on(index)) {
        return "refused: " + id + " can't run now";
    }
    actions::get_run(index);
    get_log("level editor: automation ran action %s", id.c_str());
    return "ok " + id;
}

// `fe editor state`: the selection, the undo steps, unsaved changes and the camera, on one line.
std::string state_command()
{
    const internal::UndoSteps& steps = internal::undo_steps();
    const internal::FlyCamera& camera = internal::fly_camera();
    std::array<char, 128> where{};
    std::snprintf(where.data(), where.size(), "camera %.0f %.0f %.0f yaw %.2f pitch %.2f", camera.pos_.x, camera.pos_.y,
                  camera.pos_.z, camera.yaw_, camera.pitch_);
    static constexpr auto kKinds = std::to_array<const char*>({"none", "objects", "scenery", "node", "wall"});
    const edit::Selected selected = edit::get_selection();
    const SelectionIds all = current_selection(); // (F4: every kind selected together)
    return "ok selection: " + std::string(core::at(kKinds, static_cast<std::size_t>(selected.kind))) + " " +
           std::to_string(selected.ids.size()) + " [objects " + std::to_string(all.objects.size()) + " scenery " +
           std::to_string(all.sectors.size()) + " nodes " + std::to_string(all.nodes.size()) + "] (" +
           internal::describe_selection() + "); undo " + std::to_string(steps.undo_.size()) + " redo " + std::to_string(steps.redo_.size()) +
           "; unsaved " + (internal::unsaved_changes().unsaved_ ? "yes" : "no") + "; changes " +
           std::to_string(internal::unsaved_steps()) + " moved " + std::to_string(scenery::get_moved_count()) +
           " (as the status bar); " + where.data();
}

// `fe editor camera <x> <y> <z> <yaw> <pitch>`: the editor's camera put there (yaw / pitch in radians, as `state` gives
// them) - a test's views made again.
std::string camera_command(const std::vector<std::string>& words)
{
    if (words.size() < 7) {
        return "error: camera <x> <y> <z> <yaw> <pitch>";
    }
    std::array<float, 5> values{};
    for (std::size_t i = 0; i < values.size(); ++i) {
        char* end = nullptr;
        core::at(values, i) = std::strtof(words.at(i + 2).c_str(), &end);
        if (end == words.at(i + 2).c_str()) {
            return "error: camera <x> <y> <z> <yaw> <pitch>";
        }
    }
    internal::FlyCamera& camera = internal::fly_camera();
    camera.pos_ = {.x = core::at(values, 0), .y = core::at(values, 1), .z = core::at(values, 2)};
    camera.yaw_ = core::at(values, 3);
    camera.pitch_ = core::at(values, 4);
    camera.free_camera_ = true; // (flown off the selection: it no longer holds the camera round it)
    return "ok";
}

// The verbs answered at once while a level is open in the editor (`words` from "editor"). False: not one of them.
bool live_answer(const std::vector<std::string>& words, std::string* result)
{
    const std::string verb = words.size() > 1 ? words.at(1) : std::string();
    const std::vector<std::string> rest(words.begin() + 1, words.end()); // (words.front() is "editor")
    if (verb == "prop" && words.size() > 3) {
        // (the Content Browser's Place at Cursor for another level's piece: cut out first if need be - its log line
        // "placed prop pack" says when it is in)
        *result = content::automation_place(words.at(2), words.at(3));
    } else if (verb == "drag") {
        // (the Content Browser's drag into the Scene - its preview, the drop, Esc - without the mouse)
        *result = content::automation_drag(rest);
    } else if (verb == "split" || verb == "pick") {
        *result = split_view::automation(words); // (the split view - level_editor_split.h)
    } else if (verb == "preset" && words.size() > 2) {
        *result = preset_command(words.at(2));
    } else if (verb == "pattern") {
        *result = patterns::automation(rest); // (round EDMAKE: array, radial, mirror - level_editor_patterns.h)
    } else if (verb == "level") {
        // (round EDMAKE: copies, Save As, rename, duplicate, delete, export, import - level_editor_levels.h)
        *result = levels::automation(rest);
    } else if (verb == "prefab") {
        // (prefabs - level_editor_prefabs.h: list, create <name> [sectors= objects= nodes=], place <name> [x,y,z])
        *result = prefabs::automation(rest);
    } else if (verb == "units" && words.size() > 2) {
        // (what a click on a sector selects - its units, rails, the old inference: level_editor_scenery.h; the sector by
        // its name or as 8 hex digits)
        const std::string& which = words.at(2);
        const bool hex = which.size() == kHexChecksumDigits &&
                         std::ranges::all_of(which, [](char letter) { return std::isxdigit(static_cast<unsigned char>(letter)) != 0; });
        const uint32_t sector = hex ? static_cast<uint32_t>(std::strtoul(which.c_str(), nullptr, kHexBase))
                                    : checksums::hash_from_text(which.c_str());
        *result = "ok " + scenery::describe_units(sector);
        get_log("level editor: units of %s - %s", which.c_str(), result->c_str());
    } else if (verb == "save") {
        *result = save_command();
    } else if (verb == "actions") {
        *result = actions_command(words.size() > 2 ? words.at(2) : std::string());
    } else if (verb == "action" && words.size() > 2) {
        *result = action_command(words.at(2));
    } else if (verb == "state") {
        *result = state_command();
    } else if (verb == "check") {
        *result = checks::automation(rest); // (the Problems checker, a node selected - level_editor_checks.h)
    } else if (verb == "script") {
        *result = script_file::automation(rest); // (EDSCRIPT: the script file, its blocks - level_editor_script.h)
    } else if (verb == "set") {
        *result = sets::automation(rest); // (EDSETS: sets and the goals that own them - level_editor_sets.h)
    } else if (verb == "node") {
        *result = names::automation(rest); // (EDSETS: a node renamed - level_editor_names.h)
    } else if (verb == "select" || verb == "layer" || verb == "parent") {
        *result = organize::automation(rest); // (EDSETS2: mixed selections, layers, parents - level_editor_organize.h)
    } else if (verb == "surface") {
        *result = surfaces::automation(rest); // (EDCONTENT: terrain, materials, co-ordinates, colours - level_editor_surfaces.h)
    } else if (verb == "make") {
        *result = library::automation(rest); // (EDCONTENT: new things from the game's definitions - level_editor_library.h)
    } else if (verb == "camera") {
        *result = camera_command(words);
    } else {
        return false;
    }
    return true;
}

} // namespace

bool screen_command(const std::string& line, bool* done, std::string* result)
{
    std::vector<std::string> words = words_of(line);
    if (words.empty() || words.front() != "editor") {
        return false;
    }
    // (a last number: the automation channel's timeout)
    bool timeout_given = false;
    if (words.size() > 2 && std::ranges::all_of(words.back(), [](char character) { return std::isdigit(static_cast<unsigned char>(character)) != 0; })) {
        words.pop_back();
        timeout_given = true;
    }
    ShellState& state = shell_state();
    *done = true;
    if (words.size() > 1 && words.at(1) == "set" && !level_editor::live_now()) {
        // (EDSETS: a set's members as the game has them now in a level that plays an edited copy - in the editor mode
        // or a game's own; only reading verbs and `run` there - level_editor_sets.h)
        *result = sets::automation(std::vector<std::string>(words.begin() + 1, words.end()));
        return true;
    }
    if (words.size() > 1 && words.at(1) == "script" && !level_editor::live_now()) {
        // (EDSCRIPT: the script file while the edited copy plays - its status, a reload, a script run)
        *result = script_file::automation(std::vector<std::string>(words.begin() + 1, words.end()));
        return true;
    }
    if (!on()) {
        *result = "refused: not the editor mode";
        return true;
    }
    const std::string verb = words.size() > 1 ? words.at(1) : std::string();
    state.result.clear();
    if (verb == "dialog") {
        // (round EDUI: the error dialog showing - level_editor_log_panel.h - and the Start page's message; `dialog ok`
        // answers it as its OK)
        if (words.size() > 2 && words.at(2) == "ok") {
            log_panel::dismiss();
        }
        const std::string showing = log_panel::showing();
        *result = "ok " + (showing.empty() ? std::string("none") : showing) + " (" + std::to_string(log_panel::waiting()) +
                  " waiting); page: " + (state.message.empty() ? std::string("-") : state.message);
        get_log("editor mode: dialog - %s", result->c_str());
        return true;
    }
    if (verb == "start") {
        state.waiting = Waiting::kStart;
    } else if (verb == "open" && words.size() > 2) {
        std::string name = words.at(2);
        if (lowered(name.substr(0, begin_level::kLoadPrefixLength)) != "load_") {
            name = "Load_" + name;
        }
        // ([edited]: the level's first copy; [copy <key, hex>]: that copy - round EDMAKE)
        uint32_t copy = 0;
        if (words.size() > 3 && words.at(3) == "edited") {
            copy = 1U;
        } else if (words.size() > 4 && words.at(3) == "copy") {
            copy = static_cast<uint32_t>(std::strtoul(words.at(4).c_str(), nullptr, 16));
        }
        if (state.phase == Phase::kStarting || state.phase == Phase::kOpening || state.phase == Phase::kLeaving ||
            import::busy()) {
            *result = "refused: busy";
            return true;
        }
        const uint32_t load = checksums::hash_from_text(name.c_str());
        const layout::CatalogLevel* known = find_level(load);
        if (known != nullptr) {
            copy = copy_of(*known, copy);
        }
        open_level({.load = load, .copy = copy, .title = known != nullptr ? title_of(load, copy) : name});
        state.waiting = Waiting::kEditor;
    } else if (verb == "import" && words.size() > 2) {
        // (the folder: the rest of the line - it may hold spaces)
        const std::size_t at = line.find("import");
        std::string folder = line.substr(line.find_first_not_of(' ', at + std::string_view("import").size()));
        while (!folder.empty() && folder.back() == ' ') {
            folder.pop_back();
        }
        if (timeout_given) {
            folder.erase(folder.rfind(' '));
        }
        import::automation_list(folder);
        state.waiting = Waiting::kImport;
    } else if (verb == "newlevel" && words.size() > 2) {
        // (round EDMAKE3: File > New Level - the name the rest of the line)
        // (round EDMAKE4: the timeout's number is off `words` already - taking one more word away cut the name's last)
        import::automation_new_level(make_rules::words_from(words, 2));
        state.waiting = Waiting::kImport;
    } else if ((verb == "newfrom" || verb == "importmodel") && words.size() > 2) {
        // (round EDIMPORT: New Level from a park or a model; a model's parts as pieces - the file the rest of the line)
        if (verb == "newfrom") {
            import::automation_park_level(make_rules::words_from(words, 2));
        } else {
            import::automation_model_props(make_rules::words_from(words, 2));
        }
        state.waiting = Waiting::kImport;
    } else if (verb == "importrun" && words.size() > 2) {
        import::automation_import(std::vector<std::string>(words.begin() + 2, words.end()));
        state.waiting = Waiting::kImport;
    } else if (level_editor::live_now() && live_answer(words, result)) {
        return true;
    } else if ((verb == "play" || verb == "playhere") && level_editor::live_now()) {
        if (verb == "play") {
            play_test::play_from_start();
        } else {
            perform::get_request();
        }
        state.waiting = Waiting::kPlaying;
    } else if (verb == "skater" && words.size() > 2 && level_editor::live_now()) {
        // (round EDMAKE3: Play > Skater by its name in master_skater_list - "fe editor skater hawk")
        std::string why;
        *result = perform::choose_skater(checksums::hash_from_text(core::at(words, 2).c_str()), &why) ? "ok" : "refused: " + why;
        return true;
    } else if (verb == "twoplayers" && level_editor::live_now()) {
        play_two_players();
        state.waiting = Waiting::kTwoPlayers;
    } else if (verb == "stop" && two_players_up()) {
        stop_two_players();
        state.waiting = Waiting::kEditor;
    } else if (verb == "stop" && perform::playing(layout::level_loads())) {
        perform::ask_return();
        state.waiting = Waiting::kEditor;
    } else if (verb == "exit") {
        if (unsaved() || import::busy()) {
            *result = import::busy() ? "refused: importing" : "refused: unsaved changes";
            return true;
        }
        *result = "ok";
        quit_now();
        return true;
    } else {
        *result = "error: fe editor start | dialog [ok] | open <level> [edited | copy <key>] | play | playhere | twoplayers | skater <name> | stop | exit | import <folder> | newlevel <name> | newfrom <park or model> | importmodel <model> | "
                  "importrun <level>... | prop <level> <piece> | drag ... | save | split <layout> | pick <view> <x> <y> | "
                  "actions [text] | action <id> | state | camera <x> <y> <z> <yaw> <pitch>";
        return true;
    }
    check_waiting();
    *done = state.waiting == Waiting::kNone;
    if (*done) {
        result->swap(state.result);
    }
    return true;
}

bool screen_result(std::string* result)
{
    ShellState& state = shell_state();
    if (state.waiting == Waiting::kNone && state.result.empty()) {
        return false;
    }
    result->clear();
    if (state.waiting == Waiting::kNone) {
        result->swap(state.result); // (read once)
    }
    return true;
}

void screen_cancel() { shell_state().waiting = Waiting::kNone; }

bool screen_status(std::string* status)
{
    if (!on()) {
        return false;
    }
    static constexpr auto kPhases = std::to_array<std::string_view>({"starting", "start page", "leaving", "opening", "editing", "two players"});
    *status = "editor mode: " + std::string(core::at(kPhases, static_cast<std::size_t>(shell_state().phase))) +
              "; import: " + import::phase_name();
    return true;
}

} // namespace frontend::level_editor::shell
