# 4. The BBDO protocol layer

Source: [`core/bbdo/stream.cc`](../../../../broker/core/bbdo/stream.cc),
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

Write side [stream.cc:483-491](../../../../broker/core/bbdo/stream.cc#L483-L491) (legacy mapping) and
[stream.cc:493-527](../../../../broker/core/bbdo/stream.cc#L493-L527) (protobuf).
Read side [stream.cc:1275-1286](../../../../broker/core/bbdo/stream.cc#L1275-L1286).

```mermaid
flowchart TB
    R1["_read_packet(BBDO_HEADER_SIZE)<br/>stream.cc:1262"] --> R2["parse size / type / source / dest<br/>verify CRC — stream.cc:1275-1286"]
    R2 --> R3["_read_packet(HEADER + packet_size)<br/>stream.cc:1311"]
    R3 --> R4{"packet_size == 0xffff ?"}
    R4 -->|"yes"| R5["chunk of a split event<br/>buffer it and read the next one"]
    R4 -->|"no"| R6["unserialize(event_id, source, dest, pack, size)<br/>stream.cc:1379"]
    R5 --> R1
    R6 --> R7["io::data ready for the feeder/failover"]
```

Payloads ≥ `0xffff` are split into chunks each flagged with size `0xffff`
([stream.cc:462-480](../../../../broker/core/bbdo/stream.cc#L462-L480)) and reassembled on read
([stream.cc:1343-1407](../../../../broker/core/bbdo/stream.cc#L1343-L1407)). A CRC mismatch is logged and the
packet dropped ([stream.cc:1280-1286](../../../../broker/core/bbdo/stream.cc#L1280-L1286)).

`unserialize()` ([stream.cc:196](../../../../broker/core/bbdo/stream.cc#L196)) looks the type up in `io::events`;
an unknown id is logged as *"event was not registered"*
([stream.cc:290](../../../../broker/core/bbdo/stream.cc#L290)) and skipped — which is exactly what happens when
a poller runs a module the central does not have.

## Negotiation

`stream::negotiate()` ([stream.cc:739](../../../../broker/core/bbdo/stream.cc#L739)). The connector plays
`negotiate_first`, the acceptor `negotiate_second` — see the call site in the BBDO acceptor at
[bbdo/acceptor.cc:87-113](../../../../broker/core/bbdo/acceptor.cc#L87-L113).

```mermaid
%%{init: {"sequence": {"useMaxWidth": false, "actorFontSize": 15, "messageFontSize": 14, "noteFontSize": 13}}}%%
sequenceDiagram
    autonumber
    participant c as connector (poller side)
    participant a as acceptor (cbd side)

    c->>a: welcome (version + extensions + poller_id/name + peer_type)
    Note over a: negotiate_second:<br/>keep min(version), stream.cc:849-853
    a->>c: welcome (agreed version + its own extensions)
    Note over c,a: both compute the intersection of extensions<br/>stream.cc:943-971
    c->>c: set_substream(TLS / compression) if agreed
    a->>a: set_substream(TLS / compression) if agreed
    Note over c,a: session is now open — events flow
```

- Welcome packet: `version_response` for BBDO ≤ 3.0.0, protobuf `pb_welcome` above
  ([stream.cc:757-782](../../../../broker/core/bbdo/stream.cc#L757-L782)).
- Peer identity (`poller_id`, `poller_name`, `broker_name`, `peer_type`, `extended_negotiation`) is
  read from the welcome and stored on the stream
  ([stream.cc:927-940](../../../../broker/core/bbdo/stream.cc#L927-L940)); this is what feeds
  `applier::state::add_peer()` and the `GetPeers` gRPC call.
- A different **major** version aborts the connection
  ([stream.cc:824-838](../../../../broker/core/bbdo/stream.cc#L824-L838)); a lower minor just downgrades.

### Extensions

After the handshake, each locally-configured extension present in the peer's list is instantiated
and pushed **under** the BBDO stream ([stream.cc:943-971](../../../../broker/core/bbdo/stream.cc#L943-L971)):

```cpp
std::shared_ptr<io::stream> s{
    proto_it->second.endpntfactry->new_stream(_substream, neg == negotiate_second, ext->options())};
set_substream(s);
```

That is how TLS and compression can be enabled without both sides having identical static configs.
An extension flagged **mandatory** that the peer does not offer terminates the connection
([stream.cc:973](../../../../broker/core/bbdo/stream.cc#L973)). `get_running_config()`
([stream.cc:1013](../../../../broker/core/bbdo/stream.cc#L1013)) prevents double-stacking a layer that was
already configured statically.

## Acknowledgement — the flow-control backbone

BBDO is not fire-and-forget. The **receiver** counts unserialized events and periodically tells the
sender how many it took:

```mermaid
flowchart LR
    A["_read_any(): event unserialized<br/>++_events_received_since_last_ack<br/>stream.cc:1230"] --> B{"count >= _ack_limit (1000)<br/>OR _last_sent_ack + 5s < now ?"}
    B -->|"no"| A
    B -->|"yes"| C["send_event_acknowledgement()<br/>stream.cc:1236-1238"]
    C --> D["peer receives ack / pb_ack<br/>stream.cc:1086-1095"]
    D --> E["acknowledge_events(n)<br/>_acknowledged_events += n"]
    E --> F["stream::write() returns that count<br/>stream.cc:1633-1638"]
    F --> G["failover → muxer::ack_events(n)<br/>events leave the queue"]
```

| Element | Line |
|---|---|
| `_ack_limit` default 1000 | [stream.cc:574](../../../../broker/core/bbdo/stream.cc#L574) (settable via `set_ack_limit()` [stream.cc:1483](../../../../broker/core/bbdo/stream.cc#L1483)) |
| counter incremented per event read | [stream.cc:1230](../../../../broker/core/bbdo/stream.cc#L1230) |
| ack sent on limit or 5 s | [stream.cc:1235-1238](../../../../broker/core/bbdo/stream.cc#L1235-L1238) |
| ack consumed on the sender | [stream.cc:1086-1095](../../../../broker/core/bbdo/stream.cc#L1086-L1095) |
| `write()` returns the ack count | [stream.cc:1633-1638](../../../../broker/core/bbdo/stream.cc#L1633-L1638) |
| pending ack flushed on `stop()` | [stream.cc:621-624](../../../../broker/core/bbdo/stream.cc#L621-L624) |
| stats exported (`bbdo_input_ack_limit`, `bbdo_unacknowledged_events`) | [stream.cc:1521-1523](../../../../broker/core/bbdo/stream.cc#L1521-L1523) |

This is the same contract every output stream must honour — `unified_sql::stream::write()` returns
its own commit count for exactly this reason (see [layer 7](07-outputs.md)).

## gRPC-serialized mode

When the substream is gRPC, `_grpc_serialized` is set and BBDO does **not** serialize protobuf
events — it hands the object straight down and lets gRPC frame it
([stream.cc:1605-1623](../../../../broker/core/bbdo/stream.cc#L1605-L1623)):

```cpp
if (!_grpc_serialized || !std::dynamic_pointer_cast<io::protobuf_base>(d)) {
  std::shared_ptr<io::raw> serialized(serialize(*d));
  _substream->write(serialized);
} else
  _substream->write(d);          // no 16-byte header, no CRC
```

On the read side those objects arrive already decoded and are queued in `_grpc_serialized_queue`
([stream.cc:1442-1465](../../../../broker/core/bbdo/stream.cc#L1442-L1465)), which `_read_any()` drains before
touching the byte parser ([stream.cc:1263-1266](../../../../broker/core/bbdo/stream.cc#L1263-L1266)).
Legacy non-protobuf events still go through the classic framing, carried in the
`bytes buffer` field of `CentreonEvent`.

## Partial reads

`stream::read()` can legitimately return `true` with a **null** event when only part of a packet
has arrived ([stream.cc:1205-1227](../../../../broker/core/bbdo/stream.cc#L1205-L1227)). Both consumers handle
it: the feeder checks `if (event)` before batching
([feeder.cc:340](../../../../broker/core/src/processing/feeder.cc#L340)), the failover checks `if (d)`
([failover.cc:340](../../../../broker/core/src/processing/failover.cc#L340)).
