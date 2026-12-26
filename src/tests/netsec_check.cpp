// NOT ORIGINAL - thug2_netsec_check.exe (round NETSEC): what another player's messages can make this game do, checked
// offline - no socket is opened, no game data is read.
//   1. The capability flag: inside a network-started script's scope every denied command (net_origin.cpp's table) is
//      refused, a game-state command isn't, and outside the scope nothing is.
//   2. The 0x48 / 0x49 allowlist (game/online/remote_scripts): a run-script message naming a CAS / memory card / file /
//      profile / quit / settings command or script is refused - from the host, from a client, with or without the
//      THUGPRO peer mode; an allowed one is refused when it isn't a script here, names an object or carries a
//      parameter of another name, kind or length; a spawn-script message naming an object or a node that isn't
//      this level's is refused.
//   3. The parameter decoder (decode_from_bytes, what a peer's 0x48 parameters go through): nesting is bounded, an
//      array of a kind the writer never writes (a script body, a C function, a reference) is empty, a count past the
//      buffer is refused, a name index past its list stops the read, and fuzzed buffers never make a value of another
//      kind - never a script body or a pointer.
//   4. The file-deletion chain: a 0x48 DeleteMemCardFile with a path outside Save\ through the real handler, a
//      network-started script asking for it, and the save path rule on its own - the file survives each.
//   2b. (round TPADD) The cheat messages' flags: a cheat or THUGPRO's host flags only - never a career flag, never a
//      name that isn't a flag here.
//   5. (rounds RT-C, FIX-LINK) The transport (a scripted transport, no socket): what datagrams from unknown addresses
//      can make a host hold (RT-C-01 - fixed: counted records, per address), the session seal between our games
//      (RT-C-05 / RT-D-3: forged datagrams dropped, THUG2's / THUGPRO's peers unchanged), the clock stamps (RT-C-06) and
//      the hold budget (RT-C-07).
//   thug2_netsec_check [--fuzz <count>]   (exit 0: all passed)

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "tests/no_error_dialogs.h"
#include "base/core/checksums.h"
#include "engine/memory/manager.h"
#include "engine/memory/memory_sizes.h"
#include "engine/memory/slab_bank.h"
#include "engine/script/net_origin.h"
#include "engine/script/param_struct.h"
#include "engine/script/qb.h"
#include "engine/script/struct_buffer.h"
#include "game/online/cd_key_checks.h"
#include "game/online/remote_flags.h"
#include "game/online/remote_scripts.h"
#include "game/online/thugpro_peer.h"
#include "wire/play_messages.h"
#include "engine/net/net_dispatcher.h"
#include "engine/net/net_conn.h"
#include "engine/net/net_lists.h"
#include "engine/net/net_server.h"
#include "engine/net/transport.h"
#include "engine/net/net_stamps.h"
#include "wire/link_seal.h"
#include "engine/memory/mem.h"
#include "engine/script/context.h"
#include "engine/script/cscript.h"
#include "engine/script/host.h"
#include "engine/script/names.h"
#include "engine/sys/game_config.h"
#include "engine/sys/model_viewer.h"
#include "formats/byte_stream.h"
#include "game/save_cards/memcard.h"
#include "game/save_cards/save_files_cfuncs.h"
#include "game/skate/skate_net.h"
#include "engine/file/disk.h"
#include "fs_win32/win32_disk.h"

// NOT ORIGINAL - a script runtime that only records what it is asked to launch, and whether the network-origin gate
// (net_origin.h) is on then (no script runs: section 6's viewer handlers launch into it).
namespace script::netsec_test {

class RecordingHost final : public Host {
public:
    uint32_t launched = 0;
    bool as_peer = false;
    bool refused = false;
    void reset()
    {
        launched = 0;
        as_peer = false;
        refused = false;
    }

    Script* spawn_script(uint32_t, Struct*, const SpawnSetup&) override { return nullptr; }
    void launch_script(uint32_t name, Struct* /*params*/, objects::Entity* /*object*/, bool /*replicate_flag*/,
                       const char* /*name_string*/) override
    {
        launched = name;
        as_peer = net_origin::active();
        refused = net_origin::refuses(name);
    }
    void run_script_once(uint32_t, Struct*, objects::Entity*, Struct*) override {}
    bool script_exists(uint32_t) override { return false; }
    void tick_child_scripts() override {}
    void kill_all_child_scripts() override {}
    void kill_child_scripts_but_those_of(bool (* /*stays*/)(objects::Entity* object)) override {}
    void kill_spawned_script(Script*) override {}
    Script* begin_script(uint32_t /*name*/, Struct* /*params*/) override { return nullptr; }
    bool step_script(Script* /*script*/) override { return false; }
    void end_script(Script* /*script*/) override {}
    void pause_spawned_scripts(bool) override {}
    void resume_child_script(Script*) override {}
    uint32_t get_spawn_id(Script*) override { return {}; }
    Script* look_up_spawned_script(uint32_t) override { return nullptr; }
    void send_spawn_script_message(uint32_t, objects::Entity*, int, bool) override {}
    void stop_scripts_targeting(uint32_t) override {}
    void stop_scripts_by_tag(uint32_t) override {}
    void stop_scripts_of_object_and_tag(objects::Entity*, uint32_t, Script*) override {}
    void end_child_scripts_of_entity_by_name(objects::Entity*, uint32_t, Script*) override {}
    void stop_all_scripts() override {}
    void end_scripts_bound_to_entity(objects::Entity*) override {}
    void stop_scripts_using_object_that_refer_to(objects::Entity*, uint32_t) override {}
    void delete_finished_scripts() override {}
    Script* get_running_script() override { return nullptr; }
    Script* find_script_with_unique_id(uint32_t) override { return nullptr; }
    Script* newest_script() override { return nullptr; }
    void component_destroyed_all_scripts(objects::ObjectModule*) override {}
    void relaunch_scripts_referring_to(uint32_t) override {}
    void relaunch_object_scripts_referring_to(uint32_t, bool (* /*on*/)(objects::Entity* object)) override {}
    void stop_scripts_left_without_code() override {}
    void stop_scripts_referring_to(uint32_t) override {}
    Script* create() override { return nullptr; }
    void destroy(Script*) override {}
    void bind_script(Script*, uint32_t, Struct*, objects::Entity*) override {}
    void set_script_copy(Script*, ParamScript*, Struct*, objects::Entity*) override {}
    ScriptOutcome tick_frame(Script*) override { return {}; }
    void object_destroyed(Script*, objects::Entity*) override {}
    void run_on_exit_scripts(Script*) override {}
    void clear_on_exit_scripts(Script*) override {}
    void set_spawner_file(Script*, Script*) override {}
    void stop_waiting(Script*) override {}
    bool is_blocked(Script*, bool) override { return false; }
    void get_stall(Script*, int) override {}
    void suspend_until_next_frame(Script*, int) override {}
    void lull(Script*, int) override {}
    void wait_real_time(Script*, int) override {}
    void gate_off(Script*, uint32_t) override {}
    void set_wait_on_component(Script*, BlockReason, objects::ObjectModule*, uint32_t) override {}
    void unblock_interrupted_script(Script*) override {}
    bool receive_event(Script*, objects::Signal*) override { return false; }
    ScriptOutcome preempt(Script*, uint32_t, Struct*) override { return {}; }
    void clear_event_handler_group(Script*, uint32_t) override {}
    int print_event_handler_table(Script*) override { return {}; }
    void install_event_table(Script*, Array*, bool) override {}
    void set_event_handler(Script*, uint32_t, uint32_t, uint32_t, bool, Struct*) override {}
    void clear_event_handler(Script*, uint32_t) override {}
    void reset_event_handlers_from_table(Script*, Array*, uint32_t) override {}
};

} // namespace script::netsec_test

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool condition, const std::string& what)
{
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

uint32_t hash(const char* text) { return checksums::hash_from_text(text); }

// --- 1. the capability flag ---------------------------------------------------------------------------------------

void check_capability_flag()
{
    namespace no = script::net_origin;
    check(!no::active(), "no scope: not active");
    for (const no::DeniedCommand& each : no::denied_commands()) {
        check(!no::refuses(hash(each.name)), std::string("outside the scope ") + each.name + " is allowed");
    }
    {
        const no::Scope off(false);
        check(!no::active(), "a scope for a local script doesn't activate");
        check(!no::refuses(hash("DeleteMemCardFile")), "a local script may delete a memory card file");
    }
    {
        const no::Scope on(true);
        check(no::active(), "a network script's scope is active");
        for (const no::DeniedCommand& each : no::denied_commands()) {
            check(no::refuses(hash(each.name)), std::string("a network script may not run ") + each.name);
        }
        for (const char* allowed : {"PlaySound", "Create", "Kill", "Wait", "LaunchConsoleMessage", "SpawnScript",
                                    "CreateScreenElement", "GotParam", "FormatText"}) {
            check(!no::refuses(hash(allowed)), std::string("a network script may run ") + allowed);
        }
        {
            const no::Scope inner(false); // a local script's scope inside a network one doesn't clear it
            check(no::active(), "the taint stays through a nested local scope");
        }
        check(no::active(), "still active after the nested scope");
    }
    check(!no::active(), "the scope ends");
}

// --- 2. the allowlist -------------------------------------------------------------------------------------------------

void check_allowlist()
{
    namespace rs = online::remote_scripts;
    // Commands and the CAS / memory card / profile / file scripts an attacker would name (the public claim: "open
    // someone's CAS menu and delete all their CASes"); none is in the list, whoever sends it.
    const char* const kHostile[] = {"DeleteMemCardFile", "FormatCard", "SaveToMemoryCard", "LoadFromMemoryCard",
                                    "SaveParkToDisk", "ResetAllToDefaultProfile", "AddSkaterProfile",
                                    "SetSkaterProfileInfo", "UnlockSkater", "QuitGame", "SetPreferencesFromUI",
                                    "UploadFile", "DownloadFile", "LoadQB", "ScreenShot", "CreateCompositeObject",
                                    "DoScreenElementMorph", "obj_LockToObject", "create_panel_block",
                                    "_server_create_dialog_box", "launch_delete_cas_menu", "cas_delete_file",
                                    "memcard_delete_file", "mcm_delete_file", "launch_memcard_menu",
                                    "ped_utils_spawn_car", "create_ped", "SpawnSkaterScript", "Goto"};
    for (const int mode : {0, 1}) {
        online::thugpro::set_peer_mode_override(mode);
        for (const char* name : kHostile) {
            for (const bool from_host : {false, true}) {
                const online::RunScript message{.name = hash(name), .object_id = 0xFFFFFFFFU};
                check(!rs::admit_run(message, nullptr, from_host),
                      std::string("0x48 ") + name + (from_host ? " from the host" : " from a client") +
                          (mode ? " (THUGPRO mode)" : "") + " is refused");
            }
            const online::SpawnScript spawn{.name = hash(name), .object_id = 0xFFFFFFFFU, .node = 0, .permanent = false};
            check(!rs::admit_spawn(spawn), std::string("0x49 ") + name + " is refused");
        }
    }
    // The listed scripts: without THUGPRO's mode, from a client, naming an object, or not a script here: refused.
    for (const rs::RunRule& rule : rs::run_rules()) {
        const online::RunScript message{.name = rule.script, .object_id = 0xFFFFFFFFU};
        online::thugpro::set_peer_mode_override(0);
        check(!rs::admit_run(message, nullptr, true), std::string(rule.label) + " refused outside THUGPRO's mode");
        online::thugpro::set_peer_mode_override(1);
        check(!rs::admit_run(message, nullptr, false), std::string(rule.label) + " refused from a client");
        const online::RunScript on_object{.name = rule.script, .object_id = 3};
        check(!rs::admit_run(on_object, nullptr, true), std::string(rule.label) + " refused on an object");
        // (no scripts are loaded here: not a script - refused)
        check(!rs::admit_run(message, nullptr, true), std::string(rule.label) + " refused when it isn't a script here");
    }
    // A spawn naming an object, or a node of no level.
    const online::SpawnScript on_object{.name = hash("anything"), .object_id = 1, .node = 0, .permanent = true};
    check(!rs::admit_spawn(on_object), "0x49 naming an object is refused");
    const online::SpawnScript far_node{.name = hash("anything"), .object_id = 0xFFFFFFFFU, .node = 0x7FFFFFFF,
                                       .permanent = false};
    check(!rs::admit_spawn(far_node), "0x49 naming a node of no level is refused");
    online::thugpro::set_peer_mode_override(-1);
}

// --- 2b. (round TPADD) the cheat messages' flags (game/online/remote_flags) ------------------------------------------

void define_int(const char* name, int value)
{
    script::SymbolTableEntry* symbol = script::create_symbol(hash(name));
    symbol->set_type(script::QbValueKind::kInteger);
    symbol->value().set_integer(value);
}
void define_alias(const char* name, const char* of)
{
    script::SymbolTableEntry* symbol = script::create_symbol(hash(name));
    symbol->set_type(script::QbValueKind::kName);
    symbol->value().set_word(hash(of));
}

void check_remote_flags()
{
    namespace rf = online::remote_flags;
    // THUG2's cheat flags (global_flags.qb's numbers) and an alias of one (cheats.qb), a career flag, THUGPRO's names.
    define_int("CHEAT_ON_1", 185);
    define_int("CHEAT_ON_9", 193);
    define_int("CHEAT_ON_23", 424);
    define_alias("CHEAT_MOON", "CHEAT_ON_9");
    define_int("LEVEL_UNLOCKED_NO", 45);
    define_int("CAREER_STARTED", 2);
    define_int("SERVER_NO_WHORE", 561);
    check(rf::admit(hash("CHEAT_ON_1")) && rf::admit(hash("CHEAT_ON_23")), "0x7F: a cheat flag is admitted");
    check(rf::admit(hash("CHEAT_MOON")), "0x7F: a cheat's alias is admitted");
    check(!rf::admit(hash("LEVEL_UNLOCKED_NO")) && !rf::admit(hash("CAREER_STARTED")),
          "0x7F: a career flag is refused (a host can't unlock or lock our levels)");
    check(!rf::admit(hash("NO_SUCH_FLAG_NAME")), "0x7F: a name that isn't a flag here is refused (never flag 0)");
    for (const rf::HostFlag& flag : rf::thugpro_flags()) {
        check(rf::admit(flag.name) && hash(flag.label) == flag.name,
              std::string("0x7F: THUGPRO's ") + flag.label + " is admitted (and its checksum is its name's)");
    }
    check(rf::thugpro_flag(hash("SERVER_LEVEL_CHANGE_08_ON"))->index == 8 &&
              rf::thugpro_flag(hash("SERVER_G_COMP_GEO_ON"))->index == 7 &&
              rf::thugpro_flag(hash("FLAG_TOGGLE_GRAFF_MODE"))->kind == rf::Kind::kTagScoring,
          "THUGPRO's flags: kinds and indices");
    // Outside the THUGPRO mode a level option is no session option: the script path (a session flag) takes it.
    online::thugpro::set_peer_mode_override(0);
    check(!online::thugpro::apply_host_flag(hash("SERVER_LEVEL_CHANGE_01_ON"), true),
          "a level option outside THUGPRO's mode goes to the script");
    online::thugpro::set_peer_mode_override(1);
    check(online::thugpro::apply_host_flag(hash("SERVER_PROSET3_GEO_ON"), true),
          "a pro set in THUGPRO's mode is the session's (no script)");
    check(!online::thugpro::apply_host_flag(hash("SERVER_NO_WHORE"), true), "a host rule goes to the script");
    online::thugpro::set_peer_mode_override(-1);
}

// --- 2c. (round TPFIX) the level's flags at a network level's start -------------------------------------------------

// The effects recorded (thugpro_peer.h Effects): each toggle run and each prefix killed / created, in order.
class RecordedEffects final : public online::thugpro::Effects {
public:
    std::vector<std::string> calls;
    void set_time_of_day(uint32_t state) override { calls.push_back("tod " + std::to_string(state)); }
    void set_weather(uint32_t weather) override { calls.push_back("weather " + std::to_string(weather)); }
    bool launch_script(uint32_t script, bool on) override
    {
        calls.push_back(std::to_string(script) + (on ? " on" : " off"));
        return true;
    }
    void kill_prefix(const char* prefix) override { calls.push_back(std::string("kill ") + prefix); }
    void create_prefix(const char* prefix) override { calls.push_back(std::string("create ") + prefix); }
    void kill_name(uint32_t name) override { calls.push_back("kill name " + std::to_string(name)); }
};

void check_level_flags()
{
    namespace tp = online::thugpro;
    // THUGPRO's HandleLevelOptionObjects: every <level>_LEVEL_CHANGE_0n run, `on` or `off` by its bit
    RecordedEffects nj;
    tp::apply_level_flags(0x02, 0, "nj", hash("Load_nj"), nj);
    bool all = nj.calls.size() == 8;
    for (int option = 1; all && option <= 8; ++option) {
        const std::string name = "nj_LEVEL_CHANGE_0" + std::to_string(option);
        all = nj.calls[static_cast<size_t>(option - 1)] ==
              std::to_string(hash(name.c_str())) + (option == 2 ? " on" : " off");
    }
    check(all, "level start: every option toggle run, the unset ones `off` (NJ_LEVEL_CHANGE_02 off kills Proset1)");
    // the pro sets first, in THPS4's levels and New York only
    RecordedEffects lon;
    tp::apply_level_flags(0, 0, "lon", hash("Load_lon"), lon);
    check(lon.calls.size() > 8 && lon.calls.front().rfind("kill ", 0) == 0 &&
              lon.calls[lon.calls.size() - 8] == std::to_string(hash("lon_LEVEL_CHANGE_01")) + " off",
          "level start in a THPS4 level: the pro sets (HandleProtrickObjects), then the options");
    RecordedEffects none;
    tp::apply_level_flags(0, 0, nullptr, hash("Load_nj"), none);
    check(none.calls.empty(), "level start with no level structure: nothing run");
}

// --- 3. the decoder ---------------------------------------------------------------------------------------------------

constexpr uint8_t kTypeInteger = 1;
constexpr uint8_t kTypeString = 3;
constexpr uint8_t kTypeStruct = 10;
constexpr uint8_t kTypeArray = 12;
constexpr uint8_t kShortName = 0x80;

void put_u32(std::vector<uint8_t>& out, uint32_t value)
{
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<uint8_t>(value >> (8 * i)));
    }
}
void put_u16(std::vector<uint8_t>& out, uint16_t value)
{
    out.push_back(static_cast<uint8_t>(value));
    out.push_back(static_cast<uint8_t>(value >> 8));
}

bool written_kind(script::QbValueKind kind)
{
    using K = script::QbValueKind;
    switch (kind) {
    case K::kNone:
    case K::kInteger:
    case K::kFloat:
    case K::kString:
    case K::kInlineText:
    case K::kPair:
    case K::kVector:
    case K::kStruct:
    case K::kArray:
    case K::kName:
    case K::kStructRef: // (the decoder appends nested structures / arrays by reference: their owner is the decoded one)
    case K::kArrayRef:
        return true;
    default:
        return false;
    }
}

// Every value in a decoded structure, nested ones too: of a kind the writer writes, and no deeper than the limit.
bool all_values_plain(script::Struct* structure, int depth, int* deepest);
bool array_plain(script::Array* array, int depth, int* deepest)
{
    if (!array) {
        return true;
    }
    *deepest = std::max(*deepest, depth);
    const script::QbValueKind kind = array->kind_tag();
    if (array->extent() != 0 && !written_kind(kind)) {
        return false;
    }
    if (kind == script::QbValueKind::kStruct) {
        for (uint32_t i = 0; i < array->extent(); ++i) {
            if (!all_values_plain(array->struct_at(i), depth + 1, deepest)) {
                return false;
            }
        }
    } else if (kind == script::QbValueKind::kArray) {
        for (uint32_t i = 0; i < array->extent(); ++i) {
            if (!array_plain(array->array_at(i), depth + 1, deepest)) {
                return false;
            }
        }
    }
    return true;
}
bool all_values_plain(script::Struct* structure, int depth, int* deepest)
{
    if (!structure) {
        return true;
    }
    *deepest = std::max(*deepest, depth);
    for (script::Component* entry = structure->step_to_entry(nullptr); entry; entry = structure->step_to_entry(entry)) {
        const script::QbValueKind kind = value_kind(*entry);
        if (!written_kind(kind)) {
            return false;
        }
        if (kind == script::QbValueKind::kStruct || kind == script::QbValueKind::kStructRef) {
            if (!all_values_plain(entry->value.structure(), depth + 1, deepest)) {
                return false;
            }
        } else if (kind == script::QbValueKind::kArray || kind == script::QbValueKind::kArrayRef) {
            if (!array_plain(entry->value.array(), depth + 1, deepest)) {
                return false;
            }
        }
    }
    return true;
}

// Decode, then check every value is plain and the nesting bounded.
bool decode_plain(const std::vector<uint8_t>& bytes, int* deepest)
{
    gsl::owner<script::Struct*> params = script::new_struct();
    script::decode_from_bytes(params, bytes.data(), bytes.size());
    *deepest = 0;
    const bool plain = all_values_plain(params, 0, deepest);
    script::free_struct(params);
    return plain;
}

void check_decoder(int fuzz_count)
{
    int deepest = 0;
    {
        std::vector<uint8_t> bytes;
        bytes.push_back(kTypeInteger);
        put_u32(bytes, hash("a"));
        put_u32(bytes, 5);
        bytes.push_back(kTypeString);
        put_u32(bytes, hash("text"));
        for (const char c : std::string("hi")) {
            bytes.push_back(static_cast<uint8_t>(c));
        }
        bytes.push_back(0);
        bytes.push_back(0);
        gsl::owner<script::Struct*> params = script::new_struct();
        script::decode_from_bytes(params, bytes.data(), bytes.size());
        int a = 0;
        const char* text = nullptr;
        check(params->fetch_int_value(hash("a"), &a, 0) && a == 5, "a plain integer decodes");
        check(params->fetch_text(hash("text"), &text, 0) && std::strcmp(text, "hi") == 0, "a plain string decodes");
        script::free_struct(params);
    }
    {
        // 200 structures, each inside the last (the original recursed until the stack ran out)
        std::vector<uint8_t> bytes;
        for (int i = 0; i < 200; ++i) {
            bytes.push_back(kTypeStruct);
            put_u32(bytes, hash("s"));
        }
        bytes.insert(bytes.end(), 201, 0);
        check(decode_plain(bytes, &deepest) && deepest <= 34, "deep nesting is cut (deepest " + std::to_string(deepest) + ")");
        std::vector<uint8_t> arrays;
        for (int i = 0; i < 200; ++i) {
            arrays.push_back(i == 0 ? kTypeArray : 0);
            if (i == 0) {
                put_u32(arrays, hash("a"));
            }
            arrays.push_back(static_cast<uint8_t>(script::QbValueKind::kArray));
            put_u16(arrays, 1);
        }
        check(decode_plain(arrays, &deepest) && deepest <= 34, "deep array nesting is cut");
    }
    for (const auto kind : {script::QbValueKind::kScriptBody, script::QbValueKind::kNativeFunc,
                            script::QbValueKind::kNativeMethod, script::QbValueKind::kStructHandedOver,
                            script::QbValueKind::kStructRef, script::QbValueKind::kArrayRef}) {
        std::vector<uint8_t> bytes;
        bytes.push_back(kTypeArray);
        put_u32(bytes, hash("a"));
        bytes.push_back(static_cast<uint8_t>(kind));
        put_u16(bytes, 2);
        put_u32(bytes, 0x00401000);
        put_u32(bytes, 0x00402000);
        bytes.push_back(0);
        check(decode_plain(bytes, &deepest), "an array of kind " + std::to_string(static_cast<int>(kind)) + " is empty");
        // the same kind as a structure's component type: no value is made
        std::vector<uint8_t> component;
        component.push_back(static_cast<uint8_t>(kind));
        put_u32(component, hash("a"));
        put_u32(component, 0x00401000);
        component.push_back(0);
        check(decode_plain(component, &deepest), "a component of kind " + std::to_string(static_cast<int>(kind)) + " makes no value");
    }
    {
        std::vector<uint8_t> bytes;
        bytes.push_back(kTypeArray);
        put_u32(bytes, hash("a"));
        bytes.push_back(static_cast<uint8_t>(script::QbValueKind::kStruct));
        put_u16(bytes, 0xFFFF); // 65535 structures from a handful of bytes
        bytes.push_back(0);
        gsl::owner<script::Struct*> params = script::new_struct();
        script::decode_from_bytes(params, bytes.data(), bytes.size());
        script::Array* array = nullptr;
        params->fetch_list(hash("a"), &array, 0);
        check(!array || array->extent() == 0, "an array count past the buffer is refused");
        script::free_struct(params);
    }
    {
        std::vector<uint8_t> bytes;
        bytes.push_back(kTypeInteger | kShortName);
        bytes.push_back(250); // an index into the short names (none are loaded here)
        put_u32(bytes, 7);
        bytes.push_back(0);
        check(decode_plain(bytes, &deepest), "a name index past its list stops the read");
    }
    // Fuzz: random buffers, and random changes to a valid one.
    std::mt19937 random(0x5EC0DE);
    std::vector<uint8_t> valid;
    valid.push_back(kTypeArray);
    put_u32(valid, hash("rgba"));
    valid.push_back(static_cast<uint8_t>(script::QbValueKind::kInteger));
    put_u16(valid, 4);
    for (uint32_t v : {255U, 128U, 0U, 255U}) {
        put_u32(valid, v);
    }
    valid.push_back(kTypeStruct);
    put_u32(valid, hash("inner"));
    valid.push_back(kTypeString);
    put_u32(valid, hash("text"));
    valid.push_back('x');
    valid.push_back(0);
    valid.push_back(0);
    valid.push_back(0);
    int bad = 0;
    for (int i = 0; i < fuzz_count; ++i) {
        std::vector<uint8_t> bytes;
        if ((i & 1) == 0) {
            bytes.resize(random() % 300);
            for (uint8_t& b : bytes) {
                b = static_cast<uint8_t>(random());
            }
        } else {
            bytes = valid;
            const int changes = 1 + static_cast<int>(random() % 6);
            for (int c = 0; c < changes; ++c) {
                bytes[random() % bytes.size()] = static_cast<uint8_t>(random());
            }
            if ((random() & 3) == 0) {
                bytes.resize(random() % bytes.size());
            }
        }
        if (!decode_plain(bytes, &deepest) || deepest > 34) {
            ++bad;
        }
    }
    check(bad == 0, std::to_string(fuzz_count) + " fuzzed buffers decode to plain values (" + std::to_string(bad) + " didn't)");
}

// --- 4. the file-deletion chain -----------------------------------------------------------------------------------
// The chain: a 0x48 naming DeleteMemCardFile (a C function: launch_script ran script, C function and member function
// symbols alike) with CardFileName = any path -> SaveCard::remove_file -> the disk's remove (DeleteFileA): any file
// the player's account may delete. Each control alone must stop it; the positive control proves the command really
// deletes a save.

bool file_exists(const std::filesystem::path& path)
{
    std::error_code error;
    return std::filesystem::exists(path, error);
}

void make_file(const std::filesystem::path& path)
{
    std::ofstream(path, std::ios::binary) << "netsec probe";
}

// A 0x48 message as the wire carries it - the header, then the parameters as the game writes a string component
// (type 3, the name's checksum, the text) and the end byte - through the real handler (SkateNet::on_remote_script_msg,
// 0x0056E380).
void send_run_script(uint32_t name, uint32_t param, const std::string& text)
{
    std::vector<uint8_t> bytes(online::kRunScriptHeaderSize);
    util::ByteWriter writer(bytes.data(), bytes.size());
    online::write_run_script(writer, {.name = name, .object_id = 0xFFFFFFFFU});
    bytes.push_back(kTypeString);
    put_u32(bytes, param);
    bytes.insert(bytes.end(), text.begin(), text.end());
    bytes.push_back(0);
    bytes.push_back(0);
    net::InboundMsgCtx context;
    context.set_body(bytes.data());
    context.set_body_size(static_cast<uint32_t>(bytes.size()));
    context.set_type_code(online::MessageId::kRunScript);
    modules::SkateNet::on_remote_script_msg(&context);
}

void check_file_deletion()
{
    namespace fs = std::filesystem;
    const fs::path folder = fs::temp_directory_path() / "thug2_netsec_check";
    std::error_code error;
    fs::remove_all(folder, error);
    fs::create_directories(folder / "Save", error);
    const fs::path previous = fs::current_path();
    fs::current_path(folder);
    game_config::hardware() = game_config::kHardwareWin32;
    save_cards::create_manager(true);
    const auto commands = std::to_array<script::NativeCommand>(
        {{.name = "DeleteMemCardFile", .function = &save_cards::delete_mem_card_file}});
    script::install_script_functions(commands);
    const uint32_t kDelete = hash("DeleteMemCardFile");

    const fs::path victim = folder / "victim.txt"; // outside Save\, by absolute path
    make_file(victim);
    const std::string victim_path = victim.string();
    for (const int mode : {0, 1}) {
        online::thugpro::set_peer_mode_override(mode);
        send_run_script(kDelete, hash("CardFileName"), victim_path);
        check(file_exists(victim), std::string("a 0x48 DeleteMemCardFile through the real handler leaves the file") +
                                  (mode ? " (THUGPRO mode)" : ""));
    }
    online::thugpro::set_peer_mode_override(-1);
    {
        // the capability flag alone: what launch_script / check::command ask (script_qb's gate, net_origin.h) for a
        // network-started script naming it
        const script::net_origin::Scope on_behalf(true);
        check(script::net_origin::refuses(kDelete), "a network-started script can't run DeleteMemCardFile");
    }
    // the path rule alone (a local call): nothing outside Save\ is opened or removed
    for (const std::string& path : {victim_path, std::string("Save/../victim.txt"), std::string(R"(Save\..\victim.txt)"),
                                    std::string(R"(..\victim.txt)"), std::string("victim.txt"), std::string("Save/sub/x.SKA"),
                                    std::string("Save/x.SKA:stream"), std::string("Save/.."), std::string("Save/.. "),
                                    std::string("Save/NUL"), std::string("Save/con.txt"), std::string("C:victim.txt"),
                                    std::string(R"(\\?\)") + victim_path, std::string("Save/*")}) {
        check(!save_cards::SaveCard::is_save_path(path.c_str()), "the save path rule refuses " + path);
        gsl::owner<script::Struct*> params = script::new_struct();
        params->append_word(hash("CardFileName"), path.c_str());
        save_cards::delete_mem_card_file(params, script::Context{});
        script::free_struct(params);
        check(file_exists(victim), "DeleteMemCardFile CardFileName=" + path + " leaves the file");
    }
    for (const char* path : {"Save/Skater.SKA", R"(save\My Park.PRK)", "SAVE/a..b.CAT"}) {
        check(save_cards::SaveCard::is_save_path(path), std::string("the save path rule allows ") + path);
    }
    {
        // positive control: the command does delete a save of the player's own, called locally
        make_file(folder / "Save" / "probe.SKA");
        gsl::owner<script::Struct*> params = script::new_struct();
        params->append_word(hash("CardFileName"), "Save/probe.SKA");
        save_cards::delete_mem_card_file(params, script::Context{});
        script::free_struct(params);
        check(!file_exists(folder / "Save" / "probe.SKA"), "a local DeleteMemCardFile still deletes a save (control)");
    }
    fs::current_path(previous);
    fs::remove_all(folder, error);
}

// --- 5. rounds RT-C / FIX-LINK: the transport --------------------------------------------------------------------
// A transport with no network (transport.h): every socket call succeeds, receive_from hands out the datagrams queued
// here, each from its own address, then "nothing waiting"; what is sent is kept.
class ScriptedTransport final : public net::Transport {
public:
    struct Datagram {
        std::vector<uint8_t> bytes;
        net::SocketAddress from;
    };
    std::vector<Datagram> queued;
    size_t next = 0;
    std::vector<std::vector<uint8_t>> sent;

    net::SocketId open_datagram() override { return 1; }
    int set_non_blocking(net::SocketId /*socket*/) override { return 0; }
    int allow_broadcast(net::SocketId /*socket*/) override { return 0; }
    int bind(net::SocketId /*socket*/, const net::SocketAddress& /*address*/) override { return 0; }
    int name_of(net::SocketId /*socket*/, net::SocketAddress* /*address*/, int* /*length*/) override { return 0; }
    int connect(net::SocketId /*socket*/, const net::SocketAddress& /*address*/) override { return 0; }
    int send(net::SocketId /*socket*/, const void* data, int length, int /*flags*/) override
    {
        const auto* bytes = static_cast<const uint8_t*>(data);
        sent.emplace_back(bytes, std::next(bytes, length));
        return length;
    }
    int send_to(net::SocketId socket, const void* data, int length, int flags, const net::SocketAddress& /*to*/) override
    {
        return send(socket, data, length, flags);
    }
    int receive(net::SocketId socket, void* buffer, int size, int flags) override
    {
        net::SocketAddress from{};
        int length = sizeof(from);
        return receive_from(socket, buffer, size, flags, &from, &length);
    }
    int receive_from(net::SocketId /*socket*/, void* buffer, int size, int /*flags*/, net::SocketAddress* from,
                     int* from_length) override
    {
        if (next >= queued.size()) {
            error_ = net::kErrorWouldBlock;
            return net::kSocketError;
        }
        const Datagram& datagram = queued[next++];
        const int length = std::min(size, static_cast<int>(datagram.bytes.size()));
        std::memcpy(buffer, datagram.bytes.data(), static_cast<size_t>(length));
        *from = datagram.from;
        *from_length = sizeof(net::SocketAddress);
        return length;
    }
    int close(net::SocketId /*socket*/) override { return 0; }
    int last_error() override { return error_; }
    uint32_t parse_address(const char* /*text*/) override { return 0; }
    const char* address_text(uint32_t /*address*/) override { return "0.0.0.0"; }
    const net::HostEntry* find_host(const char* /*name*/) override { return nullptr; }
    const char* host_name(const net::HostEntry* /*host*/) override { return ""; }
    uint32_t host_first_address(const net::HostEntry* /*host*/) override { return 0; }

    void queue(std::vector<uint8_t> bytes, uint32_t ip, uint16_t port)
    {
        queued.push_back({.bytes = std::move(bytes), .from = net::ipv4(ip, port)});
    }

private:
    int error_ = 0;
};

ScriptedTransport& scripted()
{
    static ScriptedTransport transport;
    return transport;
}

int count_connections(net::AppHost* app, bool foreign)
{
    int count = 0;
    net::ConnSearch search;
    for (const net::Conn* conn = app->begin_conn_walk(&search); conn; conn = net::AppHost::step_conn_walk(&search)) {
        count += conn->is_outsider() == foreign ? 1 : 0;
    }
    return count;
}

constexpr int kPeerCap = 20; // (Hub::make_server_app's max_clients for the game's session: kPeerLimit)

// A host app on the scripted transport, as the game's session makes it (LAN flags: broadcast, latency tests, foreign).
gsl::owner<net::HostEnd*> make_host()
{
    net::install_transport(scripted());
    scripted().queued.clear();
    scripted().next = 0;
    scripted().sent.clear();
    memory::Hub* pull = memory::Hub::get_pull();
    pull->enter_heap_scope(pull->network_heap());
    constexpr int kAppFlags = 0x01 | 0x04 | 0x10;
    gsl::owner<net::HostEnd*> server = memory::make_owned<net::HostEnd>(kAppFlags);
    pull->leave_heap_scope();
    server->prepare_all();
    server->set_peer_cap(kPeerCap);
    return server;
}

void drop_host(gsl::owner<net::HostEnd*> server)
{
    server->tear_down_state();
    delete server;
}

constexpr uint32_t kAttackerIp = 0x0A00000A; // 10.0.0.10

// RT-C-01 (fixed - this case expected the open behaviour before round FIX-LINK: 60 records for 60 datagrams): a record
// only for a datagram worth one, and the records counted.
void check_connection_cap()
{
    gsl::owner<net::HostEnd*> server = make_host();
    constexpr int kSenders = 60;
    for (int i = 0; i < kSenders; ++i) {
        // the smallest datagram the App took before: a latency response with an empty body - no handler takes it from
        // an unknown address, so it isn't worth a record now
        scripted().queue({0x02, 0x00, 0x00}, kAttackerIp, static_cast<uint16_t>(40000 + i));
    }
    server->pull_inbound();
    const int junk = count_connections(server, true);
    std::printf("RT-C-01: %d datagrams no handler takes from an unknown address -> %d connection records\n", kSenders, junk);
    check(junk == 0, "RT-C-01: a datagram nothing would read from an unknown address makes no record");
    drop_host(server);

    // connection requests (0x03: the transport's handler takes them from anyone) from 60 ports of one address
    server = make_host();
    for (int i = 0; i < kSenders; ++i) {
        scripted().queue({0x03, 0x00, 0x00}, kAttackerIp, static_cast<uint16_t>(40000 + i));
    }
    server->pull_inbound();
    const int one_address = count_connections(server, true);
    std::printf("RT-C-01: %d connection requests from %d ports of one address -> %d records (at most %d an address)\n",
                kSenders, kSenders, one_address, net::AppHost::kMaxOutsidersPerAddress);
    check(one_address == net::AppHost::kMaxOutsidersPerAddress, "RT-C-01: one address holds at most 4 foreign records");
    drop_host(server);

    // ... and from 60 addresses
    server = make_host();
    for (int i = 0; i < kSenders; ++i) {
        scripted().queue({0x03, 0x00, 0x00}, kAttackerIp + (static_cast<uint32_t>(i) << 24U), 40000);
    }
    server->pull_inbound();
    const int many = count_connections(server, true);
    std::printf("RT-C-01: %d connection requests from %d addresses -> %d records (at most %d), %d bytes of network "
                "heap\n",
                kSenders, kSenders, many, net::AppHost::kMaxOutsiders, many * 0x3D20);
    check(many == net::AppHost::kMaxOutsiders, "RT-C-01: at most 16 foreign records at once");
    check(many <= kPeerCap, "RT-C-01: the records are bounded");

    // session records (what an accepted join opens): the peer cap, 8 from one address
    int same = 0;
    for (int i = 0; i < 12; ++i) {
        same += server->opened_link({.ip = 0x0B00000A, .port = static_cast<uint16_t>(5154 + i), .flags = net::Conn::kFlagRemote})
                    ? 1
                    : 0;
    }
    check(same == net::AppHost::kMaxLinksPerAddress, "RT-C-01: at most 8 session records from one address");
    int others = 0;
    for (int i = 0; i < 30; ++i) {
        others += server->opened_link({.ip = 0x0C00000A + (static_cast<int>(i) << 24), .port = 5154, .flags = net::Conn::kFlagRemote})
                      ? 1
                      : 0;
    }
    check(same + others == kPeerCap && count_connections(server, false) == kPeerCap,
          "RT-C-01: session records stop at the peer cap (20)");
    drop_host(server);
}

// The session seal (RT-C-05 / RT-D-3) through the real receive and send paths.
void check_session_seal()
{
    namespace seal = wire::link_seal;
    gsl::owner<net::HostEnd*> server = make_host();
    constexpr uint32_t kPlayerIp = 0x1400000A; // 10.0.0.20
    constexpr uint16_t kPlayerPort = 5154;
    constexpr uint32_t kVanillaIp = 0x1500000A; // 10.0.0.21: a THUG2 / THUGPRO player
    net::Conn* ours = server->opened_link({.ip = kPlayerIp, .port = kPlayerPort, .flags = net::Conn::kFlagRemote});
    net::Conn* vanilla = server->opened_link({.ip = kVanillaIp, .port = kPlayerPort, .flags = net::Conn::kFlagRemote});
    check(ours && vanilla, "seal: two session records");
    if (!ours || !vanilla) {
        drop_host(server);
        return;
    }
    const uint64_t token = net::AppHost::issue_token(ours);
    net::AppHost::issue_token(vanilla); // (every accepted joiner is given one; THUG2's / THUGPRO's never send it back)
    check(token != 0, "seal: a token issued");
    const std::vector<uint8_t> plain = {0x0B, 0x00, 0x00}; // a disconnection request
    std::vector<uint8_t> sealed(seal::kSealSize);
    seal::write_seal(sealed, token);
    sealed.insert(sealed.end(), plain.begin(), plain.end());
    std::vector<uint8_t> wrong = sealed;
    wrong[4] ^= 0x10U;
    auto feed = [&](const std::vector<uint8_t>& bytes, uint32_t ip) {
        scripted().queue(bytes, ip, kPlayerPort);
        server->pull_inbound();
    };
    // before the client proves the token: its plain datagrams as before (the proceed is still on its way)
    feed(plain, kPlayerIp);
    check(ours->incoming().used == plain.size(), "seal: before it's proved - a plain datagram kept");
    feed(wrong, kPlayerIp);
    check(ours->incoming().used == plain.size(), "seal: the wrong token - dropped");
    feed(sealed, kPlayerIp);
    check(ours->guard().sealed_in && ours->guard().sealed_out, "seal: the right token - the connection sealed");
    check(ours->incoming().used == 2 * plain.size(), "seal: the seal stripped - the message after it kept");
    // a forger with the player's address and port (RT-C-05): a disconnection request, a forged ack...
    feed(plain, kPlayerIp);
    feed(wrong, kPlayerIp);
    check(ours->incoming().used == 2 * plain.size(), "seal: RT-C-05 - forged datagrams on a sealed connection dropped");
    check(ours->guard().seal_drops == 3, "seal: the drops counted");
    // a THUG2 / THUGPRO peer: nothing changes, whatever it sends
    feed(plain, kVanillaIp);
    feed(plain, kVanillaIp);
    check(vanilla->incoming().used == 2 * plain.size() && !vanilla->guard().sealed_in,
          "seal: a THUG2 / THUGPRO peer's datagrams as before");
    // sending: the sealed connection's datagrams carry the seal; the other's are unchanged
    scripted().sent.clear();
    const std::array<uint8_t, 3> message = {0x4C, 0x00, 0x00};
    server->transmit_to({.ip = kPlayerIp, .port = kPlayerPort}, message.data(), static_cast<int>(message.size()), 0);
    server->transmit_to({.ip = kVanillaIp, .port = kPlayerPort}, message.data(), static_cast<int>(message.size()), 0);
    uint64_t carried = 0;
    check(scripted().sent.size() == 2 && scripted().sent[0].size() == seal::kSealSize + message.size() &&
              seal::read_seal(scripted().sent[0], &carried) == seal::Opening::kSealed && carried == token,
          "seal: to the sealed connection - the seal in front");
    check(scripted().sent.size() == 2 && scripted().sent[1] == std::vector<uint8_t>(message.begin(), message.end()),
          "seal: to a THUG2 / THUGPRO peer - byte for byte as before");
    check(net::AppHost::packet_limit(ours) + seal::kSealSize == net::AppHost::packet_limit(vanilla),
          "seal: a sealed connection's packets keep the seal's room");
    // the hold budget (RT-C-07): the connection's own, then the heap's reserve
    check(server->may_hold(ours, 0x400), "budget: a message ahead of its turn held");
    ours->guard().held_ahead = static_cast<uint32_t>(net::AppHost::kConnHoldBudget - 0x100);
    check(!server->may_hold(ours, 0x400), "budget: RT-C-07 - past the connection's budget, not held");
    check(server->may_hold(vanilla, 0x400), "budget: another connection's own budget untouched");
    memory::Arena* heap = memory::Hub::get_pull()->network_heap();
    const size_t free_now = heap->largest_free();
    check(!server->may_hold(vanilla, free_now), "budget: RT-C-07 - never into the network heap's reserve");
    check(!server->may_hold(ours, free_now), "budget: RT-C-07 - nor for a sealed (ours) connection");
    ours->guard().held_ahead = 0;
    // every limit is the same for every kind of peer: the token never raises one (a modified build of ours holds a
    // valid token too)
    vanilla->guard().held_ahead = static_cast<uint32_t>(net::AppHost::kConnHoldBudget - 0x100);
    check(!server->may_hold(vanilla, 0x400), "budget: RT-C-07 - a THUG2 / THUGPRO connection's budget the same");
    vanilla->guard().held_ahead = 0;
    int more = 0;
    for (int i = 0; i < 30; ++i) {
        net::Conn* extra = server->opened_link({.ip = 0x0D00000A + (i << 24), .port = 5154, .flags = net::Conn::kFlagRemote});
        if (extra) {
            ++more;
            if ((i % 2) == 0) { // half of them sealed, as ours would be
                const uint64_t extra_token = net::AppHost::issue_token(extra);
                std::vector<uint8_t> proof(seal::kSealSize);
                seal::write_seal(proof, extra_token);
                (void)net::AppHost::open_datagram(extra, proof);
            }
        }
    }
    check(more + 2 == kPeerCap, "caps: RT-C-01 - sealed and unsealed connections count alike against the peer cap");
    drop_host(server);
}

// RT-C-06: the client's clock stamps (net_stamps.h).
void check_clock_stamps()
{
    using net::stamps::Result;
    uint32_t newest = 0;
    net::stamps::Run run{};
    net::stamps::track(newest, run, 100);
    check(newest == 100, "stamps: the first taken");
    check(net::stamps::track(newest, run, 101).result == Result::kFresh && newest == 101, "stamps: the next taken");
    const auto gap = net::stamps::track(newest, run, 110);
    check(gap.result == Result::kFresh && gap.skipped == 8 && newest == 110, "stamps: a gap after loss taken");
    check(net::stamps::track(newest, run, 110).result == Result::kRepeat, "stamps: a repeat");
    check(net::stamps::track(newest, run, 105).result == Result::kLate, "stamps: an older one late");
    // a forged stamp 4999 ahead (the original took it: ~5000 real packets late after it)
    check(net::stamps::track(newest, run, 110 + 4999).result == Result::kFarAhead && newest == 110,
          "stamps: RT-C-06 - a forged stamp far ahead not taken");
    int late = 0;
    for (uint16_t stamp = 111; stamp < 141; ++stamp) {
        late += net::stamps::track(newest, run, stamp).result == Result::kLate ? 1 : 0;
    }
    check(late == 0 && newest == 140, "stamps: RT-C-06 - the real packets after it aren't late");
    // a forged stamp inside the step (a lucky guess): the real clock comes back after a short run
    check(net::stamps::track(newest, run, 140 + 60).result == Result::kFresh, "stamps: a forged stamp within the step");
    late = 0;
    for (uint16_t stamp = 141; stamp < 171; ++stamp) {
        late += net::stamps::track(newest, run, stamp).result == Result::kLate ? 1 : 0;
    }
    check(late < net::stamps::kConfirmRun && newest == 170,
          "stamps: RT-C-06 - at most 7 real packets late, then the real clock again");
    // a long real loss: the stamps after it are taken after a short run
    int far_ahead = 0;
    for (uint16_t stamp = 470; stamp < 480; ++stamp) {
        far_ahead += net::stamps::track(newest, run, stamp).result == Result::kFarAhead ? 1 : 0;
    }
    check(far_ahead == net::stamps::kConfirmRun - 1 && newest == 479, "stamps: after a long loss the real clock taken");
    // wrapping round 65535 -> 0
    newest = 65530;
    run = {};
    check(net::stamps::track(newest, run, 3).result == Result::kFresh && newest == 3, "stamps: wrapping round");
}

// --- 6. round FIX-SDK: the host's CD-key checks and the viewer's port ----------------------------------------------
// RT-C-02: the CD-key SDK's answer came to a block holding the joined connection's pointer - freed when the joiner had
// left (a hostile client of any build: join, then leave before the key server answers). Now the check is known by
// the connection's running number: a gone connection's check is cancelled before the SDK can answer, and a late answer
// finds nothing. RT-C-14: the join request (0x50) waits for the answer.
int g_cancelled_checks = 0;

void check_cd_key_checks()
{
    static ScriptedTransport scripted;
    net::install_transport(scripted);
    memory::Hub* pull = memory::Hub::get_pull();
    pull->enter_heap_scope(pull->network_heap());
    constexpr int kAppFlags = 0x01 | 0x04 | 0x10;
    gsl::owner<net::HostEnd*> server = memory::make_owned<net::HostEnd>(kAppFlags);
    pull->leave_heap_scope();
    check(server->prepare_all(), "RT-C-02: the host app starts on the scripted transport");
    constexpr int kPeerCap = 20;
    server->set_peer_cap(kPeerCap);
    net::Conn* leaver = server->opened_link({.ip = 0x0A00000B, .port = 5153, .flags = net::Conn::kFlagRemote});
    net::Conn* stayer = server->opened_link({.ip = 0x0A00000C, .port = 5153, .flags = net::Conn::kFlagRemote});
    const uint32_t leaver_id = leaver->ident();
    const uint32_t stayer_id = stayer->ident();
    check(online::cd_key_checks::begin(leaver_id) && online::cd_key_checks::begin(stayer_id),
          "RT-C-02: a CD-key check begun for each joined connection");
    check(online::cd_key_checks::awaiting(leaver_id),
          "RT-C-14: a joined connection's join request (0x50) isn't taken while its check waits");
    server->sever_link(leaver); // (the joiner left - message 0x0B - its connection freed)
    g_cancelled_checks = 0;
    const int ended = online::cd_key_checks::sweep(server, [](int /*conn_ident*/) { ++g_cancelled_checks; });
    check(ended == 1 && g_cancelled_checks == 1,
          "RT-C-02: the check of the connection that went is cancelled in the CD-key SDK before it can answer");
    check(online::cd_key_checks::conclude(server, leaver_id, true) == nullptr,
          "RT-C-02: a late answer for the freed connection finds nothing (no read or write of it)");
    check(online::cd_key_checks::conclude(server, leaver_id, false) == nullptr,
          "RT-C-02: a late refusal for the freed connection finds nothing (no mark_stale on freed memory)");
    check(online::cd_key_checks::conclude(server, stayer_id, true) == stayer,
          "RT-C-02: the answer for a connection still there reaches it (control)");
    check(!online::cd_key_checks::awaiting(stayer_id), "RT-C-14: once answered, its join request is taken (control)");
    check(online::cd_key_checks::conclude(server, stayer_id, true) == nullptr, "RT-C-02: a second answer is ignored");
    server->sever_link(stayer);
    check(online::cd_key_checks::sweep(server, [](int /*conn_ident*/) { ++g_cancelled_checks; }) == 1 &&
              online::cd_key_checks::open_count() == 0,
          "RT-C-02: a passed check ends with its connection (the key is no longer \"in use\")");
}

// RT-A-05: the model viewer's port - closed unless [debug] viewer_network=1, on 127.0.0.1 only, and a script it is
// sent runs as a peer's. The case: the viewer's own handler (modules::on_remote_script_msg) asked to run
// DeleteMemCardFile on one of the player's saves - which the save path rule allows (Save\) - leaves the save.
void check_viewer_port()
{
    check(!modules::viewer_port_allowed(), "RT-A-05: the viewer's port stays closed without [debug] viewer_network=1");
    check(std::strcmp(modules::viewer_port_address(), "127.0.0.1") == 0, "RT-A-05: the viewer's port is loopback only");
    static script::netsec_test::RecordingHost recorder;
    script::install_host(recorder);
    const uint32_t kDelete = hash("DeleteMemCardFile");
    // the remote-script message: the command's name, then a structure (CardFileName = a save)
    std::vector<uint8_t> bytes;
    put_u32(bytes, kDelete);
    bytes.push_back(kTypeString);
    put_u32(bytes, hash("CardFileName"));
    const std::string path = "Save/viewer.SKA";
    bytes.insert(bytes.end(), path.begin(), path.end());
    bytes.push_back(0);
    bytes.push_back(0);
    net::InboundMsgCtx context;
    context.set_body(bytes.data());
    context.set_body_size(static_cast<uint32_t>(bytes.size()));
    modules::on_remote_script_msg(&context);
    check(recorder.launched == kDelete && recorder.as_peer && recorder.refused,
          "RT-A-05: a script the viewer's port names runs as a peer's - DeleteMemCardFile is refused to it");
    std::vector<uint8_t> scene(0x100, 0);
    std::memcpy(scene.data(), "scene", 5);
    context.set_body(scene.data());
    context.set_body_size(static_cast<uint32_t>(scene.size()));
    recorder.reset();
    modules::handle_reload_scene(&context);
    check(recorder.launched != 0 && recorder.as_peer, "RT-A-05: the viewer's ReloadScene runs as a peer's");
    recorder.reset();
    modules::handle_add_to_scene(&context);
    check(recorder.launched != 0 && recorder.as_peer, "RT-A-05: the viewer's AddToScene runs as a peer's");
    check(!script::net_origin::active(), "RT-A-05: the peer mark ends with the message");
}

void set_up()
{
    // (as the game's start-up does: the memory manager and its heaps, the symbol table, the script pools)
    memory::ensure_manager();
    memory::Hub::get_pull()->init_standard_heaps();
    script::create_symbol_table();
    memory::slot_pool_setup::set_up({.index = 0, .count = memory::sizes::at_hand().hash_items_});
    script::create_script_pools();
    fs::install_disk(fs::win32::disk()); // (the disk, as app/main.cpp installs it; no script runtime: none runs here)
}

} // namespace

int main(int argc, char** argv)
{
    tests::no_error_dialogs();
    int fuzz_count = 20000;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--fuzz") == 0) {
            fuzz_count = std::atoi(argv[i + 1]);
        }
    }
    set_up();
    check_capability_flag();
    check_allowlist();
    check_remote_flags();
    check_level_flags();
    check_decoder(fuzz_count);
    check_file_deletion();
    check_connection_cap();
    check_cd_key_checks();
    check_viewer_port();
    check_session_seal();
    check_clock_stamps();
    std::printf("netsec check: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
