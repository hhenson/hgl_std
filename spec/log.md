# std.log

Proposed addition to [STD-33](modules.md). HGL over text concatenation,
with no native dependency.

- **STDLOG-1.** Proposed. `const fn log_line(message: str) -> str` formats
  a diagnostic for a line consumer. Append one LF to the message verbatim.
  An empty message gives one LF. Preserve existing line breaks, including
  a trailing LF. The caller chooses the destination. Compare the terminator
  of Python’s `logging.StreamHandler`.
- **STDLOG-2.** Proposed. Hold nothing. Lift on each valid message tick,
  including repeats, once per cycle. No output before validity or at stop.
  Null, NaN and error values require explicit formatting by the caller.

```hgl
const fn ready_line() -> str => log_line("ready")
```

Test `"ready\n"`, empty text, Unicode, embedded and trailing CRLF,
silent cycles, equal ticks and the exclusive run end.
