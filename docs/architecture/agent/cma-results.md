# From measurement to Engine

[CMA at a glance](README.md) · [From startup to shutdown](cma-startup.md) · [The life of a check](cma-checks.md) · [Scheduler, threads, lifetimes and failures](cma-internals.md) · [Reference](agent-doc.md)

**In short.** Each completed check becomes a small set of OpenTelemetry (OTLP) metrics: a `status` gauge carrying the state, plus one gauge per performance value. The agent collects them in a batch and sends the batch to Engine on the gRPC stream, every export period or earlier when needed. Engine turns the metrics back into a classic check result: status, output, performance data, SOFT or HARD.

## How a result becomes OTLP

One check result becomes one OTLP *resource*, identified by two attributes: `host.name` (the agent's `host`) and `service.name` (the service description; empty for the host check). Inside it:

```mermaid
flowchart LR
    R["Check result<br/>status, output, perfdata,<br/>SOFT or HARD, attempt"] --> RES["Resource<br/>host.name, service.name"]
    RES --> ST["Gauge status<br/>value 0 to 3<br/>description = output, without perfdata"]
    ST --> EX["Exemplars<br/>status_confirmed, current_attempt"]
    RES --> PD["One gauge per perfdata<br/>name, unit, value"]
    PD --> TY["Attribute: counter, derive,<br/>absolute, auto or gauge"]
    PD --> TH["Exemplars: warn_*, crit_*, min, max"]
```

| OTLP element | Meaning |
|---|---|
| `status` gauge | 0 OK, 1 WARNING, 2 CRITICAL, 3 UNKNOWN. Its description is the check output: status line and long output, without performance data, cut at the first remaining `\|`. |
| `status_confirmed` exemplar | 1 when the state is HARD, 0 when SOFT |
| `current_attempt` exemplar | The attempt number |
| Performance gauge | One per perfdata label: name, unit, value as a double, and one attribute giving the perfdata type |
| Threshold exemplars | `warn_gt`/`warn_ge`, `warn_lt`/`warn_le`, `crit_gt`/`crit_ge`, `crit_lt`/`crit_le`, `min`, `max`; inclusive `@` ranges use `ge`/`le`. Only set values are sent. Today the choice between `warn_lt` and `warn_le` follows the **critical** range's mode, a [known deviation](../../conventions/cma.md#known-deviations--do-not-copy). |
| Timestamps | `start_time_unix_nano` is when the run started, `time_unix_nano` when the result was stored |

Every text (output, perfdata names and units) is made valid UTF-8 first: protobuf would reject the whole batch for one invalid string. Engine asks for this encoding with `use_exemplar = true` in the configuration; the other encoding is an empty stub.

**Where in the code**
- `agent/src/scheduler.cc`: `scheduler::_store_result_in_metrics_and_exemplars`, `scheduler::_add_metric_to_scope`, `scheduler::_get_scope_metrics`
- `common/inc/com/centreon/common/utf8.hh`: `ensure_utf8`
- Rules: [OTLP encoding conventions](../../conventions/cma.md#otlp-encoding)

## Batching and sending

Results accumulate in one batch. The batch leaves:

- **On the export timer**, every `export_period` seconds (from Engine's configuration), on fixed time points so that delays do not accumulate. An empty batch is not sent.
- **Before adding a second result of the same service**: a batch holds at most one result per service, so the batch is sent first.
- **When the batch looks too big**: once a batch holds more than 10 resources, the agent estimates the average resource size once and reuses it; when the estimate passes 2 MiB, the batch is sent right after the new result. This is an estimate, not a guarantee (the default gRPC message limit is 4 MiB, `max_message_length`).

```mermaid
sequenceDiagram
    participant C as Check
    participant S as Scheduler
    participant R as Stream
    participant E as Engine
    C->>S: result
    alt same service already in batch
        S->>R: send current batch
    end
    S->>S: add result to batch
    alt estimated size over 2 MiB
        S->>R: send batch
    end
    Note over S: export timer fires
    S->>R: send batch if not empty
    R->>E: otel_request, one write at a time
```

The stream sends one message at a time; the next waits in a queue until the previous write completes, so a large batch delays the following ones.

**What can be lost.**
- A new configuration from Engine does **not** discard the current batch: results already stored still leave. Only results of checks that complete after the change are ignored.
- **Direct mode**: for 10 s after a stream error there is no stream, and a batch sent then is dropped. Messages queued on a stream that dies are lost with it.
- **Reversed mode**: when the stream ends, its scheduler stops: no new run starts, runs in progress finish but their results cannot reach the closed stream, and nothing is produced until Engine reconnects.

**Where in the code**
- `agent/src/scheduler.cc`: `scheduler::_start_send_timer`, `scheduler::_send_timer_handler`
- `agent/src/bireactor.cc`: `bireactor::write`, `bireactor::start_write`, `bireactor::OnWriteDone`
- `agent/src/streaming_client.cc`: `streaming_client::_send`, `streaming_client::on_error`
- `agent/test/scheduler_test.cc`: export and flush cases

## What Engine does with it

Engine receives the batch in its OpenTelemetry module and rebuilds one check result per service from the data points:

- The **latest** `status` data point gives the return code; its description gives the output; `status_confirmed` makes the result HARD or SOFT; `current_attempt` sets the attempt.
- Performance data is rebuilt from the other gauges whose data point has **the same timestamp** as that status, with thresholds and bounds taken from the exemplars.
- The run start and end times come from the two timestamps.

```mermaid
sequenceDiagram
    participant A as centagent
    participant O as Engine OTLP module
    participant B as Result builder
    participant E as Engine check result
    A->>O: otel_request
    O->>B: data points of one service
    B->>B: latest status sample
    B->>B: perfdata with the same timestamp
    B->>E: return code, output with perfdata, SOFT or HARD, attempt
```

**Where in the code**
- `engine/modules/opentelemetry/src/centreon_agent/agent_check_result_builder.cc`: `agent_check_result_builder::build_result_from_metrics`
- `engine/modules/opentelemetry/src/centreon_agent/`: agent service and reactors on the Engine side
- `engine/tests/opentelemetry/agent_check_result_builder_test.cc`

## Protocol messages

Both directions use one gRPC stream carrying two envelope messages defined in `agent.proto`. Agents and pollers can run different versions, so the contract only grows by addition.

| Direction | Message | Meaning |
|---|---|---|
| Agent → Engine | `MessageFromAgent.init` | Identity and capabilities, sent first on every stream: host, host template, version, OS, architecture, IP addresses, machine id, `encryption_ready`, `event_handler_managed` |
| Agent → Engine | `MessageFromAgent.otel_request` | A batch of results, as an OTLP `ExportMetricsServiceRequest` |
| Engine → Agent | `MessageToAgent.config` | The full configuration snapshot |
| Engine → Agent | `MessageToAgent.force_check` | Run one waiting check now |
| Engine → Agent | `MessageToAgent.enable_event_handler` | Allow or forbid event handlers, globally or for one host or service, until the next configuration |
| Engine → Agent | `MessageToAgent.otel_response` | Defined; the agent ignores it |

A separate unary call, `CACertificateService.GetCACertificate`, serves the [CA bootstrap](cma-startup.md#trust-and-security).

**Where in the code**
- `agent/proto/agent.proto`
- `agent/src/scheduler.cc`: `scheduler::on_engine_request`
- Rules: [protocol conventions](../../conventions/cma.md#agent-messages)
