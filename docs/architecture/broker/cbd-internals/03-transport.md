# 3. Transport layers

Sources: [`tcp/src/`](../../../../broker/tcp/src/), [`grpc/src/`](../../../../broker/grpc/src/), [`tls/src/`](../../../../broker/tls/src/),
[`tls2/src/`](../../../../broker/tls2/src/), [`core/src/compression/`](../../../../broker/core/src/compression/),
[`core/src/file/`](../../../../broker/core/src/file/)

Everything below BBDO is interchangeable. Each transport module registers a factory in the
`io::protocols` registry with an OSI range, and the endpoint applier chains them
(see [layer 2](02-configuration-and-endpoints.md#building-the-osi-stack)).

| Layer | Module | Registration | Config trigger |
|---|---|---|---|
| 1–4 | TCP | [tcp/src/main.cc:75](../../../../broker/tcp/src/main.cc#L75) | `"type": "ipv4"` / `"ipv6"` |
| 1–4 | gRPC | [grpc/src/main.cc:73](../../../../broker/grpc/src/main.cc#L73) | `"type": "grpc"` |
| 1–3 | file | [protocols.cc:121](../../../../broker/core/src/io/protocols.cc#L121) | `"type": "file"`, and retention |
| 5 | TLS (gnutls) | [tls/src/main.cc:69](../../../../broker/tls/src/main.cc#L69) | `"tls": "yes"` |
| 5 | TLS2 (asio/openssl) | [tls2/src/main.cc:70](../../../../broker/tls2/src/main.cc#L70) | alternative TLS implementation |
| 6 | compression (zlib) | [protocols.cc:122](../../../../broker/core/src/io/protocols.cc#L122) | `"compression": "yes"` |

All of them implement the same three-method contract from
[`io::stream`](../../../../broker/core/inc/com/centreon/broker/io/stream.hh#L51):

```cpp
virtual bool    read(std::shared_ptr<io::data>& d, time_t deadline);
virtual int32_t write(const std::shared_ptr<io::data>& d);   // returns acknowledged count
virtual int32_t stop();
```

and are chained through `set_substream()`
([io/stream.hh:67](../../../../broker/core/inc/com/centreon/broker/io/stream.hh#L67)).

---

## TCP

The TCP module never blocks a thread on a socket. Reading is a permanent asio loop that fills a
queue; `read()` just drains that queue.

```mermaid
%%{init: {"sequence": {"useMaxWidth": false, "actorFontSize": 15, "messageFontSize": 14, "noteFontSize": 13}}}%%
sequenceDiagram
    autonumber
    participant asio as asio pool
    participant conn as tcp_connection
    participant q as _read_queue
    participant st as tcp::stream
    participant up as upper layer (TLS/BBDO)

    asio->>conn: start_reading() → _socket.async_read_some()
    conn->>conn: handle_read(ec, n)
    conn->>q: _read_queue.emplace(block of n bytes)
    conn->>conn: start_reading() again (loop)
    up->>st: read(d, deadline)
    st->>conn: _connection->read(deadline, &timeout)
    conn->>q: pop a block (or wait on _read_queue_cv)
    st-->>up: io::raw with the bytes
```

| Function | Line |
|---|---|
| `tcp_async::start_acceptor()` → `async_accept` | [tcp_async.cc:289](../../../../broker/tcp/src/tcp_async.cc#L289) |
| `tcp_async::handle_accept()` — parks the connection, re-arms accept | [tcp_async.cc:408-447](../../../../broker/tcp/src/tcp_async.cc#L408-L447) |
| `tcp::acceptor::open()` — pops a ready connection (3 s timeout) | [tcp/acceptor.cc:66-82](../../../../broker/tcp/src/acceptor.cc#L66-L82) |
| `tcp_connection::start_reading()` | [tcp_connection.cc:251-263](../../../../broker/tcp/src/tcp_connection.cc#L251-L263) |
| `tcp_connection::handle_read()` | [tcp_connection.cc:265-286](../../../../broker/tcp/src/tcp_connection.cc#L265-L286) |
| `tcp::stream::read()` | [tcp/stream.cc:128](../../../../broker/tcp/src/stream.cc#L128) |
| `tcp_connection::write()` — pushes to `_exposed_write_queue` | [tcp_connection.cc:131-152](../../../../broker/tcp/src/tcp_connection.cc#L131-L152) |
| `tcp_connection::writing()` — strand-serialized flush | [tcp_connection.cc:196](../../../../broker/tcp/src/tcp_connection.cc#L196) |

Two details that bite in production:

- **The write queue is bounded and drops the oldest entry when full**
  ([tcp_connection.cc:142-152](../../../../broker/tcp/src/tcp_connection.cc#L142-L152)) — the error is rate-limited
  by `_last_full_write_queue_error`, so a saturated peer shows up as sporadic log lines.
- `read()` throws `msg_fmt("Connection lost")` when the connection is already closed
  ([tcp/stream.cc:141-144](../../../../broker/tcp/src/stream.cc#L141-L144)); the feeder turns that into a
  `stop()` ([feeder.cc:360-365](../../../../broker/core/src/processing/feeder.cc#L360-L365)).

## gRPC

Same role as TCP, different framing: a single bidirectional stream carries protobuf messages.

```protobuf
service centreon_bbdo {
  rpc exchange(stream CentreonEvent) returns (stream CentreonEvent) {}
}
```

[grpc_stream.proto:81-84](../../../../broker/grpc/grpc_stream.proto#L81-L84). `CentreonEvent` is a `oneof` over
every protobuf event type plus a raw `bytes buffer` for legacy BBDO-serialized events
([grpc_stream.proto:17-79](../../../../broker/grpc/grpc_stream.proto#L17-L79)), with `source_id`/`destination_id`
as top-level fields.

Because the transport can carry protobuf natively, BBDO **skips its own serialization** in this
mode — see [layer 4](04-bbdo.md#grpc-serialized-mode).

## TLS

Layer 5, inserted either statically (`"tls": "yes"` in the config) or dynamically as a negotiated
BBDO extension ([layer 4](04-bbdo.md#extensions)). The handshake happens when the stream is built:
`gnutls_handshake()` at [tls/stream.cc:72-83](../../../../broker/tls/src/stream.cc#L72-L83). `read()`/`write()`
then wrap the substream's raw buffers.

`tls2` is the asio/OpenSSL-based alternative registering under the same name `TLS`
([tls2/src/main.cc:70](../../../../broker/tls2/src/main.cc#L70)) — only one of the two `.so` should be in
`module_list`.

## compression

Layer 6, built into the core rather than a module
([protocols.cc:122](../../../../broker/core/src/io/protocols.cc#L122)). Like TLS it can be negotiated at BBDO
level instead of configured.

## file — retention and standalone files

The `file` factory covers layers 1–3 and serves two purposes:

1. a `"type": "file"` endpoint (rare, mostly for debugging/replay);
2. the **retention files** used by muxers and by `persistent_file`.

`persistent_file` ([persistent_file.cc:36-59](../../../../broker/core/src/persistent_file.cc#L36-L59)) is a
`file::stream` (a *splitter* over `path`, `path1`, `path2`… chunks bounded by `max_file_size`) with
a BBDO stream stacked on top, so what lands on disk is BBDO-framed events. The splitter itself is
[`file/splitter.cc`](../../../../broker/core/src/file/splitter.cc); global disk usage is capped by
`disk_accessor` ([file/disk_accessor.cc](../../../../broker/core/src/file/disk_accessor.cc)) sized from
`event_queues_total_size`.

That is the same machinery used for:

- muxer overflow (`_queue_file_name`, see [layer 6](06-multiplexing.md#retention));
- the engine's shutdown cache file (`engine::stop()`
  [engine.cc:240-247](../../../../broker/core/multiplexing/src/engine.cc#L240-L247)).
