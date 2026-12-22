# How `cbd` works — layer by layer

Centreon Broker (`cbd`) is an event router. It accepts BBDO connections from pollers, re-injects
every event into a single in-process multiplexing engine, and fans it out to N output streams
(SQL, RRD, BAM, exporters…), each with its own queue, its own retention file and its own
acknowledgement loop.

This directory documents each layer separately. Every claim points at the function and line that
implements it.

| # | Layer | What it covers |
|---|---|---|
| 1 | [Startup & lifecycle](01-startup.md) | `main()`, singletons, `SIGHUP`/`SIGTERM`, shutdown ordering |
| 2 | [Configuration & endpoints](02-configuration-and-endpoints.md) | JSON → `config::state` → OSI stacks → acceptors/failovers |
| 3 | [Transport](03-transport.md) | TCP, gRPC, TLS, compression, file |
| 4 | [BBDO protocol](04-bbdo.md) | framing, negotiation, extensions, acknowledgement |
| 5 | [Processing threads](05-processing.md) | `acceptor`, `feeder`, `failover` |
| 6 | [Multiplexing core](06-multiplexing.md) | `engine`, `muxer`, filters, retention, `global_cache` |
| 7 | [Outputs](07-outputs.md) | `unified_sql` + MySQL layer, RRD, BAM |
| 8 | [Observability](08-observability.md) | stats center, gRPC API, logging |

The component overview lives in [Broker architecture](../README.md).

---

## The whole picture

```mermaid
%%{init: {"flowchart": {"useMaxWidth": false}}}%%
flowchart LR
    subgraph pollers["pollers (centengine + cbmod)"]
      P1["poller 1"]
      P2["poller 2"]
    end

    subgraph cbd["cbd process"]
      direction TB
      ACC["processing::acceptor<br/>(1 thread)"]
      FD1["feeder + its own muxer"]
      FD2["feeder + its own muxer"]
      ENG["multiplexing::engine<br/>SINGLETON — _kiew"]
      GC[("global_cache")]
      MS["muxer sql"]
      MR["muxer rrd"]
      MB["muxer bam"]
      FS["failover"]
      FR["failover"]
      FB["failover"]
      US["unified_sql::stream"]
      RS["rrd stream"]
      BS["bam::monitoring_stream"]
    end

    DB[("MariaDB")]
    RRD[("rrdcached / .rrd files")]

    P1 -->|"BBDO/TLS/TCP :5669"| ACC
    P2 -->|"BBDO/TLS/TCP :5669"| ACC
    ACC --> FD1
    ACC --> FD2
    FD1 -->|"muxer::write"| ENG
    FD2 -->|"muxer::write"| ENG
    ENG --> GC
    ENG -->|"publish"| MS --> FS --> US --> DB
    ENG --> MR --> FR --> RS --> RRD
    ENG --> MB --> FB --> BS --> DB
    US -.->|"republish pb_metric / pb_status"| ENG
```

## Thread model

`cbd` has no per-connection thread. Everything is either on the shared asio pool or on a small
number of dedicated threads.

| Thread | Count | Created at | Job |
|---|---|---|---|
| main | 1 | — | `sleep(1)` loop until `gl_term` ([main.cc:365](../../../../broker/core/src/main.cc#L365)) |
| asio pool | `pool_size` | [`pool::load()`](../../../../broker/core/src/main.cc#L217) | feeder read timers, muxer fan-out, gRPC, TCP I/O |
| `proc_acceptor` | 1 per acceptor endpoint | [acceptor.cc:188](../../../../broker/core/src/processing/acceptor.cc#L188) | blocking `accept()` loop |
| failover | 1 per output endpoint | [failover.cc:649](../../../../broker/core/src/processing/failover.cc#L649) | read muxer → write stream, reconnect |
| `mysql_connection` | `connections_count` | [mysql_connection.cc:1172](../../../../broker/core/sql/src/mysql_connection.cc#L1172) | executes SQL tasks asynchronously |
| gRPC server | grpc-managed | [main.cc:355](../../../../broker/core/src/main.cc#L355) | `brokerrpc` stats/admin API |

## Five invariants worth remembering

1. **One engine, N muxers.** `multiplexing::engine` is a singleton
   ([engine.cc:44](../../../../broker/core/multiplexing/src/engine.cc#L44)); every endpoint — input *and*
   output — owns a `muxer` attached to it.
2. **Input muxers push up, output muxers buffer down.** `muxer::write()` does not enqueue, it
   calls `engine::publish()`; `muxer::publish()` is the only method that enqueues. See
   [muxer.hh:38-48](../../../../broker/core/multiplexing/inc/com/centreon/broker/multiplexing/muxer.hh#L38-L48).
3. **Nothing is dropped before it is acknowledged.** An event leaves a muxer queue only when the
   destination returns a positive count from `write()`/`flush()`, which lands in
   `muxer::ack_events()` ([muxer.cc:227](../../../../broker/core/multiplexing/src/muxer.cc#L227)).
4. **Overflow goes to disk, not to `/dev/null`.** Past `event_queue_max_size`, `muxer::publish()`
   spills to a retention file ([muxer.cc:402-410](../../../../broker/core/multiplexing/src/muxer.cc#L402-L410)).
5. **Every wire is an OSI stack.** Endpoints are built bottom-up from the `io::protocols`
   registry, layer 1→7 ([endpoint.cc:473-541](../../../../broker/core/src/config/applier/endpoint.cc#L473-L541)).
