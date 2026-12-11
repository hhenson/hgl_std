# Standard-library foundation

Date: 2026-11-01. Status: agreed boundary; module inventory remains open.

## Agreed

- **STD-1.** The standard library adds optional behavior above the mandatory core.
- **STD-2.** By default hgl_std requires no native: it is HGL written over the
  language and core only. Core holds every native declaration, so an operation
  that needs a native is a core operation. A std native is allowed only as an
  owner-agreed exception, proposed with its reason.
- **STD-3.** Additional candidates preserve a core operator's identity and
  applicable contract. Library membership grants no selection priority.
- **STD-4.** Use specifications, explanations as needed, and HGL/native code
  with ordinary implementation tests. Keep documentation and discussions terse.
- **STD-5.** Runtime conformance expectations belong to core. Library-specific
  contracts and tests belong here. The repository stands independently of any
  historical source or experiment record.
- **STD-6.** Track open questions and pending decisions in issues, outside
  specification and explanation documents.
