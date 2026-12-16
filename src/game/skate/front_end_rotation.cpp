// NOT ORIGINAL (round COMBINEDFE, port decision D-96) - THPS3's front-end skater rotation (front_end_rotation.h).

#include "game/skate/front_end_rotation.h"

#include <array>
#include <cstdint>

#include "base/core/checksums.h"
#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/pad_input/input_hub.h"
#include "engine/script/context.h"
#include "engine/script/names.h"
#include "engine/script/nodes.h"
#include "engine/script/param_struct.h"
#include "game/rider/core_physics.h"
#include "game/rider/rider.h"
#include "game/skate/ported_career.h"
#include "game/skate/profile_manager.h"
#include "game/skate/skate_module.h"

namespace ported_career::front_end_rotation {

namespace {

// THPS3.exe 0x0058DB7C: the turn per frame a button is held (1 degree, in radians).
constexpr float kStep = 0.0174532924F;

struct State {
    bool enabled = false; // (the skate module's +0x14D: off as it is made)
    float angle = 0.0F;   // (its +0x150)
};

State& state()
{
    static State s;
    return s;
}

// The current profile's skater (THPS3: 0x004385D0 with the profile manager's current index).
objects::Rider* current_skater()
{
    modules::Skate* skate = modules::Skate::sole();
    if (skate == nullptr) {
        return nullptr;
    }
    const int index = objects::profile_roster()->cursor_pos();
    return index < 0 ? nullptr : skate->get_skater_at(static_cast<uint32_t>(index));
}

// The skater faced its base heading - its start restart point's (THPS3 0x004374C0, taken in 0x004372A0) - turned by
// `angle` about the up axis (THPS3 0x00436DE0 / 0x00437010: the base's rotation, then the angle's).
void face(objects::Rider* skater, float angle)
{
    const uint32_t node = modules::Skate::sole()->warp_to_restart(skater->ident());
    maths::Vec4 angles{};
    if (node == 0U || !level_nodes::read_turn_angles(node, &angles)) {
        return;
    }
    angles.y += angle;
    skater->basis_frame().init_from_angles(angles);
    skater->core_physics()->display_matrix() = skater->basis_frame();
    skater->display_matrix() = skater->basis_frame();
}

// In the front end of a career whose source game drew the skater this rotation faces - its entry's front_end_rotation
// (the pipeline's career_front_end.ts FRONT_END_ROTATION_DRAWN: THPS3's did; THPS4's faced a matrix its physics
// overwrote each frame).
bool in_front_end()
{
    modules::Skate* skate = modules::Skate::sole();
    if (skate == nullptr || !is_front_end_level(skate->level())) {
        return false;
    }
    script::Struct* entry = shown_entry();
    int drawn = 0;
    return entry != nullptr && entry->fetch_int_value(checksums::hash_from_text("front_end_rotation"), &drawn, 0) &&
           drawn != 0;
}

bool cfunc_enable(script::Struct* /*params*/, script::Context /*context*/)
{
    state().enabled = true;
    return true;
}

bool cfunc_disable(script::Struct* /*params*/, script::Context /*context*/)
{
    state().enabled = false;
    return true;
}

// (THPS3 0x00437010: every skater of the module's two faced its base, the angle 0)
bool cfunc_reset(script::Struct* /*params*/, script::Context /*context*/)
{
    state().angle = 0.0F;
    modules::Skate* skate = modules::Skate::sole();
    if (skate == nullptr || !in_front_end()) {
        return true;
    }
    for (uint32_t i = 0; i < 2; ++i) {
        if (objects::Rider* skater = skate->get_skater_at(i)) {
            face(skater, 0.0F);
        }
    }
    return true;
}

bool cfunc_profile_is(script::Struct* params, script::Context /*context*/)
{
    int profile = 0;
    params->fetch_int_value(uint32_t{0}, &profile, 0); // (THPS3: its first integer, 0 if none)
    return objects::profile_roster()->cursor_pos() == profile;
}

} // namespace

void tick_frame(uint32_t held)
{
    State& s = state();
    if (!s.enabled || !in_front_end()) {
        return;
    }
    objects::Rider* skater = current_skater();
    if (skater == nullptr) {
        return;
    }
    // (THPS3 0x00436870: the held 0x80 bit - square - turns one way, 0x20 - circle - the other)
    if ((held & pad_input::kMaskSquare) != 0U) {
        s.angle -= kStep;
    }
    if ((held & pad_input::kMaskCircle) != 0U) {
        s.angle += kStep;
    }
    face(skater, s.angle);
}

void register_script_functions()
{
    static const auto kFunctions = std::to_array<script::NativeCommand>({
        {.name = "EnableSkaterRotation", .function = &cfunc_enable},
        {.name = "DisableSkaterRotation", .function = &cfunc_disable},
        {.name = "ResetSkaterRotation", .function = &cfunc_reset},
        {.name = "CurrentSkaterProfileIs", .function = &cfunc_profile_is},
    });
    script::install_script_functions(kFunctions);
}

} // namespace ported_career::front_end_rotation
