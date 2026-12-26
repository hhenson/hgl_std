# A network for HGL services

**Proposal for #127, pending owner acceptance.** The owner's decisions are
marked **Agreed**. All other rules, examples and settings are **proposed**.

## One checkout, local or remote

Checkout follows the price of article 3 and asks once for delivery of a
5 kg parcel. Shop quotes 30 and charges 10. Checkout shows **40** when both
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

**Agreed.** Local and remote use the same declaration, call and result
type. A pair of adaptors binds services over a named link. Configuration
supplies the address. Target cloud deployments with few connections per
process.

**Proposed.** In one graph, bind `shop` as in the test. In two processes,
bind Checkout to the client adaptor and run `total()`. The peer adaptor
calls the locally bound `shop`. The same programs run on one machine or
two. Either answer may arrive first. Only the local test counts cycles.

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
lossless while connected. Every networked service shows `connected`.
A break signals a possible gap. Start afresh without replay.

## Locator and takeover

**Agreed.** Check immediately, even after a recent heartbeat. Success
rejects the newcomer. Failure admits it without waiting for expiry.

**Proposed.** Give each process and implementation start a fresh identity.
Serialise claims per name. Persist identities, endpoints, a never-reused
registration number and attempt result before announcing a grant. A retry
of the same attempt gets that result, even if the reply was lost.

B claims `shop`, held by A as registration 41. Challenge A directly at its
service address. Require the serving loop to return the fresh challenge,
name, identities and 41. A helper could answer while the graph hangs.
Reserve a turn for checks. Measure time at the locator on a monotonic clock.

| Case | Decision with the proposed settings |
| --- | --- |
| A replies at 900 ms | Reject B as a live duplicate. Retry with backoff on withdrawal or evidence of loss. |
| A dies, restarts on the port, hangs or answers at 1,100 ms | Retire 41 and grant B 42 atomically if 41 still holds the name. A busy graph can be replaced in error. |
| C claims during the check | Report a pending decision. C can watch and try against the winner. Never use A's failed check twice. |
| Locator outage | Keep existing bindings. Suspend grants. Restore records and counters, repeat unfinished checks and refresh watches. |

Watch the name from the lookup revision. Refresh on a gap. On learning of 42,
clients retire 41, show the break and rebind. Reject late renewals and
tell A to stop serving the name on contact.

**Partition risk.** If only the locator loses contact with A, an isolated
client can still book shipments with A after B wins. For strict orders
validate the registration when committing the effect, ordered against
takeover. Refuse if verification is unavailable.
Use a durable order id across retries. A check before sending leaves a race.

## Connection and channels

**Proposed.** The lower process identity selects one valid connection,
even a sole incoming one. Both confirm it and a fresh session id before
opening channels. Keep an established winner, close competing dials and
ignore late confirmations.

The provider with the lower identity assigns odd channel ids, the other even.
Check peer, registration, service, direction, offering, access, protocol
version and exact type definitions. Refuse mismatched or nonportable types.
Use the id both ways. Retire it on close. Drain and renew the session on
exhaustion.

| Channel | Checkout sends | Shop returns |
| --- | --- | --- |
| 7, delivery | Request Q for 5 kg | Q with `ok(10)` |
| 9, price | Join article 3, later release 3 | 3 → 30, then each change while subscribed |

On binding acceptance set `connected` true. Reserve room for a visible false
after accepted events and before any new true. Session loss breaks every
binding. Withdrawal or eviction affects only the binding
concerned. Distinguish a directional end, an application error and a broken
link. Discard partial messages on loss.

## The send path

**Proposed.** Queue typed changes per stream. Encode into a short queue per
connection direction. Each entry has a routing header and a shared immutable
body. Count a partial write against both queue limits. At capacity stop
encoding for that peer. Compact eligible changes behind the queue.

1. Reserve space for a whole delivery (one change or image piece). Refuse
   oversize deliveries. Return byte credit as fragments enter that space,
   then the slot when freed. Otherwise a delivery larger than the window
   can wait for its own last byte.
2. Rotate bounded fragments among streams with credit, in both directions.
   Send an image piece on 11, a reply on 7, then another piece on 11.
   Bound encoding and decoding work. Read while writes stall. Reserve a turn
   for checks, progress, cancellation and close. Order markers with data.
3. Encode once for identical content, types and access. Release each
   recipient's claim when it confirms a checked copy or leaves.
   A socket write cannot confirm receipt. Keep borrowed views through last use.
4. Signal pressure per stream. Graph callbacks never wait. Refuse excess
   requests. Disconnect a slow reader at the limit and free its claims.
   Report lag separately from withdrawal, or unknown cause if notice fails.

## Normal subscription

**Agreed.** Deliver every change in order while connected. Disconnect a
reader that falls too far behind. Retain no history for an absent reader.

**Proposed.** Join on the first local reader of a key, leave on the last.
Shop combines demand across peers. Late readers sample the current entry.
Distinguish invalid entries from removed keys. On loss release only that
peer's interests. Rejoin with the keys still wanted and sample again.

Preserve writer cycles even for disjoint keys. IBM and MSFT start at 10
each. IBM rises to 14, then MSFT falls to 6. The mean goes **10 → 12 → 10**.
Joining those cycles hides the peak. One write may carry both framed
changes. After a break restart the calculation or fetch history separately.

## Image service

**Agreed.** Use an image for the latest prices, parameters or reference
data. Send the initial image between begin and end markers, then updates
and removals. A fresh begin clears stale, invalidates the output and rebuilds
from nothing. Every entry is new, even an equal one. End marks completion.

### Compaction behind a full queue

**Proposed.** Give each of three processes one encoded slot. Till and Risk
drain theirs every cycle. Screen stalls. A starts with bid 10 and ask 11,
B with bid 6 and C with bid 4.

| Cycle | Till and Risk each take | Screen's slot after cycle | Screen's pending delta |
| --- | --- | --- | --- |
| 20 | C bid 5 | 20 | None |
| 21 | Remove A and B | 20 | Remove A and B |
| 22 | C bid 6 | 20 | Remove A and B, C bid 6 |
| 23 | Recreate A with bid 12 only, C bid 7 | 20 | A bid 12, clear ask, remove B, C bid 7 |
| 24 | Nothing | 20 → 23 after taking 20 | None |
| 25 | Nothing | Empty | None |

Encode four common bodies and one for Screen. A normal subscriber would
pin 21–23 and take each in order or disconnect. If all stall, encoding stops.

Start at the end of the queued prefix, here 20. Transfer unsent changes to
a typed delta before releasing their bodies. Remember initial membership
and shape, changed fields, removals and immutable values. Key A returns in
updates alone with its old ask removed (END-5). Sending only 23 would leave
B behind. Freeze the target on enqueue. Track receipt separately. Never
merge across a marker or freshness change.

Share work by selection and base revision. For *k* changed keys and *g*
groups budget *k × g* key visits plus payload work. Storage grows with
distinct keys touched and versions pinned, potentially the whole book.
Replace scalars and atomic values whole. Merge structs by field.

### From image to updates

**Proposed.** At a cycle boundary capture a stable view at revision 80 and
subscribe to later changes in one operation. Copying first could miss 81.
Tie a new image number to the binding, selection and source generation.
Send numbered pieces. If 81 raises IBM and 82 removes B during transfer,
follow end with one delta 80 → 82 containing both.

Bound that backlog. Check all pieces before end and the exact base before
each delta. Ignore duplicates and retired traffic. A gap, wrong base or
unmatched end makes the copy stale and requires a new image.

### Image subscription states

**Agreed.** Report publisher freshness on connection, before begin.

**Proposed.** A dash means no change. Keep stale true during recovery
until a fresh begin. Apply flags and the data they qualify in the same cycle.

| Event | connected | stale | initialising | Raw value |
| --- | --- | --- | --- | --- |
| First lookup or absent | false | unset | false | Invalid |
| Binding accepted | true | — | — | Keep copy |
| Publisher status | true | reported or still stale | — | Wait |
| Begin or reset | true | from source | true | Invalidate |
| Piece | true | — | true | Add entries |
| Last piece and end | true | — | false | Finish |
| Update or removal | true | false | false | Apply delta |
| Publisher lost | true | true | — | Keep copy |
| Link loss or eviction | false | true | — | Keep copy |

On loss a partial copy stays incomplete. Rebind while wanted. Begin retires
the old transfer. An empty book finishes valid, a missing price invalid.

### Two ways to go stale

**Agreed.** A stale copy stays readable. Recovery requires a full image.

| Loss | Who sees it | Recovery |
| --- | --- | --- |
| Client loses its server | Only that client goes stale and disconnected. This includes a direct link. | The server sends that client a new image. |
| Server loses its publisher | Every attached client goes stale while connected. | The publisher reloads the server. The server then reloads every client. |

**Proposed.** Track both causes. On rejoining a stale server, begin clears
local loss but carries upstream staleness. The client can finish connected,
complete and stale.

### The republishing server

**Agreed.** Serve directly or publish once to a server that holds the
dictionary and fans it out.

**Proposed.** For few clients let the publisher register `prices`. For
frequent joins give it a private name. The server subscribes once upstream
and alone registers `prices`. Use the same queues on both hops. Share common
pieces with independent cursors.

While rebuilding, serve the last complete cache as stale or wait for one.
Start fresh client images only from a complete upstream image. A frozen
copy can finish travelling stale. Abort incomplete transfers without an end.

## Request and reply

**Proposed.** Map Q to a local key at each end. Check provider start,
registration, session, channel and Q on reply. Never reuse Q in a binding,
even for equal parcels. Retire it on answer, cancellation, timeout or loss.

The client owns the deadline in evaluation time. Cancellation wins over
reply, reply over timeout. Take at most one answer per call per cycle.
Forward cancellation if possible. A taken answer stands.

Refuse an unsent request with a keyed error. If Shop might have acted,
the outcome is unknown. Let the deadline answer. Link status alone answers
nothing. Never resend automatically. A shipment may have left.

## Reference service

**Proposed.** A `feed` shares one value. Send current validity and value,
then changes and invalidations. References stay local. On return sample
again even if the source is quiet.

## Publish

**Proposed.** Send changes per publisher. Remove its entry on invalidation
or departure. On loss remove that peer's entries. Rejoin valid publishers
with current values. No receipt is implied. The adaptor owns the backlog.

## Two carriers

**Agreed.** Use byte blocks and a pool value. Signal pressure by message
and a socket direction's end by `last: true`.

**Proposed.** The locator offers TCP, also locally, and an optional local
rendezvous. Verify co-location, boot identity and access before mapping.

| Rule | TCP | Shared memory |
| --- | --- | --- |
| Route | Frame by length and channel. Reads split or join writes. | Open by channel. A single-writer log per stream implies the id on data. |
| Share | Retain pooled blocks until all claims end. | Append once to immutable segments with one cursor per reader. |
| Schedule | Rotate fragments. `tcp_pressure` covers the socket. A stall delays all queued bytes. | Rotate across ready logs. Skip stalled cursors. |
| End | Close a channel by message. Reserve `last` for the socket. | Revoke the slot generation. Detect death by process notification and lifetime lock. |

Publish the commit word last with release ordering. Read with acquire.
Check ownership, generation, layout, lengths, offsets, alignment, tags and
deltas before typed access. Accept only monotonic progress within the
reader's committed range. Without enforced immutability or a trusted writer,
validate a stable private copy or refuse access.

Reserve pages. A suspended reader can hold a view after eviction. Never
overwrite it. Charge retired mappings until released and refuse readmission
over budget. A waking reader checks its generation before delivery.

## What a graph sees in HGL

**Agreed.** Clients can ask for connection state as a property and otherwise
use the ordinary result. Every networked service carries `connected`.
The image view has four fields in one struct.

**Proposed.** Local calls report connected. At remote binding reject
references and types that cannot be sent. Name the declaration in the
error. Hold sampled values without ticks on loss.

Order transitions with data. Plain channels may merge disjoint deltas.
Wrap each lossless change or marker in an atomic envelope and take one
per cycle. Process a `burst` member by member. Local `conflate` cannot
change the offering. Runs share no clock or cross-stream order.

```hgl
struct Subscription<T> {
    value: T
    initialising: bool
    stale: bool
    connected: bool
}
```

Use a book (`dict<str, i64>`) or a single price (`i64`) as `T`. Give begin
its own cycle even for one wire message. END-4 forbids refilling an
invalidated endpoint in that evaluation. MAP-7 keeps a child if its key
leaves and returns in one cycle. A separate reset stops every child of
`map(f, book.value)`. Returning keys start new children. Apply end with
the final piece, or alone for an empty image.

| Cycle | Event | Raw book | Screen holding complete data | Quoter |
| --- | --- | --- | --- | --- |
| 1 | Complete | IBM 10, MSFT 20, OLD 4 | Show all | On |
| 2 | Publisher lost | Same | Mark stale | Off |
| 3 | Fresh begin | Invalid | Keep old book, show loading | Off |
| 4 | Piece | IBM 10 ticks again | Still loading | Off |
| 5 | Piece and end | IBM 10, MSFT 21 | Replace book, remove OLD | On |
| 6 | Update | IBM 12, MSFT 21 | Update IBM | On |

Quote only with a valid price and
`book.connected && !book.stale && !book.initialising`. Withdraw when
a flag alone disables quoting. A screen can show pieces or use
`last_complete_image(book)`.
This helper holds the prior result until end, replaces it with removals
in one cycle, then tracks updates. Mapping over it keeps IBM and MSFT
children. Read the original flags.

## Limits

**Proposed, unmeasured.** Charge partial sends and pinned versions per
reader. Count shared storage once per process. Measure lag from the oldest
pending change.

| Setting | Initial value | Action |
| --- | --- | --- |
| Peers per process | 32 | Test 1–32 connections. |
| Heartbeat | 2 s, suspect at 3 misses | Refresh discovery. |
| Takeover | 2 probes, 500 ms apart | Accept either reply before 1 s. |
| Retry | 250 ms to 8 s | Double on failure. |
| Queue per direction | 4 fragments or 64 KiB | Stop encoding at either bound. |
| Turn per stream | 16 KiB with header | Reserve 4 KiB per round for control. |
| Window per stream | 64 KiB and 2 delivery slots | Skip streams without credit. |
| Delivery | 1 MiB | Split images. Refuse larger changes. |
| Subscription lag | 4,096 changes, 16 MiB or 5 s | Disconnect at the first limit. |
| Stream pressure | High 75%, low 50% | Signal at any high, clear below all lows. |
| Mappings per reader | 8 segments of 1 MiB | Count retired segments until release. |
| Process budget | 256 MiB with reservations | Refuse work or disconnect slow readers. |

## What remains open

**Proposed scope for #127.** Settle the property spelling, image view API,
optional helper, encoding, versions, peer authentication, permissions,
durable registration and strict commits. Measure limits. Allow for several image
servers and partitioning by key when scaling beyond a few connections.

## Implementation slices

**Proposed after acceptance.** Start on hgraph without waiting for the
hgl-rust engine loop. Reuse `std.socket` with `tcp_service` and `tcp_sockets`
from #88, block `bytes`, slicing, integer conversion and `BufferPool`.

Extend the proposed `std.link` contract and tests together. Use scripted
events and virtual time. Keep real peers in integration tests.

| Slice | Files | Demonstration | Waits for |
| --- | --- | --- | --- |
| 1. Parcel | `modules.md`, `link.md`, `link.hgl`, `frame.hgl`, `locator.hgl`, test `link.hgl`, script `link-peer`, `tests.toml` | Two processes on one machine. Register Shop in a one-entry locator. Checkout looks it up, sends 5 over TCP and gets one keyed reply of 10. Simulate split frames. | Module contract, buffers, TCP listen and connect |
| 2. Session | `session.hgl`, `request.hgl`, test `link_session.hgl` | Cross dials, serve both ways, reject a type mismatch and a late reply after rebind. | 1 |
| 3. Takeover | `locator.hgl`, `registry.hgl`, test `link_locator.hgl` | Race claims, hang A, reuse its port, restart between grant and reply. | 2 and durable storage |
| 4. Fairness | `queue.hgl`, `tcp.hgl`, test `link_queue.hgl` | Stall one stream. Pass a reply between fragments. Check credit and releases. | 2 and pooled buffers |
| 5. Normal | `subscription.hgl`, test `link_subscription.hgl` | Checkout gives 40. Check the peak of 12, eviction, visible gap and no replay. | 4 and ordered delivery |
| 6. Image | `image.hgl`, test `link_image.hgl` | Check five encodings, reset in one message, equal keys and gaps. | 4 and structural deltas |
| 7. Cache | `republish.hgl`, test `link_cache.hgl` | Lose either hop and both. Rejoin stale. Reload all clients. | 3 and 6 |
| 8. Feed, publish | `feed.hgl`, `publish.hgl`, test `link_state.hgl` | Sample a quiet feed. Remove one peer's publishers. | 4 and 5 |
| 9. Rust TCP | `connector.rs`, `tcp.rs`, `link.rs`, test `link_tcp.rs` | Match hgraph traces. Receive during a busy graph. Integrate with hgl-rust 8a. | 1–2, services and connectors 6a–6c, engine loop and TCP 7a–7b, listener |
| 10. Shared memory | `log.rs`, `view.rs`, test `link_memory.rs` | Repeat TCP cases. Kill a writer. Revoke a suspended reader without overwriting its view. | 9, segmented log 8b, typed layout 8c |
