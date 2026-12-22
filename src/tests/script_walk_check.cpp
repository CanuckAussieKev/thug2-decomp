// NOT ORIGINAL - thug2_script_walk_check.exe (round WALKMEMBER): the script-call walk (level_nodes::for_each_script_call,
// engine/script/nodes.cpp - the original's 0x0045C950, which the gap list, the level editor's triggers and the editor
// camera read declarations through) over synthetic QB read as the game reads a file. A name right after a `.` is a
// member's key (`x = ((list[0]).<key>)`), never a call: the walk steps over it and goes on to the statements after it
// - the original took it for a call when it named a script or a function, skipped to the statement's end from inside
// the parentheses and read on past the script's code. Exit code 0 when every check passes.

#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <initializer_list>
#include <span>
#include <vector>

#include "tests/no_error_dialogs.h"
#include "base/core/checksums.h"
#include "engine/memory/manager.h"
#include "engine/memory/memory_sizes.h"
#include "engine/memory/slab_bank.h"
#include "engine/script/cache.h"
#include "engine/script/load.h"
#include "engine/script/nodes.h"
#include "engine/script/param_struct.h"
#include "engine/script/qb.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char* what)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAILED: %s\n", what);
    }
}

// QB tokens (engine/script/qb.h).
using Bytes = std::vector<uint8_t>;
using script::QbToken;
void add(Bytes& b, std::initializer_list<QbToken> tokens)
{
    for (const QbToken token : tokens) {
        b.push_back(static_cast<uint8_t>(token));
    }
}
void word(Bytes& b, uint32_t value)
{
    constexpr int kBitsPerByte = 8;
    for (size_t i = 0; i < sizeof(value); ++i) {
        b.push_back(static_cast<uint8_t>(value >> (kBitsPerByte * i)));
    }
}
void name(Bytes& b, const char* text)
{
    add(b, {QbToken::kName});
    word(b, checksums::hash_from_text(text));
}
void integer(Bytes& b, uint32_t value)
{
    add(b, {QbToken::kInteger});
    word(b, value);
}
// `<call> id=<id>` and its line's end.
void call(Bytes& b, const char* function, const char* id)
{
    name(b, function);
    name(b, "id");
    add(b, {QbToken::kEquals});
    name(b, id);
    add(b, {QbToken::kEndOfLine});
}
// `x = ((list[0]).<key>)` and its line's end.
void keyed(Bytes& b, const char* key)
{
    name(b, "x");
    add(b, {QbToken::kEquals, QbToken::kOpenParenthesis, QbToken::kOpenParenthesis});
    name(b, "list");
    add(b, {QbToken::kArrayStart});
    integer(b, 0);
    add(b, {QbToken::kArrayEnd, QbToken::kCloseParenthesis, QbToken::kDot});
    name(b, key);
    add(b, {QbToken::kCloseParenthesis, QbToken::kEndOfLine});
}
void script_start(Bytes& b, const char* script)
{
    add(b, {QbToken::kScriptStart});
    name(b, script);
    add(b, {QbToken::kEndOfLine});
}
void script_end(Bytes& b) { add(b, {QbToken::kScriptEnd, QbToken::kEndOfLine}); }

// The ids of the target's calls the walk reported, in order.
std::vector<uint32_t>& reported()
{
    static std::vector<uint32_t> ids;
    return ids;
}
void report(script::Struct* params, const uint8_t* /*call*/)
{
    uint32_t id = 0;
    params->read_hash_value(checksums::hash_from_text("id"), &id, 0);
    reported().push_back(id);
}

void check_member_keys()
{
    // Trg: a key that is a script's name (Keyed), then a call to the target (Target id=A). Keyed calls Target id=B:
    // the walk must not follow it. The target is a script too (the walk reports a call to a script that is its
    // target as it does a function's).
    Bytes qb;
    script_start(qb, "Trg");
    keyed(qb, "Keyed");
    call(qb, "Target", "A");
    script_end(qb);
    script_start(qb, "Keyed");
    call(qb, "Target", "B");
    script_end(qb);
    script_start(qb, "Target");
    script_end(qb);
    add(qb, {QbToken::kEndOfFile});
    script::read_qb_file("script_walk_check.qb", qb, 0, false, false); // (no running scripts to restart)

    reported().clear();
    level_nodes::for_each_script_call(
        {.script = checksums::hash_from_text("Trg"), .target = checksums::hash_from_text("Target")}, &report,
        nullptr, 0);
    check(reported() == std::vector<uint32_t>{checksums::hash_from_text("A")},
          "a script's name after a `.` is a key: not followed, the call after it found");
}

void set_up()
{
    // (as the game's start-up does: the memory manager and its heaps, the symbol table, the script pools, the
    // script cache)
    memory::ensure_manager();
    memory::Hub::get_pull()->init_standard_heaps();
    script::create_symbol_table();
    memory::slot_pool_setup::set_up({.index = 0, .count = memory::sizes::at_hand().hash_items_});
    script::create_script_pools();
    script::create_script_cache(true);
}

} // namespace

int main()
{
    tests::no_error_dialogs();
    set_up();
    check_member_keys();
    std::printf("script walk check: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
