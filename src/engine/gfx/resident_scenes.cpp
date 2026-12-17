// NOT ORIGINAL - the front-end levels' scenes kept loaded: see resident_scenes.h.

#include "engine/gfx/resident_scenes.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <vector>

#include "base/core/checksums.h"
#include "engine/gfx/engine.h"
#include "engine/gfx/engine_parts.h"
#include "engine/gfx/engine_scene.h"
#include "engine/gfx/engine_scene_list.h"
#include "engine/gfx/loading_bar_cfuncs.h"
#include "engine/gfx/world_scene.h"
#include "engine/memory/arena_alloc.h"
#include "platform/run_log.h"

namespace render::resident_scenes {

namespace {

// A parked scene: its name's checksum, the scene, its node of the scene list (kept, out of the list), and whether its
// collision was loaded when it was parked.
struct Parked {
    uint32_t checksum = 0;
    WorldScene* scene = nullptr;
    memory::ListNode* node = nullptr;
    bool collision = false;
};

struct State {
    std::vector<Parked> parked;
    std::vector<const void*> collision_back; // scenes put back with their collision (until they are parked again)
    bool keep = false;
    bool soft = false;
    bool in_place = false; // (round RESUMELIVE: stays_in_place)
    std::chrono::steady_clock::time_point began{};
};

State& state()
{
    static State own;
    return own;
}

// `node` at the end of the scene list (as engine::add_scene links a new one).
void link_at_end(memory::ListNode* node)
{
    memory::ListNode& head = engine_parts().scene_list();
    node->set_prev(head.prev());
    node->set_next(&head);
    head.prev()->set_next(node);
    head.set_prev(node);
}

// The list's scene named `checksum`'s node (null: not in the list).
memory::ListNode* node_in_list(uint32_t checksum)
{
    for (memory::ListNode* node = first_scene_node(); node != nullptr; node = next_scene_node(node)) {
        if (scene_of_node(node)->checksum() == checksum) {
            return node;
        }
    }
    return nullptr;
}

void park(memory::ListNode* node)
{
    State& own = state();
    WorldScene* scene = scene_of_node(node);
    std::erase(own.collision_back, static_cast<const void*>(scene));
    own.parked.push_back(Parked{.checksum = scene->checksum(), .scene = scene, .node = node, .collision = scene->has_collision()});
    node->uncouple();
}

} // namespace

void keep_through_change(bool keep)
{
    State& own = state();
    own.keep = keep;
    own.soft = keep;
    own.began = std::chrono::steady_clock::now();
    // (round T3SEL) The screen a script put up just before the change (the frame kept - change_level's) stays up until
    // the level's HideLoadingScreen, as the original's did: the level's frames before it are its start, not a screen
    // to be seen - the skater made (its bind pose), then riding its SkaterInit idle until the level's front-end screen
    // makes it the shop skater and opens. Taken down here (round RESIDENTFE), those frames were shown between Continue
    // Career and the career's skater select. The soft switch still shows no loading picture of its own
    // (cfunc_display_loading_screen): the change loads nothing.
    if (keep && loading_screen_shown() != 0U) {
        get_log("resident scenes: the screen put up before the change kept until the level's hide - a soft switch");
    }
}

bool soft_switch() { return state().soft; }

void stay_in_place(bool stay) { state().in_place = stay; }

bool stays_in_place() { return state().in_place; }

bool in_list(const char* name) { return node_in_list(checksums::hash_from_text(name)) != nullptr; }

double switch_ended()
{
    State& own = state();
    if (!own.soft) {
        return -1.0;
    }
    own.soft = false;
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - own.began).count();
}

double switch_ms()
{
    const State& own = state();
    return own.soft ? std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - own.began).count() : -1.0;
}

bool park_or_drop_parked()
{
    State& own = state();
    const bool keep = own.keep;
    own.keep = false; // (one Cleanup's)
    if (keep) {
        std::size_t count = 0;
        for (memory::ListNode* node = first_scene_node(); node != nullptr;) {
            memory::ListNode* next = next_scene_node(node);
            park(node);
            ++count;
            node = next;
        }
        get_log("resident scenes: %zu scenes of the level left kept (%zu parked in all)", count, own.parked.size());
        return true;
    }
    // (every parked scene back in the list: the caller's unload takes them with the level's)
    if (!own.parked.empty()) {
        get_log("resident scenes: %zu parked scenes unloaded with the level", own.parked.size());
    }
    for (const Parked& parked : own.parked) {
        link_at_end(parked.node);
    }
    own.parked.clear();
    own.collision_back.clear();
    own.soft = false;
    return false;
}

bool reactivate(const char* name)
{
    State& own = state();
    const uint32_t checksum = checksums::hash_from_text(name);
    for (auto it = own.parked.begin(); it != own.parked.end(); ++it) {
        if (it->checksum != checksum) {
            continue;
        }
        const Parked parked = *it;
        own.parked.erase(it);
        link_at_end(parked.node);
        if (parked.collision) {
            own.collision_back.push_back(parked.scene);
        }
        note_scene_arrived(parked.scene->is_sky()); // (a level arriving: engine_scene_list.h world_scene_loads)
        get_log("resident scenes: %s back from the resident set (nothing loaded)", name);
        return true;
    }
    return false;
}

bool collision_kept(const void* scene)
{
    const State& own = state();
    return std::ranges::find(own.collision_back, scene) != own.collision_back.end();
}

bool is_parked(const char* name)
{
    const uint32_t checksum = checksums::hash_from_text(name);
    return std::ranges::any_of(state().parked, [checksum](const Parked& parked) { return parked.checksum == checksum; });
}

bool preload(const char* name, bool collision)
{
    const uint32_t checksum = checksums::hash_from_text(name);
    if (is_parked(name) || node_in_list(checksum) != nullptr) {
        return false;
    }
    load_level_scene(name, false);
    memory::ListNode* node = node_in_list(checksum);
    if (node == nullptr) {
        return false;
    }
    if (collision) {
        scene_of_node(node)->load_collision_file(name, 0);
    }
    park(node);
    return true;
}

void for_each_parked(const std::function<void(WorldScene* scene)>& fn)
{
    for (const Parked& parked : state().parked) {
        fn(parked.scene);
    }
}

std::size_t parked_count() { return state().parked.size(); }

} // namespace render::resident_scenes
