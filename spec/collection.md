# std.collection

Status: STDCOLLECTION-1 to STDCOLLECTION-40. Rules marked **agreed** restate
the [operations table](modules.md) (STD-34, owner, 2026-12-11); the rest are
**proposed**. `group_by` and `sum` are declared with their tests as soon as
both are ready (STD-36), in
[hgl_std#24](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/pulls/24). Examples are not executed.

`std.collection` is the contract page of the module (STD-16). The
[library shape](library.md) says what a module is.

## What the module covers

A collection's members: building a collection and summarising one. Value
functions where possible, lifted onto connections (STD-37).

| Category | Covers | Example functions |
| --- | --- | --- |
| Building | A collection made from the values a program has | `group_by` |
| Summary of members | One value from a collection's members | `sum`; a mean, the least, the greatest |
| Order | The members in an order | An order |
| Position | A position or key | `arg_max`, `arg_min` |

A window needs no module: a `rolling_window` given to a value function is
the list it holds (FN-12), so `std.collection` serves it.

`group_by` and `sum` have agreed contracts (STD-34). The summary rules for
`mean`, `variance`, `covariance`, `min` and `max` are proposed. The remaining
examples illustrate the module's scope (STD-33, STD-8). A stream's own
aggregate, over every value it has published, is `std.stream`'s (STD-19).

## Rules

- **STDCOLLECTION-1.** Agreed (STD-33). An operation belongs to
  `std.collection` when it is about a collection's members: building a
  collection or summarising one.
- **STDCOLLECTION-2.** Proposed. Value functions first (STD-37): where an
  operation controls no activation, keeps no state between invocations and
  needs no `start` or `stop`, it is a `const fn` or a value candidate where
  possible, and a connection reaches it by lifting (FN-6). A temporal body is
  for what is of the stream itself (STD-19). `group_by` keeps state between
  invocations, so it is a temporal function.
- **STDCOLLECTION-3.** Proposed. `std.collection` adds no tolerance,
  rounding or fallback to a call (STD-21). `group_by` and `sum` declare no
  failure code: a failure is the language's or core's.

### group_by

```hgl
fn group_by<K, V>(value: atomic<V>, key: atomic<K>) -> dict<K, atomic<V>>
```

- **STDCOLLECTION-4.** Agreed (STD-34). `group_by` is a function: one body
  serves every `K` and `V` (STD-17). It is HGL over core's `delta_value` and a
  dictionary's delta.
- **STDCOLLECTION-5.** Agreed (STD-34). It gives a dictionary that holds,
  under each key, the last value written under it. It removes no entry.
  It keeps the latest value for each key, unlike pandas, whose `groupby`
  gives all the rows of a group (owner, 2026-12-22,
  [hgl_std#1](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1)).
- **STDCOLLECTION-6.** Agreed (STD-34). It writes at each tick of `value`
  while `key` is valid: the entry under the key `key` then holds. A tick of
  `key` alone writes nothing, and a value that ticks while `key` is not valid
  is dropped.
- **STDCOLLECTION-7.** Proposed. `value` and `key` are each taken whole,
  as an `atomic` (TYPE-16): no key is read part published, and a collection, a
  tuple or a struct is given as an `atomic`. A published null of an
  `atomic<W?>` is the value written. The key used is the one `key` holds at
  the tick of `value`, whatever `key` did since the tick before.
- **STDCOLLECTION-8.** Proposed. A dropped value is not kept. A later tick
  of `key` writes nothing, so the entry waits for the next tick of `value`.
- **STDCOLLECTION-9.** Proposed. A write sets the one entry and leaves
  every other as it was. The result is not valid before the first write, and
  after it holds every key written, none removed.
- **STDCOLLECTION-10.** Proposed. Whether a write is a tick is the
  language's and core's (TIME-7, END-5). `group_by` adds nothing to it, and no
  guard (STD-21).

Illustration, not executed. `_` is a cycle where the input does not tick:

```hgl
assert eval group_by(
    value: [9, 1, 2, 3, _, 5],
    key: [_, "a", "b", _, "a", _],
) == [
    _,
    {"a": 1},
    {"a": 1, "b": 2},
    {"a": 1, "b": 3},
    _,
    {"a": 5, "b": 3},
]
```

Cycle 1: the key is not valid, so 9 is dropped. Cycle 4: `key` holds `"b"`,
so 3 replaces 2. Cycle 5: `key` alone ticks and nothing is written. Cycle 6:
`key` holds `"a"`, so 5 replaces 1; `"b"` is not removed.

### sum

```hgl
operator sum<C, V>(items: C) -> V
```

- **STDCOLLECTION-11.** Agreed (STD-34). `sum` is an operator: its
  candidates differ by collection, and a program adds one for a type of its
  own (STD-17, GEN-4). It is HGL over core's `for` and `+`.
- **STDCOLLECTION-12.** Agreed (STD-34). It gives the sum of a list's
  members or of a dictionary's values; of none, zero.
- **STDCOLLECTION-13.** Agreed (STD-34). As a connection, it writes at each
  tick of its collection the lift is given (FN-6).
- **STDCOLLECTION-14.** Proposed. The candidates are value candidates, each a `const fn`
  (STD-37), for `list<V>`, `list<V, N>` and `dict<K, V>`, with `V` an `i64` or an `f64`. A fixed
  list has candidates of its own, so that a list written of connections, `[a, b]`, is a fixed
  list and is given to the lift as one (STDCOLLECTION-18), as it is for `mean`
  (STDCOLLECTION-21). A value function reads the sum of the members the collection holds.
- **STDCOLLECTION-15.** Proposed. A set has no candidate yet, and no set
  holds an `f64` (TYPE-1). A call that gives a set rejects.
- **STDCOLLECTION-16.** Proposed. Every member is added from zero, the zero
  of `V`: `0` for an `i64`, `0.0` for an `f64`. A list's members are added in
  its order, and a dictionary's values in the order it gives, which the
  language does not fix (CTRL-12). The last digits of an `f64` sum of a
  dictionary may so differ between implementations. An empty collection gives
  zero.
- **STDCOLLECTION-17.** Proposed. Except for `f64` (STDCOLLECTION-40), the sum is `+`'s and nothing else's: `sum`
  adds no guard against overflow or NaN (STD-21), and a failure of `+` fails
  the node.
- **STDCOLLECTION-18.** Proposed. On a connection `sum` is the lift of its
  candidates and nothing else (STD-19, FN-6). The lift is given a collection
  where the table says, and adds what it says:

  | Collection | The lift is given it | What is added |
  | --- | --- | --- |
  | `list<V>` | Where it is `valid` (FN-12) | Every position. One that holds no value is NaN for an `f64`, and so is the sum; for an `i64` the read fails the node (`value.unset_read`, TIME-1) |
  | `list<V, N>`, `[a, b]` among them | Where it is `all_valid` (FN-12) | Every position |
  | `dict<K, V>` | Where it is `valid` (FN-12) | The value of each entry that has one (TIME-1) |

- **STDCOLLECTION-19.** Proposed. On a connection `sum` is evaluated at each
  tick of its collection, and writes the sum, an equal one included. A
  collection that is not given to the lift at a tick writes nothing at it.
- **STDCOLLECTION-20.** Proposed. A growing `list<i64>` that holds 1 and 3
  with a gap between them so fails at its tick (STDCOLLECTION-18), and gives
  no 4. A caller that wants the members that are valid added as each changes
  writes core's `reduce(add_, items, 0)`, which is another operation (RED-2).

Illustration in a test, not executed. Each `eval` calls a function
that wraps the operator (TST-5).

```hgl
fn list_total(items: list<i64>) -> i64 => sum(items)
fn price_total(items: dict<str, f64>) -> f64 => sum(items)

assert eval list_total(items: [[1, 2], [2, 1], _, [1, 2, 3]]) == [3, 3, _, 6]
assert eval price_total(items: [{"a": 1.5, "b": 2.0}, {"a": 1.5, "b": 2.0, "c": 1.0}])
    == [3.5, 4.5]
```

In the first, the second write equals the first and is still a write. A
program adds a candidate for a type of its own as the [library shape](library.md) shows.

### mean, variance, covariance, min and max

`operator mean<C, V>(values: C) -> V`, `operator variance<C, V>{ddof: i64 = 1}(values: C) -> V`,
`operator covariance<C, V>{ddof: i64 = 1}(left: C, right: C) -> V`,
`operator min<C, V>(values: C) -> V`, `operator max<C, V>(values: C) -> V`

- **STDCOLLECTION-21.** Proposed. `mean`, `variance`, `min` and `max` have a candidate for a
  `list<f64>`, for a `list<f64, N>` and for a `dict<K, f64>`, whose values they take; `covariance`
  has one, for two `list<f64>`. Each gives an `f64`. On a connection each is the lift of its
  candidates, as `sum` is (STD-19, STD-37): a `list<f64>` is given where it is `valid`, and a
  position with no value reads NaN; a `list<f64, N>`, `[a, b]` among them, where it is `all_valid`;
  a `dict<K, f64>` where it is `valid`, with the entries that have a value; a `rolling_window` once
  it holds its least number of values, as the list of what it holds, oldest first (FN-12).
- **STDCOLLECTION-22.** Proposed. `mean` is the sum of the members over their number. Of no member
  it is NaN. Of members all equal to v it is exactly v. A NaN member makes it NaN, and infinite
  members give what IEEE addition of the members gives. Of finite members it is the exact quotient
  rounded once, a tie to even, whatever their order: the mean of 0.0 and 5e-324 is 0.0.
- **STDCOLLECTION-23.** Proposed. `variance` is the sum of the squared distances of the members
  from their mean, over their number less `ddof`: 1 where it is not given, the sample variance, and
  0 for the population's. An empty collection, a divisor of zero or less, or a NaN or infinite
  member gives NaN. Otherwise it is never negative and is exactly 0.0 if all members are equal.
- **STDCOLLECTION-24.** Proposed. `covariance` is the sum, over the positions, of the product of
  the two members' distances from their own list's mean, over the number of positions less `ddof`.
  Check lengths first: lists of different lengths fail with `std.collection.length`. For equal
  lengths, the result is NaN if the lists are empty, the divisor is zero or less, or either list
  has a NaN or infinite member. It pairs by position: a program that gives it two windows reads
  both streams at the ticks of one clock first.
- **STDCOLLECTION-25.** Proposed. `min` and `max` give the least and the greatest member. Of no
  member of an `f64` collection each is NaN, and a NaN member makes each NaN. An infinity is a member as any other.
- **STDCOLLECTION-26.** Proposed. Handle empty input and non-finite members under
  STDCOLLECTION-22 through STDCOLLECTION-24 before subtracting the first member. For `mean`,
  a NaN or a mixture of positive and negative infinity gives NaN. Infinities of just one sign
  give that infinity. For finite members, hold the sum exactly
  ([`with_term`](math.md#with_term)) and round once, at the division by the count.
  For the variance correction, square the sum of the distances. For the covariance
  correction, multiply the two sums of distances. Divide each correction by the member count
  and subtract it from the corresponding numerator (Chan, Golub and LeVeque, 1983).
  Evaluate these formulas in a numerically stable way (STD-40), using equivalent
  forms as needed to limit cancellation and avoid intermediate overflow through the
  final division. The mean of `-1e308` and `1e308` is 0.0, the mean of
  `1e16`, `1.0` and `-1e16` is about one third, and the population variance of
  `-1e154` and `1e154` is about `1e308`. Centering reduces loss of precision from
  a common offset when the input values retain their differences. The sample variance of
  `1e9 + 4`, `1e9 + 7`, `1e9 + 13`, `1e9 + 16` is exactly 30.0.

### standard_deviation and correlation

Both operations are specified below and remain undeclared.

`operator standard_deviation<C, V>{ddof: i64 = 1}(values: C) -> V`,
`operator correlation<C, V>(left: C, right: C) -> V`

- **STDCOLLECTION-27.** Proposed. `standard_deviation` is the root, zero or above, of the
  `variance` of the same members with the same `ddof` (STDCOLLECTION-23):
  `sqrt(sum((x - m)^2) / (n - ddof))`, with `m` the mean of the members and `n` their number. It
  has the candidates of `variance` and is lifted as `variance` is (STDCOLLECTION-21). An empty
  collection, a divisor of zero or less, or a NaN or infinite member gives NaN. Otherwise the
  result is exactly 0.0 if all members are equal.
- **STDCOLLECTION-28.** Proposed. Compute the root stably over the full finite input range
  (STD-40), including when the variance is too large or too small for an `f64` and the root is
  representable. Power-of-two rescaling is exact when the scaled value is representable. For
  mixed magnitudes, account for contributions lost to rounding during rescaling when they
  affect the result. With `ddof` 0 in both examples, the root of the variance of `-1e200` and
  `1e200` is `1e200`, and that of `1e-200` and `3e-200` is `1e-200`. A root too large for an
  `f64` is infinity.
- **STDCOLLECTION-29.** Proposed. `correlation` is Pearson's: the sum, over the positions, of the
  products of the two members' distances from their own list's mean, over the root of the product
  of the two sums of squared distances:
  `sum((x - mx) * (y - my)) / sqrt(sum((x - mx)^2) * sum((y - my)^2))`. It has one candidate, for
  two `list<f64>`, gives an `f64`, is lifted as `covariance` is and pairs by position as it does
  (STDCOLLECTION-21, STDCOLLECTION-24). It has no `ddof`: a divisor would cancel. Check lengths
  first: lists of different lengths fail with `std.collection.length`. For equal lengths the
  result is NaN where the lists hold fewer than two positions, where either has a NaN or infinite
  member, and where the members of either are all equal: a list with no spread varies with
  nothing.
- **STDCOLLECTION-30.** Proposed. Where defined by STDCOLLECTION-29, a correlation lies within
  -1 and 1, the ends included, and that of a list with itself is exactly 1.0. It is computed
  from the distances of each list, each divided by the widest of that list, with the correction
  of STDCOLLECTION-26, so that the size of the members does not matter (STD-40): that of
  `1e200`, `2e200`, `4e200` with `3e-200`, `5e-200`, `4e-200` is that of 1, 2, 4 with 3, 5, 4,
  about 0.327, where neither variance is an `f64`.

### rank

`operator rank<C, R>(values: C) -> R`

- **STDCOLLECTION-31.** Proposed. `rank` gives each member its place in the ascending order of the
  members: the number of members less than it, plus half the number equal to it, itself among
  them, plus one half. A unique least member has rank 1 and a unique greatest member has rank n.
  Equal members share the mean of the places they cover, and the ranks of n members add up to
  `n * (n + 1) / 2` whatever the ties. Equal members cannot be told apart, so they get one rank,
  and the mean is the one that keeps that sum, on which the statistics of ranks rest (STD-40):
  Spearman's correlation is `correlation(rank(a), rank(b))`. It has a candidate for a `list<f64>`,
  which gives a `list<f64>` with each rank at its member's position; for a `list<f64, N>`, which
  gives a `list<f64, N>`; and for a `dict<K, f64>`, which gives a `dict<K, f64>` with each rank
  under its member's key. On a connection it is the lift of its candidates, given its collection
  as STDCOLLECTION-21 says. No member gives an empty result. An infinity is a member as any other.
- **STDCOLLECTION-32.** Proposed. A NaN has no place in an order. Where a member is a NaN, every
  rank is NaN: nothing is skipped (STD-21).

### quantile

`operator quantile<C, V, const median_unbiased: bool = true>{q: f64}(values: C) -> V`

- **STDCOLLECTION-33.** Proposed. `quantile` estimates, from the members, the value below which
  the share `q` of the distribution they are drawn from lies. With the n members in ascending
  order and numbered from 1, it is the value at the place `(n + 1/3) * q + 1/3`, on the straight
  line between the two members whose numbers enclose that place; at or before place 1 it is the
  least member, and at or after place n the greatest. Of the usual definitions this is the one
  whose result is, for any distribution, closest to having the true quantile as its median
  (Hyndman and Fan, 1996, definition 8), which is why it is taken (STD-40). A `q` of 0.5 gives the
  median, the middle member or half way between the two middle ones, on which the usual
  definitions agree. `quantile{q: 0.05}` of the
  numbers 1 to 20 is 1.35. `quantile` has the candidates of `mean`, gives an `f64` and is lifted as `mean` is
  (STDCOLLECTION-21).
- **STDCOLLECTION-34.** Proposed. Of no member it is NaN, and a NaN member makes it NaN (STD-21).
  An infinity is a member as any other: between a finite member and an infinite one the result is
  that infinity, and between the two infinities NaN. A result never lies outside the two members
  it lies between, and equal neighbours give their value exactly. Between finite members the
  interpolation between them at the place is exact and rounded once, a tie to even. The place
  of STDCOLLECTION-33 is exact too. That of STDCOLLECTION-36 is rounded first.
- **STDCOLLECTION-35.** Proposed. `q` is a setting with no default: `quantile{q: 0.95}(values)`.
  A `q` outside 0 to 1, a NaN among them, fails the call with `std.collection.quantile_range`,
  before the members are read. On a connection `q` is fixed when the graph is built (EXPR-14),
  and the failure comes where the lift is first given its collection.
- **STDCOLLECTION-36.** Proposed. `{median_unbiased: false}` is for compatibility, where a program
  has to give the figures of NumPy: its default, and that of pandas, is another definition
  (Hyndman and Fan's 7), the place `1 + (n - 1) * q`. As NumPy 2.6.0 does, it rounds the
  product `(n - 1) * q` to an `f64` before interpolating: of -1, 0, 1 and 2 a `q` of 0.3333333333333333
  gives 0.0. Many trading strategies are built on these
  libraries. That definition draws the tails toward the middle, most in small samples: of the
  numbers 1 to 20 a `q` of 0.05 gives 1.9500000000000002 with it, the
  `f64` after 1.95. New programs keep the default. The ends and
  the median are the same under both, and STDCOLLECTION-34 and 35 hold for both.

### Order and position

```hgl
operator sort<C>{descending: bool = false}(values: C) -> C
operator arg_max<C, P>(values: C) -> P
operator arg_min<C, P>(values: C) -> P
```

- **STDCOLLECTION-37.** Proposed. For `list<T>`, `list<T, N>` and the
  values of `dict<K, T>`, accept any T with `<=>` (STD-43). This extends
  `min`, `max` and `rank` too. Require `compare_(T, T) -> CmpResult`
  on generic candidates. Ranks remain `f64` in the input shape
  (STDCOLLECTION-31), using n working positions (compare R `rank`).
  For `min` and `max` keep their `f64` results (STDCOLLECTION-25).
  For other T give `T?`, null on empty input, otherwise the first extremum.
  Keep one best value during each scan (SQL MIN and MAX).
  No implicit ordering of nulls or errors. Use STDCOLLECTION-21's lift and
  window view, with core's unset reads for T. Read once per admitted cycle,
  including simultaneous changes. Hold nothing across calls or at stop.
- **STDCOLLECTION-38.** Proposed. `sort` returns a list of the same shape,
  ascending unless `descending`. Preserve input order within ties and place
  all NaNs last in either direction. An empty list stays empty. Reject a
  dictionary. Allow n values of working storage. Compare Python `sorted`.
- **STDCOLLECTION-39.** Proposed. `arg_max` and `arg_min` give the place
  of the greatest and least value respectively, or of the first NaN for
  either. P is `i64?` (zero-based list position) or `K?` (dictionary key).
  Empty gives null. Take the first tie in traversal order, unspecified
  among tied keys (CTRL-12). Keep one best pair during the scan.
  Compare C++ `max_element` and `min_element`, which return iterators.

```hgl
const fn places(xs: list<i64>) -> list<f64> => rank(xs)
const fn falling(xs: list<i64>) -> list<i64> => sort{descending: true}(xs)
const fn winner(xs: dict<str, f64>) -> str? => arg_max(xs)
const fn lowest(xs: list<f64>) -> i64? => arg_min(xs)
const fn bounds(xs: list<i64>) -> tuple<i64?, i64?> => (min(xs), max(xs))
```

Test each supported shape empty and singleton, signed zero ties, infinities, multiple
NaNs, both directions, a window after eviction and a struct with only
`<=>` on one field. Check stability by a second field. Accept any tied
dictionary key. Reject a type without comparison.

### Accuracy of sums

- **STDCOLLECTION-40.** Proposed. Compensate the `f64` sum in traversal
  order, also at every prefix of [cumulative_sum](stream.md). Keep a
  fixed number of scalars. For n finite terms with no overflow, let S be
  their exact sum, A the sum of their absolute values and u = 2⁻⁵³.
  Require absolute error at most `(2u + 4(nu)²) A` for `nu <= 1/2`,
  including cancellation. Require zero for empty input. An infinite
  running total stays infinite until an opposite infinity or NaN makes
  it NaN. Never form a correction by subtracting infinities. NaN persists.
  Report changed low digits in release notes (STD-27).

```hgl
const fn total(xs: list<f64>) -> f64 => sum(xs)
```

Test `[1e16, 1.0, -1e16]` giving 1.0, its reverse, repeated tiny terms,
overflow, both infinity signs and STD-60 against exact sums. Check the
bound for each dictionary traversal. Compare Python `math.fsum` by purpose.

## Core boundary

`std.collection` uses core's deltas, arithmetic, comparisons and collection
operations. Its statistics also use [`std.math`'s `product_error`](math.md#product_error) and
[`with_term`](math.md#with_term).
These operations need no native (STD-2).
