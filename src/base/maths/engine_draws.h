#pragma once

namespace maths {

// NOT ORIGINAL (round TWINTH20) - over a scope, the random draws are the engine's own, made with no script running and for
// no object - as the source game made them (THPS4's random ped parts, drawn by its object creation 0x0045E130): what the
// twin's keyed router (devtools/twin.cpp keyed_streams) keys them by, whatever script ours runs them from.
class EngineDraws {
public:
    EngineDraws();
    ~EngineDraws();
    EngineDraws(const EngineDraws&) = delete;
    EngineDraws& operator=(const EngineDraws&) = delete;
    EngineDraws(EngineDraws&&) = delete;
    EngineDraws& operator=(EngineDraws&&) = delete;

private:
    bool was_;
};
[[nodiscard]] bool engine_draws();

} // namespace maths
