// NOT ORIGINAL - making and sharing levels: the UI (ours; see level_editor_levels.h) - ImGui.

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <imgui.h>

#include "base/core/no_destroy.h"
#include "editor/level_editor_gui_text.h"
#include "editor/level_editor_lang.h"
#include "editor/level_editor.h"
#include "editor/level_editor_camera.h"
#include "editor/level_editor_layout.h"
#include "editor/level_editor_level_props.h"
#include "editor/level_editor_make_rules.h"
#include "editor/level_editor_ui.h"
#include "engine/ui/ui_backend.h"
#include "editor/level_editor_levels.h"
#include "editor/level_editor_log_panel.h"
#include "editor/level_editor_patterns.h"
#include "editor/level_editor_shell.h"
#include "editor/level_editor_ui_theme.h"
#include "editor/level_editor_ux3.h"
#include "editor/level_editor_hud.h"

namespace frontend::level_editor::levels {
namespace {

constexpr std::size_t kNameBuffer = 64;
constexpr float kShareWidth = 420.0F;
constexpr float kListHeight = 180.0F;

constexpr std::size_t kAuthorBuffer = 48;
constexpr std::size_t kDescriptionBuffer = 256;
constexpr float kCardWidth = 380.0F;
constexpr float kPreviewWidth = 240.0F;
constexpr float kPreviewAspect = 0.5625F;
constexpr int kPreviewPixels = 480; // (a card picture shrunk to about as wide)
constexpr float kDescriptionLines = 4.0F;

struct LevelsUi {
    bool card_open = false;
    std::array<char, kNameBuffer> card_name{};
    std::array<char, kAuthorBuffer> card_author{};
    std::array<char, kDescriptionBuffer> card_description{};
    bool card_typing = false; // (a field active: its buffer not refreshed from the level's)
    std::string preview_name;
    ui_backend::Picture preview{};
    int card_camera = 1; // (round EDMAKE2: the bookmark Take Picture uses)
    bool ask_save_as = false;
    bool ask_rename = false;
    bool share_open = false;
    uint32_t rename_key = 0;
    std::array<char, kNameBuffer> name{};
    std::string message; // (the Share window's last result)
    uint32_t imported_key = 0;
    uint32_t imported_load = 0;
};

LevelsUi& levels_ui()
{
    static core::NoDestroy<LevelsUi> state;
    return state.get();
}

void put_name(const std::string& name)
{
    LevelsUi& ui = levels_ui();
    ui.name.fill('\0');
    name.copy(ui.name.data(), ui.name.size() - 1);
}

// A name asked in a modal: true when OK was pressed (or Enter).
bool name_modal(const char* title, const char* ok, bool* asked)
{
    if (*asked) {
        ImGui::OpenPopup(lang::tr(title));
        *asked = false;
    }
    bool done = false;
    if (ImGui::BeginPopupModal(lang::tr(title), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
        }
        LevelsUi& ui = levels_ui();
        const bool enter = ImGui::InputTextWithHint("##name", lang::tr("Level name"), ui.name.data(), ui.name.size(),
                                                    ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button(lang::tr(ok)) || enter) {
            done = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(lang::tr("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    return done;
}

void say(bool ok, const std::string& title, const std::string& message)
{
    if (ok) {
        hud::get_message(message, hud::kShortMessageSeconds);
    } else {
        log_panel::error(title, message);
    }
}

void share_window(const ux3::Fonts& fonts)
{
    LevelsUi& ui = levels_ui();
    if (!ui.share_open) {
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(kShareWidth * fonts.scale, 0.0F), ImGuiCond_Appearing);
    if (!ImGui::Begin(lang::tr("Share Level"), &ui.share_open, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }
    const uint32_t key = layout::copy_key();
    const bool editing = key != 0U && layout::editing_copy();
    if (ImGui::Button(lang::tr("Export This Level")) && editing) {
        std::string path;
        export_copy(key, &path, &ui.message);
    }
    if (!editing) {
        ImGui::SameLine();
        gui::text_disabled("%s", "Open an edited level to export it");
    }
    ImGui::Spacing();
    ImGui::SeparatorText(lang::tr("Shared Levels"));
    const std::vector<std::string> files = shared_files();
    if (ImGui::BeginChild("##shared", ImVec2(0.0F, kListHeight * fonts.scale), ImGuiChildFlags_Borders)) {
        if (files.empty()) {
            gui::text_disabled("%s", "No shared levels yet - put .thug2level files in thug2-decomp-shared");
        }
        for (const std::string& file : files) {
            ImGui::PushID(file.c_str());
            if (ImGui::SmallButton(lang::tr("Import"))) {
                ui.imported_key = 0;
                if (import_file(shared_folder() + "\\" + file, &ui.imported_key, &ui.imported_load, &ui.message)) {
                    shell::levels_changed();
                }
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(file.c_str());
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    if (!ui.message.empty()) {
        gui::text_wrapped("%s", ui.message.c_str());
    }
    if (ui.imported_key != 0U && shell::on() && ImGui::Button(lang::tr("Open Imported Level"))) {
        shell::open_copy(ui.imported_load, ui.imported_key);
        ui.share_open = false;
    }
    ImGui::End();
}

// A text into a fixed buffer.
template <std::size_t N>
void put_text(std::array<char, N>* buffer, const std::string& text)
{
    buffer->fill('\0');
    text.copy(buffer->data(), buffer->size() - 1);
}

// The level's properties changed as the Level panel changes them: one undo step a field let go.
void send_card(const level_props::Props& props)
{
    ui::Request request{.kind = ui::Request::Kind::kLevelProps};
    request.props = props;
    ui::push_request(request);
    ui::push_request(ui::Request{.kind = ui::Request::Kind::kLevelPropsDone});
}

// A combo of names ("" the level's own); true when one was chosen.
bool name_combo(const char* label, const std::vector<std::string>& names, std::string* chosen)
{
    bool changed = false;
    if (ImGui::BeginCombo(label, chosen->empty() ? lang::tr("Level's own") : chosen->c_str())) {
        if (ImGui::Selectable(lang::tr("Level's own"), chosen->empty())) {
            chosen->clear();
            changed = true;
        }
        for (const std::string& name : names) {
            if (ImGui::Selectable(name.c_str(), name == *chosen)) {
                *chosen = name;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

// The level card (File > Level Card...): name, author, description, loading picture, background sound - the edited
// copy's level properties (level_editor_level_props.h), saved with the level and carried in a shared level.
void card_window(const ux3::Fonts& fonts)
{
    LevelsUi& ui = levels_ui();
    if (!ui.card_open) {
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(kCardWidth * fonts.scale, 0.0F), ImGuiCond_Appearing);
    if (!ImGui::Begin(lang::tr("Level Card"), &ui.card_open, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }
    if (!live_now() || !layout::editing_copy()) {
        gui::text_disabled("%s", "Open an edited level in the editor");
        ImGui::End();
        return;
    }
    level_props::Props props = level_props::at_hand();
    if (!ui.card_typing) {
        put_text(&ui.card_name, props.name);
        put_text(&ui.card_author, props.author);
        put_text(&ui.card_description, props.description);
    }
    bool active = false;
    ImGui::InputTextWithHint(lang::tr("Name"), layout::level_title().c_str(), ui.card_name.data(), ui.card_name.size());
    active = active || ImGui::IsItemActive();
    const bool name_done = ImGui::IsItemDeactivatedAfterEdit();
    ImGui::InputText(lang::tr("Author"), ui.card_author.data(), ui.card_author.size());
    active = active || ImGui::IsItemActive();
    const bool author_done = ImGui::IsItemDeactivatedAfterEdit();
    ImGui::InputTextMultiline(lang::tr("About"), ui.card_description.data(), ui.card_description.size(),
                              ImVec2(0.0F, ImGui::GetTextLineHeight() * kDescriptionLines));
    active = active || ImGui::IsItemActive();
    const bool description_done = ImGui::IsItemDeactivatedAfterEdit();
    ui.card_typing = active;
    if (name_done || author_done || description_done) {
        props.name = make_rules::tidy_name(ui.card_name.data());
        props.author = make_rules::tidy_name(ui.card_author.data()).substr(0, level_props::kMaxAuthorLength);
        std::string description = ui.card_description.data();
        std::ranges::replace(description, '\n', ' ');
        props.description = description.substr(0, level_props::kMaxDescriptionLength);
        send_card(props);
    }
    if (name_combo(lang::tr("Loading Picture"), level_props::loading_pictures(), &props.loading)) {
        send_card(props);
    }
    if (name_combo(lang::tr("Background Sound"), level_props::background_sounds(), &props.music)) {
        send_card(props);
    }
    // (round EDMAKE2: the card's own picture, from a camera bookmark - take_card_picture)
    {
        const std::string label = std::string(lang::tr("Camera")) + " " + std::to_string(ui.card_camera);
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0F);
        if (ImGui::BeginCombo(lang::tr("Card Picture"), label.c_str())) {
            for (int i = 1; i <= view_cam::kBookmarks; ++i) {
                view_cam::Pose pose{};
                const bool set = view_cam::bookmark_pose(i - 1, &pose);
                const std::string item = std::string(lang::tr("Camera")) + " " + std::to_string(i);
                if (ImGui::Selectable(item.c_str(), i == ui.card_camera, set ? 0 : ImGuiSelectableFlags_Disabled)) {
                    ui.card_camera = i;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        const bool busy = card_picture_busy();
        ImGui::BeginDisabled(busy);
        if (ImGui::Button(lang::tr("Take Picture"))) {
            std::string message;
            say(take_card_picture(ui.card_camera, &message), "Couldn't take the picture", message);
        }
        ImGui::EndDisabled();
    }
    // (the picture chosen, as the Start page shows it: the card's own when it has one)
    const uint32_t key = layout::copy_key();
    const bool own = layout::has_card_picture(key);
    const std::string preview_name =
        own ? layout::card_picture_path(key) + "#" + std::to_string(card_picture_generation()) : props.loading;
    if (ui.preview_name != preview_name) {
        if (ui.preview.texture != 0U) {
            ui_backend::release_texture(ui.preview.texture);
        }
        ui.preview_name = preview_name;
        ui.preview = own                     ? ui_backend::load_png(layout::card_picture_path(key), kPreviewPixels)
                     : props.loading.empty() ? ui_backend::Picture{}
                                             : ui_backend::load_picture(props.loading, 2);
    }
    if (ui.preview.texture != 0U) {
        const float width = kPreviewWidth * fonts.scale;
        ImGui::Image(static_cast<ImTextureID>(ui.preview.texture), ImVec2(width, width * kPreviewAspect),
                     ImVec2(0.0F, ui.preview.bottom_up ? 1.0F : 0.0F), ImVec2(1.0F, ui.preview.bottom_up ? 0.0F : 1.0F));
    }
    gui::text_disabled("%s", "Picture and sound: next time the level loads");
    ImGui::End();
}

} // namespace

void file_menu_items()
{
    const bool in_level = layout::copy_key() != 0U;
    if (ImGui::MenuItem(lang::tr("Save As..."), nullptr, false, in_level)) {
        put_name(layout::level_title());
        levels_ui().ask_save_as = true;
    }
    if (ImGui::MenuItem(lang::tr("Rename Level..."), nullptr, false, in_level && layout::editing_copy())) {
        ask_rename(layout::copy_key(), layout::level_title());
    }
    if (ImGui::MenuItem(lang::tr("Level Card..."), nullptr, false, in_level && layout::editing_copy())) {
        levels_ui().card_open = true;
    }
    if (ImGui::MenuItem(lang::tr("Share Level..."))) {
        levels_ui().share_open = true;
        levels_ui().message.clear();
    }
}

void ask_rename(uint32_t key, const std::string& name)
{
    put_name(name);
    levels_ui().rename_key = key;
    levels_ui().ask_rename = true;
}

void card_menu(uint32_t key, const std::string& title)
{
    std::string message;
    if (ImGui::MenuItem(lang::tr("Rename..."))) {
        ask_rename(key, title);
    }
    if (ImGui::MenuItem(lang::tr("Duplicate"))) {
        uint32_t made = 0;
        const bool ok = duplicate_copy(key, &made, &message);
        say(ok, "Couldn't duplicate", message);
        shell::levels_changed();
    }
    if (ImGui::MenuItem(lang::tr("Export"))) {
        std::string path;
        const bool ok = export_copy(key, &path, &message);
        say(ok, "Couldn't export", message);
    }
    ImGui::Separator();
    if (ImGui::MenuItem(lang::tr("Delete"))) {
        const bool ok = delete_copy(key, &message);
        say(ok, "Couldn't delete", message);
        shell::levels_changed();
    }
}

void dialogs(const ux3::Fonts& fonts)
{
    LevelsUi& ui = levels_ui();
    if (name_modal("Save As", "Save", &ui.ask_save_as)) {
        std::string message;
        const bool ok = save_as(ui.name.data(), &message);
        if (ok) {
            shell::levels_changed();
        }
        say(ok, "Couldn't save", message);
    }
    if (name_modal("Rename Level", "Rename", &ui.ask_rename)) {
        std::string message;
        const bool ok = rename_copy(ui.rename_key, ui.name.data(), &message);
        shell::levels_changed();
        say(ok, "Couldn't rename", message);
    }
    share_window(fonts);
    card_window(fonts);
    patterns::window(fonts); // (the Pattern window - level_editor_patterns.h)
}

} // namespace frontend::level_editor::levels
