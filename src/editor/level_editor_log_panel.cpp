// NOT ORIGINAL - the level editor's Log window and error dialogs (ours). See level_editor_log_panel.h.

#include "editor/level_editor_log_panel.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "editor/level_editor_gui_text.h"
#include "editor/level_editor_lang.h"
#include "editor/level_editor_ui_app.h"
#include "editor/level_editor_ui_rules.h"
#include "editor/level_editor_ux3.h"
#include "imgui.h"
#include "platform/run_log.h"

namespace frontend::level_editor::log_panel {

namespace {

constexpr std::size_t kLines = 2000;     // (lines kept: the window's history)
constexpr std::size_t kLineWidth = 320;  // (each cut here, as the log's own tail)
constexpr std::size_t kSearchSize = 96;
constexpr float kWindowWidth = 760.0F;   // (at scale 1)
constexpr float kWindowHeight = 300.0F;
constexpr float kDialogWidth = 460.0F;
constexpr float kButtonWidth = 110.0F;
constexpr float kHalf = 0.5F;
constexpr ImVec4 kErrorColour = ImVec4(0.90F, 0.28F, 0.30F, 1.0F);
constexpr ImVec4 kWarningColour = ImVec4(0.96F, 0.65F, 0.14F, 1.0F);
constexpr const char* kDialogId = "###editorError";

// The lines, written by the listener on whatever thread logs (no lock, no allocation: a slot each - a line read while
// another thread writes it may come out torn, as the log's own tail).
struct Lines {
    std::array<std::array<char, kLineWidth>, kLines> slots{};
    std::atomic<std::size_t> count{0};
};

Lines& lines()
{
    static core::NoDestroy<Lines> state;
    return state.get();
}

void on_line(const char* line)
{
    Lines& kept = lines();
    const std::size_t slot = kept.count.fetch_add(1) % kLines;
    text::format_to(core::at(kept.slots, slot), "%s", line);
}

struct Dialog {
    std::string title;
    std::string reason;
};

// NOT ORIGINAL grouping - the window's and the dialogs' state. Made on first use, never destroyed.
struct PanelState {
    std::deque<Dialog> dialogs;
    std::array<char, kSearchSize> search{};
    std::size_t cleared_at = 0; // (lines before this count are cleared from the window)
    bool open = false;
    bool problems_only = false;
    bool editor_only = false;
    bool dialog_open = false; // (the popup is up)
    bool dismissed = false;   // (answered from outside: dismiss - done at the next draw)
    bool prepared = false;
};

PanelState& state()
{
    static core::NoDestroy<PanelState> value;
    return value.get();
}

// The lines kept, oldest first, from `from` (a count) on.
std::vector<std::string> kept_lines(std::size_t from)
{
    const Lines& kept = lines();
    const std::size_t count = kept.count.load();
    const std::size_t first = count > kLines ? count - kLines : 0;
    std::vector<std::string> out;
    for (std::size_t i = std::max(first, from); i < count; ++i) {
        const auto& slot = core::at(kept.slots, i % kLines);
        out.emplace_back(slot.data(), strnlen(slot.data(), kLineWidth));
    }
    return out;
}

void window(const ux3::Fonts& fonts)
{
    PanelState& panel = state();
    if (!panel.open) {
        return;
    }
    if (ui::app::place_floating("Log###editorLog", true)) {
        ImGui::SetNextWindowSize(ImVec2(kWindowWidth * fonts.scale, kWindowHeight * fonts.scale), ImGuiCond_FirstUseEver);
    }
    if (!ImGui::Begin(lang::tr("Log###editorLog"), &panel.open)) {
        ImGui::End();
        return;
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0F);
    ImGui::InputTextWithHint("##logSearch", lang::tr("Search"), panel.search.data(), panel.search.size());
    ImGui::SameLine();
    ImGui::Checkbox(lang::tr("Errors and warnings"), &panel.problems_only);
    ImGui::SameLine();
    ImGui::Checkbox(lang::tr("Editor only"), &panel.editor_only);
    ImGui::SameLine();
    const ui_rules::LogFilter filter{.text = panel.search.data(),
                                     .least = panel.problems_only ? ui_rules::LineKind::kWarning : ui_rules::LineKind::kInfo,
                                     .editor_only = panel.editor_only};
    std::vector<std::string> shown;
    for (std::string& line : kept_lines(panel.cleared_at)) {
        if (ui_rules::log_shows(line, filter)) {
            shown.push_back(std::move(line));
        }
    }
    if (ImGui::Button(lang::tr("Copy"))) {
        std::string all;
        for (const std::string& line : shown) {
            all += line;
            all += '\n';
        }
        ImGui::SetClipboardText(all.c_str());
    }
    ImGui::SameLine();
    if (ImGui::Button(lang::tr("Clear"))) {
        panel.cleared_at = lines().count.load();
    }
    ImGui::Separator();
    if (ImGui::BeginChild("##logLines", ImVec2(0.0F, 0.0F), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
        ImGui::PushFont(fonts.mono);
        const bool at_bottom = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0F;
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(shown.size()));
        while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                const std::string& line = core::at(shown, static_cast<std::size_t>(row));
                switch (ui_rules::line_kind(line)) {
                case ui_rules::LineKind::kError:
                    ImGui::TextColored(kErrorColour, "%s", line.c_str());
                    break;
                case ui_rules::LineKind::kWarning:
                    ImGui::TextColored(kWarningColour, "%s", line.c_str());
                    break;
                case ui_rules::LineKind::kInfo:
                    ImGui::TextUnformatted(line.c_str());
                    break;
                }
            }
        }
        if (at_bottom) {
            ImGui::SetScrollHereY(1.0F); // (kept at the newest line while it was there)
        }
        ImGui::PopFont();
    }
    ImGui::EndChild();
    ImGui::End();
}

void dialogs(const ux3::Fonts& fonts)
{
    PanelState& panel = state();
    if (panel.dismissed && !panel.dialog_open) {
        panel.dismissed = false; // (not up yet: taken away at once)
        if (!panel.dialogs.empty()) {
            panel.dialogs.pop_front();
        }
    }
    if (panel.dialogs.empty()) {
        return;
    }
    const Dialog& front = panel.dialogs.front();
    const std::string name = lang::tr(front.title) + kDialogId;
    // (opened only while no other popup is up - a question's, a menu's: opening it then would close that one)
    if (!panel.dialog_open && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
        ImGui::OpenPopup(name.c_str());
        panel.dialog_open = true;
    }
    if (!panel.dialog_open) {
        return;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + (viewport->WorkSize.x * kHalf),
                                   viewport->WorkPos.y + (viewport->WorkSize.y * kHalf)),
                            ImGuiCond_Appearing, ImVec2(kHalf, kHalf));
    ImGui::SetNextWindowSize(ImVec2(kDialogWidth * fonts.scale, 0.0F));
    if (!ImGui::BeginPopupModal(name.c_str(), nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove)) {
        panel.dialog_open = false; // (closed some other way: opened again next frame)
        return;
    }
    gui::put_wrapped(front.reason);
    ImGui::Spacing();
    const ImVec2 button(kButtonWidth * fonts.scale, 0.0F);
    bool done = panel.dismissed;
    panel.dismissed = false;
    if (ImGui::Button(lang::tr("OK"), button) || ImGui::IsKeyPressed(ImGuiKey_Enter) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        done = true;
    }
    ImGui::SameLine();
    if (ImGui::Button(lang::tr("Show Log"), button)) {
        panel.open = true;
        panel.problems_only = false;
        done = true;
    }
    if (done) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    if (done) {
        panel.dialogs.pop_front();
        panel.dialog_open = false;
    }
}

} // namespace

void prepare()
{
    if (state().prepared) {
        return;
    }
    state().prepared = true;
    add_log_listener(&on_line);
}

bool* open_flag() { return &state().open; }

void error(const std::string& title, const std::string& reason)
{
    get_log("level editor: ERROR - %s: %s", title.c_str(), reason.c_str());
    // (the same one twice in a row - a failed autosave each minute - waits once)
    for (const Dialog& waiting_dialog : state().dialogs) {
        if (waiting_dialog.title == title && waiting_dialog.reason == reason) {
            return;
        }
    }
    state().dialogs.push_back({.title = title, .reason = reason});
}

std::string showing() { return state().dialogs.empty() ? std::string() : state().dialogs.front().title; }

int waiting() { return static_cast<int>(state().dialogs.size()); }

void dismiss()
{
    if (!state().dialogs.empty()) {
        state().dismissed = true; // (answered at the next draw: its popup closed there)
    }
}

void draw(const ux3::Fonts& fonts)
{
    window(fonts);
    dialogs(fonts);
}

} // namespace frontend::level_editor::log_panel
