#pragma once

#include <cstddef>
#include <cstdint>

#include "engine/objects/entity.h"
#include <gsl/pointers>

// The skater's finalize-physics component (SkaterFinalizePhysics, type 0x9B373E58, vtable 0x0064BDEC, 0x20 bytes):
// after the physics each frame, the core physics component's results go to the skater's state component, the object's
// matrices and the two sound components. From the disassembly of 0x00511010-0x005112F8.
//
// Vtable: 0 Destroy, 1 Update, 3 Finalize, 12 the shared invoke_method_by_name 0x0051ADC0; the rest the base's or shared
// empty functions.
namespace skater {
class SkaterPhysicsModule;
} // namespace skater
namespace objects {

class RiderPoseState;

class RiderPhysicsCommit final : public ObjectModule {
public:
    RiderPhysicsCommit(const RiderPhysicsCommit&) = delete;
    RiderPhysicsCommit& operator=(const RiderPhysicsCommit&) = delete;
    // 0x00511280 (registered by register_component_types): a new one (0 if out of memory).
    static gsl::owner<ObjectModule*> fabricate();
    // The constructor (inlined in fabricate in the original).
    RiderPhysicsCommit();
    // 0x00511010: the destructor body (the base's).
    ~RiderPhysicsCommit() override;
    // 0x00511050 (vtable +0x0C): the skater's core physics and state components found.
    void seal() override;
    // 0x00511080 (vtable +0x04): the state's +0xF4 (out of a lip trick straight up: into the air, moving less than 1
    // in x and z; cleared off the air), the physics' two vectors (+0x58, +0x68) copied to the state
    // (+0xF8, +0x108); the object's matrix and the physics' made orthonormal again about up (and the physics' taken
    // from the object's when the object's still isn't), the display matrix from the physics'; the sound components
    // told the terrain and state, the looping sound the speed as a fraction of the top speed.
    void tick_frame() override;
    // NOT ORIGINAL (round TWINTH19) - held by PausePhysics with set_square_up_while_paused on: each update squares
    // the matrices up and does nothing else (RiderBoardPhysics::set_frozen).
    void set_paused(bool paused) { paused_ = paused; }

private:
    // The matrices made orthonormal again about up, the physics' replaced by the object's if that needed repair, the
    // display matrix from the physics' (tick_frame's).
    void square_up_matrices();

    skater::SkaterPhysicsModule* core_physics_{nullptr}; // +0x18 SkaterCorePhysics (0x5BD63B29)
    RiderPoseState* pose_{nullptr};                      // +0x1C SkaterState (0x43686585)
    bool paused_{false};                                 // NOT ORIGINAL (set_paused)
};

// NOT ORIGINAL (round TWINTH19) - PausePhysics leaves the skater's frame-end square-up running, as THPS4.exe's skater
// update (0x004C8ED0: its paused branch 0x004C9481-0x004C958D goes on to the square-ups 0x004C9EB6 / 0x004C9EC9) -
// career_physics.h kSquareUpWhilePaused; off: THUG2's (the finalize component held with the physics).
void set_square_up_while_paused(bool on);
[[nodiscard]] bool square_up_while_paused();

} // namespace objects
