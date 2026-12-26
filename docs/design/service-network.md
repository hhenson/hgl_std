# A network for HGL services

**Proposal for #127, pending owner acceptance.** The owner's decisions are
marked **Agreed**. Everything else, including API spellings and settings,
is **proposed**.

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
Configure the locator address. Resolve the advertised provider there. Run
the same `total()` on one machine or two. Either answer can arrive first.
Only the local test counts cycles.

A remote binding must reproduce every promised observation from messages
alone. Each graph stamps arrivals in its own cycles. Send fields that must
change together as one change. Expect no ordering across streams.

For a recovery test, script a different catalogue in the test adaptor.
Break the price binding after 30 and rejoin at 32. With delivery still 10,
Checkout holds 40 without a tick, then shows 42. A state observer sees the
break and reconnection too.

## The protocol in thirteen points

| Points | Agreed |
| --- | --- |
| 1 | Bind a service to an implementation in another process. |
| 2 | Implementations register with a locator and send heartbeats. Clients find their addresses there. |
| 3 | One bidirectional connection per process pair. Either end can serve the other. |
| 4–5 | Each service has a channel id. Its TCP address is `ip:port:channel_id`. |
| 6–7 | Serialise into byte buffers in the stack. Hold back under pressure. Rotate one payload per ready stream. Keep the encoded queue short. |
| 8 | One live implementation per user-chosen name. Check the incumbent on a competing claim. |
| 9 | Send structural deltas. Compact pending changes as far as the offering allows. |
| 10–11 | Fan out once per subscribing process, then locally. Hold shared buffers for slow subscribers. A reader too far behind can be cut off and may return. |
| 12 | Use TCP between machines and support shared memory on one machine. |
| 13 | An image publisher may collapse dictionary changes to the correct current state. |

**Agreed.** The offering determines delivery. A normal subscription is
lossless while connected. Every networked service shows `connected`. A
break signals a possible gap. Start afresh without replay.

## Locator and takeover

**Agreed.** A competing claim triggers an immediate liveness check even
after a heartbeat. Success rejects the claimant. Failure allows takeover
without waiting for expiry.

**Proposed.** Register fresh process and implementation start identities.
Separate listen addresses from advertised names or IPs. Include permitted
dial direction, carriers and a direct route to this instance. Return a
list with one provider, its role, selection, optional zone and grant
(authority epoch and counter).

Serialise claims by name. B claims `shop`, held by A under grant 41.

1. Challenge A directly. Only its serving graph may answer. Match a fresh
   nonce, the name, both start identities and 41 on an authenticated path.
   Neither a heartbeat nor a socket worker can answer for the graph.
2. If A answers in time, reject B as a duplicate. B may try again after
   withdrawal or evidence of loss. If the challenge fails, atomically
   replace **only** 41 with 42 for B. If the holder changed, check again.
   C waits its turn and challenges the winner, even if B has already died.
3. Persist the record, counter and result under B's attempt id in one
   transaction before replying. A retry returns that decision. Verify the
   grant is still current before activation or renewal. A lost reply for
   42 cannot revive it after 43.

Watch from the lookup revision. Refresh on gaps. On a changed grant,
clients break and rebind. Reject old renewals and tell the retired
provider to stop serving that name on contact. During a locator outage
keep existing bindings, suspend grants and repeat unfinished checks on
restart. After rollback or loss of storage obtain a never-reused epoch
outside the restored state. Reject old-epoch attempts. Fence old
authorities and reconcile or fence outstanding holders before resuming.

### Orders during a partition

A can still serve isolated clients after B wins. For strict effects, check
the current grant and commit the effect in one transaction serialised with
grant changes, or make every destination durably reject 41 and earlier
grants **before** activating 42. Complete any interrupted fence on
recovery. Refuse unverifiable commits. A destination tracking only the
highest grant seen still admits A before B's first order. Deduplicate by
durable order id across takeovers.

## Connection and channels

**Proposed.** A session identifies both process starts and owns the
bindings. One connection carries it. The peer with the lower process start
identity selects one authenticated connection on crossed dials. It can
also accept a sole inbound connection. Negotiate version, features and
carrier. Both confirm that connection and a fresh session id before
opening channels. Close competing dials.

Send peer heartbeats separately from discovery. If either peer loses
session 1 while the other still thinks it live, an authenticated newer
attempt naming 1 retires that exact session immediately on both sides.
Arbitrate again and confirm one successor. Track attempt numbers per peer
start. Reject stale attempts, confirmations and traffic. A late dial
naming 1 cannot retire 2. On peer silence past the suspect threshold,
break the session even if TCP stays open.

Providers allocate odd channel ids at the lower end, even at the other.
Use each both ways. Check starts, grant, direction, service, offering,
selection, access and exact instantiated schemas and versions at open. Use
64-bit counters for channels, attempts and requests. Never reuse an id
within its scope. Before wrap, stop admitting work, drain for at most one
heartbeat, then visibly break remaining bindings and renew the enclosing
identity. Renew the authority epoch before grant counter exhaustion.

| Channel | Checkout sends | Shop returns |
| --- | --- | --- |
| 7, delivery | Request Q for 5 kg | Q with `ok(10)` |
| 9, price | Join 3, later leave 3 | 3 → 30 and each change |
| 11, image | Book selection and credit | Image and compactable deltas |

### Choosing the offering

**Agreed (SVC-2).** A `feed` takes no arguments. A `subscribe` takes one
key. Neither has an image option today.

**Proposed.** Fix the offering at wiring, even locally. For example, pair
image adaptors for a whole book over a feed or a selected price over a
keyed subscription. Require agreement at open. Checkout's `price(3)` above
remains a normal subscription.

### Serving the graph and the network

**Agreed.** In hgl-rust the engine proactor runs connect, accept, read,
write, heartbeats and timers. Networking adds no threads. During graph
computation the adaptor does no I/O.

**Proposed.** Collect completions without waiting. Serve due graph events,
then control and urgent replies, then fair bulk. Reserve progress for
each. Rotate peers across turns. Limit total time and bytes across peers
including framing, decoding and TLS. Check between bounded operations,
save cursors and record overruns.

On hgraph the `tcp_sockets` worker handles I/O. Pooled bytes enter the
connector in `TcpEvent.received`. The graph takes `tcp_channel` arrivals
through `tcp_service` and `tcp_received`. Use the same wire protocol.

### Liveness budget

Budget worst control delay at **each** end, including all intervening
cycles, queues and scheduling. With at most 80 ms in graph cycles plus 20
ms for the rest at each end and 50 ms transit including bytes ahead, one
way takes up to **G = 100 + 50 + 100 = 250 ms**. Recalculate if these
bounds grow.

Send heartbeats every 8G. Count a miss at 9G of silence and suspect at
25G. Discovery suspicion refreshes lookup. Only a claim triggers the
direct check. Allow two 2G rounds on a warm path. Retry at 500 ms. Add
measured allowances for cold setup and retransmission separately. On the
locator's monotonic clock, process timely answers before expiry. A warm
reply at 900 ms rejects B. At 1,100 ms it is too late. A lost packet or
long cycle can cause false takeover.

## The send path in both directions

**Proposed.** Reserve assembly for a whole change or image piece before
giving credit. Rotate one fragment per credited stream. Read while writes
stall. Return byte credit on checked copy into the slot and slot credit on
release. Thus a 1 MiB piece crosses a 64 KiB window. Validate lengths,
offsets and coverage. Reserve reply space at request admission.

Freeze the encoded prefix per destination, including partial sends. Stop
encoding at either queue limit. Keep later work typed. Compact only
eligible image updates. Share immutable plaintext only for identical
authorised content, selection and schema. Route and encrypt per peer.
Local drain frees writer space. Checked receipt or departure ends a copy
claim. Keep loans through last use.

### TCP

**Agreed.** Use `bytes` blocks and a `BufferPool` value. Pressure is a
message. Use `last: true` for socket half-close.

**Proposed.** Close a channel by message. Frame by length, session,
channel, kind, sequence and fragment range. Parse split and combined
reads. One ordered writer finishes each partial frame before the next. On
untrusted links use mutually authenticated TLS 1.3 without early data.

Under proposed STDSOCKET-4–6 and 21, `tcp_send` reports no drain. Charge
submitted frames through cumulative peer fragment acknowledgements unless
the carrier supplies bounded write completions. Reserve control entries
and bytes for probes, credit, cancellation and close. Independently of
data credit, reserve one query and one reply per direction for progress.
Each carries cumulative receipts. The next query confirms the last reply.
Keep control frames charged until confirmed.

Four 16 KiB frames fill 64 KiB. Control and urgent replies get separate
space and turns. When Checkout holds both image slots on 11, skip 11. Send
the reply on 7 after bytes already submitted. Checkout keeps draining TCP
and returning credit on 7.

A socket stall blocks all channels. Rising `tcp_pressure` delays incoming
delivery across streams through the reporting cycle. Pause submissions on
pressure. Exceeding `max_unsent` risks stream failure.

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

Publish the commit word with release, read with acquire. Check owner,
generation, lengths, offsets, alignment, layout, tags and deltas before
use. Copy privately and validate or refuse if stability is uncertain.
Revoke by generation, recheck on wake and retain pages until release or
proven process death.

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
Report stream `pressure` independently. Latch a break reason (lag,
withdrawal, retirement, loss or unknown) until rebind. Expose retirement
to the provider too. A flag can tick alone. On hgraph drive data and flags
from one adaptor event. Warn if a binding known to cause external effects
has no observer. Its type alone cannot identify effects.

## Normal subscription

**Agreed.** Preserve the path while connected. Disconnect a reader that
falls too far behind. Start again without replay.

**Proposed.** Join on the first local reader of a key and leave on the
last. Fence sample, updates and leave by binding, key and join generation.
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

## Request and reply

**Proposed.** Map Q to local request keys. Check provider start, grant,
session, channel and Q. Retire Q on answer, cancellation, timeout or loss.
Never reuse it in the binding. Forward cancellation when possible.

**Agreed (CSVC-17, 25–27, 35).** In one cycle cancellation wins over
reply, reply over evaluation-time timeout. Several responses may be taken
together. Deliver at most one per call per cycle. A taken response cannot
time out while awaiting delivery.

**Proposed.** Give a keyed refusal only if certainly unsent. If Shop may
have acted, let the deadline answer. Never resend automatically. Reconcile
by durable order id.

## Reference, publication and channels

**Proposed.** A `feed` shares a local endpoint. Send validity and current
state, then ordered changes and invalidations. Resample even a quiet
source on return. References stay local.

For `publish`, order each publisher's joins, changes and removals in the
adaptor. Invalidation or departure removes the entry. On loss or overflow
visibly break the binding, remove only that peer's entries and rejoin with
the current values of all valid publishers. Under CSVC-43–46 the run never
queues, refuses or collapses publications. The caller gets no receipt.

Channels send whole readable arguments and receive deltas. Distinguish
directional end, application error and link loss. Bound ordered backlogs
for feed, publish and channels too. Signal pressure, then break on
overflow.

## Image service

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

**Proposed.** In one atomic step at a cycle boundary, freeze revision 80
and subscribe to changes after 80. Begin names binding, selection, source
generation, image, revision and piece count. Match each numbered piece. At
End verify the binding, selection, generation, image, complete piece
coverage and frozen revision. Require deltas for that image based exactly
on the last applied revision.

If 81 raises IBM and 82 removes B, apply **End(80), then 80 → 82 once**.
Ignore proven duplicates and retired traffic. A gap, 81 → 82 against 80,
bad End or expiry breaks this binding. Mark stale, keep partial data
incomplete, release transfer buffers, reject late End and reload.

Compact eligible updates behind the frozen prefix and at the receiver
before connector admission. Never cross markers, freshness changes or
generations. Fragment even a 2 MiB compacted delta, then validate and
apply atomically. If it cannot fit, explicitly re-image.

### Progress during a large load

Reserve snapshot and catch-up space. Set a monotonic deadline from first
Begin using admitted size, sustained rate and slack. Only new checked
coverage restarts the idle timer. Neither pieces nor resets extend the
total deadline. Break on expiry or excessive resets, then stagger retries.
At 1 MiB per second a 10 MiB load takes ten seconds. Applying the
five-second lossless limit would restart it forever.

### Trial on one connection

**Proposed.** Threaded Zenoh is a benchmark only. Compare it with our
framing over one loopback TCP connection using the same credit and
messages. Send 10,000 numbered 64-byte deltas per second and eight 16 KiB
image frames, one piece each. Hold both slots for one second. Keep
draining TCP. Require frame three to wait while replies progress. Compare
immediate release. Check order and final revision.

Echo one 32-byte order per millisecond, one outstanding. In 100 one-second
windows per condition rank skipped and unanswered slots last. Report p99.9
from scheduled issue to graph reply, misses, threads and allocations.
Repeat TCP with established mutual TLS. Report extra loop CPU µs per 16
KiB encrypted and decrypted separately and the p99.9 change. At 64 KiB
each way, eight such units share 1 ms, just 125 µs each before other work.

## Image state and recovery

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
| Piece | true | — | true | Add entries |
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

### The republishing server

**Agreed.** Serve directly or publish once to a server that caches the
book. Losing the client link affects only that client, including on a
direct link. Re-image that client on return. Losing the publisher makes
all attached clients stale while connected. Reload the server completely,
then reset every client.

**Proposed.** For frequent joins let the server alone register the public
name. Subscribe once upstream and preserve source generation and revision.
Share frozen pieces with independent cursors. A complete frozen cache can
finish stale, even for a returning client. Without one, wait. Never send
End for an incomplete source.

Suppose Screen loses the server while Till stays connected. Then the
publisher dies. Till goes stale. Screen reconnects, hears stale, takes
Begin and End from the cache and stays stale too. After the server
finishes its upstream reload, each client receives its own fresh Begin.
Neither can quote until its own End.

### What the screen and quoter see

Even in one burst, give Begin its own graph cycle. Stage pieces for later
cycles. Hold the last piece for a checked End. Commit flags with their
data. END-4 forbids refill in the invalidating evaluation. Raw `map`
children end and restart even for equal keys (MAP-7).

Quote only a valid price while
`book.connected && !book.stale && !book.initialising` holds for the view.
Withdraw on a flag alone.

A screen may hold IBM 10 and OLD 4 across Begin. Stage IBM 10 again, then
MSFT 21 with End. The raw IBM ticks anew. The optional
`last_complete_image(book)` keeps IBM's child, drops OLD and adds MSFT in
one change at End, then follows updates. Accumulate structurally,
including removals and unset fields. Reading partial entries whole can
fail (END-8). Keep the original flags.

## Limits and admission

**Proposed, unmeasured.** Apply limits jointly at both ends. Charge each
peer for its claims. Count shared storage once globally. Include socket
and TLS buffers, partial writes, typed queues, pinned versions, snapshots,
reserved assembly and active or retired views. Reserve control and active
readers' needs before granting credit. Reduce grants or refuse new work
first.

| Setting | Trial value | Action |
| --- | --- | --- |
| Peers | Up to 32 | Admit within peer and process budgets. |
| Heartbeats | 2 s to locator and peer | Miss at 2.25 s, suspect at 6.25 s. |
| Warm challenge | Two 500 ms rounds | Accept either reply through 1 s. |
| Network turn | 1 ms total | Read, encode and write up to 64 KiB each across all peers. Reserve 4 KiB per stage for control. |
| Bulk per direction | 4 frames or 64 KiB | Stop at either limit. Rotate every 16 KiB including headers. |
| Extra per direction | Control 8 entries, 4 KiB total. Reply 1 entry, 16 KiB | Reserve work and bytes for both. |
| Stream window | 64 KiB, up to 2 slots | Reserve actual sizes. Split images into pieces up to 1 MiB. |
| Lossless backlog | 4,096 cycles, 16 MiB or 5 s | Break at first limit. Time the oldest pending cycle. |
| Image | 16 MiB snapshot, 16 MiB catch-up | At 1 MiB per second allow up to 16 s plus 5 s grace. Abort on 5 s idle or third reset. |
| Retry | 250 ms to 8 s | Double with jitter. Limit to two simultaneous reloads. |
| Stream pressure | High 75%, low 50% | Set at any high, clear below all lows. |
| Memory | 64 MiB per peer, 256 MiB total | Include up to 8 MiB of mappings per reader. |

Even 32 × 5 streams with two 1 MiB slots need 320 MiB. Thirty-two disjoint
retired sets of 8 MiB consume 256 MiB alone. Reserve for possible
retirement when granting a mapping. Eviction alone frees no borrowed page.

With a 64 KiB window and 500 ms between credit returns the ceiling is 128
KiB per second before headers. Negotiate a lower rate and a longer
deadline or decline the load before Begin.

## Contract boundaries

**Proposed.** At each concrete remote bind check every nested key, input,
output, error and delta for portability. Preserve key equality. Reject
references, windows and run-local handles. Name the declaration and field,
for example `tcp_send` and its `output.stream`.

Generate versioned descriptors for instantiated types at compile time.
Compare definitions at open. Use a bounded codec with big-endian integers
and binary64, length-prefixed UTF-8, explicit time units, enum and error
tags, nested shapes, validity, updates and removals. Validate before use.
Core conversions alone cannot encode all these types and deltas. The base
has TCP but lacks `bytes` slicing (#103, core #835, spec #634).

Keep protocol policy in HGL. Basic operations belong in core. A library
native requires separate owner agreement, a contract, declaration and
provider obligations (STD-8, STD-23). No exception is assumed. C++ for
hgraph and Rust for hgl-rust supply target I/O, mapping and lifetime
checks. Reuse compiler PLAN 6c for connectors, 7b for TCP and 8a–c for
link, log and typed views. STD-31 requires real-time native adaptor checks
on every supported target. Keep contracts in the specification and
explanations separate. Track pending decisions on #127 (STD-4, STD-6).
