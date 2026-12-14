#pragma once

#include <cstdint>

#include <gsl/pointers>

#include "base/maths/vec4.h"
#include "engine/objects/entity.h"

namespace script {
class Struct;
} // namespace script

// NOT ORIGINAL (round T3CARS) - a THPS3 vehicle meeting the skater, as THPS3's own vehicle object did: THPS3's vehicles
// have no collision (their models have none); every frame the vehicle (THPS3.exe 0x00484DB0 -> 0x00484C00) tests each
// skater against its box (0x0048AB90) and hands a hit to the skater (0x004AA4E0), who plants on the roof (the Carplant
// exception), is knocked into the air (CarBail) or pushed aside (FlailLeft) - THUG2's skater scripts still handle all
// three, THUG2's engine never raised CarBail or Carplant. The box is the model's (the THPS3 converter's
// thps3_vehicles.ts contactBox: THPS3's 0x004FB390 over the model's geometry) in the node's ContactBoxMin /
// ContactBoxMax; spawn_automobile adds this component to a Vehicle node that has them (only the THPS3 port's).
//
// The test (0x0048AB90), in the vehicle's own space: skipped when the skater is farther than twice the sum of the two
// radii (the vehicle's half box diagonal, the skater's THPS3 box's 39.155); else the segment along the skater's up
// axis from his box's bottom (-40.694) to its top (34.103) around a point 6 units from him towards the vehicle
// (horizontally) and 36 up, against the box. The hit (0x004AA4E0): the box's height less the skater's height above the
// ground; in the air at no more than min_car_height_diff (min_car_height_downwards when falling) he plants (Carplant);
// otherwise he is moved 5 up and sent away from the vehicle (horizontally) - knocked into the air with CarBail at 1.5
// times the vehicle's speed (100 at least) and 200 up when it goes faster than 100 or he is in the air, else pushed at
// 1.5 times its speed plus 50 with FlailLeft - and turned to face where he is sent.
// Approximations (THUG2 has no equivalent of these THPS3 numbers): the skater's height above the ground is his height
// above the vehicle's base (THPS3 measured it to the ground under him: the vehicle has no collision, so that is the
// road the vehicle stands on); the hit is taken only while he skates (THPS3's skater had no walking or driving).
// THPS3's gate is kept (round BATCH12: his +0x8390, see hit_spent): a hit spends it until he is down or not rising;
// the two other flags 0x004AA4E0 clears with it (his +0x8320 / +0x8330, his own physics' - THUG2's skater has other
// state) are not.
namespace objects {

class CarContactModule final : public ObjectModule {
public:
    CarContactModule(const CarContactModule&) = delete;
    CarContactModule& operator=(const CarContactModule&) = delete;
    static constexpr uint32_t kType = 0x52C612B6;       // CarContact
    static constexpr uint32_t kBoxMinParam = 0x47C0A0B3; // ContactBoxMin
    static constexpr uint32_t kBoxMaxParam = 0x7BCD9FEA; // ContactBoxMax

    // Registered with the component types (app/component_types.cpp).
    static gsl::owner<ObjectModule*> fabricate();
    CarContactModule();
    ~CarContactModule() override;
    // The box from ContactBoxMin / ContactBoxMax.
    void configure_from_data(script::Struct* params) override;
    // The vehicle's velocity from its move since the last frame, then every local skater tested and hit.
    void tick_frame() override;

private:
    void hit(GameEntity* skater, const maths::Vec4& velocity) const;

    maths::Vec4 box_min_{};
    maths::Vec4 box_max_{};
    float radius_{};
    maths::Vec4 last_pos_{};
    bool moved_{};
};

} // namespace objects
