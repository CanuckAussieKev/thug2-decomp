// NOT ORIGINAL - material kinds' contract (material_kinds.h).
#include "engine/gfx/material_kinds.h"

#include <atomic>

namespace render::surface {

namespace {

std::atomic<MaterialKinds*>& installed()
{
    static std::atomic<MaterialKinds*> kinds{nullptr};
    return kinds;
}

} // namespace

MaterialKinds* material_kinds() { return installed().load(std::memory_order_acquire); }

void set_material_kinds(MaterialKinds* kinds) { installed().store(kinds, std::memory_order_release); }

} // namespace render::surface
