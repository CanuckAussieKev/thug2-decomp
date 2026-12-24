// NOT ORIGINAL - the level editor's history, changes, search and organising: the panels (ours). See level_editor_ux3.h.
// Only ImGui's own API here (and imgui_internal.h for the Inspector's folding state).

#include "editor/level_editor_ux3.h"
#include "editor/level_editor_lang.h"
#include "editor/level_editor_counted.h"

#include <SDL3/SDL.h>
#include <cstddef>

#include <algorithm>
#include <optional>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>
#include <array>
#include <vector>

#include "editor/level_editor_actions.h"
#include "editor/level_editor_changes.h"
#include "editor/level_editor_clip.h"
#include "editor/level_editor_fields.h"
#include "editor/level_editor_modules.h"
#include "editor/level_editor_nodes.h"
#include "editor/level_editor_organize.h"
#include "editor/level_editor_prefabs.h"
#include "editor/level_editor_scenery.h"
#include "editor/level_editor_ui.h"
#include "platform/run_log.h"
#include "platform/sdl_time.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "editor/level_editor_gui_text.h"
#include "base/core/no_destroy.h"
#include "editor/level_editor_hud.h"
#include "editor/level_editor_ui_layout.h"
#include "editor/level_editor_ui_app.h"

namespace frontend::level_editor::ux3 {

namespace {

constexpr float kHalf = 0.5F; // half
// Layout, at scale 1 (ui_scale() multiplies them): the floating windows, the palette and the rows.
constexpr std::size_t kQuerySize = 128;
constexpr std::size_t kFilterSize = 64; // the Changes and Keys filters
constexpr std::size_t kHistoryRowSize = 200;
constexpr std::size_t kChangesHeaderSize = 96;
constexpr std::size_t kSnapshotNameSize = 40;
constexpr std::size_t kNameFieldSize = 48; // group, label and rename fields
constexpr std::size_t kHelpTextSize = 160;
constexpr std::size_t kBunchHeaderSize = 48;
constexpr std::size_t kBunchTextSize = 96;
constexpr int kAutoBunchIdBase = 100000; // (the automatic groups' ImGui ids, after the user's)
constexpr std::size_t kMultiHeaderSize = 64;
constexpr std::size_t kMaxMultiSelect = 64; // objects shown in the shared-fields section
constexpr float kScrollCentre = 0.5F;
constexpr ImVec2 kTopCentrePivot{0.5F, 0.0F};
constexpr float kPaletteTop = 0.1F; // of the display height
constexpr float kPaletteWidth = 640.0F;
constexpr float kPaletteMaxRows = 14.0F;
constexpr float kPalettePadding = 8.0F;
constexpr float kRowGap = 10.0F;
constexpr float kButtonGap = 8.0F;
constexpr float kFloatingTop = 90.0F;         // the History and Changes windows
constexpr float kHistoryRightOffset = 700.0F; // from the display right edge
constexpr float kHistoryWidth = 340.0F;
constexpr float kHistoryHeight = 420.0F;
constexpr int kRedoIdBase = 1000; // keeps the redo rows ids apart from the undo rows
constexpr float kChangesOffset = 260.0F; // left of the display centre
constexpr float kChangesWidth = 560.0F;
constexpr float kChangesHeight = 480.0F;
constexpr float kApplyGap = 6.0F;
constexpr float kKeysOffset = 330.0F; // left of the display centre
constexpr float kKeysTop = 80.0F;
constexpr float kKeysWidth = 660.0F;
constexpr float kKeysHeightFraction = 0.75F;
constexpr float kSnapshotsOffset = 200.0F; // left of the display centre
constexpr float kSnapshotsTop = 110.0F;
constexpr float kSnapshotsWidth = 400.0F;
constexpr float kSnapshotsHeight = 360.0F;
constexpr std::uint32_t kSnapshotRefreshMilliseconds = 2000;
constexpr float kSnapshotNameWidth = 200.0F;
constexpr float kSnapshotButtonsGap = 30.0F;
constexpr float kRebindFieldWidth = 220.0F;
constexpr float kBindingNameColumnWidth = 250.0F;
constexpr float kResetColumnWidth = 60.0F;
constexpr float kFieldColumnWidth = 120.0F;
constexpr float kToggleCount = 3.0F; // the eye, the lock and the selectable toggle
constexpr float kToggleGap = 6.0F;
constexpr float kToggleFramePadding = 2.0F;
constexpr ImVec4 kActiveSnapshotColour{0.55F, 0.84F, 1.0F, 1.0F};
constexpr ImVec4 kClashColour{1.0F, 0.45F, 0.35F, 1.0F};
constexpr ImVec4 kLockOnColour{1.0F, 0.6F, 0.3F, 1.0F};
constexpr ImVec4 kToggleOnColour{0.85F, 0.85F, 0.85F, 1.0F};
constexpr ImVec4 kToggleOffColour{0.38F, 0.39F, 0.41F, 1.0F};

Fonts& stored_fonts()
{
    static core::NoDestroy<Fonts> fonts;
    return fonts.get();
}
constexpr ImVec4 kAccent(0.82F, 0.34F, 0.11F, 0.85F);
constexpr ImVec4 kKeyColour(1.0F, 0.78F, 0.45F, 1.0F);
constexpr ImVec4 kMuted(0.6F, 0.61F, 0.63F, 1.0F);

float ui_scale() { return stored_fonts().scale > 0.0F ? stored_fonts().scale : 1.0F; }

// The right end of the window's content (local x), a scrollbar's room left.
float get_right_edge()
{
    return ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - ImGui::GetStyle().ScrollbarSize;
}

void get_mono(const char* text)
{
    if (stored_fonts().mono) {
        ImGui::PushFont(stored_fonts().mono);
    }
    ImGui::TextUnformatted(text);
    if (stored_fonts().mono) {
        ImGui::PopFont();
    }
}

void current_heading(const char* text)
{
    if (stored_fonts().heading) {
        ImGui::PushFont(stored_fonts().heading);
    }
    ImGui::TextUnformatted(text);
    if (stored_fonts().heading) {
        ImGui::PopFont();
    }
}

// A floating window's position and size.
struct FloatingPlace {
    ImVec2 pos;
    ImVec2 size;
};

// A window over the view, placed the first time (then where the user leaves it this session).
bool begin_floating(const char* title, bool* open, FloatingPlace place)
{
    const auto pos = place.pos;
    const auto size = place.size;
    if (ui::app::place_floating(title, true)) { // (the log-type windows: the bottom strip the first time)
        ImGui::SetNextWindowPos(pos, ImGuiCond_Appearing);
        ImGui::SetNextWindowSize(size, ImGuiCond_Appearing);
    }
    return ImGui::Begin(title, open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);
}

// --- the command search ---

// NOT ORIGINAL grouping - level_editor_ux3_ui.cpp's state (were globals). Made on first use, never destroyed
// (level_editor_ux3_ui_state()).
struct LevelEditorUx3UiState {
    std::array<char, kQuerySize> query_{};
    int highlight_{};
    bool palette_was_open_{};
};

LevelEditorUx3UiState& level_editor_ux3_ui_state()
{
    static core::NoDestroy<LevelEditorUx3UiState> state;
    return state.get();
}

// The search field's keys: Down / Up move the highlight, Escape closes the palette.
void palette_keys(bool enter, bool& open)
{
    if (ImGui::IsItemActive() || enter) {
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
            ++level_editor_ux3_ui_state().highlight_;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
            --level_editor_ux3_ui_state().highlight_;
        }
    }
    // (Escape: the field lets go of the keys on that same press - not active any more by now - so the palette's focus
    // decides; checked on the field, the first Escape only left the palette open without a cursor)
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        open = false;
    }
}

// The commands matching the query, by score: their names (doubled), categories, tips (three letters or more) and
// keys.
std::vector<std::pair<int, int>> find_commands(const std::vector<actions::ActStep>& all)
{
    std::vector<std::pair<int, int>> found; // (score, index)
    for (int i = 0; std::cmp_less(i, all.size()); ++i) {
        const actions::ActStep& act_step = core::at(all, i);
        const int score = std::max(
            {actions::fuzzy_score(level_editor_ux3_ui_state().query_.data(), act_step.name) * 2,
             actions::fuzzy_score(level_editor_ux3_ui_state().query_.data(), act_step.category + " " + act_step.name),
             std::strlen(level_editor_ux3_ui_state().query_.data()) >= 3
                 ? actions::fuzzy_score(level_editor_ux3_ui_state().query_.data(), act_step.tip) / 2
                 : 0,
             actions::fuzzy_score(level_editor_ux3_ui_state().query_.data(), actions::get_keys_text(i))});
        if (score > 0) {
            found.emplace_back(score, i);
        }
    }
    return found;
}

void get_palette()
{
    bool& open = unseal(kPaletteWindow);
    if (!open) {
        level_editor_ux3_ui_state().palette_was_open_ = false;
        return;
    }
    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * kHalf, io.DisplaySize.y * kPaletteTop), ImGuiCond_Always,
                            kTopCentrePivot);
    ImGui::SetNextWindowSize(ImVec2(kPaletteWidth * ui_scale(), 0.0F));
    ImGui::Begin("Command Search###ux3palette", &open,
                 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking);
    if (!level_editor_ux3_ui_state().palette_was_open_) {
        core::at(level_editor_ux3_ui_state().query_, 0) = 0;
        level_editor_ux3_ui_state().highlight_ = 0;
        ImGui::SetKeyboardFocusHere();
        level_editor_ux3_ui_state().palette_was_open_ = true;
    }
    ImGui::SetNextItemWidth(-1.0F);
    const bool enter =
        ImGui::InputTextWithHint("##query", lang::tr("Search commands\xE2\x80\xA6"), level_editor_ux3_ui_state().query_.data(),
                                 sizeof(level_editor_ux3_ui_state().query_), ImGuiInputTextFlags_EnterReturnsTrue);
    palette_keys(enter, open);
    const std::vector<actions::ActStep>& all = actions::get_all();
    std::vector<std::pair<int, int>> found = find_commands(all); // (score, index)
    std::ranges::stable_sort(found, [](const auto& a, const auto& b) { return a.first > b.first; });
    level_editor_ux3_ui_state().highlight_ = found.empty() ? 0 : std::clamp(level_editor_ux3_ui_state().highlight_, 0, static_cast<int>(found.size()) - 1);
    const float row_height = ImGui::GetTextLineHeightWithSpacing();
    ImGui::BeginChild(
        "##results",
        ImVec2(0.0F, (row_height *
                      std::min<float>(kPaletteMaxRows, std::max<float>(1.0F, static_cast<float>(found.size())))) +
                         (kPalettePadding * ui_scale())));
    int run = -1;
    for (int result_index = 0; std::cmp_less(result_index, found.size()); ++result_index) {
        const int index = core::at(found, result_index).second;
        const actions::ActStep& act_step = core::at(all, index);
        const bool enabled = actions::is_switched_on(index);
        ImGui::PushID(index);
        const int checked = actions::get_checked(index);
        const char* box = ""; // (a toggle's: ticked or not)
        if (checked == 1) {
            box = "[x] ";
        } else if (checked == 0) {
            box = "[ ] ";
        }
        const std::string text = box + act_step.name;
        if (!enabled) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        }
        if (ImGui::Selectable(text.c_str(), result_index == level_editor_ux3_ui_state().highlight_)) {
            run = index;
        }
        if (!enabled) {
            ImGui::PopStyleColor();
        }
        if (result_index == level_editor_ux3_ui_state().highlight_ &&
            (ImGui::IsKeyPressed(ImGuiKey_DownArrow) || ImGui::IsKeyPressed(ImGuiKey_UpArrow))) {
            ImGui::SetScrollHereY(kScrollCentre);
        }
        if (ImGui::IsItemHovered() && !act_step.tip.empty()) {
            gui::tooltip("%s%s", act_step.tip.c_str(),
                         act_step.kind == actions::Kind::kDetailsOf ? "\n(mouse gesture)"
                         : act_step.kind == actions::Kind::kHold    ? "\n(hold its key)"
                                                                    : "");
        }
        ImGui::SameLine(0.0F, kRowGap * ui_scale());
        gui::text_colored(kMuted, "%s", act_step.category.c_str());
        const std::string keys = actions::get_keys_text(index);
        if (!keys.empty()) {
            if (stored_fonts().mono) {
                ImGui::PushFont(stored_fonts().mono);
            }
            const float width = ImGui::CalcTextSize(keys.c_str()).x;
            ImGui::SameLine(std::max(ImGui::GetCursorPosX() + (kButtonGap * ui_scale()), get_right_edge() - width));
            gui::text_colored(kKeyColour, "%s", keys.c_str());
            if (stored_fonts().mono) {
                ImGui::PopFont();
            }
        }
        ImGui::PopID();
    }
    if (found.empty()) {
        gui::text_disabled("Nothing matches");
    }
    ImGui::EndChild();
    if (enter && !found.empty()) {
        run = core::at(found, level_editor_ux3_ui_state().highlight_).second;
    }
    ImGui::End();
    if (run >= 0) {
        open = false;
        if (actions::is_switched_on(run)) {
            get_queue([run] { actions::get_run(run); });
        } else {
            const actions::Kind kind = core::at(all, run).kind;
            const std::string why = kind == actions::Kind::kDetailsOf
                                        ? core::at(all, run).name + ": " + actions::get_keys_text(run)
                                    : kind == actions::Kind::kHold
                                        ? core::at(all, run).name + ": hold " + actions::get_keys_text(run)
                                        : core::at(all, run).name + " is unavailable";
            get_queue([why] { show_message(why); });
        }
    }
}

// --- the undo history ---

void history_window()
{
    bool& open = unseal(kHistoryWindow);
    if (!open) {
        return;
    }
    const ImGuiIO& io = ImGui::GetIO();
    if (!begin_floating(
            "Undo history###ux3history", &open,
            {.pos = ImVec2(io.DisplaySize.x - (kHistoryRightOffset * ui_scale()), kFloatingTop * ui_scale()),
             .size = ImVec2(kHistoryWidth * ui_scale(), kHistoryHeight * ui_scale())})) {
        ImGui::End();
        return;
    }
    std::vector<EditorUndoRecord> undo = undo_history();
    std::vector<EditorUndoRecord> redo = redo_history();
    gui::text_disabled("%d undo, %d redo", static_cast<int>(undo.size()), static_cast<int>(redo.size()));
    ImGui::Separator();
    ImGui::BeginChild("##steps");
    int jump = 0;
    bool any = false;
    if (ImGui::Selectable(lang::tr("(start)"), undo.empty())) {
        jump = -static_cast<int>(undo.size()), any = true;
    }
    for (int i = 0; std::cmp_less(i, undo.size()); ++i) {
        ImGui::PushID(i);
        const bool current = i == static_cast<int>(undo.size()) - 1;
        std::array<char, kHistoryRowSize> text{};
        text::format_to(text, "%2d  %s", i + 1, core::at(undo, i).label.c_str());
        if (ImGui::Selectable(text.data(), current)) {
            jump = -(static_cast<int>(undo.size()) - 1 - i), any = true;
        }
        if (ImGui::IsItemHovered() && !core::at(undo, i).detail.empty()) {
            gui::tooltip("Selection: %s", core::at(undo, i).detail.c_str());
        }
        if (current) {
            ImGui::SetItemDefaultFocus();
        }
        ImGui::PopID();
    }
    for (int j = 0; std::cmp_less(j, redo.size()); ++j) {
        ImGui::PushID(kRedoIdBase + j);
        std::array<char, kHistoryRowSize> text{};
        text::format_to(text, "%2d  %s  (undone)", static_cast<int>(undo.size()) + j + 1,
                        core::at(redo, j).label.c_str());
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        if (ImGui::Selectable(text.data(), false)) {
            jump = j + 1, any = true;
        }
        ImGui::PopStyleColor();
        if (ImGui::IsItemHovered() && !core::at(redo, j).detail.empty()) {
            gui::tooltip("Selection: %s", core::at(redo, j).detail.c_str());
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::End();
    if (any && (jump != 0)) {
        get_queue([jump] { jump_history(jump); });
    }
}

// --- the changes ---

std::array<char, kFilterSize>& changes_filter()
{
    static std::array<char, kFilterSize> changes_filter{};
    return changes_filter;
}

void changes_window()
{
    bool& open = unseal(kChangesWindow);
    if (!open) {
        return;
    }
    const ImGuiIO& io = ImGui::GetIO();
    if (!begin_floating(
            "Changes###ux3changes", &open,
            {.pos = ImVec2((io.DisplaySize.x * kHalf) - (kChangesOffset * ui_scale()), kFloatingTop * ui_scale()),
             .size = ImVec2(kChangesWidth * ui_scale(), kChangesHeight * ui_scale())})) {
        ImGui::End();
        return;
    }
    const std::vector<ChangeRow>& rows = change_list();
    gui::text_disabled("%s", level_editor::counted(static_cast<std::size_t>(rows.size()), "change", "changes").c_str());
    ImGui::SetNextItemWidth(-1.0F);
    ImGui::InputTextWithHint("##filter", lang::tr("Filter\xE2\x80\xA6"), changes_filter().data(), sizeof(changes_filter()));
    ImGui::Separator();
    ImGui::BeginChild("##changes");
    if (rows.empty()) {
        gui::text_disabled("No changes");
    }
    for (const char* group : changes::bunches()) {
        std::vector<const ChangeRow*> in;
        for (const ChangeRow& row : rows) {
            if (row.entry.group == group &&
                actions::fuzzy_score(changes_filter().data(), row.entry.summary + " " + group) > 0) {
                in.push_back(&row);
            }
        }
        if (in.empty()) {
            continue;
        }
        std::array<char, kChangesHeaderSize> header{};
        text::format_to(header, "%s (%d)###chg_%s", group, static_cast<int>(in.size()), group);
        if (!ImGui::CollapsingHeader(header.data(), ImGuiTreeNodeFlags_DefaultOpen)) {
            continue;
        }
        for (const ChangeRow* row : in) {
            ImGui::PushID(row->entry.line);
            const float buttons = ImGui::CalcTextSize("Go to  Revert").x + (4.0F * ImGui::GetStyle().FramePadding.x) +
                                  (12.0F * ui_scale());
            ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x - buttons);
            ImGui::TextUnformatted(row->entry.summary.c_str());
            ImGui::PopTextWrapPos();
            if (ImGui::IsItemHovered()) {
                gui::tooltip("%s", row->record.c_str());
            }
            ImGui::SameLine(get_right_edge() - buttons + (kApplyGap * ui_scale()));
            ImGui::BeginDisabled(row->entry.id == 0);
            if (ImGui::SmallButton(lang::tr("Go to"))) {
                go_to(*row);
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::SmallButton(lang::tr("Revert"))) {
                revert(*row);
            }
            if (ImGui::IsItemHovered()) {
                gui::tooltip("Revert this change");
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

// --- the keys ---

std::array<char, kFilterSize>& keys_filter()
{
    static std::array<char, kFilterSize> keys_filter{};
    return keys_filter;
}

void keys_window()
{
    bool& open = unseal(kKeysWindow);
    if (!open) {
        if (actions::get_capturing()) {
            actions::cancel_capture();
        }
        return;
    }
    const ImGuiIO& io = ImGui::GetIO();
    if (!begin_floating("Keys###ux3keys", &open,
                        {.pos = ImVec2((io.DisplaySize.x * kHalf) - (kKeysOffset * ui_scale()), kKeysTop * ui_scale()),
                         .size = ImVec2(kKeysWidth * ui_scale(), io.DisplaySize.y * kKeysHeightFraction)})) {
        ImGui::End();
        return;
    }
    keys_section();
    ImGui::End();
}

// --- the snapshots ---

// NOT ORIGINAL grouping - the snapshots and when they were taken (were globals). Made on first use, never destroyed
// (snapshots()).
struct Snapshots {
    std::array<char, kSnapshotNameSize> snapshot_name_{};
    std::vector<std::string> snapshots_;
    uint32_t snapshots_at_{};
    bool snapshots_stale_ = true;
};

Snapshots& snapshots()
{
    static core::NoDestroy<Snapshots> state;
    return state.get();
}

void snapshots_window()
{
    bool& open = unseal(kSnapshotsWindow);
    if (!open) {
        snapshots().snapshots_stale_ = true;
        return;
    }
    const ImGuiIO& io = ImGui::GetIO();
    if (!begin_floating(
            "Layout snapshots###ux3snapshots", &open,
            {.pos = ImVec2((io.DisplaySize.x * kHalf) - (kSnapshotsOffset * ui_scale()), kSnapshotsTop * ui_scale()),
             .size = ImVec2(kSnapshotsWidth * ui_scale(), kSnapshotsHeight * ui_scale())})) {
        ImGui::End();
        return;
    }
    if (snapshots().snapshots_stale_ || platform::ticks_ms() - snapshots().snapshots_at_ > kSnapshotRefreshMilliseconds) {
        snapshots().snapshots_ = organize::snapshots();
        snapshots().snapshots_at_ = platform::ticks_ms();
        snapshots().snapshots_stale_ = false;
    }
    const std::string active = organize::active_snapshot();
    gui::text_disabled("Named versions of the layout");
    gui::text("Active: %s", active.empty() ? "(none)" : active.c_str());
    ImGui::Separator();
    ImGui::SetNextItemWidth(kSnapshotNameWidth * ui_scale());
    const bool enter = ImGui::InputTextWithHint("##name", lang::tr("Name"), snapshots().snapshot_name_.data(), sizeof(snapshots().snapshot_name_),
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if ((ImGui::Button(lang::tr("Save Snapshot")) || enter) && (core::at(snapshots().snapshot_name_, 0) != '\0')) {
        const std::string name = snapshots().snapshot_name_.data();
        get_queue([name] {
            std::string message;
            organize::save_snapshot(name, &message);
            show_message(message, hud::kMessageSeconds);
        });
        core::at(snapshots().snapshot_name_, 0) = 0;
        snapshots().snapshots_stale_ = true;
    }
    ImGui::BeginChild("##snapshots");
    if (snapshots().snapshots_.empty()) {
        gui::text_disabled("No snapshots");
    }
    for (const std::string& name : snapshots().snapshots_) {
        ImGui::PushID(name.c_str());
        const bool is_active = name == active;
        if (is_active) {
            gui::text_colored(kActiveSnapshotColour, "%s  (active)", name.c_str());
        } else {
            ImGui::TextUnformatted(name.c_str());
        }
        ImGui::SameLine(get_right_edge() - ImGui::CalcTextSize("Switch to  Delete").x -
                        (kSnapshotButtonsGap * ui_scale()));
        if (ImGui::SmallButton(is_active ? "Reload" : "Switch to")) {
            get_queue([name] {
                std::string message;
                organize::switch_snapshot(name, &message);
                show_message(message, hud::kLongMessageSeconds);
            });
            snapshots().snapshots_stale_ = true;
        }
        if (ImGui::IsItemHovered()) {
            gui::tooltip("Load this snapshot");
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(lang::tr("Delete"))) {
            if (ImGui::GetIO().KeyShift) {
                get_queue([name] {
                    std::string message;
                    organize::delete_snapshot(name, &message);
                    show_message(message);
                });
                snapshots().snapshots_stale_ = true;
            } else {
                show_message("Shift+click Delete to delete \"" + name + "\""); // (a plain click: said, not done)
            }
        }
        if (ImGui::IsItemHovered()) {
            gui::tooltip("Shift+click to delete");
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::End();
}

// --- the menus and name windows ---

// NOT ORIGINAL grouping - the labels and groups being named (were globals). Made on first use, never destroyed
// (labels()).
struct Labels {
    std::array<char, kNameFieldSize> group_name_{};
    std::array<char, kNameFieldSize> label_text_{};
    uint32_t label_for_{};
    bool label_asked_{};
    bool group_asked_{};
    int rename_group_ = -1;
    std::array<char, kNameFieldSize> rename_text_{};
    bool rename_asked_{};
};

Labels& labels()
{
    static core::NoDestroy<Labels> state;
    return state.get();
}

// The Select Similar menu: by mesh, class, family or type; the family's all, inverted, everything.
void similar_menu()
{
    current_heading("Select Similar");
    ImGui::Separator();
    struct Item {
        const char* name;
        organize::Similar by;
        const char* tip;
    };
    static const auto kItems = std::to_array<Item>(
        {{.name = "Same mesh", .by = organize::Similar::kMesh, .tip = "Same model or scenery piece"},
         {.name = "Same class", .by = organize::Similar::kClass, .tip = "Same node class"},
         {.name = "Same family", .by = organize::Similar::kFamily, .tip = "Same Outliner family"},
         {.name = "Same type", .by = organize::Similar::kKindTag, .tip = "Same node type"}});
    for (const Item& item : kItems) {
        const organize::Similar by = item.by;
        if (ImGui::MenuItem(item.name)) {
            get_queue([by] { organize::select_similar(by); });
        }
        if (ImGui::IsItemHovered()) {
            gui::tooltip("%s", item.tip);
        }
    }
    ImGui::Separator();
    if (ImGui::MenuItem(lang::tr("Same Family (All)"))) {
        get_queue([] { organize::select_family(); });
    }
    if (ImGui::MenuItem(lang::tr("Invert Selection"), actions::get_keys_text(actions::kInvertSelection).c_str())) {
        get_queue([] { organize::invert_selection(); });
    }
    if (ImGui::MenuItem(lang::tr("Select all"), actions::get_keys_text(actions::kSelectAll).c_str())) {
        get_queue([] { organize::select_all(); });
    }
    ImGui::EndPopup();
}

void get_menus()
{
    if (take_similar_menu()) {
        ImGui::OpenPopup("Select similar###ux3similar");
    }
    if (ImGui::BeginPopup("Select similar###ux3similar")) {
        similar_menu();
    }
    if (take_group_name() || labels().group_asked_) {
        labels().group_asked_ = false;
        text::format_to(labels().group_name_, "Group");
        ImGui::OpenPopup("Group the selection###ux3group");
    }
    if (ImGui::BeginPopupModal("Group the selection###ux3group", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(lang::tr("Group name:"));
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
        }
        const bool enter =
            ImGui::InputText("##group", labels().group_name_.data(), sizeof(labels().group_name_), ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button(lang::tr("Make group")) || enter) {
            const std::string name = labels().group_name_.data();
            get_queue([name] { organize::make_group(name); });
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(lang::tr("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (labels().label_asked_) {
        labels().label_asked_ = false;
        ImGui::OpenPopup("Label###ux3label");
    }
    if (ImGui::BeginPopupModal("Label###ux3label", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(lang::tr("Label (empty clears):"));
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
        }
        const bool enter =
            ImGui::InputText("##label", labels().label_text_.data(), sizeof(labels().label_text_), ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button(lang::tr("Set")) || enter) {
            const std::string text = labels().label_text_.data();
            const uint32_t id = labels().label_for_;
            get_queue([id, text] {
                organize::State next = organize::at_hand();
                std::string clean;
                organize::set_label(&next, id, organize::clean_name(text, &clean) ? clean : "");
                organize::get_change(next, "Label");
            });
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(lang::tr("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (labels().rename_asked_) {
        labels().rename_asked_ = false;
        ImGui::OpenPopup("Rename group###ux3rename");
    }
    if (ImGui::BeginPopupModal("Rename group###ux3rename", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
        }
        const bool enter =
            ImGui::InputText("##rename", labels().rename_text_.data(), sizeof(labels().rename_text_), ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button(lang::tr("Rename")) || enter) {
            const std::string text = labels().rename_text_.data();
            const int index = labels().rename_group_;
            get_queue([index, text] { organize::rename_group(index, text); });
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(lang::tr("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

// --- the Inspector's folding, remembered ---

// The Inspector's foldable sections (their ### ids - the windows' root, where they're drawn).
constexpr auto kSections = std::to_array<const char*>({"###fields",    "###levelprops", "###camera",  "###cameras", "###clusters",
                                 "###faceflags", "###locks",      "###ux3clip", "###ux3multi"});
constexpr int kSectionCount = sizeof(kSections) / sizeof(core::at(kSections, 0));
// NOT ORIGINAL grouping - the sections loaded and their window (were globals). Made on first use, never destroyed
// (sections()).
struct Sections {
    std::array<int, kSectionCount> section_state_{};
    bool sections_loaded_{};
    ImGuiID sections_window_{};
};

Sections& sections()
{
    static core::NoDestroy<Sections> state;
    return state.get();
}

// --- the Inspector's shared fields ---

struct SharedEdit {
    uint32_t key = 0;
    std::array<char, kHelpTextSize> text = {""};
};

// NOT ORIGINAL grouping - the shared view and whether it is on (were globals). Made on first use, never destroyed
// (shared_view()).
struct SharedView {
    std::vector<SharedEdit> shared_;
    ImGuiID shared_active_{};
};

SharedView& shared_view()
{
    static core::NoDestroy<SharedView> state;
    return state.get();
}

} // namespace

// ---------------------------------------------------------------------------------------------------------------------

void set_fonts(const Fonts& fonts) { stored_fonts() = fonts; }

void get_windows(const ui::ShapeMesh& model)
{
    (void)model;
    get_palette();
    history_window();
    changes_window();
    keys_window();
    snapshots_window();
    get_menus();
}

void help_from_registry()
{
    const std::vector<actions::ActStep>& all = actions::get_all();
    std::vector<std::string> categories;
    for (const actions::ActStep& act_step : all) {
        if (std::ranges::find(categories, act_step.category) == categories.end()) {
            categories.push_back(act_step.category);
        }
    }
    gui::text_disabled("All commands and their keys");
    if (ImGui::SmallButton(lang::tr("Keys..."))) {
        unseal(kKeysWindow) = true;
    }
    if (!ImGui::BeginTable("##registry", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
        return;
    }
    ImGui::TableSetupColumn("##category", ImGuiTableColumnFlags_WidthFixed,
                            ui_layout::kHelpNameColumnWidth * ui_scale());
    ImGui::TableSetupColumn("##keys", ImGuiTableColumnFlags_WidthFixed, ui_layout::kHelpKeysColumnWidth * ui_scale());
    ImGui::TableSetupColumn("##what", ImGuiTableColumnFlags_WidthStretch);
    for (const std::string& category : categories) {
        bool first = true;
        for (int i = 0; std::cmp_less(i, all.size()); ++i) {
            const actions::ActStep& act_step = core::at(all, i);
            if (act_step.category != category) {
                continue;
            }
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (first) {
                current_heading(category.c_str());
            }
            first = false;
            ImGui::TableNextColumn();
            if (stored_fonts().mono) {
                ImGui::PushFont(stored_fonts().mono);
            }
            ImGui::PushTextWrapPos(0.0F);
            const std::string keys = actions::get_keys_text(i);
            gui::text_colored(kKeyColour, "%s", keys.empty() ? "-" : keys.c_str());
            ImGui::PopTextWrapPos();
            if (stored_fonts().mono) {
                ImGui::PopFont();
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(act_step.name.c_str());
            if (ImGui::IsItemHovered() && !act_step.tip.empty()) {
                gui::tooltip("%s", act_step.tip.c_str());
            }
        }
    }
    ImGui::EndTable();
}

namespace {

// A command's key chords as buttons: a click rebinds one, a right-click removes it, + adds one.
void chord_buttons(const actions::ActStep& act_step, int index)
{
    if (stored_fonts().mono) {
        ImGui::PushFont(stored_fonts().mono);
    }
    for (int k = 0; std::cmp_less(k, act_step.keys.size()); ++k) {
        ImGui::PushID(k);
        const bool capturing = actions::get_capturing() && actions::capturing_index() == index;
        const std::string text = capturing ? "..." : actions::chord_label(core::at(act_step.keys, k));
        if (ImGui::SmallButton(text.c_str())) {
            actions::begin_capture({.index = index, .slot = k});
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            std::vector<actions::Chord> next = act_step.keys;
            next.erase(next.begin() + k);
            actions::set_keys(index, next);
            ImGui::PopID();
            break;
        }
        ImGui::SameLine();
        ImGui::PopID();
    }
    if (ImGui::SmallButton("+")) {
        actions::begin_capture({.index = index, .slot = static_cast<int>(act_step.keys.size())});
    }
    if (stored_fonts().mono) {
        ImGui::PopFont();
    }
}

} // namespace

void keys_section()
{
    const std::vector<actions::ActStep>& all = actions::get_all();
    gui::text_disabled("Click a key to rebind, + to add, right-click to remove");
    ImGui::SetNextItemWidth(kRebindFieldWidth * ui_scale());
    ImGui::InputTextWithHint("##keysfilter", lang::tr("Filter\xE2\x80\xA6"), keys_filter().data(), sizeof(keys_filter()));
    ImGui::SameLine();
    if (ImGui::SmallButton(lang::tr("Reset all")) && ImGui::GetIO().KeyShift) {
        for (int i = 0; std::cmp_less(i, all.size()); ++i) {
            actions::reset_keys(i);
        }
    }
    if (ImGui::IsItemHovered()) {
        gui::tooltip("Shift+click to reset all keys");
    }
    if (actions::get_capturing()) {
        const actions::ActStep* act_step = actions::get_pull(actions::capturing_index());
        gui::text_colored(kKeyColour, "Press a key for \"%s\" (Esc: cancel)", act_step ? act_step->name.c_str() : "?");
    }
    ImGui::Separator();
    ImGui::BeginChild("##keys");
    if (ImGui::BeginTable("##keytable", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthFixed, kBindingNameColumnWidth * ui_scale());
        ImGui::TableSetupColumn("##keys", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("##reset", ImGuiTableColumnFlags_WidthFixed, kResetColumnWidth * ui_scale());
        std::string category;
        for (int i = 0; std::cmp_less(i, all.size()); ++i) {
            const actions::ActStep& act_step = core::at(all, i);
            if (!act_step.rebindable ||
                actions::fuzzy_score(keys_filter().data(),
                                     act_step.category + " " + act_step.name + " " + actions::get_keys_text(i)) == 0) {
                continue;
            }
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (act_step.category != category) {
                category = act_step.category;
                gui::text_colored(kMuted, "%s", category.c_str());
                ImGui::SameLine();
            }
            ImGui::TextUnformatted(act_step.name.c_str());
            if (ImGui::IsItemHovered() && !act_step.tip.empty()) {
                gui::tooltip("%s", act_step.tip.c_str());
            }
            ImGui::TableNextColumn();
            chord_buttons(act_step, i);
            std::vector<int> clashes = actions::conflicts(i);
            if (!clashes.empty()) {
                ImGui::SameLine();
                gui::text_colored(kClashColour, "also: %s%s", core::at(all, clashes.front()).name.c_str(),
                                   clashes.size() > 1 ? " ..." : "");
            }
            ImGui::TableNextColumn();
            const bool as_default = act_step.keys == act_step.defaults;
            ImGui::BeginDisabled(as_default);
            if (ImGui::SmallButton(lang::tr("Reset"))) {
                actions::reset_keys(i);
            }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                gui::tooltip("Default: %s", actions::format_keys(act_step.defaults).c_str());
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
}

bool row_passes(const nodes::Elem& node, const std::string& name, const char* search)
{
    static std::string last;
    static organize::Filter filter;
    if (last != search) {
        last = search;
        filter = organize::parse_filter(last);
    }
    if (*search == '\0') {
        return true;
    }
    const std::string label = filter.labeled || !filter.text.empty() ? row_label(node.name) : "";
    const bool in_group = !filter.group.empty() && organize::in_group(filter.group, node);
    const bool locked = filter.locked && organize::latched(node.name);
    const bool hidden = filter.hidden && organize::hidden_in_editor(node);
    return organize::row_passes(filter, node.family, name, label, in_group, locked, hidden);
}

std::string row_label(uint32_t name)
{
    const organize::State& state = organize::at_hand();
    return state.labels.empty() ? "" : organize::get_label_of(state, name);
}

// The automatic groups (level_editor_scenery.h: prop pack placements, name families) under the user's: a click selects
// one, right-click makes it a group of the user's (then Ctrl+Shift+G / Ungroup takes it away again).
namespace {

void auto_bunches(const std::vector<scenery::AutoGroup>& autos, const organize::Filter* filter)
{
    for (int i = 0; std::cmp_less(i, autos.size()); ++i) {
        const scenery::AutoGroup& group = core::at(autos, i);
        if ((filter != nullptr) && !organize::group_passes(*filter, group.name)) {
            continue;
        }
        ImGui::PushID(kAutoBunchIdBase + i);
        std::array<char, kBunchTextSize> text{};
        text::format_to(text, "%s  (%d)", group.name.c_str(), static_cast<int>(group.sectors.size()));
        const std::vector<uint32_t> sectors = group.sectors;
        if (ImGui::Selectable(text.data())) {
            get_queue([sectors] {
                SelectionIds ids;
                ids.sectors = sectors;
                set_selection(ids);
            });
        }
        ImGui::SameLine();
        gui::text_disabled("%s", group.pack ? "prop pack" : "family");
        if (ImGui::IsItemHovered()) {
            gui::tooltip("Grouped automatically. Click to select; right-click to make it a group of your own");
        }
        if (ImGui::BeginPopupContextItem("##autogroupmenu")) {
            if (ImGui::MenuItem(lang::tr("Make Group"))) {
                const std::string name = group.name;
                get_queue([sectors, name] {
                    SelectionIds ids;
                    ids.sectors = sectors;
                    set_selection(ids);
                    organize::make_group(name);
                });
            }
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
}

} // namespace

void bunches(const char* search)
{
    const organize::State& state = organize::at_hand();
    const std::vector<scenery::AutoGroup>& autos = scenery::auto_groups();
    // (the Outliner's search: the groups whose names it matches - level_editor_organize.h)
    std::optional<organize::Filter> filter;
    if (*search != '\0') {
        filter = organize::parse_filter(search);
    }
    const auto passes = [&filter](const std::string& name) { return !filter || organize::group_passes(*filter, name); };
    const bool any = std::ranges::any_of(state.groups, [&passes](const organize::GroupSet& group) { return passes(group.name); }) ||
                     std::ranges::any_of(autos, [&passes](const scenery::AutoGroup& group) { return passes(group.name); });
    if (!any) {
        return;
    }
    std::array<char, kBunchHeaderSize> header{};
    text::format_to(header, "Groups###ux3groups");
    const bool open = ImGui::TreeNodeEx(header.data(), ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen);
    ImGui::SameLine();
    gui::text_disabled("%d", static_cast<int>(state.groups.size() + autos.size()));
    if (!open) {
        return;
    }
    for (int i = 0; std::cmp_less(i, state.groups.size()); ++i) {
        const organize::GroupSet& group_set = core::at(state.groups, i);
        if (!passes(group_set.name)) {
            continue;
        }
        ImGui::PushID(i);
        std::array<char, kBunchTextSize> text{};
        text::format_to(text, "%s  (%d)", group_set.name.c_str(), static_cast<int>(group_set.members.size()));
        if (ImGui::Selectable(text.data())) {
            get_queue([i] { organize::select_group(i); });
        }
        if (ImGui::BeginDragDropSource()) {
            // (dropped on the Content Browser: a prefab of the group - level_editor_prefabs.h)
            ImGui::SetDragDropPayload(prefabs::kGroupPayload, &i, sizeof(i));
            gui::text("%s - drop on the Content Browser to make a prefab", group_set.name.c_str());
            ImGui::EndDragDropSource();
        }
        if (ImGui::IsItemHovered()) {
            gui::tooltip("Click to select; right-click for options");
        }
        if (ImGui::BeginPopupContextItem("##groupmenu")) {
            if (ImGui::MenuItem(lang::tr("Add Selection"))) {
                get_queue([i] { organize::add_to_group(i); });
            }
            if (ImGui::MenuItem(lang::tr("Rename..."))) {
                labels().rename_group_ = i;
                text::format_to(labels().rename_text_, "%s", group_set.name.c_str());
                labels().rename_asked_ = true;
            }
            if (ImGui::MenuItem(lang::tr("Create Prefab from Group..."))) {
                prefabs::ask_create(i);
            }
            if (ImGui::MenuItem(lang::tr("Ungroup"))) {
                get_queue([i] { organize::delete_group(i); });
            }
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    auto_bunches(autos, filter ? &*filter : nullptr);
    ImGui::TreePop();
}

float toggles_width()
{
    const float glyph = ImGui::CalcTextSize("W").x;
    return (kToggleCount * (glyph + (kToggleGap * ui_scale()))) + (kToggleGap * ui_scale());
}

void row_toggles(const nodes::Elem& node, float x)
{
    const bool hidden = organize::hidden_in_editor(node);
    const bool locked = organize::latched(node.name);
    const bool selectable = organize::get_selectable(node);
    struct FlipOver {
        const char* on;
        const char* off;
        bool state;
        const char* tip;
    };
    const std::array<FlipOver, 3> toggles = {{
        {.on = "\xE2\x80\xA2", .off = "-", .state = !hidden, .tip = "Visible in editor"},
        {.on = "L", .off = "L", .state = locked, .tip = "Locked against changes"},
        {.on = "S", .off = "S", .state = selectable, .tip = "Selectable in the view"},
    }};
    const float step = ImGui::CalcTextSize("W").x + (6.0F * ui_scale());
    for (int tab = 0; tab < 3; ++tab) {
        ImGui::SameLine(x + (kToggleGap * ui_scale()) + (step * static_cast<float>(tab)));
        const FlipOver& toggle = core::at(toggles, tab);
        // (lit when on: the lock orange; the eye and selectable light; off: dim)
        ImGui::PushID(tab);
        ImVec4 text_colour = kToggleOffColour;
        if (toggle.state) {
            text_colour = tab == 1 ? kLockOnColour : kToggleOnColour;
        }
        ImGui::PushStyleColor(ImGuiCol_Text, text_colour);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0F, 0.0F, 0.0F, 0.0F));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(kToggleFramePadding * ui_scale(), 0.0F));
        const bool clicked = ImGui::SmallButton(toggle.state ? toggle.on : toggle.off);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered()) {
            gui::tooltip("%s", toggle.tip);
        }
        if (clicked) {
            const nodes::Elem& copy = node;
            const bool value = !toggle.state;
            if (tab == 0) {
                get_queue([copy, value] { organize::set_hidden_in_editor(copy, !value); });
            } else if (tab == 1) {
                get_queue([copy, value] { organize::set_locked(copy.name, value); });
            } else {
                get_queue([copy, value] { organize::set_selectable(copy, value); });
            }
        }
        ImGui::PopID();
    }
}

void row_menu(const nodes::Elem& node)
{
    if (!ImGui::BeginPopupContextItem("##rowmenu")) {
        return;
    }
    current_heading(nodes::caption(node.name).c_str());
    ImGui::Separator();
    if (ImGui::MenuItem(lang::tr("Label..."))) {
        labels().label_for_ = node.name;
        text::format_to(labels().label_text_, "%s", row_label(node.name).c_str());
        labels().label_asked_ = true;
    }
    const nodes::Elem& copy = node;
    const bool hidden = organize::hidden_in_editor(node);
    const bool locked = organize::latched(node.name);
    const bool selectable = organize::get_selectable(node);
    if (ImGui::MenuItem(lang::tr("Hidden in Editor"), nullptr, hidden)) {
        get_queue([copy, hidden] { organize::set_hidden_in_editor(copy, !hidden); });
    }
    if (ImGui::MenuItem(lang::tr("Locked"), nullptr, locked)) {
        get_queue([copy, locked] { organize::set_locked(copy.name, !locked); });
    }
    if (ImGui::MenuItem(lang::tr("Selectable"), nullptr, selectable)) {
        get_queue([copy, selectable] { organize::set_selectable(copy, !selectable); });
    }
    ImGui::Separator();
    if (ImGui::MenuItem(lang::tr("Group Selection..."), actions::get_keys_text(actions::kMakeGroup).c_str())) {
        labels().group_asked_ = true;
    }
    const organize::State& state = organize::at_hand();
    if (!state.groups.empty() && ImGui::BeginMenu(lang::tr("Add Selection to"))) {
        for (int i = 0; std::cmp_less(i, state.groups.size()); ++i) {
            if (ImGui::MenuItem(core::at(state.groups, i).name.c_str())) {
                get_queue([i] { organize::add_to_group(i); });
            }
        }
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem(lang::tr("Create Prefab from Selection..."))) {
        prefabs::ask_create(-1);
    }
    if (ImGui::MenuItem(lang::tr("Select Similar..."), actions::get_keys_text(actions::kSelectSimilar).c_str())) {
        get_queue([] { actions::fire_off(actions::kSelectSimilar); });
    }
    ImGui::EndPopup();
}

std::string take_outliner_search() { return organize::take_outliner_search(); }

namespace {

// The clipboard (Ctrl+Shift+C / Ctrl+Shift+V): copy the transform and fields, paste either.
void clipboard_section(bool any)
{
    ImGui::BeginDisabled(!any);
    if (ImGui::SmallButton(lang::tr("Copy Transform and Fields"))) {
        get_queue([] {
            std::string message;
            clip::copy_props(&message);
            show_message(message);
        });
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        gui::tooltip("%s", actions::get_keys_text(actions::kCopyProps).c_str());
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!any || !clip::have_transform());
    if (ImGui::SmallButton(lang::tr("Paste Transform"))) {
        get_queue([] {
            std::string message;
            clip::paste_transform(&message);
            show_message(message);
        });
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        gui::tooltip("%s", actions::get_keys_text(actions::kPasteTransform).c_str());
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!any || clip::field_count() == 0);
    if (ImGui::SmallButton(lang::tr("Paste fields"))) {
        get_queue([] {
            std::string message;
            clip::paste_fields(&message);
            show_message(message);
        });
    }
    ImGui::EndDisabled();
    gui::text_disabled("Copied: %s", clip::describe().c_str());
}

// A field every selected node has and can edit: its key, kind, text, and whether they disagree.
struct Shared {
    uint32_t key{};
    fields::Kind kind{};
    std::string text;
    bool mixed{};
};

// The fields every selected node has and can edit; a value where they agree, "mixed" where not.
std::vector<Shared> shared_fields_of(const std::vector<uint32_t>& nodes)
{
    std::vector<std::vector<fields::Row>> rows;
    rows.reserve(nodes.size());
    for (const uint32_t id : nodes) {
        rows.push_back(fields::rows_of(core::at(nodes::get_all(), nodes::get_find(id))));
    }
    std::vector<Shared> shared;
    for (const fields::Row& row : rows.front()) {
        if (!row.editable || row.key == fields::key_pos() || row.key == fields::key_angles() ||
            row.key == fields::key_links()) {
            continue;
        }
        const std::string text = fields::get_format(row.value, fields::get_name_of);
        bool all = true;
        bool mixed = false;
        for (size_t node_index = 1; node_index < rows.size() && all; ++node_index) {
            auto it = std::find_if(core::at(rows, node_index).begin(), core::at(rows, node_index).end(),
                                   [&](const fields::Row& candidate_row) { return candidate_row.key == row.key; });
            all = it != core::at(rows, node_index).end() && it->editable && it->value.kind == row.value.kind;
            mixed = mixed || (all && !fields::same_value(it->value, row.value));
        }
        if (all) {
            shared.push_back({.key = row.key, .kind = row.value.kind, .text = text, .mixed = mixed});
        }
    }
    return shared;
}

// A shared field's row: its name, and its value typed in - set on every selected node with Enter.
void shared_field_row(const Shared& shared_field, size_t row_index, const std::vector<uint32_t>& nodes)
{
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    gui::text_disabled("%s", fields::get_name_text(shared_field.key, fields::get_name_of).c_str());
    ImGui::TableNextColumn();
    ImGui::PushID(static_cast<int>(shared_field.key));
    SharedEdit& edit = core::at(shared_view().shared_, row_index);
    const ImGuiID id = ImGui::GetID("##value");
    // (the value shown afresh unless it's being typed in)
    if (shared_view().shared_active_ != id || edit.key != shared_field.key) {
        edit.key = shared_field.key;
        text::format_to(edit.text, "%s", shared_field.mixed ? "" : shared_field.text.c_str());
    }
    ImGui::SetNextItemWidth(-1.0F);
    if (stored_fonts().mono) {
        ImGui::PushFont(stored_fonts().mono);
    }
    const bool enter = ImGui::InputTextWithHint("##value", shared_field.mixed ? "mixed" : "", edit.text.data(),
                                                sizeof(edit.text), ImGuiInputTextFlags_EnterReturnsTrue);
    if (stored_fonts().mono) {
        ImGui::PopFont();
    }
    if (ImGui::IsItemActive()) {
        shared_view().shared_active_ = id;
    } else if (shared_view().shared_active_ == id) {
        shared_view().shared_active_ = 0;
    }
    if (ImGui::IsItemHovered()) {
        gui::tooltip("%s - %s", fields::kind_name(shared_field.kind),
                     shared_field.mixed ? "mixed values" : "same on all");
    }
    if (enter) {
        FieldSet set;
        set.key = shared_field.key;
        set.kind = static_cast<int>(shared_field.kind);
        set.text = edit.text.data();
        const std::vector<uint32_t>& targets = nodes;
        get_queue(([targets, set] {
            std::string message;
            const int count = set_fields_on_nodes(targets, {set}, "Field (all selected)", &message);
            show_message(count ? "Set on " + std::to_string(count) + " nodes" +
                                     (message.empty() ? "" : " (" + message + ")")
                               : "Not set: " + message);
        }));
        shared_view().shared_active_ = 0;
    }
    ImGui::PopID();
}

} // namespace

void inspector_section(const ui::ShapeMesh& model)
{
    (void)model;
    const SelectionIds selection_ids = current_selection();
    const bool any = !selection_ids.objects.empty() || !selection_ids.sectors.empty() || !selection_ids.nodes.empty();
    ImGui::Spacing();
    // The clipboard (Ctrl+Shift+C / Ctrl+Shift+V).
    if (ImGui::CollapsingHeader(lang::tr("Copy / paste###ux3clip"))) {
        clipboard_section(any);
    }
    // Several selected: their shared fields.
    std::vector<uint32_t> nodes;
    for (const uint32_t id : selection_ids.objects.empty() ? selection_ids.sectors : selection_ids.objects) {
        if (nodes::get_find(id) >= 0 && nodes.size() < kMaxMultiSelect) {
            nodes.push_back(id);
        }
    }
    if (nodes.size() < 2) {
        return;
    }
    std::array<char, kMultiHeaderSize> header{};
    text::format_to(header, "Shared fields (%s)###ux3multi", level_editor::counted(static_cast<std::size_t>(nodes.size()), "node", "nodes").c_str());
    if (!ImGui::CollapsingHeader(header.data())) {
        return;
    }
    // (the fields every selected node has and can edit; a value where they agree, "mixed" where not)
    const std::vector<Shared> shared = shared_fields_of(nodes);
    if (shared.empty()) {
        gui::text_disabled("No shared editable fields");
        return;
    }
    gui::text_disabled("Applies to all %d", static_cast<int>(nodes.size()));
    if (!ImGui::BeginTable("##shared", 2, ImGuiTableFlags_SizingFixedFit)) {
        return;
    }
    ImGui::TableSetupColumn("##k", ImGuiTableColumnFlags_WidthFixed, kFieldColumnWidth * ui_scale());
    ImGui::TableSetupColumn("##v", ImGuiTableColumnFlags_WidthStretch);
    if (shared_view().shared_.size() != shared.size()) {
        shared_view().shared_.assign(shared.size(), SharedEdit{});
    }
    for (size_t i = 0; i < shared.size(); ++i) {
        shared_field_row(core::at(shared, i), i, nodes);
    }
    ImGui::EndTable();
}

void remember_sections()
{
    ImGuiWindow* window = ImGui::FindWindowByName("Inspector");
    if (!window) {
        return;
    }
    if (!sections().sections_loaded_ || sections().sections_window_ != window->ID) {
        sections().sections_loaded_ = true;
        sections().sections_window_ = window->ID;
        for (int i = 0; i < kSectionCount; ++i) {
            const int value = config_int("editor_sections", std::next(core::at(kSections, i), 3), -1);
            core::at(sections().section_state_, i) = value;
            if (value == 0 || value == 1) {
                window->StateStorage.SetInt(window->GetID(core::at(kSections, i)), value);
            }
        }
        return;
    }
    for (int i = 0; i < kSectionCount; ++i) {
        const int value = window->StateStorage.GetInt(window->GetID(core::at(kSections, i)), -1);
        if (value < 0 || value == core::at(sections().section_state_, i)) {
            continue;
        }
        core::at(sections().section_state_, i) = value;
        config_set_int("editor_sections", std::next(core::at(kSections, i), 3), (value != 0) ? 1 : 0);
    }
}

} // namespace frontend::level_editor::ux3
