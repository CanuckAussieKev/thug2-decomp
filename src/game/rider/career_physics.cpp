// NOT ORIGINAL (round CAREERPHYSICS) - a ported career's skater physics (game/rider/career_physics.h).

#include "game/rider/career_physics.h"

#include <cstdint>

#include "base/core/checksums.h"
#include "base/core/down_cast.h"
#include "base/core/no_destroy.h"
#include "engine/script/param_struct.h"
#include "game/rider/rider.h"
#include "platform/run_log.h"

namespace skater::career_physics {

namespace {

constexpr uint32_t kSkaterPhysics = 0x8CBC89DD; // skater_physics

struct Profile {
    script::StructPtr values = script::make_struct();    // the profile (a copy of the career's `physics`)
    script::StructPtr structure = script::make_struct(); // skater_physics with the profile's values on top
    bool in_use = false;
};

Profile& state()
{
    static core::NoDestroy<Profile> instance;
    return instance.get();
}

} // namespace

void use(script::Struct* profile, uint32_t career)
{
    Profile& p = state();
    p.values->get_clear();
    p.structure->get_clear();
    p.in_use = profile != nullptr;
    if (!p.in_use) {
        if (career != 0U) {
            get_log("career physics: THUG2's skater physics back (career %08x ended)", career);
        }
        return;
    }
    p.values->append_structure_if_any(profile);
    // (THUG2's skater_physics first - the members the source game has no value for keep THUG2's -, the profile's on top)
    p.structure->append_structure_if_any(script::read_sub_struct(kSkaterPhysics));
    p.structure->append_structure_if_any(profile);
    int count = 0;
    for (script::Component* c = p.values->step_to_entry(nullptr); c; c = p.values->step_to_entry(c)) {
        ++count;
    }
    get_log("career physics: career %08x's skater physics in use (%d values of its game's physics.qb)", career, count);
}

script::Struct* profile()
{
    Profile& p = state();
    return p.in_use ? p.values.get() : nullptr;
}

script::Struct* skater_structure()
{
    Profile& p = state();
    return p.in_use ? p.structure.get() : nullptr;
}

float fetch_float(uint32_t name)
{
    if (script::Struct* values = profile()) {
        float value = 0.0F;
        if (values->fetch_float(name, &value, 0)) {
            return value;
        }
    }
    return script::fetch_float(name);
}

int fetch_int(uint32_t name)
{
    if (script::Struct* values = profile()) {
        int value = 0;
        if (values->fetch_int_value(name, &value, 0)) {
            return value;
        }
        // (a float where THUG2 reads an integer: truncated, as the global's read does - symbol_integer)
        float real = 0.0F;
        if (values->fetch_float(name, &real, 0)) {
            return static_cast<int>(real);
        }
    }
    return script::fetch_int_value(name);
}

script::Struct* fetch_struct(uint32_t name)
{
    if (script::Struct* values = profile()) {
        script::Struct* structure = nullptr;
        if (values->read_sub_struct(name, &structure, 0) && structure) {
            return structure;
        }
    }
    return script::read_sub_struct(name);
}

script::Struct* stat_range(uint32_t name)
{
    script::Struct* values = profile();
    script::Struct* range = nullptr;
    if (values && values->read_sub_struct(name, &range, 0)) {
        return range;
    }
    return nullptr;
}

double scaled(objects::GameEntity* skater, uint32_t name)
{
    if (script::Struct* range = stat_range(name)) {
        return core::down_cast<objects::Rider>(skater)->get_scaled_value(range);
    }
    return fetch_float(name);
}

} // namespace skater::career_physics
