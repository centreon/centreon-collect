# Broker stats_exporter output

The `stats_exporter` output (`15-stats_exporter.so`) sends the health of Broker and of the pollers it receives to an OpenTelemetry collector, as OTLP metrics over gRPC. It exists so that an SRE stack can alert on a broken collection: a poller disconnected, an Engine stuck, a queue growing, a Broker gone.

## Configuration

An output in the `centreon-broker.json` object of the central Broker:

```json
{
  "name": "central-stats-exporter",
  "type": "stats_exporter",
  "endpoint": "127.0.0.1:5317",
  "export_interval": "30"
}
```

| Key | Default | Meaning |
|---|---|---|
| `endpoint` | required | `host:port` of the collector (OTLP/gRPC). On a central, 4317 is usually taken by the OpenTelemetry server of Engine: give the collector another port |
| `encryption` | `false` | TLS to the collector |
| `certificate`, `private_key`, `ca_certificate` | empty | Paths of PEM files, read when `encryption` is on |
| `ca_name` | empty | Name expected in the collector certificate |
| `compression` | `false` | gRPC compression |
| `keepalive_interval` | `30` | gRPC keepalive, seconds |
| `export_timeout` | `10` | Deadline of an export, seconds |
| `export_interval` | `30` | Seconds between two exports |
| `stale_after` | `90` | A poller without heartbeat for this many seconds is `stale` (Engine sends one every `instance_heartbeat_interval`, 30 s by default) |
| `forget_after` | `604800` | A poller not heard of for this many seconds is forgotten, so that a poller removed from the configuration stops counting; `0` keeps them |

The connection keys are those of the `otlp` output: both use the same transport. Filters cannot be set: the output always receives the `neb:Instance` and `neb:InstanceStatus` events. The top-level `stats_exporter` key of the 2023 exporter is ignored with a warning.

## How it works

- `write()` stores each Instance and InstanceStatus event in the poller registry and acknowledges it at once. Nothing is kept in retention while the collector is down: a health snapshot replayed later would be wrong.
- Every `export_interval` seconds, a timer on the Broker thread pool reads the peer registry (`config::applier::state::connected_peers()`), the muxer and SQL statistics (`stats::center`, under its lock) and the registry, builds one OTLP request and sends it. One export is in flight at a time; a tick that finds the previous one unfinished is skipped.
- The endpoint metrics come from the statistics the `stats` module and the gRPC API `GetEndpointStats` read; each lock is taken with a 100 ms timeout, and an export that finds the endpoints busy carries no endpoint metric.
- The endpoint counters come from Broker's core: a connector (failover) counts the events it writes to its stream and reads from it, and its errors; a client of an acceptor (feeder) does the same, and its BBDO stream tells the peer it negotiated, which gives the poller of `centreon.poller.events.received`. The RRD and Lua outputs add their own statistics; the SQL connections keep a histogram of their durations and count the database errors by type.
- Another Broker of the same server (the central Broker and `central-rrd`, which share the poller id) is not counted as a poller. The output can be added to `central-rrd` too: it then exports the Broker metrics of `central-rrd` and no poller.
- The peer registry forgets a poller when it disconnects. The registry keeps every peer seen since the start, and saves the pollers in the persistent cache of the endpoint (`<cache_dir>.cache.<name>`), so that a poller still down after a restart of `cbd` is still exported.
- A disconnection is `graceful` when the poller sent an Instance event with `running = false` after this connection opened, `abnormal` otherwise (crash, kill, network). A reconnection between two exports is seen through the change of `connected_since`.

Poller health, from the worst: `stopped` (last Instance said `running = false`), `disconnected` (it had a direct connection to this Broker and none is left), `stale` (no heartbeat for `stale_after` seconds; a new Broker waits `stale_after` seconds before calling a poller stale), `ok`. A poller behind a remote server has no direct connection: its health comes from its heartbeats.

## Metrics

Resource: `service.name` = `centreon-broker`, `service.namespace` = `centreon`, `service.instance.id` = broker name, `service.version`, `centreon.broker.poller.id`, `centreon.broker.poller.name`. Scope: `centreon.broker.stats_exporter`.

| Metric | Type, unit | Attributes |
|---|---|---|
| `process.uptime` | Gauge, s | — |
| `centreon.broker.thread_pool.size` | Gauge, `{thread}` | — |
| `centreon.broker.endpoint.connected` | Gauge, 0 or 1 | `centreon.broker.endpoint`: 1 when a connector is connected to its peer, or when an acceptor has at least one client |
| `centreon.broker.endpoint.event_rate` | Gauge, `{event}/s` | `centreon.broker.endpoint`: events read or written per second over the last 30 s |
| `centreon.broker.endpoint.last_event` | Gauge, Unix s | `centreon.broker.endpoint`, once the endpoint or one of its clients has read or written an event |
| `centreon.broker.endpoint.events` | Cumulative sum, `{event}` | `centreon.broker.endpoint`, `direction` = `read` or `written`; for an acceptor, one datapoint per client with `centreon.peer.name` |
| `centreon.broker.endpoint.errors` | Cumulative sum, `{error}` | same as `events`, without `direction`: failed and lost connections, failed writes |
| `centreon.broker.rrd.updates` | Cumulative sum, `{value}` | `centreon.broker.endpoint`, RRD outputs only: values written to RRD files |
| `centreon.broker.rrd.rebuilds.pending` | Gauge, `{file}` | `centreon.broker.endpoint`, RRD outputs only: RRD files being rebuilt |
| `centreon.broker.lua.events` | Cumulative sum, `{event}` | `centreon.broker.endpoint`, Lua outputs only: events given to the script |
| `centreon.broker.lua.errors` | Cumulative sum, `{error}` | `centreon.broker.endpoint`, Lua outputs only: failures of `filter()`, `write()` or `flush()` |
| `centreon.broker.muxer.queued_events` | Gauge, `{event}` | `centreon.broker.endpoint` |
| `centreon.broker.muxer.unacknowledged_events` | Gauge, `{event}` | `centreon.broker.endpoint` |
| `centreon.broker.muxer.retention.progress` | Gauge, ratio | `centreon.broker.endpoint` (only with a retention file) |
| `centreon.broker.sql.connection.waiting_tasks` | Gauge, `{task}` | `centreon.sql.connection.id` |
| `centreon.broker.sql.connection.activity` | Gauge, ratio | `centreon.sql.connection.id` |
| `centreon.broker.sql.query.duration` | Histogram, s (bounds 0.005 to 10 s) | `centreon.sql.connection.id`, `kind` = `query` or `statement` (only once one ran) |
| `centreon.broker.sql.errors` | Cumulative sum, `{error}` | `centreon.sql.connection.id`, `error.type` = `connection_lost`, `deadlock`, `timeout` or `other` (only once one happened) |
| `centreon.broker.stats_exporter.export.failures` | Cumulative sum, `{export}` | `rpc.grpc.status_code` (only once an export failed) |
| `centreon.poller.connected` | Gauge, 0 or 1 | `centreon.poller.id`, `centreon.poller.name`, `centreon.peer.name`, `centreon.peer.type` |
| `centreon.poller.connected_since` | Gauge, Unix s | same, connected peers only |
| `centreon.poller.disconnections` | Cumulative sum, `{disconnection}` | same, plus `reason` = `graceful` or `abnormal` |
| `centreon.poller.running` | Gauge, 0 or 1 | `centreon.poller.id`, `centreon.poller.name` |
| `centreon.poller.events.received` | Cumulative sum, `{event}` | `centreon.poller.id`, `centreon.poller.name`, `centreon.peer.name`: events received on the connection of the poller, heartbeats included |
| `centreon.poller.heartbeat.last_received` | Gauge, Unix s | `centreon.poller.id`, `centreon.poller.name`, once a heartbeat was received |
| `centreon.poller.info` | Gauge, always 1 | `centreon.poller.id`, `centreon.poller.name`, `centreon.engine.version` |
| `centreon.pollers` | Gauge, `{poller}` | `state` = `ok`, `stale`, `disconnected`, `stopped` (all four, 0 included) |

The cumulative sums carry the time they count from in `start_time_unix_nano`: the creation of the stats_exporter output (the start of Broker, or a reload that changes its configuration, which also restarts `process.uptime`), except the endpoint counters (creation of the endpoint, or connection of the client for an acceptor), the RRD and Lua counters (opening of the stream, which a reconnection renews) and the SQL counters and histograms (creation of the SQL connection). A connection or a stream that starts again starts its counters again.

`centreon.sql.connection.id` stays the same as long as the connection lives. Outputs with the same database settings share their connections, so the id does not name an output. A connection created later takes the smallest free id, with a new start time.

## Alerting

Broker cannot report its own end: alert on the absence of `process.uptime` for a few export intervals (Prometheus: `absent_over_time(process_uptime_seconds[2m])`). Other useful rules: `centreon_pollers{state!="ok"} > 0`, `time() - centreon_poller_heartbeat_last_received_seconds > 90` (the age of the last heartbeat is computed by the query, not exported), `rate(centreon_poller_events_received_total[5m]) == 0` (a poller connected but silent: heartbeats count as events, so this does not detect a poller that sends heartbeats and no check results), `centreon_broker_endpoint_connected == 0`, `increase(centreon_broker_endpoint_errors_total[10m]) > 0`, `increase(centreon_broker_sql_errors_total{error_type="deadlock"}[10m]) > 0`, `histogram_quantile(0.99, rate(centreon_broker_sql_query_duration_seconds_bucket[5m]))`, `increase(centreon_poller_disconnections_total{reason="abnormal"}[10m]) > 0`, a growing `centreon_broker_muxer_queued_events` on the SQL output.

**Out of scope: the communication of the pollers through Gorgone (Gorgone's `GET /internal/constatus` gives the last ping per node).**

## Code

Developer documentation (data flow, threads, lifetimes, failure handling, how to extend): [`broker/stats_exporter/README.md`](../stats_exporter/README.md). Tests: `broker/stats_exporter/test/` (`ut_broker`), `tests/broker-engine/stats_exporter.robot`.
