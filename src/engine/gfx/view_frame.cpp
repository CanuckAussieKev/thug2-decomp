// NOT ORIGINAL - geometry drawn only within a centred frame of the view (view_frame.h).

#include "engine/gfx/view_frame.h"

#include <algorithm>
#include <span>
#include <vector>

#include "base/core/no_destroy.h"
#include "engine/gfx/model.h"

namespace render::view_frame {

namespace {

struct FrameState {
    std::vector<Geom*> geoms;
    float aspect = 0.0F;
    unsigned serial = 0;
};

FrameState& frame_state()
{
    static core::NoDestroy<FrameState> state;
    return state.get();
}

} // namespace

void set_geoms(std::span<Geom* const> geoms, float aspect)
{
    FrameState& frame = frame_state();
    if (frame.aspect == aspect && std::ranges::equal(frame.geoms, geoms)) {
        return;
    }
    frame.geoms.assign(geoms.begin(), geoms.end());
    frame.aspect = aspect;
    ++frame.serial;
}

void geoms_of(RenderModel* model, std::vector<Geom*>* out)
{
    if (model == nullptr) {
        return;
    }
    const int count = model->fetch_geom_total();
    for (int i = 0; i < count; ++i) {
        if (Geom* geom = model->fetch_geom(i)) {
            out->push_back(geom);
        }
    }
}

void clear()
{
    FrameState& frame = frame_state();
    if (!frame.geoms.empty()) {
        frame.geoms.clear();
        ++frame.serial;
    }
}

std::span<Geom* const> geoms() { return frame_state().geoms; }

float aspect() { return frame_state().aspect; }

unsigned serial() { return frame_state().serial; }

} // namespace render::view_frame
