// NOT ORIGINAL (round RESIDENTFE) - the front-end levels' scenes kept loaded: see resident_front_end.h.

#include "game/skate/resident_front_end.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <vector>

#include "base/core/checksums.h"
#include "engine/file/archive.h"
#include "engine/file/packs.h"
#include "engine/gfx/resident_scenes.h"
#include "engine/memory/mem.h"
#include "engine/memory/memory_report.h"
#include "engine/script/context.h"
#include "engine/script/node_manager.h"
#include "engine/script/param_struct.h"
#include "game/skate/ported_career.h"
#include "game/skate/skate_module.h"
#include "platform/run_log.h"

namespace ported_career::resident_front_end {

namespace {

const uint32_t kLoadScript = checksums::hash_from_text("load_script");
const uint32_t kFrontEndLevel = checksums::hash_from_text("frontend_level");
const uint32_t kCareers = checksums::hash_from_text("ported_careers");
const uint32_t kFrontEnd = checksums::hash_from_text("front_end");
const uint32_t kUsePreFiles = checksums::hash_from_text("UsePreFilesForLevelLoading");
const uint32_t kNodeNames = checksums::hash_from_text("node_names");
const uint32_t kFrontEndBackdrop = checksums::hash_from_text("front_end_backdrop");

// (round FEHOME) the load script of the level loaded whose front end's screens show it (0: none)
uint32_t& backdrop_level()
{
    static uint32_t level = 0;
    return level;
}


// Every front-end level's load script: the level structures marked frontend_level, then the careers' front ends.
std::vector<uint32_t> front_end_levels()
{
    std::vector<uint32_t> loads;
    for (script::SymbolTableEntry* entry = script::get_next_symbol(nullptr); entry != nullptr;
         entry = script::get_next_symbol(entry)) {
        script::Struct* level = entry->type() == script::QbValueKind::kStruct ? entry->value().structure() : nullptr;
        int front_end = 0;
        uint32_t load = 0;
        if (level != nullptr && level->fetch_int_value(kFrontEndLevel, &front_end, 0) && front_end != 0 &&
            level->read_hash_value(kLoadScript, &load, 0) && load != 0U && std::ranges::find(loads, load) == loads.end()) {
            loads.push_back(load);
        }
    }
    script::Array* careers = script::fetch_list(kCareers);
    for (uint32_t i = 0; careers != nullptr && i < careers->extent(); ++i) {
        script::Struct* career = careers->struct_at(i);
        uint32_t load = 0;
        if (career != nullptr && career->read_hash_value(kFrontEnd, &load, 0) && load != 0U &&
            std::ranges::find(loads, load) == loads.end()) {
            loads.push_back(load);
        }
    }
    return loads;
}

bool shared_game() { return modules::Skate::is_multiplayer() != 0; }

// A .pre file loaded / unloaded as the level load's LoadPreFile / UnloadPreFile.
void pre_file(const char* name, bool load)
{
    const script::StructPtr params = script::make_struct();
    params->append_word(0U, name);
    if (load) {
        pre::cfunc_load_pre_file(params.get(), script::Context());
    } else {
        params->put_name_key(checksums::Name{0U}, checksums::hash_from_text("dont_assert"));
        pre::cfunc_unload_pre_file(params.get(), script::Context());
    }
}

// The level's scenes as its load_level loads them - the sky, the scene (from its scnpre), the collision (from its
// colpre, in the bottom-up heap as LoadPipPre heap = bottomup) - each loaded and parked. Whether any was loaded.
bool preload_level(script::Struct* level)
{
    const char* scene = nullptr;
    if (level == nullptr || !level->fetch_text("level", &scene, 0) || scene == nullptr || level->has_entry_named("park_editor")) {
        return false;
    }
    const bool pre_files = script::fetch_int_value(kUsePreFiles) != 0;
    bool loaded = false;
    const char* sky = nullptr;
    const char* scnpre = nullptr;
    const char* colpre = nullptr;
    if (pre_files && level->fetch_text("scnpre", &scnpre, 0) && scnpre != nullptr) {
        pre_file(scnpre, true);
    }
    if (level->fetch_text("sky", &sky, 0) && sky != nullptr) {
        loaded = render::resident_scenes::preload(sky, false) || loaded;
    }
    if (pre_files && level->fetch_text("colpre", &colpre, 0) && colpre != nullptr) {
        memory::enter_heap_scope(memory::bottom_up_heap());
        packs::load_pre(colpre);
        memory::leave_heap_scope();
    }
    loaded = render::resident_scenes::preload(scene, true) || loaded;
    if (scnpre != nullptr) {
        pre_file(scnpre, false);
    }
    return loaded;
}

} // namespace

script::Struct* level_structure(uint32_t load)
{
    for (script::SymbolTableEntry* entry = script::get_next_symbol(nullptr); entry != nullptr;
         entry = script::get_next_symbol(entry)) {
        uint32_t its_load = 0;
        if (entry->type() == script::QbValueKind::kStruct && entry->value().structure() != nullptr &&
            entry->value().structure()->read_hash_value(kLoadScript, &its_load, 0) && its_load == load) {
            return entry->value().structure();
        }
    }
    return nullptr;
}

bool keeps_scenes(uint32_t load)
{
    if (load == 0U || shared_game()) {
        return false;
    }
    if (is_front_end_level(load)) {
        return true;
    }
    script::Struct* level = level_structure(load);
    int front_end = 0;
    return level != nullptr && level->fetch_int_value(kFrontEndLevel, &front_end, 0) && front_end != 0;
}

bool shows_level_behind_screens(uint32_t load) { return load != 0U && load == backdrop_level(); }

void level_changing(uint32_t from, uint32_t to)
{
    const bool keep = keeps_scenes(from) && keeps_scenes(to);
    render::resident_scenes::keep_through_change(keep);
    if (keep) {
        get_log("resident scenes: %08X -> %08X, both front-end levels - a soft switch (no scene load, no loading screen)",
                from, to);
    }
}

void cleaned_up()
{
    if (render::resident_scenes::soft_switch()) {
        get_log("resident scenes: the level's Cleanup done %.0f ms after the level change", render::resident_scenes::switch_ms());
    }
}

void level_launching(uint32_t level)
{
    // (round FEHOME) the level's names for another level's nodes and whether the front end's screens show it
    script::Struct* structure = level_structure(level);
    script::Struct* names = nullptr;
    int backdrop = 0;
    if (structure != nullptr) {
        structure->read_sub_struct(kNodeNames, &names, 0);
        structure->fetch_int_value(kFrontEndBackdrop, &backdrop, 0);
    }
    level_nodes::set_node_name_aliases(names);
    backdrop_level() = backdrop != 0 ? level : 0U;
    if (names != nullptr || backdrop != 0) {
        get_log("front end: %08X - %s%s", level, names != nullptr ? "its node_names answer for another level's nodes" : "",
                backdrop != 0 ? (names != nullptr ? "; its front end's screens show it" : "its front end's screens show it") : "");
    }
    if (render::resident_scenes::soft_switch()) {
        get_log("resident scenes: %08X's load script starts %.0f ms after the level change", level,
                render::resident_scenes::switch_ms());
    }
}

void level_launched(uint32_t level)
{
    if (render::resident_scenes::soft_switch()) {
        get_log("resident scenes: %08X's load script ran %.0f ms after the level change", level,
                render::resident_scenes::switch_ms());
        return;
    }
    if (!keeps_scenes(level)) {
        return;
    }
    memory::log_memory_use("before the front-end levels' preload");
    const auto began = std::chrono::steady_clock::now();
    int levels = 0;
    for (const uint32_t other : front_end_levels()) {
        if (other == level) {
            continue;
        }
        if (preload_level(level_structure(other))) {
            ++levels;
        }
    }
    if (levels == 0) {
        return;
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    get_log("resident scenes: %d other front-end levels preloaded behind %08X's loading screen in %.0f ms (%zu scenes "
            "parked)",
            levels, level, ms, render::resident_scenes::parked_count());
    memory::log_memory_use("after the front-end levels' preload");
}

} // namespace ported_career::resident_front_end
