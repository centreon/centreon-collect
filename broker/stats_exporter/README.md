# stats_exporter module

Developer documentation of the Broker output `stats_exporter` (`15-stats_exporter.so`), as implemented in this directory. For the configuration seen by an operator, the list of exported metrics and the alert rules, read [`broker/doc/doc-stats-exporter.md`](../doc/doc-stats-exporter.md): this file does not repeat them. Broker itself (endpoints, muxers, failovers, threads): [`docs/architecture/broker.md`](../../docs/architecture/broker.md).

## 1. Overview

`stats_exporter` sends the health of the Broker that runs it, and of the pollers that Broker receives, to an OpenTelemetry collector as OTLP metrics over gRPC. It lets an SRE stack alert on a broken collection chain: a poller disconnected or silent, an Engine stopped, a queue growing, an SQL connection failing, a Broker gone.

It is a Broker output like any other: the configuration parser maps `"type": "stats_exporter"` to `15-stats_exporter.so` ([`parser.cc`](../core/src/config/parser.cc)), the endpoint applier creates a [`connector`](src/connector.cc) through the [`factory`](src/factory.cc), and a `processing::failover` thread opens its [`stream`](src/stream.cc). It consumes two kinds of input:

- **Events**: only `neb::pb_instance` (Instance) and `neb::pb_instance_status` (InstanceStatus), forced by the endpoint filters. They update the [`poller_registry`](src/poller_registry.cc) as they arrive.
- **Broker state, read on each export**: the peer registry of `config::applier::state`, the muxer and SQL statistics of `stats::center`, the endpoint statistics of `stats::get_endpoint_stats`, the size of `common::pool`.

It produces one `ExportMetricsServiceRequest` per export interval, sent by the `otlp_exporter` of the static library `otlp_transport` ([`broker/otlp/`](../otlp/src/otlp_exporter.cc)), shared with the `otlp` output.

Outside its scope:

- It writes nothing to the database and keeps no history: each export is a snapshot. The only file it writes is the persistent cache of its endpoint (known pollers).
- It does not retry or buffer exports: a failed export is lost, the next one carries a fresh snapshot.
- It does not see pollers that talk to the central only through Gorgone, and it computes no age or rate: queries do (`time() - …`, `rate(…)`).
- The counters it exports (endpoint events and errors, RRD, Lua, SQL durations and errors) are counted by Broker's core and by those modules, not here; this module only reads them.

## 2. Architecture

```mermaid
flowchart LR
  subgraph cbd["cbd"]
    applier["endpoint applier<br/>config::applier::endpoint"]
    failover["processing::failover<br/>(one thread)"]
    muxer["muxer<br/>Instance, InstanceStatus only"]
    subgraph se["stats_exporter"]
      factory["factory<br/>parse_config()"]
      connector["connector<br/>owns the registry"]
      stream["stream<br/>write(), timer, export_now()"]
      registry["poller_registry<br/>pollers + peers"]
      source["live_source<br/>(broker_source)"]
      builder["metrics_builder::build()"]
    end
    state["config::applier::state<br/>connected_peers()"]
    center["stats::center<br/>muxer + SQL stats"]
    epstats["stats::get_endpoint_stats()<br/>every failover / feeder"]
    pool["common::pool"]
    cache[("&lt;cache_dir&gt;.cache.&lt;name&gt;<br/>persistent_cache")]
    exporter["otlp::otlp_exporter<br/>(otlp_transport)"]
  end
  collector["OpenTelemetry collector"]

  applier -- "new_endpoint()" --> factory
  factory --> connector
  failover -- "open()" --> connector
  connector -- "make_shared" --> stream
  muxer -- "read" --> failover
  failover -- "write(d)" --> stream
  stream --> registry
  connector -- "load() / save()" --> registry
  registry --> cache
  stream --> source
  source --> state
  source --> center
  source --> epstats
  source --> pool
  stream --> builder
  stream -- "export_async()" --> exporter
  exporter -- "MetricsService/Export<br/>OTLP gRPC" --> collector

  classDef se fill:#1e4d78,stroke:#6fa8dc,color:#ffffff
  classDef core fill:#454b54,stroke:#a0a8b4,color:#ffffff
  classDef ext fill:#2d6a3e,stroke:#7fc28f,color:#ffffff
  classDef store fill:#7a5230,stroke:#d4a373,color:#ffffff
  class factory,connector,stream,registry,source,builder se
  class applier,failover,muxer,state,center,epstats,pool,exporter core
  class collector ext
  class cache store
  style cbd fill:transparent,stroke:#a0a8b4
  style se fill:transparent,stroke:#6fa8dc,stroke-width:2px
```

| Component | Responsibility | Main identifiers |
|---|---|---|
| Module entry | Registers the protocol `STATS_EXPORTER` (OSI 1–7); parent module `10-neb.so`, which registers the Instance events | [`main.cc`](src/main.cc): `broker_module_init`, `broker_module_parents` |
| Factory | Recognises the type, forces the persistent cache on, parses and validates the parameters | [`factory.cc`](src/factory.cc): `has_endpoint`, `set_default_values`, `parse_config`, `new_endpoint` |
| Configuration | Immutable parameters shared by connector and stream | [`exporter_config.hh`](inc/com/centreon/broker/stats_exporter/exporter_config.hh) |
| Connector | `io::endpoint` with fixed filters; owns the registry across stream reopenings; loads it at construction, saves it at destruction | [`connector.cc`](src/connector.cc) |
| Stream | Feeds the registry from events, arms the export timer, gathers the snapshot, sends it, counts results | [`stream.cc`](src/stream.cc): `write`, `_on_timer`, `export_now`, `_on_exported`, `stop`, `statistics` |
| Poller registry | Pollers and BBDO peers seen since start, disconnection classification, poller health, persistence | [`poller_registry.cc`](src/poller_registry.cc): `on_instance`, `on_instance_status`, `observe_peers`, `snapshot`, `load`, `save` |
| Broker source | What is read from Broker's singletons, behind an interface so that the stream is tested without `cbd` | [`broker_source.cc`](src/broker_source.cc): `broker_source`, `live_source`, `endpoints_from_stats` |
| Metrics builder | Pure function: snapshot → OTLP request (one resource, one scope, one `Metric` per name) | [`metrics_builder.cc`](src/metrics_builder.cc): `metrics_builder::build`, `scope_writer` |
| Transport | gRPC channel, unary async `Export`, deadline, logs of failures and partial success | [`otlp_exporter.cc`](../otlp/src/otlp_exporter.cc), [`endpoint_params.cc`](../otlp/src/endpoint_params.cc) |

## 3. Data Flow

```mermaid
flowchart LR
  engine["Engine + cbmod<br/>(pollers)"] -- "Instance, InstanceStatus<br/>BBDO" --> muxer["muxer of the output"]
  muxer --> write["stream::write()"]
  write -- "name, version, running,<br/>Broker reception time" --> registry["poller_registry"]

  peers["connected_peers()"] --> gather["export_now()"]
  center["stats::center<br/>ProcessingStats, SqlManagerStats"] --> gather
  ep["get_endpoint_stats()<br/>JSON trees"] -- "endpoints_from_stats()" --> gather
  registry -- "observe_peers(), snapshot()" --> gather
  gather -- "broker_snapshot" --> build["metrics_builder::build()"]
  build -- "ExportRequest" --> exp["otlp_exporter::export_async()"]
  exp --> collector["collector"]

  registry <-- "load() at construction<br/>save() when a poller starts or stops,<br/>at most every 300 s otherwise, at stop" --> cache[("persistent cache")]

  drop1["dropped: other event types<br/>(endpoint filters)"]:::drop
  drop2["dropped: export when one is in flight"]:::drop
  drop3["dropped: failed export, no retry"]:::drop
  drop4["filtered: peers and clients of type broker<br/>with this Broker's poller_id"]:::drop
  muxer -.-> drop1
  gather -.-> drop2
  gather -.-> drop4
  exp -.-> drop3
  classDef se fill:#1e4d78,stroke:#6fa8dc,color:#ffffff
  classDef core fill:#454b54,stroke:#a0a8b4,color:#ffffff
  classDef ext fill:#2d6a3e,stroke:#7fc28f,color:#ffffff
  classDef store fill:#7a5230,stroke:#d4a373,color:#ffffff
  classDef drop fill:#8e2a2a,stroke:#e88a8a,color:#ffffff,stroke-dasharray:4 3
  class write,registry,gather,build se
  class muxer,peers,center,ep,exp core
  class engine,collector ext
  class cache store
```

Colours, in both diagrams: blue, stats_exporter; grey, Broker core and `otlp_transport`; green, outside Broker; brown, file on disk; red, what is dropped or filtered.

| Stage | When | Input | Output |
|---|---|---|---|
| Filtering | Endpoint creation | Any user `filters` block | The muxer accepts Instance and InstanceStatus only: the connector declares them as mandatory filter and everything else as forbidden ([`connector.cc`](src/connector.cc)) |
| `stream::write` | Failover thread, per event | `pb_instance`, `pb_instance_status` | Registry update with `now = std::time(nullptr)`; returns 1 (acknowledged at once). Events with `instance_id == 0` are ignored |
| `observe_peers` | Each export | Current peers minus same-server Brokers | Peer records; a known peer missing, or with a different `connected_since`, counts one disconnection, `graceful` if its poller's `last_stop >= connected_since`, else `abnormal`. A peer with a poller id makes its poller known |
| `snapshot` | Each export, after `observe_peers` | `now`, `stale_after`, `forget_after` | Forgets pollers silent for `forget_after` s with no connected peer (and their peers), computes health, returns sorted copies |
| `endpoints_from_stats` | Each export | One JSON tree per endpoint | `endpoint_view`: an acceptor (`state == "listening"`) gets one `client_view` per feeder tree; a connector gets its counters and the RRD/Lua keys of its stream |
| `metrics_builder::build` | Each export | `broker_snapshot` | One request; counters carry `start_time_unix_nano` (see [§ 10](#10-architectural-invariants)) |
| `export_async` | Each export | Request | gRPC call with deadline `export_timeout`; completion on a gRPC thread |

Poller health is computed in `snapshot()`, first condition that holds: `stopped` (`running == false`), `disconnected` (a peer of this poller was seen since start and none is connected now), `stale` (`now - max(last_heartbeat, registry start) > stale_after`), `ok`. A poller only reachable through a remote Broker has no direct peer: its health comes from its heartbeats only.

## 4. Runtime Behaviour

### Startup and stream opening

```mermaid
sequenceDiagram
  participant A as endpoint applier (start or reload)
  participant F as factory
  participant C as connector
  participant R as poller_registry
  participant P as persistent_cache
  participant FO as failover (own thread)
  participant S as stream
  participant T as steady_timer (common::pool)

  A->>F: set_default_values(cfg): cache_enabled = true
  A->>P: persistent_cache("<cache_dir>.cache.<name>")
  A->>F: new_endpoint(cfg, cache)
  F->>F: parse_config(): throws msg_fmt if invalid
  F->>C: new connector(conf, cache)
  C->>C: _start_time = time(nullptr)
  C->>R: make_shared(_start_time, cache)
  C->>R: load()
  R->>P: get() until null
  Note over R: Instance gives name, version, running, last_stop<br/>InstanceStatus gives last_heartbeat, last_seen<br/>_modified = false
  FO->>C: open()
  C->>S: make_shared(conf, registry, live_source, otlp_exporter, pool io_context)
  C->>S: start()
  S->>T: expires_after(export_interval), async_wait(weak_ptr)
  FO->>S: read(d, 0)
  S-->>FO: throws exceptions::shutdown (write-only stream)
  Note over FO: stream_can_read = false,<br/>then only muxer to stream writes
```

### Periodic export

```mermaid
sequenceDiagram
  autonumber
  participant T as timer handler (pool thread)
  participant S as stream
  participant L as live_source
  participant R as poller_registry
  participant B as metrics_builder
  participant E as otlp_exporter
  participant G as gRPC callback thread

  T->>S: _on_timer(ec): returns at once if ec
  S->>S: export_now()
  Note over S: lock _protect: return if _stopped,<br/>if _inflight: ++_exports_skipped, WARN, return<br/>_inflight = true, copy _export_failures, unlock
  S->>L: identity(), pool_size(), stats(), endpoints()
  Note over L: endpoints(): applier mutex and each failover's<br/>stream mutex tried for 100 ms
  S->>L: peers()
  S->>S: drop same-server Brokers (type broker, same poller_id)
  S->>R: observe_peers(peers, now)
  S->>R: snapshot(now, stale_after, forget_after)
  S->>B: build(snapshot)
  S->>E: export_async(request, cb with weak_ptr)
  E-->>S: returns at once
  S->>R: save(300 s): only if modified and 300 s since last save
  S->>T: lock _protect, _schedule(): next tick in export_interval
  G->>S: cb(status): lock weak_ptr, _on_exported()
  Note over S: _inflight = false,<br/>++_exports_sent or ++_export_failures[code]
```

Any exception thrown between `_inflight = true` and the return of `export_async` resets `_inflight` and is rethrown; `_on_timer` logs it and reschedules ([`stream.cc`](src/stream.cc), test `exporter_exception_allows_next_export`). The next tick is armed after `export_now()` returns, not at a fixed rate: the period is `export_interval` plus the gathering time.

### Collector unavailable

```mermaid
sequenceDiagram
  participant S as stream (pool thread)
  participant E as otlp_exporter
  participant G as gRPC thread
  S->>E: export_async(request)
  Note over E: deadline = now + export_timeout
  G-->>E: status UNAVAILABLE or DEADLINE_EXCEEDED
  E->>E: ERROR "export of N datapoints failed"
  E->>S: _on_exported(status)
  S->>S: ++_export_failures[code], _inflight = false
  Note over S: the request is gone, the next export carries<br/>centreon.broker.stats_exporter.export.failures
  S->>S: ticks during a pending call are skipped
```

Events keep flowing into the registry meanwhile: `write()` never depends on the collector, so the muxer never retains anything because of it.

### Reload and shutdown

```mermaid
sequenceDiagram
  participant A as endpoint applier
  participant FO as failover thread
  participant S as stream
  participant R as poller_registry
  participant C as connector
  A->>A: _diff_endpoints(): config::endpoint equal?
  alt unchanged
    A->>FO: update(), then stream::update() (no-op)
  else changed or removed, or cbd stopping
    A->>FO: exit(), then delete failover
    FO->>S: stop()
    S->>S: _stopped = true, _timer.cancel()
    Note over S: wait for a running tick, cancel_exports(),<br/>wait for the call to end: export_timeout at most
    S->>R: save(): written if modified
    A->>C: last shared_ptr released, ~connector()
    C->>R: save() again (no-op unless modified since)
    A->>A: create the new endpoint: new connector, load()
  end
```

The old connector is destroyed before the new one is created ([`endpoint.cc`](../core/src/config/applier/endpoint.cc), `endpoint::apply`), so the new registry loads what the old one saved (inferred from the order of `apply`; not pinned by a test).

## 5. Lifecycle

Explicit state in code:

| State | Where | Meaning |
|---|---|---|
| `stream::_stopped` | [`stream.hh`](inc/com/centreon/broker/stats_exporter/stream.hh) | Set by `stop()`; `export_now()` and `_schedule()` become no-ops |
| `stream::_inflight` | same | An `Export` call is pending; a tick that sees it is skipped |
| `stream::_ticking` | same | `_on_timer()` is running; `stop()` waits for it to end |
| `peer_record::connected` | [`poller_registry.hh`](inc/com/centreon/broker/stats_exporter/poller_registry.hh) | The peer was in the last `connected_peers()` read |
| `poller_record::health` | same | Recomputed by every `snapshot()`, never stored between exports |

```mermaid
stateDiagram-v2
  [*] --> Idle: start() arms the timer
  Idle --> InFlight: tick, export_async() called (_inflight = true)
  InFlight --> Idle: _on_exported(status)
  InFlight --> Idle: exception before export_async returned
  InFlight --> InFlight: tick, export skipped
  Idle --> Stopped: stop()
  InFlight --> Stopped: stop() cancels the call and waits for its callback
  Stopped --> [*]
```

- **Initialization** (applier thread): parse, create the connector, load the cache. A cache that cannot be read is logged and the registry starts empty.
- **Activation** (failover thread): `open()` builds a stream with its own `live_source` and `otlp_exporter` (one gRPC channel per stream) and arms the first tick after `export_interval` seconds: no export happens at time 0.
- **Normal operation**: events update the registry continuously; one export per tick; the registry is saved at once when a poller starts or stops (Engine sends that Instance event once, and `write()` acknowledges it), at most every 300 s for the rest (`k_save_interval`).
- **Failure**: an export failure only increments a counter. Nothing in the stream throws on the event path, so the failover has no reason to reopen it (inferred: `write()` and `flush()` never throw; `read()` throws `shutdown`, which the failover handles as "no input").
- **Grace period**: no poller is `stale` until `stale_after` seconds after the registry was created, so that a restarted Broker does not report every poller stale before their first heartbeat.
- **Shutdown**: `stop()` cancels the timer, waits for a running tick, cancels the `Export` call in flight (`ClientContext::TryCancel()` through `exporter_base::cancel_exports()`) and waits for its callback, `export_timeout` seconds at most in all, then saves. `cbd` deletes the singletons the source reads and unloads the module after the streams are stopped: nothing of the stream may still run then (tests `stop_waits_for_the_export_in_flight`, `stop_cancels_the_export_in_flight`, `stop_waits_for_a_running_tick`, `stop_is_bounded_by_export_timeout`). No final export is sent (Robot test `BESE_BROKER_STOPPED` pins the silence that follows).

## 6. Concurrency and Synchronization

Threads involved:

- the **failover thread** of the output: `connector::open()`, `stream::write()`, `stream::read()`, `stream::stop()`, under the failover's `_stream_m`;
- the **asio pool** (`common::pool`): the timer handler `_on_timer()` and the whole gathering in `export_now()`;
- a **gRPC completion thread**: `_on_exported()` and the failure logs of `otlp_exporter`;
- any **caller of `stats::get_endpoint_stats()`**: the `stats` module, the gRPC API (`GetEndpointStats`), and this module's own export, which call `stream::statistics()` under the failover's `_stream_m`;
- the **applier thread** (start, reload, stop): connector construction and destruction.

Shared mutable data:

| Data | Protection |
|---|---|
| `stream::_timer`, `_stopped`, `_inflight`, `_ticking`, `_exports_*`, `_export_failures` | `stream::_protect` (`absl::Mutex`, annotated `ABSL_GUARDED_BY`) |
| `poller_registry::_pollers`, `_peers`, `_modified`, `_last_save` | `poller_registry::_protect`; every public member locks it, so the streams of the connector share the registry safely |
| Peer registry, muxer and SQL statistics, endpoint trees | Owned by Broker's core; read through their own locks (`_connected_peers_m`, `stats::center`, `endpoints_mutex()` and each failover's `_stream_m` with a 100 ms `try_lock_for`) |
| Endpoint counters (`stat_visitable`) | `std::atomic` in the core ([`stat_visitable.hh`](../core/inc/com/centreon/broker/processing/stat_visitable.hh)) |

| Operation | Execution context | Synchronization | Concurrency guarantees |
|---|---|---|---|
| `write()` | Failover thread | Registry lock only | Serialized by the failover; concurrent with an export, which sees the event or not |
| `_on_timer()` / `export_now()` | Pool thread | `_protect` held only to test and set the flags; registry and Broker locks taken one at a time, never under `_protect` | One timer per stream, rearmed after the handler: two ticks of one stream never run together. Two exports never overlap: `_inflight` |
| `_on_exported()` | gRPC thread (or the caller's thread if the exporter completes synchronously, as the test fake does) | `_protect` | Clears `_inflight`; may race with a tick, which then sees `_inflight` either way |
| `stop()` | Failover thread | `_protect` (released while waiting, and around `cancel_exports()`), then registry lock | Returns once no tick runs and no call is pending, or after `export_timeout` seconds with a WARN; past that bound, a callback may still run after `stop()` |
| `statistics()` | Any thread reading endpoint stats, under the failover's `_stream_m` | `_protect`, then registry lock | Read-only |
| `poller_registry::save()` | Pool thread (periodic), failover thread (`write` of a start or stop, `stop`), applier thread (destructor) | Registry lock held during the file write | Serialized by the lock; blocking file I/O on a pool thread at most every 300 s |

Lock order: failover `_stream_m` → `stream::_protect` → `poller_registry::_protect`. The export path holds none of them while calling `_source` (which takes `_stream_m` of every failover, the stats_exporter's own included) or `export_async`.

Assumptions to preserve:

- `export_now()` must not hold `_protect` while it calls `_source->endpoints()`: that call reaches `stream::statistics()` of this same stream, and `absl::Mutex` is not reentrant.
- `export_now()` must not hold `_protect` while calling `export_async()`: the callback takes `_protect` and may run before `export_async()` returns.
- The stream must be owned by a `shared_ptr` before `start()`: the timer and gRPC callbacks capture `weak_from_this()`.
- Gathering blocks a pool thread: up to 100 ms for the endpoint applier mutex, plus up to 100 ms per failover whose stream mutex is busy (inferred from [`helper.cc`](../core/src/stats/helper.cc) and `failover::_forward_statistic`).

## 7. Ownership and Resource Lifetime

```
config::applier::endpoint ──raw ptr──► processing::failover
   failover ──shared_ptr──► connector ──shared_ptr──► poller_registry ──shared_ptr──► persistent_cache
   failover ──shared_ptr──► stream ──shared_ptr──► poller_registry, live_source, otlp_exporter, exporter_config
   timer handler, gRPC callback ──weak_ptr──► stream
   otlp_exporter completion lambda ──shared_ptr──► pending_call (ClientContext, request, response)
```

- The registry belongs to the connector so that it survives a reopening of the stream; streams share it.
- The stream is created by `connector::open()` and released by the failover after `stop()`. Late timer or gRPC callbacks lock a `weak_ptr` and do nothing once it has expired.
- The stream does not keep the `io_context` it is given (`_timer(*io_context)` only): the caller keeps it alive longer than the stream. In `cbd` it is the process-wide pool; in tests, the fixture.
- **Hazard (inferred, not determined)**: when the failover drops the stream while a callback holds the locked `shared_ptr`, the stream is destroyed on that callback's thread. On the gRPC thread this destroys the `otlp_exporter` (stub and channel) from inside a completion callback of that channel. Whether gRPC tolerates it was not determined from the repository; no test covers it.
- The persistent cache is opened by the applier (`<cache_directory>/<broker_name>.cache.<endpoint name>`) and written by `save()` through `transaction()`/`commit()`, which writes a `.new` file then renames it.

## 8. Configuration

Operator view, with examples: [`doc-stats-exporter.md` § Configuration](../doc/doc-stats-exporter.md#configuration). Values below are those of the code.

| Parameter | Type | Default | Effect | Runtime configurable |
|---|---|---|---|---|
| `endpoint` | string `host:port` | none: `msg_fmt` if absent | Collector address | Reload rebuilds the endpoint |
| `encryption` | bool (`absl::SimpleAtob`) | `false` | TLS channel | Reload rebuilds |
| `certificate`, `private_key`, `ca_certificate` | file paths | empty | Read at parse time, only when `encryption` is on; unreadable file → `msg_fmt` | Reload rebuilds only if a path changes: a file rewritten in place is not reread |
| `ca_name` | string | empty | Name expected in the collector certificate | Reload rebuilds |
| `compression` | bool | `false` | gRPC compression | Reload rebuilds |
| `keepalive_interval` | uint, s | `30` | gRPC keepalive | Reload rebuilds |
| `export_timeout` | uint, s, > 0 | `10` | Deadline of an `Export` call | Reload rebuilds |
| `export_interval` | uint, s, > 0 | `30` | Delay between two exports | Reload rebuilds |
| `stale_after` | uint, s, > 0 | `90` | Heartbeat silence that makes a poller `stale` | Reload rebuilds |
| `forget_after` | uint, s | `604800` (7 days); `0` = never | Silence after which a poller without connected peer is forgotten | Reload rebuilds |
| `filters` | — | ignored | Forced to Instance and InstanceStatus | — |
| `cache` | — | forced `true` | `set_default_values` enables the persistent cache whatever the value | — |
| `name`, `retry_interval`, `buffering_timeout` | generic endpoint keys | Broker defaults | Handled by the failover, not by this module | Reload rebuilds |

- Numbers and booleans may be JSON numbers or booleans, or strings: the parser stores both as strings in `config::endpoint::params` ([`parser.cc`](../core/src/config/parser.cc)). Parsing: [`factory::parse_config`](src/factory.cc) with the getters of [`config/endpoint_params.cc`](../core/src/config/endpoint_params.cc); a non-numeric value throws `msg_fmt` naming the key and the endpoint.
- Not validated: `export_timeout` larger than `export_interval` (exports are then skipped while the collector is slow), `stale_after` shorter than the pollers' `instance_heartbeat_interval`.
- Reload: an endpoint whose `config::endpoint` compares equal is kept and only `update()`d, a no-op here; any change in its parameters rebuilds connector, registry and stream (`process.uptime` and the counter start times restart, see INV-008).
- The top-level `stats_exporter` key of the former exporter is ignored with a warning by the parser.
- Build: `add_broker_module(STATS_EXPORTER ON)` in [`broker/CMakeLists.txt`](../CMakeLists.txt); packaged as `centreon-broker-stats-exporter`. Linux only, like the rest of Broker.
- Who writes this output in production configurations (Centreon web) is not determined from this repository.

Minimal output. The Robot tests build the same object, with `endpoint` set to their Python collector ([`stats_exporter.robot`](../../tests/broker-engine/stats_exporter.robot), keyword `Ctn Config Stats Exporter Stack`):

```json
{
  "name": "robot-stats",
  "type": "stats_exporter",
  "endpoint": "127.0.0.1:5317",
  "export_interval": "1"
}
```

## 9. Failure Handling

| Failure scenario | Actual behaviour | Recovery mechanism | Data-loss risk |
|---|---|---|---|
| Collector down or refusing | `Export` fails (status from gRPC), ERROR log, `++_export_failures[code]` | Next tick sends a new snapshot over the same channel | The failed snapshot; no retry, no buffer (by design) |
| Collector slower than `export_interval` | Ticks during the pending call are skipped, WARN each time | Call ends at `export_timeout` | Skipped snapshots |
| Collector rejects datapoints (`partial_success`) | ERROR `collector rejected …`; counted as sent (status OK) | None | Rejected points |
| Exception while gathering or building (`get_endpoint_stats` rethrows, `bad_alloc`) | `_inflight` reset, ERROR `export failed`, timer rearmed | Next tick | That snapshot |
| Endpoint statistics locked > 100 ms | `endpoints()` returns empty, or a failover's tree has `status: busy` without its stream keys | Next tick | Endpoint metrics of that export |
| Invalid configuration | `parse_config` throws `msg_fmt` from `new_endpoint` | Applier's handling of a failing endpoint (Broker architecture § Configuration) | Output not created |
| Cache unreadable at start | ERROR `fail to read cache`; registry starts empty | Pollers are learned again from events and peers | Known-but-down pollers are not exported until seen again |
| Cache write fails | ERROR; `_last_save` already updated, so the periodic save retries 300 s later; `stop()` retries at once | Next save | Pollers changed since the last good save, if `cbd` stops before |
| `cbd` crash | No save | Last save: each start or stop of a poller, the rest at most 300 s old | Heartbeat dates since then; disconnection counters always restart at 0 (peers are not persisted) |
| Shutdown during an export | Call cancelled, its callback awaited (`export_timeout` at most); WARN `export still running` if it does not come | — | That export |
| Peer reconnected within the same second | `connected_since` (seconds) unchanged: not counted | None | One disconnection |
| Several reconnections between two exports | Counted once (peers are compared at export time only) | None | Disconnections undercounted |

Gaps: no retry or backoff, no export at shutdown, no metric for skipped exports (only `exports_skipped` in the endpoint statistics), no consistency of counter start times across a reload that rebuilds the output.

## 10. Architectural Invariants

**INV-001 — Events are acknowledged at once and never retained**

- Guarantee: `write()` returns 1 for every event and `flush()`/`stop()` return 0; nothing waits in the muxer or its retention file because of the collector. A replayed health snapshot would be wrong.
- Enforcement mechanism: [`stream.cc`](src/stream.cc) `write`; test `stats_exporter_stream_test.instance_events_feed_the_export`.
- Relevant implementation: `stream::write`, `stream::flush`, `stream::stop`.

**INV-002 — At most one export in flight per stream**

- Guarantee: a tick that finds `_inflight` set skips its export and counts it.
- Enforcement mechanism: `_inflight` under `_protect`; test `one_export_in_flight`.
- Relevant implementation: `stream::export_now`, `stream::_on_exported`.

**INV-003 — `_inflight` is always cleared**

- Guarantee: either the exporter's callback clears it, or the `catch (...)` of `export_now` does before rethrowing; the timer is rearmed whatever happens.
- Enforcement mechanism: code; test `exporter_exception_allows_next_export`.
- Relevant implementation: `stream::export_now`, `stream::_on_timer`.

**INV-004 — No exception leaves an asynchronous handler**

- Guarantee: `_on_timer` catches `std::exception`; `_on_exported` only updates counters under `_protect`. An escaping exception would end a pool thread for good (Broker architecture, Known limits).
- Enforcement mechanism: code only. `_on_timer` does not catch exceptions outside `std::exception` (assumption: none is thrown).

**INV-005 — No lock of the stream is held across a call that can re-enter it**

- Guarantee: `_source` calls and `export_async` run without `_protect` (see § 6).
- Enforcement mechanism: code, and the synchronous `fake_exporter` of [`stream_test.cc`](test/stream_test.cc), which would deadlock otherwise. The re-entry through `stream::statistics()` is not covered by a unit test (the fake source does not call it).

**INV-006 — A Broker of the same server is not a poller**

- Guarantee: peers and acceptor clients of type `broker` with this Broker's `poller_id` (central and `central-rrd`) are neither poller peers nor sources of `centreon.poller.events.received`.
- Enforcement mechanism: `same_server` in `export_now`; tests `broker_of_the_same_server_is_no_poller`, `events_of_a_broker_of_the_same_server`; Robot `BESE_RRD_BROKER`.

**INV-007 — Health uses Broker time, not the poller's clock**

- Guarantee: `last_heartbeat`, `last_stop`, `last_seen` are reception times in Broker, so a poller clock skew does not hide a silence.
- Enforcement mechanism: `now` passed by `stream::write`; registry tests. `load()` reads them from `last_alive` and `last_command_check` in the cache, which `save()` filled with Broker times.

**INV-008 — Counter start times**

- Guarantee: each cumulative datapoint carries the time its count starts: endpoint creation (`created_at`) or client connection for endpoint counters, `last_connection_success` for RRD and Lua counters, otherwise `snapshot.start_time`.
- Enforcement mechanism: `scope_writer::counter`; metrics builder tests.
- Note (verified): `snapshot.start_time` is `connector::_start_time`, the creation of the stats_exporter endpoint, not the start of `cbd`. Both are equal at start-up; after a reload that rebuilds this output, `process.uptime` restarts and the SQL counters keep counting from their own origin while carrying the new start time.

**INV-009 — The registry is the only cross-stream state, and it is thread safe**

- Guarantee: every public member of `poller_registry` locks `_protect`; the stream adds no shared state outside it.
- Enforcement mechanism: `ABSL_LOCKS_EXCLUDED` / `ABSL_GUARDED_BY` annotations, which only a Clang build with `-Wthread-safety` checks.

**INV-010 — Exported metric names and attributes are a contract**

- Guarantee: names, units and attribute keys are those of [`doc-stats-exporter.md`](../doc/doc-stats-exporter.md); alert rules depend on them.
- Enforcement mechanism: `metrics_builder_test.cc`, Robot suite; the documentation table is maintained by hand.

## 11. Troubleshooting

Logger: `stats` (`log_v2::STATS`), set in the Broker configuration under `log.loggers` (`"stats": "debug"`). The `otlp_exporter` logs through the same logger with the `stats_exporter:` prefix. Peer connections are logged by the `core` logger.

| Level | Message | Source |
|---|---|---|
| INFO | `stats_exporter: module for Centreon Broker <version>` | [`main.cc`](src/main.cc) |
| INFO | `stats_exporter: endpoint '<name>' exporting to <host:port> every <n> s` | [`factory.cc`](src/factory.cc) |
| INFO / ERROR | `stats_exporter: <n> pollers loaded from <file>` / `stats_exporter: fail to read cache <file>: …` | [`connector.cc`](src/connector.cc) |
| INFO / ERROR | `stats_exporter: <n> pollers saved to <file>` / `stats_exporter: fail to save cache <file>: …` | [`connector.cc`](src/connector.cc) |
| DEBUG | `stats_exporter: exporting <n> datapoints, <n> pollers` | [`stream.cc`](src/stream.cc) |
| WARN | `stats_exporter: previous export still in flight, export skipped` | [`stream.cc`](src/stream.cc) |
| ERROR | `stats_exporter: export failed: <what>` (exception while gathering) | [`stream.cc`](src/stream.cc) |
| ERROR | `stats_exporter: cannot save the pollers: …` (at a start or stop of a poller, at `stop()`) | [`stream.cc`](src/stream.cc) |
| ERROR | `stats_exporter: export of <n> datapoints failed: <gRPC message>` | [`otlp_exporter.cc`](../otlp/src/otlp_exporter.cc) |
| ERROR | `stats_exporter: collector rejected <n> datapoints: …` | [`otlp_exporter.cc`](../otlp/src/otlp_exporter.cc) |
| INFO / WARN | `stats_exporter: peer '<broker>' of poller <id> ('<name>') disconnected after its stop` / `… disconnected without announcing a stop` | [`poller_registry.cc`](src/poller_registry.cc) |
| INFO | `stats_exporter: poller <id> ('<name>') forgotten, nothing received from it for <n> s` | [`poller_registry.cc`](src/poller_registry.cc) |
| WARN (`config`) | `config parser: the 'stats_exporter' key is no longer supported and is ignored; …` | [`parser.cc`](../core/src/config/parser.cc) |

Self-statistics of the stream, in the endpoint tree of the output (gRPC `GetEndpointStats` on the Broker RPC port, or the `stats` module output): `exports_sent`, `exports_skipped`, `export_failures` (total), `export_inflight`, `pollers_known`. The failed exports by gRPC code are also exported as `centreon.broker.stats_exporter.export.failures`.

| Symptom | Check | Likely cause |
|---|---|---|
| No metric at all | `stats` INFO lines at start, `endpoint '<name>' exporting to …` | Module not loaded (package, `module_directory`), output not declared, configuration rejected |
| `exports_sent` stays 0, `export_failures` grows | ERROR `export of … failed` and its gRPC message | Wrong port (on a central, 4317 is often Engine's OTLP server), TLS mismatch, collector down |
| `exports_skipped` grows | `export_timeout` against `export_interval` | Collector slower than the interval |
| `export_inflight` stays true | Exports never resume | A completion callback gRPC never called; the exception path is handled since the reset-on-exception fix |
| All pollers `stale` just after a restart | Wait `stale_after` | Grace period ends before the first heartbeats when `stale_after` < `instance_heartbeat_interval` |
| A poller down across a `cbd` restart shows `stale`, not `disconnected` | Expected | Peers are not persisted: `disconnected` needs a peer seen since this start |
| `central-rrd` counted as a poller | Peer `type` and `poller_id` | `poller_id` differs between the two Broker configurations |
| No endpoint metrics in some exports | `status: busy` in endpoint stats | A failover held its stream mutex more than 100 ms (slow SQL write) |
| A removed poller still counted | `forget_after` | Default 7 days; `0` never forgets |

## 12. Extending the Module

**Add a Broker metric from a value Broker already computes**

1. Read it in `live_source` (or in `endpoints_from_stats` if it is in the endpoint tree), into a field of `broker_snapshot` or `endpoint_view`. Keep `broker_source` the only path to Broker singletons, so that `fake_source` in the tests can provide it.
2. Emit it in [`metrics_builder.cc`](src/metrics_builder.cc) with `scope_writer::gauge` or `counter`, attributes on the datapoint, as the existing code does:

   ```cpp
   if (e.lua_errors) {  // optional: emitted only when the stream gives it
     auto* p = w.counter("centreon.broker.lua.errors",
                         "Failures of the Lua script", "{error}",
                         e.stream_since);  // start of the count; 0 = snapshot.start_time
     set_attribute(p->add_attributes(), "centreon.broker.endpoint", e.name);
     p->set_as_int(static_cast<int64_t>(*e.lua_errors));
   }
   ```

3. Add the row to the metrics table of [`doc-stats-exporter.md`](../doc/doc-stats-exporter.md), and a test in `metrics_builder_test.cc` (and in `broker_source_test.cc` for a new JSON key).

Keep INV-008 (give the true start of the count), INV-010 (never rename an exported name or attribute), and build without any lock held.

**Expose a new statistic of another output's stream**: write it in that stream's `statistics(nlohmann::json&)` (pattern: `rrd::output`, `lua::stream`), read it with `get_counter()` in `endpoints_from_stats` into an `std::optional` of `endpoint_view`, and emit it only when set. That change touches another module, and a change in the core needs the Broker owner's agreement ([Broker architecture](../../docs/architecture/broker.md#changes-that-need-the-owners-agreement-first)).

**Consume another event**: add its type to `_stats_exporter_filter` in [`connector.cc`](src/connector.cc), a `case` in `stream::write`, a registry member taking `now`. If it must survive a restart, map it into the Instance/InstanceStatus pair of `save()`/`load()`, or change the cache content so that old caches still load. `10-neb.so` must register the event, or its module must be listed in `broker_module_parents`.

**Add a configuration parameter**: field and default in [`exporter_config.hh`](inc/com/centreon/broker/stats_exporter/exporter_config.hh); read and validate it in `factory::parse_config` with `get_uint`, `get_bool` or `get_string`; test in `factory_test.cc`; row in `doc-stats-exporter.md`; Robot keyword if the tests need it. The default keeps the current behaviour. Reload needs nothing more: any parameter change rebuilds the endpoint.

**Change the export path**: keep INV-002 to INV-005. The stream talks to `otlp::exporter_base` only, so the test exporter (`fake_exporter`) can complete synchronously, later, or throw.

**Tests**: unit tests in [`test/`](test/) build into `ut_broker` (run from `build/`: `tests/ut_broker --gtest_filter='stats_exporter_*'`); end-to-end tests in [`stats_exporter.robot`](../../tests/broker-engine/stats_exporter.robot) with the Python collector of [`Otlp.py`](../../tests/resources/Otlp.py). Rules: [`docs/testing.md`](../../docs/testing.md).

## 13. Source Code Navigation

| Responsibility | Source file | Relevant class or function |
|---|---|---|
| Module registration | [`src/main.cc`](src/main.cc) | `broker_module_init`, `broker_module_parents` |
| Parameters and validation | [`src/factory.cc`](src/factory.cc), [`otlp/src/endpoint_params.cc`](../otlp/src/endpoint_params.cc), [`core/src/config/endpoint_params.cc`](../core/src/config/endpoint_params.cc) | `factory::parse_config`, `parse_grpc_config`, `get_uint` |
| Endpoint, filters, registry ownership | [`src/connector.cc`](src/connector.cc) | `connector`, `_stats_exporter_filter`, `connector::open` |
| Event intake, timer, export | [`src/stream.cc`](src/stream.cc) | `stream::write`, `_on_timer`, `export_now`, `_on_exported`, `stop` |
| Poller health, disconnections, persistence | [`src/poller_registry.cc`](src/poller_registry.cc) | `observe_peers`, `_disconnected`, `snapshot`, `load`, `save` |
| Reading Broker | [`src/broker_source.cc`](src/broker_source.cc) | `live_source`, `endpoints_from_stats` |
| OTLP request | [`src/metrics_builder.cc`](src/metrics_builder.cc) | `metrics_builder::build`, `scope_writer`, `add_broker_metrics`, `add_poller_metrics` |
| gRPC transport | [`otlp/src/otlp_exporter.cc`](../otlp/src/otlp_exporter.cc) | `otlp_exporter::export_async` |
| Endpoint counters (core) | [`stat_visitable.cc`](../core/src/processing/stat_visitable.cc), [`feeder.cc`](../core/src/processing/feeder.cc), [`bbdo/stream.cc`](../core/bbdo/stream.cc) | `count_read`, `count_written`, `count_error`, `bbdo::stream::statistics` (`peer_*` keys) |
| Endpoint trees | [`stats/helper.cc`](../core/src/stats/helper.cc) | `stats::get_endpoint_stats` |
| Peer registry | [`applier/state.cc`](../core/src/config/applier/state.cc) | `state::add_peer`, `remove_peer`, `connected_peers` |
| Tests | [`test/`](test/), [`stats_exporter.robot`](../../tests/broker-engine/stats_exporter.robot) | `stats_exporter_*` suites, `BESE_*` |
