#pragma once

#include <cstddef>
#include <cstdint>

#include "base/maths/x87.h"
#include "base/core/layout_32bit.h"
#include "engine/objects/entity.h"
#include <gsl/pointers>
#include <array>

namespace script {
class Script;
class Struct;
} // namespace script

namespace objects {

constexpr std::size_t kObjectProximityComponentInnerRadiusSquaredOffset = 0x18;
constexpr std::size_t kObjectProximityComponentAttentionRadiusSquaredOffset = 0x28;
constexpr std::size_t kObjectProximityComponentBytes = 0x30;
// The object proximity component ("objectproximity", type 0x1D5B1AE6, vtable 0x0064B6C4, 0x30 bytes; made by
// 0x004EC420): radii (kept squared, in inches: the scripts give feet) round an object and the nearest skater's
// distance from it. Its script member functions are the table at 0x00682620 (filled at start-up).
class ObjectProximityComponent final : public ObjectModule {
public:
    static constexpr uint32_t kType = 0x1D5B1AE6; // objectproximity
    ObjectProximityComponent(const ObjectProximityComponent&) = delete;
    ObjectProximityComponent& operator=(const ObjectProximityComponent&) = delete;
    // 0x004EC420: a new one (0 if out of memory).
    static gsl::owner<ObjectModule*> fabricate();
    // 0x004EC220 (not a Ghidra function): its script member functions (the table at 0x00682620) registered.
    static void publish_method_table();
    // 0x004EC370: its type.
    ObjectProximityComponent();
    // 0x004EC240: the destructor body (the base's).
    ~ObjectProximityComponent() override;
    int invoke_method(const script::MemberFunctionEntry* entry, script::Struct* params, script::Script* script) override
    {
        return dispatch_script_method(entry, params, script); // (slot 11: 0x0042BB20, shared)
    }

    // 0x004EC3C0: the squared distance from the local skater (unrounded, in ST0), its id into `skaterId`; no local
    // skater, or this object is it: 0x55CE224C (about 2.8e13).
    maths::X87 local_skater_distance_squared(uint32_t* skater_id);
    // 0x004EC560 (vtable slot 1): the events of the radii given (non-zero): inner - the local skater in it
    // 0x7048029A (and 0xF5B2A042), another skater 0xF5B2A042; outer - outside it 0x91BCAD1D; inner avoid - in it
    // 0xD69BD3DE; outer avoid - outside it 0x35FDAFAE; attention - in it 0xA06C9031, else 0x9C1CDE7A. One distance
    // is worked out and reused (the nearest skater's or the local one's - as the original mixes them). A dead
    // object gets only the inner radius's first event.
    void tick_frame() override;
    // 0x004EC4B0: the squared distance from the nearest other skater, its id into `skaterId` (none nearer than
    // 0x55CE224C: that, the id left alone).
    float nearest_skater_distance_squared(uint32_t* skater_id);

    // --- script member functions (the table at 0x00682620): the radius (the unnamed float, in feet) kept as
    // (12 x it) squared. True. ---
    // 0x004EC250 [Obj_SetInnerRadius]
    bool obj_set_inner_radius(script::Struct* params, script::Script* script);
    // 0x004EC280 [Obj_SetOuterRadius]
    bool obj_set_outer_radius(script::Struct* params, script::Script* script);
    // 0x004EC2B0 [obj_set_inner_avoid_radius]
    bool obj_set_inner_avoid_radius(script::Struct* params, script::Script* script);
    // 0x004EC2E0 [Obj_SetOuterAvoidRadius]
    bool obj_set_outer_avoid_radius(script::Struct* params, script::Script* script);
    // 0x004EC310 [Obj_SetAttentionRadius]: with the flag 0xFD2EACAD only if none is set yet.
    bool obj_set_attention_radius(script::Struct* params, script::Script* script);
    // 0x004EC480 [Obj_ObjectInAttentionRadius]: the local skater within the attention radius.
    bool obj_object_in_attention_radius(script::Struct* params, script::Script* script);

private:
    float inner_radius_squared_{};       // +0x18
    float outer_radius_squared_{};       // +0x1C
    float inner_avoid_radius_squared_{}; // +0x20
    float outer_avoid_radius_squared_{}; // +0x24
    float attention_radius_squared_{};   // +0x28
    uint32_t unknown2c_{};               // +0x2C
    // The original's layout (checked inside the class: the members are private).
    static void check_layout()
    {
        static_assert(core::layout_32bit(offsetof(ObjectProximityComponent, inner_radius_squared_) == kObjectProximityComponentInnerRadiusSquaredOffset &&
                          offsetof(ObjectProximityComponent, attention_radius_squared_) == kObjectProximityComponentAttentionRadiusSquaredOffset &&
                          sizeof(ObjectProximityComponent) == kObjectProximityComponentBytes),
                      "layout must match the original");
    }
};

} // namespace objects

namespace objects {
// The script member table's records (their code is filled in by game/commands/member_function_code.cpp).
constexpr std::size_t kObjectProximityMemberFunctionCount = 7;
std::array<script::MemberFunctionEntry, kObjectProximityMemberFunctionCount>& object_proximity_member_functions();
} // namespace objects
