// NOT ORIGINAL - game/rider/physics_observer.h.

#include "game/rider/physics_observer.h"

namespace skater::physics_observer {

namespace {
Observer& the_observer()
{
    static Observer observer = nullptr;
    return observer;
}
Observer& the_walk_begin()
{
    static Observer observer = nullptr;
    return observer;
}
Observer& the_walk_end()
{
    static Observer observer = nullptr;
    return observer;
}
Observer& the_begin_observer()
{
    static Observer observer = nullptr;
    return observer;
}
Observer& the_update_begin_observer()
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

void set_walk(Observer begin, Observer end)
{
    the_walk_begin() = begin;
    the_walk_end() = end;
}

void walk_begin_frame(SkaterPhysicsModule* skater)
{
    if (skater != nullptr && the_walk_begin() != nullptr) {
        the_walk_begin()(skater);
    }
}

void walk_end_frame(SkaterPhysicsModule* skater)
{
    if (skater != nullptr && the_walk_end() != nullptr) {
        the_walk_end()(skater);
    }
}

void set_begin(Observer observer) { the_begin_observer() = observer; }

void begin_frame(SkaterPhysicsModule* skater)
{
    if (the_begin_observer() != nullptr) {
        the_begin_observer()(skater);
    }
}

void set_update_begin(Observer observer) { the_update_begin_observer() = observer; }

void update_begin_frame(SkaterPhysicsModule* skater)
{
    if (skater != nullptr && the_update_begin_observer() != nullptr) {
        the_update_begin_observer()(skater);
    }
}

} // namespace skater::physics_observer
