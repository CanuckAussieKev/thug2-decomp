#pragma once

#include <array>
#include <cstdint>

#include <gsl/pointers>

#include "base/maths/vec4.h"
#include "engine/objects/entity.h"

namespace script {
class Script;
class Struct;
} // namespace script

// NOT ORIGINAL (round TWINTH26) - THPS3's pedestrians dodging the skater, as THPS3's own pedestrian object did: the
// member function Ped_AvoidSkater (THPS3.exe 0x00494710, name 0xEA96755A) puts the ped in its dodge state (+0x428 = 2,
// sub-state +0x42A = 0); from then the ped's task (0x00494ED0) runs, after its script and its base update, the dodge's
// motion (0x004948D0) until it lands:
//   0  (0x00494907) the motion stopped (+0x160 = 0); the way to the skater flattened (y 0) and made unit, and the way
//      across it (z, 0, -x, w 1) - both times the jump's speed (+0x424); the side to try first is the second (+0x400 1).
//   1  (0x00494AB4) the point stored by Obj_StorePos (+0x2F0) plus and minus that side's vector: the one farther from the
//      skater is the target (+0x3E0), from where the ped is now (+0x3F0); the next jump tries the other side; the jump's
//      animation by where the target lies from the ped's heading (0x0040FD50 about its up axis, + pi/4, in quarters:
//      0 / 4 JumpForward, 1 JumpLeft unflipped, 2 JumpBack, 3 JumpLeft flipped - 0x00494840).
//   2  (0x00494D75) the time (+0x404) counts up by the frame's length to jumpTime (+0x408): the ped from its start
//      towards the target by the time's share; at its end at the target.
//   3  (0x00494E0D) once the animation is done: Idle played (cycling), the LandedEscapeJump exception (0xFE501CF6)
//      raised, sub-state 0 and the ped back in its walking state (+0x428 = 1).
// Ped_AvoidSkater's parameters (0x00494734-0x0049481E): JumpLeft / Idle / JumpForward / JumpBack (the animations; their
// names by default), 0x882690C9 the speed in feet a second (x 12: 0x0058D780; 72 inches by default) and jumpTime (0.666).
// THUG2 has no such command: a THPS3 career's peds (sk3_pedscripts.qb Ped_AvoidSkaterScript, object.qb
// DefaultAvoidSkater) didn't dodge at all. spawn_pedestrian adds this component to every ped: it does nothing until a
// script calls Ped_AvoidSkater, which only THPS3's ped scripts do (THUG2's never; THPS4.exe has no such command - its
// object.qb's DefaultAvoidSkater calls an AvoidSkater no code answers).
// The world is THPS3's mirrored in z (the converter's), so the heading's angle is THPS3's when it is turned the other way
// (its sign): the animation is the one THPS3 played for the same dodge.
namespace objects {

class PedAvoidModule final : public ObjectModule {
public:
    PedAvoidModule(const PedAvoidModule&) = delete;
    PedAvoidModule& operator=(const PedAvoidModule&) = delete;
    static constexpr uint32_t kType = 0xE1AEC277; // Thps3PedAvoid (our name: the component's type)

    // Registered with the component types (app/component_types.cpp).
    static gsl::owner<ObjectModule*> fabricate();
    PedAvoidModule();
    ~PedAvoidModule() override;
    // The dodge's motion while the ped is dodging (the ped's task's state 2: 0x004948D0).
    void tick_frame() override;
    // Ped_AvoidSkater (0x00494710): 1; anything else isn't handled (2).
    int invoke_method_by_name(uint32_t name, script::Struct* params, script::Script* script) override;
    // Ped_AvoidSkater as a script symbol (a member function by name) - once at start-up, before the scripts load.
    static void register_script_functions();
    // Whether the ped is dodging (its +0x428 is 2).
    [[nodiscard]] bool dodging() const { return dodging_; }

private:
    void start_jump();           // sub-state 0 (0x00494907)
    void choose_target();        // sub-state 1 (0x00494AB4)
    void move_towards_target();  // sub-state 2 (0x00494D75)
    void land();                 // sub-state 3 (0x00494E0D)
    void play_jump(int quarter); // 0x00494840

    std::array<maths::Vec4, 2> sides_{};  // +0x3C0 / +0x3D0 the way to the skater and across it, times the speed
    maths::Vec4 target_{};    // +0x3E0
    maths::Vec4 start_{};     // +0x3F0
    int side_ = 0;            // +0x400 the side the next jump tries (0 / 1)
    float time_ = 0.0F;       // +0x404
    float jump_time_ = 0.0F;  // +0x408 jumpTime
    uint32_t jump_left_ = 0;  // +0x414 JumpLeft
    uint32_t jump_forward_ = 0; // +0x418 JumpForward
    uint32_t jump_back_ = 0;  // +0x41C JumpBack
    uint32_t idle_ = 0;       // +0x420 Idle
    float speed_ = 0.0F;      // +0x424
    int step_ = 0;            // +0x42A the sub-state
    bool dodging_ = false;    // +0x428 == 2
};

} // namespace objects
