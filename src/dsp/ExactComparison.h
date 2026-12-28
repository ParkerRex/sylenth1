#pragma once

#include <concepts>
#include <functional>

namespace synth
{
// Cache keys, explicit bypass values and exact test expectations must detect
// even a one-step change. Numeric equality keeps +0 and -0 equivalent.
template <std::floating_point T>
[[nodiscard]] constexpr bool exactlyEqual(T a, T b) noexcept
{
    return std::equal_to<T> {}(a, b);
}
} // namespace synth
