// NOT ORIGINAL - game/rider/physics_observer.h.

#include "game/rider/physics_observer.h"

namespace skater::physics_observer {

namespace {
Observer& the_observer()
{
    static Observer observer = nullptr;
    return observer;
}
} // namespace

void set(Observer observer) { the_observer() = observer; }

void end_frame(SkaterPhysicsModule* skater)
{
    if (the_observer() != nullptr) {
        the_observer()(skater);
    }
}

} // namespace skater::physics_observer
