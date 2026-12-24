// The provider of module std.math for hgraph. Define here each function math.hpp declares.
#include "math.hpp"

#include <cmath>
#include <numbers>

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

// STDMATH-18. `erfc` keeps the digits of a small fraction, which `1 + erf` would lose.
::hgraph::Float standard_normal_cdf_hgl(::hgraph::Float value_hgl)
{
    return std::erfc(-value_hgl / std::numbers::sqrt2) / 2.0;
}
}
