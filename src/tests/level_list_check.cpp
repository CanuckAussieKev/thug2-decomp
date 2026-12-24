// NOT ORIGINAL - thug2_level_list_check.exe (round EDMAKE4): the level list scripts read again while a level is up, as
// the level editor's New Level and Import do (editor/level_editor_import.h reload_lists): every definition of the file
// is replaced - the old structures freed -, so what keeps the level up must hold names / ids, never the old
// structures. Read as the game reads a file (script::read_qb_file), over synthetic QB: a levels.qb with Level_A (its
// load script Load_A, the level up) and a career entry, then read again with Level_B added. Checks that the level up
// is still found by its load script with its values (the Skate module keeps only Load_A's checksum), the new level is
// found at once, and a career's entry looked up by its id (the front end's career
// look - ported_career::entry_of) reads the same values. Exit code 0 when every check passes.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>

#include "base/core/checksums.h"
#include "engine/memory/manager.h"
#include "engine/memory/memory_sizes.h"
#include "engine/memory/slab_bank.h"
#include "engine/script/cache.h"
#include "engine/script/load.h"
#include "engine/script/param_struct.h"
#include "engine/script/qb.h"
#include "game/skate/ported_career.h"
#include "game/skate/resident_front_end.h"
#include "tests/no_error_dialogs.h"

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

uint32_t hash(const char* text) { return checksums::hash_from_text(text); }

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
    word(b, hash(text));
}
void string(Bytes& b, const char* text)
{
    add(b, {QbToken::kString});
    const size_t length = std::strlen(text) + 1;
    word(b, static_cast<uint32_t>(length));
    b.insert(b.end(), text, text + length);
}
// `<key>=<name>` / `<key>="<text>"` inside a structure.
void key_name(Bytes& b, const char* key, const char* value)
{
    name(b, key);
    add(b, {QbToken::kEquals});
    name(b, value);
}
void key_text(Bytes& b, const char* key, const char* value)
{
    name(b, key);
    add(b, {QbToken::kEquals});
    string(b, value);
}
// `Level_<x> = {load_script=Load_<x> level="<scene>" name="<title>"}` (levels.qb's level structures).
void level(Bytes& b, const char* structure, const char* load, const char* scene, const char* title)
{
    name(b, structure);
    add(b, {QbToken::kEquals, QbToken::kStructStart});
    key_name(b, "load_script", load);
    key_text(b, "level", scene);
    key_text(b, "name", title);
    add(b, {QbToken::kStructEnd, QbToken::kEndOfLine});
}
void empty_script(Bytes& b, const char* script)
{
    add(b, {QbToken::kScriptStart});
    name(b, script);
    add(b, {QbToken::kEndOfLine, QbToken::kScriptEnd, QbToken::kEndOfLine});
}
// `ported_careers = [{career=<id> skin="<skin>"}]` (make_menu_level's careers, in Levels.qb).
void careers(Bytes& b, const char* career, const char* skin)
{
    name(b, "ported_careers");
    add(b, {QbToken::kEquals, QbToken::kArrayStart, QbToken::kStructStart});
    key_name(b, "career", career);
    key_text(b, "skin", skin);
    add(b, {QbToken::kStructEnd, QbToken::kArrayEnd, QbToken::kEndOfLine});
}

Bytes levels_file(bool with_b)
{
    Bytes qb;
    level(qb, "Level_A", "Load_A", "a", "Level A");
    empty_script(qb, "Load_A");
    if (with_b) {
        level(qb, "Level_B", "Load_B", "b", "Level B");
        empty_script(qb, "Load_B");
    }
    careers(qb, "career_x", "skin_x");
    add(qb, {QbToken::kEndOfFile});
    return qb;
}

bool text_is(script::Struct* structure, const char* key, const char* expected)
{
    const char* text = nullptr;
    return structure != nullptr && structure->fetch_text(hash(key), &text, 0) && text != nullptr &&
           std::strcmp(text, expected) == 0;
}

void check_read_again()
{
    script::read_qb_file("levels.qb", levels_file(false), 0, false, false);
    check(text_is(ported_career::resident_front_end::level_structure(hash("Load_A")), "level", "a"),
          "the level up (Load_A) found by its load script before");
    check(ported_career::resident_front_end::level_structure(hash("Load_B")) == nullptr, "no Load_B before");
    check(text_is(ported_career::entry_of(hash("career_x")), "skin", "skin_x"), "the career's entry by its id before");

    // (New Level / Import: the file made again with a level added, read again while Load_A is up)
    script::read_qb_file("levels.qb", levels_file(true), 0, false, false);
    script::Struct* up = ported_career::resident_front_end::level_structure(hash("Load_A"));
    check(text_is(up, "level", "a") && text_is(up, "name", "Level A"),
          "the level up still found by its load script, its values whole");
    check(text_is(ported_career::resident_front_end::level_structure(hash("Load_B")), "level", "b"),
          "the new level found at once (its load script known)");
    check(text_is(ported_career::entry_of(hash("career_x")), "skin", "skin_x"),
          "the career's entry by its id after: the same values");
    check(ported_career::entry_of(0U) == nullptr, "no career: no entry");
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
    check_read_again();
    std::printf("level list check: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
