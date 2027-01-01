# std.stream

Status: STDSTREAM-1 to STDSTREAM-44. Rules marked **agreed** restate the
[module table](modules.md) (STD-33) and its operations table (STD-34), owner,
2026-12-11. The other rules are **proposed**. The accuracy limit in STDSTREAM-26 is the
operator's decision of 2027-01-01.

The module declares eleven exports. The [root](../hgl/std/stream.hgl)
declares the two agreed operations, `cumulative_sum` and `sample`.
[History](../hgl/std/stream/history.hgl) declares `lag`, `dedup`, `cumulative_max`,
`cumulative_min` and `hysteresis`. The remaining parts declare
[`batch`](../hgl/std/stream/batch.hgl), [`delay`](../hgl/std/stream/delay.hgl),
[`ewm_mean` and `ewm_variance`](../hgl/std/stream/ewm.hgl).
The eight [routing and timing](#routing-and-timing) additions are proposed
and undeclared. Examples are not executed.

`std.stream` is the contract page of the module (STD-16). The
[library shape](library.md) says what a module is.

## What the module covers

Streams over time: what a stream has published so far, and when a value is
passed on, from one stream or several. Each operation keeps state or
controls activation, so each is a temporal function or operator.

| Category | Covers | Example functions |
| --- | --- | --- |
| Aggregate of a stream's ticks | A result built from the values published so far, or from the ticks themselves | `cumulative_sum`; a count of ticks; running statistics: a mean, a least, a greatest |
| History of one stream | A value an earlier tick published, or whether a tick repeats the one before | A lag, dropping repeats |
| Timing of one stream | A value passed on at another time | A delay |
| Activation | Which tick passes a value on | `sample`, a gate |
| Several streams | One result from the ticks of more than one stream | A merge, a fallback |

`cumulative_sum` and `sample` have agreed contracts (STD-34). The rules for
`lag`, `dedup`, `cumulative_max`, `cumulative_min` and `hysteresis` are proposed.

## Rules

- **STDSTREAM-1.** Agreed (STD-33). An operation belongs to `std.stream` when
  it is about the ticks, time or history of one stream or of several: what
  they have published, or which tick passes a value on. A merge and a
  fallback are of several.
- **STDSTREAM-2.** Proposed. A `const fn` that a stream reaches by lifting is
  preferred where possible (STD-37, STD-19, FN-6). An operation that controls
  no activation, keeps no state between invocations and needs no `start` or
  `stop` is a candidate for one, in the module of its subject. Both
  contracts here are temporal: `cumulative_sum` keeps state, and `sample`
  controls activation.
- **STDSTREAM-3.** Proposed. `std.stream` adds no tolerance, rounding or
  fallback to a call (STD-21). `cumulative_sum` and `sample` declare no failure
  code: a failure is the language's or core's.

### cumulative_sum

```hgl
fn cumulative_sum<T>(value: atomic<T>) -> atomic<T> requires add_(T, T) -> T
```

- **STDSTREAM-4.** Agreed (STD-34). `cumulative_sum` is a function: one body
  serves every `T` that has `add_(T, T) -> T` (STD-17). It is HGL over core's
  `state` and `+`. STDSTREAM-34 proposes replacing this single body.
- **STDSTREAM-5.** Agreed (STD-34). It gives the sum of the values `value`
  has published, and writes at each tick of `value`.
- **STDSTREAM-6.** Proposed. The first value `value` publishes is the
  sum: the only requirement on `T` is `add_(T, T) -> T`, and the first
  publication seeds the sum. Before that tick `cumulative_sum` has written nothing and its
  result is not valid. Except for `f64` (STDSTREAM-34), each later write is `add_(prior_sum, current_value)`,
  in that order.
- **STDSTREAM-7.** Proposed. Every tick of `value` is a write, one that
  leaves the sum equal included (`cumulative_sum` of `0` after `5` writes `5`).
  A tick is whole: `value` is an `atomic<T>`, so a collection, a tuple or a
  struct is added as one value, and a published null of an `atomic<W?>` is
  that value (TYPE-16).
- **STDSTREAM-8.** Proposed. Except for `f64` (STDSTREAM-34), the sum is `add_`'s and nothing else's:
  `cumulative_sum` adds no guard against overflow, NaN or a null, and a failure
  of `add_` fails the node (STD-21).

Illustration, not executed:

```hgl
assert eval cumulative_sum(value: [5, 3, _, 0, -2]) == [5, 8, _, 8, 6]
```

`_` is a cycle where `value` does not tick and nothing is written. The
third value leaves the sum at 8 and is still a write.

### sample

```hgl
operator sample<T>(trigger: signal, value: T) -> T
```

- **STDSTREAM-9.** Agreed (STD-34). `sample` is an operator: its candidates
  are by kind, and differ by what a whole read needs (STD-17, STD-34). It is HGL over core's
  `modified`, `valid` and `all_valid`.
- **STDSTREAM-10.** Agreed (STD-34). It gives the value `value` holds, read
  whole, and writes at each tick of `trigger` at which `value` is read
  whole. A tick of `value` alone writes nothing. What it writes is the whole,
  never only the delta `value` received in that cycle: where `value` changed
  in part, or did not tick, the whole is still written.
- **STDSTREAM-11.** Proposed. A value is read whole where it is admitted
  (TIME-1). `sample` has a candidate for each kind below and for no other:

  | Candidate takes | `value` is read where it is |
  | --- | --- |
  | A scalar or an enum | `valid` |
  | An unsized list, `list<V>` | `valid` |
  | A set | `valid` |
  | A dictionary | `valid` |
  | A struct | `all_valid` |
  | A fixed list, `list<V, N>` | `all_valid` |

  Where it is not admitted at a tick of `trigger`, `sample` writes nothing at
  it. A type of no kind above has no candidate until one is added, and a call
  that gives one rejects: a tuple, a window (TYPE-11) and a nullable
  value among them.
- **STDSTREAM-12.** Proposed. `trigger` is a `signal`: only that it ticks is
  used, never what it carries. `value` is held whole, and `sample` has no
  candidate for `T?` or `result<T, error>` yet: a nullable value cannot be
  sampled until one is added (STD-17).
- **STDSTREAM-13.** Proposed. Admitted, a value is read as the language reads
  it, and `sample` adds no guard (STD-21). A `list<V>` with a position that
  holds no value reads NaN there for an `f64`. For an element type with no
  such value, `list<i64>` for one, the read fails the node
  (`value.unset_read`, TIME-1), and nothing is written at that trigger.
- **STDSTREAM-14.** Proposed. Whether a write is a tick is the language's and
  core's (TIME-7, END-5). `sample` adds nothing to it: where the value it
  writes is one that is no tick, a set that holds the members it wrote
  before, an empty list or dictionary given to a valid empty one, the
  trigger's tick leaves it silent.
- **STDSTREAM-15.** Proposed. `sample` writes at a tick of `trigger` where
  `value` is read whole (STDSTREAM-10), whether or not `value` ticks in that
  cycle: a tick of `value` in the same cycle gives the value it then holds.
  A tick of `value` alone writes nothing, and the values `value` takes
  between two ticks of `trigger` are not written.

Illustration, not executed. `trigger` and `value` over seven cycles; `-` is
no tick:

| Cycle | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `trigger` | tick | - | tick | - | tick | tick | tick |
| `value` (`f64`) | - | 1.5 | - | 2.5 | - | - | 3.5 |
| `sample(trigger, value)` | - | - | 1.5 | - | 2.5 | 2.5 | 3.5 |

Cycle 1: `value` is not `valid`, so nothing. Cycles 2 and 4: `value` alone
ticks, so nothing. Cycle 6: the trigger ticks again over a value that has
not, and writes the value held. Cycle 7: both tick, and `sample` writes
the new value.

For a struct `Quote` with two `f64` fields, `bid` and `ask`, `sample` writes at a trigger
only once every field has a value (`all_valid`): with `bid` set and `ask`
not, it is silent.

### lag

`fn lag<T>{const n: i64 = 1}(value: atomic<T>) -> atomic<T>`

- **STDSTREAM-16.** Proposed. `lag` gives, at each tick of `value` from tick `n + 1` on, the value
  that `value` published `n` ticks earlier. Before that it publishes nothing. Every tick counts: one
  whose value equals the one before, and a published null. It holds `n` values.
- **STDSTREAM-17.** Proposed. `n` is fixed when the graph is built and is 1 where it is not given.
  An `n` below one fails there, with `std.stream.lag_count`. So `lag` never gives a value of its own
  tick or a later one.

### dedup

`fn dedup<T>(value: atomic<T>) -> atomic<T> requires eq_(T, T) -> bool`

- **STDSTREAM-18.** Proposed. `dedup` passes on the first value `value` publishes, and then each
  value that is not equal, by `==`, to the last one it passed on. A tick it does not pass on
  publishes nothing. A NaN equals nothing (core's NUM-5), so every NaN is passed on. Two nulls are
  equal.

### cumulative_max and cumulative_min

`fn cumulative_max<T>(value: atomic<T>) -> atomic<T>`,
`fn cumulative_min<T>(value: atomic<T>) -> atomic<T>`, each with
`requires compare_(T, T) -> CmpResult` (STDSTREAM-35).

- **STDSTREAM-19.** Proposed. Each gives, at each tick of `value`, the greatest, or the least, of
  the values `value` has published, a result equal to the one before included, as `cumulative_sum`
  does (STDSTREAM-5). The first tick gives that value itself.
- **STDSTREAM-20.** Proposed. Once `value` publishes a NaN, the result is NaN at every tick from
  then on. Nothing is skipped (STD-21).

### hysteresis

`fn hysteresis<T>(value: T, low: T, high: T) -> bool requires T in {i64, f64}`

- **STDSTREAM-21.** Proposed. `hysteresis` holds a `bool`, false at the start. At each tick of any
  of its three inputs, once all three are valid, it updates the held value and publishes it
  even if it stayed the same. If any input is NaN, it keeps the held value. Otherwise it sets
  it to true where `value >= high`, then to false where `value <= low`. Applying `dedup` passes
  on the first publication and each later change.
- **STDSTREAM-22.** Proposed. Where both comparisons hold (`high <= value <= low`), the result
  is false. Where neither holds, it keeps its previous value. The limits are inputs and may
  change while the program runs.

### ewm_mean and ewm_variance

`fn ewm_mean{const alpha: f64? = null, const span: f64? = null, const half_life: duration? = null}(value: f64) -> f64`

`fn ewm_variance{const alpha: f64? = null, const span: f64? = null, const half_life: duration? = null, const bias: bool = false}(value: f64) -> f64`

- **STDSTREAM-23.** Proposed. `ewm_mean` gives, at each tick of `value`, the weighted mean of every
  value published so far. The newest value has the weight one, and at each tick the weight of every
  earlier value is multiplied by the decay of STDSTREAM-24. The first tick gives that value itself
  when it is in the range of STDSTREAM-26.
  This is the default of pandas and Polars (`adjust=True`), and not the recursion
  `y = (1 - alpha) * y + alpha * x`, which weighs the first value more.
- **STDSTREAM-24.** Proposed. The decay is `1 - alpha`; with `span`, `1 - 2 / (span + 1)`; with
  `half_life`, 0.5 to the power of the time since the tick before divided by `half_life`. With
  `alpha` or `span` time plays no part. With `half_life` only the evaluation time is read, so a run
  in simulation and one in real time over the same ticks give the same result.
- **STDSTREAM-25.** Proposed. `ewm_variance` gives the weighted variance about that mean. With
  `bias: true` it is the weighted sum of the squared distances from the mean over the sum W of the
  weights, and the first tick gives 0.0 for a sample in the range of STDSTREAM-26. With
  `bias: false`, multiply that figure by `W * W / (W * W - V)`,
  V being the sum of the squared weights. With only one positive weight the correction is undefined
  and nothing is published. This happens on the first tick and, with zero decay (`alpha: 1.0` or
  `span: 1.0`), on every tick.
- **STDSTREAM-26.** Proposed. The sample range is the values whose squares are finite in `f64`.
  Equal samples in this range give a mean exactly equal to the sample and a variance of exactly 0.0.
  A sample outside the range, including NaN or either infinity, makes every result published from
  that tick onward NaN (STD-21). The publication rules of STDSTREAM-25 still apply. Within the
  range, the update uses a fixed number of `f64` values per tick (West, 1979) and agrees with the
  weighted sums written out to a relative 1e-12, subject to rounding at the limits of the result
  type. A corrected variance that exceeds the finite result range gives positive infinity.

  Decided by the operator (2027-01-01, hgl_std#213): `ewm_mean` with `half_life` has a limit where values
  cancel, since its weights are irrational and are held to about 30 digits. Let S be the weighted
  sum and A the sum of the absolute weighted values. The relative 1e-12 holds where `|S| >= 1e-17 * A`.
  Below that the error of S is at most `1e-30 * A`, so that of the mean is at most that over the
  sum of the weights. Such a remainder is smaller than the rounding already in `f64` samples.
- **STDSTREAM-27.** Proposed. Exactly one of `alpha`, `span` and `half_life` is given, with
  `0 < alpha <= 1`, finite `span >= 1`, or `half_life > 0s`. Otherwise the call fails when the graph is
  built, with `std.stream.ewm_decay`.

### batch

`fn batch<T>(trigger: signal, value: atomic<T>) -> atomic<list<T>>`

- **STDSTREAM-29.** Proposed. `batch` gives, at each tick of `trigger`, the values `value`
  published since the tick of `trigger` before, or since the start, as a list, oldest first. Every
  tick of `value` counts: one whose value equals the one before, and a published null. A value
  published in the cycle of a tick of `trigger` belongs to the batch that tick begins: a batch
  holds its begin and not its end, as a range does by default (STD-38).
- **STDSTREAM-30.** Proposed. It ticks at every tick of `trigger`, whether `value` is valid or
  not, with an empty list where `value` published nothing. Its result is the list as one value,
  an `atomic<list<T>>`: an empty list written after an empty one is no tick of a `list<T>`
  (TIME-7), and a bar with no trade is a bar. `trigger` is a `signal`: only that it ticks is used.
  It holds every value since the last tick of `trigger`.

### delay

`fn delay<T>{const by: duration}(value: atomic<T>) -> atomic<T>`

- **STDSTREAM-31.** Proposed. `delay` publishes each value of `value` again, `by` after the
  evaluation time of its tick, at a wake of the scheduler (core's CAP-4). Every tick counts: one
  whose value equals the one before, and a published null. The order is kept, and a tick of
  `value` in the cycle in which an earlier one is due changes nothing of that one. It holds the
  values of the last `by`. A value due at or after the end of the run is not published
  (STDSOURCE-8). If the language cannot represent the tick time plus `by`, forming the wake
  time fails according to the language's time arithmetic (STD-21).
- **STDSTREAM-32.** Proposed. `by` is fixed when the graph is built and has no default. A `by` of
  zero or less fails there, with `std.stream.delay_duration`. So `delay` never gives a value in
  the cycle of its tick or before it.

### Functions with state

- **STDSTREAM-28.** Proposed. Each of the functions of this page from STDSTREAM-16 through STDSTREAM-32 keeps a
  fixed number of plain values of state, `lag`, `batch` and `delay` excepted, reads its inputs,
  its settings and the evaluation time alone, and fails only on its settings, except that
  `delay` can also fail when forming a wake time (STDSTREAM-31). `delay` asks the scheduler for
  its wakes.
- **STDSTREAM-33.** Proposed. What a function of this page remembers is the state of its call and
  nothing else. Under core's `map` each key so has its own, and a key that leaves the dictionary
  and enters it again in a later cycle starts with none (core's MAP-7): its next tick is a first
  tick. What `delay` holds for a key that leaves is not published.

### Running statistics

- **STDSTREAM-34.** Proposed change to STDSTREAM-4 and STD-34. Make
  `cumulative_sum` an operator (STD-17). Select the concrete candidate for
  `f64`. For every other T retain the generic body of STDSTREAM-6 and
  STDSTREAM-8 with only the addition requirement.

  ```hgl
  operator cumulative_sum<T>(value: atomic<T>) -> atomic<T>
  impl fn cumulative_sum(value: f64) -> f64
  impl fn cumulative_sum<T>(value: atomic<T>) -> atomic<T> requires add_(T, T) -> T
  ```

  The concrete candidate uses addition and subtraction to compensate
  every prefix under [STDCOLLECTION-40](collection.md). Hold a running total and
  correction across ticks, including a prefix whose rounded output loses the
  correction. Test `[1e16, 1.0, -1e16]` ending at 1.0, gaps and non-finites.
  Test a struct with only `add_` and check both candidates through generic
  callers. Elsewhere this is a running sum (SQL `SUM` over an expanding window).
- **STDSTREAM-35.** Proposed. Both running extrema take any ordered T
  (STD-43), holding one whole value each. Keep the earlier value on ties.
  Test a struct ordered by one field alone, ties, gaps and STDSTREAM-20.
  SQL calls these windowed `MAX` and `MIN`.

### Routing and timing

Proposed declarations and examples. Each example is a graph body expression
with inputs of the indicated parameter types.

| Declaration | Example | Related operation |
| --- | --- | --- |
| `fn gate<T>(open: bool, value: atomic<T>) -> atomic<T>` | `gate(enabled, price)` | Rx filter |
| `fn merge<T>(left: atomic<T>, right: atomic<T>) -> atomic<T>` | `merge(primary, backup)` | Rx merge |
| `fn coalesce<T>(first: atomic<T>, second: atomic<T>) -> atomic<T>` | `coalesce(primary, backup)` | SQL COALESCE, here by validity |
| `fn stale{const after: duration}(value: signal) -> bool` | `stale{after: 2s}(price)` | Rx timeout, here a flag |
| `fn throttle<T>{const period: duration}(value: atomic<T>) -> atomic<T>` | `throttle{period: 1s}(price)` | RxJava throttleLatest |
| `fn timestamp<T>(value: atomic<T>) -> atomic<tuple<datetime, T>>` | `timestamp(price)` | Rx timestamp |
| `fn explode<T>(items: atomic<list<T>>) -> atomic<T>` | `explode(orders)` | Flink flatMap |
| `fn whole<S>(value: S) -> atomic<S> requires S in struct` | `whole(quote)` | HGL whole read |

- **STDSTREAM-36.** Proposed. Test each rule below with silence before
  input, equal ticks and simultaneous changes. Read the cycle's current
  inputs once. A published null, NaN or error counts and passes intact where
  carried. No input means no output except scheduled work. Discard pending
  work on instance exit or at the exclusive run end. Test both boundaries.
  Use evaluation time and scheduler wakes, with the time failure of STDSTREAM-31.
- **STDSTREAM-37.** Proposed. `gate` drops value ticks unless open is valid
  and true. A change of open alone writes nothing. Hold nothing. Test opening
  and closing both with and without a value tick.
- **STDSTREAM-38.** Proposed. `merge` appends each tick, left before right
  on coincidence. Emit the head immediately if idle, then one per microsecond
  while queued. A due head precedes new arrivals. Hold the unbounded backlog
  of arrivals less emissions. Test two simultaneous pairs 1 µs apart producing
  left₁, right₁, left₂, right₂ at successive microseconds in live and replay.
- **STDSTREAM-39.** Proposed. `coalesce` selects the first valid input in
  argument order. Publish on a tick of that input or a switch to a valid
  input, including fallback after invalidation. Drop ticks of the other.
  Hold nothing. Test neither valid, second alone, simultaneous ticks,
  a null first value and loss of the first.
- **STDSTREAM-40.** Proposed. `stale` writes false at each tick, replacing
  its one wake with one `after` later. Write true once there unless a new
  tick coincides, in which case write only false. Test early, exact and late
  renewal. Zero or negative `after` fails with `std.stream.stale_after`.
- **STDSTREAM-41.** Proposed. `throttle` drops all but the latest tick
  waiting within a period. Publish immediately when idle. Each publication
  starts a period. At its end publish the latest pending value, including
  an arrival exactly then, or become idle. Hold one pending value and one
  wake. Test a burst, a boundary replacement and restart after silence.
  Zero or negative `period` fails with `std.stream.throttle_period`.
- **STDSTREAM-42.** Proposed. `timestamp` pairs each tick's evaluation
  time with its whole value, time first. Hold nothing. Test irregular gaps
  and a payload carrying a different time.
- **STDSTREAM-43.** Proposed. `explode` uses STDSTREAM-38's queue and
  spacing, appending a list's members in position order. Hold all waiting
  members, unbounded with input size and rate. Test an empty list (adds
  nothing), a singleton, duplicates and another list during draining.
- **STDSTREAM-44.** Proposed. `whole` drops partial struct ticks until
  `all_valid` and writes one atomic snapshot at every admitted tick.
  Hold nothing. Test staggered fields, two changing together, invalidation
  and recovery. Implementation note: rename the three local `whole` bindings
  in [stream.hgl](../hgl/std/stream.hgl) to avoid shadowing.

Examples for STDSTREAM-34 and STDSTREAM-35:

```hgl
fn running(x: f64) -> f64 => cumulative_sum(x)
fn peak(x: i64) -> i64 => cumulative_max(x)
fn trough(x: i64) -> i64 => cumulative_min(x)
```

## Core boundary

`std.stream` declares no native of its own (STD-2). Half-life decay in
[`ewm_mean` and `ewm_variance`](../hgl/std/stream/ewm.hgl) calls `exp` and
`ln`, so the provider must supply [std.math's natives](math.md#natives)
`exp_f64` and `ln_f64`.
