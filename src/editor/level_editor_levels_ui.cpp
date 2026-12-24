// NOT ORIGINAL - making and sharing levels: the UI (ours; see level_editor_levels.h) - ImGui.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <imgui.h>

#include "base/core/no_destroy.h"
#include "editor/level_editor_gui_text.h"
#include "editor/level_editor_lang.h"
#include "editor/level_editor_layout.h"
#include "editor/level_editor_levels.h"
#include "editor/level_editor_log_panel.h"
#include "editor/level_editor_shell.h"
#include "editor/level_editor_ui_theme.h"
#include "editor/level_editor_ux3.h"
#include "editor/level_editor_hud.h"

namespace frontend::level_editor::levels {
namespace {

constexpr std::size_t kNameBuffer = 64;
constexpr float kShareWidth = 420.0F;
constexpr float kListHeight = 180.0F;

struct LevelsUi {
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
}

} // namespace frontend::level_editor::levels
