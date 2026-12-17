// NOT ORIGINAL - the skeleton the skater is on (game/rider/skater_rig.h).

#include "game/rider/skater_rig.h"

#include <cstdint>

#include "base/core/checked_index.h"
#include "base/core/down_cast.h"
#include "engine/assets/resource_registry.h"
#include "engine/memory/manager.h"
#include "engine/memory/mem.h"
#include "engine/objects/anim_blender.h"
#include "engine/objects/entity.h"
#include "engine/objects/model_component.h"
#include "engine/objects/skeleton_component.h"
#include "engine/script/clips_ahead.h"
#include "engine/script/cscript.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "game/rider/rider.h"
#include "platform/run_log.h"

namespace skater::skater_rig {
namespace {

constexpr uint32_t kTHPS6Human = 0x9FE476E2;     // THPS6_Human
constexpr uint32_t kSkaterAssetInfo = 0x962E5CF7; // skater_asset_info
constexpr uint32_t kSkaterSkeleton = 0xCEEFD662;  // skater_skeleton
constexpr uint32_t kSkaterAssets = 0x25821A5E;    // skater_assets

const char* name_of(uint32_t name) { return script::find_checksum_name_or_unknown(name); }

} // namespace

uint32_t wanted_skeleton()
{
    uint32_t skeleton = kTHPS6Human;
    if (script::Struct* info = script::read_sub_struct(kSkaterAssetInfo)) {
        info->read_hash_value(kSkaterSkeleton, &skeleton, 0);
    }
    return skeleton;
}

bool load_wanted()
{
    assets::ResourceRegistry* assets = assets::asset_manager();
    const uint32_t skeleton = wanted_skeleton();
    uint32_t loader = 0;
    if (script::Struct* info = script::read_sub_struct(kSkaterAssetInfo)) {
        info->read_hash_value(kSkaterAssets, &loader, 0);
    }
    // (round RESUMELIVE: its clips being brought in while the main menu is up - the skeleton in, some of them not)
    const bool partly = script::clips_ahead::listed(loader);
    if (assets == nullptr || (assets->asset_exists(skeleton) && !partly)) {
        return assets != nullptr;
    }
    script::clips_ahead::take(loader);
    if (loader == 0U || !script::script_exists(loader)) {
        get_log("skater rig: ERROR - skeleton %s isn't loaded and skater_asset_info names no script that loads it (%s)",
                name_of(skeleton), loader == 0U ? "none" : name_of(loader));
        return false;
    }
    // (permanent, on the bottom-up heap: as the game's start-up loads its skater's - a level's unload keeps them)
    const bool permanent = assets->get_permanent_by_default();
    assets->set_permanent_by_default(true);
    memory::enter_heap_scope(memory::bottom_up_heap());
    script::launch_script(loader, nullptr, nullptr, false, nullptr);
    memory::leave_heap_scope();
    assets->set_permanent_by_default(permanent);
    const bool loaded = assets->asset_exists(skeleton);
    get_log("skater rig: %s ran - skeleton %s %s", name_of(loader), name_of(skeleton),
            loaded ? "and its animations loaded" : "NOT loaded");
    return loaded;
}

void follow(objects::GameEntity* skater)
{
    if (skater == nullptr) {
        return;
    }
    auto* rig = core::down_cast<objects::BoneRigModule>(skater->fetch_module(objects::BoneRigModule::kType));
    auto* model = core::down_cast<objects::MeshInstanceModule>(skater->fetch_module(objects::MeshInstanceModule::kType));
    auto* blender =
        core::down_cast<objects::AnimBlenderComponent>(skater->fetch_module(objects::AnimBlenderComponent::kType));
    const uint32_t wanted = wanted_skeleton();
    if (rig == nullptr || model == nullptr || blender == nullptr || rig->uses_rig(wanted) || !load_wanted()) {
        return;
    }
    // (the rig and its bone matrices in the skater's own heap, where it was built)
    const int number = core::down_cast<objects::Rider>(skater)->get_skater_number();
    memory::enter_heap_scope(core::at(memory::Hub::get_pull()->skater_heaps(), number));
    const bool changed = rig->change_rig(wanted);
    memory::leave_heap_scope();
    if (!changed) {
        return;
    }
    blender->change_anim_set(wanted); // (change_rig moved the model onto the new rig)
    get_log("skater rig: skater %d on skeleton %s (its animations that set's)", number, name_of(wanted));
}

} // namespace skater::skater_rig
