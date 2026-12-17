# Trace a CMA check

[Architecture and scope](README.md) · [Add a native check](#add-a-native-check) · [Verify a change](#verify-the-change)

## From configuration to a check object

Suppose Engine sends a `Service` named `Agent health` with `check_interval = 8`, `retry_interval = 4` and `max_attempts = 3`. Its `command_line` contains this JSON string. On Linux, `centagent.json` supplies local settings separately.

```json
{
  "check": "health",
  "args": {"warning-interval": "9", "critical-interval": "14"}
}
```

The two thresholds apply to **observed start-to-start intervals** by command name in seconds. The service intervals decide when CMA measures health. From the second run onward the statistics can include the health command itself.

```mermaid
sequenceDiagram
    participant E as Engine
    participant R as gRPC reactor
    participant S as scheduler.cc (Asio)
    participant H as check_health.cc
    E->>R: MessageToAgent.config
    R->>S: asio::post on_engine_request
    S->>S: update creates shared statistics
    S->>H: default_check_builder constructs check_health
    H-->>S: shared check with completion callback
    S->>S: Queue first expected start
```

1. [`bireactor::OnReadDone`](../../../agent/src/bireactor.cc) hands the message to the [client](../../../agent/src/streaming_client.cc) or [server](../../../agent/src/streaming_server.cc) callback. Both post to the same event loop.
2. [`scheduler::update`](../../../agent/src/scheduler.cc) gives each builder the snapshot, a reference to its `Service`, the first expected start, shared `checks_statistics` and callbacks. The [base check](../../../agent/inc/com/centreon/agent/check.hh) keeps the snapshot alive so its service reference stays valid.
3. `scheduler::default_check_builder` finds `"health"`. [`check_health`](../../../agent/src/check_health.cc) parses the ranges once. An invalid range such as `"A"` gives a `check_dummy` that reports CRITICAL. See the [other builder paths](README.md#checks).
4. When the [schedule](agent-doc.md#scheduler) permits, `_start_waiting_check` calls `scheduler::_start_check`. The scheduler counts the run and passes `check_timeout` to the virtual `start_check`. The ordinary check leaves the waiting queue until it completes.

## Which result counts?

[`check_health::start_check`](../../../agent/src/check_health.cc) first calls `check::_start_check` to reject overlap, arm the timeout and record the start. It captures the run index and schedules a measurement after half the current interval or 100 ms before the effective timeout, whichever comes first. The builder converts a positive `args.timeout` to whole seconds to override the global timeout.

```mermaid
sequenceDiagram
    participant T as Asio timers
    participant C as check.cc
    participant S as scheduler.cc
    participant E as Engine
    alt Measurement completes first
        T->>C: check_health calls on_completion with run index
    else Timeout wins
        T->>C: _timeout_timer_handler calls _on_timeout
        C->>C: on_completion with UNKNOWN
    end
    C->>C: Advance index and confirm state
    C->>S: _check_handler
    S->>S: Store result and requeue if current
    S->>E: Flush otel_request via reactor
```

Two different guards explain why a result may disappear.

| Situation | Guard | Effect |
|---|---|---|
| A measurement arrives after the timeout has completed the run | [`check::on_completion`](../../../agent/src/check.cc) compares the captured index with `_running_check_index`. | The winner cancels the timer, advances the index, records duration and calls `calcul_status_confirmation`. A late callback with the old index cannot complete a second time. |
| Engine replaces the snapshot during a run | [`scheduler::_check_handler`](../../../agent/src/scheduler.cc) compares `check->get_conf()` with `_conf`. | An old check can finish locally. Its completion neither adds a result nor requeues the check. The event-handler path independently rejects stale work. |

For a plugin, [`check_exec::start_check`](../../../agent/src/check_exec.cc) gives the process a deadline 100 ms beyond the check timeout so the base timer can win. `check_exec::on_completion` also rejects a stale run before parsing stdout.

### Read the result

[`check_health_test.threshold_1`](../../../agent/test/check_health_test.cc) supplies `compute` with two commands. Their last intervals are 10 s and 15 s and their runtimes are 20 s and 25 s. The second command exceeds 14 s, so CRITICAL wins over WARNING. The text reports an integer average runtime of 22 s. The two gauges report **maxima** of `interval = 15 s` and `runtime = 25 s`. Without any statistics, health reports UNKNOWN.

Suppose this service reports CRITICAL three times, then OK. The fixture above tests the calculation for one sample. The sequence below illustrates how `check::calcul_status_confirmation` processes successive samples. SOFT means another attempt is due. HARD means confirmed.

| Consecutive result | `status` | `status_confirmed` | `current_attempt` | Selected cadence |
|---|---|---|---|---|
| CRITICAL | 2 | 0 | 1 | 4 s |
| CRITICAL | 2 | 0 | 2 | 4 s |
| CRITICAL | 2 | 1 | 3 | 8 s |
| OK after that HARD problem | 0 | 1 | 1 | 8 s |

An OK following a SOFT problem stays SOFT for one recovery attempt. The next OK confirms it. [State tests](../../../agent/test/check_test.cc) cover both recoveries. [`scheduler_test.retry_interval_is_used_until_hard_then_check_interval`](../../../agent/test/scheduler_test.cc) uses a scripted check with shorter 3 s and 1 s intervals.

For this service, `_store_result_in_metrics_and_exemplars` adds `status`, `interval` and `runtime` to a resource identified by `host.name` and `service.name = Agent health`. `_check_handler` releases the active slot and `_insert_in_queue` advances the schedule. At a [flush point](README.md#otlp-export-contract), `_metric_sender` hands the batch to [`bireactor::write`](../../../agent/src/bireactor.cc) on the current stream. An early flush can happen inside result storage.

### Follow an event handler

[`check::calcul_status_confirmation`](../../../agent/src/check.cc) can also trigger handlers on a problem, retry, state change or recovery. Both the global and object switches must allow execution. `EnableEventHandler` with both IDs zero updates the global switch. Other updates target the host and service IDs. A new snapshot resets overrides.

`_run_event_handler` submits the global command first, then the object's command. `_run_command` decrypts and expands state, state type and attempt macros. [`scheduler::_run_event_handler`](../../../agent/src/scheduler.cc) builds a one-shot check with a no-op executor. These checks take priority over scheduled work and use the same concurrency budget. They skip timeperiods, release their slot on completion and produce no nested handlers, recurring schedule or OTLP result.

## Add a native check

Use `health` as the portable example. To add a new check, follow its registration through the files below. A new argument on an existing check usually needs only parsing, measurement, help, documentation and tests.

1. **Choose a base class.** Compare [`check_health.hh`](../../../agent/inc/com/centreon/agent/check_health.hh) and [`check_health.cc`](../../../agent/src/check_health.cc) for a direct `check` subclass. [`native_check_base<N>`](../../../agent/inc/com/centreon/agent/native_check_base.hh) supports a single snapshot of counters. [`native_check_cpu<N>`](../../../agent/inc/com/centreon/agent/native_check_cpu_base.hh) compares two CPU snapshots. Keep OS-specific collectors in the matching native tree.
2. **Separate input from computation.** Validate `args` in the constructor. Health uses `common::threshold`, then `compute` returns a status and fills output and perfdata. Test with fabricated data. Follow the [argument and metric rules](../../conventions/cma.md#native-checks) for new labels. `interval` and `runtime` are existing pack names.
3. **Complete asynchronously.** Start with `if (!_start_check(timeout)) return;` as in `check_health::start_check`. Capture the run index when starting, keep the object alive and deliver the captured index to `on_completion` on success or failure. [`check_network::_on_timeout`](../../../agent/native_windows/src/check_network.cc) shows how to cancel a pending measurement.
4. **Register the JSON name.** Include the header in [`scheduler.cc`](../../../agent/src/scheduler.cc) and add a branch beside `health` in `default_check_builder`. Guard both the include and the branch for a platform-only check. Assign `result` so the shared timeout handling still runs. The existing branch passes the full constructor arguments shown below.
5. **Expose and test it.** Add the source and test to the appropriate lists, wire `help(std::ostream&)` into each supported executable and document the arguments, defaults and example in [the native check notes](agent-doc.md#native-checks).

```cpp
result = std::make_shared<check_health>(
    io_context, logger, first_start_expected, service, *args, conf,
    std::move(handler), stat, credentials_decrypt,
    std::move(event_handler_executor));
```

| Where to register | Portable example | Platform examples |
|---|---|---|
| [Production CMake](../../../agent/CMakeLists.txt) | `SRC_COMMON` contains `check_health.cc` | `SRC_LINUX` or `SRC_WINDOWS` for one platform. `${NATIVE_SRC}/check_cpu.cc` selects one of two implementations in `SRC_COMMON`. |
| [Test CMake](../../../agent/test/CMakeLists.txt) | `SRC_COMMON` contains `check_health_test.cc` | The Linux and Windows branches of `SRC` add [Linux CPU](../../../agent/test/check_linux_cpu_test.cc), [Windows CPU](../../../agent/test/check_windows_cpu_test.cc) or [Windows network](../../../agent/test/check_network_test.cc). |
| Command help | Both entry points call `check_health::help` | [Linux `main`](../../../agent/src/main.cc) and [Windows `show_help`](../../../agent/src/main_win.cc) list the checks they support. |

## Verify the change

From the repository root, after [Linux configuration with testing enabled](../../../agent/AGENTS.md#commands), build the two targets and run a focused set. Replace the health suite with your new suite when testing a new check.

```bash
cmake --build build --target centagent ut_agent
(
  set -e
  cd build
  tests/ut_agent --gtest_filter='check_health_test.*:check_test.timeout:check_test.nagios_confirmation_*'
  tests/ut_agent --gtest_filter='scheduler_test.*custom_timeout*:scheduler_test.correct_output_examplar'
  tests/ut_agent --gtest_filter='scheduler_test.non_utf8_metric_name_and_unit:scheduler_test.retry_interval_is_used_until_hard_then_check_interval'
)
```

The health suite exercises calculation. The scheduler's `build_native_check` helper exercises real JSON dispatch with `cpu_percentage`. `correct_output_examplar` checks the resource, status and timing. It does not check every exemplar label. Contract work also needs [peer tests](../../../engine/tests/opentelemetry/agent_check_result_builder_test.cc).

After [Robot setup](../../../tests/README.md#getting-started), run the [health and reload case](../../../tests/broker-engine/cma.robot) and [invalid-argument case](../../../tests/broker-engine/cma2.robot) in the integration environment.

```bash
cd tests
export GRPC_ENABLE_FORK_SUPPORT=0
robot -d results/health -t BEOTEL_CENTREON_AGENT_CHECK_HEALTH broker-engine/cma.robot
robot -d results/invalid -t BEOTEL_INVALID_CHECK_COMMANDS_AND_ARGUMENTS broker-engine/cma2.robot
```

The first case checks a CPU service and a health service, then changes the health thresholds through Engine reloads. The second expects CRITICAL for an unknown check and an invalid health range. For handler changes, compare `BEOTEL_CENTREON_AGENT_EVENT_HANDLER` and `BEOTEL_REVERSE_CENTREON_AGENT_EVENT_HANDLER` in `cma.robot`.

Use the [CMA readiness checklist](../../testing.md#before-marking-a-cma-pull-request-ready) for full coverage. Linux does not compile Windows checks or `filter_test.cc`. See [Windows unit jobs](../../../.github/workflows/monitoring-agent.yml) and the [Windows Robot suite list](../../../.github/workflows/windows-agent-robot-test.yml).
