# First example: a desk

## Status

- **Agreed (owner, 2026-12-11):** STD-35 and STD-36. The desk is the first
  practical example. Answer A on [hgl_std#1](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1).
- **Agreed (owner, 2026-12-11):** when each operation is declared, STD-36.
  `map` and `reduce` on the C++ target are no prerequisite.

The [first modules](modules.md) are declared for this example.

A desk nets its fills into positions by instrument, values each position at
its price, and reports the total each period. It runs in simulation, with
no real-time adaptor.

## Rules

- **STD-35.** The first practical example is the desk below: the owner's
  answer A. The agreed plan is to keep it in `examples/desk/` as a program
  that names the library as a build does and to run its tests with the
  library's (STD-31).
- **STD-36.** Its six operations are the library's first exports
  (STD-34). `cumulative_sum`, `sample`, `group_by` and `sum` are declared as soon
  as their HGL and tests are ready (STD-32). `paced` and `every` are declared
  once [hgl-compiler#1563](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl-compiler/issues/1563) (a source's `while`),
  [hgl-compiler#1331](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl-compiler/issues/1331) and
  [hgl-compiler#1332](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl-compiler/issues/1332) (`expect`) and
  [hgl-compiler#1301](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl-compiler/issues/1301) (a module's `errors`)
  have landed. Owner rulings, 2026-12-11, recorded in
  [hgl_std#1](https://hg-linux192.tail30a992.ts.net/forge/hhenson/hgl_std/issues/1).

## The program

The module and application below are an inline illustration. The checkout
has no `examples/desk/` program or accompanying test run.

```hgl
/** A desk's positions and exposure, kept current from fills and prices. */
module examples.desk

use std.collection::{group_by, sum}
use std.source::{every, paced}
use std.stream::{cumulative_sum, sample}

/** One fill: a signed quantity of an instrument, positive bought and negative sold. */
export struct Fill {
    instrument: str
    quantity: i64
}

/** The net position in each instrument filled. */
export fn positions(fill: atomic<Fill>) -> dict<str, i64> =>
    map(cumulative_sum<i64>, group_by(fill.quantity, fill.instrument))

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
        {"AAPL": 100},
        {"AAPL": 100, "MSFT": 50},
        {"AAPL": 60, "MSFT": 50},
    ]
}

test the_total_follows_fills_and_prices {
    assert eval total_exposure(
        fill: [Fill(instrument: "AAPL", quantity: 100), Fill(instrument: "MSFT", quantity: 50), _],
        prices: [{"AAPL": 10.0}, _, {"AAPL": 10.0, "MSFT": 20.5}],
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
        delta<dict<str, f64>>(updated: {"AAPL": 10.0}),
        delta<dict<str, f64>>(updated: {"MSFT": 20.5}),
    ],
)
```

## What it needs

| Line | From the library | From core and the language |
| --- | --- | --- |
| `positions` | `group_by`: each fill's quantity under its instrument. `cumulative_sum`: one position's net | `map`: a child for each instrument (MAP-7) |
| `exposures` | Nothing | `map` over two dictionaries joined by key (MAP-5); `exposure` lifted (FN-6) |
| `total_exposure` | `sum`: the values of a dictionary that changes | Its value candidate lifted over the dictionary (FN-6, FN-12) |
| `desk` | `paced`: the two feeds. `every` and `sample`: the report | The run's time |

The program writes what is of its subject, `Fill`, `exposure` and the
periods of its feeds and its report (STD-9), and imports the rest by name
(STD-13). `group_by` and `cumulative_sum` take each quantity whole, an `i64`. `cumulative_sum<i64>` writes its generic
argument: it is given to `map` as a function, and resolving one given bare
there is a proposed rule of core (MAP-2). In the second test the price of
`MSFT` arrives a cycle after its fill: the total is silent in between, and
then holds both exposures.

## Core boundary

The example uses core's `map`, `add_`, the endpoint operations and the
run's clock, through the library and directly. It needs no native
beyond core's.
