# 5. Processing threads

Source: [`core/src/processing/`](../../../../broker/core/src/processing/) —
[`acceptor.cc`](../../../../broker/core/src/processing/acceptor.cc),
[`feeder.cc`](../../../../broker/core/src/processing/feeder.cc),
[`failover.cc`](../../../../broker/core/src/processing/failover.cc)

Three classes glue an `io::stream` to the multiplexing engine. All derive from
[`processing::endpoint`](../../../../broker/core/inc/com/centreon/broker/processing/endpoint.hh#L27), which is a
`stat_visitable` with `start()`, `exit()`, `update()` and an `is_feeder()` flag used at shutdown to
stop feeders before failovers.

| Class | Threading | Owns a muxer? | Direction |
|---|---|---|---|
| `acceptor` | 1 dedicated thread, blocking loop | no | creates feeders |
| `feeder` | asio timers only | **yes**, created by itself | both ways, event-driven |
| `failover` | 1 dedicated thread | no — receives one | both ways, polling loop |

---

## acceptor

```mermaid
%%{init: {"sequence": {"useMaxWidth": false, "actorFontSize": 15, "messageFontSize": 14, "noteFontSize": 13}}}%%
sequenceDiagram
    autonumber
    participant th as proc_acceptor thread
    participant acc as processing::acceptor
    participant endp as io::endpoint stack<br/>(BBDO→TLS→TCP)
    participant fdr as processing::feeder

    th->>acc: _callback() — while (!_should_exit)
    acc->>endp: _endp->open()
    endp-->>acc: io::stream (or nullptr after 3s)
    acc->>fdr: feeder::create(name-N, engine::instance_ptr(),<br/>stream, read_filters, write_filters)
    acc->>acc: _feeders.push_back(f)
    Note over acc: on exception: log, wait _retry_interval<br/>while polling _endp->is_ready()
```

| Element | Line |
|---|---|
| thread creation, named `proc_acceptor` | [acceptor.cc:184-192](../../../../broker/core/src/processing/acceptor.cc#L184-L192) |
| loop | [acceptor.cc:194-205](../../../../broker/core/src/processing/acceptor.cc#L194-L205) |
| `accept()` | [acceptor.cc:68-94](../../../../broker/core/src/processing/acceptor.cc#L68-L94) |
| connection naming `<endpoint>-<n>` | [acceptor.cc:77](../../../../broker/core/src/processing/acceptor.cc#L77) |
| error path with `_retry_interval` | [acceptor.cc:206-222](../../../../broker/core/src/processing/acceptor.cc#L206-L222) |
| `exit()` stops every feeder it created | [acceptor.cc:99-122](../../../../broker/core/src/processing/acceptor.cc#L99-L122) |
| stats forwarded to feeders | [acceptor.cc:161-170](../../../../broker/core/src/processing/acceptor.cc#L161-L170) |

The acceptor holds **no muxer**. Each accepted connection gets its own feeder, and the feeder
builds its own muxer — that is why `GetMuxerStats` shows one entry per connected poller.

## feeder

The feeder is bidirectional and never owns a thread:

- **stream → engine** is driven by an asio timer that fires every
  `idle_microsec_wait_idle_thread_delay` = 100 ms
  ([stat_visitable.hh:30](../../../../broker/core/inc/com/centreon/broker/processing/stat_visitable.hh#L30));
- **engine → stream** is driven by the muxer calling back into `on_events()`.

```mermaid
%%{init: {"flowchart": {"useMaxWidth": false}}}%%
flowchart LR
    subgraph in["incoming — poller to broker"]
      T["_read_from_stream_timer<br/>feeder.cc:307"] --> H["_read_from_stream_timer_handler<br/>feeder.cc:322"]
      H --> RD["loop _client->read(event, 0)<br/>max 100ms / 65536 events"]
      RD --> MW["_muxer->write(batch)<br/>feeder.cc:382"]
      MW --> ENG["engine::publish"]
    end
    subgraph out["outgoing — broker to poller"]
      MX["muxer has data"] --> OE["feeder::on_events(events)<br/>feeder.cc:157"]
      OE --> CW["_client->write(event) per event"]
      CW --> ACK["_ack_events_on_muxer(count)<br/>feeder.cc:199"]
    end
```

Key points:

- `init()` ([feeder.cc:67-72](../../../../broker/core/src/processing/feeder.cc#L67-L72)) registers the feeder as
  the muxer's `data_handler` (`set_action_on_new_data(shared_from_this())`) and starts both timers.
  It is separate from the constructor because `shared_from_this()` cannot be used there — hence the
  static `feeder::create()` ([feeder.cc:50-61](../../../../broker/core/src/processing/feeder.cc#L50-L61)).
- the read loop batches: it stops at 100 ms or 65536 events
  ([feeder.cc:335-352](../../../../broker/core/src/processing/feeder.cc#L335-L352)), so one `muxer::write` call
  carries a whole deque instead of one event at a time.
- a null event from a successful `read()` is a partial BBDO packet, not an error
  ([feeder.cc:340](../../../../broker/core/src/processing/feeder.cc#L340)).
- every exception path still flushes what was already read before stopping
  ([feeder.cc:353-381](../../../../broker/core/src/processing/feeder.cc#L353-L381)).
- `_stop_no_lock()` ([feeder.cc:221-249](../../../../broker/core/src/processing/feeder.cc#L221-L249)) is
  idempotent via a `compare_exchange_strong` on `_state`; it unsubscribes the muxer, cancels the
  timers, calls `_client->stop()` (which flushes a last BBDO ack), then
  **removes the muxer's queue files** — a feeder's retention is not meant to survive the connection.

## failover

One thread per output endpoint. It is a hand-rolled state machine that owns the connection
lifecycle *and* the read/write loop.

```mermaid
%%{init: {"flowchart": {"useMaxWidth": false}}}%%
flowchart TB
    ST["start() → thread(_run)<br/>failover.cc:645-650"] --> OP["_endpoint->open()<br/>failover.cc:224"]
    OP -->|"null / throws"| EX["on_exception_handler:<br/>ack pending, reset stream,<br/>exponential backoff, _launch_failover()<br/>failover.cc:191-210"]
    EX --> OP
    OP --> BUF["buffering_timeout wait<br/>failover.cc:245-259"]
    BUF --> SEC["open secondary endpoints<br/>failover.cc:261-285"]
    SEC --> KILL["shut down our own failover<br/>if it was launched<br/>failover.cc:288-296"]
    KILL --> NACK["_muxer->nack_events()<br/>failover.cc:301"]
    NACK --> LOOP["event loop"]
    LOOP --> R1["_stream->read(d, 0) → _muxer->write(d)<br/>failover.cc:333-351"]
    R1 --> R2["_muxer->read(d, 0) → _stream->write(d)<br/>failover.cc:366-392"]
    R2 --> A["_muxer->ack_events(we)<br/>failover.cc:408"]
    A --> IDLE{"both timed out?"}
    IDLE -->|"yes"| FL["_stream->flush() → ack_events<br/>failover.cc:434-448"]
    IDLE -->|"no"| LOOP
    FL --> LOOP
```

Things worth knowing:

- **Stream read has priority.** After forwarding an inbound event to the muxer the loop does
  `continue` ([failover.cc:351](../../../../broker/core/src/processing/failover.cc#L351)) — inbound acks and
  control events are never starved by a big outbound backlog.
- **`nack_events()` before the loop** ([failover.cc:301](../../../../broker/core/src/processing/failover.cc#L301))
  rewinds the muxer's read cursor, so events read but not acknowledged by a previous, broken
  connection are re-sent.
- **Backoff is exponential and capped** by `_max_retry_delay`
  ([failover.cc:172-189](../../../../broker/core/src/processing/failover.cc#L172-L189)); a negative return from
  `_stream->write()` also triggers it ([failover.cc:394-399](../../../../broker/core/src/processing/failover.cc#L394-L399)).
- **Secondaries get a copy** of each event and are dropped individually on error
  ([failover.cc:410-425](../../../../broker/core/src/processing/failover.cc#L410-L425)).
- **Idle flush**: when neither side has data, `flush()` is called at most once per second and its
  return value is acknowledged ([failover.cc:434-448](../../../../broker/core/src/processing/failover.cc#L434-L448)).
  This is what commits a half-full SQL bulk insert on a quiet system.
- **Queue size stat** is refreshed every 5 s
  ([failover.cc:318-322](../../../../broker/core/src/processing/failover.cc#L318-L322)).
- On any exit path, `_stream->stop()`'s return value is acknowledged before the stream is dropped
  ([failover.cc:191-203](../../../../broker/core/src/processing/failover.cc#L191-L203),
  [:479-487](../../../../broker/core/src/processing/failover.cc#L479-L487),
  [:507-514](../../../../broker/core/src/processing/failover.cc#L507-L514)) — otherwise those events would be
  written twice after reconnection.

## Shutdown ordering

`applier::endpoint::_discard()` ([endpoint.cc:268](../../../../broker/core/src/config/applier/endpoint.cc#L268))
sleeps `idle_microsec_wait_idle_thread_delay + 100 ms` so in-flight loops reach a safe point, then
stops **feeders first** with a 5 s grace per feeder
([endpoint.cc:282-285](../../../../broker/core/src/config/applier/endpoint.cc#L282-L285)), then the failovers.
Feeders are the input side: stopping them first means no new events enter the engine while the
outputs are still draining.
