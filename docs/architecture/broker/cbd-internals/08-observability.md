# 8. Observability

Sources: [`core/src/stats/center.cc`](../../../../broker/core/src/stats/center.cc),
[`core/src/brokerrpc.cc`](../../../../broker/core/src/brokerrpc.cc),
[`core/src/broker_impl.cc`](../../../../broker/core/src/broker_impl.cc),
[`stats/src/`](../../../../broker/stats/src/)

Three independent ways to see what `cbd` is doing: a live gRPC API, an optional JSON FIFO, and the
logs.

```mermaid
%%{init: {"flowchart": {"useMaxWidth": false}}}%%
flowchart LR
    subgraph producers
      MX["muxers"] --> C
      SQL["sql connections"] --> C
      EP["endpoints (acceptor/feeder/failover)"] --> C
      ENG["multiplexing::engine"] --> C
    end
    C["stats::center<br/>protobuf BrokerStats"]
    C --> RPC["brokerrpc :51000+broker_id<br/>service Broker"]
    C --> FIFO["stats module<br/>JSON written to a FIFO"]
    RPC --> CLI["cbd-stats / grpcurl / centreon UI"]
```

---

## `stats::center`

A single protobuf `BrokerStats` object protected by the center's own lock, updated by every
component ([center.cc](../../../../broker/core/src/stats/center.cc)).

| Producer | Registration / update | Line |
|---|---|---|
| multiplexing engine | `register_engine()` | [center.cc:70](../../../../broker/core/src/stats/center.cc#L70) |
| muxers | `update_muxer(name, queue_file, size, unacked)` | [center.cc:123](../../../../broker/core/src/stats/center.cc#L123) |
| muxer queue files | `init_queue_file()` / `clear_muxer_queue_file()` | [center.cc:136](../../../../broker/core/src/stats/center.cc#L136) / [:223](../../../../broker/core/src/stats/center.cc#L223) |
| SQL connections | `add_connection()` / `remove_connection()` | [center.cc:85](../../../../broker/core/src/stats/center.cc#L85) / [:90](../../../../broker/core/src/stats/center.cc#L90) |
| processing threads | `get_processing_stats()` | [center.cc:218](../../../../broker/core/src/stats/center.cc#L218) |

Muxer stats are refreshed at most once per second, under the lock the muxer already holds
(`_update_stats()` [muxer.cc:725-735](../../../../broker/core/multiplexing/src/muxer.cc#L725-L735)) — cheap enough
to be called from the hot path.

Endpoint-level stats come from a different mechanism: `stat_visitable::stats()` walks each
processing object and each stream's `statistics(json&)`
([stat_visitable.cc](../../../../broker/core/src/processing/stat_visitable.cc)); `unified_sql::stream::statistics()`
([unified_sql/src/stream.cc:685-709](../../../../broker/unified_sql/src/stream.cc#L685-L709)) is a good example of
what a stream exposes.

## The gRPC API

Started unconditionally in `main()` on `listen_address:51000 + broker_id` (or `grpc.rpc_port`)
([main.cc:352-367](../../../../broker/core/src/main.cc#L352-L367)), implemented by
[`brokerrpc`](../../../../broker/core/src/brokerrpc.cc#L35) + [`broker_impl`](../../../../broker/core/src/broker_impl.cc).
Service definition: [`core/src/broker.proto`](../../../../broker/core/src/broker.proto#L10).

| Category | Calls |
|---|---|
| identity / process | `GetVersion`, `GetProcessStats`, `GetGenericStats` |
| multiplexing | `GetMuxerStats`, `GetProcessingStats` |
| SQL | `GetSqlManagerStats`, `SetSqlManagerStats`, `GetConflictManagerStats` |
| topology | `GetNumModules`, `GetModulesStats`, `GetNumEndpoint`, `GetEndpointStats`, `GetPeers` |
| actions | `RebuildRRDGraphs`, `RemoveGraphs`, `RemovePoller`, `GetBa` |
| logging | `GetLogInfo`, `SetLogLevel`, `SetLogFlushPeriod` |
| crypto | `Aes256Encrypt`, `Aes256Decrypt` |

Implementations are one function each in
[broker_impl.cc:49-440](../../../../broker/core/src/broker_impl.cc#L49-L440). Note that the constructor also
**registers BBDO events** (`rebuild_graphs`, `remove_graphs`, `remove_poller`, `ba_info`)
([brokerrpc.cc:39-57](../../../../broker/core/src/brokerrpc.cc#L39-L57)) — the action RPCs work by injecting a
real event into the multiplexing engine, which then reaches `unified_sql` or `bam` through the
normal path. Nothing bypasses the pipeline.

The server listens with `InsecureServerCredentials()`
([brokerrpc.cc:61](../../../../broker/core/src/brokerrpc.cc#L61)) — bind it to `localhost` unless you front it
with something.

Useful during an incident:

```bash
grpcurl -plaintext -d '{"str_arg":"central-broker-master-sql"}' \
        localhost:51001 com.centreon.broker.Broker/GetMuxerStats
```

`total_events` vs `unacknowledged_events` in the answer tells you whether an output is falling
behind, and `queue_file` tells you whether it already spilled to disk.

## The stats module

Optional (`"stats"` block in the config, see
[central-module.json:53-58](../../../../agent/bench/centreon_conf/centreon-broker/central-module.json#L53-L58)).
It periodically serializes the whole stats tree to JSON and writes it into a **named FIFO**:

- `worker::run(fifo_file)` starts a `stats_worker` thread
  ([stats/src/worker.cc:57-69](../../../../broker/stats/src/worker.cc#L57-L69));
- the FIFO is opened `O_WRONLY | O_NONBLOCK`
  ([worker.cc:88-90](../../../../broker/stats/src/worker.cc#L88-L90)) — if nobody reads it, nothing blocks;
- the JSON is built by [`stats/src/builder.cc`](../../../../broker/stats/src/builder.cc);
- the FIFO is unlinked on exit ([worker.cc:162](../../../../broker/stats/src/worker.cc#L162)).

## Logging

`log_v2` (in [`common/log_v2/`](../../../../common/log_v2/)) wraps spdlog with one named logger per
subsystem: `core`, `config`, `sql`, `processing`, `perfdata`, `bbdo`, `tcp`, `tls`, `lua`, `bam`,
`neb`, `rrd`, `grpc`, `stats`… — the exact list is what you see in the `log.loggers` config object.

Two things to know:

1. **The log configuration is applied before any thread starts**
   ([main.cc:329-335](../../../../broker/core/src/main.cc#L329-L335)); on `SIGHUP` only *atomic* changes are
   allowed ([main.cc:145-146](../../../../broker/core/src/main.cc#L145-L146)), and `failover::_run()` asserts on
   `not_threadsafe_configuration()` ([failover.cc:310](../../../../broker/core/src/processing/failover.cc#L310)).
2. **Levels are changeable at runtime** with `SetLogLevel`
   ([broker_impl.cc:351](../../../../broker/core/src/broker_impl.cc#L351)) — no restart needed to get `trace` on a
   single subsystem.

The most useful trace lines when following one event through the pipeline:

| Logger | Message | Emitted at |
|---|---|---|
| `processing` | `feeder '<name>': sending 1 event <type> from stream to muxer` | [feeder.cc:342-348](../../../../broker/core/src/processing/feeder.cc#L342-L348) |
| `core` | `muxer <ptr>:publish on muxer '<name>': N events` | [muxer.cc:354](../../../../broker/core/multiplexing/src/muxer.cc#L354) |
| `core` | `engine::_send_to_subscribers send N events to M muxers` | [engine.cc:408-410](../../../../broker/core/multiplexing/src/engine.cc#L408-L410) |
| `core` | `multiplexing: acknowledging N events from <name>` | [muxer.cc:233-241](../../../../broker/core/multiplexing/src/muxer.cc#L233-L241) |
| `sql` | `unified sql: write event category:C, element:E` | [unified_sql/src/stream.cc:715-717](../../../../broker/unified_sql/src/stream.cc#L715-L717) |
| `bbdo` | `BBDO: serialized event of type X to N bytes` | [bbdo/basic_stream.cc:1167-1169](../../../../broker/core/bbdo/basic_stream.cc#L1167-L1169) |
