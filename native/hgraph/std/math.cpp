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

// STDMATH-13, STDMATH-14. A quotient of two logarithms is not exact: for 1000 to base 10 it is below 3.
::hgraph::Float log_f64_hgl(::hgraph::Float value_hgl, ::hgraph::Float base_hgl)
{
    if (base_hgl == 10.0) { return std::log10(value_hgl); }
    if (base_hgl == 2.0) { return std::log2(value_hgl); }
    return std::log(value_hgl) / std::log(base_hgl);
}

// STDMATH-18. `erfc` keeps the digits of a small fraction, which `1 + erf` would lose.
::hgraph::Float standard_normal_cdf_hgl(::hgraph::Float value_hgl)
{
    return std::erfc(-value_hgl / std::numbers::sqrt2) / 2.0;
}
}
