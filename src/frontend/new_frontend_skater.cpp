// NOT ORIGINAL - the skater beside the pause menus (ours): see new_frontend_skater.h.

#include "frontend/new_frontend_skater.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "base/core/checksums.h"
#include "base/core/down_cast.h"
#include "base/maths/vec2.h"
#include "engine/objects/entity.h"
#include "engine/script/param_struct.h"
#include "engine/ui/model_widget.h"
#include "engine/ui/screen_element.h"
#include "engine/ui/screen_element_manager.h"
#include "game/rider/skater_rig.h"
#include "platform/run_log.h"

namespace frontend::new_frontend::skater {
namespace {

// The element's id, and the game's names it is made with (CreateScreenElement's - menu3d.qb's element3d scripts).
uint32_t id_hash() { return checksums::hash_from_text("new_frontend_menu_skater"); }
constexpr uint32_t kElement3d = 0x82C59D78; // Element3d
constexpr uint32_t kSkater = 0x5B8AB877; // Skater (the local skater's alias)
// The skater's turn towards the list (radians about the up axis: three quarters facing the viewer).
constexpr float kTurn = -0.45F;
// CameraZ: the element's distance in front of the camera (inches; small, so the level's walls stay behind it).
constexpr float kCameraZ = -60.0F;
// The scale it is made at, before it is fitted (about the spot's size at 8 in).
constexpr float kFirstScale = 0.05F;
// Fitting: a step's change shows a frame later (two to be sure); close enough within 2 % of the spot's height; at most
// eight steps.
constexpr int kSettleFrames = 2;
constexpr float kFitTolerance = 0.02F;
constexpr int kFitSteps = 8;
// How long its fade in takes (s).
constexpr float kFadeSeconds = 0.25F;

struct SkaterState {
    bool made = false;
    bool fitted = false;
    float amount = 0.0F;
    float scale = kFirstScale;
    float fitted_width = 0.0F, fitted_height = 0.0F; // (the window it was fitted for)
    maths::Vec2 layout{};                             // (its pos: the layout point it is placed at)
    int settle = 0; // (frames before the next fitting step is seen)
    int steps = 0;
    // (round T4FIX) The skater it was cloned from and its model's geom change count then: the clone shares the
    // geoms' mesh buffers, which any rebuild of that model frees - so a change takes the clone away (made again).
    uint32_t source = 0;
    uint8_t source_changes = 0;
};

SkaterState& state()
{
    static SkaterState skater;
    return skater;
}

ModelWidget* element()
{
    ElementPtr found;
    UiTree::fetch_part(&found, id_hash(), 0);
    UiWidget* widget = found.get_pull();
    if (widget == nullptr || widget->kind_tag() != kElement3d) {
        return nullptr;
    }
    return core::down_cast<ModelWidget>(widget);
}

void take_away()
{
    if (element() != nullptr) {
        UiTree::sole()->dismantle_part(id_hash(), true, false, nullptr);
        get_log("new front end: the skater beside the pause menu - taken away");
    }
    state() = SkaterState{};
}

// The element made: the skater's model cloned on the skater's skeleton playing the main menu skater's idle, hidden (alpha
// 0) until it has been seen and fitted. False if there is no skater.
bool make(maths::Vec2 layout, uint32_t* source, uint8_t* source_changes)
{
    auto* skater = core::down_cast<objects::GameEntity>(objects::find_object(kSkater));
    if (skater == nullptr || skater->is_local_skater() == 0U) {
        return false;
    }
    *source = skater->ident();
    if (!ModelWidget::source_geom_changes(*source, source_changes)) {
        return false;
    }
    script::Struct params;
    params.put_name_key("type", kElement3d);
    params.put_name_key("parent", checksums::hash_from_text("root_window"));
    params.put_name_key("id", id_hash());
    // (round T4CAS3: the skeleton the skater is on - a ported career's game's own while it runs: skater_rig.h)
    params.put_name_key("SkeletonName", ::skater::skater_rig::wanted_skeleton());
    // (CloneFrom: the model component's own clone - every geom of the skater's model; the element's CloneModel only
    // says a model is made)
    params.put_name_key("CloneModel", skater->ident());
    params.put_name_key("CloneFrom", skater->ident());
    // (round T4SKIN: Ped_M_Idle1 by name - what THUG2's SkateshopAI plays the main menu's skater; every skater set has
    // it, THUG2's and a ported career's own - THPS4's `default` is its skeleton's bind pose, arms out)
    params.put_name_key("animName", checksums::hash_from_text("Ped_M_Idle1"));
    params.insert_pair(checksums::Name{checksums::hash_from_text("pos")}, layout);
    params.push_float("CameraZ", kCameraZ);
    params.push_float("scale", kFirstScale);
    params.push_float("alpha", 0.0F);
    params.push_float("angley", kTurn);
    params.put_int("active_viewport", 0);
    params.put_int("TexDictOffset", 20);
    params.put_name_key(checksums::Name{0U}, checksums::hash_from_text("AngleOrderXYZ"));
    // (placed on the screen by itself: the front end hides the game's elements by scaling root_window away)
    ElementPtr made;
    UiTree::sole()->spawn_part(&made, checksums::Name{kElement3d}, id_hash(), &params);
    params.get_clear();
    if (made.get_pull() != nullptr) {
        made->object_flags() |= UiWidget::kOwnPlace | UiWidget::kDirty;
        // (off the board: the clone has the skater's board geom too - the idle's board bones scaled away leave it)
        core::down_cast<ModelWidget>(made.get_pull())->conceal_geom(checksums::hash_from_text("board"), true);
        // (round SKINDARK: dressed as the skater is drawn - the clone is made without its geoms' colours, the
        // Create-a-Skater part colours; a rebuild of the skater's model, which colours it again, makes the clone again)
        core::down_cast<ModelWidget>(made.get_pull())->copy_geom_tints(skater->ident());
    }
    get_log("new front end: the skater beside the pause menu - made");
    return made.get_pull() != nullptr;
}

// Window px -> the view's half-widths from its centre (x right, y up), and back.
maths::Vec2 to_seen(float x, float y, float width, float height)
{
    const float half = width * 0.5F;
    return {.x = (x - half) / half, .y = ((height * 0.5F) - y) / half};
}

} // namespace

void update(bool wanted, float window_width, float window_height, const WindowBox& spot, float dt)
{
    SkaterState& skater = state();
    if (!wanted || window_width <= 0.0F || window_height <= 0.0F) {
        if (skater.made) {
            take_away();
        }
        return;
    }
    ModelWidget* model = element();
    if (skater.made && model == nullptr) {
        state() = SkaterState{}; // (taken away by the game's own scripts - a level change: made again below)
    }
    uint8_t changes = 0;
    if (skater.made && model != nullptr &&
        (!ModelWidget::source_geom_changes(skater.source, &changes) || changes != skater.source_changes)) {
        get_log("new front end: the skater beside the pause menu - its skater's model was rebuilt");
        take_away(); // (made again below, from the model as it is now)
        model = nullptr;
    }
    const maths::Vec2 centre = to_seen((spot.left + spot.right) * 0.5F, (spot.top + spot.bottom) * 0.5F,
                                       window_width, window_height);
    if (!skater.made) {
        maths::Vec2 layout{};
        uint32_t source = 0;
        uint8_t source_changes = 0;
        if (!layout_for_seen(0, centre, &layout) || !make(layout, &source, &source_changes)) {
            return;
        }
        skater.made = true;
        skater.layout = layout;
        skater.source = source;
        skater.source_changes = source_changes;
        return;
    }
    if (model == nullptr) {
        return;
    }
    if (skater.fitted && (window_width != skater.fitted_width || window_height != skater.fitted_height)) {
        skater.fitted = false; // (the window changed: fitted again)
        skater.steps = 0;
    }
    if (!skater.fitted) {
        // Fitted where it is seen, in steps a couple of frames apart (a step shows in the next frame's placing): first
        // scaled so its box is the spot's height, then moved so its box's centre is the spot's - by the layout's
        // mapping's slope, so the element's own offsets (the models' centring) don't matter. Then shown.
        if (skater.settle > 0) {
            --skater.settle;
            return;
        }
        ModelWidget::SeenBox box;
        if (!model->seen_box(&box)) {
            return;
        }
        const float seen_height = box.top - box.bottom;
        const float want_height = (spot.bottom - spot.top) / (window_width * 0.5F);
        if (!(seen_height > 0.0F) || !(want_height > 0.0F)) {
            return;
        }
        const float ratio = want_height / seen_height;
        const maths::Vec2 box_centre = {.x = (box.left + box.right) * 0.5F, .y = (box.bottom + box.top) * 0.5F};
        const maths::Vec2 shift = {.x = centre.x - box_centre.x, .y = centre.y - box_centre.y};
        script::Struct params;
        const bool sized = std::fabs(ratio - 1.0F) < kFitTolerance;
        const bool placed = std::fabs(shift.x) < kFitTolerance * want_height && std::fabs(shift.y) < kFitTolerance * want_height;
        ++skater.steps;
        if ((sized && placed) || skater.steps > kFitSteps) {
            params.push_float("alpha", 1.0F);
            skater.fitted = true;
            skater.fitted_width = window_width;
            skater.fitted_height = window_height;
            get_log("new front end: the skater beside the pause menu - fitted in %d steps (scale %.4f)", skater.steps,
                    skater.scale);
        } else if (!sized) {
            skater.scale *= ratio;
            params.push_float("scale", skater.scale);
        } else {
            maths::Vec2 from{};
            maths::Vec2 to{};
            if (!layout_for_seen(0, box_centre, &from) || !layout_for_seen(0, centre, &to)) {
                return;
            }
            skater.layout = {.x = skater.layout.x + (to.x - from.x), .y = skater.layout.y + (to.y - from.y)};
            params.insert_pair(checksums::Name{checksums::hash_from_text("pos")}, skater.layout);
        }
        model->blend_towards(&params); // (DoScreenElementMorph's, no time: at once)
        params.get_clear();
        skater.settle = kSettleFrames;
        return;
    }
    skater.amount = std::min(1.0F, skater.amount + (dt / kFadeSeconds));
}

bool seen(float window_width, float window_height, WindowBox* out)
{
    const SkaterState& skater = state();
    ModelWidget* model = skater.fitted ? element() : nullptr;
    ModelWidget::SeenBox box;
    if (model == nullptr || !model->seen_box(&box)) {
        return false;
    }
    const float half = window_width * 0.5F;
    *out = {.left = half + (box.left * half),
            .top = (window_height * 0.5F) - (box.top * half),
            .right = half + (box.right * half),
            .bottom = (window_height * 0.5F) - (box.bottom * half),
            .amount = skater.amount};
    return true;
}

} // namespace frontend::new_frontend::skater
