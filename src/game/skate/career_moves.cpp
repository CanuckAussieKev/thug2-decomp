// NOT ORIGINAL - a ported career's own moves and trick set (game/skate/career_moves.h).

#include "game/skate/career_moves.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <unordered_set>
#include <vector>

#include "base/core/checked_index.h"
#include "base/core/checksums.h"
#include "base/core/no_destroy.h"
#include "engine/assets/resource_registry.h"
#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "engine/objects/entity.h"
#include "engine/script/clips_ahead.h"
#include "engine/script/cscript.h"
#include "engine/script/host.h"
#include "engine/script/load.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/script/qb.h"
#include "game/commands/game_cfuncs.h"
#include "game/online/gamenet_manager.h"
#include "game/online/net_game_state.h"
#include "game/skate/career_rules.h"
#include "game/skate/resident_front_end.h"
#include "game/skate/skate_module.h"
#include "platform/run_log.h"

namespace ported_career {

namespace {

uint32_t name_hash(const char* name) { return checksums::hash_from_text(name); }

const uint32_t kMoves = name_hash("moves");
const uint32_t kTrickSet = name_hash("trick_set");
const uint32_t kTrickSetLacks = name_hash("trick_set_lacks");
const uint32_t kSkaterLayer = name_hash("skater_layer");
const uint32_t kTrickAnims = name_hash("trick_anims");
const uint32_t kCasSet = name_hash("cas_set");
const uint32_t kFrontEndLayer = name_hash("front_end_layer");
const uint32_t kSourceLayer = name_hash("source_layer");     // (round SRCDEFS)
const uint32_t kSourceGlobals = name_hash("source_globals"); // (round SRCDEFS)
const uint32_t kLevelLayer = name_hash("level_layer");       // (round TWIN7)
const uint32_t kLevelGlobals = name_hash("level_globals");   // (round TWIN7)
const uint32_t kSourceGame = name_hash("source_game");       // (round TWIN7: a level structure's / an entry's)
const uint32_t kCareers = name_hash("ported_careers");
const uint32_t kFrontEnd = name_hash("front_end");
const uint32_t kSwitches = name_hash("switches");
const uint32_t kBodyType = name_hash("body_type");
const uint32_t kValue = name_hash("value");
const uint32_t kTrickStyle = name_hash("trickstyle"); // (round TWINTH25)
constexpr std::size_t kBodyTypeSkaters = 8;

// (round T3CAS6) each skater's body type (note_body_type), by skater number
std::array<uint32_t, kBodyTypeSkaters>& body_types()
{
    static std::array<uint32_t, kBodyTypeSkaters> types{};
    return types;
}

// (round TWINTH25) each skater's trickstyle (note_trick_style), by skater number
std::array<uint32_t, kBodyTypeSkaters>& trick_styles()
{
    static std::array<uint32_t, kBodyTypeSkaters> styles{};
    return styles;
}

// An appearance's body type (its body_type={value=<type>}; 0 for none).
uint32_t body_type_of(script::Struct* appearance)
{
    uint32_t type = 0;
    script::Struct* body = nullptr;
    if (appearance != nullptr && appearance->read_sub_struct(kBodyType, &body, 0) && body != nullptr) {
        body->read_hash_value(kValue, &type, 0);
    }
    return type;
}

// A profile info's trickstyle (0 for none).
uint32_t trick_style_of(script::Struct* info)
{
    uint32_t style = 0;
    if (info != nullptr) {
        info->read_hash_value(kTrickStyle, &style, 0);
    }
    return style;
}

// Whether `params` names no `key`, or names `value`.
bool wanted_or_absent(script::Struct* params, uint32_t key, uint32_t value)
{
    uint32_t wanted = 0;
    return !params->read_hash_value(key, &wanted, 0) || wanted == value;
}

// The move classes' names in an entry's `moves` (the pipeline's career_moves.ts MOVES), in Move's order.
const std::array<const char*, static_cast<size_t>(Move::kCount)> kMoveNames = {
    "acid_drop",  "spine_transfer", "skitch",     "wallplant", "vert_wallplant", "sticker_slap",   "wallpush",
    "natas_spin", "point_rail",     "focus",      "projectile", "pressure",      "created_trick", "recover_in_air",
    "turnaround", "hip_transfer",
};

// A global a career's set put in THUG2's place: the set's field (its value lent to the symbol; null for a skater-layer
// script, whose code is lent from the set's script), the symbol, and THUG2's set aside (null where THUG2 had none).
// (round BATCH13) One list for the trick set, the skater layer and the Create-a-Skater set: every name in it is held
// (script/load.h definition_held), so a file loaded while the career runs - a level's script of a layer name, THUG2's
// CAS screens' option lists - keeps the career's; all given back together, in the reverse order.
struct Installed {
    script::Component* field{};
    script::SymbolTableEntry* career{};
    script::SymbolTableEntry* thug2{};
    uint32_t lent_from{}; // (round CAREERFIX) a layer script's: the set's script whose code it runs
};

struct State {
    uint32_t career{};
    std::array<bool, static_cast<size_t>(Move::kCount)> refused{};
    // the entry's switches: THUG2's global flags read as on, their constants' names, their moves (round CAREERRULES: a
    // move's rule switched on lets its switch read as stored) and whether the log has said so
    std::vector<int> forced_flags;
    std::vector<uint32_t> forced_names;
    std::vector<uint32_t> forced_moves;
    std::vector<bool> forced_logged;
    uint32_t trick_set{};
    uint32_t cas_set{}; // (round CAREERCAS) its game's Create-a-Skater set in use (0: THUG2's)
    std::vector<Installed> installed;
    // (round CAREERSHOP2) the front-end layer's names: lent only while its game's front-end level is the level loaded
    // (front_end_level_launched) - the career's skater select before it runs in THUG2's main menu
    uint32_t front_end_layer{};
    uint32_t front_end_level{};
    std::vector<Installed> front_end_installed;
    uint32_t lent_layer{}; // (round FEHOME) the layer front_end_installed holds: the career's or the level's (0: none)
    // (round TWIN7) the level layer lent outside a career (place_level_layer): its names, and the entry's layer (0: none)
    std::vector<Installed> level_installed;
    uint32_t level_layer{};
    // (round CAREERTRICKS) THUG2's trick structures the career's game had none of, taken out of the table while it runs
    std::vector<script::SymbolTableEntry*> set_aside;
    std::unordered_set<uint32_t> set_names; // (round SPECIALS) the set's field names - career_has_trick
    // (round CAREERCAS2) every installed global's name: a file loaded while the career runs keeps the career's value
    // (script/load.h definition_held - THUG2's CAS screens' mainmenu_cas.qb defines edit_skater_head_options...)
    std::unordered_set<uint32_t> held;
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
// (round CAREERCAS) `tricks`: the trick set's - its names the career's tricks (career_has_trick); the Create-a-Skater
// set's globals are put in place the same way, not tricks.
bool held_by_career(uint32_t name) { return state().held.contains(name); }

// (round BATCH13) A name put in the career's hands: THUG2's symbol of it taken out of the table and kept, a new one made
// for the career's value or code, the name held against later definitions. `field`: see Installed.
script::SymbolTableEntry* put_in_place(uint32_t name, script::Component* field, int& replaced,
                                       std::vector<Installed>* into = nullptr)
{
    State& s = state();
    script::set_definition_held_hook(&held_by_career);
    script::SymbolTableEntry* thug2 = script::find_symbol(name);
    if (thug2) {
        script::unlink_symbol(thug2);
        ++replaced;
    }
    script::SymbolTableEntry* mine = script::create_symbol(name);
    (into != nullptr ? *into : s.installed).push_back({.field = field, .career = mine, .thug2 = thug2});
    s.held.insert(name);
    return mine;
}

// (round TWINTH11) `shared`: another set of the same game whose field of a name both sets hold is that global's one store
// - lent in place of this set's (the career's source globals lend the level globals' field: one value per source global,
// whichever set has it in use - the counters THPS4's car scripts step carry from free skate into the career and back).
void install_set(script::Struct* set, bool tricks, const char* what = nullptr, std::vector<Installed>* into = nullptr,
                 script::Struct* shared = nullptr)
{
    State& s = state();
    memory::enter_heap_scope(memory::Hub::get_pull()->script_heap());
    int replaced = 0;
    int installed = 0;
    int stored = 0;
    for (script::Component* own = set->step_to_entry(nullptr); own; own = set->step_to_entry(own)) {
        if (own->name == 0U) {
            continue;
        }
        script::Component* field = own;
        if (script::Component* store = shared != nullptr ? shared->find_component(own->name) : nullptr) {
            field = store;
            ++stored;
        }
        script::SymbolTableEntry* mine = put_in_place(field->name, field, replaced, into);
        mine->set_type(script::value_kind(*field));
        mine->value() = field->value;
        field->value.clear();
        if (tricks) {
            s.set_names.insert(field->name);
        }
        ++installed;
    }
    memory::leave_heap_scope();
    get_log("career moves: the career's %s %s in use (%d globals, %d of them THUG2's set aside, %d from its game's one "
            "store)",
            what != nullptr ? what : (tricks ? "trick set" : "Create-a-Skater set"),
            what != nullptr ? "" : script::find_checksum_name_or_unknown(tricks ? s.trick_set : s.cas_set), installed,
            replaced, stored);
}

// (round CAREERTRICKS) THUG2's trick structures the set has none of (the entry's trick_set_lacks: a list make_menu_level
// makes - career_tricks.ts) taken out of the table, so a THUG2 trick reads as absent while the career runs - the career's
// trick namespace is its game's only. Kept, and linked in again at the end.
void set_aside_lacked(script::Array* lacks)
{
    State& s = state();
    for (uint32_t i = 0; i < lacks->extent(); ++i) {
        script::SymbolTableEntry* thug2 = script::find_symbol(lacks->fetch_part(i));
        if (thug2) {
            script::unlink_symbol(thug2);
            s.set_aside.push_back(thug2);
        }
    }
    get_log("career moves: %zu of THUG2's tricks its game had none of set aside", s.set_aside.size());
}

// (round CAREERSKATER) The source game's skater layer installed: each field of the entry's skater_layer -
// {<name>=<the set's script> ...}, make_menu_level's career_tricks.ts - gives `name` the set's script's code (lent, as the
// trick set's values are), THUG2's script of the name taken out of the table and kept. So every caller of the name -
// the engine, an exception, a trick's Scr, a Goto, THUG2's own scripts - runs the source game's script while the career
// runs. As a .qb load redefining a script does (load.h): the name's cached code dropped and the scripts running or
// calling it begun again (restart_changed_scripts: the new symbols are marked new).
// (round TWIN11) `relaunch` false: nothing running is begun again (settle_changed_scripts) - see use_career_moves.
void install_skater_layer(script::Struct* layer, const char* what = "skater layer",
                          std::vector<Installed>* into = nullptr, bool relaunch = true)
{
    script::ScriptStore* cache = script::script_store_instance();
    int replaced = 0;
    int installed = 0;
    int missing = 0;
    for (script::Component* field = layer->step_to_entry(nullptr); field; field = layer->step_to_entry(field)) {
        uint32_t own_name = 0;
        if (field->name == 0U || !layer->read_hash_value(field->name, &own_name, 0)) {
            continue;
        }
        script::SymbolTableEntry* own = script::find_symbol(own_name);
        if (!own || own->type() != script::QbValueKind::kScriptBody) {
            ++missing;
            continue;
        }
        script::SymbolTableEntry* mine = put_in_place(field->name, nullptr, replaced, into);
        mine->set_type(script::QbValueKind::kScriptBody);
        mine->value().set_code(own->value().code());
        (into != nullptr ? *into : state().installed).back().lent_from = own_name;
        ++installed;
        if (cache) {
            script::remove_from_script_cache(field->name);
        }
    }
    if (relaunch) {
        script::restart_changed_scripts();
    } else {
        // (round T3CEND4) Nothing begun again (TWIN11): a script in the middle of a name given other code goes on with
        // the code it began - the cache keeps that code till no script runs it (ScriptStore::let_go_of_old_code; T3CEND
        // began such scripts again, and every script naming an installed name with them - THUG1's career, the new front
        // end's cars' Car_CheckForSkater01, stepped the career's skater-check counter: NJ's skitched car out of phase).
        script::settle_changed_scripts();
    }
    get_log("career moves: its game's %s in use (%d scripts, %d of them THUG2's set aside)%s", what, installed, replaced,
            missing != 0 ? " - ERROR: some of its scripts aren't loaded" : "");
}

// (round T3CAS7) The career's tricks' clips (its game's, retargeted onto THUG2's skater: the entry's `trick_anims`, the
// load script make_menu_level's career_anims.ts writes) loaded with the career, as its skater layer is installed - not
// with each level: the layer's scripts run wherever the career's skater is, the skate shop's too (its Create-a-Skater
// idle, SkaterInit's idle on the skater select), and a clip they play that isn't loaded leaves the skater in no pose.
// Permanent, on the bottom-up heap, once a session - as a skater skeleton's own clips (skater_rig::load_wanted) and the
// game's start-up loads its skater's: a level's unload keeps them.
void load_trick_anims(script::Struct* entry)
{
    static core::NoDestroy<std::unordered_set<uint32_t>> loaded;
    uint32_t script_name = 0;
    if (entry == nullptr || !entry->read_hash_value(kTrickAnims, &script_name, 0) || script_name == 0U ||
        loaded.get().contains(script_name)) {
        return;
    }
    if (script::clips_ahead::take(script_name)) { // (round RESUMELIVE: brought in while the main menu was up)
        loaded.get().insert(script_name);
        return;
    }
    if (!script::script_exists(script_name)) {
        get_log("career moves: ERROR - the career's clips' load script %s isn't loaded",
                script::find_checksum_name_or_unknown(script_name));
        return;
    }
    assets::ResourceRegistry* assets = assets::asset_manager();
    const bool permanent = assets->get_permanent_by_default();
    assets->set_permanent_by_default(true);
    memory::enter_heap_scope(memory::bottom_up_heap());
    script::launch_script(script_name, nullptr, nullptr, false, nullptr);
    memory::leave_heap_scope();
    assets->set_permanent_by_default(permanent);
    loaded.get().insert(script_name);
    get_log("career moves: its tricks' clips loaded with the career (%s)", script::find_checksum_name_or_unknown(script_name));
}

// Every global of `list` removed - a set's value given back to its field, a layer script's code (the set's script's)
// let go unfreed - and THUG2's linked in again, in the reverse order; the scripts running or calling a layer name begun
// again with THUG2's script (marked new for restart_changed_scripts); those running a name only the career had stopped.
// Its names no longer held. Returns the globals given back.
size_t give_back(std::vector<Installed>& list, const char* what)
{
    State& s = state();
    if (list.empty()) {
        return 0;
    }
    script::ScriptStore* cache = script::script_store_instance();
    size_t globals = 0;
    size_t scripts = 0;
    std::vector<uint32_t> gone; // (the layer's names THUG2 has no script of)
    // (round CAREERFIX) the set's scripts the layer lent its code from, but not those that are themselves a layer name
    std::vector<uint32_t> lent;
    {
        std::unordered_set<uint32_t> facing;
        for (const Installed& one : list) {
            facing.insert(one.career->name_value());
        }
        for (const Installed& one : list) {
            if (one.lent_from != 0U && !facing.contains(one.lent_from) && std::ranges::find(lent, one.lent_from) == lent.end()) {
                lent.push_back(one.lent_from);
            }
        }
    }
    for (auto it = list.rbegin(); it != list.rend(); ++it) {
        const uint32_t name = it->career->name_value();
        if (it->field) {
            it->field->value = it->career->value();
            ++globals;
        } else {
            ++scripts;
        }
        it->career->value().clear();
        it->career->set_type(script::QbValueKind::kInteger); // (nothing of its own left to free)
        script::clean_up_and_remove_symbol(it->career);
        if (it->thug2) {
            script::link_symbol(it->thug2);
        }
        if (it->field == nullptr) {
            if (it->thug2) {
                it->thug2->unknown0() |= 1U; // (new again: restart_changed_scripts begins its callers again)
                if (cache) {
                    script::remove_from_script_cache(name);
                }
            } else {
                gone.push_back(name);
            }
        }
    }
    if (scripts != 0U) {
        // (round CAREERFIX) No script runs the career's skater layer once it is given up - on any object, the skater's,
        // a ped's, a screen element's, at any level of its calls. First those running or calling a name THUG2 has are
        // begun again on THUG2's script (from their bottom level: one begun on a name THUG2 hasn't stops - bind_script);
        // then every script still running a layer name only the career's game had, or one of the set's scripts the layer
        // lent (spawned under its own name), is stopped as unload_qb stops those left without code - its uses of the
        // cached code given back, and a gone name's code then dropped (ScriptStore::mark_stale). Before, that code was
        // freed under the scripts still running it.
        script::restart_changed_scripts();
        for (const uint32_t name : gone) {
            script::host().stop_scripts_referring_to(name);
            if (cache) {
                script::remove_from_script_cache(name);
            }
        }
        for (const uint32_t name : lent) {
            script::host().stop_scripts_referring_to(name);
        }
        get_log("career moves: THUG2's %s scripts back (%zu; %zu only its game had given up)", what, scripts, gone.size());
    }
    for (const Installed& one : list) {
        s.held.erase(one.career->name_value());
    }
    list.clear();
    return globals;
}

void remove_front_end_layer()
{
    give_back(state().front_end_installed, "front-end");
    state().lent_layer = 0;
}

void remove_level_layer()
{
    give_back(state().level_installed, "level layer's");
    state().level_layer = 0;
}

// (round TWIN7) The ported career entry of the game `game` (a level structure's source_game) that has a level layer, or
// null.
script::Struct* level_layer_entry(const char* game)
{
    script::Array* careers = script::fetch_list(kCareers);
    for (uint32_t i = 0; careers != nullptr && i < careers->extent(); ++i) {
        script::Struct* entry = careers->struct_at(i);
        const char* its = nullptr;
        uint32_t layer = 0;
        if (entry != nullptr && entry->fetch_text(kSourceGame, &its, 0) && its != nullptr &&
            checksums::hash_from_text(its) == checksums::hash_from_text(game) &&
            entry->read_hash_value(kLevelLayer, &layer, 0) && layer != 0U) {
            return entry;
        }
    }
    return nullptr;
}

// (round TWIN7) A level's load script about to run with no career: the level's game's level layer - its career entry's
// level_layer, the scripts of its source layer the game's levels reach outside a career (make_menu_level's
// career_definitions.ts: their free-skate scripts and what the engine starts there - the ped and car scripts, the object
// builders, the game flow) and its level_globals - lent while a level of that game (its level structure's source_game)
// is the level, given back at any other level and when a career begins (its whole source layer is then the career's).
// One rule, keyed on the level's game: THUG1's NJ runs THUG1's ped_standing_idle in free skate as in its career.
// (Not in a net game yet: what of the layer reaches a net game's goals and game flow is a question for the user - TWIN7.)
void place_level_layer(uint32_t level)
{
    State& s = state();
    script::Struct* entry = nullptr;
    const char* game = nullptr;
    if (s.career == 0U && level != 0U) {
        script::Struct* structure = resident_front_end::level_structure(level);
        if (structure != nullptr && structure->fetch_text(kSourceGame, &game, 0) && game != nullptr && *game != '\0') {
            entry = level_layer_entry(game);
        }
    }
    uint32_t wanted = 0;
    if (entry != nullptr) {
        entry->read_hash_value(kLevelLayer, &wanted, 0);
    }
    if (wanted != 0U && online::online_hub()->in_net_game()) {
        get_log("career moves: %s's level layer held back - a net game (TWIN7: the user's question)", game);
        wanted = 0;
    }
    if (wanted == s.level_layer) {
        return;
    }
    remove_level_layer();
    if (wanted == 0U) {
        return;
    }
    script::Struct* layer = script::read_sub_struct(wanted);
    if (layer == nullptr) {
        get_log("career moves: ERROR - %s's level layer %s isn't loaded - THUG2's scripts", game,
                script::find_checksum_name_or_unknown(wanted));
        return;
    }
    install_skater_layer(layer, "level layer", &s.level_installed);
    uint32_t globals = 0;
    if (entry->read_hash_value(kLevelGlobals, &globals, 0) && globals != 0U) {
        if (script::Struct* set = script::read_sub_struct(globals)) {
            install_set(set, false, "level globals", &s.level_installed);
        }
    }
    s.level_layer = wanted;
}

// The trick set, the layers and the Create-a-Skater set given back (give_back), THUG2's tricks the career's game lacked
// linked in again.
void remove_trick_set()
{
    State& s = state();
    for (auto it = s.set_aside.rbegin(); it != s.set_aside.rend(); ++it) {
        script::link_symbol(*it);
    }
    s.set_aside.clear();
    remove_level_layer(); // (round TWIN7: the layers given back in the reverse of their order - the level's is last)
    remove_front_end_layer();
    if (s.installed.empty()) {
        return;
    }
    const size_t globals = give_back(s.installed, "skater");
    get_log("career moves: THUG2's tricks%s back (%zu globals)", s.cas_set != 0U ? " and Create-a-Skater" : "", globals);
    s.set_names.clear();
    s.held.clear();
}

// (round CAREERSHOP2) The front-end layer in use while its game's front-end level is the level loaded, given back when
// another is. (round FEHOME) Any other level whose level structure names a front_end_layer (the level THUG2's own front
// end runs in when it isn't THUG2's main-menu level - make_menu_level's home_front_end.ts) has that one lent: one
// layer at a time, the career's in its front-end level, the level's own elsewhere.
void place_front_end_layer(uint32_t level)
{
    State& s = state();
    uint32_t wanted = 0;
    const char* whose = "the career's";
    if (s.front_end_layer != 0U && level == s.front_end_level) {
        wanted = s.front_end_layer;
    } else if (script::Struct* structure = resident_front_end::level_structure(level)) {
        structure->read_hash_value(kFrontEndLayer, &wanted, 0);
        whose = "the level's";
    }
    if (wanted == s.lent_layer && (wanted == 0U || !s.front_end_installed.empty())) {
        return;
    }
    remove_front_end_layer();
    s.lent_layer = 0;
    if (wanted == 0U) {
        return;
    }
    if (script::Struct* layer = script::read_sub_struct(wanted)) {
        install_skater_layer(layer, "front-end layer", &s.front_end_installed);
        s.lent_layer = wanted;
    } else {
        get_log("career moves: ERROR - %s front-end layer %s isn't loaded - THUG2's front end's statements", whose,
                script::find_checksum_name_or_unknown(wanted));
    }
}

// (round TWINTH11) Whether `object` is one of the level's node objects (its node array's: a car, a ped, a level object).
bool is_node_object(objects::Entity* object) { return object != nullptr && commands::node_parsed(object->ident()); }

// (round TWINTH11) A career begun in its own front end's place - the level loaded is its entry's front_end or one place
// with it (resident_front_end::same_scenes: THUG2's main menu in THPS4's skate shop, home_front_end.ts) - begins the
// scripts of that place's objects again on its source layer (the layer's names from `first` on in the installed list):
// they are the source game's boot level's, which booted running its own definitions - THPS4's shop's two cars start
// THPS4's Car_CheckForSkater01 / Car_CheckForOtherCar01, stepping its counters 1 -> 3, so sch's first car waits 4 frames
// as in THPS4. Anywhere else (THUG1's or THPS3's careers, begun in a front end that isn't their game's) nothing is begun
// again (TWIN11: no other game's level's scripts ran the source's code at its boot).
void begin_again_in_own_front_end(script::Struct* entry, size_t first)
{
    State& s = state();
    uint32_t front_end = 0;
    const uint32_t level = modules::Skate::sole() != nullptr ? modules::Skate::sole()->level() : 0U;
    if (entry == nullptr || !entry->read_hash_value(kFrontEnd, &front_end, 0) || front_end == 0U || level == 0U ||
        !resident_front_end::same_scenes(level, front_end)) {
        return;
    }
    get_log("career moves: begun in its own front end's place (%s) - the place's objects' scripts begin again on the "
            "source layer",
            script::find_checksum_name_or_unknown(level));
    for (size_t i = first; i < s.installed.size(); ++i) {
        if (s.installed[i].field == nullptr && s.installed[i].career != nullptr) {
            script::host().relaunch_object_scripts_referring_to(s.installed[i].career->name_value(), &is_node_object);
        }
    }
}

} // namespace

bool move_allowed(Move move)
{
    const State& s = state();
    const auto i = static_cast<size_t>(move);
    // (round CAREERRULES: the player switched the move back on in the career's rules)
    return s.career == 0U || !core::at(s.refused, i) || rules::on(name_hash(core::at(kMoveNames, i)));
}

bool vert_triggers_read() { return move_allowed(Move::kSpineTransfer) || move_allowed(Move::kHipTransfer); }

bool flag_forced(int flag)
{
    State& s = state();
    if (s.career == 0U) {
        return false;
    }
    const auto it = std::ranges::find(s.forced_flags, flag);
    if (it == s.forced_flags.end()) {
        return false;
    }
    const auto i = static_cast<size_t>(it - s.forced_flags.begin());
    if (s.forced_moves.at(i) != 0U && rules::on(s.forced_moves.at(i))) {
        return false; // (round CAREERRULES: the move switched back on - THUG2's switch as the player set it)
    }
    if (!s.forced_logged.at(i)) { // (the first read a career: where the move would have started)
        s.forced_logged.at(i) = true;
        get_log("career moves: %s read as on - THUG2's switch of a move the career's game lacked",
                script::find_checksum_name_or_unknown(s.forced_names.at(i)));
    }
    return true;
}

bool career_has_trick(uint32_t trick)
{
    const State& s = state();
    return s.set_names.empty() || s.set_names.contains(trick);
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
    remove_level_layer(); // (round TWIN7: the career's whole source layer, not its levels' part)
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
    get_log("career moves: career %08x - %zu of THUG2's engine-started moves refused%s%s", career, lacked.size(),
            lacked.empty() ? "" : ": ", text.c_str());
    // THUG2's own off switches of the script-started moves its game lacked (a flag constant: its value is the flag):
    // `switches={<move>=<flag constant> ...}` (round CAREERRULES: each with its move, which a rule can switch back on;
    // an overlay from before - `switches=[<flag constant> ...]` - has them without)
    std::string names;
    const auto add_switch = [&](uint32_t move, uint32_t name) {
        const int flag = script::fetch_int_value(name);
        if (flag <= 0) {
            get_log("career moves: ERROR - switch %s isn't one of THUG2's global flag constants",
                    script::find_checksum_name_or_unknown(name));
            return;
        }
        s.forced_flags.push_back(flag);
        s.forced_names.push_back(name);
        s.forced_moves.push_back(move);
        s.forced_logged.push_back(false);
        names += (names.empty() ? "" : " ") + std::string(script::find_checksum_name_or_unknown(name));
    };
    script::Struct* by_move = nullptr;
    script::Array* switches = nullptr;
    if (moves && moves->read_sub_struct(kSwitches, &by_move, 0) && by_move) {
        for (script::Component* c = by_move->step_to_entry(nullptr); c; c = by_move->step_to_entry(c)) {
            uint32_t name = 0;
            if (c->name != 0U && by_move->read_hash_value(c->name, &name, 0)) {
                add_switch(c->name, name);
            }
        }
    } else if (moves && moves->fetch_list(kSwitches, &switches, 0) && switches) {
        for (uint32_t i = 0; i < switches->extent(); ++i) {
            add_switch(0U, switches->fetch_part(i));
        }
    }
    if (moves) {
        get_log("career moves: THUG2's off switches on while it runs: %s", names.empty() ? "none" : names.c_str());
    }
    s.trick_set = trick_set_of(entry);
    if (s.trick_set != 0U) {
        script::Struct* set = script::read_sub_struct(s.trick_set);
        if (set) {
            install_set(set, true);
            uint32_t lacks_name = 0;
            entry->read_hash_value(kTrickSetLacks, &lacks_name, 0);
            script::Array* lacks = lacks_name != 0U ? script::fetch_list(lacks_name) : nullptr;
            if (lacks) {
                set_aside_lacked(lacks);
            }
            uint32_t layer_name = 0;
            entry->read_hash_value(kSkaterLayer, &layer_name, 0);
            script::Struct* layer = layer_name != 0U ? script::read_sub_struct(layer_name) : nullptr;
            if (layer) {
                install_skater_layer(layer);
            }
            load_trick_anims(entry);
        } else {
            get_log("career moves: ERROR - the career's trick set %s isn't loaded - THUG2's tricks",
                    script::find_checksum_name_or_unknown(s.trick_set));
        }
    }
    // (round CAREERSHOP2) its front-end layer: a career whose game's front end ran in a level of its own (THPS4's skate
    // shop) - THUG2's front-end statements that address THUG2's main-menu level (its skater's nodes, lights, spinning
    // menu, Create-a-Skater's camera) lent its game's in their names, as the skater layer's are (make_menu_level's
    // career_front_end.ts), only while that level is loaded (front_end_level_launched)
    s.front_end_layer = 0;
    s.front_end_level = 0;
    if (entry != nullptr && entry->read_hash_value(kFrontEndLayer, &s.front_end_layer, 0) && s.front_end_layer != 0U) {
        entry->read_hash_value(kFrontEnd, &s.front_end_level, 0);
        place_front_end_layer(modules::Skate::sole() != nullptr ? modules::Skate::sole()->level() : 0U);
    }
    // (round SRCDEFS) its game's own definitions of every script and global its code reaches that THUG2 defines otherwise
    // (make_menu_level's career_definitions.ts): the source layer installed as the skater layer is, the source globals as
    // the Create-a-Skater set - every career with its game's scripts staged, a trick set or not
    uint32_t source_layer = 0;
    if (entry != nullptr && entry->read_hash_value(kSourceLayer, &source_layer, 0) && source_layer != 0U) {
        if (script::Struct* layer = script::read_sub_struct(source_layer)) {
            // (round TWIN11) relaunching nothing: a script running when the career begins is the level's then - the
            // new front end's level's cars' Car_CheckForSkater01 - and goes on with the code it began; the source game's
            // definitions run in what starts from now on, the career's levels' objects. The source game booted with
            // none of another game's level's scripts running its code: begun again here, those cars stepped the
            // career's own skater-check counter (career_resolution.ts changedGlobals) twice before its first level -
            // NJ's cars then checked for a skitching skater on other frames than THUG1's.
            const size_t first = s.installed.size();
            install_skater_layer(layer, "source layer", nullptr, false);
            begin_again_in_own_front_end(entry, first);
        } else {
            get_log("career moves: ERROR - the career's source layer %s isn't loaded - THUG2's scripts",
                    script::find_checksum_name_or_unknown(source_layer));
        }
    }
    uint32_t source_globals = 0;
    if (entry != nullptr && entry->read_hash_value(kSourceGlobals, &source_globals, 0) && source_globals != 0U) {
        if (script::Struct* set = script::read_sub_struct(source_globals)) {
            // (round TWINTH11) one value per source global: a name its game's levels' layer holds too is that field's
            uint32_t level_globals = 0;
            script::Struct* shared = entry->read_hash_value(kLevelGlobals, &level_globals, 0) && level_globals != 0U
                                         ? script::read_sub_struct(level_globals)
                                         : nullptr;
            install_set(set, false, "source globals", nullptr, shared);
        } else {
            get_log("career moves: ERROR - the career's source globals %s aren't loaded - THUG2's",
                    script::find_checksum_name_or_unknown(source_globals));
        }
    }
    // (round CAREERCAS) its game's Create-a-Skater: its parts, body shapes, pros' looks and roster in THUG2's place (the
    // roster's templates follow: career_profile::use_career_roster)
    uint32_t cas = 0;
    if (entry != nullptr && entry->read_hash_value(kCasSet, &cas, 0) && cas != 0U) {
        if (script::Struct* set = script::read_sub_struct(cas)) {
            s.cas_set = cas;
            install_set(set, false);
        } else {
            get_log("career moves: ERROR - the career's Create-a-Skater set %s isn't loaded - THUG2's",
                    script::find_checksum_name_or_unknown(cas));
        }
    }
}

bool cas_set_in_use() { return state().cas_set != 0U; }

uint32_t layer_name_of(uint32_t script)
{
    if (script == 0U) {
        return 0U;
    }
    const State& s = state();
    for (const std::vector<Installed>* layer : {&s.installed, &s.front_end_installed, &s.level_installed}) {
        for (const Installed& one : *layer) {
            if (one.lent_from == script && one.career != nullptr) {
                return one.career->name_value();
            }
        }
    }
    return 0U;
}

void note_body_type(int skater, script::Struct* appearance)
{
    if (skater < 0 || static_cast<std::size_t>(skater) >= kBodyTypeSkaters) {
        return;
    }
    core::at(body_types(), static_cast<std::size_t>(skater)) = body_type_of(appearance);
}

bool body_type_matches(int skater, script::Struct* params)
{
    uint32_t wanted = 0;
    if (!params->read_hash_value(kBodyType, &wanted, 0)) {
        return true;
    }
    if (skater < 0 || static_cast<std::size_t>(skater) >= kBodyTypeSkaters) {
        return false;
    }
    return core::at(body_types(), static_cast<std::size_t>(skater)) == wanted;
}

void note_trick_style(int skater, script::Struct* info)
{
    if (skater < 0 || static_cast<std::size_t>(skater) >= kBodyTypeSkaters) {
        return;
    }
    core::at(trick_styles(), static_cast<std::size_t>(skater)) = trick_style_of(info);
}

bool trick_style_matches(int skater, script::Struct* params)
{
    if (skater < 0 || static_cast<std::size_t>(skater) >= kBodyTypeSkaters) {
        return !params->has_entry_named(kTrickStyle);
    }
    return wanted_or_absent(params, kTrickStyle, core::at(trick_styles(), static_cast<std::size_t>(skater)));
}

bool profile_fields_match(script::Struct* appearance, script::Struct* info, script::Struct* params)
{
    return wanted_or_absent(params, kBodyType, body_type_of(appearance)) &&
           wanted_or_absent(params, kTrickStyle, trick_style_of(info));
}

void drop_career_moves()
{
    State& s = state();
    remove_trick_set();
    s.career = 0;
    s.refused.fill(false);
    s.forced_flags.clear();
    s.forced_names.clear();
    s.forced_moves.clear();
    s.forced_logged.clear();
    s.trick_set = 0;
    s.cas_set = 0;
    s.front_end_layer = 0;
    s.front_end_level = 0;
    // (round FEHOME) the level's own front-end layer back, if it has one (remove_trick_set gave every layer back)
    place_front_end_layer(modules::Skate::sole() != nullptr ? modules::Skate::sole()->level() : 0U);
    // (round TWIN7) and its game's level layer, a ported level being the level
    place_level_layer(modules::Skate::sole() != nullptr ? modules::Skate::sole()->level() : 0U);
}

void front_end_level_launched(uint32_t level)
{
    remove_level_layer(); // (round TWIN7: put on last, so taken off first - a front-end layer may lend the same names)
    place_front_end_layer(level);
    place_level_layer(level); // (round TWIN7)
}

} // namespace ported_career
