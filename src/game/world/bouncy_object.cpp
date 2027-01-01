// NOT ORIGINAL (round TWINTH27) - THPS3's bouncy object: see bouncy_object.h. From THPS3.exe's 0x00483230 (its member
// functions), 0x00483320 (its set-up), 0x004843D0 (its task), 0x004842A0 (Go), 0x00483A50 (its motion), 0x004838C0 /
// 0x004839C0 (the settle) and 0x00483710 / 0x004837C0 / 0x00483840 / 0x004836B0 (the rest orientations).
//
// The maths is THPS3's at its x87's 24 bits (each operation rounded to a float, base/maths/x87.h): plain float
// arithmetic in its order of operations; FSIN / FCOS of the angle as the x87 has them (maths::X87, not rounded).

#include "game/world/bouncy_object.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

#include <gsl/pointers>

#include "base/core/checked_index.h"
#include "base/core/down_cast.h"
#include "base/maths/engine_draws.h"
#include "base/maths/mat4.h"
#include "base/maths/random.h"
#include "base/maths/transform_blend.h"
#include "base/maths/vec4.h"
#include "base/maths/x87.h"
#include "engine/objects/collision_component.h"
#include "engine/objects/compositemgr.h"
#include "engine/objects/entity.h"
#include "engine/objects/game_hooks.h"
#include "engine/objects/sound_component.h"
#include "engine/objects/suspend_component.h"
#include "engine/render/coll_line.h"
#include "engine/render/probe_ray.h"
#include "engine/script/host.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "engine/sys/stopwatch.h"
#include "game/world/thps3_box_test.h"
#include "platform/run_log.h"

namespace objects {

namespace {

constexpr uint32_t kRigidbody = 0xFFB39248;     // rigidbody (a component)
constexpr uint32_t kBouncyObjGo = 0xFEA0E952;   // BouncyObj_Go
constexpr uint32_t kCollisionOff = 0xF64EF88E;  // BouncyObj_PlayerCollisionOff
constexpr uint32_t kCollisionOn = 0xF9055D81;   // BouncyObj_PlayerCollisionOn
constexpr uint32_t kFlagMaxCoords = 0x26AF9DC9; // FLAG_MAX_COORDS
constexpr uint32_t kBounce = 0x7DC30BA6;        // Bounce (an exception)
constexpr uint32_t kDoneBouncing = 0x61682835;  // DoneBouncing (an exception)
constexpr uint32_t kTurnSpread = 0x767F323F; // (the bounce's random turn, degrees - its name isn't in THPS3's scripts)
constexpr uint32_t kBounceMult = 0xAF6034DF; // BounceMult
constexpr uint32_t kMinBounceVel = 0xFF08EE44;        // MinBounceVel
constexpr uint32_t kConstRot = 0x33EE064F;            // ConstRot
constexpr uint32_t kBounceRot = 0xDE14151D;           // BounceRot
constexpr uint32_t kRestOrientationType = 0xC0F30F40; // RestOrientationType
constexpr uint32_t kGravity = 0xA5E2DA58;             // Gravity
constexpr uint32_t kBounciness = 0x373D4E7D;          // Bounciness
constexpr uint32_t kBounceSound = 0x1FB2F60C;         // BounceSound
constexpr uint32_t kHitSound = 0x29E2E9E0;            // HitSound
constexpr uint32_t kUpMagnitude = 0x3ECA5C95;         // UpMagnitude
constexpr uint32_t kKnockableFlag =
    0x65BA5A75; // (a flag: knocked again once it has bounced, raising DoneBouncing at rest)
constexpr uint32_t kMinInitialVel = 0x96763C79; // MinInitialVel
constexpr uint32_t kBoxMin = 0x47C0A0B3;        // ContactBoxMin
constexpr uint32_t kBoxMax = 0x7BCD9FEA;        // ContactBoxMax
constexpr uint32_t kKnockRadius = 0xF6125567;   // KnockRadius (THPS4's)
constexpr uint32_t kContactRadius = 0x63916D36; // ContactRadius (THPS4's)
constexpr uint32_t kCollideScript = 0x58CDC0F0;  // CollideScript
constexpr uint32_t kCallbackParams = 0x0DD85BDA; // CallbackParams
constexpr uint32_t kCollisionMode = 0x2D7E583B;  // CollisionMode
constexpr uint32_t kVol = 0xF6A36814;           // vol
constexpr uint32_t kPitch = 0xD8604126;         // pitch

constexpr float kFeet = 12.0F;             // 0x0058D780
constexpr float kPi = 3.14159274F;         // 0x0058E5BC
constexpr float kPerTurn = 0.00277777785F; // 0x0058D77C (1 / 360)
constexpr float kHalfTurn = 180.0F;        // 0x0058E5D8
constexpr float kTurn = 360.0F;            // 0x0058DA08
constexpr float kSide = 110.0F;            // 0x0058E5E0
constexpr float kSideRest = 220.0F;        // 0x0058E5DC
constexpr float kKnockShare = 0.01F;       // 0x0058DB64
constexpr float kThousand = 1000.0F;       // 0x0058E0E4
constexpr float kUpScale = 0.0005F;        // 0x0058E5E8
constexpr float kPitchBase = 80.0F;        // 0x0058E5E4
constexpr float kMilli = 0.001F;           // 0x0058D658
constexpr float kHundred = 100.0F;         // 0x0058DAE4
constexpr float kSettleTime = 0.5F;        // 0x0058D788

// The frame's length (the moving object's +0x258).
float frame_length() { return static_cast<float>(frame_clock::get_slomo_frame_seconds()); }

// 0x0040EFC0: (x x + y y) + z z.
float length_squared(const maths::Vec4& v) { return ((v.x * v.x) + (v.y * v.y)) + (v.z * v.z); }

// pi x n x 2 x (1 / 360): degrees (an integer) in radians, as THPS3 turns them (fild, fmul pi, fadd st0, fmul 1/360).
float radians_of(int degrees)
{
    const float half = static_cast<float>(degrees) * kPi;
    return (half + half) * kPerTurn;
}

// An angle of THPS3's rest orientations: pi x degrees x (1 / 360) (no doubling: half the degrees).
float rest_angle(float degrees) { return (kPi * degrees) * kPerTurn; }

// 0x004836B0: `value` to the nearest step of `step` from -pi (the first -pi + step / 2 + k step past it, less half).
float nearest_step(float value, float step)
{
    const float half = step * 0.5F;
    float at = ((kPi * -kTurn) * kPerTurn) + half;
    const float top = (kPi * kTurn) * kPerTurn;
    while (at < top && !(value < at)) {
        at = at + step;
    }
    return at - half;
}

// The structure's THPS3 parameters (SourceBouncy).
script::Struct* source_params(script::Struct* params)
{
    script::Struct* source = nullptr;
    if (params == nullptr || !params->read_sub_struct(BouncyObjectModule::kSourceParams, &source, 0)) {
        return nullptr;
    }
    return source;
}

// (set_module_choice) THPS3's bouncy object for a rigid body whose node carries THPS3's own parameters.
uint32_t choose_bouncy_component(uint32_t type, script::Struct* params)
{
    if (type == kRigidbody && source_params(params) != nullptr) {
        return BouncyObjectModule::kType;
    }
    return type;
}

} // namespace

gsl::owner<ObjectModule*> BouncyObjectModule::fabricate() { return new BouncyObjectModule; }

BouncyObjectModule::BouncyObjectModule() { set_kind_tag(kType); }

BouncyObjectModule::~BouncyObjectModule() = default;

void BouncyObjectModule::register_script_functions()
{
    static constexpr std::array<const char*, 3> kNames = {"BouncyObj_Go", "BouncyObj_PlayerCollisionOff",
                                                          "BouncyObj_PlayerCollisionOn"};
    script::publish_method_table(kNames);
    set_module_choice(&choose_bouncy_component);
}

// 0x00483320 (the bouncy object's own reads, 0x004834D9-0x0048367B)
void BouncyObjectModule::configure_from_data(script::Struct* params)
{
    script::Struct* source = source_params(params);
    if (source == nullptr) {
        return;
    }
    if (!source->fetch_int_value(kTurnSpread, &turn_spread_, 0)) {
        turn_spread_ = 10;
    }
    if (!source->fetch_float(kBounceMult, &bounce_mult_, 0)) {
        bounce_mult_ = 0.6F;
    }
    if (!source->fetch_float(kMinBounceVel, &min_bounce_vel_, 0)) {
        min_bounce_vel_ = 3.0F;
    }
    min_bounce_vel_ = min_bounce_vel_ * kFeet;
    if (!source->fetch_int_value(kConstRot, &const_rot_, 0)) {
        const_rot_ = 360;
    }
    if (!source->fetch_int_value(kBounceRot, &bounce_rot_, 0)) {
        bounce_rot_ = 45; // (an integer only: 0x00429890 - Foundry's barrels' 7.5 is no integer)
    }
    source->fetch_int_value(kRestOrientationType, &rest_type_, 0);
    if (!source->fetch_float(kGravity, &gravity_, 0)) {
        gravity_ = 32.0F;
    }
    gravity_ = gravity_ * kFeet;
    if (!source->fetch_float(kBounciness, &bounciness_, 0)) {
        bounciness_ = 1.0F;
    }
    source->read_hash_value(kBounceSound, &bounce_sound_, 0);
    source->read_hash_value(kHitSound, &hit_sound_, 0);
    if (!source->fetch_float(kUpMagnitude, &up_magnitude_, 0)) {
        up_magnitude_ = 32.0F;
    }
    up_magnitude_ = up_magnitude_ * kFeet;
    dies_at_rest_ = !source->has_bare_flag(kKnockableFlag);
    if (!source->fetch_float(kMinInitialVel, &min_initial_vel_, 0)) {
        min_initial_vel_ = 15.0F;
    }
    min_initial_vel_ = min_initial_vel_ * kFeet;
    source->fetch_vec(kBoxMin, &box_min_, 0);
    source->fetch_vec(kBoxMax, &box_max_, 0);
    radius_ = thps3_box::radius_of(box_min_, box_max_);
    float knock_radius = 0.0F;
    thps4_ = source->fetch_float(kKnockRadius, &knock_radius, 0);
    if (thps4_) {
        knock_reach_ = knock_radius * knock_radius;
        source->fetch_float(kContactRadius, &radius_, 0);
        params->read_hash_value(kCollideScript, &collide_script_, 0);
        node_ = script::make_struct();
        node_->append_structure_if_any(params);
        if (ObjectModule* dormancy = entity()->fetch_module(DormancyModule::kType)) {
            core::down_cast<DormancyModule>(dormancy)->set_counts_by_itself(false); // (its base update: tick_frame)
        }
    }
    get_log("bouncy-object: %08x radius %.2f gravity %.0f up %.0f min speed %.0f, spin %d / %d", entity()->ident(),
            static_cast<double>(radius_), static_cast<double>(gravity_), static_cast<double>(up_magnitude_),
            static_cast<double>(min_initial_vel_), const_rot_, bounce_rot_);
}

// 0x00483230
int BouncyObjectModule::invoke_method_by_name(uint32_t name, script::Struct* params, script::Script* /*script*/)
{
    switch (name) {
    case kCollisionOff:
        no_knock_ = true;
        return 1;
    case kCollisionOn:
        no_knock_ = false;
        return 1;
    case kBouncyObjGo: {
        // (0x00483270) the unnamed vector (0, 0, 0, 1 if none); with FLAG_MAX_COORDS turned from 3ds Max's axes
        // (0x0040FD30); a Go while flying only logs (0x004832AF)
        maths::Vec4 velocity{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
        params->fetch_vec(0U, &velocity, 0);
        if (state_ == 2) {
            get_log("bouncy-object: %08x BouncyObj_Go while it bounces", entity()->ident());
        }
        if (params->has_bare_flag(kFlagMaxCoords)) {
            const float y = velocity.y;
            velocity.x = -velocity.x;
            velocity.y = -velocity.z;
            velocity.z = y;
        }
        go(velocity);
        return 1;
    }
    default:
        return 2;
    }
}

// (THPS4.exe 0x004971E5: a CollisionMode's collision object, the sector's of its name - here with the others' component)
void BouncyObjectModule::seal()
{
    if (!thps4_ || !node_->has_entry_named(kCollisionMode) ||
        entity()->fetch_module(ContactShapeModule::kType) != nullptr) {
        return;
    }
    gsl::owner<ObjectModule*> shape = ContactShapeModule::fabricate();
    if (shape == nullptr) {
        return;
    }
    entity()->attach_module(shape);
    shape->configure_from_data(node_.get());
}

// 0x004843D0 (after the object's script, which its frame ran first)
void BouncyObjectModule::tick_frame()
{
    knock_test();
    if ((entity()->object_flags() & kObjectFlagDead) != 0U) {
        return;
    }
    switch (state_) {
    case 0:
        state_ = 1; // (0x0048472C: its first frame does nothing more)
        break;
    case 1:
        last_pos_ = entity()->at_point(); // (the base update 0x0048B630: the last position kept)
        break;
    case 2: {
        last_pos_ = entity()->at_point();
        if (thps4_) {
            if (ObjectModule* dormancy = entity()->fetch_module(DormancyModule::kType)) {
                core::down_cast<DormancyModule>(dormancy)->count_base_update(); // (0x0049849E)
            }
        }
        // (the source's task runs no script here: its draws are the engine's own, for no object)
        const maths::EngineDraws engine;
        move();
        break;
    }
    default:
        break;
    }
}

bool BouncyObjectModule::met_by(GameEntity* skater, float reach, float distance)
{
    if (thps4_) {
        return distance < knock_reach_; // (THPS4.exe 0x0049827A)
    }
    return distance < reach && thps3_box::skater_meets(entity(), box_min_, box_max_, radius_, skater);
}

// (THPS4.exe 0x00425930: the node's script on the object, its first step run at once)
void BouncyObjectModule::run_collide_script()
{
    if (collide_script_ == 0U) {
        return;
    }
    script::Struct* arguments = nullptr;
    node_->read_sub_struct(kCallbackParams, &arguments, 0);
    script::host().tick_frame(entity()->spawn_script(collide_script_, arguments, 0, false));
}

// (0x00484468-0x004846F9)
void BouncyObjectModule::knock_test()
{
    if (no_knock_ || (state_ == 2 && (dies_at_rest_ || bounces_ == 0))) {
        return;
    }
    const GameHooks& hooks = game_hooks();
    if (hooks.rider_count == nullptr || hooks.rider_at == nullptr) {
        return;
    }
    GameEntity* object = entity();
    float reach = 0.0F;
    for (int i = 0; i < hooks.rider_count(); ++i) {
        GameEntity* skater = hooks.rider_at(i);
        if (skater == nullptr) {
            continue;
        }
        if (i == 0) {
            // (0x004844C7: skater 0's radius for every skater - ((his + its) x 2) squared)
            const float sum = thps3_box::kSkaterRadius + radius_;
            const float twice = sum + sum;
            reach = twice * twice;
        }
        const maths::Vec4& at = object->at_point();
        const maths::Vec4& him = skater->at_point();
        // (0x00484760 object - skater; 0x0040E410 (z z + y y) + x x)
        const maths::Vec4 apart{.x = at.x - him.x, .y = at.y - him.y, .z = at.z - him.z, .w = at.w - him.w};
        const float distance = ((apart.z * apart.z) + (apart.y * apart.y)) + (apart.x * apart.x);
        if (!met_by(skater, reach, distance)) {
            continue;
        }
        run_collide_script();
        // (the source's task runs no script from here: its draws are the engine's own, for no object)
        const maths::EngineDraws engine;
        // (0x0048451F) his velocity, raised to MinInitialVel if slower: (z z + y y) + x x
        maths::Vec4 velocity = skater->vel();
        const float squared = ((velocity.z * velocity.z) + (velocity.y * velocity.y)) + (velocity.x * velocity.x);
        float speed = std::sqrt(squared);
        if (speed < min_initial_vel_) {
            const float length = std::sqrt(squared);
            speed = min_initial_vel_;
            if (length > 0.0F) {
                const float scale = min_initial_vel_ / length;
                velocity.x = velocity.x * scale;
                velocity.y = velocity.y * scale;
                velocity.z = velocity.z * scale;
            }
        }
        // (0x004845B5) the way from him to it at that speed, times (rnd(100) + 50) x 0.01, added
        maths::Vec4 way{.x = at.x - him.x, .y = at.y - him.y, .z = at.z - him.z, .w = at.w - him.w};
        const float way_length = std::sqrt(length_squared(way));
        if (way_length > 0.0F) {
            const float scale = speed / way_length;
            way.x = scale * way.x;
            way.y = way.y * scale;
            way.z = way.z * scale;
        }
        const float share = static_cast<float>(maths::rnd(100) + 50) * kKnockShare;
        velocity.x = (way.x * share) + velocity.x;
        velocity.y = velocity.y + (way.y * share);
        velocity.z = velocity.z + (way.z * share);
        velocity.w = velocity.w + (way.w * share);
        // (0x00484696) x and z back to that speed; y from the speed
        const float length = std::sqrt(length_squared(velocity));
        if (length > 0.0F) {
            const float scale = speed / length;
            velocity.x = scale * velocity.x;
            velocity.z = velocity.z * scale;
        }
        velocity.y = ((speed + kThousand) * up_magnitude_) * kUpScale;
        get_log("bouncy-object: %08x knocked by skater %d at %.1f", object->ident(), i, static_cast<double>(speed));
        go(velocity);
    }
}

// 0x004842A0
void BouncyObjectModule::go(const maths::Vec4& velocity)
{
    maths::Vec4& v = entity()->vel();
    v = velocity;
    if (hit_sound_ != 0U) {
        // (0x004842D5: (x x + y y) + z z; pitch rnd(40) + 80, volume |v| x 0.001 x 100)
        const float squared = length_squared(v);
        const float pitch = static_cast<float>(maths::rnd(40)) + kPitchBase;
        play(hit_sound_, (std::sqrt(squared) * kMilli) * kHundred, pitch);
    }
    if (std::bit_cast<uint32_t>(bounciness_) != std::bit_cast<uint32_t>(1.0F)) {
        v.x = bounciness_ * v.x;
        v.y = bounciness_ * v.y;
        v.z = bounciness_ * v.z;
        v.w = bounciness_ * v.w;
    }
    bounces_ = 0;
    step_ = 0;
    state_ = 2;
    entity()->post_own_event(kBounce, nullptr); // (0x0048F930)
}

// 0x00483A50
void BouncyObjectModule::move()
{
    switch (step_) {
    case 0:
        choose_spin();
        fly(); // (0x00483BD8: on into the flight, the same frame)
        break;
    case 1:
        fly();
        break;
    case 2:
        if (settle()) {
            step_ = 0;
            state_ = 1;
            if (dies_at_rest_) {
                entity()->flag_as_dead(); // (0x004C1D40)
            }
        }
        break;
    default:
        break;
    }
}

// (0x00483AD6) the spin: rnd(8)'s bits the signs; each axis rnd(ConstRot / 4 x 3) + ConstRot / 4 degrees a second
void BouncyObjectModule::choose_spin()
{
    const int signs = maths::rnd(8);
    const int quarter = const_rot_ >> 2;
    for (int axis = 0; axis < 3; ++axis) {
        float rate = radians_of(maths::rnd(quarter * 3) + quarter);
        if ((signs & (1 << axis)) != 0) {
            rate = rate * -1.0F;
        }
        spin_[axis] = rate;
    }
    step_ = 1;
    settling_ = false;
}

// (0x00483BE6) the flight
void BouncyObjectModule::fly()
{
    GameEntity* object = entity();
    maths::Vec4& pos = object->at_point();
    maths::Vec4& v = object->vel();
    const float frame = frame_length();
    const maths::Vec4 step{.x = frame * v.x, .y = frame * v.y, .z = frame * v.z, .w = frame * v.w};
    pos.x = step.x + pos.x;
    pos.y = step.y + pos.y;
    pos.z = step.z + pos.z; // (THPS3 moves w too: nothing of x, y and z depends on it - ours keeps the point's 1)
    if (settling_) {
        settle();
    } else {
        // (0x0040F450: about its own x, y and z axes in turn, each skipped when 0)
        object->basis_frame().turn_in_own_frame(
            {.x = frame * spin_.x, .y = spin_.y * frame, .z = spin_.z * frame, .w = spin_.w * frame});
    }
    // (0x00483CD4) the direction: (x x + z z) + y y
    maths::Vec4 direction = v;
    const float length = std::sqrt(
        thps4_ ? length_squared(direction)
               : ((direction.x * direction.x) + (direction.z * direction.z)) + (direction.y * direction.y));
    if (length > 0.0F) {
        const float inverse = 1.0F / length;
        direction.x = direction.x * inverse;
        direction.y = direction.y * inverse;
        direction.z = direction.z * inverse;
    }
    const maths::Vec4 end{.x = (direction.x * radius_) + pos.x,
                          .y = (direction.y * radius_) + pos.y,
                          .z = (direction.z * radius_) + pos.z,
                          .w = (direction.w * radius_) + pos.w};
    v.y = v.y - (frame * gravity_);
    // (0x004129B0: THPS3's static world - THPS4's 0x00505C40 the movable objects too -, faces flagged 0x10 passed over - THUG2's converted collision here)
    const maths::Vec4 start{.x = last_pos_.x, .y = last_pos_.y, .z = last_pos_.z, .w = 1.0F};
    const maths::Vec4 finish{.x = end.x, .y = end.y, .z = end.z, .w = 1.0F};
    render::ProbeRay ray;
    if (ray.get_collision_along(&start, &finish, thps4_) == 0) {
        ray.destruct();
        return;
    }
    const render::CollisionHit& hit = ray.hit();
    const maths::Vec4 normal = hit.normal;
    const maths::Vec4 point = hit.point; // (the hit buffer's +0x18: where the line meets the face)
    ray.destruct();
    bounce(normal, point, direction, std::sqrt(length_squared(v)));
}

// (0x00483DD8) a bounce off the face: `speed` the velocity's after gravity
void BouncyObjectModule::bounce(const maths::Vec4& normal, const maths::Vec4& point, const maths::Vec4& direction,
                                float speed)
{
    GameEntity* object = entity();
    maths::Vec4& pos = object->at_point();
    maths::Vec4& v = object->vel();
    ++bounces_;
    // The move this frame reflected about the normal: m - 2 (m . n) n, dot (m.x n.x + n.z m.z) + n.y m.y
    const maths::Vec4 moved{
        .x = pos.x - last_pos_.x, .y = pos.y - last_pos_.y, .z = pos.z - last_pos_.z, .w = pos.w - last_pos_.w};
    const float dot = ((moved.x * normal.x) + (normal.z * moved.z)) + (normal.y * moved.y);
    const float twice = dot + dot;
    // (0x0040E3E0: the normal (w 1) times 2 dot; less the move; negated)
    const maths::Vec4 reflected{.x = -((twice * normal.x) - moved.x),
                                .y = -((twice * normal.y) - moved.y),
                                .z = -((twice * normal.z) - moved.z),
                                .w = -((twice * 1.0F) - moved.w)};
    v = reflected;
    // (0x00483F41) at the speed x BounceMult: (x x + y y) + z z
    const float wanted = speed * bounce_mult_;
    const float length = std::sqrt(length_squared(v));
    if (length > 0.0F) {
        const float scale = wanted / length;
        v.x = scale * v.x;
        v.y = scale * v.y;
        v.z = scale * v.z;
    }
    // (0x00483F7D) turned about y by rnd(2 x spread) - spread degrees (0x00484270)
    const maths::X87 angle = radians_of(maths::rnd(turn_spread_ * 2) - turn_spread_);
    const auto cosine = static_cast<float>(maths::x87fn::cos(angle));
    const auto sine = static_cast<float>(maths::x87fn::sin(angle));
    const float x = v.x;
    const float z = v.z;
    v.x = (sine * z) + (cosine * x);
    v.z = (-(sine * x)) + (cosine * z);
    // (0x00483FCF) where the line met the face, back its radius along the direction
    pos = {.x = point.x - (radius_ * direction.x),
           .y = point.y - (radius_ * direction.y),
           .z = point.z - (radius_ * direction.z),
           .w = 1.0F};
    // (0x00484067) at rest when |v.y| < 2 x frame x gravity + MinBounceVel
    const float frame = frame_length();
    const float slow = (frame * gravity_);
    if (!((slow + slow) + min_bounce_vel_ <= std::fabs(v.y))) {
        if (rest_type_ != 0) {
            if (!settling_) {
                start_settle();
            }
            ++step_;
            return;
        }
        come_to_rest();
        return;
    }
    // (0x00484103) a fast bounce: its sound and a turn
    if (!(min_bounce_vel_ + min_bounce_vel_ < speed)) {
        if (rest_type_ != 0 && !settling_) {
            start_settle();
        }
        return;
    }
    if (bounce_sound_ != 0U) {
        const float volume = (speed / (bounciness_ * kThousand)) * kHundred;
        const float pitch = static_cast<float>(maths::rnd(40)) + kPitchBase;
        play(bounce_sound_, volume, pitch);
    }
    if (bounce_rot_ != 0) {
        const int spread = bounce_rot_;
        const float ax = radians_of(maths::rnd(spread * 2) - spread);
        const float ay = radians_of(maths::rnd(spread * 2) - spread);
        const float az = radians_of(maths::rnd(spread * 2) - spread);
        object->basis_frame().turn_in_own_frame({.x = ax, .y = ay, .z = az, .w = 1.0F});
    }
    step_ = 0; // (0x0048420F: the spin chosen again next frame)
}

// (0x004840B7) at rest: killed (0x004C1D40), or with 0x65BA5A75 DoneBouncing
void BouncyObjectModule::come_to_rest()
{
    step_ = 0;
    state_ = 1;
    GameEntity* object = entity();
    get_log("bouncy-object: %08x at rest after %d bounces%s", object->ident(), bounces_,
            dies_at_rest_ ? " (killed)" : "");
    if (dies_at_rest_) {
        object->flag_as_dead();
        return;
    }
    object->post_own_event(kDoneBouncing, nullptr);
}

// 0x004838C0: the rest orientation (by RestOrientationType) from the matrix's angles, the slerp's ends set
void BouncyObjectModule::start_settle()
{
    maths::Vec4 angles{.x = 0.0F, .y = 0.0F, .z = 0.0F, .w = 1.0F};
    const maths::Mat4& frame = entity()->basis_frame();
    frame.get_euler_angles(angles);
    settle_time_ = 0.0F;
    const float up = rest_angle(kHalfTurn);
    switch (rest_type_) {
    case 1: // 0x00483710: upright or upside down
        for (const int axis : {0, 2}) {
            float& a = angles[axis];
            a = (up < a || rest_angle(-kHalfTurn) > a) ? rest_angle(kTurn) : 0.0F;
        }
        break;
    case 2: // 0x004837C0: each axis to the nearest quarter turn
        for (int axis = 0; axis < 3; ++axis) {
            angles[axis] = nearest_step(angles[axis], up);
        }
        break;
    case 3: { // 0x00483840: on its side
        angles.x = 0.0F;
        const float side = rest_angle(kSide);
        if (-side > angles.z) {
            angles.z = -rest_angle(kSideRest);
        } else if (side < angles.z) {
            angles.z = rest_angle(kSideRest);
        } else {
            angles.z = 0.0F;
        }
        break;
    }
    default:
        return;
    }
    settle_from_ = frame;
    settle_to_.set_from_euler_angles(angles.x, angles.y, angles.z);
    settling_ = true;
}

// 0x004839C0: the matrix slerped towards the rest orientation by the time x 2 (1 from half a second); done at 1
bool BouncyObjectModule::settle()
{
    settle_time_ = frame_length() + settle_time_;
    const float alpha = settle_time_ < kSettleTime ? settle_time_ + settle_time_ : 1.0F;
    maths::Mat4& frame = entity()->basis_frame();
    const maths::Vec4 kept = core::at(frame.row, 3);
    frame = maths::transform_blend::blend(settle_from_, settle_to_, alpha);
    core::at(frame.row, 3) = kept;
    return alpha == 1.0F;
}

// 0x004C29B0 (sound, volume, pitch): the object's sound component's Obj_PlaySound <sound> vol= pitch=
void BouncyObjectModule::play(uint32_t sound, float volume, float pitch)
{
    ObjectModule* found = entity()->fetch_module(AudioEmitterModule::kType);
    if (found == nullptr) {
        return;
    }
    script::StructPtr params = script::make_struct();
    params->put_name_key(checksums::Name{0U}, sound);
    params->push_float(checksums::Name{kVol}, volume);
    params->push_float(checksums::Name{kPitch}, pitch);
    core::down_cast<AudioEmitterModule>(found)->emit_sound(params.get());
}

} // namespace objects
