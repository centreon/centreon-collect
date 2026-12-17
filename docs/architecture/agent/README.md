# Centreon Monitoring Agent architecture

The Centreon Monitoring Agent (CMA) runs as `centagent` on a monitored Linux or Windows host. Engine sends a list of checks from the poller. CMA decides when to run each one, computes its state and sends OpenTelemetry Protocol (OTLP) metrics back over the same bidirectional gRPC stream.

## Find the right code

| Task | Start here | Check against |
|---|---|---|
| Follow one check from configuration to export | [Trace the health check](cma-checks.md) | [Health unit tests](../../../agent/test/check_health_test.cc) |
| Add a native check or an argument | [Implementation steps and build commands](cma-checks.md#add-a-native-check) | [Native check conventions](../../conventions/cma.md#native-checks) |
| Explain a delayed, missing or repeated result | [Scheduling](#scheduler), [timeouts and reloads](cma-checks.md#which-result-counts), [batching](#otlp-export-contract) | [Scheduler tests](../../../agent/test/scheduler_test.cc) |
| Trace a connection or change a local key | [Transport](#transport), [startup and settings](cma-startup.md) | [Direct and reversed cases](../../../tests/broker-engine/cma.robot), [token and TLS cases](../../../tests/broker-engine/cma2.robot) |
| Change a message or metric | [Protocol](#protocol-contract-agentproto), [OTLP](#otlp-export-contract), [owner agreement](#changes-that-need-the-owners-agreement-first) | [Contract tests](../../testing.md#what-a-change-ships-with) |

**Developers** can check ownership and rules in the [scope table](#scope), [global conventions](../../conventions/global.md), [CMA conventions](../../conventions/cma.md) and [CMA test requirements](../../testing.md#centreon-monitoring-agent). Review criteria live in the [repository architecture](../../../ARCHITECTURE.md#review-criteria).

**Coding agents** follow the [repository instructions](../../../AGENTS.md) and [agent directory instructions](../../../agent/AGENTS.md). Use the task links above to select implementation details. Retrospective `docs/adr/cma/` drafts, where present, are [Proposed](../../adr/README.md#lifecycle) background only.

## Deployment and data flow

```mermaid
flowchart LR
    E["Poller · Engine"]
    subgraph Host["Monitored host"]
        L["Linux JSON or Windows registry"] -->|startup| A["centagent"]
        A -->|native check| O["Local OS APIs"]
        A -->|spawn via common/process| P["Plugin process"]
        P -->|exit code and stdout| A
    end
    E -->|gRPC · configuration and controls| A
    A -->|gRPC · identity and OTLP results| E
```

Native checks execute inside `centagent`. An external plugin runs as a child process. The process, crypto and gRPC helpers in [`common/`](../../../common/) are linked libraries. The arrows across the host boundary show **messages**. Either side can open the connection.

## Transport

`reversed_grpc_streaming` selects the caller. `endpoint` is the poller address in standard mode and the local listening address in reversed mode.

```mermaid
sequenceDiagram
    participant A as CMA
    participant E as Engine
    alt Standard (direct, default)
        A->>E: Open AgentService.Export
    else Reversed
        E->>A: Open ReversedAgentService.Import
    end
    A->>E: init (AgentInfo)
    E->>A: config (AgentConfiguration)
    A->>E: otel_request (OTLP batch)
```

In [standard mode](../../../agent/src/streaming_client.cc), `streaming_client::_start` creates the scheduler before the client reactor and keeps it across reconnects. In [reversed mode](../../../agent/src/streaming_server.cc), `streaming_server::Import` validates the token before accepting a stream. Each accepted stream replaces its predecessor and gets a new scheduler.

Both paths call [`scheduler::load`](../../../agent/inc/com/centreon/agent/scheduler.hh) with an empty configuration, a metric sender and a check builder. A fresh scheduler waits for the first snapshot. See [stream lifetime](cma-startup.md#stream-lifetime) for backoff, JWT expiry and writes during disconnects.

## Threading model

One thread runs `g_io_context->run()` for ordinary scheduling, checks, timers and signals. Blocking it delays every check and export. [Tests](../../../agent/test/test_main.cc) run the loop on a dedicated thread.

- [`bireactor::OnReadDone`](../../../agent/src/bireactor.cc) rearms the read and calls `on_incomming_request` (spelling in source). Both transports post `scheduler::on_engine_request` to Asio. `OnDone` posts reactor release to avoid destroying a channel on its callback thread.
- In reversed mode, `Import` creates the reactor and scheduler and sets up JWT expiry on a gRPC thread. [`scheduler::_start`](../../../agent/src/scheduler.cc) posts the first `update` to Asio. A callback error can stop the scheduler under `_protect` on the gRPC thread. These are [existing exceptions](../../conventions/cma.md#known-deviations--do-not-copy).
- [Storage](../../../agent/src/drive_size.cc) and [Windows file checks](../../../agent/native_windows/src/check_files.cc) use workers that post results back. The [Event Log callback](../../../agent/native_windows/src/event_log/container.cc) protects its container with a mutex. Plugin completion arrives through Asio.

## Protocol contract (`agent.proto`)

[`agent.proto`](../../../agent/proto/agent.proto) defines two proto3 envelopes in `com.centreon.agent`. Each carries one message. Agents and pollers can run different versions.

| Direction | Field | Meaning |
|---|---|---|
| CMA → Engine | `MessageFromAgent.init` | Identity and capabilities, including `encryption_ready` and `event_handler_managed` |
| Engine → CMA | `MessageToAgent.config` | Full in-memory snapshot of services, timeperiods, limits, handler settings and, when negotiated, key and salt |
| Engine → CMA | `force_check`, `enable_event_handler` | Run a waiting check by ID or override handler permission until the next snapshot |
| CMA → Engine | `MessageFromAgent.otel_request` | An `ExportMetricsServiceRequest` inside the stream |
| Engine → CMA | `otel_response` | Defined in the schema. The scheduler takes no action on it. |

The separate unary `CACertificateService.GetCACertificate` belongs to [CA bootstrap](cma-startup.md#security-model). Follow the [additive contract rules](../../conventions/cma.md#protocol-and-otlp) for both connection modes and both peers.

## Scheduler

[`scheduler::update`](../../../agent/src/scheduler.cc) clears both waiting queues, resets the active count and handler permissions, and builds new checks with shared statistics. A replacement snapshot restarts the schedule. Old runs may finish, but the scheduler discards completions from an older snapshot.

- **Defaults.** Zero `Service.check_interval`, `retry_interval` and `max_attempts` become 300 s, 60 s and 3 attempts. An empty `service_description` denotes the host check. When `utc_offset` is present on that check, `check_host_timezone` compares the offset and DST flag with the host. Both `utc_offset` and `dst_active` are optional.
- **Timing.** First starts are spread from one second after configuration. The [worked example](agent-doc.md#scheduler) shows grouping, slot collisions and absolute scheduling. [Timeperiod helpers](../../../common/inc/com/centreon/common/check_timeperiod.hh) allow empty or unknown period names. Outside an active window, CMA defers to the next opening, or by 366 days if none is found within that horizon.
- **Dispatch.** `_start_waiting_check` takes queued event handlers first, then due checks while below `max_concurrent_checks`. `force_check` starts a matching waiting check directly, bypassing the ordinary timeperiod and capacity checks. It cannot restart an already running check. See [known deviations](../../conventions/cma.md#known-deviations--do-not-copy).
- **Completion.** The check computes the attempt and marks the state SOFT (retry) or HARD (confirmed). The scheduler stores the current result and requeues the check on its retry or normal cadence. [Trace the callbacks and event handlers](cma-checks.md#which-result-counts).

## Checks

[`default_check_builder`](../../../agent/src/scheduler.cc) decrypts an `encrypt::` command when a key is available, then tries to parse the command as JSON. Monitoring Connectors supply JSON such as `{"check":"health","args":{}}`. The builder handles `args.timeout` centrally.

| Input | Execution path |
|---|---|
| `health` or `cpu_percentage` | Native code on both platforms. [Health](../../../agent/src/check_health.cc) reads check statistics. [CPU](../../../agent/src/native_check_cpu_base.cc) compares two OS snapshots. |
| `uptime`, `storage`, `memory`, `service`, `network`, `counter`, `tasksched`, `files`, `eventlog_nscp`, `process_nscp` | Registered under `_WIN32` only. See [implementation notes and filters](agent-doc.md#native-checks). |
| `custom` | [`check_custom`](../../../agent/src/check_exec.cc) resolves `args.name` and `ARGn` against local definitions, then uses the plugin path. |
| Command that fails JSON parsing | `check_exec` launches a process, parses stdout into short and long output and performance data, and reports the exit code. |
| Decryption failure, unknown JSON check, invalid arguments or malformed plugin command | `check_dummy` reports a CRITICAL configuration error asynchronously. |

## OTLP export contract

[`scheduler::_store_result_in_metrics_and_exemplars`](../../../agent/src/scheduler.cc) encodes the result consumed at the [Engine boundary](../../../engine/modules/opentelemetry/src/centreon_agent/agent_check_result_builder.cc). Engine requests `use_exemplar = true`. The false branch is an empty stub.

| OTLP field | CMA meaning |
|---|---|
| `ResourceMetrics` | One result per service per request. Attributes `host.name` and `service.name` identify it. A host check has an empty service name. |
| `status` gauge | Integer 0 OK, 1 WARNING, 2 CRITICAL or 3 UNKNOWN. The description uses the first output up to the first pipe. Exemplars `status_confirmed` and `current_attempt` carry confirmation and attempt. |
| Performance gauges | Each perfdata label names a gauge with a unit, a double value and one type key among `counter`, `derive`, `absolute`, `auto` and `gauge`. Description, labels and units pass through `common::ensure_utf8`. |
| Bounds | Exemplars `crit_gt`/`crit_ge`, `crit_lt`/`crit_le`, `warn_gt`/`warn_ge`, `warn_lt`/`warn_le`, `min` and `max`. Inclusive `@` ranges use `ge`/`le`. See the [low warning exception](../../conventions/cma.md#known-deviations--do-not-copy). |
| Point timestamps | `start_time_unix_nano` is the run start. `time_unix_nano` is the result time. |

The send timer advances by `export_period` on absolute time points and skips empty batches. A repeated service description flushes the batch **before** insertion. A size estimate above 2 MiB flushes it **after** insertion, below the 4 MiB minimum configured by the Linux schema. The scheduler first estimates average size once a batch exceeds ten resources and reuses that average. This heuristic cannot guarantee a maximum message size.

## Local configuration

[Linux startup](../../../agent/src/main.cc) reads a JSON file. [Windows startup](../../../agent/src/main_win.cc) reads the registry for the selected service. Both load settings once. Edits to the file named by `custom_check_file` refresh command definitions for the next snapshot. See [settings and installer paths](cma-startup.md#local-configuration) and [logging](cma-startup.md#logging).

## Security model

CMA starts plugins locally without a shell. Engine supplies a command line or names a command from the local custom file. The trust boundary includes TLS, token checks, fingerprint-based CA bootstrap, the one-hour plain-text stop, encrypted commands and credential cleanup. See [startup and trust handling](cma-startup.md#security-model) and [security conventions](../../conventions/cma.md#security).

## Scope

| Zone | Paths and applicable guidance |
|---|---|
| Agent | [Portable sources](../../../agent/src/), [headers](../../../agent/inc/com/centreon/agent/), [Linux](../../../agent/native_linux/) and [Windows](../../../agent/native_windows/). Use the surrounding CMA code as the reference for new patterns. |
| Contracts | `agent/proto/agent.proto`, OTLP encoding and the Engine bridge [sources](../../../engine/modules/opentelemetry/src/centreon_agent/) and [headers](../../../engine/modules/opentelemetry/inc/com/centreon/engine/modules/opentelemetry/centreon_agent/). The [Engine scope](../engine/README.md#scope) assigns this bridge to CMA. Contract changes cover both peers together. |
| Engine configuration | [`common/engine_conf/timeperiod.proto`](../../../common/engine_conf/timeperiod.proto) is an Engine-owned input. [Engine conventions](../../conventions/engine.md) apply under `common/engine_conf/`. |
| Shared libraries | The rest of `common/`, including gRPC, process, crypto, perfdata and timeperiod helpers, and `clib/` follow global conventions. See [consumer tests and dependencies](../../../ARCHITECTURE.md#cross-component-rules). |
| Installation and tests | [Local configuration](cma-startup.md#local-configuration) lists installer and packaging paths. [CMA testing](../../testing.md#centreon-monitoring-agent) covers `agent/test/`, `tests/broker-engine/cma*.robot` and [`Agent.py`](../../../tests/resources/Agent.py). |

## Layout and build

[`agent/CMakeLists.txt`](../../../agent/CMakeLists.txt) builds `centagent_lib` and the platform executable. The portable core stays C++17-compatible. Windows builds with C++20. Linux links `libgcc` and `libstdc++` statically. CMA uses shared libraries and generated contracts without including Engine or Broker sources.

`SRC_COMMON` includes the selected platform's `agent_info.cc` and `check_cpu.cc`. `SRC_LINUX` adds `config.cc`. `SRC_WINDOWS` adds `config_win.cc`, filters and Windows checks. Both builds generate agent and OTLP sources under `agent/src/`, including `SRC_PB_OTEL`. Linux also orders the build after `pb_open_telemetry_lib`. Template implementations such as `native_check_base.cc`, `native_check_cpu_base.cc` and `filter_rules.cc` are included by their instantiating sources. See [build and test commands](cma-checks.md#verify-the-change).

## Changes that need the owner's agreement first

Ask before writing code for any of the following changes.

- `agent.proto`, the OTLP encoding, the scheduler algorithm or `calcul_status_confirmation`
- A new thread, a new `vcpkg.json` dependency, a new link library or a dynamic runtime dependency on Linux
- Anything in the [security model](#security-model), with review by `@centreon/owners-security`
- A change under `common/`, including Engine-owned configuration
