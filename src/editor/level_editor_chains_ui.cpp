// NOT ORIGINAL - the level editor's Inspector section for chains (ours; level_editor_chains.h, level_editor_ui.h): a
// rail's / path's point's operations, a rail's terrain, a ped's / car's path. Only ImGui's own API here.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <utility>
#include <array>

#include "base/core/checksums.h"
#include "base/core/enum_ops.h"
#include "editor/level_editor_chains.h"
#include "editor/level_editor_lang.h"
#include "editor/level_editor_ui.h"
#include "imgui.h"
#include "base/core/checked_index.h"
#include "editor/level_editor_gui_text.h"
#include "editor/level_editor_ui_theme.h"
#include "base/maths/maths.h"

namespace frontend::level_editor::ui {

namespace {

constexpr float kSpeedFixedScale = 10000.0F; // a rail's speed factor in the request's fixed-point (4 decimals)
constexpr float kSpeedFieldWidth = 110.0F;
constexpr float kSpeedDragStep = 0.05F; // percent a drag moves the speed field

} // namespace

namespace {

// A request's operation and its argument.
struct AskArgs {
    chains::ChainOp op = chains::ChainOp::kCancel;
    uint32_t arg = 0;
};

void get_ask(std::vector<Request>* requests, AskArgs ask)
{
    const auto op = ask.op;
    const auto arg = ask.arg;
    Request request = {.kind = Request::Kind::kChainOp};
    request.value = core::to_underlying(op);
    request.id = arg;
    requests->push_back(request);
}

// A button that can be off (its tooltip says what it does, or why not).
void op_button(const char* label, bool can, const char* what, const char* why_not, std::vector<Request>* requests,
               chains::ChainOp op)
{
    ImGui::BeginDisabled(!can);
    if (ImGui::Button(lang::tr(label))) {
        get_ask(requests, {.op = op});
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        gui::tooltip("%s", can ? what : why_not);
    }
}

// "TERRAIN_GRINDMETAL" -> "Metal" (the list's labels).
std::string terrain_label(const std::string& name)
{
    const std::string prefix = "TERRAIN_GRIND";
    std::string label = name.starts_with(prefix) ? name.substr(prefix.size()) : name;
    for (size_t i = 1; i < label.size(); ++i) {
        core::at(label, i) = static_cast<char>(core::at(label, i) >= 'A' && core::at(label, i) <= 'Z' ? core::at(label, i) - 'A' + 'a' : core::at(label, i));
    }
    return label;
}

} // namespace

namespace {

// A ped's or car's path: where it starts, Assign Path... / No path.
void object_path_section(const chains::View& chain, std::vector<Request>* requests)
{
    ImGui::SeparatorText("Path");
    if (chain.path_start_.empty()) {
        gui::text_disabled("No path");
    } else {
        gui::text("Starts at %s", chain.path_start_.c_str());
    }
    if (ImGui::Button("Assign Path...")) {
        get_ask(requests, {.op = chains::ChainOp::kAssignArm});
    }
    if (ImGui::IsItemHovered()) {
        gui::tooltip("Click the first waypoint in the view");
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(chain.path_start_.empty());
    if (ImGui::Button("No path")) {
        get_ask(requests, {.op = chains::ChainOp::kUnassign});
    }
    ImGui::EndDisabled();
    if (chain.waiting) {
        gui::text_colored(ui_theme::kWarningColour, "%s", chain.waiting);
    }
}

// A ladder: its facing turned, reverted; the ladder deleted.
void ladder_section(const chains::View& chain, std::vector<Request>* requests)
{
    // (phase 4b: turned and deleted whole; its foot / top moved as points - L off)
    gui::text("Facing %.0f\xC2\xB0%s", static_cast<double>(chain.facing_degrees_), chain.turned ? " (turned)" : "");
    if (ImGui::IsItemHovered()) {
        gui::tooltip("Direction the skater faces when climbing");
    }
    if (ImGui::Button("Turn Left")) {
        get_ask(requests, {.op = chains::ChainOp::kTurn, .arg = static_cast<uint32_t>(-1)});
    }
    ImGui::SameLine();
    if (ImGui::Button("Turn Right")) {
        get_ask(requests, {.op = chains::ChainOp::kTurn, .arg = 1U});
    }
    ImGui::SameLine();
    op_button("Revert Facing", chain.turned, "Restore original facing", "Already original", requests,
              chains::ChainOp::kFacingHome);
    op_button("Delete Ladder", chain.can_delete_, "Delete the ladder  (Del)", "", requests, chains::ChainOp::kDelete);
    gui::text_disabled("Turn off Whole Ladder to move the foot or top");
    if (chain.waiting) {
        gui::text_colored(ui_theme::kWarningColour, "%s", chain.waiting);
    }
}

// A rail's terrain, for the whole chain.
void terrain_combo(const chains::View& chain, const char* noun, std::vector<Request>* requests)
{
    const std::string current = chain.terrain >= 0 && std::cmp_less(chain.terrain, chain.terrains.size())
                                    ? terrain_label(core::at(chain.terrains, chain.terrain))
                                    : std::string("(other)");
    ImGui::SetNextItemWidth(-1.0F);
    if (ImGui::BeginCombo("##terrain", ("Terrain: " + current).c_str())) {
        for (int i = 0; std::cmp_less(i, chain.terrains.size()); ++i) {
            if (ImGui::Selectable(terrain_label(core::at(chain.terrains, i)).c_str(), i == chain.terrain)) {
                get_ask(requests, {.op = chains::ChainOp::kTerrain,
                                   .arg = checksums::hash_from_text(core::at(chain.terrains, i).c_str())});
            }
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) {
        gui::tooltip("Grind sound and sparks for the whole %s", noun);
    }
}

// A rail's trick object and grinding on flat ground.
void rail_flags(const chains::View& chain, std::vector<Request>* requests)
{
    // (phase 4b: trick objects, grinding on flat ground - level_editor_chains.h)
    bool trick = chain.trick_object_;
    ImGui::BeginDisabled(!chain.can_trick_object_);
    if (ImGui::Checkbox("Trick Object", &trick)) {
        get_ask(requests, {.op = chains::ChainOp::kTrickObject, .arg = trick ? 1U : 0U});
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        gui::tooltip("%s", chain.can_trick_object_ ? "Counts as a trick object for scoring and graffiti"
                                                   : "Original rails keep their setting");
    }
    if (chain.trick_object_ && !chain.cluster.empty()) {
        ImGui::SameLine();
        gui::text_disabled("cluster %s", chain.cluster.c_str());
    }
    bool flat = chain.grind_flat_;
    if (ImGui::Checkbox("Grind on Flat Ground", &flat)) {
        get_ask(requests, {.op = chains::ChainOp::kGrindFlat, .arg = flat ? 1U : 0U});
    }
    if (ImGui::IsItemHovered()) {
        gui::tooltip("Allow grinding where ground is level with the rail (this game only)");
    }
}

// A ledge's side to hang from.
void ledge_hang(const chains::View& chain, std::vector<Request>* requests)
{
    // (the feature map: a ledge's side to hang from - THUG2's HangLeft / HangRight flags, the whole ledge)
    static const std::array<const char*, 3> kSides = {{"Auto", "Left", "Right"}};
    int side = chain.hang >= 0 && chain.hang <= 2 ? chain.hang : 0;
    ImGui::BeginDisabled(!chain.added);
    if (ImGui::Combo("Hang from", &side, kSides.data(), 3) && side != chain.hang) {
        get_ask(requests, {.op = chains::ChainOp::kHang, .arg = static_cast<uint32_t>(side)});
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        gui::tooltip("%s", chain.added ? "Side the skater hangs from" : "Original ledges keep their setting");
    }
    gui::text_disabled("Hang and shimmy ledge");
}

// A rail's speed-up: this point's segment, or the whole rail.
void rail_speed(const chains::View& chain, std::vector<Request>* requests)
{
    // (the feature map: a speed-up - THAW's RailAccelerate - on this point's segment, or the whole rail)
    if (chain.level_speed_) {
        gui::text_disabled("Original speed-up: +%.1f%% per frame", static_cast<double>(chain.level_rate_ * 100.0F));
    }
    bool on = chain.speed > 0.0F;
    if (ImGui::Checkbox("Speed-up", &on)) {
        get_ask(requests,
                {.op = chains::ChainOp::kSpeed,
                 .arg = on ? maths::round_non_negative<uint32_t>(chains::kSpeedDefault * kSpeedFixedScale) : 0U});
    }
    if (ImGui::IsItemHovered()) {
        gui::tooltip("Speed up the skater while grinding uphill");
    }
    if (on) {
        static float s_percent = -1.0F;
        float percent = s_percent >= 0.0F ? s_percent : chain.speed * 100.0F;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(kSpeedFieldWidth);
        if (ImGui::DragFloat("##speed", &percent, kSpeedDragStep, chains::kSpeedMin * 100.0F,
                             chains::kSpeedMax * 100.0F, "Boost %.1f%%", ImGuiSliderFlags_AlwaysClamp)) {
            s_percent = percent;
        }
        if (ImGui::IsItemDeactivatedAfterEdit() && s_percent >= 0.0F) {
            get_ask(requests,
                    {.op = chains::ChainOp::kSpeed, .arg = maths::round_non_negative<uint32_t>(s_percent * 100.0F)});
            s_percent = -1.0F;
        } else if (!ImGui::IsItemActive()) {
            s_percent = -1.0F;
        }
        if (ImGui::IsItemHovered()) {
            gui::tooltip("Speed gain per frame (typical: 2-10%%)");
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Whole rail")) {
            get_ask(requests, {.op = chains::ChainOp::kSpeedRail,
                               .arg = maths::round_non_negative<uint32_t>(chain.speed * kSpeedFixedScale)});
        }
        if (ImGui::IsItemHovered()) {
            gui::tooltip("Apply to the whole rail");
        }
    } else if (chain.points > 1) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear Whole Rail")) {
            get_ask(requests, {.op = chains::ChainOp::kSpeedRail, .arg = 0U});
        }
    }
}

} // namespace

void chain_section(const chains::View& chain, std::vector<Request>* requests)
{
    if (!chain.show) {
        return;
    }
    if (chain.object) {
        object_path_section(chain, requests);
        return;
    }
    const char* noun = "rail";
    const char* title = "Rail";
    if (chain.path) {
        noun = "path";
        title = "Path";
    } else if (chain.ladder) {
        noun = "ladder";
        title = "Ladder";
    } else if (chain.ledge) {
        noun = "ledge";
        title = "Ledge";
    }
    ImGui::SeparatorText(title);
    gui::text("%d point%s%s", chain.points, chain.points == 1 ? "" : "s", chain.added ? " (added)" : "");
    if (!chain.prev.empty()) {
        gui::text_disabled("after %s", chain.prev.c_str());
    }
    if (!chain.next.empty()) {
        gui::text_disabled("before %s", chain.next.c_str());
    }
    if (!chain.why.empty()) {
        gui::text_wrapped("%s", chain.why.c_str());
        return;
    }
    if (chain.ladder) {
        ladder_section(chain, requests);
        return;
    }
    op_button("Insert", chain.can_insert_, "Insert a point after this one  (Insert)", "Last point: use Extend",
              requests, chains::ChainOp::kInsert);
    ImGui::SameLine();
    op_button("Delete", chain.can_delete_, "Delete this point  (Del)", "", requests, chains::ChainOp::kDelete);
    ImGui::SameLine();
    op_button("Extend", chain.can_extend_, "Draw more points from this end  (End)", "Select an end point", requests,
              chains::ChainOp::kExtend);
    op_button("Link To...", chain.can_link_, "Link to another chain's end  (J)", "Select an end point", requests,
              chains::ChainOp::kLinkArm);
    ImGui::SameLine();
    op_button("Unlink", chain.can_unlink_, "Split the chain after this point  (U)", "No next point", requests,
              chains::ChainOp::kUnlink);
    ImGui::SameLine();
    op_button("Reverse", true, "Turn the whole chain round", "", requests, chains::ChainOp::kReverse);
    if (chain.rail && !chain.terrains.empty()) {
        terrain_combo(chain, noun, requests);
    }
    if (chain.rail) {
        rail_flags(chain, requests);
    }
    if (chain.ledge) {
        ledge_hang(chain, requests);
    }
    if (chain.rail) {
        rail_speed(chain, requests);
    }
    if (chain.waiting) {
        gui::text_colored(ui_theme::kWarningColour, "%s", chain.waiting);
    }
}

} // namespace frontend::level_editor::ui
