# A network for HGL services

**Proposal for #127, pending owner acceptance.** The owner's decisions
are marked **Agreed**. Other rules and API spellings are **proposed**.
All sizes, counts, rates and times are settings. The figures are unmeasured.

## One checkout, local or remote

Checkout follows the price of article 3 and asks once for delivery of a 5
kg parcel. Shop quotes 30 and charges 10. Checkout shows **40** when both
answers are in. It keeps following the price.

```hgl
module examples.checkout

export subscribe price(article: i64) -> i64
export request delivery{timeout: duration = 1s}(weight: i64) -> response<i64, i64>

const fn catalogue(items: set<i64>) -> dict<i64, i64> {
    var amounts: dict<i64, i64> = {:}
    for item in items { amounts[item] = item * 10 }
    return amounts
}
const fn postage(kg: i64) -> result<i64, error> => ok(kg * 2)

export adaptor shop serves price, delivery {
    price = catalogue(price.keys)
    delivery = map(postage, delivery.requests)
}

fn charge(answer: result<i64, error>) -> i64 {
    when { return answer }
}
export fn total() -> i64 {
    let shelf = price(3)
    let freight = delivery(5)
    return shelf + charge(freight.outcome)
}

test local {
    bind shop
    assert eval total() == [_, _, 40]
}
```

**Agreed.** Keep the declaration, call and ordinary result type. Bind
locally or through paired adaptors on a named link. The client may ask for
connection state. Target small numbers of peers per process.

**Proposed.** Bind Checkout to the client adaptor and its peer to `shop`.
Run the same `total()` on one machine or two. Either answer can arrive
first. Only the local test counts cycles.

A remote binding must reproduce every promised observation from messages
alone. Each graph stamps arrivals in its own cycles. Send fields that must
change together as one change. Expect no ordering across streams.

**Reconnect.** Checkout keeps the configured locator address, provider
name `shop`, service `price` and wanted keys such as article 3. On first
use or session loss it asks the locator for Shop's current endpoint,
identity and grant. If the locator is down, retry only a broken binding
at its cached address. Require the same process, implementation and grant.
Otherwise wait for discovery. In a new session ask Shop to open `price`
and assign a channel, then request a fresh sample for every wanted key. Even
if `ip:port:channel_id` repeats, reject old traffic. Never replay an
outstanding order.

Script a test catalogue that breaks after 30 and returns at 32. With
delivery still 10, Checkout holds 40 without a tick, then shows 42. An
observer sees the break and return.

| Channel | Checkout sends | Shop returns |
| --- | --- | --- |
| 7, delivery | Request Q for 5 kg | Q with `ok(10)` |
| 9, price | Join 3, later leave 3 | 3 → 30 and each change |
| 11, image | Book selection and credit | Image and compactable deltas |

## The protocol in thirteen points

| Points | Agreed |
| --- | --- |
| 1 | Bind a service to an implementation in another process. |
| 2 | Implementations register with a locator. Clients find them there. Heartbeats fill gaps in traffic. |
| 3 | One bidirectional connection per process pair, including urgent traffic. Either end can serve. |
| 4–5 | A channel id selects a service stream in the connection. Its TCP address is `ip:port:channel_id`. |
| 6–7 | Serialise into byte buffers in the stack. Hold back under pressure. Rotate one payload per ready stream. Keep the encoded queue short. |
| 8 | One live implementation per user-chosen name. Check the incumbent on a competing claim. |
| 9 | Send structural deltas. Compact pending changes as far as the offering allows. |
| 10–11 | Fan out once per subscribing process, then locally. Hold shared buffers for slow subscribers. A reader too far behind can be cut off and may return. |
| 12 | Use TCP between machines and support shared memory on one machine. |
| 13 | An image publisher may collapse dictionary changes to the correct current state. |

**Agreed.** The offering determines delivery. A normal subscription is
lossless while connected. Every networked service shows `connected`. A
break signals a possible gap. Start afresh without replay.

## The protocol layers

**Agreed.** In hgl-rust the Rust crate `hgl_net` owns protocol policy.
Each layer works and can be tested without those above it. A final part
joins them for a process without adding rules.

**Proposed.** The only dependency of `feed` and `image` is `codec`.
Every other layer above `wire` uses only `wire`. The engine
supplies events, monotonic time and random draws. Drain actions with
`poll` within each turn's budget. Call `tick` at the next deadline.
Equal inputs give equal actions. Reject malformed or excessive input
before allocating. No layer waits for I/O, reads a clock or starts a thread.

## 1. wire · Numbers and lengths

**Proposed.** No dependencies on other layers. Use big-endian integers,
binary64 preserving every bit, and bytes or UTF-8 with a 32-bit byte
count. Check lengths, encoding, truncation and trailing bytes.

## 2. frame · A stream of bytes

**Proposed.** Frame by version, kind, length, channel, sequence and
fragment range within the session. Check lengths and ranges before
reservation. Bound one message and all unfinished messages together.
Reject unknown kinds, gaps, repeats and overlaps as connection errors.
Any split or joined read gives the same messages. Resume a partial write
at its exact offset. Finish the frame before switching. Neither direction
allocates in steady state.

## Serving the graph and the network

**Agreed.** In hgl-rust the engine proactor runs connect, accept, read,
write, heartbeats and timers. Networking adds no threads. During graph
computation the adaptor does no I/O.

**Proposed.** Collect completions without waiting. Serve due graph events,
then control and urgent replies, then bulk. Reserve turns for each and
rotate peers. Bound total time and bytes including framing, decoding and
TLS. Check between operations, save cursors and record overruns.

On HGraph the `tcp_sockets` worker sends pooled bytes to the connector in
`TcpEvent.received`. The graph takes `tcp_channel` arrivals via
`tcp_service` and `tcp_received`. The wire protocol is the same.

The loop cannot interrupt a cycle. Allow 80 ms per end for all graph work
before servicing this connection. Even one long cycle must fit. Add 20 ms
per end for scheduling and loop work and 50 ms transit including bytes
ahead. From the time a heartbeat falls due until the peer observes it, allow
**G = 100 + 50 + 100 = 250 ms**.

Require **S + G < D**. Here 2 s + 250 ms < 6.25 s. Recalculate for
longer cycles or slower links.

### HGraph today

The web extension multiplexes HTTP/2 streams and limits connections per
host and overall. Services set no count per process pair. Wiring rejects
duplicate registrations. Discovery is research. These services have no
live locator, provider stop timer or takeover rule.

## 3. link · One connection per process pair

**Agreed.** One bidirectional connection carries all traffic, including
urgent replies. Even simultaneous dials must converge on one connection.

### When both ends dial

**Proposed.** Authenticate both starts. Only L, the peer with lower start
identity, chooses. Take the first compatible dial, even a sole inbound one.
Break ties by dialler id then dial number. Agree on version and carrier.
Here x and y cross. L pins x for session 2.

```text
L (decides)                                   H
  ---- dial x ------------------------------->
  <--- dial y --------------------------------
  <=== exchange starts, dial ids, features ===>
  ---- Choose(2,x) --------------------------> pin x, keep y
  <--- Accept(2,x) --------------------------- no data
  ---- Confirm(2,x) -------------------------> drop y
  <--- Confirmed(2,x) ------------------------ open x after this
open x on receipt
```

Bind the exchange to both starts, L's increasing session number and the
dial. H closes no healthy rival on its own. Application data follows
confirmation on x in stream order. Never deliver across a missing step.

On error or deadline, disable data, mark retired and close. Ignore stale
steps and timers. Each end allows T from dial or accept until its own
confirmation, then D of silence. While needed, permitted diallers retry
after a random wait with fresh dial ids. See settings below.

| Interruption | Action |
| --- | --- |
| L dies before Choose or after it | H retires on known failure or by T if pending, D if open. A restarted L has a new identity. |
| x fails before confirmation | Each retires on error or timeout. Retry from scratch. Never promote y. |
| Confirm or Confirmed lost | Repeat answers to duplicates. The pending end expires at T. An open end retires on close, replacement or D. |
| y closes slowly or a third dial arrives | L rejects extras once pinned. H follows L. Discard losers locally by T without delaying x. |
| Either end restarts | Retire the old pair on verified change. Start afresh. Reject old traffic. Wait for discovery if identity cannot be verified. |
| Only one end declares 2 dead | Its authenticated retry names 2. The other immediately retires exactly 2. A late retry for 2 cannot kill 3. |

L retires any earlier session before Choose. H does likewise before
Accept. Neither reopens retired numbers. Thus the two ends cannot send
data on different connections, even if Confirmed is lost.

### Heartbeats only in silence

**Agreed.** Each end watches the whole connection independently. Use the
same two intervals for TCP, shared memory and the link to the locator.

- **Send after S.** Send a heartbeat only after S of outbound silence.
  Any outgoing byte restarts S. Receiving alone leaves S running.
- **Dead after D.** Any byte received restarts D, even part of a long
  message. Sending never restarts D. After D of silence **stop using the
  connection, mark it dead, then close it**, even if the socket is still
  open. Ignore all later arrivals.

**Proposed.** When a connection is confirmed, start both timers on a
monotonic clock. Count carrier reads and writes. Queued work and wakeups
alone do not count. Process input received by the deadline before expiry.
Recheck silence before sending a heartbeat. No echo is required.

Shop streaming prices needs no heartbeat. A silent Checkout still sends one.

### First networking test

**Proposed.** In virtual time explore every order of dials, deliveries,
duplicates, losses, closes, one-sided expiry and restarts to a stated
depth. Check at most one data connection in every state. With demand,
live peers, fair turns and eventually timely delivery, check that one
connection eventually carries data. Look for fair cycles that never
connect. Include equal retry delays. Show failures by removing sole
choice, confirmation and stale rejection one at a time.

## 4. mux · Turns on one connection

**Proposed.** Carry opaque bytes. L allocates odd channel ids, H even.
Use each both ways. Never reuse 64-bit channel, attempt or request ids
in scope. Before wrap, stop admission, drain for at most S, visibly
break remaining bindings and renew the scope. Close follows the channel's
earlier data. Link failure ends every channel once with a reason.

The caller reserves reply space at request admission and a whole change
or image piece before credit. Check lengths, offsets and coverage.
Return byte credit on checked copy and slot credit on release. A 1 MiB
piece can cross a 64 KiB window. Read while writes stall.

**Choose before encoding.** Rotate ready channels with credit and queue
space. Ask the winner to fill at most one block, 16 KiB including headers.
It can give less. Move it to the back even mid-message. If Checkout fills
both image slots, skip 11 at zero credit and serve 7. Checkout keeps
draining TCP and returning credit on 7.

Freeze the encoded prefix per peer. Later work stays typed with its owner.
Share immutable plaintext only for identical authorised content, selection
and schema. Route and encrypt per peer. Local drain frees writer space.
Checked receipt or departure ends a copy claim. Hold loans to last use.

### TCP

**Agreed.** Use `bytes` blocks and a `BufferPool` value. Pressure is a
message. Reserve `last: true` for socket half-close.

**Proposed.** Use one ordered writer. On untrusted links use mutually
authenticated TLS 1.3 without early data. Under proposed STDSOCKET-4–6
and 21, `tcp_send` reports no drain. The carrier must track writes for S.
Charge frames until cumulative peer receipts unless bounded completions
account for downstream queues. Carry receipts even on idle heartbeats.

Reserve space and turns before new bulk for heartbeats, challenges,
credit, cancellation, open and close. Allow one progress query and reply
each way at zero data credit. Nothing overtakes committed bytes. Cap each
encoded queue at **84 KiB** including headers and partial writes. Four
16 KiB bulk frames leave 4 KiB control and one 16 KiB reply. At a minimum
drain of 4 KiB/ms that reply waits at most **68 / 4 = 17 ms** behind bulk
and control. All 84 KiB drain within 21 ms of the 50 ms transit allowance.

A stalled socket voids that bound for all channels. Rising `tcp_pressure`
delays incoming traffic across streams through the reporting cycle. Pause
submissions or risk `max_unsent` failure.

### Shared memory

**Proposed.** Verify host, boot, identities and permissions. Give each
reader its own cursor and descriptors keyed by session and channel. Append
one immutable body for fast readers with identical access, selection,
schema and content. Isolate pages between groups and start fresh pages
whenever membership changes.

Detach a slow image cursor after its frozen prefix. Retain the exact base,
compact privately to revision R and atomically attach to the tail strictly
after R as that change freezes. Normal readers pin every cycle until
receipt or visibly disconnect.

Publish the commit word with release, read with acquire. Only new peer
commits on this connection restart D, including fragments, receipts and
idle heartbeats in reserved control space. Rereading a slot adds no time.
Check owner, generation, lengths, offsets, alignment, layout, tags and
deltas. If stability is uncertain, copy privately and validate or refuse.
Revoke by generation and recheck on wake. Even after timeout retain pages
until release or proven process death.

## 5. codec · Pause inside a value

**Agreed.** Compare types independently of library releases. Serialise in
blocks and resume exactly where the last block ended.

**Proposed.** At open the caller matches service, offering, direction,
selection, access, grant and starts. Compare short fingerprints of
canonical descriptors for nested keys, inputs, results, errors and deltas.
On a match start at once. Otherwise exchange descriptors. Compare field
names, order, nested types, cases and codec names and byte formats.
Refuse a mismatch with the first differing path and both types. Always
validate the incoming bytes.

Select by type from a caller's table, recursively even inside dictionaries.
Use defaults unless overridden. Custom codecs obey the same bounds for
values and deltas. Reject overrun or failure to progress. Pause even inside
a string. Bound stack depth and partial scalar state. Remember keys and
offsets. Stream both ways without whole-message buffers or steady-state
allocations. Every split gives identical bytes for fixed input. Freeze a
delta at first write. Later changes go into the next delta.

## 6. feed · Normal subscriptions and requests

**Agreed.** Preserve the path while connected. Disconnect a reader that
falls too far behind. Start again without replay.

**Proposed.** Share one copy per subscribing process. Join on the
first local reader of a key and leave on the last. Fence sample,
updates and leave by binding, key and join generation.
A rapid rejoin gets a new generation. Ignore prior generations, including
delayed leaves. A late reader samples the current valid entry once, even
if quiet (SVC-37).

Sample and subscribe at one writer cycle boundary. On reconnect resample
**every** wanted key at acceptance. Distinguish present with state,
present but invalid, and explicitly absent. Clear the held 30 if article 3
disappeared offline. On loss release only that peer's interests.

Preserve each writer cycle atomically across selected keys. Fragment large
cycles and reassemble before admission. On a gap, oversize cycle that
cannot fit or backlog overflow, break before the first undeliverable
cycle. Never skip a committed change while connected.

IBM and MSFT start at 10 each. IBM rises to 14, then MSFT falls to 6. The
mean goes **10 → 12 → 10**. Joining disjoint cycles hides the peak. One
TCP read can carry both. The graph sees two changes.

### Request and reply

**Proposed.** Map Q to local request keys. Check provider start, grant,
session, channel and Q. Retire Q on answer, cancellation, timeout or loss.
Never reuse it in the binding. Forward cancellation when possible.
Loss ends an outstanding transport request once with a loss error.

**Agreed (CSVC-17, 25–27, 35).** In one cycle cancellation wins over
reply, reply over evaluation-time timeout. Several responses may be taken
together. Deliver at most one per call per cycle. A taken response cannot
time out while awaiting delivery.

**Proposed.** Give a keyed refusal only if certainly unsent. If Shop may
have acted, let the deadline answer. Never resend automatically. Reconcile
by durable order id.

### Reference, publication and channels

**Proposed.** A `feed` shares a local endpoint. Send validity and current
state, then ordered changes and invalidations. Resample even a quiet
source on return. References stay local.

For `publish`, order each publisher's joins, changes and removals in the
adaptor. Invalidation or departure removes the entry. On loss or overflow
visibly break the binding, remove only that peer's entries and rejoin with
the current values of all valid publishers. Under CSVC-43–46 the run never
queues, refuses or collapses publications. The caller gets no receipt.

Channels send whole readable arguments and receive deltas. Distinguish
directional end, application error and link loss. Bound all three ordered
backlogs. Signal pressure, then break on overflow.

### Ordered breaks

**Proposed.** Session loss retires all its bindings. Withdrawal or
eviction breaks only that binding. Stop intake, discard partial deliveries
and drain the accepted prefix of complete events. Reserve an event for
`connected = false` in its own cycle before any new true. Keep sampled
values for unchanged selections without ticking them.

Order markers, transitions and data in one queue per binding. CSVC-13 item
3 gives no order between connector status and arrivals. Stage a `burst` in
order. Give each lossless cycle and each transition its own atomic event,
one per graph cycle. Local `conflate` cannot change the offering.

## What a graph sees in HGL

**Proposed spelling.** Keep ordinary `T`. Read
`service_state(shelf).connected` on the existing call or direct alias,
following its instance and key. Reject a derived expression. For
resultless `audit(event)` observe `service_state(audit)` at the same
binding, type and path. Wire observers on demand. Late observers sample
current state. Never repeat the call.

Local is always up. Remote `connected` starts false and rises on binding
acceptance. Socket status or a `tcp_connect` result cannot establish that.
While waiting for discovery show `connected = false` and a separate
locator wait flag. Report `pressure` independently. Latch a break reason
(lag, withdrawal, retirement, loss or unknown) until rebind. Expose retirement
to the provider too. A flag can tick alone. On hgraph drive data and flags
from one adaptor event. Warn if a binding known to cause external effects
has no observer. Its type alone cannot identify effects.

**Agreed (SVC-2).** A `feed` takes no arguments, a `subscribe` one key.
Neither has an image option. **Proposed.** Choose the offering at wiring
and match it at open. Pair image adaptors over either. Checkout keeps
`price(3)` lossless.

## 7. image · The current book

**Agreed.** Use images for current state. Send Begin, pieces, End, then
updates and removals. Begin invalidates the output. Every returning entry
ticks anew, even an equal one. End marks completion.

### Compaction behind a full queue

**Proposed.** Give each reader one encoded slot for this example. Till and
Risk drain every cycle. Screen stalls. A starts at bid 10 and ask 11, B
bid 6, C bid 4.

| Cycle | Till and Risk each take | Screen's slot | Screen's pending delta |
| --- | --- | --- | --- |
| 20 | C bid 5 | 20 | None |
| 21 | Remove A and B | 20 | Remove A and B |
| 22 | C bid 6 | 20 | Remove A and B, C bid 6 |
| 23 | A back with bid 12 only, C bid 7 | 20 | A bid 12, clear ask, remove B, C bid 7 |
| 24 | Nothing | 20 → 23 after taking 20 | None |
| 25 | Nothing | Empty | None |

Encode four common bodies and one for Screen. Retain the shape and
membership at 20, removals and pinned changes. Apply END-5 structurally.
Clear A's ask and remove B. Sending only 23 leaves B. Visit touched keys
per group sharing a selection and base. Changes may span the book.

### From image to updates

**Proposed.** Begin names binding, selection, source generation and image.
Track the last key. Sample each key as reached. Pin a key's value at
its first byte. Record later changes behind the cursor, including inserts
and removals, even while that value is paused. Keep at most one pending
structural change per key. Cancel a new key removed before first send.

At a cycle boundary after the walk, seal all corrections through revision
80 and subscribe beyond 80 atomically. Send those corrections as numbered
pieces before End(80). Check identity, generation, selection, image,
revision and full piece coverage against End's count. The result must be
the actual book at 80. If 81 raises IBM and 82 removes B, apply **End(80),
then 80 → 82 once**. Require the exact last applied base.

Ignore retired traffic and proven duplicate deliveries. A gap, 81 → 82
against 80, bad End or expiry breaks the binding. Mark stale, keep partial
data incomplete, free transfer buffers, reject late End and reload.
Compact eligible updates before encoding and before connector admission.
Never cross markers, freshness changes or generations. Fragment a 2 MiB
delta and apply it atomically or explicitly re-image.

### Image state and recovery

**Agreed.** Report publisher freshness before Begin. A stale copy remains
readable. A fresh Begin clears stale. The image view has four fields.

**Proposed spelling.** Only an image adds `initialising` and `stale` to
the optional state. For a whole book or one price,
`let book = image_view(prices)` groups the endpoint and flags in a struct.
The result of the original call remains `T`.

| Event | connected | stale | initialising | value |
| --- | --- | --- | --- | --- |
| First lookup, even if absent | false | false | true | Invalid |
| Binding accepted | true | — | — | Hold |
| Publisher status | true | Set if stale | — | Hold |
| Begin | true | From source | true | Invalidate |
| Piece | true | — | true | Apply piece |
| Final piece with End | true | — | false | Finish |
| Update or removal | true | — | false | Apply delta |
| Publisher lost | true | true | — | Hold |
| Link loss or eviction | false | true | — | Hold |

**Proposed.** Flags are valid from lookup. A dash preserves the field.
Deliver source status before Begin. Until the first End `initialising`
stays true. Latch local loss and upstream stale separately. Only Begin
clears local loss and adopts the source's freshness. Only a fresh Begin
ends upstream stale. Neither a live status, End nor a queued 80 → 82
clears it. Retire the old image at Begin. Loss mid-load leaves it
incomplete. An empty book finishes valid with End alone. A missing key
finishes invalid with `initialising = false`.

### Finishing a large load

**Proposed.** Reserve snapshot and catch-up space. Time the entire load
from first Begin using admitted size, rate and slack. Only new checked
coverage resets idle time. Resets never extend the total. On expiry or
excess resets report failure and stagger retries. At 1 MiB/s a 10 MiB
image would never finish under the five-second lossless limit.

### The republishing server

**Agreed.** Publish directly or through a cache. Link loss affects one
client. Re-image on return. Publisher loss makes all attached clients
stale while connected. Reload the server completely, then reset each
client with a full image.

**Proposed.** Register the cache alone. Subscribe once upstream. Share
frozen pieces with independent cursors, preserving generation and revision.
Screen disconnects, then the publisher dies. Till stays connected but
stale. Screen can return to a complete stale cache and stay stale through
End. Without a complete cache wait. Never finish an incomplete source.

### What the screen and quoter see

Even in one burst give Begin its own cycle (END-4). Stage pieces, holding
the last for End. Commit flags with data. Raw `map` children restart even
for equal keys (MAP-7). Quote only a valid price with
`book.connected && !book.stale && !book.initialising`. Withdraw on a flag alone.

A screen holds IBM 10 and OLD 4. After Begin, IBM 10 ticks anew, then
MSFT 21 arrives with End. The optional `last_complete_image(book)` keeps
IBM's child, drops OLD and adds MSFT together at End, then follows
updates. Apply removals and unset fields structurally. Whole reads of
partial entries can fail (END-8). Preserve the original flags.

## 8. locator · Registration and takeover

**Agreed.** A competing claim triggers an immediate check even after a
heartbeat. Success rejects the claimant. Failure allows takeover without
waiting for expiry.

**Proposed.** Register fresh process and implementation start identities.
Separate listen and advertised addresses. Include dial direction, carriers
and a direct route. Return one provider in a list with role, selection,
optional zone and owner number (a rising 64-bit grant).

Serialise claims by name. B wants `shop`, held by A under grant 41.

1. Challenge A directly over an authenticated path. Match a fresh nonce,
   name, both starts and 41. Only the serving graph can answer. Traffic
   and heartbeats cannot answer for it.
2. A timely answer rejects B as a duplicate. Retry after withdrawal or
   evidence of loss. On failure replace **only** 41 with 42 for B. Recheck
   if the holder changed. C waits and challenges the winner.
3. Commit record, counter and result for B's attempt id atomically before
   replying. A retry gets that decision. Recheck before activation or
   renewal. A lost reply for 42 cannot revive it after 43.

Allow two warm 2G rounds. Retry at 500 ms. On the locator's monotonic
clock process timely replies before expiry. At 900 ms A wins, at 1,100 ms
it is late. Add cold setup and retransmission allowances. Overruns risk
false takeover.

### When the locator disappears

**Agreed.** Keep services and existing connections running. There is no
self-stop option. New registrations and lookups wait. Show the wait in
service state without failing the graph. On return each process registers
again automatically with its original identity and owner number.

**Proposed.** Stagger reports over 0–2 s using caller randomness. Retry
unconfirmed reports. On restart collect for 20 s before granting any
name to a new owner. Rebuild the live directory from verified reports.
Keep durable grant history. Silence cannot prove death.

For one name keep the highest valid grant, even on a late report. Check
both starts. Reject conflicting identities for one grant. Tell the loser
to end only this service. Receivers reject older grants on every delivery.
Watch changes once in order from lookup. Refresh on gaps and return.
Rebind on change. Fresh claims still challenge the recorded incumbent.

Repeat unfinished checks. On storage loss or rollback fence old
authorities, reject old attempts and reserve a higher grant range
outside restored storage. Never wrap a grant.
Reconcile or fence holders before resuming. Time alone cannot do this.

### Orders during a partition

A may still serve isolated clients after B wins. For strict effects check
the grant and commit in one transaction serialised with grant changes,
or make every destination durably reject 41 and earlier before activating
42. The highest number seen still admits A before B's first order. Finish
interrupted fences on recovery. Refuse unverifiable commits. Deduplicate
by durable order id across takeovers.

## Limits and admission

**Proposed, unmeasured.** Charge each peer for socket and TLS buffers,
partial writes, typed queues, pins, snapshots, assembly and active or
retired views. Count shared storage once globally. The 64 MiB ceiling
times 32 peers could mean **2 GiB**. All must fit in **256 MiB**.

Reserve control, replies and existing commitments first. Grant credit in
rotation within both caps. At capacity withhold new credit and refuse new
work until space returns. Return credit within reservations. Visibly
break a lossless binding if its next cycle cannot be retained.

| Setting | Trial value | Action |
| --- | --- | --- |
| Peers | Up to 32 | Admit within peer and process budgets. |
| Send (S) | 2 s of outbound silence | Send one heartbeat. Same S and D for the locator. |
| Dead (D) | 6.25 s of inbound silence | Stop use, mark dead, then close. |
| Challenge | Two warm 500 ms rounds | Accept either reply through 1 s. |
| Turn | 1 ms across peers | Read, encode and write up to 64 KiB each. Reserve 4 KiB per stage for control. |
| Bulk | 4 frames or 64 KiB | Stop at either limit per direction. Rotate at 16 KiB including headers. |
| Reserved | 8 controls and 1 reply | Give control 4 KiB and reply 16 KiB. Total 84 KiB per direction. |
| Window | 64 KiB, 2 slots per stream | Reserve actual sizes. Image pieces up to 1 MiB. |
| Lossless | 4,096 cycles, 16 MiB or 5 s | Break at first limit. Time the oldest pending cycle. |
| Image | 16 MiB each for snapshot and catch-up | At 1 MiB per second allow 16 s plus 5 s grace. Abort on 5 s idle or third reset. |
| Dial (T) | 3 s through confirmation | Include setup. Duplicates never extend T. |
| Retry | Random 250 ms to 500 ms | Double upper limit to 8 s. At most two concurrent reloads. |
| Locator | Collect for 20 s | Spread registrations over 0–2 s before granting new ownership. |
| Pressure | High 75%, low 50% | Set per stream at any high, clear below all lows. |
| Memory | 64 MiB per peer | Enforce 256 MiB total. Include up to 8 MiB of mappings per reader. |

32 × 5 streams with two 1 MiB slots need 320 MiB. Retiring 32 disjoint
8 MiB mappings costs 256 MiB. Reserve up front. Eviction cannot free a loan.

With a 64 KiB window and 500 ms between credit returns the ceiling is 128
KiB per second before headers. Negotiate a lower rate and a longer
deadline or decline the load before Begin.

### Trial on one connection

**Proposed.** Compare our framing with threaded Zenoh as a benchmark only.
Use one direct TCP connection, identical messages, credit and graph work.
Run on loopback. Repeat over a real link between two machines with and
without controlled packet loss. Before running either carrier, record the
loss profile and a numerical reply deadline per link.

Send 10,000 numbered 64-byte deltas per second and eight 16 KiB image
frames, one piece each. Compare immediate release with holding both slots
for one second in every case. Keep draining TCP. During the hold frame
three must wait while replies progress. Check order and final revision.

From frame two schedule one 32-byte order per ms, one outstanding. Use
the caller's monotonic clock from scheduled issue until its graph sees
the echo. In each condition require at least **99.9%** on time over 100
one-second windows (99,900 of 100,000). Count skipped, unanswered and late
orders as misses. Rank missing replies last. Report p99.9, misses, threads
and allocations.

Repeat our run with established mutual TLS. Report the p99.9 change and
extra loop CPU µs per 16 KiB encrypted and decrypted separately. At 64 KiB
each way, eight units share 1 ms, just 125 µs each before other work.

## Contract boundaries

**Proposed.** At each concrete remote bind check every nested key, input,
output, error and delta for portability. Preserve key equality. Reject
references, windows and run-local handles. Name the declaration and field,
for example `tcp_send` and its `output.stream`.

The base has TCP but lacks `bytes` slicing (#103, core #835, spec #634).
Keep basic operations in core. Library natives require owner agreement,
contract, declaration and provider obligations (STD-8, STD-23). Use C++
for HGraph and Rust for hgl-rust for I/O, mapping and lifetimes. Reuse
compiler PLAN 6c, 7b and 8a–c. Check real-time adaptors on every target
(STD-31). Keep contracts and explanations separate. Track decisions on #127
(STD-4, STD-6).
