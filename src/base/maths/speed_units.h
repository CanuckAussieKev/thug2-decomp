#pragma once

#include "base/maths/x87.h"

// Miles an hour into inches a second, as a script's speeds are converted (Obj_SetPathVelocity, Obj_MoveToNode's
// speed and acceleration, a vehicle wheel's grip velocities): times 63360 inches a mile, then the float 1 / 3600
// (0x006461E4, 0x006461E0), each step rounded as the x87 rounds it.
// NOT ORIGINAL (round TWIN19) - with set_mph_in_steps on, as THUG.exe converts them instead: times the double 5280
// feet a mile, times 12, divided by 3600 (0x0043AFF0, 0x0043CEF0, 0x00457580: 0x0062F918, 0x0062D618, 0x0062F910) -
// a float step apart now and then. A ported THUG1 career sets it (game/rider/career_physics.h kMphInSteps).
namespace maths {

namespace speed_units_detail {
inline bool mph_in_steps = false;
} // namespace speed_units_detail

inline void set_mph_in_steps(bool on) noexcept { speed_units_detail::mph_in_steps = on; }
[[nodiscard]] inline bool mph_in_steps() noexcept { return speed_units_detail::mph_in_steps; }

[[nodiscard]] inline X87 mph_to_inches_per_second(X87 mph) noexcept
{
    constexpr float kInchesPerMile = 63360.0F;             // 0x006461E4
    constexpr float kHoursPerSecond = 0.000277777785F;     // 0x006461E0 (1 / 3600)
    constexpr double kFeetPerMile = 5280.0;                // THUG.exe 0x0062F918
    constexpr double kInchesPerFootD = 12.0;               // THUG.exe 0x0062D618
    constexpr double kSecondsPerHour = 3600.0;             // THUG.exe 0x0062F910
    if (mph_in_steps()) {
        return ((mph * kFeetPerMile) * kInchesPerFootD) / kSecondsPerHour;
    }
    return (mph * kInchesPerMile) * kHoursPerSecond;
}

} // namespace maths
