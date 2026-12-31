# Scheduler, threads, lifetimes and failures

[CMA at a glance](README.md) · [From startup to shutdown](cma-startup.md) · [The life of a check](cma-checks.md) · [From measurement to Engine](cma-results.md) · [Reference](agent-doc.md)

**In short.** Almost everything runs on one thread, the event loop, and the scheduler is the object that drives it: it keeps the waiting checks in time slots, starts them under a concurrency limit, and sends their results in batches. gRPC delivers messages on its own threads and hands them over to the loop; a few slow OS operations run on dedicated worker threads that post their results back. Objects are held by shared pointers and kept alive by the callbacks that still need them, so a stream or a configuration can be replaced while old work finishes harmlessly. Failures end as an UNKNOWN or CRITICAL result, a reconnection, or, for a few fatal cases, the end of the process.

## Threads and the event loop

One Asio thread runs the scheduler, timers and check completions ([ADR-0006](../../adr/cma/0006-serialize-cma-checks-on-one-event-loop.md)).

| Thread | What runs there |
|---|---|
| **Event loop** (Asio's `io_context`: the main thread, or the service thread when Windows runs the agent as a service) | Scheduler, checks, timers, plugin completions, signals, log flushing, handling of every message from Engine |
| **gRPC threads** | Stream callbacks: a read or write completed, the stream ended. They queue writes and post incoming messages to the event loop. |
| **Storage worker** (Windows, the only platform with the `storage` check) | Disk size queries, which can hang on an unreachable network drive |
| **File-check worker** (Windows) | File system scans of the `files` check |
| **Event Log callback** (Windows) | Windows calls it when an event arrives; it updates a container protected by a mutex |

```mermaid
flowchart LR
    G["gRPC threads<br/>stream callbacks"] -->|"post: message from Engine"| L["Event loop<br/>scheduler, checks, timers"]
    L -->|"write: queue a message"| G
    W["Storage and file-check<br/>workers"] -->|"post: measurement done"| L
    L -->|"queue a request"| W
    P["Plugin processes"] -->|"exit, output via Asio"| L
    EV["Event Log callback<br/>Windows"] -->|"mutex-protected container"| L
```

The rule that follows: **never block the event loop**. A blocking call there delays every check and every export. A slow OS operation belongs in a worker like the storage one; more parallel checks come from `max_concurrent_checks`, not from more threads.

Two known exceptions touch the scheduler from a gRPC thread in reversed mode: accepting a stream creates its scheduler, and an error on the stream stops it. They are listed in the [known deviations](../../conventions/cma.md#known-deviations--do-not-copy).

**Where in the code**
- `agent/src/main.cc`, `agent/src/main_win.cc`: `g_io_context`, `run`, `SvcMain`
- `agent/src/bireactor.cc`: `bireactor::OnReadDone`, `bireactor::OnWriteDone`, `bireactor::OnDone`
- `agent/src/streaming_client.cc`, `agent/src/streaming_server.cc`: `on_incomming_request` (posts to the loop; spelling as in the source)
- `agent/src/drive_size.cc`: `drive_size_thread`; `agent/native_windows/src/check_files.cc`; `agent/native_windows/src/event_log/container.cc`
- Rules: [threading conventions](../../conventions/cma.md#threading-and-asynchrony)

## The scheduler

The scheduler is the agent's central object. It holds the configuration Engine sent, turns each service into a check object, decides when each check starts, and gathers the results until the next send to Engine. It lives on the event loop and never waits: it only reacts to events.

```mermaid
flowchart TB
    CFG(["Configuration<br/>from Engine"]) -->|"rebuild"| Q["Waiting queue<br/>one check per slot"]
    CT(["Check timer tick<br/>every time step"]) -->|"take due checks"| Q
    Q -->|"start if under<br/>max_concurrent_checks"| R["Running checks"]
    FC(["force_check<br/>from Engine"]) -->|"start at once"| R
    EHQ["Event handler queue"] -->|"started first"| R
    R --> D(["A check completes"])
    D -->|"back at its next slot"| Q
    D -.->|"event handler needed"| EHQ
    D -->|"result"| B["Export request<br/>being filled"]
    ST(["Send timer tick<br/>every export_period"]) -->|"send if not empty"| B
    B --> E["Engine"]
```

| Part | What it is |
|---|---|
| Configuration snapshot | The last full configuration from Engine. Each check keeps the snapshot it was built from. |
| Waiting queue | The checks that are not running, sorted by slot. A slot is one time step and holds at most one check; a check whose slot is taken goes to the next free one. |
| Event handler queue | Event handlers waiting to run. They start before any check. |
| Running count | Checks and event handlers in progress. New starts wait while it is at `max_concurrent_checks`. |
| Check timer | Fires once per time step and starts what is due. |
| Send timer | Fires every `export_period` seconds and sends the results gathered since the last send. |
| Export request | The message being filled with results. The send timer sends it, or a result sends it early when its estimated size passes 2 MiB ([batching](cma-results.md#batching-and-sending)). |
| Timeperiods | The configuration's timeperiods, by name. |
| Custom checks watcher | Reloads `custom_check_file` when the file changes. |

**Creation.** The streaming client (direct mode, once) or each accepted stream (reversed mode) creates a scheduler with a default configuration: no services, `export_period` 1 s, `max_concurrent_checks` 10, a 100 ms time step. Creation starts the custom checks watcher and posts the first update to the event loop, since in reversed mode it runs on a gRPC thread. No check runs until Engine sends its configuration.

**Messages from Engine.** Each message is posted to the event loop, then handed to the scheduler: a configuration triggers an update; `force_check` starts one waiting check at once, ignoring the limit and the timeperiod; an event handler switch turns event handlers on or off for one service.

**An update** replaces everything except the results already gathered:

1. Empty both queues, reset the event handler switches, set the running count to 0.
2. Fill in default intervals and attempts; set up the decryption key, or none.
3. Compute the time step and build one check object per service, each placed at its first slot ([Predict the first starts](cma-checks.md#predict-the-first-starts)). A service with a bad command still gets a check, one that reports the configuration error.
4. Keep the new snapshot and timeperiods, start what is already due, restart both timers.

What follows from it:
- Checks of the old configuration that are still running finish, but their results are dropped and they are not put back in the queue.
- They no longer count as running, so for a short time more than `max_concurrent_checks` checks can run.
- Results already in the export request stay and leave with the next send.

**A check in the scheduler.** At start, the running count goes up and the check runs with the configured `check_timeout`. At completion, a check from an older snapshot is dropped. Otherwise its result is written into the export request, the count goes down, and the check goes back into the waiting queue at the first free slot after its next expected start ([absolute cadence](cma-checks.md#explain-a-late-start)).

**Event handlers.** When a completed check calls for its event handler ([when](cma-checks.md#event-handlers)), the scheduler builds it as a special check and adds it to the event handler queue; the next tick starts it before any waiting check. It counts against `max_concurrent_checks`. An event handler of an older configuration is dropped.

**Stop.** The scheduler is marked stopped, both timers are cancelled and the custom checks watcher stops. Running checks are not cancelled: they finish, their results are never sent, and they are not put back in the queue. What stays in memory is under [Object lifetimes](#object-lifetimes).

**Where in the code**
- `agent/inc/com/centreon/agent/scheduler.hh`: `_waiting_check_queue`, `_event_handler_queue`, `_active_check`, `_check_timer`, `_send_timer`, `_current_request`
- `agent/inc/com/centreon/agent/check.hh`: `time_step` (slots)
- `agent/src/scheduler.cc`: `scheduler::_start`, `scheduler::default_config`, `scheduler::on_engine_request`, `scheduler::update`, `scheduler::_start_waiting_check`, `scheduler::_check_handler`, `scheduler::_insert_in_queue`, `scheduler::_run_event_handler`, `scheduler::_send_timer_handler`, `scheduler::stop`
- `agent/test/scheduler_test.cc`

## Object lifetimes

```mermaid
flowchart TB
    C["Direct: streaming client<br/>lives for the whole process"] --> S1["Scheduler<br/>kept across reconnects"]
    C --> R1["Current stream"]
    SV["Reversed: streaming server"] --> R2["Current stream"]
    R2 --> S2["Scheduler of this stream"]
    S1 & S2 --> CONF["Current configuration snapshot"]
    S1 & S2 --> Q["Waiting checks"]
    Q --> K["Check"]
    K --> CONF2["Snapshot it was built from"]
    K -.->|"completion callback"| S1 & S2
    REG["Stream registry"] -.-> R1 & R2
```

- **Streams.** Every stream is kept in a registry from its creation until gRPC says it is done; the release is then posted to the event loop, because destroying a stream inside a gRPC callback can deadlock. A refused reversed connection never enters the registry: gRPC gets a small reactor that finishes at once and deletes itself.
- **Schedulers.** In direct mode one scheduler lives for the whole process and survives reconnections. In reversed mode each accepted stream owns its scheduler; when the stream ends or is replaced, that scheduler stops.
- **Configuration snapshots.** Each check keeps the snapshot it was built from, so the service definition it reads stays valid even after Engine sends a new configuration. The scheduler compares a finished check's snapshot with the current one to ignore stale results.
- **Checks and their scheduler.** Each check's completion callback holds a strong reference to its scheduler (dotted arrow), while the scheduler's queue holds the waiting checks. A configuration replaces the queue and breaks this loop; stopping a scheduler does not. So a stopped scheduler stays in memory with its waiting checks: in reversed mode, one per replaced stream. Callbacks to the stream and for event handlers use weak references.
- **Running checks.** A running check is out of the queue; its timers and callbacks keep it alive until it completes, even after its scheduler has stopped. Its result is then dropped.
- **Stopping.** The scheduler stops its timers and the custom-file watcher. Runs in progress are not cancelled: they finish, and their results cannot reach a closed stream.

**Where in the code**
- `agent/inc/com/centreon/agent/bireactor.hh`: `register_stream`, `_instances`
- `agent/inc/com/centreon/agent/streaming_server.hh`: `ImmediateFinishReactor`
- `agent/inc/com/centreon/agent/streaming_client.hh`, `agent/src/streaming_server.cc`: who owns the scheduler (`_sched`)
- `agent/inc/com/centreon/agent/check.hh`: `get_conf`; `agent/src/scheduler.cc`: `scheduler::_check_handler`, `scheduler::stop`

## Timeouts and failure handling

| Failure | What the agent does | Seen in Engine as |
|---|---|---|
| A check exceeds its timeout | Ends the run; a late result is ignored | UNKNOWN |
| A plugin does not exit | Killed 100 ms after the check timeout | UNKNOWN (from the timeout) |
| A plugin cannot be started | Ends the run with the error | UNKNOWN |
| Invalid command, unknown check, bad argument, decryption failure | The check is replaced by a configuration-error check | CRITICAL with the error text |
| A measurement fails at run time (native check) | Ends the run with the error, as the conventions require; an exception that escapes the check instead ends the agent | UNKNOWN, or agent gone |
| A stream read or write fails | Direct: reconnect after 10 s. Reversed: stop that stream's scheduler | Results missing for the outage |
| Token refused | Reversed: the call is refused. Direct: Engine refuses or closes the stream, and the agent retries every 10 s | No connection |
| Plain-text mode for one hour | Closes the connection and exits | Agent gone |
| An exception escapes into the event loop | Logs `unhandled exception` and exits | Agent gone |

**Where in the code**
- `agent/src/check.cc`: `check::_timeout_timer_handler`; `agent/src/check_exec.cc`: `check_dummy`
- `agent/src/check_exec.cc`: `check_exec::start_check`
- `agent/src/streaming_client.cc`: `streaming_client::on_error`; `agent/src/streaming_server.cc`: `server_reactor::on_error`
- `agent/src/main.cc`: `main`
- Rules: [checks conventions](../../conventions/cma.md#checks), [errors](../../conventions/cma.md#errors-and-comments)

## Known deviations

Some existing code does not follow the rules above (scheduler touched from gRPC threads in reversed mode, forced checks bypassing limits, a misnamed threshold label, and others). They are listed once, with the rule they break, in the [conventions' known deviations](../../conventions/cma.md#known-deviations--do-not-copy). Do not copy them.
