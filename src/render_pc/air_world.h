#pragma once

// NOT ORIGINAL - round W: the level's air transport (engine/gfx/air_volume.h) made from the loaded world - every
// collidable face of its sectors (render_pc/snow_world.h collision_faces) with the share of it open to air by what its
// terrain says it is made of (rt_material_table.h kind_of_terrain: a chain-link fence, a grating let air through; glass
// and everything else none). Made again whenever the loaded sectors change (a level, the editor's loads); the faces read
// on the game's thread, the volume built on a worker and published when done (air::set_volume) - until then, and with
// no level, every place reads as open air. Read only: nothing of the game's is written.
#include <cstdint>
#include <future>
#include <memory>

namespace render::air {
class Volume;
}

namespace render::air_world {

// snow_world::step's (every simulation step): `sectors` the loaded world's sectors' key.
void step(uint64_t sectors);
// (round FASTBOOT) The last volume begun, for work on a worker that needs it (the clutter - scatter_world.h): get() waits
// for it where it is asked for (an empty one: every place open air). `build` counts them - another number, another
// world's air; 0: none begun yet.
struct Coming {
    uint64_t build = 0;
    std::shared_future<std::shared_ptr<const air::Volume>> volume;
};
[[nodiscard]] Coming coming();

} // namespace render::air_world
