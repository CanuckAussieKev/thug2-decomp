#include "engine/script/cache.h"
#include "engine/script/token_reader.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <span>

#include "base/core/layout_32bit.h"
#include "engine/memory/arena_alloc.h"
#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "engine/memory/slab_bank.h"
#include "engine/lists/key_map.h"
#include "engine/script/qb.h"
#include "engine/script/param_struct.h"
#include "engine/script/tokens.h"
#include "formats/lzss.h"
#include <gsl/pointers>
#include "base/core/checked_index.h"
#include "engine/script/script_state.h"
#include "base/core/no_destroy.h"
#include "engine/script/cscript.h"
#include "engine/script/host.h"
#include "engine/script/names.h"
#include "platform/run_log.h"
#include <functional>
#include <vector>

namespace script {

constexpr size_t kScriptCacheEntryOlderOffset = 0xC;
constexpr size_t kScriptCacheEntryNewerOffset = 0x10;
static_assert(core::layout_32bit(offsetof(ScriptCacheEntry, older) == kScriptCacheEntryOlderOffset && offsetof(ScriptCacheEntry, newer) == kScriptCacheEntryNewerOffset),
              "layout must match the original");

script::ScriptStore* script_store() { return script_state().script_store().get(); }

namespace {
// Buckets of the cache's table; the heap a new script leaves free; the most cache entries taken from their pool.
constexpr int kEntryTableBuckets = 8;
constexpr int kHeapSlackBytes = 0x80;
constexpr int kCacheEntryLimit = 100;

uint32_t& cache_references()
{
    static uint32_t cache_references{};
    return cache_references;
}

// NOT ORIGINAL (round T3CEND4 - ScriptStore::let_go_of_old_code): code mark_stale took off scripts still running it.
struct OldCode {
    gsl::owner<uint8_t*> code; // (from the script heap, as an entry's)
    uint32_t name;
};
std::vector<OldCode>& old_code()
{
    static core::NoDestroy<std::vector<OldCode>> kept;
    return kept.get();
}

} // namespace

// 0x00475AC0
void* ScriptCacheEntry::operator new(size_t size) noexcept
{
    return script_state().cache_entry_pools().carve(static_cast<unsigned int>(size));
}

// 0x00475B00
void ScriptCacheEntry::operator delete(void* entry) { script_state().cache_entry_pools().dealloc(entry); }

// 0x00475DD0
ScriptStore::ScriptStore()
{
    memory::Hub* manager = memory::Hub::get_pull();
    manager->enter_heap_scope(manager->script_heap());
    void* memory = memory::alloc(sizeof(lists::KeyMap));
    entries_ = memory ? memory::construct_in<lists::KeyMap>(memory, kEntryTableBuckets) : nullptr;
    memory::Hub::get_pull()->leave_heap_scope();
}

// 0x00476090
ScriptStore::~ScriptStore()
{
    // Every entry, by iterating the table (the iteration carries on from where it was after each removal).
    entries_->set_iter_bucket(-1);
    entries_->set_iter_item(nullptr);
    while (entries_->step_iterator() && entries_->iter_item()) {
        gsl::owner<ScriptCacheEntry*> entry = memory::adopt<ScriptCacheEntry*>(entries_->iter_item()->value);
        if (!entry) {
            break;
        }
        entries_->erase_entry(entry->name);
        // (left on the unused list: its links are just cleared)
        entry->older = nullptr;
        entry->newer = nullptr;
        if (entry->code) {
            park_script_code(entry->code, entry->name); // NOT ORIGINAL (tokens.h)
            memory::free_malloc(entry->code);
        }
        delete entry;
    }
    // NOT ORIGINAL (round T3CEND4): old code kept for scripts still running it goes with the cache
    for (const OldCode& old : old_code()) {
        forget_script_code(old.code);
        memory::free_malloc(old.code);
    }
    old_code().clear();
    if (lists::KeyMap* entries = entries_) {
        entries->~KeyMap();
        memory::dealloc(entries);
    }
}

// 0x00475A40
void ScriptStore::add_to_unused(ScriptCacheEntry* entry)
{
    entry->newer = nullptr;
    entry->older = newest_unused_;
    newest_unused_ = entry;
    if (entry->older) {
        entry->older->newer = entry;
    }
    if (!oldest_unused_) {
        oldest_unused_ = newest_unused_;
    }
}

// 0x00475A70
void ScriptStore::remove_from_unused(ScriptCacheEntry* entry)
{
    if (entry->newer) {
        entry->newer->older = entry->older;
    }
    if (entry->older) {
        entry->older->newer = entry->newer;
    }
    if (entry == newest_unused_) {
        newest_unused_ = entry->older;
    }
    if (entry == oldest_unused_) {
        oldest_unused_ = entry->newer;
    }
    entry->older = nullptr;
    entry->newer = nullptr;
}

// 0x00475B60
void ScriptStore::delete_entry(ScriptCacheEntry* entry)
{
    entries_->erase_entry(entry->name);
    remove_from_unused(entry);
    if (entry->code) {
        park_script_code(entry->code, entry->name); // NOT ORIGINAL (tokens.h)
        memory::free_malloc(entry->code);
    }
    gsl::owner<ScriptCacheEntry*> owned = memory::owned_element(entry); // (the store's: its table's value)
    delete owned;
}

// 0x00475BD0
void ScriptStore::make_room(int size, uint32_t /*name*/)
{
    while (size > static_cast<int>(memory::Hub::get_pull()->script_heap()->largest_free()) - kHeapSlackBytes) {
        delete_entry(oldest_unused_); // (null when nothing is left to drop: the original crashes too)
    }
    while (core::at(script_state().cache_entry_pools().pools(), script_state().cache_entry_pools().current())
                   ->taken_count() >= kCacheEntryLimit &&
           oldest_unused_) {
        delete_entry(oldest_unused_);
    }
}

// 0x00475E80
uint8_t* ScriptStore::fetch_script(uint32_t name)
{
    const SymbolTableEntry* symbol = resolve_symbol(name);
    if (symbol) {
        if (symbol->type() != QbValueKind::kScriptBody) {
            return nullptr;
        }
        name = symbol->name_value();
    } else {
        // NOT ORIGINAL: a script whose definition is gone isn't run from the cache. Removing a temporary load's new
        // script refreshes the cache by a name read from the freed symbol (process_pending_symbols, as the original
        // does), which misses, so its code stayed cached and calls by its name ran it - for a TypeScript script, a
        // definition already let go of. Entries still in use are left for release_script.
        return nullptr;
    }
    if (auto* entry = static_cast<ScriptCacheEntry*>(entries_->fetch_entry(name, true))) {
        ++entry->usage;
        remove_from_unused(entry);
        return entry->code;
    }
    if (!symbol) {
        return nullptr;
    }

    const StoredScript stored = read_stored_script(symbol->value().code());
    const uint32_t code_length = stored.size_;
    const uint32_t stored_size = stored.stored_size_;
    make_room(static_cast<int>(code_length), name);
    gsl::owner<script::ScriptCacheEntry*> entry{memory::make_owned_value<ScriptCacheEntry>()};
    memory::Hub* manager = memory::Hub::get_pull();
    manager->enter_heap_scope(manager->script_heap());
    auto* code = static_cast<uint8_t*>(memory::alloc_block(code_length));
    memory::Hub::get_pull()->leave_heap_scope();
    const std::span<uint8_t> script(code, code_length);
    note_code_block(script);
    unpark_stored_randoms(code, name); // NOT ORIGINAL (token_reader.h)
    if (stored_size < code_length) {
        // (not original: bounded by the script's length - lzss::unpack, decode's bytes for valid code)
        lzss::unpack(stored.code_.data(), stored_size, code, code_length, nullptr);
    } else {
        std::ranges::copy(stored.code_.first(code_length), script.begin());
    }
    prepare_script_tokens(script);
    // (a null entry - the pool full - is written through, as in the original)
    entry->code = code;
    entry->usage = 1;
    entry->name = name;
    entries_->store_entry(name, entry);
    return entry->code;
}

// 0x00475D60
void ScriptStore::release_script(uint32_t name)
{
    auto* entry = static_cast<ScriptCacheEntry*>(entries_->fetch_entry(name));
    if (!entry || --entry->usage != 0) {
        return;
    }
    if (delete_unused_) {
        delete_entry(entry);
    } else {
        add_to_unused(entry);
    }
}

// 0x00475FD0
void ScriptStore::mark_stale(uint32_t name)
{
    auto* entry = static_cast<ScriptCacheEntry*>(entries_->fetch_entry(name));
    if (!entry) {
        return;
    }
    const int usage = entry->usage;
    // NOT ORIGINAL: `name` no longer names a script - its definition removed (a ported career's skater layer given up,
    // career_moves.cpp; a temporary load's own script). There is nothing to decompress again: the original read through
    // the null fetch_script gives here. Code still in use stays until the last of its scripts lets go of it - the
    // remover stops the scripts left without code (host().stop_scripts_left_without_code, as unload_qb does), whose
    // release_script puts it on the unused list; a later definition of the name marks it stale again. Unused code goes now.
    if (const SymbolTableEntry* symbol = resolve_symbol(name); !symbol || symbol->type() != QbValueKind::kScriptBody) {
        if (usage == 0) {
            delete_entry(entry);
        }
        drop_parked_randoms(name);
        return;
    }
    // NOT ORIGINAL (round T3CEND4 - let_go_of_old_code): code scripts still use outlives its entry until they let go
    // of it (its stored randoms with it - the scripts running it keep theirs). (T3CEND: the THPS3 career begun from the
    // main menu - its game flow in the middle of a game flow step its source layer gave THPS3's code - ran the freed
    // step, tokens_at's Expects; THUG1's, the new front end's cars in the middle of Car_CheckForSkater01.)
    if (usage > 0 && entry->code) {
        old_code().push_back({.code = entry->code, .name = name});
        get_log("script cache: %s given other code while scripts run it - its old code kept till they're done with it",
                find_checksum_name_or_unknown(name));
        entry->code = nullptr;
    }
    delete_entry(entry);
    drop_parked_randoms(name); // NOT ORIGINAL (token_reader.h): a new definition starts afresh
    fetch_script(name);
    static_cast<ScriptCacheEntry*>(entries_->fetch_entry(name, true))->usage = usage;
    let_go_of_old_code();
}

void ScriptStore::let_go_of_old_code()
{
    std::vector<OldCode>& kept = old_code();
    if (kept.empty()) {
        return;
    }
    const auto in_use = [](std::span<const uint8_t> block) {
        const auto in_block = [block](const uint8_t* place) {
            return place != nullptr && !std::less<>()(place, block.data()) &&
                   !std::less<>()(block.data() + block.size(), place);
        };
        for (const Script* script = host().newest_script(); script; script = script->following()) {
            if (in_block(script->pc())) {
                return true;
            }
            for (int i = 0; i < script->call_depth(); ++i) {
                if (in_block(core::at(script->call_stack(), i).caller_frame_)) {
                    return true;
                }
            }
        }
        return false;
    };
    std::erase_if(kept, [&in_use](const OldCode& old) {
        const std::span<const uint8_t> block = noted_code_block(old.code);
        if (!block.empty() && in_use(block)) {
            return false;
        }
        get_log("script cache: %s's old code let go of - no script runs it now", find_checksum_name_or_unknown(old.name));
        forget_script_code(old.code); // (its stored randoms with it)
        memory::free_malloc(old.code);
        return true;
    });
}

void ScriptStore::drop_randoms(uint32_t name)
{
    if (const auto* entry = static_cast<ScriptCacheEntry*>(entries_->fetch_entry(name)); entry && entry->code) {
        forget_code_randoms(entry->code);
    }
    drop_parked_randoms(name);
}

// 0x00476040
ScriptStore* create_script_cache(bool create)
{
    if (!script_state().script_store() && create) {
        script_state().script_store() = std::make_unique<ScriptStore>();
    }
    ++cache_references();
    return script_state().script_store().get();
}

// 0x00475A00
void release_script_cache()
{
    if (cache_references() > 1) {
        --cache_references();
        return;
    }
    memory::destroy_then_clear(script_state().script_store());
    cache_references() = 0;
}

} // namespace script
