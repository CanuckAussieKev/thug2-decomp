// NOT ORIGINAL - [debug] anim_watch (engine/objects/anim_watch.h).

#include "engine/objects/anim_watch.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "base/core/format.h"
#include "base/core/no_destroy.h"
#include "base/maths/vec4.h"
#include "engine/objects/anim_blender.h"
#include "engine/objects/entity.h"
#include "engine/script/names.h"
#include "engine/sys/stopwatch.h"
#include "platform/platform_config.h"
#include "platform/run_log.h"

namespace objects::anim_watch {

namespace {

constexpr uint32_t kDefault = 0x1CA1FF20;  // Default
constexpr float kWatchSeconds = 1.0F;      // how long a pose must stand still (or Default play)
constexpr float kSlideInches = 40.0F;      // ... and how far the object goes meanwhile
constexpr float kTeleportInches = 100.0F;  // a frame's move past this is a script putting it elsewhere
constexpr std::size_t kMostObjects = 4096; // (objects that are gone stay listed until then)

struct Watched {
    uint32_t object{};
    uint32_t anim{};
    float time{};
    maths::Vec4 position{};
    float still_seconds{}; // the animation's time hasn't moved for
    float slid_inches{};   // ... and the object has gone this far
    float default_seconds{};
};

std::string name_of(uint32_t hash)
{
    const char* name = script::look_up_hash_name(hash);
    return name ? std::string(name) : text::format("%08x", hash);
}

// Whether this object's finding hasn't been logged yet.
bool first_time(uint32_t object, uint32_t anim, bool slide)
{
    static core::NoDestroy<std::unordered_set<uint64_t>> logged;
    constexpr uint32_t kSlideBit = 1;
    return logged.get().insert((static_cast<uint64_t>(object) << 32U) | (slide ? anim ^ kSlideBit : anim)).second;
}

float distance(const maths::Vec4& a, const maths::Vec4& b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); }

} // namespace

void observe(AnimBlenderComponent& blender)
{
    static build_info::LiveInt on{"debug", "anim_watch", 0};
    if (!on.on()) {
        return;
    }
    const GameEntity* entity = blender.entity();
    if (!entity || entity->is_local_skater() != 0) {
        return;
    }
    static core::NoDestroy<std::unordered_map<const AnimBlenderComponent*, Watched>> all;
    if (all.get().size() > kMostObjects) {
        all.get().clear();
    }
    Watched& seen = all.get()[&blender];
    const uint32_t anim = blender.get_timeline30();
    const float time = blender.get_timeline18();
    const maths::Vec4 position = entity->at_point();
    const auto seconds = static_cast<float>(frame_clock::get_slomo_frame_seconds());
    const float moved = distance(position, seen.position);
    if (seen.object != entity->ident() || seen.anim != anim || seen.time != time || moved > kTeleportInches) {
        seen.still_seconds = 0.0F;
        seen.slid_inches = 0.0F;
    } else {
        seen.still_seconds += seconds;
        seen.slid_inches += moved;
    }
    seen.default_seconds = seen.object == entity->ident() && anim == kDefault ? seen.default_seconds + seconds : 0.0F;
    seen.object = entity->ident();
    seen.anim = anim;
    seen.time = time;
    seen.position = position;

    if (seen.still_seconds > kWatchSeconds && seen.slid_inches > kSlideInches && first_time(seen.object, anim, true)) {
        get_log("anim-watch: %s slides, its animation %s (set %s) standing still at %.2f - at %.0f %.0f %.0f",
                name_of(seen.object).c_str(), name_of(anim).c_str(), name_of(blender.get_anim_set()).c_str(), time,
                position.x, position.y, position.z);
    }
    if (seen.default_seconds > kWatchSeconds && first_time(seen.object, anim, false)) {
        get_log("anim-watch: %s stands in Default (set %s) - at %.0f %.0f %.0f", name_of(seen.object).c_str(),
                name_of(blender.get_anim_set()).c_str(), position.x, position.y, position.z);
    }
}

} // namespace objects::anim_watch
