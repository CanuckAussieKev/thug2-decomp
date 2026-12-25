// NOT ORIGINAL - the level editor's script on a node's TriggerScript, the game side. See level_editor_node_scripts.h.
#include "editor/level_editor_node_scripts.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/no_destroy.h"
#include "editor/level_editor.h"
#include "editor/level_editor_fields.h"
#include "editor/level_editor_layout.h"
#include "engine/script/load.h"
#include "engine/script/node_manager.h"
#include "engine/script/nodes.h"
#include "engine/script/param_struct.h"
#include "platform/run_log.h"

namespace frontend::level_editor::node_scripts {

namespace {

constexpr uint32_t kTriggerScriptKey = 0x2CA8A299; // TriggerScript

// A node with ours on it: its structure then, its own TriggerScript before ours (to put back) and the script that
// counted then (called first by ours).
struct Applied {
    script::Struct* node = nullptr;
    fields::Own original;
    uint32_t original_script_ = 0;
};

struct NodeScriptState {
    std::array<std::map<uint32_t, std::vector<uint8_t>>, kParts> wanted;
    std::map<uint32_t, Applied> applied;
    std::vector<uint8_t> defined; // (the file last given to the loader)
};

NodeScriptState& state()
{
    static core::NoDestroy<NodeScriptState> value;
    return value.get();
}

script::Struct* params_of(uint32_t name)
{
    return (name != 0U) && level_nodes::node_manager_instance() ? level_nodes::fetch_vertex(name, false) : nullptr;
}

uint32_t ours_for(uint32_t node) { return checksums::hash_from_text(script_name(node).c_str()); }

void put_ours(script::Struct* node, uint32_t ours)
{
    fields::Own own;
    own.present = true;
    own.value.kind = fields::Kind::kName;
    own.value.checksum = ours;
    own.index = -1;
    fields::put_in(node, kTriggerScriptKey, false, own);
}

} // namespace

void set_parts(Part part, const std::map<uint32_t, std::vector<uint8_t>>& by_node)
{
    auto& wanted = core::at(state().wanted, static_cast<std::size_t>(part));
    wanted.clear();
    for (const auto& entry : by_node) {
        if (!entry.second.empty()) {
            wanted.emplace(entry.first, entry.second);
        }
    }
}

void apply()
{
    NodeScriptState& s = state();
    if (!level_nodes::node_manager_instance()) {
        return;
    }
    // What each node is to have (nothing where the edited copy doesn't play: layout::copy_play_refused - online, a LAN
    // session's other copies, a career-type mode).
    std::map<uint32_t, Parts> want;
    if (layout::copy_play_refused() == nullptr) {
        for (std::size_t part = 0; part < kParts; ++part) {
            for (const auto& entry : core::at(s.wanted, part)) {
                core::at(want[entry.first], part) = entry.second;
            }
        }
    }
    // Nodes no longer wanted put back (when ours is still on them - else the field edit since is theirs); a node whose
    // structure was made again forgotten (its new structure has no TriggerScript of ours).
    for (auto it = s.applied.begin(); it != s.applied.end();) {
        script::Struct* node = params_of(it->first);
        if (node != it->second.node) {
            it = s.applied.erase(it);
            continue;
        }
        if (!want.contains(it->first)) {
            uint32_t now = 0;
            if (node->read_hash_value(kTriggerScriptKey, &now, 0) && now == ours_for(it->first)) {
                fields::put_in(node, kTriggerScriptKey, false, it->second.original);
            }
            it = s.applied.erase(it);
            continue;
        }
        ++it;
    }
    std::vector<Script> scripts;
    for (const auto& w : want) {
        script::Struct* node = params_of(w.first);
        if (!node) {
            continue;
        }
        const uint32_t ours = ours_for(w.first);
        uint32_t now = 0;
        node->read_hash_value(kTriggerScriptKey, &now, 0);
        auto it = s.applied.find(w.first);
        if (it == s.applied.end() || now != ours) {
            // (first time, or the node's TriggerScript changed under ours: what's there now is its own)
            Applied applied;
            applied.node = node;
            applied.original = fields::own_in(node, kTriggerScriptKey, false);
            applied.original_script_ = now == ours ? 0U : now;
            s.applied[w.first] = applied;
            it = s.applied.find(w.first);
        }
        scripts.push_back({.node = w.first, .original = it->second.original_script_, .parts = w.second});
    }
    if (scripts.empty()) {
        return;
    }
    std::vector<uint8_t> file = qb_file(scripts);
    if (file != s.defined) {
        std::vector<uint8_t> loaded = file; // (the loader may relocate a pre-compiled file in place)
        script::load_qb_data("editor\\thug2_decomp_nodescripts.qb", loaded, 0, 0, 0);
        s.defined = file;
        if (debug_enabled()) {
            get_log("level editor: %u node scripts defined", static_cast<unsigned>(scripts.size()));
        }
    }
    for (const Script& script : scripts) {
        script::Struct* node = params_of(script.node);
        const uint32_t ours = ours_for(script.node);
        uint32_t now = 0;
        if (node && !(node->read_hash_value(kTriggerScriptKey, &now, 0) && now == ours)) {
            put_ours(node, ours);
            get_log("level editor: node %08X runs %s (its own script %08X first)", script.node,
                    script_name(script.node).c_str(), script.original);
        }
    }
}

bool own_script(uint32_t node, uint32_t* script)
{
    auto it = state().applied.find(node);
    if (it == state().applied.end()) {
        return false;
    }
    *script = it->second.original_script_;
    return true;
}

void forget_level()
{
    NodeScriptState& s = state();
    for (const auto& entry : s.applied) {
        script::Struct* node = params_of(entry.first);
        uint32_t now = 0;
        if (node && node == entry.second.node && node->read_hash_value(kTriggerScriptKey, &now, 0) &&
            now == ours_for(entry.first)) {
            fields::put_in(node, kTriggerScriptKey, false, entry.second.original);
        }
    }
    s.applied.clear();
    for (auto& wanted : s.wanted) {
        wanted.clear();
    }
    s.defined.clear();
}

} // namespace frontend::level_editor::node_scripts
