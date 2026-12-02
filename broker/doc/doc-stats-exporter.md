# Broker stats_exporter output

The `stats_exporter` output (`15-stats_exporter.so`) sends the health of Broker and of the pollers it receives to an OpenTelemetry collector, as OTLP metrics over gRPC. It exists so that an SRE stack can alert on a broken collection: a poller disconnected, an Engine stuck, a queue growing, a Broker gone.

## Configuration

An output in the `centreonBroker` object of the central Broker:

```json
{
  "name": "central-stats-exporter",
  "type": "stats_exporter",
  "endpoint": "otel-collector:4317",
  "export_interval": "30"
}
```

| Key | Default | Meaning |
|---|---|---|
| `endpoint` | required | `host:port` of the collector (OTLP/gRPC) |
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
- The peer registry forgets a poller when it disconnects. The registry keeps every peer seen since the start, and saves the pollers in the persistent cache of the endpoint (`<cache_dir>.cache.<name>`), so that a poller still down after a restart of `cbd` is still exported.
- A disconnection is `graceful` when the poller sent an Instance event with `running = false` after this connection opened, `abnormal` otherwise (crash, kill, network). A reconnection between two exports is seen through the change of `connected_since`.

Poller health, from the worst: `stopped` (last Instance said `running = false`), `disconnected` (it had a direct connection to this Broker and none is left), `stale` (no heartbeat for `stale_after` seconds; a new Broker waits `stale_after` seconds before calling a poller stale), `ok`. A poller behind a remote server has no direct connection: its health comes from its heartbeats.

## Metrics

Resource: `service.name` = `centreon-broker`, `service.namespace` = `centreon`, `service.instance.id` = broker name, `service.version`, `centreon.broker.poller.id`, `centreon.broker.poller.name`. Scope: `centreon.broker.stats_exporter`.

| Metric | Type, unit | Attributes |
|---|---|---|
| `process.uptime` | Gauge, s | — |
| `centreon.broker.thread_pool.size` | Gauge, `{thread}` | — |
| `centreon.broker.muxer.queued_events` | Gauge, `{event}` | `centreon.broker.endpoint` |
| `centreon.broker.muxer.unacknowledged_events` | Gauge, `{event}` | `centreon.broker.endpoint` |
| `centreon.broker.muxer.retention.progress` | Gauge, ratio | `centreon.broker.endpoint` (only with a retention file) |
| `centreon.broker.sql.connection.waiting_tasks` | Gauge, `{task}` | `centreon.sql.connection.id` |
| `centreon.broker.sql.connection.activity` | Gauge, ratio | `centreon.sql.connection.id` |
| `centreon.broker.sql.query.duration` | Gauge, s (average) | `centreon.sql.connection.id`, `kind` = `query` or `statement` |
| `centreon.broker.stats_exporter.export.failures` | Cumulative sum, `{export}` | `rpc.grpc.status_code` (only once an export failed) |
| `centreon.poller.connected` | Gauge, 0 or 1 | `centreon.poller.id`, `centreon.poller.name`, `centreon.peer.name`, `centreon.peer.type` |
| `centreon.poller.connected_since` | Gauge, Unix s | same, connected peers only |
| `centreon.poller.disconnections` | Cumulative sum, `{disconnection}` | same, plus `reason` = `graceful` or `abnormal` |
| `centreon.poller.running` | Gauge, 0 or 1 | `centreon.poller.id`, `centreon.poller.name` |
| `centreon.poller.heartbeat.last_received` | Gauge, Unix s | same, once a heartbeat was received |
| `centreon.poller.heartbeat.age` | Gauge, s | same |
| `centreon.poller.info` | Gauge, always 1 | same, plus `centreon.engine.version` |
| `centreon.pollers` | Gauge, `{poller}` | `state` = `ok`, `stale`, `disconnected`, `stopped` (all four, 0 included) |

The cumulative sums count since the start of Broker (`start_time_unix_nano`).

## Alerting

Broker cannot report its own end: alert on the absence of `process.uptime` for a few export intervals (Prometheus: `absent_over_time(process_uptime_seconds[2m])`). Other useful rules: `centreon_pollers{state!="ok"} > 0`, `centreon_poller_heartbeat_age_seconds > 90`, `increase(centreon_poller_disconnections_total{reason="abnormal"}[10m]) > 0`, a growing `centreon_broker_muxer_queued_events` on the SQL output.

Out of scope: the communication of the pollers through Gorgone (Gorgone's `GET /internal/constatus` gives the last ping per node).

## Code

`broker/stats_exporter/`: `factory` (configuration), `connector` (endpoint, owns the registry), `stream` (events, timer, export), `poller_registry` (poller health, persistence), `metrics_builder` (OTLP request), `broker_source` (what is read from Broker). The gRPC exporter and the endpoint parameter readers are in the static library `otlp_transport` of `broker/otlp/`. Tests: `broker/stats_exporter/test/` (`ut_broker`), `tests/broker-engine/stats_exporter.robot`.
