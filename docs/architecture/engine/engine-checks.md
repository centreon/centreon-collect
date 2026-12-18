# The life of a check

[Engine at a glance](README.md) · [From startup to shutdown](engine-startup.md) · [After a state change](engine-notifications.md) · [Interfaces](engine-interfaces.md) · [Threads, lifetimes and failures](engine-internals.md) · [OpenTelemetry module](opentelemetry.md) · [Reference](engine-doc.md)

**In short.** Everything runs from one loop on the main thread that executes timed events. A check event resolves the macros of the check command and starts it asynchronously: a plugin process, a connector query, or a request to a monitoring agent. The result is queued, then picked up by the reaper event every 10 s, which computes the new state (attempts, SOFT or HARD), triggers notifications and event handlers, sends the status to Broker and schedules the next check relative to the start of this one.

```mermaid
flowchart LR
    S["Check event due<br/>(loop)"] --> R["run_async_check:<br/>macros, whitelist"]
    R --> C{"Command type"}
    C -->|raw| P["Plugin process<br/>(g_io_context)"]
    C -->|connector| K["Connector query"]
    C -->|otel| A["Ask the agent:<br/>force_check"]
    P & K -->|"checker::finished<br/>(any thread)"| Q["Result queue<br/>_to_reap_partial"]
    A -.->|"later, passive result"| Q
    Q -->|"reaper event,<br/>every 10 s"| H["handle_async_check_result:<br/>state, attempts, HARD/SOFT"]
    H --> N["Notifications, handlers,<br/>Broker status"]
    H --> NX["Next check event"]
```

## The loop and timed events

The loop keeps two lists of timed events, each sorted by run time. Recurring housekeeping events are high priority; host and service checks are low priority. Each pass:

1. Leaves on `sigshutdown`, or when no event is scheduled at all; starts a reload on `sighup` ([reload](engine-startup.md#reload)).
2. Takes the apply lock, compensates a backward clock change, or a forward one larger than `time_change_threshold` (default 900 s), and updates the program status (sent to Broker every `instance_heartbeat_interval`, 30 s).
3. Runs **one** event: the first due high-priority event, otherwise the first due check. A recurring event is put back at `run_time + interval` (or now, if that is already past).
4. When nothing is due, it drains `command_manager` and, with `command_check_interval = -1`, the external commands, then sleeps until `sleep_time` (default 0.5 s) has passed since the start of the pass. `command_manager` is also drained when a due check had to wait, and after a check event when its last run is more than 5 s old.

| Event | Interval key | Default |
|---|---|---|
| `EVENT_CHECK_REAPER` | `check_reaper_interval` | 10 s |
| `EVENT_COMMAND_CHECK` | `command_check_interval` (−1: every 5 s, plus every idle pass) | −1 |
| `EVENT_ORPHAN_CHECK` | fixed | 60 s |
| `EVENT_SFRESHNESS_CHECK`, `EVENT_HFRESHNESS_CHECK` | `service_freshness_check_interval`, `host_freshness_check_interval` | 60 s (host freshness off by default) |
| `EVENT_STATUS_SAVE` | `status_update_interval` | 60 s |
| `EVENT_RETENTION_SAVE` | `retention_update_interval` | 60 min |

Downtime, comment and acknowledgement expiry are one-shot events ([after a state change](engine-notifications.md)).

**Where in the code**
- `engine/src/events/loop.cc`: `loop::_dispatching`, `loop::schedule`
- `engine/src/events/timed_event.cc`: `timed_event::_exec_event_*`; `engine/inc/com/centreon/engine/events/timed_event.hh` (event types)
- `engine/src/configuration/applier/scheduler.cc`: `_apply_misc_event`

## Scheduling the first checks

When a configuration is applied, Engine spreads the first checks of new and changed services so that they do not all start together. With the default `smart` settings:

1. **Delay between checks** = average check interval ÷ number of services to schedule, capped so that all first checks fit in `max_service_check_spread` (default 5 minutes).
2. **Interleave factor** F = average number of services per host, rounded up. Services are taken in blocks of F; within the first round each block contributes one service, so consecutive checks hit different hosts.
3. **First check** of the service in block `b`, position `i` (from 1) = now + (b + i × number of blocks) × delay, truncated to the second, then moved to the next valid time of its `check_period`.

Hosts use the same delay rule with `max_host_check_spread`, without interleaving: the n-th host starts at now + n × delay.

The delay and the interleave factor are computed over **all** services and hosts (a service counts if it is actively checked, with a non-zero interval and a valid check period). On a reload only the added and changed objects get new first-check times; the others keep their schedule. At start every object is new, so all checks are spread again from the start time, even if retention holds earlier times.

### Example timeline

Two hosts, A and B, each with two services, every check interval 5 minutes (`interval_length` 60), configuration applied at 12:00:00, services in the order A1, A2, B1, B2:

- delay = 300 s ÷ 4 = 75 s (the 5-minute cap also gives 75 s);
- F = 2 services per host, so 2 blocks;
- A1: block 0, position 1 → 2 × 75 = 150 s; A2: block 0, position 2 → 4 × 75 = 300 s; B1: block 1, position 1 → 3 × 75 = 225 s; B2: block 1, position 2 → 5 × 75 = 375 s.

```mermaid
---
displayMode: compact
---
gantt
    title First and second checks, configuration applied at 12:00:00
    dateFormat HH:mm:ss
    axisFormat %M:%S
    tickInterval 1minute
    section A1
    1 :12:02:30, 10s
    2 :12:07:30, 10s
    section B1
    1 :12:03:45, 10s
    2 :12:08:45, 10s
    section A2
    1 :12:05:00, 10s
    2 :12:10:00, 10s
    section B2
    1 :12:06:15, 10s
    2 :12:11:15, 10s
```

The checks alternate between the two hosts (A1, B1, A2, B2) every 75 s. Nothing starts at 12:00:00: the first check comes one block width (2 × 75 s) after the apply. The second runs assume each check started on time; see below for what happens otherwise.

`centengine -s` prints the computed delays and the first and last check times without running anything.

**Where in the code**
- `engine/src/configuration/applier/scheduler.cc`: `scheduler::apply`, `_calculate_service_scheduling_params`, `_calculate_service_interleave_factor`, `_schedule_service_events`, `_schedule_host_events`
- Keys: `service_inter_check_delay_method`, `service_interleave_factor`, `max_service_check_spread`, `host_inter_check_delay_method`, `max_host_check_spread`

## Scheduling the next check

After a result is processed, the next check is computed from **the start time of this check** (`last_check`):

| Result | Next check |
|---|---|
| OK, or a HARD problem | `last_check` + `check_interval` × `interval_length` |
| SOFT problem (attempt < `max_check_attempts`) | `last_check` + `retry_interval` × `interval_length` |

- **Late checks drift.** If the computed time is already past, the check is scheduled now. Because the next time is computed from the actual start, a late start shifts every following check (the monitoring agent, by contrast, keeps a fixed cadence).
- **Check period.** The time is moved to the next valid time of `check_period`; if none is found, a week later.
- **Concurrency.** With `max_concurrent_checks` (`max_parallel_service_checks`, default 0 = no limit) reached, a due service check is pushed back 5 to 14 s at random. Host checks have no limit. Checks of monitoring-agent services are not counted.
- **Not runnable** (active checks disabled, outside period, a failing execution dependency): rescheduled one interval later, unless forced (`CHECK_OPTION_FORCE_EXECUTION`).
- **One event per object.** Scheduling a check for an object that already has one keeps the earlier one, except that a forced check replaces a non-forced one.

**Where in the code**
- `engine/src/service.cc`: `service::handle_async_check_result` (end), `service::schedule_check`, `service::run_scheduled_check`, `service::verify_check_viability`
- `engine/src/host.cc`: `host::process_check_result_3x`, `host::schedule_check`

## Running a check

```mermaid
sequenceDiagram
    participant L as Loop (main thread)
    participant S as service
    participant C as command
    participant IO as g_io_context thread
    participant K as checker
    L->>S: run_scheduled_check
    S->>S: viability, macros, whitelist
    S->>C: run(command line, timeout)
    C->>K: add_check_result (waiting)
    C->>IO: start process
    IO-->>K: finished(result)
    Note over K: queued under _mut_reap
    L->>K: reaper event: reap()
    K->>S: handle_async_check_result
```

1. **Prepare.** Resolve the macros of the check command, mark the object as executing, send the check to Broker (`SERVICECHECK_INITIATE`).
2. **Refuse early.** With `host_down_disable_service_checks` and the host down, or a command refused by the [whitelist](engine-doc.md#command-whitelist), an UNKNOWN result is queued directly without running anything.
3. **Run.** `command::run` with `service_check_timeout` (default 60 s) or `host_check_timeout` (30 s):
   - **raw** (`raw_v2`): starts the plugin through `common::process` on `g_io_context`. Output is stdout, or stderr when stdout is empty. A timeout gives UNKNOWN "(Process Timeout)"; a crash or an exit code outside 0–3 gives UNKNOWN.
   - **connector**: sends the command to a long-running connector process (Perl, SSH) that answers asynchronously.
   - **forward**: a command attached to a connector; it delegates to it.
   - **otel**: asks the monitoring agent to run the check now and returns; the result comes back later as a passive result ([OpenTelemetry module](opentelemetry.md#talking-to-agents)).
4. **Same result reused.** For callers grouped on purpose (an anomaly-detection service and the service it depends on), a result less than `interval_length` seconds old is reused instead of starting a process. Ordinary checks always run.
5. **Finished.** `checker::finished` (any thread) moves the result to the reap queue. If the command throws, Engine queues UNKNOWN "(Execute command failed)".

**Where in the code**
- `engine/src/service.cc`: `service::run_async_check_local`; `engine/src/host.cc`: `host::run_async_check`
- `engine/src/commands/raw_v2.cc`, `connector.cc`, `forward.cc`, `otel_connector.cc`; `engine/src/commands/command.cc`: `gest_call_interval`
- `engine/src/checks/checker.cc`: `checker::add_check_result`, `checker::finished`

## Reaping and computing the state

The reaper event (every `check_reaper_interval`, default 10 s) swaps the queue of finished results and handles them one by one on the loop; it stops after 30 s (checked after each result), and results left over are handled at a later reap, after newer ones. So a result reaches the state machine up to about 10 s after the plugin ended.

For a service result, in order:
1. Passive results are refused if passive checks are disabled. A freshness check that arrives after a newer result is ignored.
2. The state is the exit code (0 OK … 3 UNKNOWN); a failed run or any other code gives UNKNOWN. The output is split into output, long output and perfdata.
3. **Attempts.** A first problem after OK starts at attempt 1; each further SOFT problem adds one, up to `max_check_attempts`. Results from a monitoring agent carry their own attempt and HARD/SOFT type.
4. **HARD or SOFT.** The state becomes HARD when the attempt reaches `max_check_attempts` or, for a service, when its host is not up. A recovery from a HARD problem is a HARD change; a recovery from a SOFT problem stays SOFT.
5. **What follows.** Logs, flapping detection, notifications, event handlers, obsessive command ([after a state change](engine-notifications.md)), then the next check and the status to Broker.
6. **Host check on demand.** When a service has a problem, or recovers while its host is not up, the host is checked asynchronously, unless its last check is younger than `cached_host_check_horizon` (default 15 s).

```mermaid
stateDiagram-v2
    [*] --> OK_HARD
    OK_HARD --> PROBLEM_SOFT: non-OK, max_check_attempts > 1
    OK_HARD --> PROBLEM_HARD: non-OK, max_check_attempts = 1 or host down
    PROBLEM_SOFT --> PROBLEM_SOFT: non-OK, attempt < max (retry_interval)
    PROBLEM_SOFT --> PROBLEM_HARD: attempt = max
    PROBLEM_SOFT --> OK_SOFT: OK (soft recovery)
    PROBLEM_HARD --> OK_HARD: OK (hard recovery, notified)
    OK_SOFT --> OK_HARD: next OK
```

This diagram is simplified: an OK result also counts as an attempt, so with a small `max_check_attempts` a recovery can become HARD at once.

**Hosts** are only UP or DOWN from a plugin (WARNING counts as UP). A host that stays down with parents is UNREACHABLE when none of its parents is up (the exact outcome depends on the path: first failure, retries, passive result). A host with `max_check_attempts` = 1 that goes down checks its parents synchronously, which blocks the loop for the duration of those checks.

**Where in the code**
- `engine/src/checks/checker.cc`: `checker::reap`
- `engine/src/service.cc`: `service::handle_async_check_result`
- `engine/src/host.cc`: `host::handle_async_check_result_3x`, `host::process_check_result_3x`, `host::determine_host_reachability`, `host::adjust_check_attempt`

## Freshness and orphaned checks

- **Freshness.** For objects with `check_freshness`, a result is stale when `last_check` + execution time + threshold is past. The threshold is `freshness_threshold`, or by default the check (or retry) interval plus latency plus `additional_freshness_latency` (15 s). A stale object gets a forced active check of its own command. Needs `check_service_freshness` (on) or `check_host_freshness` (off) globally.
- **Orphans.** Every 60 s, a check still marked as executing long after its expected end (`next_check` + latency + check timeout + reaper interval + 600 s) is released and rescheduled now. Monitoring-agent checks are never orphans.

**Where in the code**
- `engine/src/service.cc`: `service::check_result_freshness`, `service::is_result_fresh`, `service::check_for_orphaned`
- `engine/src/host.cc`: `host::check_result_freshness`, `host::check_for_orphaned`
