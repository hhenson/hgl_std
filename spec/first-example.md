# First example: a desk

## Status

- **Agreed (owner, 2026-12-11):** the desk is the first practical example: the
  first sentence of STD-35. Answer A on [hgl_std#1](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1).
- **Agreed (owner, 2026-12-11, replacing the ruling of 2026-11-27):** the
  desk's operations are declared once four compiler changes have landed:
  sources written as `while` with no condition on the hgraph target
  ([hgl-compiler#1563](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl-compiler/issues/1563)), `expect` lines checked
  where declared and as guards when the program runs
  ([hgl-compiler#1331](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl-compiler/issues/1331),
  [hgl-compiler#1332](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl-compiler/issues/1332)), and a module's `errors`
  block ([hgl-compiler#1301](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl-compiler/issues/1301)). `map` and `reduce`
  on the C++ target are no longer a prerequisite. Recorded on
  [hgl_std#1](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-55436).
- **Proposed:** the rest of STD-35, and STD-36.

The [first modules](modules.md) are declared for this example.

A desk nets its fills into positions by instrument, values each position at
its price, and reports the total each period. It runs in simulation, with
no real-time adaptor (STD-10).

## Rules

- **STD-35.** The first practical example is the desk below: the owner's
  answer A. Proposed: It is kept in `examples/desk/` as a program that
  names the library as a build does, and its tests run with the library's
  (STD-31).
- **STD-36.** Proposed: Its six operations are the library's first exports
  (STD-33), declared together. None is declared before
  [hgl-compiler#1563](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl-compiler/issues/1563),
  [hgl-compiler#1331](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl-compiler/issues/1331),
  [hgl-compiler#1332](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl-compiler/issues/1332) and
  [hgl-compiler#1301](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl-compiler/issues/1301) have landed: owner ruling,
  2026-12-11, recorded in [hgl_std#1](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1#issuecomment-55436).

## The program

Proposed illustration, complete module and application. Conformance is
planned; no execution is claimed.

```hgl
/** A desk's positions and exposure, kept current from fills and prices. */
module examples.desk

use std.collection::{keyed, sum}
use std.source::{every, paced}
use std.stream::{running_sum, sample}

/** One fill: a signed quantity of an instrument, positive bought and negative sold. */
export struct Fill {
    instrument: str
    quantity: i64
}

/** The net position in each instrument filled. */
export fn positions(fill: atomic<Fill>) -> dict<str, i64> =>
    map(running_sum<i64>, keyed(fill.instrument, fill.quantity))

/** The value of a position at a price. */
const fn exposure(position: i64, price: f64) -> f64 => position * price

/** The exposure in each instrument that has both a position and a price. */
export fn exposures(fill: atomic<Fill>, prices: dict<str, f64>) -> dict<str, f64> =>
    map(exposure, positions(fill), prices)

/** The desk's exposure over every instrument. */
export fn total_exposure(fill: atomic<Fill>, prices: dict<str, f64>) -> f64 =>
    sum(exposures(fill, prices))

/** The desk's exposure over fills and prices replayed `feed` apart, reported each `report`. */
export fn desk(
    const fills: list<Fill>, const prices: list<delta<dict<str, f64>>>,
    const feed: duration = 1s, const report: duration = 2s,
) -> f64 =>
    sample(
        every(report),
        total_exposure(
            paced<atomic<Fill>>(fills, feed), paced<dict<str, f64>>(prices, feed),
        ),
    )

test a_position_nets_its_fills {
    assert eval positions(fill: [
        Fill(instrument: "AAPL", quantity: 100),
        Fill(instrument: "MSFT", quantity: 50),
        Fill(instrument: "AAPL", quantity: -40),
    ]) == [
        ["AAPL": 100],
        ["AAPL": 100, "MSFT": 50],
        ["AAPL": 60, "MSFT": 50],
    ]
}

test the_total_follows_fills_and_prices {
    assert eval total_exposure(
        fill: [Fill(instrument: "AAPL", quantity: 100), Fill(instrument: "MSFT", quantity: 50), _],
        prices: [["AAPL": 10.0], _, ["AAPL": 10.0, "MSFT": 20.5]],
    ) == [1000.0, _, 2025.0]
}
```

```hgl
application examples.desk.backtest

use examples.desk::{Fill, desk}

inject run_config{length: 6s}

eval desk(
    fills: [Fill(instrument: "AAPL", quantity: 100), Fill(instrument: "MSFT", quantity: 50)],
    prices: [
        delta<dict<str, f64>>(updated: ["AAPL": 10.0]),
        delta<dict<str, f64>>(updated: ["MSFT": 20.5]),
    ],
)
```

## What it needs

| Line | From the library | From core and the language |
| --- | --- | --- |
| `positions` | `keyed`: each fill's quantity under its instrument. `running_sum`: one position's net | `map`: a child for each instrument (MAP-7) |
| `exposures` | Nothing | `map` over two dictionaries joined by key (MAP-5); `exposure` lifted (FN-6) |
| `total_exposure` | `sum`: the values of a dictionary that changes | Its value candidate lifted over the dictionary (FN-6, FN-12) |
| `desk` | `paced`: the two feeds. `every` and `sample`: the report | The run's time |

The program writes what is of its subject, `Fill`, `exposure` and the
periods of its feeds and its report (STD-9), and imports the rest by name
(STD-13). `keyed` and `running_sum` take each quantity whole, an `i64`. `running_sum<i64>` writes its generic
argument: it is given to `map` as a function, and resolving one given bare
there is a proposed rule of core (MAP-2). In the second test the price of
`MSFT` arrives a cycle after its fill: the total is silent in between, and
then holds both exposures.

## Core boundary

The example uses core's `map`, `add_`, the endpoint operations and the
run's clock, through the library and directly. It needs no native
beyond core's.
