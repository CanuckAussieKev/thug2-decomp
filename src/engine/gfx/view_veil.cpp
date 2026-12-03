// NOT ORIGINAL - geometry left out of the frame's picture (view_veil.h).

#include "engine/gfx/view_veil.h"

#include <span>
#include <vector>

#include "base/core/no_destroy.h"
#include "engine/gfx/model.h"

namespace render::view_veil {

namespace {

struct VeilState {
    std::vector<Geom*> geoms;
    unsigned serial = 0;
};

VeilState& veil_state()
{
    static core::NoDestroy<VeilState> state;
    return state.get();
}

} // namespace

void set_geoms(std::span<Geom* const> geoms)
{
    VeilState& veil = veil_state();
    veil.geoms.assign(geoms.begin(), geoms.end());
    ++veil.serial;
}

void add_model(RenderModel* model)
{
    if (model == nullptr) {
        return;
    }
    VeilState& veil = veil_state();
    const int count = model->fetch_geom_total();
    for (int i = 0; i < count; ++i) {
        if (Geom* geom = model->fetch_geom(i)) {
            veil.geoms.push_back(geom);
        }
    }
    ++veil.serial;
}

void clear()
{
    VeilState& veil = veil_state();
    if (!veil.geoms.empty()) {
        veil.geoms.clear();
        ++veil.serial;
    }
}

std::span<Geom* const> geoms() { return veil_state().geoms; }

unsigned serial() { return veil_state().serial; }

} // namespace render::view_veil
