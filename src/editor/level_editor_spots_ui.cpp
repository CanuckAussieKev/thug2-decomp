// NOT ORIGINAL - the level editor's Inspector rows for a restart's types (ours; the feature map - level_editor_ui.h; every
// type since round EDSETS): a restart whose restart_types has Horse is one of the spots a HORSE game sends the skaters
// to, Player1 / Player2 where one / two players start, KingOfTheHill, CTF, Team, MultiPlayer and Generic where those
// games put them (GameObjects::get_restart_nodes 0x0046B6C0 reads the node's restart_types each time it's asked - live).
// Each checkbox adds / takes out its type through the Inspector's own field edit (a kFieldSet of restart_types: one undo
// step, the `set` record's f.restart_types=, put back by Home / Reset level - an added restart's in its `node` record). The H badge on the gizmo is drawn with the spawns (level_editor.cpp). Only ImGui's API here.

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>
#include <utility>

#include "editor/level_editor_fields.h"
#include "editor/level_editor_lang.h"
#include "base/core/enum_ops.h"
#include "editor/level_editor_names.h"
#include "editor/level_editor_nodes.h"
#include "editor/level_editor_ui.h"
#include "engine/script/param_struct.h"
#include "imgui.h"
#include "base/core/checked_index.h"
#include "editor/level_editor_gui_text.h"

namespace frontend::level_editor::ui {

void spawn_section(int node_index, std::vector<Request>* requests)
{
    const std::vector<nodes::Elem>& all = nodes::get_all();
    if (node_index < 0 || std::cmp_greater_equal(node_index, all.size())) {
        return;
    }
    const nodes::Elem& node = core::at(all, node_index);
    if (node.family != nodes::Family::kSpawn || node.hidden) {
        return;
    }
    // (the restart_types as the node has them now, in order)
    std::vector<uint32_t> types;
    if (script::Struct* structure = nodes::struct_of(node)) {
        script::Array* list = nullptr;
        if (structure->fetch_list(fields::key_restart_types(), &list, 0) && list) {
            for (uint32_t i = 0; i < list->extent(); ++i) {
                types.push_back(list->fetch_part(i));
            }
        }
    }
    // (EDSETS, F5) every restart type the game reads, each a checkbox - the same field edit for the level's restarts
    // and the editor's (whose `node` record holds them: level_editor_names.h)
    if (!ImGui::TreeNodeEx(lang::tr("Restart Types###restartTypes"), ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    for (const std::string& name : names::restart_type_names()) {
        const uint32_t type = fields::hash_of_name(name);
        bool on = std::ranges::find(types, type) != types.end();
        if (ImGui::Checkbox(name.c_str(), &on)) {
            std::string text;
            for (const uint32_t other : types) {
                if (other != type) {
                    text += (text.empty() ? "" : ", ") + fields::get_name_text(other, fields::get_name_of);
                }
            }
            if (on) {
                text += (text.empty() ? "" : ", ") + name;
            }
            Request request = {.kind = Request::Kind::kFieldSet};
            request.node = node.name;
            request.id = fields::key_restart_types();
            request.value = static_cast<int>(fields::Kind::kNames);
            request.text = text;
            requests->push_back(request);
        }
    }
    ImGui::TreePop();
}

} // namespace frontend::level_editor::ui
