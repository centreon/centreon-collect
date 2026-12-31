# The life of a check

[CMA at a glance](README.md) · [From startup to shutdown](cma-startup.md) · [From measurement to Engine](cma-results.md) · [Scheduler, threads, lifetimes and failures](cma-internals.md) · [Reference](agent-doc.md)

**In short.** Engine sends the full list of services in one configuration. The agent turns each service into a check object, spreads the first runs over time, and starts each check when it is due, within the concurrency limit and the service's timeperiod. A run ends with a result or a timeout. The agent then decides whether the state is SOFT or HARD, stores the result for the next export, and schedules the next run.

One example runs through this page: a service `Agent health` with `check_interval = 8`, `retry_interval = 4`, `max_attempts = 3` and this command line:

```json
{"check": "health", "args": {"warning-interval": "9", "critical-interval": "14"}}
```

## Receiving a configuration

Each configuration from Engine is a complete snapshot: services, timeperiods, the concurrency limit (`max_concurrent_checks`), the export period, the check timeout and the event handler settings. It replaces the previous one entirely.

On a new snapshot the agent:

1. Forgets the waiting checks and pending event handlers of the previous snapshot. Checks already running are left to finish, but their results are ignored.
2. Applies defaults to services that leave a value at zero: check interval 300 s, retry interval 60 s, 3 attempts.
3. Builds a new check object for every service, including the host check (the service with an empty description). Command decryption and argument parsing happen here, once, not at each run.
4. Places each check in the waiting queue at its first expected start, restarts the count of running checks at zero, and restarts the export timer. Old runs that are still finishing do not count, so for a moment more than `max_concurrent_checks` checks can run.

If the host check carries Engine's UTC offset and daylight-saving flag, the agent compares them with the host's and logs an error on a mismatch: timeperiods would otherwise be evaluated at the wrong local time.

Results already waiting to be exported are **not** discarded by a new snapshot; they leave with the next export.

```mermaid
flowchart LR
    C["Configuration<br/>from Engine"] --> D["Apply defaults"]
    D --> B["Build one check<br/>per service"]
    B --> Q["Waiting queue<br/>ordered by start time"]
    O["Checks of the<br/>previous snapshot"] -.->|"results ignored"| X["Discarded"]
```

For the example, the builder reads `"check": "health"`, creates a health check and parses the two thresholds once. An invalid threshold such as `"A"` would create a configuration-error check instead (see below).

**Where in the code**
- `agent/src/scheduler.cc`: `scheduler::on_engine_request`, `scheduler::update`, `scheduler::check_host_timezone`
- `agent/inc/com/centreon/agent/check.hh`: `check` (keeps its snapshot alive)
- `agent/test/scheduler_test.cc`: reload and default cases

## Choosing the implementation

The command line Engine sends decides how the check runs. The agent first decrypts it if it starts with `encrypt::`, then tries to read it as JSON.

```mermaid
flowchart TD
    C["Service command line"] --> E{"Encrypted?"}
    E -->|"yes, decryption fails"| D["Configuration error check<br/>CRITICAL"]
    E -->|"no, decrypted, or no key<br/>(left as is, fails when run)"| J{"Valid JSON?"}
    J -->|no| P["Plugin: run the command<br/>as a child process"]
    J -->|yes| K{"check name"}
    K -->|"health, cpu_percentage"| N["Native check<br/>Linux and Windows"]
    K -->|"uptime, storage, memory, service,<br/>network, counter, tasksched, files,<br/>eventlog_nscp, process_nscp"| W["Native check<br/>Windows only"]
    K -->|custom| U["Local command from<br/>custom_check_file, run as a plugin"]
    K -->|"unknown name or bad arguments"| D
    P -->|"command cannot be parsed"| D
```

- **Native checks** measure inside the agent with OS APIs. Monitoring Connectors send them as JSON such as `{"check":"health","args":{}}`. The list and their arguments are in the [reference](agent-doc.md#native-checks).
- **Plugins** run as child processes, started directly without a shell. The first output line up to `|` becomes the status text, the rest becomes long output and performance data, and the exit code becomes the status.
- **`custom`** looks up `args.name` in the local custom checks file and substitutes `$ARGn$` from `args`, then runs the result as a plugin.
- **Configuration errors** (decryption failure, unknown check name, invalid argument, unparsable command) become a check that reports CRITICAL with the error text, so the problem is visible in Engine.

In a JSON command (native or `custom`), a positive `args.timeout` (seconds) overrides the global check timeout for that service. A plain plugin command always uses the global timeout.

**Where in the code**
- `agent/src/scheduler.cc`: `scheduler::default_check_builder`
- `agent/src/check_exec.cc`: `check_exec`, `check_custom`, `check_dummy`
- `agent/src/check_health.cc`, `agent/src/native_check_cpu_base.cc`, `agent/native_windows/src/`

## Scheduling

The scheduler keeps waiting checks in a queue ordered by time slots, at most one check per slot. A timer wakes up regularly, and each time it starts the checks that are due, in this order:

1. Pending event handlers first.
2. Then due checks, while fewer than `max_concurrent_checks` checks run.
3. A due check outside its timeperiod is not started: it moves to the next time its period opens (or one year later if no opening is found within a year). A service without a timeperiod, naming one that is not in the configuration, or naming one with no time ranges, is always in period.

```mermaid
flowchart TD
    T["Scheduler timer tick"] --> H{"Event handler<br/>pending and capacity?"}
    H -->|yes| RH["Run it"] --> H
    H -->|no| D{"Next check due<br/>and capacity?"}
    D -->|no| W["Wait for next tick"]
    D -->|yes| P{"In its timeperiod?"}
    P -->|no| M["Move to next opening"] --> D
    P -->|yes| S["Start the check"] --> D
```

**`force_check`** from Engine starts a waiting check immediately, ignoring the concurrency limit and the timeperiod. A check that is already running cannot be forced.

### Predict the first starts

To avoid running everything at once after a configuration, first starts are spread out. Services are grouped by the smaller of their normal and retry intervals; the gap between first starts is the smallest group key divided by the number of services, with a 10 ms minimum. The scheduler takes one service from each group in turn, so frequent and infrequent checks are interleaved. The first start is one second after the configuration arrives.

For four services whose group keys are 60, 60, 120 and 180 s, the gap is 15 s:

| Visit | Group | Expected start |
|---|---|---|
| First service of the 60 s group | 60 s | 12:00:01 |
| First service of the 120 s group | 120 s | 12:00:16 |
| First service of the 180 s group | 180 s | 12:00:31 |
| Second service of the 60 s group | 60 s | 12:00:46 |

A default retry interval of 60 s can put a service with a much longer normal interval into the 60 s group.

### Explain a late start

Two things make a start later than expected:

- **Slots.** The timer step is about half the gap above, with a little randomness, and shrinks until it divides the intervals evenly (within 5 s). If a slot is taken, the check moves to the next free slot. Tests must allow some timing tolerance.
- **Capacity and timeperiods.** A due check waits while `max_concurrent_checks` checks are running, or until its period opens.

After a run, the next start follows an absolute cadence: a check expected at 12:00:01 with a 60 s interval that finishes at 12:00:05 is next expected at 12:01:01, not 12:01:05.

### Example timeline

The four services of the example above, all OK, each with a retry interval equal to its normal interval. 60 s A and 60 s B are the two services of the 60 s group. With a 15 s gap the time step falls between 7.5 s and 9 s; here it is 8 s, so the check timer ticks at 12:00:01, 12:00:09, 12:00:17, and so on. The chart shows the starts over the first four minutes (axis in minutes:seconds after 12:00:00).

```mermaid
---
displayMode: compact
---
gantt
    title Check starts after a configuration received at 12:00:00 (time step 8 s)
    dateFormat HH:mm:ss
    axisFormat %M:%S
    tickInterval 15second
    section 60 s A
    1 :12:00:01, 4s
    2 :12:01:05, 4s
    3 :12:02:01, 4s
    4 :12:03:05, 4s
    section 120 s
    1 :12:00:17, 4s
    2 :12:02:17, 4s
    section 180 s
    1 :12:00:33, 4s
    2 :12:03:37, 4s
    section 60 s B
    1 :12:00:49, 4s
    2 :12:01:53, 4s
    3 :12:02:49, 4s
    4 :12:03:53, 4s
```

| Run | Expected start | Actual start | Why |
|---|---|---|---|
| 60 s A, 1st | 12:00:01 | 12:00:01 | Falls on a tick |
| 120 s, 1st | 12:00:16 | 12:00:17 | First tick after the expected time |
| 180 s, 1st | 12:00:31 | 12:00:33 | Same |
| 60 s B, 1st | 12:00:46 | 12:00:49 | Same |
| 60 s A, 2nd | 12:01:01 | 12:01:05 | Expected = previous expected + 60 s, then the next tick |
| 60 s A, 3rd | 12:02:01 | 12:02:01 | Back on a tick: no drift |

How to read it:
- **Spread.** First starts are 15 s apart and alternate between the groups, so the two 60 s services never start together.
- **Ticks.** A check starts at the first tick at or after its expected time, so up to one step late (8 s here).
- **No drift.** The next expected start comes from the previous expected start, not the actual one: 60 s A is 4 s late on its 2nd run and on time on its 3rd.
- **One check per tick.** If a check's tick is already taken, it takes the next one. Nothing collides in this example.
- **Further delays.** A full `max_concurrent_checks` or a closed timeperiod pushes a start to a later tick.

**Where in the code**
- `agent/src/scheduler.cc`: `scheduler::_start_waiting_check`, `scheduler::force_check`, `scheduler::_insert_in_queue`, `scheduler::update` (spreading, time step)
- `agent/inc/com/centreon/agent/scheduler.hh`: `_waiting_check_queue`
- `agent/inc/com/centreon/agent/check.hh`: `time_step` (ticks), `increment_start_expected_to_after_min_timepoint` (next expected start)
- `common/inc/com/centreon/common/check_timeperiod.hh`: `is_time_in_period_by_name`, `next_valid_time_in_period_by_name`
- `agent/test/scheduler_test.cc`, `agent/test/check_timeperiod_test.cc`

## Running and completing

Starting a run arms a timeout (the configuration's `check_timeout`, or `args.timeout`). A running check is out of the waiting queue until it completes, so it never overlaps itself; if a start reaches it anyway, that start reports UNKNOWN "a check is already running".

Two things can end a run, and only the first counts:

- **The result arrives** from the measurement or the plugin.
- **The timeout fires**: the run ends as UNKNOWN. A plugin process is killed 100 ms after the timeout, so the check's own timeout always reports first.

A result that arrives after the timeout is ignored. A result that arrives after Engine has sent a new configuration is ignored too.

```mermaid
sequenceDiagram
    participant S as Scheduler
    participant C as Check
    participant T as Timeout timer
    S->>C: start run (timeout)
    C->>T: arm
    alt result first
        C->>C: result for this run
        C->>T: cancel
    else timeout first
        T->>C: fire
        C->>C: UNKNOWN for this run
        Note over C: a late result is ignored
    end
    C->>C: compute SOFT or HARD
    C->>S: completion
    alt same configuration
        S->>S: store result for export, schedule next run
    else configuration replaced meanwhile
        S->>S: ignore
    end
```

In the example, the health check measures after half its interval (or 100 ms before the timeout, whichever is earlier). It takes, for each command, the latest start-to-start interval and the latest runtime, and compares them with the thresholds; the gauges report the maximum across commands. Here an interval of 15 s exceeds the 14 s critical threshold, so the check reports CRITICAL. With no statistics yet, it reports UNKNOWN.

**Where in the code**
- `agent/src/check.cc`: `check::_start_check`, `check::on_completion`, `check::_timeout_timer_handler`
- `agent/src/check_exec.cc`: `check_exec::start_check`, `check_exec::on_completion`
- `agent/src/check_health.cc`: `check_health::start_check`, `check_health::compute`
- `agent/src/scheduler.cc`: `scheduler::_check_handler`

## SOFT and HARD states

A problem is first SOFT: the agent retries at `retry_interval`. After `max_attempts` consecutive non-OK results it becomes HARD (confirmed) and the agent goes back to `check_interval`. A change between non-OK states (WARNING to CRITICAL) still counts as a further attempt; it does not restart the count. A recovery after a HARD problem is HARD at once; a recovery after a SOFT problem stays SOFT for one more run. With `max_attempts = 1`, the first problem is HARD at once.

```mermaid
stateDiagram-v2
    [*] --> OK_HARD: first result OK
    [*] --> PROBLEM_SOFT: first result non-OK
    OK_HARD --> PROBLEM_SOFT: non-OK, attempt 1
    PROBLEM_SOFT --> PROBLEM_SOFT: non-OK, attempt + 1
    PROBLEM_SOFT --> PROBLEM_HARD: attempt reaches max_attempts
    PROBLEM_HARD --> PROBLEM_HARD: non-OK
    PROBLEM_HARD --> OK_HARD: OK, attempt 1
    PROBLEM_SOFT --> OK_SOFT: OK
    OK_SOFT --> OK_HARD: OK
    OK_SOFT --> PROBLEM_SOFT: non-OK
```

For the example service reporting CRITICAL three times, then OK:

| Result | `status` | `status_confirmed` | `current_attempt` | Next run after |
|---|---|---|---|---|
| CRITICAL | 2 | 0 (SOFT) | 1 | 4 s (retry) |
| CRITICAL | 2 | 0 (SOFT) | 2 | 4 s (retry) |
| CRITICAL | 2 | 1 (HARD) | 3 | 8 s (normal) |
| OK | 0 | 1 (HARD) | 1 | 8 s (normal) |

When the state switches between SOFT and HARD, the cadence switches too: the next run is one step of the new cadence after the previous expected start, moved forward by whole steps until it is in the future. It is not one full interval after the run that just completed.

**Where in the code**
- `agent/src/check.cc`: `check::calcul_status_confirmation`
- `agent/inc/com/centreon/agent/check.hh`: `increment_start_expected_to_after_min_timepoint`
- `agent/test/check_test.cc`: `nagios_confirmation_*`; `agent/test/scheduler_test.cc`: `retry_interval_is_used_until_hard_then_check_interval`

## Event handlers

When Engine allows it, the agent also runs event handlers on the monitored host: on a new problem, a retry, a state change or a recovery. Two switches must allow it: the global one (`event_handler_enabled` in the configuration) and the one of the host or service. Engine can change either with `enable_event_handler` until the next configuration resets them.

The global handler command runs first, then the service's own. State, state type and attempt macros are expanded in the command. Handlers take priority over scheduled checks and use the same concurrency budget, but ignore timeperiods. They produce no result for Engine, trigger no further handler and are never rescheduled. A handler requested by a check of a previous configuration is dropped.

**Where in the code**
- `agent/src/check.cc`: `check::calcul_status_confirmation`, `check::_run_event_handler`
- `agent/src/scheduler.cc`: `scheduler::_run_event_handler`, `scheduler::on_engine_request`
- `tests/broker-engine/cma.robot`: `BEOTEL_CENTREON_AGENT_EVENT_HANDLER`, `BEOTEL_REVERSE_CENTREON_AGENT_EVENT_HANDLER`
