// The skater's stance panel component (GameObjects::RiderStanceDisplay): see stance_panel.h.

#include "game/rider/stance_panel.h"

#include <cstdint>
#include <gsl/pointers>
#include <array>

#include "base/core/checked_index.h"
#include "engine/ui/screen_element.h"
#include "engine/ui/screen_element_manager.h"
#include "engine/ui/sprite_element.h"
#include "game/rider/rider.h"
#include "game/skate/career_hud.h"
#include "engine/objects/car_physics.h"
#include "engine/objects/node_components.h"
#include "engine/objects/entity.h"
#include "engine/objects/camera_lookaround.h"
#include "game/rider/core_physics.h"
#include "game/skate/career_moves.h"
#include "game/rider/skater_state.h"
#include "base/core/down_cast.h"

namespace objects {

namespace {

constexpr uint32_t kSkaterStancePanel = 0x21FC3301, kSkaterCorePhysics = 0x5BD63B29;
constexpr uint32_t kNollieOn = 0x41EB710B, kInNollie = 0x1EB61DCE, kPressureOn = 0x0A23D710, kPressureOff = 0x71B57DD6,
                   kNollieOff = 0xFB9B7C9C, kInPressure = 0x9FAB9D0B;
constexpr uint32_t kSkaterEnterNollie = 0x8157AB31, kSkaterExitNollie = 0x3F70881A, kSkaterEnterPressure = 0x2E8DE921,
                   kSkaterExitPressure = 0xFA9ADB1D;
constexpr uint32_t kPanelIdOffset = 0x69751A23; // the panel's element id: below the skater number
constexpr int kHidden = 5;

// The stances' textures (0x0064C12C).
constexpr std::array<uint32_t, 5> kStanceTextures{{0x33A15296, 0xBE91F3B6, 0x9F9D3907, 0xB793EF40, 0x4E304FA1}};

} // namespace

// 0x005193B0
gsl::owner<ObjectModule*> RiderStanceDisplay::fabricate() { return new RiderStanceDisplay; }

// (the constructor: inlined in fabricate in the original)
RiderStanceDisplay::RiderStanceDisplay() { set_kind_tag(kSkaterStancePanel); }

// 0x00519130 (0x005191E0 the deleting one)
RiderStanceDisplay::~RiderStanceDisplay() = default;

// 0x00519140
void RiderStanceDisplay::configure_from_data(script::Struct* /*params*/) { shown_ = -1; }

// 0x00519210
void RiderStanceDisplay::seal()
{
    core_physics_ = core::down_cast<skater::SkaterPhysicsModule>(entity()->fetch_module(kSkaterCorePhysics));
}

// 0x00519150
int RiderStanceDisplay::get_stance()
{
    auto* core = static_cast<ObjectModule*>(core_physics_);
    const uint8_t flip = core_physics_->state()->flag(PoseFlag::kFlipped).on;
    const bool reversed = core::down_cast<Rider>(core->entity())->traits().goofy();
    const bool flipped = reversed ? flip != 0 : flip == 0;
    if (press_amount_ != 0U) {
        return flipped ? 3 : 4;
    }
    if (flipped) {
        return (nollie_ != 0U) ? 1 : 2;
    }
    return (nollie_ != 0U) ? 0 : kHidden;
}

// 0x00519230
void RiderStanceDisplay::tick_frame()
{
    frontend::UiWidget* panel = nullptr;
    {
        frontend::ElementPtr found;
        const uint32_t id = static_cast<uint32_t>(core::down_cast<Rider>(entity())->get_skater_number()) - kPanelIdOffset;
        frontend::UiTree::fetch_part(&found, id, 0);
        panel = found.get_pull();
    }
    const int stance = get_stance();
    if (stance == shown_) {
        return;
    }
    shown_ = stance;
    if (stance == kHidden) {
        panel->change_opacity(0.0F, true);
        return;
    }
    // (round CAREERHUD) a ported career's stance pictures (career_hud.h: its source game's - none hides the panel - and
    // the word under the picture, its child, where the game had one)
    uint32_t texture = core::at(kStanceTextures, stance);
    uint32_t word = 0;
    if (modules::career_hud::stance_textures(stance, &texture, &word)) {
        if (texture == 0U) {
            panel->change_opacity(0.0F, true);
            return;
        }
        if (auto* child = core::down_cast<frontend::ImageWidget>(panel->eldest().get_pull()); child != nullptr && word != 0U) {
            child->set_texture(word);
        }
    }
    core::down_cast<frontend::ImageWidget>(panel)->set_texture(texture);
    panel->change_opacity(1.0F, true);
}

// 0x005192C0
int RiderStanceDisplay::invoke_method_by_name(uint32_t name, script::Struct* /*params*/, script::Script* /*script*/)
{
    switch (name) {
    case kNollieOn:
        if (nollie_ == 0U) {
            nollie_ = 1;
            entity()->announce(kSkaterEnterNollie, nullptr, 0.0F);
        }
        return 1;
    case kNollieOff:
        if (nollie_ == 1) {
            nollie_ = 0;
            entity()->announce(kSkaterExitNollie, nullptr, 0.0F);
        }
        return 1;
    case kInNollie:
        return (nollie_ != 0U) ? 1 : 0;
    case kPressureOn:
        // NOT ORIGINAL (round CAREERMOVES): no pressure stance in a ported career whose game had none (career_moves.h)
        if (press_amount_ == 0U && ported_career::move_allowed(ported_career::Move::kPressure)) {
            press_amount_ = 1;
            entity()->announce(kSkaterEnterPressure, nullptr, 0.0F);
        }
        return 1;
    case kPressureOff:
        if (press_amount_ == 1) {
            press_amount_ = 0;
            entity()->announce(kSkaterExitPressure, nullptr, 0.0F);
        }
        return 1;
    case kInPressure:
        return (press_amount_ != 0U) ? 1 : 0;
    default:
        return 2;
    }
}

} // namespace objects
