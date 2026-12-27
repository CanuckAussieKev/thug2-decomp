#include "base/maths/engine_draws.h"

namespace maths {

namespace {
bool g_engine_draws = false; // (EngineDraws)
} // namespace

EngineDraws::EngineDraws() : was_(g_engine_draws) { g_engine_draws = true; }
EngineDraws::~EngineDraws() { g_engine_draws = was_; }
bool engine_draws() { return g_engine_draws; }

} // namespace maths
