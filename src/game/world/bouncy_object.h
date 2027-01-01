#pragma once

#include <cstdint>

#include <gsl/pointers>

#include "base/maths/mat4.h"
#include "base/maths/vec4.h"
#include "engine/objects/entity.h"
#include "engine/script/param_struct.h"

namespace script {
class Script;
} // namespace script

// NOT ORIGINAL (rounds TWINTH27, THPS4DRIFT) - THPS3's and THPS4's bouncy object. THPS3's (its class
// BouncyObject: made by 0x004847A0 -> 0x00483320, its task 0x00484790 -> 0x004843D0) stands in the place of THUG2's rigid body for the nodes the
// THPS3 converter gives THPS3's own parameters (SourceBouncy - the node's THPS3 fields, its model's box). THUG2's own
// bouncy objects keep THUG2's rigid body: the component is chosen by the node's data (choose_bouncy_component), not by
// a mode.
//
// Its frame (0x004843D0), after the object's script:
//   - the knock test, unless BouncyObj_PlayerCollisionOff is on, or it is flying (state 2) and either dies at rest or
//     hasn't bounced yet: each skater within ((his radius + the object's) x 2)^2 (the squared distance, skater 0's
//     radius) and inside its box (0x0048AB90, game/world/thps3_box_test.h) knocks it - his velocity (+0x334), raised to
//     MinInitialVel if slower; plus the way from him to it at that speed times (rnd(100) + 50) x 0.01; x and z put back
//     to that speed; y (speed + 1000) x UpMagnitude x 0.0005; then Go;
//   - the state: 0 (its first frame) -> 1; 1 (at rest) the base update; 2 (flying) the base update and the motion.
// Go (0x004842A0, also BouncyObj_Go <vector> [FLAG_MAX_COORDS]): the velocity; HitSound at rnd(40) + 80 pitch, its
// volume |v| x 0.1; x Bounciness (w too); no bounces yet; flying, from the motion's first step; the Bounce exception.
// The motion (0x00483A50), by its step:
//   0  the spin: rnd(8)'s three low bits the signs, each axis rnd(ConstRot / 4 x 3) + ConstRot / 4 degrees a second;
//   1  the flight: the position on by the velocity, the matrix turned by the spin (or the settle's), gravity off the
//      velocity's y; THPS3's line test (0x004129B0: the static world only, faces flagged 0x10 passed over) from where
//      it was to where it is plus its radius along the velocity's direction: on a hit, a bounce - the move reflected
//      about the face's normal at the speed x BounceMult, turned about y by rnd(2 x spread) - spread degrees, the
//      object put where the line met the face, back its radius along the direction; then at rest when |v.y| <
//      2 x frame x gravity + MinBounceVel (killed - 0x004C1D40 - unless the node has 0x65BA5A75, which raises
//      DoneBouncing and lets it be knocked again), else a fast bounce (over 2 x MinBounceVel) plays BounceSound
//      (pitch rnd(40) + 80, volume speed / (Bounciness x 1000) x 100) and turns the matrix by rnd(2 x BounceRot) -
//      BounceRot degrees about each axis, the spin chosen again;
//   2  the settle (RestOrientationType 1-3): the matrix slerped to the rest orientation over half a second.
// THPS4's (THPS4.exe's set-up 0x00496E90, task 0x004981A0, Go 0x00498000, motion 0x004976D0, members 0x00496D90) is the
// same object but for these, which a SourceBouncy with a KnockRadius (the THPS4 converter's) says:
//   - the knock test is a sphere's: a skater nearer than KnockRadius to it (+0x70C: half the diagonal of its collision's
//     box - also the radius of its flight, +0x708, here ContactRadius - or without a CollisionMode its CollisionRadius,
//     with no flight radius);
//   - a knock first runs the node's CollideScript on the object, at once (0x00425930), then reads the skater's velocity;
//   - at rest it has no base update (0x004984B8): the far test's first-frames counter stands still meanwhile;
//   - its flight meets the movable objects too (0x00505C40), and it has its own collision (CollisionMode: +0x60C);
//   - the flight's direction is normalised x x + y y first (0x004979E5).
// (Each bounce runs the node's BounceScript too, 0x00497AFF - no THPS4 node names one that exists.)
// THPS3's integer parameters are read as integers only (0x00429890: BounceRot = 7.5 is no integer - the default 45);
// the floats take integers too (0x00429B50). The maths is THPS3's at its x87's 24 bits: plain float arithmetic in its
// order of operations. Where THUG2's engine has no equivalent the port uses THUG2's: the static world's line test
// (render::ProbeRay - THUG2's converted collision, so the contact itself isn't THPS3's bit for bit), the sound
// component (Obj_PlaySound's vol / pitch), the slerp (maths::transform_blend - for RenderWare's RtSlerp; no THPS3 node
// has a RestOrientationType but 0, so no THPS3 level reaches it).
namespace objects {

class BouncyObjectModule final : public ObjectModule {
public:
    BouncyObjectModule(const BouncyObjectModule&) = delete;
    BouncyObjectModule& operator=(const BouncyObjectModule&) = delete;
    static constexpr uint32_t kType = 0x74BBC83A; // Thps3Bouncy (our name: the component's type)
    static constexpr uint32_t kSourceParams =
        0x7AF2604A; // SourceBouncy (the node's THPS3 or THPS4 fields - their converters')

    // Registered with the component types (app/component_types.cpp).
    static gsl::owner<ObjectModule*> fabricate();
    BouncyObjectModule();
    ~BouncyObjectModule() override;
    // The ctor's reads (0x00483320) from SourceBouncy; the box ContactBoxMin / ContactBoxMax, its radius (0x004FB390).
    void configure_from_data(script::Struct* params) override;
    // The task (0x004843D0) after the object's script.
    void tick_frame() override;
    // (not original) THPS4's: the object's own collision, once its model is there.
    void seal() override;
    // BouncyObj_Go, BouncyObj_PlayerCollisionOff / On (0x00483230): 1; anything else isn't handled (2).
    int invoke_method_by_name(uint32_t name, script::Struct* params, script::Script* script) override;
    // Its member functions as script symbols - once at start-up, before the scripts load; and the choice of this
    // component for a rigid body whose structure carries SourceBouncy (objects::set_module_choice).
    static void register_script_functions();

    // Its frame's first part: each skater that meets it knocks it (by itself for src/tests/source_objects_check.cpp).
    void knock_test();
    [[nodiscard]] int state() const { return state_; }

private:
    // Whether the skater knocks it: THPS3's box test, THPS4's sphere.
    [[nodiscard]] bool met_by(GameEntity* skater, float reach, float distance);
    void run_collide_script();
    void go(const maths::Vec4& velocity); // 0x004842A0
    void move();                          // 0x00483A50
    void choose_spin();                   // step 0
    void fly();                           // step 1
    void bounce(const maths::Vec4& normal, const maths::Vec4& point, const maths::Vec4& direction, float speed);
    void come_to_rest(); // (0x004840B7)
    void start_settle(); // 0x004838C0
    bool settle();       // 0x004839C0: done
    void play(uint32_t sound, float volume, float pitch);

    // (the node's, 0x00483320)
    int turn_spread_ = 10;           // +0x40C 0x767F323F
    float bounce_mult_ = 0.6F;       // +0x3EC BounceMult
    float min_bounce_vel_ = 36.0F;   // +0x3E4 MinBounceVel (feet, x 12)
    int const_rot_ = 360;            // +0x3DC ConstRot
    int bounce_rot_ = 45;            // +0x3E0 BounceRot
    int rest_type_ = 0;              // +0x3E8 RestOrientationType
    float gravity_ = 384.0F;         // +0x400 Gravity (x 12)
    float bounciness_ = 1.0F;        // +0x404 Bounciness
    uint32_t bounce_sound_ = 0;      // +0x414 BounceSound
    uint32_t hit_sound_ = 0;         // +0x418 HitSound
    float up_magnitude_ = 384.0F;    // +0x3F0 UpMagnitude (x 12)
    bool dies_at_rest_ = true;       // +0x41C no 0x65BA5A75
    float min_initial_vel_ = 180.0F; // +0x408 MinInitialVel (x 12)
    maths::Vec4 box_min_{};          // +0x5C (its model's: 0x004FB390)
    maths::Vec4 box_max_{};          // +0x6C
    float radius_ = 0.0F;            // +0x8C (THPS4's +0x708)
    // (THPS4's: see the top)
    bool thps4_ = false;
    float knock_reach_ = 0.0F;        // +0x70C (squared)
    uint32_t collide_script_ = 0;     // (the node's CollideScript)
    script::StructPtr node_{};        // (the node's fields: CallbackParams, CollisionMode, Class, Name)
    // (its state)
    bool no_knock_ = false;                                        // +0x3C8 bit 0 (BouncyObj_PlayerCollisionOff)
    int state_ = 0;                                                // +0x41E 0 new, 1 at rest, 2 flying
    int step_ = 0;                                                 // +0x420 the motion's step
    int bounces_ = 0;                                              // +0x3F4
    bool settling_ = false;                                        // +0x3F8
    float settle_time_ = 0.0F;                                     // +0x3FC
    maths::Vec4 spin_{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F}; // +0x3CC (radians a second; w +0x3D8)
    maths::Vec4 last_pos_{};                                       // +0x28 (the base update's)
    maths::Mat4 settle_from_{};                                    // (the slerp's ends: 0x0054C4C0)
    maths::Mat4 settle_to_{};
};

} // namespace objects
