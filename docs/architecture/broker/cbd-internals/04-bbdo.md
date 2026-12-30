# 4. The BBDO protocol layer

Source: [`core/bbdo/basic_stream.cc`](../../../../broker/core/bbdo/basic_stream.cc) (framing, acknowledgement),
[`core/bbdo/stream.cc`](../../../../broker/core/bbdo/stream.cc) (negotiation),
[`core/bbdo/acceptor.cc`](../../../../broker/core/bbdo/acceptor.cc),
[`core/bbdo/internal.cc`](../../../../broker/core/bbdo/internal.cc),
[`core/src/io/events.cc`](../../../../broker/core/src/io/events.cc)

BBDO (Broker Data Objects) is layer 7: it turns `io::data` objects into bytes and back, negotiates
the session, and carries the acknowledgement counter that drives flow control all the way up to the
muxers.

---

## Event identity

Every event type is a 32-bit id: `category << 16 | element`, built by `make_type()`. Categories are
`io::neb`, `io::storage`, `io::bbdo`, `io::bam`, `io::extcmd`, `io::local`… and the element ids live
in [`bbdo/events.hh`](../../../../bbdo/events.hh).

A type only exists at runtime if a module registered it in `io::events`:

```cpp
e.register_event(make_type(io::storage, storage::de_pb_metric),
                 "pb_metric", &storage::pb_metric::operations);
```

[unified_sql/src/main.cc:136-137](../../../../broker/unified_sql/src/main.cc#L136-L137). Two overloads exist —
one with a `mapping::entry` table for legacy events
([events.cc:86](../../../../broker/core/src/io/events.cc#L86)), one without for protobuf events
([events.cc:110](../../../../broker/core/src/io/events.cc#L110)). The `operations` struct is what BBDO calls to
serialize/unserialize.

BBDO registers its own control events (`version_response`, `welcome`, `ack`, `stop`,
`EngineConfiguration`) at [internal.cc:40-58](../../../../broker/core/bbdo/internal.cc#L40-L58), then registers
itself as protocol 7→7 at [internal.cc:60](../../../../broker/core/bbdo/internal.cc#L60).

## Framing

16 bytes of header ([internal.hh:30](../../../../broker/core/bbdo/internal.hh#L30)), big-endian:

| Offset | Size | Field |
|---|---|---|
| 0 | 2 | CRC16-CCITT over bytes 2..15 |
| 2 | 2 | payload size |
| 4 | 4 | event type (`category << 16 \| element`) |
| 8 | 4 | `source_id` |
| 12 | 4 | `destination_id` |

Write side [basic_stream.cc:479-487](../../../../broker/core/bbdo/basic_stream.cc#L479-L487) (legacy mapping) and
[basic_stream.cc:489-523](../../../../broker/core/bbdo/basic_stream.cc#L489-L523) (protobuf).
Read side [basic_stream.cc:917-928](../../../../broker/core/bbdo/basic_stream.cc#L917-L928).

```mermaid
flowchart TB
    R1["_read_packet(BBDO_HEADER_SIZE)<br/>basic_stream.cc:904"] --> R2["parse size / type / source / dest<br/>verify CRC — basic_stream.cc:917-928"]
    R2 --> R3["_read_packet(HEADER + packet_size)<br/>basic_stream.cc:953"]
    R3 --> R4{"packet_size == 0xffff ?"}
    R4 -->|"yes"| R5["chunk of a split event<br/>buffer it and read the next one"]
    R4 -->|"no"| R6["unserialize(event_id, source, dest, pack, size)<br/>basic_stream.cc:1021"]
    R5 --> R1
    R6 --> R7["io::data ready for the feeder/failover"]
```

Payloads ≥ `0xffff` are split into chunks each flagged with size `0xffff`
([basic_stream.cc:458-476](../../../../broker/core/bbdo/basic_stream.cc#L458-L476)) and reassembled on read
([basic_stream.cc:985-1049](../../../../broker/core/bbdo/basic_stream.cc#L985-L1049)). A CRC mismatch is logged and the
packet dropped ([basic_stream.cc:922-928](../../../../broker/core/bbdo/basic_stream.cc#L922-L928)).

`unserialize()` ([basic_stream.cc:192](../../../../broker/core/bbdo/basic_stream.cc#L192)) looks the type up in `io::events`;
an unknown id is logged as *"event was not registered"*
([basic_stream.cc:286](../../../../broker/core/bbdo/basic_stream.cc#L286)) and skipped — which is exactly what happens when
a poller runs a module the central does not have.

## Negotiation

`stream::negotiate()` ([stream.cc:117](../../../../broker/core/bbdo/stream.cc#L117)). The connector plays
`negotiate_first`, the acceptor `negotiate_second` — see the call site in the BBDO acceptor at
[bbdo/acceptor.cc:87-115](../../../../broker/core/bbdo/acceptor.cc#L87-L115).

```mermaid
%%{init: {"sequence": {"useMaxWidth": false, "actorFontSize": 15, "messageFontSize": 14, "noteFontSize": 13}}}%%
sequenceDiagram
    autonumber
    participant c as connector (poller side)
    participant a as acceptor (cbd side)

    c->>a: welcome (version + extensions + poller_id/name + peer_type)
    Note over a: negotiate_second:<br/>keep min(version), stream.cc:207-211
    a->>c: welcome (agreed version + its own extensions)
    Note over c,a: both compute the intersection of extensions<br/>stream.cc:280-308
    c->>c: set_substream(TLS / compression) if agreed
    a->>a: set_substream(TLS / compression) if agreed
    Note over c,a: session is now open — events flow
```

- Welcome packet: `version_response` for BBDO ≤ 3.0.0, protobuf `pb_welcome` above
  ([stream.cc:135-141](../../../../broker/core/bbdo/stream.cc#L135-L141)).
- Peer identity (`poller_id`, `poller_name`, `broker_name`, `peer_type`, `extended_negotiation`) is
  read from the welcome and stored on the stream
  ([stream.cc:264-277](../../../../broker/core/bbdo/stream.cc#L264-L277)); this is what feeds
  `applier::state::add_peer()` and the `GetPeers` gRPC call.
- A different **major** version aborts the connection
  ([stream.cc:182-196](../../../../broker/core/bbdo/stream.cc#L182-L196)); a lower minor just downgrades.

### Extensions

After the handshake, each locally-configured extension present in the peer's list is instantiated
and pushed **under** the BBDO stream ([stream.cc:280-308](../../../../broker/core/bbdo/stream.cc#L280-L308)):

```cpp
std::shared_ptr<io::stream> s{
    proto_it->second.endpntfactry->new_stream(_substream, neg == negotiate_second, ext->options())};
set_substream(s);
```

That is how TLS and compression can be enabled without both sides having identical static configs.
When the peer does not offer an extension flagged **mandatory**, TLS terminates the connection and
any other extension only logs an error
([stream.cc:312-326](../../../../broker/core/bbdo/stream.cc#L312-L326)). `get_running_config()`
([stream.cc:362](../../../../broker/core/bbdo/stream.cc#L362)) prevents double-stacking a layer that was
already configured statically.

## Acknowledgement — the flow-control backbone

BBDO is not fire-and-forget. The **receiver** counts unserialized events and periodically tells the
sender how many it took:

```mermaid
flowchart LR
    A["_read_any(): event unserialized<br/>++_events_received_since_last_ack<br/>basic_stream.cc:872"] --> B{"count >= _ack_limit (1000)<br/>OR _last_sent_ack + 5s < now ?"}
    B -->|"no"| A
    B -->|"yes"| C["send_event_acknowledgement()<br/>basic_stream.cc:878-880"]
    C --> D["peer receives ack / pb_ack<br/>basic_stream.cc:763-772"]
    D --> E["acknowledge_events(n)<br/>_acknowledged_events += n"]
    E --> F["stream::write() returns that count<br/>basic_stream.cc:1186-1191"]
    F --> G["failover → muxer::ack_events(n)<br/>events leave the queue"]
```

| Element | Line |
|---|---|
| `_ack_limit` default 1000 | [basic_stream.cc:564](../../../../broker/core/bbdo/basic_stream.cc#L564) (settable via `set_ack_limit()` [basic_stream.cc:1125](../../../../broker/core/bbdo/basic_stream.cc#L1125)) |
| counter incremented per event read | [basic_stream.cc:872](../../../../broker/core/bbdo/basic_stream.cc#L872) |
| ack sent on limit or 5 s | [basic_stream.cc:877-880](../../../../broker/core/bbdo/basic_stream.cc#L877-L880) |
| ack consumed on the sender | [basic_stream.cc:763-772](../../../../broker/core/bbdo/basic_stream.cc#L763-L772) |
| `write()` returns the ack count | [basic_stream.cc:1186-1191](../../../../broker/core/bbdo/basic_stream.cc#L1186-L1191) |
| pending ack flushed on `stop()` | [basic_stream.cc:611-614](../../../../broker/core/bbdo/basic_stream.cc#L611-L614) |
| stats exported (`bbdo_input_ack_limit`, `bbdo_unacknowledged_events`) | [basic_stream.cc:1153-1155](../../../../broker/core/bbdo/basic_stream.cc#L1153-L1155) |

This is the same contract every output stream must honour — `unified_sql::stream::write()` returns
its own commit count for exactly this reason (see [layer 7](07-outputs.md)).

## gRPC-serialized mode

When the substream is gRPC, `_grpc_serialized` is set and BBDO does **not** serialize protobuf
events — it hands the object straight down and lets gRPC frame it
([basic_stream.cc:1161-1177](../../../../broker/core/bbdo/basic_stream.cc#L1161-L1177)):

```cpp
if (!_grpc_serialized || !std::dynamic_pointer_cast<io::protobuf_base>(d)) {
  std::shared_ptr<io::raw> serialized(serialize(*d));
  _substream->write(serialized);
} else
  _substream->write(d);          // no 16-byte header, no CRC
```

On the read side those objects arrive already decoded and are queued in `_grpc_serialized_queue`
([basic_stream.cc:1084-1107](../../../../broker/core/bbdo/basic_stream.cc#L1084-L1107)), which `_read_any()` drains before
touching the byte parser ([basic_stream.cc:905-908](../../../../broker/core/bbdo/basic_stream.cc#L905-L908)).
Legacy non-protobuf events still go through the classic framing, carried in the
`bytes buffer` field of `CentreonEvent`.

## Partial reads

`stream::read()` can legitimately return `true` with a **null** event when only part of a packet
has arrived ([basic_stream.cc:847-869](../../../../broker/core/bbdo/basic_stream.cc#L847-L869)). Both consumers handle
it: the feeder checks `if (event)` before batching
([feeder.cc:340](../../../../broker/core/src/processing/feeder.cc#L340)), the failover checks `if (d)`
([failover.cc:341](../../../../broker/core/src/processing/failover.cc#L341)).
