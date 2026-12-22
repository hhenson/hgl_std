# Runnable standard-library stream examples

These snippets come from the exported declarations' `Examples:` sections
via `hgl doc hgl --format json`. The code runs in its declaration's module;
the snippets are not standalone source files. Run the commands from the
standard-library checkout. In an `eval` trace, `_` means no tick at that step.

Both named examples passed on macOS arm64 with [HGL compiler 2026.12.7](https://github.com/hhenson/hgl-compiler/releases/tag/2026.12.7),
the bundled hgraph 0.9.36 SDK, and the `hgraph` target at the source revision
linked below. That compiler [pins the language specification](https://github.com/hhenson/hgl_spec/tree/7c5f280e607c2fbbecb2f9effcd3a4e34e4bfd44)
and [mandatory core](https://github.com/hhenson/hgl_core/tree/2189c2297f728427444a8583b1fb7f4346d2b801).
These results do not change the status of any rule.

## std.stream.cumulative_sum

Runnable declaration example: `std.stream::cumulative_sum#example-1`.
STDSTREAM-5 is **Agreed** (sum at input ticks); STDSTREAM-6 is **Proposed** (seeding from the first value). See the [stream contract](stream.md#cumulative_sum).

[Source at the tested revision](https://github.com/hhenson/hgl_std/blob/dc845475fd6bcb1f124a3a7575dada338aaea464/hgl/std/stream.hgl#L4-L34).
That revision names the function `running_sum`; only the name has changed since.

```hgl
assert eval cumulative_sum(value: [1, _, 2, 4]) == [1, _, 3, 7]
```

```sh
hgl test hgl tests --target hgraph --test 'std.stream::cumulative_sum#example-1'
```

Expected named result: `passed executable std.stream::cumulative_sum#example-1`.

## std.stream.sample

Runnable declaration example: `std.stream::sample#example-1`.
STDSTREAM-10 is **Agreed** (sample at trigger ticks). The read-admission detail in STDSTREAM-11 is **Proposed**.
STDSTREAM-15 is **Proposed**. Here, `sample` reads `6` when both inputs tick
together and the held value `7` when only `beat` ticks.
See the [stream contract](stream.md#sample).

[Source at the tested revision](https://github.com/hhenson/hgl_std/blob/dc845475fd6bcb1f124a3a7575dada338aaea464/hgl/std/stream.hgl#L45-L86).

```hgl
fn sampled(beat: bool, value: i64) -> i64 => sample(beat, value)

assert eval sampled(beat: [_, true, _, true], value: [5, 6, 7, _]) == [_, 6, _, 7]
```

```sh
hgl test hgl tests --target hgraph --test 'std.stream::sample#example-1'
```

Expected named result: `passed executable std.stream::sample#example-1`.
