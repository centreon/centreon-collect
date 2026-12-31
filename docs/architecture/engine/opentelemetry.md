# OpenTelemetry module (`libopentelemetry.so`)

[Engine at a glance](README.md) · [From startup to shutdown](engine-startup.md) · [The life of a check](engine-checks.md) · [After a state change](engine-notifications.md) · [Interfaces](engine-interfaces.md) · [Threads, lifetimes and failures](engine-internals.md) · [Reference](engine-doc.md)

The agent side of the Centreon Monitoring Agent (CMA) is described in the [CMA documentation](../agent/README.md).

**In short.** The module lets Engine take check results from outside instead of running plugins itself. It receives OpenTelemetry metrics, either plain OTLP (from Telegraf or any collector) or from CMA streams. It finds the host and service each metric belongs to, turns the metrics into a passive check result, and hands it to Engine's reaper. For the CMA it also does the reverse: it computes each agent's list of checks from the Engine configuration, sends it, and relays forced checks and event-handler switches. Engine knows the module only through a small interface (`open_telemetry_base`) and a fake connector (`otel_connector`).

**Contents:** [What it does](#what-it-does) · [Architecture](#architecture) · [From metrics to a check result](#from-metrics-to-a-check-result) · [Talking to agents](#talking-to-agents) · [Lifecycle](#lifecycle) · [Threads and locks](#threads-and-locks) · [Ownership and lifetimes](#ownership-and-lifetimes) · [Configuration](#configuration) · [Failure handling](#failure-handling) · [Invariants](#invariants) · [Troubleshooting](#troubleshooting) · [Extending the module](#extending-the-module) · [Source navigation](#source-navigation)

## What it does

- **Receives metrics** on one gRPC server: the OTLP `MetricsService.Export` call, and the CMA `AgentService.Export` bidirectional stream. In reversed mode it also connects to agents itself (`ReversedAgentService.Import`).
- **Turns metrics into check results** for the hosts and services whose check command uses an OpenTelemetry connector. Results are always **passive**: they arrive when the sender sends them, not when Engine schedules a check.
- **Configures agents** (CMA only): which services to check, with which command lines, intervals, timeperiods and event handlers, and re-sends that list when Engine reloads.
- **Serves Telegraf its configuration** over HTTP(S), when configured.
- **Serves the CA certificate** to agents that bootstrap their trust from a fingerprint.

Outside its scope: running plugins (Telegraf or the agent does), HARD/SOFT state computation and notifications (Engine core), storing metrics (Broker). Metrics that match no host or service are dropped: the hook meant to forward them to Broker, `_forward_to_broker`, is empty.

**Where in the code**
- `engine/modules/opentelemetry/src/main.cc`: `nebmodule_init`, `nebmodule_reload`, `nebmodule_deinit`
- `engine/modules/opentelemetry/src/open_telemetry.cc`: `open_telemetry` (the module singleton)
- `engine/inc/com/centreon/engine/commands/otel_interface.hh`: `open_telemetry_base`, `host_serv_list`, `host_serv_extractor`, `otl_check_result_builder_base`
- `engine/src/commands/otel_connector.cc`: `otel_connector`

## Architecture

```mermaid
flowchart TB
    T["Telegraf or OTLP collector"]
    AD["CMA, direct mode"]
    AR["CMA, reversed mode"]
    subgraph Module["libopentelemetry.so"]
        CS["telegraf conf_server<br/>HTTP(S)"]
        S["otl_server<br/>gRPC server"]
        RC["agent_reverse_client"]
        OT["open_telemetry::on_metric<br/>extractors"]
        B["check result builders"]
    end
    subgraph Engine["Engine core, main thread"]
        C["otel_connector"]
        R["checker reaper"]
    end
    T -.->|"GET ?host="| CS
    T -->|"MetricsService.Export"| S
    AD <-->|"AgentService.Export"| S
    RC <-->|"ReversedAgentService.Import"| AR
    S --> OT
    RC --> OT
    OT -->|"command_manager task"| C
    C --> B
    B -->|"passive check_result"| R
```

| Component | Responsibility | Main identifiers |
|---|---|---|
| Module singleton | Loads and reloads the JSON file, owns the servers, receives every metric request | `open_telemetry`, `open_telemetry::on_metric`, `_reload` |
| gRPC server | Hosts the OTLP metrics service, the CMA agent service and the CA certificate service on one port | `otl_server`, `metric_service`, `agent_service`, `certificate_service` |
| Reverse client | One connection per configured agent endpoint, reconnected after a failure | `agent_reverse_client`, `to_agent_connector`, `agent_connection` |
| Agent connection | One per CMA stream, either direction: reads results, writes configuration and orders | `agent_impl<>`, `server_bireactor`, `agent_impl_base` registry |
| Extractors | Find the host and service of a data point from its attributes | `host_serv_extractor`, `host_serv_attributes_extractor` |
| Builders | Turn the data points of one host or service into a `check_result` | `otl_check_result_builder`, `nagios_check_result_builder`, `agent_check_result_builder` |
| Fake connector | Links Engine commands to the module, keeps the allowed host/service list | `otel_connector`, `host_serv_list` |
| Telegraf configuration server | Answers Telegraf with the plugins to run for a host | `telegraf::conf_server` |
| Agent statistics | Counts connected agents and sends their host information to Broker | `agent_stat` |

**Where in the code**
- `engine/modules/opentelemetry/src/otl_server.cc`, `src/centreon_agent/agent_service.cc`, `src/centreon_agent/agent_impl.cc`, `src/centreon_agent/agent_reverse_client.cc`, `src/centreon_agent/to_agent_connector.cc`
- `src/host_serv_extractor.cc`, `src/otl_check_result_builder.cc`, `src/telegraf/nagios_check_result_builder.cc`, `src/centreon_agent/agent_check_result_builder.cc`
- `src/telegraf/conf_server.cc`, `src/centreon_agent/agent_stat.cc`, `src/certificate_service.cc`

## From metrics to a check result

Plain OTLP and CMA results take the same path from `open_telemetry::on_metric` onwards. Only the connector's command line differs: which attributes hold the host and service, and which builder reads the metrics.

```mermaid
flowchart LR
    E1["MetricsService.Export"] --> OM
    E2["agent stream:<br/>otel_request"] --> OM
    OM["on_metric<br/>(gRPC thread)"] --> SP["Split into data points<br/>otl_data_point"]
    SP --> X{"An extractor finds<br/>an allowed host/service?"}
    X -->|no| DROP1["Dropped<br/>(TRACE: unknown data_points)"]
    X -->|yes| G["Group by host, service,<br/>metric; sort by time"]
    G -->|"command_manager::enqueue"| MT["Main thread task"]
    MT --> CN{"otel_connector<br/>for this host/service?"}
    CN -->|no| DROP2["Dropped (ERROR)"]
    CN -->|yes| BLD["Builder: status + perfdata<br/>of the same timestamp"]
    BLD -->|"no status metric"| DROP3["Dropped (ERROR)"]
    BLD --> REAP["Passive check_result<br/>add_check_result_to_reap"]
```

1. **Receive.** `MetricsService.Export` hands the request to `on_metric` and answers `OK` at once, with no partial-success field, even if every data point is dropped later. A CMA stream does the same with the `otel_request` of each message from an agent.
2. **Split.** `otl_data_point::extract_data_points` walks resource, scope and metric, and makes one data point per gauge, sum, histogram, exponential histogram or summary point. Other metric types are skipped. A number point's value is `as_double`, or `as_int` when `as_double` is 0; histograms and summaries give their `count`.
3. **Extract.** Each data point is offered to the extractors, starting with the last one that matched. An extractor reads a string attribute (host, then service) from the resource, the scope or the data point, as its connector line says. The pair is kept only if it is in the connector's allowed list (`host_serv_list`, filled by the hosts and services that use the connector); a service name of `""` means the host check.
4. **Group.** Matched points are grouped by host, service and metric name, ordered by timestamp. This map lives only for the request; nothing is kept between requests.
5. **Hand over.** One task per request is queued with `command_manager::enqueue`; it runs on Engine's main thread. For each host/service it looks up the connector and calls its builder.
6. **Build.** The builder needs a status metric. It takes the status sample with the latest timestamp, then only the perfdata samples with that same timestamp, and fills a passive `check_result` that goes to the reaper with `checker::add_check_result_to_reap`.

| Builder (`--processor=`) | Status from | Output | Perfdata and thresholds |
|---|---|---|---|
| `centreon_agent` | Metric `status`; exemplars `status_confirmed` (HARD or SOFT) and `current_attempt` | The `description` of the status metric | Every other metric; thresholds and min/max from exemplars keyed `warn_lt`, `warn_le`, `warn_gt`, `warn_ge`, `crit_*`, `min`, `max`. Sets `CHECK_OPTION_CMA_RESULT`. |
| `nagios_telegraf` | Metric whose name ends with `_state` (`check_icmp_state`) | `OK`, `WARNING`, `CRITICAL` or `UNKNOWN`, then the perfdata | Metrics named `<plugin>_<suffix>` (`value`, `min`, `max`, `warning_*`, `critical_*`), label from attribute `perfdata`, unit from attribute `unit` |

A CMA result already carries its state type: Engine takes HARD or SOFT and the attempt from the agent, and also sends the service's command line to Broker as a processed check (`service.cc`, `CHECK_OPTION_CMA_RESULT`). How the agent fills these fields: [From measurement to Engine](../agent/cma-results.md).

**Where in the code**
- `engine/modules/opentelemetry/src/otl_server.cc`: `metric_service::Export`
- `src/open_telemetry.cc`: `open_telemetry::on_metric`, `_forward_to_broker`
- `inc/com/centreon/engine/modules/opentelemetry/otl_data_point.hh`: `otl_data_point::extract_data_points`
- `src/host_serv_extractor.cc`: `host_serv_attributes_extractor`; `engine/src/commands/otel_interface.cc`: `host_serv_list`
- `engine/src/commands/otel_connector.cc`: `otel_connector::get_otel_connector_from_host_serv`, `otel_connector::process_data_pts`
- `src/otl_check_result_builder.cc`: `otl_check_result_builder::process_data_pts`; the two builders above
- Tests: `engine/tests/opentelemetry/otl_converter_test.cc`, `agent_check_result_builder_test.cc`, `host_serv_extractor_test.cc`, `open_telemetry_test.cc`

## Talking to agents

### What Engine's own check does

An OpenTelemetry service still has a check command and can be scheduled by Engine. When Engine runs it, `otel_connector::run` does not wait for a result: it asks the agent that checks this service to run it now (`force_check`) and returns. The result comes back later on the stream, like any other. If no connected agent checks the service, `run` throws, and Engine records an UNKNOWN result "(Execute command failed)". The synchronous `run` always throws.

```mermaid
sequenceDiagram
    participant L as Engine loop (main thread)
    participant C as otel_connector
    participant R as agent registry
    participant A as Agent stream (gRPC)
    L->>C: run(service)
    C->>R: force_check(host_id, service_id)
    alt an agent checks it
        R->>A: MessageToAgent.force_check
        C-->>L: returns at once
        A-->>L: later: result on the stream, passive
    else no agent
        R--xC: throws "No agent that checks service ..."
        C-->>L: rethrow, UNKNOWN "(Execute command failed)"
    end
```

### A CMA connection and its configuration

```mermaid
sequenceDiagram
    participant A as centagent
    participant G as agent_impl (gRPC threads)
    participant M as Engine main thread
    A->>G: open stream (direct) or accept Import (reversed)
    Note over G: direct: token checked first,<br/>refused stream never gets an agent_impl
    A->>G: init (host, version, OS, encryption_ready)
    G->>M: enqueue: compute configuration
    M->>M: services of that host using an OTel command,<br/>timeperiods, event handlers, key and salt
    alt differs from the last one sent
        M->>G: write MessageToAgent.config
        G->>A: config
    else same
        Note over M: "No need to update conf"
    end
    A->>G: otel_request (results)
    G->>M: on_metric, then a main-thread task
```

- **Which services.** The host is found by the name the agent sends in `init`. The agent gets the host's own check (if its command is an OpenTelemetry one, directly or through `forward`) and every service of that host whose command is. Command lines are macro-expanded and filtered by the CMA whitelist; a refused command is logged and left out.
- **Unknown host.** If no host has that name, Engine logs an error and sends an `UnknownHost` event to Broker with what the agent said about itself. A known host with no OpenTelemetry service only logs an error.
- **What is sent.** Global settings (`check_timeout`, `export_period`, `max_concurrent_checks`, `use_exemplar` = true), each service with intervals in seconds (`interval_length` applied), `max_attempts`, timeperiod and timezone, event handlers and their switch, and only the timeperiods the services name. Command lines and event handlers are sent encrypted (`encrypt::`) together with the key and salt only when the stream is TLS, the agent said it can decrypt, and Engine has a credentials key; otherwise in clear.
- **When.** At the agent's `init`, and after every Engine reload for every connected agent, direct or reversed. A configuration identical to the last one sent is not re-sent.
- **Orders.** `force_check` and `enable_event_handler` find the agent through a registry keyed by `(host_id, service_id)`, filled from each configuration sent. Event-handler switches are remembered for later configurations and cleared on every reload.
- **Token.** Direct mode: a stream without a trusted, unexpired JWT is refused (`UNAUTHENTICATED`); an accepted stream is closed at the first message read after the token expires. Reversed mode: Engine sends the `token` of the endpoint's configuration.
- **Reversed reconnection.** A failed connection is retried after a fixed 10 s, once per failure.

The CA certificate service is registered only when the server uses TLS and has a CA. It checks only the `x-token` header against the SHA-256 fingerprint of its CA, never the JWT, and logs each delivery at CRITICAL. Agent side: [CA bootstrap](../agent/cma-startup.md#trust-and-security).

**Where in the code**
- `engine/src/commands/otel_connector.cc`: `otel_connector::run`; `engine/src/service.cc`: `run_failure` in `service::run_async_check`
- `src/centreon_agent/agent_service.cc`: `agent_service::Export`; `common/grpc/src/grpc_server.cc`: `grpc_server_base::is_token_valid`
- `src/centreon_agent/agent_impl.cc`: `on_request`, `calc_and_send_config_if_needed`, `_calc_and_send_config_if_needed`, `add_command_to_agent_conf`, `agent_impl_base::force_check`, `agent_impl_base::enable_event_handler`, `all_agent_calc_and_send_config_if_needed`
- `src/conf_helper.cc`: `get_otel_commands`
- `src/centreon_agent/to_agent_connector.cc`: `to_agent_connector::start`, `to_agent_connector::on_error`
- `src/certificate_service.cc`: `certificate_service::GetCACertificate`
- Tests: `engine/tests/opentelemetry/pb_agent_to_engine_test.cc`, `agent_impl_event_handler_test.cc`, `agent_reverse_client_test.cc`, `conf_helper_test.cc`, `certificate_service_test.cc`; `tests/broker-engine/cma*.robot`

## Lifecycle

1. **Load.** At the first configuration apply, after the hosts, services and connectors exist, Engine loads the `broker_module` line. `nebmodule_init` reads the JSON path, creates the singleton, starts a one-minute timer and runs `_reload` (servers, reverse client, agent configurations). Then `otel_connector::init_all` gives every existing OpenTelemetry connector its extractor and builder. An exception during load (bad JSON, port in use) makes the module load fail.
2. **Reload.** After each Engine reload, `nebmodule_reload` re-reads the whole JSON file:
   - the gRPC server is recreated only if its own settings changed;
   - the Telegraf server is recreated or removed when its settings change;
   - the reverse client opens, keeps or closes connections to match the endpoint list;
   - every connected agent gets a recomputed configuration (services may have changed), and event-handler switches are reset.

   With `otel_server` set, a change limited to `centreon_agent` is not seen as a configuration change: new direct streams get the new settings, but connected agents keep the old `check_timeout`, `export_period` and `max_concurrent_checks`, and the reverse endpoint list is not updated until another key changes or Engine restarts.

   A bad file is logged and the previous configuration is kept, but servers recreated before the error stay recreated. The module path and the JSON path cannot change without a restart. Connectors are updated by Engine's connector applier, but changing the options of an existing connector line does not rebuild its extractor and builder: the old options stay in use until restart.
3. **Certificate renewal.** When the configured server certificate is self-signed and no CA is set, the module signs a short-lived server certificate with it (`minute_certificate_ttl`). The one-minute timer restarts the gRPC server with a new one 2 minutes before it expires.
4. **Unload.** `nebmodule_deinit` closes accepted agent streams, shuts down the gRPC server (10 s deadline), closes reverse connections, stops the statistics and minute timers, then drops the singleton. The Telegraf server is not stopped here. Tasks already queued for the main thread can still run.

**Where in the code**
- `engine/src/configuration/applier/state.cc`: `neb_load_all_modules`, `neb_reload_all_modules` calls
- `src/open_telemetry.cc`: `open_telemetry::load`, `reload`, `_reload`, `_create_otl_server`, `_minute_timer_handler`, `unload`, `_shutdown`
- `engine/src/configuration/applier/connector.cc`: `applier::connector::add_object`, `modify_object`

## Threads and locks

The module creates no thread. Its code runs in three places:

| Operation | Execution context | Synchronisation | Guarantee |
|---|---|---|---|
| Receiving metrics (`on_metric`), agent stream callbacks | gRPC threads | `open_telemetry::_protect` held for the whole extraction | Requests are extracted one at a time |
| Building results, computing agent configurations, Broker events | Engine main thread | `command_manager::enqueue` (mutex-protected queue) | Engine objects are read only here |
| Timers (minute, statistics), reverse reconnection, stream release (`OnDone`), Telegraf HTTP sessions | `g_io_context` threads (`common::pool`) | Each object's own mutex | — |
| Load, reload, unload | Engine main thread | `_protect` | Blocks `on_metric` during the whole reload, including a server shutdown |
| Writes to an agent | Caller's thread, then gRPC | `agent_impl::_protect`; one write in flight, others queued | Messages to one agent keep their order |

- **Locks.** `open_telemetry::_protect` (servers, extractors, configuration), the static `agent_impl_base::_instances_m` (agent registry, event-handler switches), one `_protect` per agent connection, plus small mutexes in `agent_service`, `to_agent_connector`, `agent_reverse_client` and `agent_stat`. Order: an agent connection's `_protect` can be held while taking `_instances_m`, never the reverse (registry users copy under the lock, then call outside it).
- **Never touch Engine objects off the main thread.** Every result and every agent configuration goes through `command_manager` ([Engine threading](README.md#threading-model)).
- **Never destroy a stream in a gRPC callback.** `OnDone` posts the release to `g_io_context`, because releasing inside the callback crashed in gRPC.

**Where in the code**
- `engine/src/command_manager.cc`: `command_manager::enqueue`, `command_manager::execute`
- `inc/com/centreon/engine/modules/opentelemetry/open_telemetry.hh`: `_protect`
- `inc/com/centreon/engine/modules/opentelemetry/centreon_agent/agent_impl.hh`: `_instances_m`, `_protect`, `_write_queue`
- `src/centreon_agent/agent_impl.cc`: `OnDone`, `_write`, `start_write`

## Ownership and lifetimes

- **Singleton.** `open_telemetry_base::_instance` holds the module. The metric handler lambda given to the servers and to every agent connection holds a strong reference to it, so the object can outlive `unload` until gRPC releases its services.
- **Requests.** A data point keeps references into the request; the request is kept alive by the shared pointer the main-thread task captures.
- **Agent connections.** Kept in the registry from the stream's start until `OnDone`. A reversed connection holds a weak reference to its connector; the token validator holds a weak reference to the server.
- **Connectors.** `otel_connector` objects live in a static map owned by Engine's connector applier. An extractor is shared by the connectors with the same command line and kept in `_extractors` until no connector uses it.
- **Engine core flags.** A host or service whose check command is an OpenTelemetry one, directly or through `forward`, is marked as a CMA host or service; Engine then leaves it out of the running-checks count and still checks its freshness while a check is marked as executing.

Hazards found while reading the code:
- `_shutdown` is annotated as requiring `_protect`, but `unload` calls it without the lock.
- A timer handler re-arms its timer outside the lock; a cancel at the wrong moment can leave it armed after unload.
- If a connector's extractor or builder fails to build, the factory logs an ERROR, the connector only logs TRACE and keeps a null builder, which `process_data_pts` dereferences.

**Where in the code**
- `engine/src/commands/otel_interface.cc`: `open_telemetry_base::_instance`
- `src/open_telemetry.cc`: `create_extractor`, `_create_otl_server` (handler lambda)
- `engine/src/commands/otel_connector.cc`: `otel_connector::init`, `_commands`
- `engine/src/host.cc`, `engine/src/service.cc`: `set_is_cma_host`, `set_is_cma_service`

## Configuration

Two places: a JSON file given on the `broker_module` line, and one connector per extractor/builder combination in the Engine configuration.

### Module file

```
broker_module=/usr/lib64/centreon-engine/libopentelemetry.so /etc/centreon-engine/otl_server.json
```

At least `otel_server` or a non-empty `centreon_agent.reverse_connections` is required. Every key is re-read on reload.

| Key | Type | Default | Effect |
|---|---|---|---|
| `otel_server` | object | none | gRPC server (OTLP, CMA, CA service); keys below |
| `centreon_agent` | object | defaults below | Settings sent to agents, reverse endpoints |
| `telegraf_conf_server` | object | none | Telegraf configuration server |
| `max_length_grpc_log` | integer | 400 | Characters of each gRPC message in TRACE logs; 0 = no limit |
| `grpc_json_log` | boolean | false | Log gRPC messages as JSON |

`otel_server` and each `centreon_agent.reverse_connections[]` entry:

| Key | Type | Default | Effect |
|---|---|---|---|
| `host`, `port` | string, integer (1024–65535) | required | Listening address, or the agent's address in reversed mode |
| `encryption` | boolean or `full`, `insecure`, `no`, `true`, `false` | no TLS | `full`, `insecure`, `true`: TLS. The only difference: with `insecure`, a reverse connection expects `ca_name` as the agent certificate's name |
| `public_cert`, `private_key` | path | server: `/etc/pki/centreon-engine/default_cma_ca.crt` and `.key` | TLS material |
| `ca_certificate`, `ca_name` | path, string | none | CA, and the name expected in the peer certificate |
| `minute_certificate_ttl` | integer (minutes) | 43200 (30 days) | Lifetime of the generated server certificate |
| `trusted_tokens` | array of strings | none | Server: JWTs accepted from agents |
| `token` | string | none | Reverse connection: JWT sent to the agent |
| `compression` | boolean | false | gRPC compression |
| `keepalive_interval` | integer (s, −1–3600) | 30 | gRPC keepalive |
| `second_max_reconnect_backoff` | integer (s, 0–600) | 60 | gRPC reconnection backoff limit |
| `max_message_length` | integer (MiB, ≥ 4) | 4 | Largest gRPC message |

`centreon_agent`:

| Key | Type | Default | Effect |
|---|---|---|---|
| `max_concurrent_checks` | integer ≥ 1 | 100 | Sent to agents |
| `export_period` | integer ≥ 2 (s) | 60 | Sent to agents |
| `check_timeout` | integer ≥ 1 (s) | 120 | Sent to agents |
| `reverse_connections` | array | empty | Agents Engine connects to |

`telegraf_conf_server`: `http_server` (`listen_address`, `port` 80–65535, `encryption`, `public_cert`, `private_key`, `keepalive_interval`) and `check_interval` (≥ 10 s, default 60), which becomes Telegraf's `[agent] interval`.

A minimal file for CMA agents in direct mode, as in `tests/broker-engine/cma.robot`. `trusted_tokens` is required: without it every agent stream is refused (`Token validation not configured`).

```json
{
  "otel_server": { "host": "0.0.0.0", "port": 4317, "trusted_tokens": ["<agent JWT>"] },
  "max_length_grpc_log": 0,
  "centreon_agent": { "export_period": 10 }
}
```

### Connectors

A connector whose line has `opentelemetry` in its executable path is a fake OpenTelemetry connector; the rest of the line is its options. Commands attached to it become `forward` commands to it.

```
define connector {
    connector_name  OTEL connector
    connector_line  opentelemetry --processor=centreon_agent --extractor=attributes --host_path=resource_metrics.resource.attributes.host.name --service_path=resource_metrics.resource.attributes.service.name
}
```

| Option | Values | Default |
|---|---|---|
| `--processor` | `centreon_agent`, `nagios_telegraf` | required |
| `--extractor` | `attributes` (only one) | required |
| `--host_path`, `--service_path` | `<anything>.<resource\|scope\|other>.attributes.<key>`: `resource` reads resource attributes, `scope` scope attributes, anything else data-point attributes | data-point attribute `host`, `service` |

Unknown options are ignored. For Telegraf, the service command line is the plugin itself (`/usr/lib/nagios/plugins/check_icmp 127.0.0.1`): Telegraf receives it from the configuration server and runs it.

**Where in the code**
- `src/otl_config.cc`: `otl_config` (file schema); `src/grpc_config.cc`: `grpc_config`; `src/centreon_agent/agent_config.cc`: `agent_config`; `src/telegraf/conf_server.cc`: `conf_server_config`
- `engine/src/configuration/applier/connector.cc`: `_otel_fake_exe`; `engine/src/configuration/applier/command.cc` (forward commands)
- `src/host_serv_extractor.cc`: `host_serv_extractor::create`; `src/otl_check_result_builder.cc`: `otl_check_result_builder::create`
- Tests: `engine/tests/opentelemetry/grpc_config_test.cc`, `host_serv_extractor_test.cc`

## Failure handling

| Failure | What happens | Recovery | Data lost |
|---|---|---|---|
| Invalid JSON file at load | Module load fails | Fix and restart | — |
| Invalid JSON file at reload | ERROR "bad configuration, new configuration not taken into account" | Previous configuration kept | — |
| Data point matches no extractor or allowed pair | Dropped, TRACE count only | None | Yes |
| No connector for the host/service at build time | Dropped, ERROR | None | Yes |
| Host or service missing in Engine | Dropped, ERROR "unknow host" / "unknow service" | None | Yes |
| No status metric in the request | Dropped, ERROR "fail to convert opentelemetry datas…" | Next request | Yes |
| Engine runs a check with no agent for it | UNKNOWN "(Execute command failed)" | Next check | — |
| Invalid or expired token (direct) | Stream refused, or closed at the next message | Agent reconnects | Results in flight |
| Stream read or write error | Stream closed; reversed: reconnect after 10 s | Direct: the agent reconnects | Unsent writes |
| Main loop stalled | `command_manager` queue and agent write queues grow without limit | None | Memory |
| Exception in a main-thread task | Lost in the discarded `packaged_task` future | None | That request |
| Exception in a `g_io_context` handler | Ends that pool thread (CRITICAL "catch in io_context run") | None | — |
| Connector line invalid | ERROR from the factory; the connector has no builder | Fix the line and restart | All its results |

The OTLP `Export` call always answers `OK`, so a sender never learns that its data was dropped. There is no retry, staleness check or timeout in the module: a check that receives no data is handled only by Engine's own freshness logic, if configured.

**Where in the code**
- `src/open_telemetry.cc`: `reload`, `on_metric`
- `src/otl_check_result_builder.cc`: `process_data_pts`
- `src/centreon_agent/agent_impl.cc`: `OnReadDone`, `OnWriteDone`, `on_error`
- `common/src/pool.cc` (io_context threads)

## Invariants

**INV-001: Engine objects are touched only on the main thread.**
- Guarantee: results and agent configurations are built from a `command_manager` task.
- Enforcement: by construction in `on_metric` and `calc_and_send_config_if_needed`; no test checks the thread.

**INV-002: one result per host/service per request, from one timestamp.**
- Guarantee: the status is the latest sample; perfdata come from that same timestamp.
- Enforcement: builders; `agent_check_result_builder_test.cc`, `otl_converter_test.cc`.

**INV-003: only allowed host/service pairs produce results.**
- Guarantee: a pair is accepted only if a host or service using the connector registered it.
- Enforcement: `host_serv_extractor::is_allowed`; `host_serv_extractor_test.cc`.

**INV-004: an agent configuration is sent only when it changed.**
- Guarantee: identical configurations are not re-sent; event-handler switches update the last sent copy.
- Enforcement: `MessageDifferencer::Equals` in `_calc_and_send_config_if_needed`; `agent_impl_event_handler_test.cc`.

**INV-005: messages to one agent are written in order, one at a time.**
- Enforcement: `_write_queue` and `_write_pending` under `agent_impl::_protect`.

**INV-006: a stream is never destroyed inside a gRPC callback.**
- Enforcement: `OnDone` posts the release to `g_io_context` (comment in `agent_impl.cc`).

## Troubleshooting

The module logs with the `otl` logger (`log_level_otl` in `centengine.cfg`); configuration parsing errors use `config_logger`. TRACE shows every received request (`receive:`) and every agent message, cut to `max_length_grpc_log`.

**Secrets in the logs.** TRACE logs each plugin command line sent to an agent before encryption, with macros resolved. INFO logs the whole configuration sent to an agent, including the base64 key and salt when credentials are encrypted, and INFO also reaches Broker's event log. Where credentials are encrypted, set `log_level_otl` to `warning` or higher.

| Symptom | Check | Likely cause |
|---|---|---|
| Service never updated | `otl` at TRACE: `unknown data_points` | Host/service attributes do not match the connector's `--host_path`/`--service_path`, or the service does not use the connector |
| Same, with ERROR `no opentelemetry connector found` | Connector of the service's command | Command not attached to the OpenTelemetry connector |
| ERROR `fail to convert opentelemetry datas` | Sent metrics | No `status` (CMA) or `*_state` (Telegraf) metric |
| Agent gets no checks | ERROR `unknown host for agent` or `No command found for agent` | Agent's host name differs from Engine's, or no service of the host uses an OpenTelemetry command |
| Agent refused | ERROR `UNAUTHENTICATED …` | Token missing, expired or not in `trusted_tokens` |
| Service UNKNOWN "(Execute command failed)" | ERROR `fail to force check` | Engine scheduled the check but no connected agent checks the service |
| WARN `NON TLS CONNECTION ARE ALLOWED FOR Agents` | `otel_server.encryption` | Server without TLS |
| Agent configuration not updated after reload | DEBUG `No need to update conf` | Nothing changed for that agent |

Statistics: `agent_stat` sends Broker the number of connected agents by version, mode and OS every minute when it changed, and each agent's host information at `init` and every five minutes. The module counts nothing else (no dropped-metric or queue counters).

**Where in the code**
- `common/log_v2/log_v2.cc` (`otl` logger)
- `inc/com/centreon/engine/modules/opentelemetry/otl_fmt.hh`: `otl_formatter`
- `src/centreon_agent/agent_stat.cc`

## Extending the module

- **A new builder.** Derive from `otl_check_result_builder`, implement `build_result_from_metrics` (status from the latest sample, perfdata of the same timestamp: INV-002), add its name to `otl_check_result_builder::create`, and test it like `agent_check_result_builder_test.cc`.
- **A new extractor.** Derive from `host_serv_extractor`, add it to `host_serv_extractor::create`, keep the `is_allowed` check (INV-003), and test it like `host_serv_extractor_test.cc`.
- **A JSON setting.** Add it to the schema and the parser of its object (`otl_config`, `grpc_config`, `agent_config` or `conf_server_config`), to its `operator==` so a reload sees the change, to the table above, and to `grpc_config_test.cc` or a Robot test.
- **A field sent to agents.** It is a CMA contract change: `agent/proto/agent.proto`, `_calc_and_send_config_if_needed`, and the agent in the same pull request ([CMA conventions](../../conventions/cma.md)).
- **Anything that reads Engine objects** goes in a `command_manager` task (INV-001).

Tests: `ut_engine` (`engine/tests/opentelemetry/`), Robot `tests/broker-engine/opentelemetry.robot` (Telegraf) and `cma*.robot` (CMA). Rules: [testing](../../testing.md).

## Source navigation

| Responsibility | Source file | Class or function |
|---|---|---|
| NEB entry points | `engine/modules/opentelemetry/src/main.cc` | `nebmodule_init`, `nebmodule_reload`, `nebmodule_deinit` |
| Module singleton, metric intake | `src/open_telemetry.cc` | `open_telemetry::load`, `_reload`, `on_metric` |
| Engine-side interface | `engine/inc/com/centreon/engine/commands/otel_interface.hh` | `open_telemetry_base` |
| Fake connector | `engine/src/commands/otel_connector.cc` | `otel_connector::run`, `process_data_pts` |
| Module file | `src/otl_config.cc`, `src/grpc_config.cc` | `otl_config`, `grpc_config` |
| gRPC server | `src/otl_server.cc` | `otl_server::load`, `metric_service::Export` |
| Data points | `inc/.../otl_data_point.hh`, `src/otl_data_point.cc` | `otl_data_point` |
| Host/service extraction | `src/host_serv_extractor.cc` | `host_serv_attributes_extractor` |
| Result building | `src/otl_check_result_builder.cc`, `src/telegraf/nagios_check_result_builder.cc`, `src/centreon_agent/agent_check_result_builder.cc` | `process_data_pts`, `build_result_from_metrics` |
| CMA streams | `src/centreon_agent/agent_service.cc`, `agent_impl.cc` | `agent_service::Export`, `agent_impl` |
| CMA configuration | `src/centreon_agent/agent_impl.cc`, `src/conf_helper.cc` | `_calc_and_send_config_if_needed`, `get_otel_commands` |
| Reversed mode | `src/centreon_agent/agent_reverse_client.cc`, `to_agent_connector.cc` | `agent_reverse_client::update`, `to_agent_connector` |
| CA bootstrap | `src/certificate_service.cc` | `certificate_service::GetCACertificate` |
| Telegraf | `src/telegraf/conf_server.cc` | `conf_server` |
| Agent statistics | `src/centreon_agent/agent_stat.cc` | `agent_stat` |
