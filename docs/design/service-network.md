# A network for HGL services

**Design for #127.** The owner's decisions are marked **Agreed**.
Other rules and API spellings are **proposed**.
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
identity and grant. During locator loss only a broken binding may retry a
still current route. Require the same process, implementation and grant.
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

**Proposed.** `feed` and `image` depend only on `codec`. Other layers
above `wire` use only `wire`. The engine supplies events, monotonic time
and random draws. Drain `poll` within budget. Call `tick` at the next
deadline. Equal inputs give equal actions. Reject bad input before
allocating. No layer waits for I/O, reads a clock or starts a thread.

To open a channel the binding checks service, offering, direction,
selection and access. It asks `locator` to verify starts and grant, and
`codec` to compare types. Only matching bindings may share plaintext
for identical authorised content. Route and encrypt per peer.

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

HGraph's `tcp_sockets` worker reports pieces and pressure in `TcpEvent`.
It lacks read times and write progress. Require its native loop to stamp
each positive read and write with session, direction, count and monotonic
time and drive the link timers there. Neither graph arrivals nor peer
receipts can supply those times.

The loop cannot interrupt a cycle. Allow 80 ms per end for all graph work
between turns, including the longest cycle. Add 20 ms per end for loop
work and scheduling and 50 ms transit including bytes ahead. From due
heartbeat to peer observation allow **G = 100 + 50 + 100 = 250 ms**.

Require **S + G < D**. Here 2 s + 250 ms < 6.25 s. Recalculate for
longer cycles or slower links.

### HGraph today

The web extension limits HTTP/2 connections per host and overall.
Services have no per-pair limit. Wiring rejects duplicates. Discovery
is research. There is no live locator, provider stop timer or takeover rule.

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

Each end allows T from dial or accept through its own confirmation, then D of
silence. On failure or expiry stop use, mark dead and close. Ignore stale
steps, writes and timers. While needed, permitted diallers retry after
a random wait with fresh dial ids.

| Interruption | Action |
| --- | --- |
| L dies before or after Choose | H retires on known failure or by T if pending, D if open. |
| x fails before confirmation | Each retires on error or timeout. Retry from scratch. Never promote y. |
| Confirm or Confirmed lost | Answer duplicates. Retire by T if pending, on close, replacement or D if open. |
| y closes slowly or a third dial arrives | L rejects extras once pinned. H follows L. Discard losers locally by T without delaying x. |
| Either end restarts | Verify the new identity or wait for discovery. Retire the old pair, reject its traffic and start afresh. |
| L loses 2 while H still uses 1 | L's retry names 2. H retires 1 even if it missed 2. Keep any newer choice and its deadline, pending or live. |

For the current pair of starts, a retry naming n proves retirement through n.
Retire those sessions on the first authenticated open or close, even after T.
Refuse the expired dial. Never reopen a retired session.

L retires earlier sessions before Choose, H before Accept. Even if Confirmed
is lost, the two ends cannot send data on different connections.

### Heartbeats only in silence

**Agreed.** Each end watches the whole connection independently. Use the
same two intervals for TCP, shared memory and the link to the locator.

- **Send after S.** Send a heartbeat only after S of outbound silence.
  Any outgoing byte restarts S. Receiving alone leaves S running.
- **Dead after D.** Any byte received restarts D, even part of a long
  message. Sending never restarts D. After D of silence **stop using the
  connection, mark it dead, then close it**, even if the socket is still
  open. Ignore all later arrivals.

**Proposed.** Start both timers at confirmation. Order carrier progress
by monotonic time before expiry at the same instant. A read by D counts
even if the graph runs later. A queued write at S counts for nothing.
Keep one pending heartbeat. Recheck S before its first byte and cancel
it if another write made progress. No echo is required.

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
Use each both ways, once per session. Before 64-bit exhaustion stop
admission, drain for at most S, visibly break survivors and renew the
session. Link failure ends each channel once with a reason.

**Credit.** Use fresh offer numbers per channel and direction. The receiver
reserves a slot and both byte limits (encoded and decoded) under local caps
before Grant. Grant or refuse on reserved control. Ignore retired offers.
Match replies and fragments to the offer. Check length, offsets and
coverage. Return window credit on checked copy and the slot on release.
A 1 MiB piece can cross a 64 KiB window. Read while writes stall.

**Producers.** Offer typed cycles, pieces or deltas. Preserve whole
`feed` cycles. For `image` offers after End see §7. Never cancel on a
value change. Every Grant leads to a write. At first write atomically
recheck both limits and freeze the input unless already frozen. On
refusal back off within limits or break visibly.

**Choose before encoding.** Rotate ready channels with credit and space.
Ask the winner for up to 16 KiB including headers. Rotate even mid-message.
Skip 11 at zero credit and serve 7. Report progress and release by opaque
cursor. Receipt or departure ends a copy claim.

**Close** follows all earlier data. **Abort** finishes committed frames,
cancels unsent fragments and sends the channel, last committed offset and
reason. Keep complete messages through that point. Discard partial data,
release reservations and free pins after last use. Rotate controls ahead
of new bulk even at zero credit for abort, offer, grant, refusal, cancel,
credit, open, close, challenge and heartbeat. Never pass committed bytes.

### TCP

**Agreed.** Use `bytes` and a `BufferPool` value. Signal pressure. Only
half-close uses `last: true`.

**Proposed.** One ordered writer. On untrusted links use mutual TLS 1.3
without early data. Charge all queues through drain or cumulative receipt.
`tcp_send` lacks drain reports. Rising `tcp_pressure` delays all streams.
Pause before `max_unsent` (STDSOCKET-4–6, 21).

**Progress.** Of eight 512-byte control slots each way reserve one for a
query and one to answer the peer. When blocked send one numbered query. Its
cumulative receipt frees the query and preceding bytes. Only then send
the next query, freeing the prior answer on arrival. Test six offers
each way at zero credit using receipts alone.

Cap each direction at **84 KiB** including headers and partial writes.
Four 16 KiB bulk frames leave 4 KiB control and one 16 KiB urgent slot.
At a guaranteed 4 KiB/ms, an **admitted** urgent block waits at most
**68 / 4 = 17 ms** to start. A full queue drains in **21 ms**.

**From readiness.** Reserve the next urgent slot for the oldest waiting
turn. Admit one credited block per stream without backlog. Fix J in
advance from maximum receipt delay, scheduling, encoding and submission
time beyond drain. With K earlier waiters allow
**(K + 1) × (21 ms + J) + 17 ms** to first byte, **437 ms + 20J** for
K = 19. For the last byte replace 17 by 21. Budget one block per
(21 ms + J) at this rate. Even a 1 ms slot cannot serve four arrivals/ms.
No bound holds on a stalled link.

### Shared memory

**Proposed.** Verify host, boot, identities and access. Share immutable
bodies with private cursors keyed by session and channel. Isolate groups.
Start new pages on membership change. Revoke by generation and recheck
on wake. Retain loans until release or proven process death.

Publish with release, read with acquire. A new commit resets S here and
D at the peer, even for fragments, receipts or idle heartbeats. Rereading
a slot adds no time. Check owner, generation, range, alignment and layout.
If unstable, copy privately and validate or refuse.

## 5. codec · Pause inside a value

**Agreed.** Compare types independently of library releases. Serialise in
blocks and resume exactly where the last block ended. The `codec<T>()`
operator returns a plain `Codec<T>` value with the codec name, byte format
number and paired functions for resumable encoding and decoding. `via`
builds that value from two ordinary conversions, such as `Price` to `i64`
ticks and back.

**Agreed.** A struct's serialised type description includes its qualified
name (module and type). At channel open, `shop.Price` matches neither
`market.Price` nor `shop.Delay`, even with identical fields and codecs.

**Agreed.** V1 requires identical fields in both directions. Refuse a
mismatch at channel open with the field path and both types, for example
`Quote.ask` (absent versus `Price?`). A future version could let a reader
treat a missing `ask` as null. A reader without `ask` must always reject
a sender that declares it.

**Proposed.** Select by type from the binding's table even inside a
dictionary. Default unless overridden. Reject ambiguity. The struct
codec writes the name in the descriptor and omits it from each value.

Compare short fingerprints of canonical descriptors for keys, inputs,
results, errors and deltas. Include qualified names, type arguments,
ordered field names, nested types, cases, codec names and byte formats.
Start on a match. Otherwise exchange descriptors.
Refuse with the first differing path and both types. Always validate bytes.

Before credit, bound encoded bytes and decoded space including workspace
from type limits or size metadata, without encoding. Require this of
custom codecs too. Reject missing bounds, overruns or zero progress.
Save keys, offsets, bounded stack and partial scalars. Resume mid-string
without whole buffers or steady-state allocation in either direction.
Fixed input gives identical bytes at every split.

## 6. feed · Normal subscriptions and requests

**Agreed.** Preserve the path while connected. Break on excess lag.
Restart without replay.

**Proposed.** One copy per process. Join on first reader, leave on last.
Match binding, key and join generation on every event. A late reader
samples the current valid entry once, even if quiet (SVC-37).

Sample and subscribe at one writer cycle boundary. Resample **every**
wanted key on reconnect. Distinguish present with state, invalid and
absent. Clear 30 if article 3 disappeared. Release only the lost peer's
interests.

Pin each selected cycle through receipt. Reassemble it atomically. At a
gap, impossible size or first lag limit request Abort on that channel.
If credit stops mid-cycle, at 5 s finish the committed frame and abort.
Drain complete earlier cycles, then break for lag. Siblings continue.

IBM and MSFT start at 10 each. One read brings two cycles. IBM rises
to 14, then MSFT falls to 6. The mean goes **10 → 12 → 10**. Between
cycles the connector collapses these disjoint dictionary offers even
for `burst`, losing 12 (CSVC-20.5).

### Request and reply

**Proposed.** Before admitting Q reserve the negotiated maximum encoded
and decoded reply, including errors. If either end cannot guarantee
those limits, refuse before dispatch. Map Q once to local keys. Check
starts, grant, session, channel and Q. Never reuse Q within the binding.

- A complete validated reply in its slot retires Q from transport
  immediately. Link loss cannot replace it. Recheck the grant when
  handing it to core. Grant retirement before then discards the reply,
  breaks the binding and leaves the original graph deadline.
- Cancellation or timeout retires Q. Forward cancellation if possible.
  Refuse by key only if certainly unsent. Otherwise link loss or grant
  retirement ends a pending transport request once with
  `Lost(ExecutionUnknown)` and the text
  “Connection lost. The service may have executed the request.”
  Keep the graph deadline. Never resend. Reconcile by durable order id.

Once core takes the reply, a change of grant cannot retract it.

**Agreed (CSVC-17, 25–27, 35–36).** Removal wins over reply, reply over
evaluation-time timeout. Core can take several responses but delivers
at most one per call per cycle. A taken reply cannot time out. Client
removal drops responses still waiting.

### Reference, publication and channels

**Proposed.** A `feed` shares a local endpoint. Send validity and state,
then ordered changes and invalidations. Resample on return, even if
quiet. References stay local.

For `publish` the adaptor orders joins, changes and removals. Invalidation
or departure removes the entry. On a break remove only that peer's entries.
Rejoin with all valid values. The run never queues, refuses or collapses
publications (CSVC-43–46). No caller receipt.

Channels send whole readable arguments and receive deltas. Distinguish
directional end, application error and link loss. Bound all three
backlogs. Signal pressure, then break on overflow.

### Ordered breaks

**Proposed.** Use an internal `atomic<Event>` channel without `conflate`.
Tag each cycle, marker or transition with binding and grant. Carry flags
with data. Connector status has no order against arrivals (CSVC-13.3).
Reserve space to stage `burst` members in order. Publish one event per
binding per graph cycle. On link loss stop intake, drop fragments and
drain while the grant holds. Eviction affects one binding.

**Takeover or withdrawal cuts at the last graph commit.** Serialise
grant changes with service publication. Install 42 or withdrawal, stop 41,
invalidate its cached routes and pending dials and drop staged 41 events
together. Even terminal failure leaves 41 pending in the connector
(CSVC-40.3). Take it but recheck the grant and discard it before service
publication. Recheck on retry. Give each break a separate
`connected = false` cycle before any new true. Hold unchanged selections
without ticking. Rebind and resample on a valid grant.

## What a graph sees in HGL

**Proposed spelling.** Observe `service_state(shelf).connected` on the
call or direct alias by instance and key. Reject derived expressions.
For resultless `audit(event)` observe `service_state(audit)` at the same
binding, type and path. Late observers sample state without a second call.

Local is up. Remote starts false and rises only on binding acceptance.
Show locator wait and `pressure` separately. Latch lag, withdrawal,
retirement, loss or unknown until rebind. Show retirement to the provider.
Flags can tick alone. Warn for known external effects without an observer.

**Agreed (SVC-2).** A `feed` takes no arguments, a `subscribe` one key.
**Proposed.** Wire image adaptors over either. Keep `price(3)` lossless.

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

Share four bodies. Detach Screen after 20. Compact touched keys privately
against 20. Clear A's ask and remove B (END-5). Sending only 23 leaves B.
As 20 → 23 freezes, rejoin atomically after 23 on either carrier.

### From image to updates

**Proposed.** Begin names binding, selection, source generation and image.
Count N selected keys at Begin. Visit up to N in key order. Pin values at
first write. Track changes behind the cursor even mid-value, one structural
correction per key. Omit additions removed before sending.

At the next cycle boundary pin the unvisited suffix and corrections through
R and subscribe beyond R atomically. Send both before End(R). Start with
1 and 2. Send 1, replace it with 3. Send 2, replace it with 4. Stop at two.
Remove 1 and 2, add 3 and 4 before End. Require stable bounds per initial
piece or refuse admission.

Check identity, generation, selection, image, revision and numbered
coverage against End's count. Compact before encoding and connector
admission. Never cross markers, freshness changes or generations.

**After End (operator decision).** A delta is a cut from one publisher
revision to a later one. It carries each affected key's net change.
One offer covers one whole delta. Ask for spare room from the first
offer, up to the stream limits.

While the offer is open, merge whole publisher cycles as long as the
result fits both offered limits. The first cycle that exceeds either
closes the delta at the preceding revision. Never change a closed delta.
Collect that cycle and its successors in the next delta, collapsing by
key against the frozen cut.

Keep at most two deltas per reader, one offered or being written and
one collecting. Each is at most one image. Charge both to the reader's
memory. Reset that reader on excess.

Make no offer for an empty collection. Keep its base. If the offer
closes empty, a numbered empty delta spends the Grant and advances
without a tick. Split large deltas into blocks. Rotate channels between
blocks. The reader holds the parts, checks the exact base and applies
the cut in one step at the last block.

From (A,B) = (0,0), publish A=1, B=1, A=2. Cutting after the second
or third cycle gives (1,1) or (2,1), never (2,0). Ignore retired traffic
and proven duplicates. On a gap, wrong base or bad End break before
applying, mark stale, hold state, free buffers, reject late End and reload.

**Virtual trial.** Allow 5 ms each way, immediate grants and ample credit.
10,000 waiting keys arrive in one delta after 15 ms plus transfer time.
Add a key or grow a string every 10 ms. With room for the next change,
check that the reader trails by at most two deltas. Force overflow too.
With instant writes allow 20 ms to write plus 5 ms in transit.

### Image state and recovery

**Agreed.** Report publisher freshness before Begin. Stale copies are
readable. A fresh Begin clears stale.

**Proposed spelling.** `let book = image_view(prices)` groups a book or
price endpoint and flags in a struct. Only images add `initialising` and
`stale`. The call still returns `T`.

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
Only Begin clears local loss. Only a fresh Begin clears upstream stale.
Status, End and queued updates cannot clear it. Loss mid-load leaves
`initialising` true. End alone completes an empty book. A missing key
finishes invalid with `initialising = false`.

### Finishing a large load

**Proposed.** Allow 5 s from acceptance to Begin or explicit “no image
yet”. After the latter, a promise starts 5 s to Begin. Fresh status
commits to Begin. Repeats and sibling traffic cannot extend either wait.

Admit walk, sealed suffix, corrections and framing together. From first
Begin through End allow their byte cap divided by rate plus slack across
resets. Reserve post-R changes separately. Only new checked coverage resets idle.
On expiry or excess resets break, mark stale, free buffers and stagger retries.

### The republishing server

**Agreed.** Serve directly or via a cache. Re-image a returning client
alone. Publisher loss makes all clients stale while connected. Reload
the cache completely, then reset each client with a full image.

**Proposed.** Register the cache alone. Subscribe once upstream. Share
frozen pieces with private cursors. Screen leaves, then the publisher
dies. Till stays connected but stale. Screen may return to a complete
stale copy and stay stale through End. A cold cache says “no image yet”.

**In the graph.** Even in a burst give Begin its own cycle (END-4).
Commit flags with data and the last piece with End. Raw `map` children
restart even for equal keys (MAP-7). Quote a valid price only while
`book.connected && !book.stale && !book.initialising`. Withdraw on a flag alone.

Start with IBM 10 and OLD 4. After Begin, IBM 10 ticks anew.
MSFT 21 arrives with End. The optional
`last_complete_image(book)` keeps IBM's child, drops OLD and adds MSFT
at End, then follows updates. Apply removals and unset fields structurally.
Whole reads can fail (END-8). Preserve the flags.

## 8. locator · Registration and takeover

**Agreed.** On a rival claim check the holder at once, even after a
heartbeat. Failure permits takeover.

**Proposed.** Register fresh process and implementation starts, listen and
advertised addresses, dial direction and carriers. List one provider per
name with route, role, selection, optional zone and rising 64-bit grant.

1. B claims `shop`. Challenge A's serving graph at the address saved with
   41, even without a route after restart. If A reports meanwhile, repeat
   the same challenge on its session. Authenticate replies by fresh nonce,
   name, both starts and grant. A report gives no proof and no extra time.
2. Retry at 500 ms. Accept either reply through 1 s by locator time.
   Extend for cold setup and retries. A reply bars B until withdrawal
   or loss. Only silence for the full interval gives B 42. C waits to
   challenge the winner.
3. In one durable commit verify B's epoch is live, this exact attempt and
   nonce are pending and A still holds 41. Store counter, decision and
   either withdrawal or grant with both starts and challenge address.
   Only then reply. Recheck before activation or renewal.

**Lost reply.** Serialise claims per name. Bound scopes (name, both claimant starts,
epoch) across reconnects. Save inputs and decision for exact retries.
Reject conflicts and old numbers. Keep only the sequence floor after ACK.

Issue rising epochs with fixed expiry. Expiry or restart cancels pending
claims. Durably revoke epochs before freeing even unacknowledged records.
Ignore old replies and timers. Fresh claims need a live epoch and full
challenge. Grants survive. Recover only the current grant by name and
both starts without a contest.

### When the locator disappears

**Agreed.** Keep services and existing connections running. There is no
self-stop option. New registrations and lookups wait visibly. Each
process registers again automatically with its identity and grant.

**Proposed.** Durably increment the locator run at every start before
serving snapshots or watches. On missing or rolled-back history suspend
publication and grants. Fence old authorities, holders and retries.
Recover higher ranges outside restored storage. Never wrap.

Collect for 20 s before new grants. Randomise reports over 0–2 s and retry
to ACK. Routes need a report matching the current grant and both starts.
No fallback to challenge addresses. After 42 tell 41 to end only `shop`.

**Watch.** Snapshot and subscribe at one **(locator run, revision)**.
Authenticate the pair on snapshots, updates, ACKs and heartbeats. Compare
run first. Ignore earlier runs. Start each run at revision 1. Advance on
every owner or route change. Send the durable grant and both starts,
withdrawal or no prior grant, plus any route.

After (1, 4) accept snapshot (2, 1) with 41 and no route. Keep the matching
binding, queue and cached retry. New lookups wait. A's report at (2, 2)
wakes each once. Late (1, 3) cannot replace its route. On 42 or withdrawal
at any new position retire 41 before ACK (§6).

Apply once in order before ACK. Retry each position until its ACK.
Re-ACK duplicates. Bound history. Require the current position on traffic or idle
heartbeats within D. On gap, overflow, new run or expiry show watch loss
and resnapshot while serving. Test 41 → 42 → 43 losing 42 and 43 separately.

**Orders during a partition.** A may still serve isolated clients. For
strict effects check and commit atomically with grant changes or durably
fence 41 and earlier at every destination before activating 42. A local
maximum misses A before B's first order. Finish interrupted fences.
Refuse unverifiable commits. Deduplicate by durable order id.

## Limits and admission

**Proposed, unmeasured.** Charge socket and TLS buffers, partial writes,
typed queues, pins, snapshots, assembly and active or retired views.
Count shared storage once globally. 32 × 64 MiB could reach **2 GiB**.
All must fit in **256 MiB**.

Reserve control, replies and existing commitments first. Rotate grants
within both caps. At capacity refuse new work, return existing credit
and visibly break a feed if its next cycle cannot fit.

| Setting | Trial value | Action |
| --- | --- | --- |
| Peers | Up to 32 | Admit within peer and process budgets. |
| Send (S) | 2 s of outbound silence | Send one heartbeat. Same S and D for the locator. |
| Dead (D) | 6.25 s of inbound silence | Stop use, mark dead, then close. |
| Challenge | Two warm 500 ms rounds | Accept either reply through 1 s. |
| Turn | 1 ms across peers | Read, encode, write up to 64 KiB each. Reserve 4 KiB each for control. |
| Bulk | 4 frames or 64 KiB | Stop at either limit per direction. Rotate at 16 KiB including headers. |
| Reserved | 8 controls and 1 reply | Give control 4 KiB and reply 16 KiB. Total 84 KiB per direction. |
| Window | 64 KiB, 2 slots per stream | Reserve both bounds. Image pieces up to 1 MiB. |
| Lossless | 4,096 cycles, 16 MiB, 5 s | Abort at first limit. Time the oldest pending cycle. |
| Image | 32 MiB load, 16 MiB after R | At 1 MiB/s allow 32 s plus 5 s grace. Abort at 5 s idle or third reset. |
| Dial (T) | 3 s through confirmation | Include setup. Duplicates never extend T. |
| Retry | Random 250–500 ms | Double upper limit to 8 s. At most two concurrent reloads. |
| Locator | Collect for 20 s | Spread registrations over 0–2 s before granting new ownership. |
| Pressure | High 75%, low 50% | Set per stream at any high, clear below all lows. |
| Memory | 64 MiB per peer | Enforce 256 MiB total. Include up to 8 MiB of mappings per reader. |

32 × 5 streams with two 1 MiB slots need 320 MiB. Retiring 32 disjoint
8 MiB mappings costs 256 MiB. Reserve up front. Eviction cannot free a loan.

With a 64 KiB window and 500 ms between credit returns the ceiling is 128
KiB per second before headers. Negotiate a lower rate and a longer
deadline or decline the load before Begin.

### Trial on one connection

**Proposed.** Test mux alone in virtual time with one then two 64 MiB
sources. Send 64 bytes on 20 small streams every 5 ms together, then
staggered. Start with the urgent slot occupied. Guarantee credit at each
release. At 512 KiB/ms and J ≤ 50 µs, check every scheduled send through
its last byte within 21 × 84 / 512 + 20 × 0.05 < 4.45 ms. Check intact
transfers and equal spare shares within one block.

Benchmark against threaded Zenoh on direct TCP with identical messages,
credit and graph work. Run on loopback and two machines over a real link
with and without controlled packet loss. Fix loss profile and numerical
reply deadline per link beforehand.

Send 10,000 numbered 64-byte deltas per second and eight 16 KiB image
pieces. Compare immediate release with holding both slots for 1 s in
every case. Drain TCP. Piece three must wait while replies progress.
Check order and revision.

From piece two schedule one 32-byte order per ms, one outstanding. Time
from scheduled issue to graph echo on the caller's monotonic clock.
Require at least **99.9%** on time in each condition over 100 one-second
windows (99,900 of 100,000). Count skipped, unanswered and late as misses.
Rank missing replies last. Report p99.9, misses, threads and allocations.

Repeat with mutual TLS. Report p99.9 change and extra loop CPU µs per
16 KiB each way separately. At 64 KiB each way, eight units share 1 ms,
125 µs each before other work.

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
