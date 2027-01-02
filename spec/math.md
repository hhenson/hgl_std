# std.math

Status: STDMATH-1 to STDMATH-32, proposed. The
name `clip` is agreed, and so is that its limits are arguments (owner, 2026-12-22,
[hgl_std#1, comment 110947](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110947)):
NumPy, pandas and Polars say `clip`; Rust, C++ and Java say `clamp`. Agreed
too are the names `ln` and `normal_cdf` (owner, 2026-12-22,
[comment 110546](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110546)),
and both settings of `normal_cdf` in braces
([comment 110947](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110947)).
Agreed is `log` to a base given as a setting, `log{base: 10}(x)` (owner, 2026-12-22,
[comment 110549](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-110549)).
`clip`, `exp`, `ln`, `log` and `normal_cdf` are declared in [std.math](../hgl/std/math.hgl)
and tested in [tests/math.hgl](../tests/math.hgl). Their native declarations,
where used, are in [the part `native`](../hgl/std/math/native.hgl).

`std.math` is the contract page of the module (STD-16). The
[library shape](library.md) says what a module is.

## What the module covers

Mathematics beyond core's basic operations (STD-33).

| Declaration | Gives |
| --- | --- |
| `const fn clip<T>(value: T, low: T, high: T) -> T` | `value`, kept between two limits |
| `operator exp<T>(value: T) -> f64` | e to the power `value` |
| `operator ln<T>(value: T) -> f64` | The natural logarithm of `value` |
| `operator log<T>{base: f64}(value: T) -> f64` | The logarithm of `value` to the base `base` |
| `const fn normal_cdf{mean: f64 = 0.0, standard_deviation: f64 = 1.0}(value: f64) -> f64` | The fraction of a normal distribution at or below `value` |
| `const fn product_error(left: f64, right: f64) -> f64` | What rounding took from `left * right` |
| `const fn with_term(parts: list<f64>, term: f64) -> list<f64>` | A sum held exactly in parts, with one more term |

## Rules

- **STDMATH-1.** Proposed. An operation belongs to `std.math` when it is
  mathematics on values and core does not hold it. It is a value function
  where possible (STD-37).

### clip

```hgl
const fn clip<T>(value: T, low: T, high: T) -> T
    requires compare_(T, T) -> CmpResult
    expect low <= high raises "std.math.clip_range"
```

- **STDMATH-2.** Proposed. `clip` gives `low` where `value` is below it,
  `high` where `value` is above it, and otherwise `value`. The limits are
  included, and may be equal.
- **STDMATH-3.** Proposed. The three arguments have one type with `<=>`
  (STD-43). Reject mixed types and types without an order.
- **STDMATH-4.** Proposed. `low` above `high`, or a limit that is NaN, fails
  with `std.math.clip_range`, when FN-20 says. `clip` does not exchange
  crossed limits (STD-21).
- **STDMATH-5.** Proposed. A NaN `value` gives NaN.
- **STDMATH-6.** Proposed. On a connection `clip` is its lift and nothing
  else (STD-19, FN-6): once every input is valid, it writes at each tick of
  one, an equal result included. A limit may be a connection too. A limit
  that ticks is a tick of the result, and one that crosses the other fails
  the node.
- **STDMATH-7.** Proposed. `clip` is one function: one body serves all
  ordered types (STD-17).

A sensor reading kept in its range:

```hgl
use std.math::{clip}

fn in_range(reading: f64, high: f64) -> f64 => clip(reading, 0.0, high)

assert clip(12.0, 0.0, 10.0) == 10.0
assert eval in_range(reading: [12.0, _, 3.0], high: [10.0, 11.0, _]) == [10.0, 11.0, 3.0]
```

In the second cycle the limit alone ticks: the reading held is 12.0, and the
result is the new limit.

### exp and ln

```hgl
impl const fn exp(value: f64) -> f64
impl const fn exp(value: i64) -> f64
impl const fn ln(value: f64) -> f64
impl const fn ln(value: i64) -> f64
```

- **STDMATH-8.** Proposed. `exp(value)` is e to the power `value`, and
  `ln(value)` is the natural logarithm. Each takes an `f64` or an `i64` and
  gives an `f64`.
- **STDMATH-9.** Proposed. They fail for no argument and follow IEEE, as
  core's arithmetic does (NUM-2): `ln(0.0)` is negative infinity, `ln(-1.0)`
  is NaN, and `exp(1000.0)` is infinity.

A price from its logarithmic return, and the return back:

```hgl
use std.math::{exp, ln}

const fn price_after(start: f64, log_return: f64) -> f64 => start * exp(log_return)

assert ln(price_after(100.0, 0.25) / 100.0) =={rel: 1e-12} 0.25
```

### log

```hgl
impl const fn log{base: f64}(value: f64) -> f64
    expect base > 0.0 && base != 1.0 raises "std.math.log_base"
impl const fn log{base: f64}(value: i64) -> f64
    expect base > 0.0 && base != 1.0 raises "std.math.log_base"
```

- **STDMATH-10.** Proposed. `log{base: 10}(1000.0)` is `3.0`: the logarithm of
  the value to the base. `base` is a setting with no default, so every call
  gives it, and `log(1000.0)` rejects (`argument.missing`, FN-18). The natural
  logarithm is `ln`.
- **STDMATH-11.** Proposed. `base` is an `f64`. A whole number is accepted:
  `{base: 10}` and `{base: 10.0}` are the same.
- **STDMATH-12.** Proposed. A base that is zero, below zero, 1 or NaN fails
  with `std.math.log_base`, when FN-20 says. No logarithm has such a base.
- **STDMATH-13.** Proposed. The value follows IEEE, as `ln` does:
  `log{base: 10}(0.0)` is negative infinity, and `log{base: 10}(-1.0)` is NaN.
  A base of positive infinity is taken, and the quotient of STDMATH-14 follows
  IEEE too: a finite value above zero gives zero, and zero or infinity gives
  NaN. Negative infinity is below zero, so STDMATH-12 covers it.
- **STDMATH-14.** Proposed. Base 10 and base 2 are exact where the result is a
  whole number: `log{base: 10}(1000.0)` is `3.0`, and `log{base: 2}(8.0)` is
  `3.0`. The native uses the platform's `log10` and `log2` for them, and gives
  the whole number itself for an exact power, whatever the platform rounds to.
  For any other base it divides two natural logarithms, and the last digits can
  differ between platforms: `log{base: 5}(125.0)` can be `3.0000000000000004`,
  for example.
- **STDMATH-15.** Proposed. In a graph `base` is fixed where the graph is
  built, and a connection given to it rejects (`connection.as_constant`,
  EXPR-14). For a base that changes, write `ln(value) / ln(base)`.

The power of ten of a price:

```hgl
use std.math::{log}

fn magnitude(price: f64) -> f64 => log{base: 10}(price)

assert eval magnitude(price: [1000.0, _, 100.0]) == [3.0, _, 2.0]
```

### normal_cdf

```hgl
const fn normal_cdf{mean: f64 = 0.0, standard_deviation: f64 = 1.0}(value: f64) -> f64
    expect standard_deviation > 0.0 raises "std.math.standard_deviation"
```

- **STDMATH-16.** Proposed. `normal_cdf(value)` gives the fraction of a normal
  distribution at or below `value`: about `0.975002` for `normal_cdf(1.96)`.
  The settings `mean` and `standard_deviation` choose the distribution, and
  default to 0 and 1: `normal_cdf{mean: 100.0, standard_deviation: 15.0}(130.0)`
  is about `0.977250`.
- **STDMATH-17.** Proposed. A deviation that is zero, negative or NaN fails
  with `std.math.standard_deviation`, when FN-20 says.
- **STDMATH-18.** Proposed. The native computes `erfc(-value / sqrt(2)) / 2`,
  which keeps the digits of a small fraction. For the fraction above a large
  value, call it with `-value`: `1.0 - normal_cdf(9.0)` is `0.0`.
- **STDMATH-19.** Proposed. In a graph the two settings are fixed where the
  graph is built (EXPR-14). For a mean or a deviation on a connection, write
  `normal_cdf((value - mean) / deviation)`.

A test score's place among all scores:

```hgl
use std.math::{normal_cdf}

fn place(score: f64) -> f64 => normal_cdf{mean: 100.0, standard_deviation: 15.0}(score)

assert eval place(score: [100.0, _, 100.0]) == [0.5, _, 0.5]
```

### exp, ln, log and normal_cdf

- **STDMATH-20.** Proposed. The last digits of the natives can differ between
  platforms, so a test compares with a tolerance, `=={rel: 1e-12}`.
  STDMATH-14 names the exact cases.
- **STDMATH-21.** Proposed. On a connection each is its lift and nothing else
  (STD-19, FN-6), as STDMATH-6 says of `clip`.
- **STDMATH-22.** Proposed. A module gives its own type a candidate of `exp`,
  `ln` or `log`. A candidate declares the setting of its operator (GEN-6).

```hgl
use std.math::{log}

struct Ratio {
    over: f64
    under: f64
}

impl const fn log{base: f64}(value: Ratio) -> f64
    => log{base: base}(value.over) - log{base: base}(value.under)
```

### is_nan and is_finite

`const fn is_nan(value: f64) -> bool`, `const fn is_finite(value: f64) -> bool`

- **STDMATH-23.** Proposed. `is_nan` is true where `value` is a NaN, and false of every other
  `f64`, the infinities included.
- **STDMATH-24.** Proposed. `is_finite` is true where `value` is neither a NaN nor an infinity.
  Both are HGL over core's comparison and subtraction and need no native.

### product_error

`const fn product_error(left: f64, right: f64) -> f64`

- **STDMATH-25.** Proposed. `product_error` is the exact product of `left` and `right` less the
  `f64` that `left * right` gives. It is exact where each factor is below 1e300 in size and either
  a factor is zero or the exact product is between 1e-290 and 1e300 in size. For a smaller product
  no `f64` may hold the difference, and the result is approximate: 2^-1074 times 0.5 rounds to
  zero and loses 2^-1075. A NaN or an infinite factor gives NaN, and so may a factor or a product
  too large for those limits. It is HGL over core's arithmetic and needs no
  native. The library's own statistics restore with it what a product lost, after large terms
  have cancelled (STD-40): `ewm_mean`, `variance`, `covariance` and `quantile`.

```hgl
assert 0.1 * 10.0 == 1.0
assert product_error(0.1, 10.0) == 5.551115123125783e-17
```

### with_term

`const fn with_term(parts: list<f64>, term: f64) -> list<f64>`

- **STDMATH-32.** Proposed. `with_term` adds `term` to a sum held exactly as a list of parts, the
  smallest first, whose bits do not overlap (Shewchuk, 1997). The empty list is zero, and no part
  is zero. It is exact where the term and every sum along the way are below 1e300 in size. A NaN
  or an infinity gives no usable parts. Adding the parts in order gives the nearest `f64` to the
  sum, or its other neighbour where the last addition meets a tie that a smaller part should
  decide: those of 2^53, 1 and 2^-60 give 2^53, and 2^53 + 2 is nearer. `with_term` with the
  negated reading gives the parts of what it left out. It is HGL over core's arithmetic and needs no native. The
  library's own statistics hold their sums with it (STD-40): `ewm_mean`, `mean`, `variance`,
  `covariance` and `quantile`. Python's `math.fsum` holds such parts and gives only their total.

```hgl
assert with_term([1e20], 1.0) == [1.0, 1e20]
assert with_term([1.0, 1e20], -1e20) == [1.0]
```

### Special values, rounding and powers

| Proposed declaration | Example | Related operation |
| --- | --- | --- |
| `const fn nan() -> f64` | `nan()` | C nan |
| `const fn inf() -> f64` | `inf()` | C INFINITY |
| `const fn round{step: f64}(value: f64) -> f64` | `round{step: 0.25}(1.375)` | Python round, here by increment |
| `const fn pow(base: f64, exponent: f64) -> f64` | `pow(9.0, 0.5)` | C pow |

- **STDMATH-26.** Proposed. `nan()` gives a quiet NaN and `inf()` positive
  infinity. Both are constants in a graph. Test classification, repeat
  calls and negation of infinity.
- **STDMATH-27.** Proposed. For finite input choose the mathematically
  nearest integer multiple of the required finite positive step. Break
  ties toward the even multiplier (the example gives 1.5). Convert that
  exact multiple to `f64` by rounding to nearest, ties to even. Overflow
  gives signed infinity. A zero result takes the input sign. Pass NaN
  and infinities through.
  Fail with `std.math.round_step` for either zero, negatives, infinities
  and NaN as step. Test both tie directions and signs, adjacent values,
  exact multiples and quotient overflow (1e308 with step 1e-308 still
  gives 1e308). Separately test result overflow (1.7e308 with step 1e308
  selects twice the step and gives positive infinity, and its negative
  gives negative infinity).
- **STDMATH-28.** Proposed. `pow` raises base to exponent (the example
  gives 3.0). Require STDMATH-31. Test integer and fractional powers,
  odd and even exponents on negative bases, overflow and underflow.
- **STDMATH-29.** Proposed. For finite exponents a negative finite nonzero
  base with nonintegral exponent gives NaN. Either zero to a negative
  power gives infinity, to a positive power zero. Infinite bases reverse
  these magnitudes. Negative zero and negative infinity give negative
  results only for odd integer exponents. For infinite exponents use the
  limit by absolute base, 1 at unit magnitude. Any base to zero and 1
  to any exponent give 1, even with NaN. Other NaN inputs give NaN.
  Test these cases including signed zeros.
- **STDMATH-30.** Proposed. These calls, `clip` and `log` hold nothing.
  For calls with connections apply STDMATH-6, once for coincident ticks,
  with no final write. No null or result unwrapping. Test an invalid input
  becoming valid, equal ticks, a struct with only `<=>` for `clip`, and
  STDMATH-10 through STDMATH-15 for `log` (Python `math.log` with base).
  Include base 0.5, NaN input and an omitted base.

## Natives

- **STDMATH-31.** Proposed, required for `pow`, **not agreed** (STD-8,
  STD-23). Private `native const fn pow_f64(base: f64, exponent: f64) -> f64`.
  The provider supplies platform real exponentiation for fractional growth
  factors, with STDMATH-29 and STDMATH-20 precision for ordinary finite
  results. No state, I/O or domain exception. This advanced operation
  needs the platform's power function to handle negative bases and limits
  directly. A composition of `exp` and `ln` does not cover that domain.

### Existing surface

Each existing native is one that STD-23 admits. The behaviour is not core's: these are
advanced mathematics (STD-2), and the library writes no approximation of what a
platform computes (STD-8).

```hgl
native const fn exp_f64(value: f64) -> f64
native const fn ln_f64(value: f64) -> f64
native const fn log_f64(value: f64, base: f64) -> f64
native const fn standard_normal_cdf(value: f64) -> f64
```

All are private to `std.math`. A provider supplies:

| Native | As these say |
| --- | --- |
| `exp_f64` | STDMATH-8, STDMATH-9 |
| `ln_f64` | STDMATH-8, STDMATH-9 |
| `log_f64` | STDMATH-13, STDMATH-14, for a base that `log` has checked |
| `standard_normal_cdf` | STDMATH-18, for any `f64`: `normal_cdf` has applied the settings |

None keeps state or does input or output. The provider for hgraph is
[native/hgraph/std/math.cpp](../native/hgraph/std/math.cpp), against the header
[`hgl prepare`](../native/hgraph/std/math.hpp) writes.

## Core boundary

`clip` is HGL over core's `<`, `>` and `<=`, and needs no native (STD-2). `exp`,
`ln`, `log` and `normal_cdf` are HGL over the natives above, core's `convert` and its
arithmetic.
