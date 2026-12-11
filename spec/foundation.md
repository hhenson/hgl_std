# Standard-library foundation

Date: 2026-11-01. Status: agreed boundary. The [library shape](library.md),
the [modules](modules.md) and the [first example](first-example.md) each
say which of their rules are agreed and which are proposed.

## Agreed

- **STD-1.** The standard library adds optional behavior above the mandatory core.
- **STD-2.** By default hgl_std requires no native: it is HGL written over the
  language and core only. Core holds the basic operations, basic mathematics
  among them, and by default every native declaration. Behavior that is truly
  not core's, advanced mathematics for example, may stand in a module of
  hgl_std with native extensions: an exception, proposed with its reason and
  agreed with the owner case by case.
- **STD-3.** Additional candidates preserve a core operator's identity and
  applicable contract. Library membership grants no selection priority.
- **STD-4.** Use specifications, explanations as needed, and HGL/native code
  with ordinary implementation tests. Keep documentation and discussions terse.
- **STD-5.** Runtime conformance expectations belong to core. Library-specific
  contracts and tests belong here. The repository stands independently of any
  historical source or experiment record.
- **STD-6.** Track open questions and pending decisions in issues, outside
  specification and explanation documents.
- **STD-37.** Value functions first. A `const fn` (FN-1) that temporal code
  reaches by lifting (core's LIFT rules) is the preferred implementation,
  chosen where possible. An operation that controls no activation, keeps no
  state between invocations and needs no `start` or `stop` is a candidate
  for one. A `const fn`
  nests inside other value functions and any code can call it; it has no
  knowledge of the graph. The preference does not apply to graph-style
  temporal operations. Owner, 2026-12-11.

  ```hgl
  const fn midpoint(a: f64, b: f64) -> f64 => (a + b) / 2.0
  ```

  `midpoint(1.0, 3.0)` is `2.0` in any value function. In composition,
  `midpoint(bid, ask)` over two temporal inputs is lifted: once both are
  valid, it publishes when either input does (LIFT-2, LIFT-4). A running total keeps state between invocations, so it
  cannot be a `const fn`.
