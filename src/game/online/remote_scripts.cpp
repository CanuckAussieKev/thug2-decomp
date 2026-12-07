// NOT ORIGINAL - which scripts another player may start on our machine. See remote_scripts.h.

#include "game/online/remote_scripts.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <unordered_set>

#include "base/core/checksums.h"
#include "base/core/no_destroy.h"
#include "engine/script/declared_calls.h"
#include "engine/script/names.h"
#include "engine/script/nodes.h"
#include "engine/script/param_struct.h"
#include "game/online/thugpro_peer.h"
#include "platform/run_log.h"

namespace online::remote_scripts {

namespace {

using script::QbValueKind;

constexpr uint32_t kTriggerScript = 0x2CA8A299; // TriggerScript
constexpr uint32_t kNetEnabled = 0x20209C31;    // NetEnabled
constexpr uint32_t kGapScript = 0x7C9E51AB;     // gapscript
constexpr uint32_t kEndGap = 0xE5399FB2;        // EndGap
// What the game writes for "no object" in both messages (send_run_script_message / send_spawn_script_message,
// 0x00473350 / 0x00473420: every caller passes none).
constexpr uint32_t kNoObject = 0xFFFFFFFFU;

constexpr uint32_t kind_bit(QbValueKind kind) { return 1U << static_cast<uint32_t>(kind); }
constexpr uint32_t kText = kind_bit(QbValueKind::kString) | kind_bit(QbValueKind::kInlineText);
constexpr uint32_t kInt = kind_bit(QbValueKind::kInteger);
constexpr uint32_t kNumber = kind_bit(QbValueKind::kInteger) | kind_bit(QbValueKind::kFloat);
constexpr uint32_t kNameKind = kind_bit(QbValueKind::kName);
constexpr uint32_t kIntArray = kind_bit(QbValueKind::kArray);
// A line of text a peer may have shown (THUGPRO's own messages are a chat line or a panel message).
constexpr uint32_t kMostText = 256;

// The 0x48 scripts THUGPRO's release sends (TP-R16): its scripting cfuncs' Script::RunScript(..., true) - its
// Server_ShowMessage / Server_ShowMessageClient (msg), THUGPRO_AutoserverUpdateTimer (time),
// THUGPRO_AutoserverSetGamesPlayed / SetGamesToPlay (games) - and its Server_RunScript's own list
// (create_console_message, ScavengerHunt_set_pickup_model and firefight_set_projectile_type, value=) - with the
// parameters its scripts give them. (Its Server_BroadcastKillNode / CreateNode - Kill / Create, C functions - are only
// in its developers' menu, commented out: not admitted.)
constexpr auto kConsoleParams = std::to_array<Param>({
    {.name = 0xC4745838, .kinds = kText, .most = kMostText},        // text
    {.name = 0x3F6BCDBA, .kinds = kIntArray, .most = 4},            // rgba
    {.name = 0x6FC385DD, .kinds = kNumber | kNameKind, .most = 0},  // wait_and_die
    {.name = 0x906B67BA, .kinds = kNumber, .most = 0},              // time
    {.name = 0, .kinds = kNameKind, .most = 0},                     // join / left (flags)
});
constexpr auto kValueParams = std::to_array<Param>({{.name = 0xE288A7CB, .kinds = kNameKind | kInt, .most = 0}}); // value
constexpr auto kTimeParams = std::to_array<Param>({{.name = 0x906B67BA, .kinds = kNumber, .most = 0}});  // time
constexpr auto kGamesParams = std::to_array<Param>({{.name = 0x00DCD4CE, .kinds = kInt, .most = 0}});    // games
constexpr auto kMessageParams = std::to_array<Param>({{.name = 0x9775A050, .kinds = kText, .most = kMostText}}); // msg

constexpr auto kRunRules = std::to_array<RunRule>({
    {.script = 0xCCB19938, .label = "create_console_message", .params = kConsoleParams},
    {.script = 0xAD4EAE63, .label = "ScavengerHunt_set_pickup_model", .params = kValueParams},
    {.script = 0x6ED96F5A, .label = "firefight_set_projectile_type", .params = kValueParams},
    {.script = 0x962CE784, .label = "BroadcastBreakTime_Update", .params = kTimeParams},
    {.script = 0x16576046, .label = "BroadcastSetGamesPlayed", .params = kGamesParams},
    {.script = 0x3F44A03C, .label = "BroadcastSetGamesToPlay", .params = kGamesParams},
    {.script = 0x08F09F69, .label = "_Server_ShowMessage_ClientOnly", .params = kMessageParams},
    {.script = 0xD7B0B98D, .label = "_Server_ShowMessage", .params = kMessageParams},
});

struct State {
    std::unordered_set<uint64_t> logged; // [what << 32 | script]
    uint32_t refusals = 0;
};
State& state()
{
    static core::NoDestroy<State> s;
    return s.get();
}

bool refuse(uint32_t what, uint32_t script, const char* why)
{
    State& s = state();
    ++s.refusals;
    constexpr size_t kLoggedLimit = 512;
    if (s.logged.size() < kLoggedLimit && s.logged.insert((uint64_t{what} << 32U) | script).second) {
        get_log("net: a %s message naming %s dropped - %s", what == 0x48 ? "run-script (0x48)" : "spawn-script (0x49)",
                script::find_checksum_name_or_unknown(script), why);
    }
    return false;
}

bool is_script(uint32_t name)
{
    const script::SymbolTableEntry* symbol = script::resolve_symbol(name);
    return symbol && symbol->type() == QbValueKind::kScriptBody;
}

// The EndGap calls a trigger script declares, looked for the one whose gapscript= is the message's (NetEnabled).
struct GapSearch {
    uint32_t wanted = 0;
    bool found = false;
};
GapSearch& gap_search()
{
    static GapSearch search;
    return search;
}
void note_end_gap(script::Struct* params, const uint8_t* /*call*/)
{
    GapSearch& search = gap_search();
    uint32_t gap_script = 0;
    if (params && params->read_hash_value(kGapScript, &gap_script, 0) && gap_script == search.wanted &&
        params->has_bare_flag(kNetEnabled)) {
        search.found = true;
    }
}

// A value's kind against a parameter's rule.
bool fits(const script::Component& component, const Param& rule)
{
    const QbValueKind kind = value_kind(component);
    if ((rule.kinds & kind_bit(kind)) == 0U) {
        return false;
    }
    if (kind == QbValueKind::kString || kind == QbValueKind::kInlineText) {
        const char* text = component.value.text();
        return text && std::strlen(text) <= rule.most;
    }
    if (kind == QbValueKind::kArray) {
        const script::Array* array = component.value.array();
        return array && array->extent() <= rule.most &&
               (array->extent() == 0 || array->kind_tag() == QbValueKind::kInteger);
    }
    return true;
}

} // namespace

std::span<const RunRule> run_rules() { return kRunRules; }

bool admit_spawn(const SpawnScript& message)
{
    constexpr uint32_t kSpawn = 0x49;
    if (message.object_id != kNoObject) {
        return refuse(kSpawn, message.name, "it names an object (the game never sends one)");
    }
    if (!is_script(message.name)) {
        return refuse(kSpawn, message.name, "not a script here");
    }
    script::Struct* node = level_nodes::fetch_vertex(static_cast<uint32_t>(message.node), false);
    if (!node) {
        return refuse(kSpawn, message.name, "its node isn't one of this level's");
    }
    uint32_t trigger = 0;
    if (!node->read_hash_value(kTriggerScript, &trigger, 0) || trigger == 0U) {
        return refuse(kSpawn, message.name, "its node has no TriggerScript");
    }
    if (trigger == message.name && node->has_bare_flag(kNetEnabled)) {
        return true; // a NetEnabled trigger
    }
    GapSearch& search = gap_search();
    search = {.wanted = message.name, .found = false};
    declared_calls::for_each_call(trigger, kEndGap, &note_end_gap);
    if (search.found) {
        return true; // a NetEnabled EndGap's gapscript
    }
    return refuse(kSpawn, message.name, "not a NetEnabled trigger or gap script of its node");
}

bool admit_run(const RunScript& message, const script::Struct* params, bool from_host)
{
    constexpr uint32_t kRun = 0x48;
    if (!thugpro::peer_mode()) {
        return refuse(kRun, message.name, "THUG2 never sends it");
    }
    if (!from_host) {
        return refuse(kRun, message.name, "not from the host");
    }
    if (message.object_id != kNoObject) {
        return refuse(kRun, message.name, "it names an object");
    }
    const RunRule* rule = nullptr;
    for (const RunRule& each : kRunRules) {
        if (each.script == message.name) {
            rule = &each;
        }
    }
    if (!rule) {
        return refuse(kRun, message.name, "not one THUGPRO sends");
    }
    if (!is_script(message.name)) {
        return refuse(kRun, message.name, "not a script here");
    }
    if (params) {
        auto* walk = const_cast<script::Struct*>(params); // (step_to_entry reads only)
        for (script::Component* entry = walk->step_to_entry(nullptr); entry; entry = walk->step_to_entry(entry)) {
            bool ok = false;
            for (const Param& each : rule->params) {
                ok = ok || (each.name == entry->name && fits(*entry, each));
            }
            if (!ok) {
                return refuse(kRun, message.name, "a parameter it doesn't take");
            }
        }
    }
    return true;
}

uint32_t refusal_count() { return state().refusals; }

} // namespace online::remote_scripts
