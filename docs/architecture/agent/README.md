# Centreon Monitoring Agent architecture

**In short.** The Centreon Monitoring Agent (CMA) runs as `centagent` on a monitored Linux or Windows host. Engine, on the poller, tells it which checks to run. The agent runs them on the host, on its own schedule, and sends the results back to Engine as OpenTelemetry (OTLP) metrics over one bidirectional gRPC stream.

## Table of contents

| Page | Sections |
|---|---|
| CMA at a glance (this page) | [What CMA does](#what-cma-does) · [How monitoring works, end to end](#how-monitoring-works-end-to-end) · [Inside the agent](#inside-the-agent) · [Known limits](#known-limits) · [Where to look](#where-to-look) · [Scope](#scope) · [Changes that need the owner's agreement first](#changes-that-need-the-owners-agreement-first) |
| [From startup to shutdown](cma-startup.md) | [Local configuration](cma-startup.md#local-configuration) · [Trust and security](cma-startup.md#trust-and-security) · [Connecting to Engine](cma-startup.md#connecting-to-engine) · [Connection loss and shutdown](cma-startup.md#connection-loss-and-shutdown) · [Logging](cma-startup.md#logging) · [Troubleshooting](cma-startup.md#troubleshooting) |
| [The life of a check](cma-checks.md) | [Receiving a configuration](cma-checks.md#receiving-a-configuration) · [Choosing the implementation](cma-checks.md#choosing-the-implementation) · [Scheduling](cma-checks.md#scheduling) · [Running and completing](cma-checks.md#running-and-completing) · [SOFT and HARD states](cma-checks.md#soft-and-hard-states) · [Event handlers](cma-checks.md#event-handlers) |
| [From measurement to Engine](cma-results.md) | [How a result becomes OTLP](cma-results.md#how-a-result-becomes-otlp) · [Batching and sending](cma-results.md#batching-and-sending) · [What Engine does with it](cma-results.md#what-engine-does-with-it) · [Protocol messages](cma-results.md#protocol-messages) |
| [Scheduler, threads, lifetimes and failures](cma-internals.md) | [Threads and the event loop](cma-internals.md#threads-and-the-event-loop) · [The scheduler](cma-internals.md#the-scheduler) · [Object lifetimes](cma-internals.md#object-lifetimes) · [Timeouts and failure handling](cma-internals.md#timeouts-and-failure-handling) · [Known deviations](cma-internals.md#known-deviations) |
| [Reference](agent-doc.md) | [Configuration](agent-doc.md#configuration) · [Native checks](agent-doc.md#native-checks) · [Source layout and build](agent-doc.md#source-layout-and-build) · [Extending the agent](agent-doc.md#extending-the-agent) · [Testing a change](agent-doc.md#testing-a-change) |

## What CMA does

The agent replaces remote polling: instead of Engine running a plugin that reaches the host, the agent runs the check locally and reports. It owns **when** a check runs (scheduling, retries, SOFT and HARD states, timeperiods) and **how** it runs (native code or a plugin process). Engine owns **what** to run: the services, intervals, commands and limits all come from Engine's configuration. Engine then treats the results like any other check result.

```mermaid
flowchart LR
    subgraph Poller["Poller"]
        E["Engine"]
    end
    subgraph Host["Monitored host"]
        A["centagent"]
        L["Local settings<br/>Linux JSON, Windows registry"] -->|startup| A
        A -->|"native check"| O["OS APIs"]
        A -->|"start"| P["Plugin process"]
        P -->|"exit code, output"| A
    end
    E <-->|"gRPC stream<br/>configuration in, results out"| A
```

Either side can open the connection: the agent connects to Engine (direct mode, the default) or Engine connects to the agent (reversed mode). The messages are the same.

## How monitoring works, end to end

```mermaid
sequenceDiagram
    participant A as centagent
    participant E as Engine
    A->>E: connect (or Engine connects, reversed mode)
    A->>E: init: who I am, what I support
    E->>A: config: services, timeperiods, limits
    loop for each service, at its interval
        Note over A: run the check, native or plugin
        Note over A: SOFT or HARD, store the result
    end
    loop every export period
        A->>E: batch of results (OTLP)
    end
    Note over E: rebuild one check result per service
```

1. **Startup**: local settings, logging, TLS, then the connection. [More](cma-startup.md)
2. **Configuration**: Engine sends a full snapshot; the agent builds one check per service and spreads their first runs. [More](cma-checks.md#receiving-a-configuration)
3. **Checks**: each runs when due, within the concurrency limit and its timeperiod; a timeout ends it as UNKNOWN. [More](cma-checks.md#scheduling)
4. **Results**: each result becomes OTLP metrics, batched and sent; Engine rebuilds status, output and performance data. [More](cma-results.md)

## Inside the agent

```mermaid
flowchart TB
    T["Transport<br/>gRPC stream, direct or reversed"] -->|"config, force check"| S["Scheduler<br/>queue, timers, limits"]
    S -->|"build and start"| C["Checks"]
    C --> N["Native checks<br/>in process"]
    C --> X["Plugins<br/>child processes"]
    N & X -->|"result"| S
    S -->|"OTLP batch"| T
```

| Component | Responsibility |
|---|---|
| Transport | Opens or accepts the stream, sends identity, queues writes, hands incoming messages to the scheduler. [Startup and connection](cma-startup.md#connecting-to-engine) |
| Scheduler | Holds the current configuration, decides when each check starts, stores results, sends batches. [Scheduling](cma-checks.md#scheduling), [inside the scheduler](cma-internals.md#the-scheduler) |
| Checks | One object per service: runs it, enforces its timeout, computes SOFT or HARD. [Running and completing](cma-checks.md#running-and-completing) |
| Native checks | Measure with OS APIs: `health` and `cpu_percentage` everywhere, ten more on Windows. [Catalogue](agent-doc.md#native-checks) |
| Shared libraries | gRPC, TLS, processes, encryption, perfdata and timeperiods come from `common/`. |

Everything runs on one event-loop thread; gRPC and a few workers hand their work over to it. [Threads and lifetimes](cma-internals.md)

**Where in the code**
- Transport: `agent/src/streaming_client.cc` (direct), `agent/src/streaming_server.cc` (reversed), `agent/src/bireactor.cc`
- Scheduler: `agent/src/scheduler.cc`; checks: `agent/src/check.cc`, `agent/src/check_exec.cc`
- Native checks: `agent/src/`, `agent/native_linux/src/`, `agent/native_windows/src/`
- Contract: `agent/proto/agent.proto`; entry points: `agent/src/main.cc`, `agent/src/main_win.cc`

## Known limits

- **One event-loop thread.** A blocking call delays every check and export; slow OS calls must go to a worker thread.
- **Settings need a restart.** Only `custom_check_file` is reloaded live, and new definitions apply after Engine's next configuration.
- **Results can be lost on disconnection.** Direct mode: batches sent in the 10 s before reconnecting are dropped. Reversed mode: no new check starts until Engine reconnects, and results of runs still in progress are dropped.
- **Reversed mode needs a token.** Without a JWT `token` setting, a reversed agent refuses every connection.
- **Stopped schedulers stay in memory.** Their waiting checks hold them; in reversed mode one remains per replaced stream.
- **Batch size is estimated.** Batches are sent early above about 2 MiB, but the estimate does not guarantee staying under `max_message_length`.
- **Linux has two native checks.** Other measurements on Linux use plugins.
- **`force_check` cannot force a running check**, and bypasses the concurrency limit and timeperiods.
- **Plain text stops after one hour**, by design.

## Where to look

| Question | Page |
|---|---|
| Why does the host not appear, or why did it disconnect? | [From startup to shutdown](cma-startup.md) |
| Why is a check late, missing, or SOFT instead of HARD? | [The life of a check](cma-checks.md) |
| What exactly does Engine receive, and when? | [From measurement to Engine](cma-results.md) |
| How the scheduler works, which thread runs what, who owns what, what happens on failure? | [Scheduler, threads, lifetimes and failures](cma-internals.md) |
| Which settings and native checks exist? How do I add a check or test a change? | [Reference](agent-doc.md) |
| What are the coding rules? | [CMA conventions](../../conventions/cma.md), [global conventions](../../conventions/global.md), [CMA tests](../../testing.md#centreon-monitoring-agent), [review criteria](../../../ARCHITECTURE.md#review-criteria) |

## Scope

| Zone | Paths and applicable guidance |
|---|---|
| Agent | [Portable sources](../../../agent/src/), [headers](../../../agent/inc/com/centreon/agent/), [Linux](../../../agent/native_linux/) and [Windows](../../../agent/native_windows/). Use the surrounding CMA code as the reference for new patterns. |
| Contracts | `agent/proto/agent.proto`, OTLP encoding and the Engine bridge [sources](../../../engine/modules/opentelemetry/src/centreon_agent/) and [headers](../../../engine/modules/opentelemetry/inc/com/centreon/engine/modules/opentelemetry/centreon_agent/). The [Engine scope](../engine/README.md#scope) assigns this bridge to CMA. Contract changes cover both peers together. |
| Engine configuration | [`common/engine_conf/timeperiod.proto`](../../../common/engine_conf/timeperiod.proto) is an Engine-owned input. [Engine conventions](../../conventions/engine.md) apply under `common/engine_conf/`. |
| Shared libraries | The rest of `common/`, including gRPC, process, crypto, perfdata and timeperiod helpers, and `clib/` follow global conventions. See [consumer tests and dependencies](../../../ARCHITECTURE.md#cross-component-rules). |
| Installation and tests | [Local configuration](cma-startup.md#local-configuration) lists installer and packaging paths. [CMA testing](../../testing.md#centreon-monitoring-agent) covers `agent/test/`, `tests/broker-engine/cma*.robot` and [`Agent.py`](../../../tests/resources/Agent.py). |

## Changes that need the owner's agreement first

Ask before writing code for any of the following changes.

- `agent.proto`, the OTLP encoding, the scheduler algorithm or `calcul_status_confirmation`
- A new thread, a new `vcpkg.json` dependency, a new link library or a dynamic runtime dependency on Linux
- Anything in the [security model](cma-startup.md#trust-and-security), with review by `@centreon/owners-security`
- A change under `common/`, including Engine-owned configuration
