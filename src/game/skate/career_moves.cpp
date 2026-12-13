// NOT ORIGINAL - a ported career's own moves and trick set (game/skate/career_moves.h).

#include "game/skate/career_moves.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/no_destroy.h"
#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/script/qb.h"
#include "platform/run_log.h"

namespace ported_career {

namespace {

uint32_t name_hash(const char* name) { return checksums::hash_from_text(name); }

const uint32_t kMoves = name_hash("moves");
const uint32_t kTrickSet = name_hash("trick_set");

// The move classes' names in an entry's `moves` (the pipeline's career_moves.ts MOVES), in Move's order.
const std::array<const char*, static_cast<size_t>(Move::kCount)> kMoveNames = {
    "acid_drop", "spine_transfer", "skitch", "wallplant", "wallpush", "natas_spin", "point_rail", "focus", "walking",
};

// A global the trick set put in THUG2's place: the set's field (its value lent to the symbol), the symbol, and THUG2's
// set aside (null where THUG2 had none).
struct Installed {
    script::Component* field{};
    script::SymbolTableEntry* career{};
    script::SymbolTableEntry* thug2{};
};

struct State {
    uint32_t career{};
    std::array<bool, static_cast<size_t>(Move::kCount)> refused{};
    uint32_t trick_set{};
    std::vector<Installed> installed;
};

State& state()
{
    static core::NoDestroy<State> instance;
    return instance.get();
}

// The trick set's fields made the globals of their names, THUG2's of those names taken out of the table and kept. Each
// field's value is lent to its symbol as it is (as a .qb's global is made, script/load.cpp parse_symbol_definition) and
// given back at the end - not copied: a copy (duplicate_component) keeps one of a structure's repeated flags, and a
// trigger names its buttons as flags - {TripleInOrder Up Up Triangle 400} would lose an Up.
void install_trick_set(script::Struct* set)
{
    State& s = state();
    memory::enter_heap_scope(memory::Hub::get_pull()->script_heap());
    int replaced = 0;
    for (script::Component* field = set->step_to_entry(nullptr); field; field = set->step_to_entry(field)) {
        if (field->name == 0U) {
            continue;
        }
        script::SymbolTableEntry* thug2 = script::find_symbol(field->name);
        if (thug2) {
            script::unlink_symbol(thug2);
            ++replaced;
        }
        script::SymbolTableEntry* mine = script::create_symbol(field->name);
        mine->set_type(script::value_kind(*field));
        mine->value() = field->value;
        field->value.clear();
        s.installed.push_back({.field = field, .career = mine, .thug2 = thug2});
    }
    memory::leave_heap_scope();
    get_log("career moves: the career's trick set %s in use (%zu globals, %d of them THUG2's set aside)",
            script::find_checksum_name_or_unknown(s.trick_set), s.installed.size(), replaced);
}

// The trick set's globals removed (their values given back to the set's fields) and THUG2's linked in again, in the
// reverse order.
void remove_trick_set()
{
    State& s = state();
    if (s.installed.empty()) {
        return;
    }
    for (auto it = s.installed.rbegin(); it != s.installed.rend(); ++it) {
        it->field->value = it->career->value();
        it->career->value().clear();
        it->career->set_type(script::QbValueKind::kInteger); // (nothing of its own left to free)
        script::clean_up_and_remove_symbol(it->career);
        if (it->thug2) {
            script::link_symbol(it->thug2);
        }
    }
    get_log("career moves: THUG2's tricks back (%zu globals)", s.installed.size());
    s.installed.clear();
}

} // namespace

bool move_allowed(Move move)
{
    const State& s = state();
    return s.career == 0U || !core::at(s.refused, static_cast<size_t>(move));
}

uint32_t trick_set_of(script::Struct* entry)
{
    uint32_t set = 0;
    if (entry) {
        entry->read_hash_value(kTrickSet, &set, 0);
    }
    return set;
}

void use_career_moves(script::Struct* entry, uint32_t career)
{
    drop_career_moves();
    State& s = state();
    s.career = career;
    script::Struct* moves = nullptr;
    std::vector<const char*> lacked;
    if (entry && entry->read_sub_struct(kMoves, &moves, 0) && moves) {
        for (size_t i = 0; i < kMoveNames.size(); ++i) {
            int had = 1;
            moves->fetch_int_value(name_hash(core::at(kMoveNames, i)), &had, 0);
            core::at(s.refused, i) = had == 0;
            if (had == 0) {
                lacked.push_back(core::at(kMoveNames, i));
            }
        }
    }
    std::string text;
    for (const char* move : lacked) {
        text += (text.empty() ? "" : " ") + std::string(move);
    }
    get_log("career moves: career %08x - its game lacked %zu of THUG2's moves%s%s", career, lacked.size(),
            lacked.empty() ? "" : ": ", text.c_str());
    s.trick_set = trick_set_of(entry);
    if (s.trick_set != 0U) {
        script::Struct* set = script::read_sub_struct(s.trick_set);
        if (set) {
            install_trick_set(set);
        } else {
            get_log("career moves: ERROR - the career's trick set %s isn't loaded - THUG2's tricks",
                    script::find_checksum_name_or_unknown(s.trick_set));
        }
    }
}

void drop_career_moves()
{
    State& s = state();
    remove_trick_set();
    s.career = 0;
    s.refused.fill(false);
    s.trick_set = 0;
}

} // namespace ported_career
