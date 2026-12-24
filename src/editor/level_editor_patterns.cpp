// NOT ORIGINAL - the level editor's pattern duplicates (ours; see level_editor_patterns.h).

#include "editor/level_editor_patterns.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

#include "imgui.h"

#include "base/core/checked_index.h"
#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "editor/level_editor.h"
#include "editor/level_editor_gui_text.h"
#include "editor/level_editor_hud.h"
#include "editor/level_editor_internal.h"
#include "editor/level_editor_lang.h"
#include "editor/level_editor_make_rules.h"
#include "editor/level_editor_modules.h"
#include "editor/level_editor_transform.h"
#include "editor/level_editor_ux3.h"
#include "platform/run_log.h"

namespace frontend::level_editor::patterns {
namespace {

namespace mr = make_rules;

constexpr float kWindowWidth = 300.0F;
constexpr float kWholeTurn = 360.0F;
constexpr int kDefaultCount = 4;
constexpr float kDefaultSpacing = 200.0F;

enum class Op : uint8_t { kNone, kArray, kRadial, kMirrorX, kMirrorZ };

struct PatternState {
    Op pending = Op::kNone;
    bool window_open = false;
    int tab = 0; // 0 array, 1 radial
    int count = kDefaultCount;
    std::array<float, 3> offset = {kDefaultSpacing, 0.0F, 0.0F};
    float degrees = kWholeTurn;
    std::array<float, 2> centre = {};
    std::string result;
};

PatternState& pattern_state()
{
    static core::NoDestroy<PatternState> state;
    return state.get();
}

bool nothing_selected(const edit::Selected& selected) { return selected.kind == edit::Kind::kNone || selected.ids.empty(); }

// The source's copies made at `places` (each a Ctrl+D from the source with its own repeat step), one undo step, the
// copies selected. "" when done, else why not.
std::string make_copies(const std::vector<mr::CopyPlace>& places, const char* label)
{
    const edit::Selected source = edit::get_selection();
    if (nothing_selected(source) || source.kind == edit::Kind::kWall) {
        return "Select something to copy";
    }
    if (edit::refuses_change()) {
        return "Locked";
    }
    const V3 pos = internal::selection_pos();
    const size_t depth = edit::deepness();
    edit::Selected made{.kind = source.kind, .ids = {}};
    for (const mr::CopyPlace& place : places) {
        edit::choose_one(source);
        xform::RepeatStep step;
        step.offset = mr::unturned_offset(pos, place);
        step.turn = place.turn;
        const size_t before = edit::deepness();
        edit::get_duplicate(&step);
        if (edit::deepness() == before) {
            break; // (nothing copied: said by the duplicate)
        }
        const edit::Selected copies = edit::get_selection();
        made.ids.insert(made.ids.end(), copies.ids.begin(), copies.ids.end());
    }
    if (made.ids.empty()) {
        return "Couldn't copy";
    }
    edit::fold_labelled(depth, label);
    // (a node's copies: the last one selected - nodes are selected one at a time)
    if (made.kind == edit::Kind::kElem) {
        made.ids = {made.ids.back()};
    }
    edit::choose_one(made);
    get_log("level editor: %s - %d copies", label, static_cast<int>(places.size()));
    return {};
}

// The selection's mirror image across the vertical plane through its middle facing `axis`: each piece copied in place,
// then put at its reflected place and turned to its mirrored heading. One undo step "Mirror".
std::string make_mirror(int axis)
{
    const edit::Selected source = edit::get_selection();
    if (nothing_selected(source) || source.kind == edit::Kind::kWall) {
        return "Select something to mirror";
    }
    if (edit::refuses_change()) {
        return "Locked";
    }
    const V3 middle = edit::current_centre();
    const size_t depth = edit::deepness();
    const size_t before = edit::deepness();
    xform::RepeatStep in_place; // (offset 0: each copy where its source is)
    edit::get_duplicate(&in_place);
    if (edit::deepness() == before) {
        return "Couldn't copy";
    }
    const edit::Selected copies = edit::get_selection();
    int true_mirrors = 0;
    int laid_out = 0;
    for (const uint32_t id : copies.ids) {
        edit::choose_one({.kind = copies.kind, .ids = {id}});
        const V3 pos = internal::selection_pos();
        const float heading = internal::selection_heading();
        edit::get_begin();
        // (round EDMAKE2: scenery is its mirror image - meshes and collision wound the other way; objects - a model
        // shared by every object of it - and nodes are laid out as the mirror's: reflected place, mirrored heading)
        const int mirrored = copies.kind == edit::Kind::kScenery ? edit::mirror_scenery(middle, axis) : 0;
        if (mirrored > 0) {
            ++true_mirrors;
        } else {
            edit::turn_by(mr::mirror_heading(heading, axis) - heading); // (turned first: the place then exactly the mirror's)
            edit::place_at(mr::mirror_place(pos, middle, axis));
            ++laid_out;
        }
        edit::get_end();
    }
    edit::fold_labelled(depth, "Mirror");
    edit::choose_one(copies);
    get_log("level editor: mirrored across %c = %.1f - %d piece(s): %d mirror image(s), %d laid out as the mirror's",
            axis == 0 ? 'x' : 'z', static_cast<double>(axis == 0 ? middle.x : middle.z), static_cast<int>(copies.ids.size()),
            true_mirrors, laid_out);
    return {};
}

std::string run(Op op)
{
    PatternState& state = pattern_state();
    const V3 pos = internal::selection_pos();
    switch (op) {
    case Op::kArray:
        return make_copies(mr::array_places(pos, {.x = state.offset.at(0), .y = state.offset.at(1), .z = state.offset.at(2)}, state.count),
                           "Array");
    case Op::kRadial:
        return make_copies(mr::radial_places(pos, {.x = state.centre.at(0), .y = pos.y, .z = state.centre.at(1)}, state.count,
                                             state.degrees),
                           "Radial");
    case Op::kMirrorX:
        return make_mirror(0);
    case Op::kMirrorZ:
        return make_mirror(2);
    case Op::kNone:
        break;
    }
    return {};
}

void say(const std::string& why, const char* done)
{
    pattern_state().result = why.empty() ? done : why;
    hud::get_message(pattern_state().result, hud::kShortMessageSeconds);
}

const char* done_text(Op op)
{
    switch (op) {
    case Op::kArray:
        return "Array made";
    case Op::kRadial:
        return "Radial made";
    case Op::kMirrorX:
    case Op::kMirrorZ:
        return "Mirrored";
    case Op::kNone:
        break;
    }
    return "";
}

void open_on(int tab)
{
    PatternState& state = pattern_state();
    state.window_open = true;
    state.tab = tab;
    state.result.clear();
    const V3 at = edit::cursor_point();
    state.centre = {at.x, at.z};
}

} // namespace

void tick()
{
    PatternState& state = pattern_state();
    const Op op = state.pending;
    state.pending = Op::kNone;
    if (op != Op::kNone) {
        say(run(op), done_text(op));
    }
}

void menu_items()
{
    if (ImGui::MenuItem(lang::tr("Array..."))) {
        open_on(0);
    }
    if (ImGui::MenuItem(lang::tr("Radial..."))) {
        open_on(1);
    }
    if (ImGui::MenuItem(lang::tr("Mirror X"))) {
        pattern_state().pending = Op::kMirrorX;
    }
    if (ImGui::MenuItem(lang::tr("Mirror Z"))) {
        pattern_state().pending = Op::kMirrorZ;
    }
}

void window(const ux3::Fonts& fonts)
{
    PatternState& state = pattern_state();
    if (!state.window_open || !live_now()) {
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(kWindowWidth * fonts.scale, 0.0F), ImGuiCond_Appearing);
    if (!ImGui::Begin(lang::tr("Pattern"), &state.window_open, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }
    if (ImGui::BeginTabBar("##pattern")) {
        if (ImGui::BeginTabItem(lang::tr("Array"), nullptr, state.tab == 0 ? ImGuiTabItemFlags_SetSelected : 0)) {
            ImGui::InputInt(lang::tr("Copies"), &state.count);
            ImGui::InputFloat3(lang::tr("Offset"), state.offset.data(), "%.0f");
            if (ImGui::Button(lang::tr("Make Array"))) {
                state.pending = Op::kArray;
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(lang::tr("Radial"), nullptr, state.tab == 1 ? ImGuiTabItemFlags_SetSelected : 0)) {
            ImGui::InputInt(lang::tr("Copies"), &state.count);
            ImGui::InputFloat(lang::tr("Degrees"), &state.degrees, 0.0F, 0.0F, "%.0f");
            ImGui::InputFloat2(lang::tr("Centre X Z"), state.centre.data(), "%.0f");
            if (ImGui::Button(lang::tr("Use Cursor"))) {
                const V3 at = edit::cursor_point();
                state.centre = {at.x, at.z};
            }
            ImGui::SameLine();
            if (ImGui::Button(lang::tr("Make Radial"))) {
                state.pending = Op::kRadial;
            }
            ImGui::EndTabItem();
        }
        state.tab = -1; // (chosen once, as the window opened)
        ImGui::EndTabBar();
    }
    state.count = std::clamp(state.count, 1, mr::kMostCopies);
    if (!state.result.empty()) {
        gui::text_disabled("%s", state.result.c_str());
    }
    ImGui::End();
}

std::string automation(const std::vector<std::string>& words)
{
    // (words: "pattern", the verb, its arguments)
    PatternState& state = pattern_state();
    auto number = [&](std::size_t at) { return words.size() > at ? std::strtof(words.at(at).c_str(), nullptr) : 0.0F; };
    const std::string verb = words.size() > 1 ? words.at(1) : std::string();
    Op op = Op::kNone;
    if (verb == "array" && words.size() > 5) {
        state.count = std::clamp(static_cast<int>(number(2)), 1, mr::kMostCopies);
        state.offset = {number(3), number(4), number(5)};
        op = Op::kArray;
    } else if (verb == "radial" && words.size() > 5) {
        state.count = std::clamp(static_cast<int>(number(2)), 1, mr::kMostCopies);
        state.degrees = number(3);
        state.centre = {number(4), number(5)};
        op = Op::kRadial;
    } else if (verb == "mirror" && words.size() > 2) {
        op = words.at(2) == "z" ? Op::kMirrorZ : Op::kMirrorX;
    } else {
        return "error: fe editor pattern array <count> <dx> <dy> <dz> | radial <count> <degrees> <cx> <cz> | mirror x|z";
    }
    const std::string why = run(op);
    const edit::Selected selected = edit::get_selection();
    std::string ids;
    for (const uint32_t id : selected.ids) {
        ids += text::format(" %08X", id);
    }
    return why.empty() ? "ok " + std::to_string(selected.ids.size()) + " selected:" + ids : "error: " + why;
}

} // namespace frontend::level_editor::patterns
