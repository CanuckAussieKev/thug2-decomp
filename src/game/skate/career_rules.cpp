// NOT ORIGINAL (round CAREERRULES) - a ported career's rules (game/skate/career_rules.h).

#include "game/skate/career_rules.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "base/core/checksums.h"
#include "base/core/no_destroy.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "platform/run_log.h"

namespace ported_career::rules {

namespace {

uint32_t name_hash(const char* name) { return checksums::hash_from_text(name); }

const uint32_t kRules = name_hash("rules");
const uint32_t kRule = name_hash("rule");

struct State {
    std::vector<uint32_t> listed; // the active career's rules (its entry's), empty: no career or none
    std::vector<uint32_t> on;     // the ones switched on
};

State& state()
{
    static core::NoDestroy<State> instance;
    return instance.get();
}

} // namespace

uint32_t thug2_hud()
{
    static const uint32_t kName = name_hash("thug2_hud");
    return kName;
}

uint32_t thug2_physics()
{
    static const uint32_t kName = name_hash("thug2_physics");
    return kName;
}

script::Array* listed(script::Struct* entry)
{
    script::Array* list = nullptr;
    if (entry == nullptr || !entry->fetch_list(kRules, &list, 0) || list == nullptr || list->extent() == 0U) {
        return nullptr;
    }
    return list;
}

bool lists(script::Struct* entry, uint32_t rule)
{
    script::Array* list = listed(entry);
    for (uint32_t i = 0; list && i < list->extent(); ++i) {
        script::Struct* item = list->struct_at(i);
        uint32_t name = 0;
        if (item && item->read_hash_value(kRule, &name, 0) && name == rule) {
            return true;
        }
    }
    return false;
}

bool on(uint32_t rule)
{
    const State& s = state();
    return std::ranges::find(s.on, rule) != s.on.end();
}

void use(script::Struct* entry, script::Struct* saved)
{
    clear();
    State& s = state();
    script::Array* list = listed(entry);
    for (uint32_t i = 0; list && i < list->extent(); ++i) {
        script::Struct* item = list->struct_at(i);
        uint32_t name = 0;
        if (item && item->read_hash_value(kRule, &name, 0)) {
            s.listed.push_back(name);
        }
    }
    for (script::Component* c = saved ? saved->step_to_entry(nullptr) : nullptr; c; c = saved->step_to_entry(c)) {
        int value = 0;
        if (c->name == 0U || !saved->fetch_int_value(c->name, &value, 0) || value == 0) {
            continue;
        }
        if (std::ranges::find(s.listed, c->name) == s.listed.end()) {
            get_log("career rules: %s was switched on, but the career doesn't list it any more - dropped",
                    script::find_checksum_name_or_unknown(c->name));
            continue;
        }
        s.on.push_back(c->name);
    }
    std::string text;
    for (const uint32_t rule : s.on) {
        text += (text.empty() ? "" : " ") + std::string(script::find_checksum_name_or_unknown(rule));
    }
    get_log("career rules: %zu listed, on: %s", s.listed.size(), text.empty() ? "none (its game's way)" : text.c_str());
}

void set(uint32_t rule, bool value)
{
    State& s = state();
    if (std::ranges::find(s.listed, rule) == s.listed.end()) {
        return;
    }
    std::erase(s.on, rule);
    if (value) {
        s.on.push_back(rule);
    }
    get_log("career rules: %s %s", script::find_checksum_name_or_unknown(rule), value ? "on" : "off");
}

void write(script::Struct* out)
{
    out->get_clear();
    for (const uint32_t rule : state().on) {
        out->put_int(checksums::Name{rule}, 1);
    }
}

void clear()
{
    State& s = state();
    s.listed.clear();
    s.on.clear();
}

} // namespace ported_career::rules
