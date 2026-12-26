#pragma once

#include <cmath>
#include <compare>
#include <concepts>
#include <type_traits>

// NOT ORIGINAL (round PHYS8) - a value in one of the original's x87 registers, rounded as its x87 rounded it.
//
// The originals' maths ran on the x87, whose registers keep a value between operations; the decompiled code writes
// that value as a double. What the x87 rounded each operation's result to was its precision control:
//   - 53 bits: the C runtime's default word; every double here is a plain double while it is in force (a thread's
//     default; the game thread's until its device is made, fpu_precision.h);
//   - 24 bits: Direct3D's word - a device made without its FPU-preserve flag loads it into the x87 of the thread that
//     made the device. THPS3's RenderWare cleared the precision bits itself when it opened its device (THPS3.exe
//     0x0054F0AD-0x0054F0C3 and 0x0054FE0D-0x0054FE19: AND 0xFCFF), THPS4 made its Direct3D 8 device with 0x44 / 0x24
//     (THPS4.exe 0x0043F059 / 0x0043F1DE: no FPU-preserve, 0x2), THUG2 its Direct3D 9 one without it too (0x004D7C80,
//     fpu_precision.h). From then on every add, subtract, multiply, divide and square root in their game threads
//     rounded to a float's 24-bit mantissa, whatever the code stored to (a double variable held a float's value).
// With 24 bits in force (set_x87_single) each operation's result is rounded to a float here, as the x87 did; loads,
// comparisons, negation and the transcendental functions (FSIN, FCOS, FPATAN... - precision control does not round
// them) are exact. The operands are the registers' values: a double constant keeps its 53 bits, as the x87's FMUL
// QWORD did.
//
// The state is the thread's, as the x87's control word was; base/core/parallel_for.h hands the caller's to its
// workers. A 64-bit build has no x87 (SSE has no precision control), so the rounding is done in code; a 32-bit build
// compiles with SSE2 too, so the same.
namespace maths {

namespace x87_detail {
inline thread_local bool single = false;
} // namespace x87_detail

// Whether this thread's x87 maths runs at 24 bits (each result rounded to a float).
[[nodiscard]] inline bool x87_single() noexcept { return x87_detail::single; }
inline void set_x87_single(bool on) noexcept { x87_detail::single = on; }

template <typename T>
concept X87Operand = std::is_arithmetic_v<T>;

class X87 {
public:
    constexpr X87() noexcept = default;
    // A load (FLD): exact.
    template <X87Operand T>
    constexpr X87(T v) noexcept // (implicit: a register loads any number)
        : value_(static_cast<double>(v))
    {
    }
    // A store: a float store (FSTP DWORD) rounds; a double one is the register's value.
    template <X87Operand T>
    [[nodiscard]] constexpr explicit operator T() const noexcept
    {
        return static_cast<T>(value_);
    }
    [[nodiscard]] constexpr double value() const noexcept { return value_; }

    // An operation's result as the precision in force rounds it.
    [[nodiscard]] static X87 rounded(double v) noexcept
    {
        X87 r;
        r.value_ = x87_single() ? static_cast<double>(static_cast<float>(v)) : v;
        return r;
    }

    friend X87 operator+(X87 a, X87 b) noexcept { return rounded(a.value_ + b.value_); }
    friend X87 operator-(X87 a, X87 b) noexcept { return rounded(a.value_ - b.value_); }
    friend X87 operator*(X87 a, X87 b) noexcept { return rounded(a.value_ * b.value_); }
    friend X87 operator/(X87 a, X87 b) noexcept { return rounded(a.value_ / b.value_); }
    template <X87Operand T>
    friend X87 operator+(X87 a, T b) noexcept
    {
        return a + X87(b);
    }
    template <X87Operand T>
    friend X87 operator+(T a, X87 b) noexcept
    {
        return X87(a) + b;
    }
    template <X87Operand T>
    friend X87 operator-(X87 a, T b) noexcept
    {
        return a - X87(b);
    }
    template <X87Operand T>
    friend X87 operator-(T a, X87 b) noexcept
    {
        return X87(a) - b;
    }
    template <X87Operand T>
    friend X87 operator*(X87 a, T b) noexcept
    {
        return a * X87(b);
    }
    template <X87Operand T>
    friend X87 operator*(T a, X87 b) noexcept
    {
        return X87(a) * b;
    }
    template <X87Operand T>
    friend X87 operator/(X87 a, T b) noexcept
    {
        return a / X87(b);
    }
    template <X87Operand T>
    friend X87 operator/(T a, X87 b) noexcept
    {
        return X87(a) / b;
    }
    // FCHS, FABS: exact.
    friend constexpr X87 operator-(X87 a) noexcept { return X87(-a.value_); }
    friend constexpr X87 operator+(X87 a) noexcept { return a; }

    template <typename T>
    X87& operator+=(T b) noexcept
    {
        return *this = *this + b;
    }
    template <typename T>
    X87& operator-=(T b) noexcept
    {
        return *this = *this - b;
    }
    template <typename T>
    X87& operator*=(T b) noexcept
    {
        return *this = *this * b;
    }
    template <typename T>
    X87& operator/=(T b) noexcept
    {
        return *this = *this / b;
    }

    // FCOM: exact.
    friend constexpr bool operator==(X87 a, X87 b) noexcept { return a.value_ == b.value_; }
    friend constexpr auto operator<=>(X87 a, X87 b) noexcept { return a.value_ <=> b.value_; }
    template <X87Operand T>
    friend constexpr bool operator==(X87 a, T b) noexcept
    {
        return a.value_ == static_cast<double>(b);
    }
    template <X87Operand T>
    friend constexpr auto operator<=>(X87 a, T b) noexcept
    {
        return a.value_ <=> static_cast<double>(b);
    }

private:
    double value_ = 0.0;
};

// The x87's square root (FSQRT) is rounded by its precision control; its other functions are not.
[[nodiscard]] inline X87 sqrt(X87 v) noexcept { return X87::rounded(std::sqrt(v.value())); }
[[nodiscard]] constexpr X87 fabs(X87 v) noexcept { return X87(v.value() < 0.0 ? -v.value() : v.value()); }
[[nodiscard]] inline X87 sin(X87 v) noexcept { return X87(std::sin(v.value())); }
[[nodiscard]] inline X87 cos(X87 v) noexcept { return X87(std::cos(v.value())); }
[[nodiscard]] inline X87 tan(X87 v) noexcept { return X87(std::tan(v.value())); }
// The C runtime's acos as the reference build has it (0x00623630 / 0x0062364D - THPS3 imports msvcrt's instead,
// 0x00577CDC, not compared): FPATAN of
// sqrt((1 + x) x (1 - x)) over x, the add, subtract, multiply and square root rounded by the precision in force (its
// control word keeps the precision bits, 0x0062A185 - at 24 bits each is a float's). Past 1 or -1: NaN; at 1, 0, at
// -1, pi (as FPATAN of 0 over x).
// NOT ORIGINAL (round TWIN17) - with set_acos_in_double on, the C runtime's acos as THUG.exe's has it instead (0x005F88D0):
// its SSE2 path (0x00602A70) whenever the SSE and x87 exceptions are masked - the x87's precision bits are not
// tested (0x005F88F8: AND 0x7F) - so it is the double's acos whatever precision the x87 runs at (here the standard
// library's, also worked in doubles). A ported THUG1 career sets it (game/rider/career_physics.h kAcosInDouble).
namespace x87_detail {
inline bool acos_in_double = false;
} // namespace x87_detail
inline void set_acos_in_double(bool on) noexcept { x87_detail::acos_in_double = on; }
[[nodiscard]] inline X87 acos(X87 v) noexcept
{
    if (x87_detail::acos_in_double) {
        return X87(std::acos(v.value()));
    }
    const X87 one = 1.0;
    return X87(std::atan2(sqrt((one + v) * (one - v)).value(), v.value()));
}
// (round PRECISION2) The C runtime's asin as the reference build has it (0x00623560 / 0x0062357D): FPATAN of x over
// sqrt((1 + x) x (1 - x)), the add, subtract, multiply and square root rounded by the precision in force, as acos's
// (0x00623598-0x006235A4). At 1 or -1 its constant pi / 2 with x's sign (0x0068EF2A - the double's pi / 2 here,
// as atan2 of x over 0 gives); past them NaN. With set_acos_in_double on (a ported THUG1 career - THUG.exe's runtime
// takes the double's path, see acos) the standard library's, worked in doubles, as before.
[[nodiscard]] inline X87 asin(X87 v) noexcept
{
    if (x87_detail::acos_in_double) {
        return X87(std::asin(v.value()));
    }
    const X87 one = 1.0;
    return X87(std::atan2(v.value(), sqrt((one + v) * (one - v)).value()));
}
[[nodiscard]] inline X87 atan(X87 v) noexcept { return X87(std::atan(v.value())); }
[[nodiscard]] inline X87 atan2(X87 y, X87 x) noexcept { return X87(std::atan2(y.value(), x.value())); }
[[nodiscard]] inline X87 exp(X87 v) noexcept { return X87(std::exp(v.value())); }
[[nodiscard]] inline X87 log(X87 v) noexcept { return X87(std::log(v.value())); }
[[nodiscard]] inline X87 log10(X87 v) noexcept { return X87(std::log10(v.value())); }
[[nodiscard]] inline X87 pow(X87 x, X87 y) noexcept { return X87(std::pow(x.value(), y.value())); }
[[nodiscard]] inline X87 floor(X87 v) noexcept { return X87(std::floor(v.value())); }
[[nodiscard]] inline X87 trunc(X87 v) noexcept { return X87(std::trunc(v.value())); }

// The maths functions for code written in x87 registers: an X87 argument gets the x87's own (above), any other the
// standard library's - so a float's std::sqrt stays the float one.
namespace x87fn {
template <typename T>
[[nodiscard]] auto sqrt(T v) noexcept
{
    if constexpr (std::same_as<T, X87>) {
        return maths::sqrt(v);
    } else {
        return std::sqrt(v);
    }
}
template <typename T>
[[nodiscard]] auto fabs(T v) noexcept
{
    if constexpr (std::same_as<T, X87>) {
        return maths::fabs(v);
    } else {
        return std::fabs(v);
    }
}
template <typename T>
[[nodiscard]] auto sin(T v) noexcept
{
    if constexpr (std::same_as<T, X87>) {
        return maths::sin(v);
    } else {
        return std::sin(v);
    }
}
template <typename T>
[[nodiscard]] auto cos(T v) noexcept
{
    if constexpr (std::same_as<T, X87>) {
        return maths::cos(v);
    } else {
        return std::cos(v);
    }
}
template <typename T>
[[nodiscard]] auto tan(T v) noexcept
{
    if constexpr (std::same_as<T, X87>) {
        return maths::tan(v);
    } else {
        return std::tan(v);
    }
}
template <typename T>
[[nodiscard]] auto asin(T v) noexcept
{
    if constexpr (std::same_as<T, X87>) {
        return maths::asin(v);
    } else {
        return std::asin(v);
    }
}
template <typename T>
[[nodiscard]] auto acos(T v) noexcept
{
    if constexpr (std::same_as<T, X87>) {
        return maths::acos(v);
    } else {
        return std::acos(v);
    }
}
template <typename T>
[[nodiscard]] auto atan(T v) noexcept
{
    if constexpr (std::same_as<T, X87>) {
        return maths::atan(v);
    } else {
        return std::atan(v);
    }
}
template <typename T>
[[nodiscard]] auto exp(T v) noexcept
{
    if constexpr (std::same_as<T, X87>) {
        return maths::exp(v);
    } else {
        return std::exp(v);
    }
}
template <typename T>
[[nodiscard]] auto log(T v) noexcept
{
    if constexpr (std::same_as<T, X87>) {
        return maths::log(v);
    } else {
        return std::log(v);
    }
}
template <typename T>
[[nodiscard]] auto log10(T v) noexcept
{
    if constexpr (std::same_as<T, X87>) {
        return maths::log10(v);
    } else {
        return std::log10(v);
    }
}
template <typename T>
[[nodiscard]] auto floor(T v) noexcept
{
    if constexpr (std::same_as<T, X87>) {
        return maths::floor(v);
    } else {
        return std::floor(v);
    }
}
template <typename T>
[[nodiscard]] auto trunc(T v) noexcept
{
    if constexpr (std::same_as<T, X87>) {
        return maths::trunc(v);
    } else {
        return std::trunc(v);
    }
}
template <typename A, typename B>
[[nodiscard]] auto atan2(A a, B b) noexcept
{
    if constexpr (std::same_as<A, X87> || std::same_as<B, X87>) {
        return maths::atan2(X87(a), X87(b));
    } else {
        return std::atan2(a, b);
    }
}
template <typename A, typename B>
[[nodiscard]] auto pow(A a, B b) noexcept
{
    if constexpr (std::same_as<A, X87> || std::same_as<B, X87>) {
        return maths::pow(X87(a), X87(b));
    } else {
        return std::pow(a, b);
    }
}
} // namespace x87fn

} // namespace maths
