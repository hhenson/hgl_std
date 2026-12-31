// The provider of module std.math for hgraph. Define here each function math.hpp declares.
#include "math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace
{
// Every power of ten that a double holds exactly.
constexpr std::array<double, 23> exact_powers_of_ten{1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
                                                     1e8,  1e9,  1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
                                                     1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};

// The C++ standard does not promise that `log10` and `log2` are exact at a power, so these find a power
// from the value alone, and leave every other value to the platform.
double log_to_ten(double value)
{
    const double result = std::log10(value);
    const auto power = std::find(exact_powers_of_ten.begin(), exact_powers_of_ten.end(), value);
    if (power != exact_powers_of_ten.end()) { return static_cast<double>(power - exact_powers_of_ten.begin()); }
    return result;
}

double log_to_two(double value)
{
    const double result = std::log2(value);
    int exponent = 0;
    // A power of two, a subnormal one included, has the fraction one half.
    if (std::frexp(value, &exponent) == 0.5) { return exponent - 1; }
    return result;
}
}

namespace hgl_native::std_hgl::math_hgl::n_
{
// STDMATH-8, STDMATH-9.
::hgraph::Float exp_f64_hgl(::hgraph::Float value_hgl)
{
    return std::exp(value_hgl);
}

// STDMATH-8, STDMATH-9.
::hgraph::Float ln_f64_hgl(::hgraph::Float value_hgl)
{
    return std::log(value_hgl);
}

// STDMATH-13, STDMATH-14. A quotient of two logarithms is not exact: for 1000 to base 10 it is below 3.
::hgraph::Float log_f64_hgl(::hgraph::Float value_hgl, ::hgraph::Float base_hgl)
{
    if (base_hgl == 10.0) { return log_to_ten(value_hgl); }
    if (base_hgl == 2.0) { return log_to_two(value_hgl); }
    return std::log(value_hgl) / std::log(base_hgl);
}

// STDMATH-18. `erfc` keeps the digits of a small fraction, which `1 + erf` would lose.
::hgraph::Float standard_normal_cdf_hgl(::hgraph::Float value_hgl)
{
    return std::erfc(-value_hgl / std::numbers::sqrt2) / 2.0;
}
}
