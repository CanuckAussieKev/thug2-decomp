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
//   thug2_netsec_check [--fuzz <count>]   (exit 0: all passed)

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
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
#include "game/online/remote_scripts.h"
#include "game/online/thugpro_peer.h"
#include "wire/play_messages.h"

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

void set_up()
{
    // (as the game's start-up does: the memory manager and its heaps, the symbol table, the script pools)
    memory::ensure_manager();
    memory::Hub::get_pull()->init_standard_heaps();
    script::create_symbol_table();
    memory::slot_pool_setup::set_up({.index = 0, .count = memory::sizes::at_hand().hash_items_});
    script::create_script_pools();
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
    check_decoder(fuzz_count);
    std::printf("netsec check: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
