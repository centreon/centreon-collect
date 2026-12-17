# Centreon Monitoring Agent reference {#mainpage}

[CMA at a glance](README.md) · [From startup to shutdown](cma-startup.md) · [The life of a check](cma-checks.md) · [From measurement to Engine](cma-results.md) · [Scheduler, threads, lifetimes and failures](cma-internals.md)

**In short.** Lookup material: every local setting, every native check, where the sources live, how to add a check and how to test a change. For how the agent behaves, start from [CMA at a glance](README.md).

## Configuration

These settings are read once at startup ([how](cma-startup.md#local-configuration)). Linux reads them from the JSON file, Windows from the registry key `HKLM\SOFTWARE\Centreon\<service name>`. Everything else comes from Engine in each configuration snapshot.

| Key | Default | Meaning |
|---|---|---|
| `endpoint` | required | Direct mode: Engine address `host:port`. Reversed mode: local listening address. |
| `host` | machine host name | Host name sent to Engine and used as `host.name` in results |
| `host_template` | `OS-Linux-Centreon-Monitoring-Agent-custom` (Linux), `OS-Windows-Centreon-Monitoring-Agent-custom` (Windows) | Host template announced to Engine |
| `reversed_grpc_streaming` | `false` | `true`: Engine connects to the agent |
| `second_max_reconnect_backoff` | `60` | Upper bound of gRPC's reconnect backoff, in seconds |
| `max_message_length` | `4` | Largest gRPC message, in MiB |
| `encryption` | `no` | `full`, `insecure` or `no` (plain text, stops after one hour) |
| `public_cert`, `private_key` | none | Certificate and key files |
| `ca_certificate` (JSON alias `ca`) | none | CA certificate file |
| `ca_name` (JSON alias `ca_common_name`) | none | Expected server name, overriding the endpoint host; used only with `encryption: insecure` |
| `fingerprint` | none | SHA-256 fingerprint of the CA, for CA bootstrap (direct mode) |
| `token` | none | A JWT. Direct mode: sent to Engine on every call except the CA bootstrap fetch, in the `authorization` header (with TLS as call credentials, in plain text through an interceptor). Reversed mode: **required**, the token Engine must present; without it every connection is refused. |
| `log_type` | `stdout` (Linux), `event-log` (Windows) | `stdout`, `file`, or `event-log` on Windows |
| `log_level` | `info` | spdlog level name |
| `log_file` | none | Log file when `log_type` is `file` |
| `log_max_file_size`, `log_max_files` | `0` | Rotation: size in MiB and number of files; no rotation when either is 0 |
| `custom_check_file` | none | File of local command definitions used by `custom` checks, watched for changes |

JSON aliases are mutually exclusive with their canonical key; the registry knows canonical names only. Install inputs: [JSON template](../../../agent/conf/centagent.json.in), [registry example](../../../agent/conf/centagent.reg), [Linux installer](../../../agent/installer/scripts_linux/install_cma.sh), [Windows installer](../../../agent/installer/installer.iss.in), [silent install](../../../agent/installer/install_cma.ps1).

### Local custom commands

Set `custom_check_file` to the path of the [sample INI file](../../../agent/conf/custom_check.ini) for this example. It defines `check_echo` as `/usr/bin/echo "$ARG2$ $ARG1$"`. The following `Service.command_line` resolves to a plugin that prints `second first` on Linux.

```json
{"check":"custom","args":{"name":"check_echo","ARG1":"first","ARG2":"second"}}
```

[`check_custom`](../../../agent/src/check_exec.cc) resolves that name and substitutes the arguments at construction. [`config::read_custom_checks`](../../../agent/inc/com/centreon/agent/config.hh) keeps the last good definitions on reload failure. After a successful edit, the next Engine snapshot rebuilds checks with the new definitions. See [`config.custom_check_command_refreshed_after_reload`](../../../agent/test/config_test.cc).

## Native checks

A native command uses a JSON `check` name and optional `args`. [`default_check_builder`](../../../agent/src/scheduler.cc) selects the implementation. The [extension guide](#extending-the-agent) shows the current constructor arguments, timeout handling, CMake lists and tests. The following notes describe existing names used by Monitoring Connectors, including `OS-Linux-Centreon-Monitoring-Agent` and `OS-Windows-Centreon-Monitoring-Agent`. Plugin return codes follow the [Nagios guidelines](https://nagios-plugins.org/doc/guidelines.html#AEN41).

| Check | Platform | What it measures | Source |
|---|---|---|---|
| `health` | Linux, Windows | Intervals and runtimes of the agent's own checks | [`check_health.cc`](../../../agent/src/check_health.cc) |
| `cpu_percentage` | Linux, Windows | CPU usage, total and per core | [`native_check_cpu_base.cc`](../../../agent/src/native_check_cpu_base.cc), platform `check_cpu.cc` |
| `custom` | Linux, Windows | Runs a command from `custom_check_file` as a plugin | [`check_exec.cc`](../../../agent/src/check_exec.cc) |
| `storage` | Windows | Used or free space per drive | [`drive_size.cc`](../../../agent/src/drive_size.cc), [`check_drive_size.cc`](../../../agent/native_windows/src/check_drive_size.cc) |
| `uptime` | Windows | Time since boot | [`check_uptime.cc`](../../../agent/native_windows/src/check_uptime.cc) |
| `memory` | Windows | Physical, swap and virtual memory | [`check_memory.cc`](../../../agent/native_windows/src/check_memory.cc) |
| `service` | Windows | State of Windows services | [`check_service.cc`](../../../agent/native_windows/src/check_service.cc) |
| `network` | Windows | Traffic, errors and state per interface | [`check_network.cc`](../../../agent/native_windows/src/check_network.cc) |
| `counter` | Windows | Any Performance Data Helper (PDH) counter | [`check_counter.cc`](../../../agent/native_windows/src/check_counter.cc) |
| `tasksched` | Windows | Task Scheduler tasks | [`check_sched.cc`](../../../agent/native_windows/src/check_sched.cc) |
| `files` | Windows | Files in a directory tree: size, dates, version, line count | [`check_files.cc`](../../../agent/native_windows/src/check_files.cc) |
| `eventlog_nscp` | Windows | Windows Event Log entries, NSClient++-style filters | [`check_event_log.cc`](../../../agent/native_windows/src/check_event_log.cc) |
| `process_nscp` | Windows | Processes, NSClient++-style filters | [`check_process.cc`](../../../agent/native_windows/src/check_process.cc) |

Every check prints its arguments, defaults and an example with `centagent --help` (Linux lists `cpu_percentage` and `health`; Windows lists every native check). The sections below explain the checks whose behaviour is not obvious from their arguments.


### Check health

[`health`](../../../agent/src/check_health.cc) reads the latest interval and runtime per command from the snapshot's shared `checks_statistics`. The first measurement can return UNKNOWN if no command has completed yet. Optional `warning-interval`, `critical-interval`, `warning-runtime` and `critical-runtime` are ranges in seconds, disabled when omitted. The `interval` and `runtime` metrics are maxima. See the [worked example](cma-checks.md#receiving-a-configuration).

### CPU sampling

[`cpu_percentage`](../../../agent/src/native_check_cpu_base.cc) takes a snapshot at start and another on a timer. The timer targets the earlier of the next expected start and the effective timeout deadline. If more than a second remains, it subtracts one second. For a 30 s timeout and a next start 60 s away, the measurement lasts about 29 s.

```json
{"check":"cpu_percentage","args":{"cpu-detailed":true,"warning-average":"80","critical-average":"90"}}
```

By default, `cpu-detailed` is false. Usage metrics include `cpu.utilization.percentage` and `0#core.cpu.utilization.percentage`. Detailed mode distinguishes counters, for example `0~user#core.cpu.utilization.percentage` and `used#cpu.utilization.percentage`. The `warning-core` and `critical-core` arguments apply to individual cores. `warning-average` and `critical-average` apply to the aggregate.

#### Native check CPU (Linux version)

[Linux CPU](../../../agent/native_linux/src/check_cpu.cc) reads `/proc/stat`. Detailed counters include user, nice, system, idle, I/O wait, interrupts, soft interrupts, steal, guest and guest nice. [`proc_stat_file_test`](../../../agent/test/check_linux_cpu_test.cc) uses sample data for detailed and summary output.

#### Native check CPU (Windows version)

[Windows CPU](../../../agent/native_windows/src/check_cpu.cc) uses `NtQuerySystemInformation` by default. It subtracts idle time from kernel time and reports deferred procedure call (DPC) time separately without adding it again to the total. Set `use-nt-query-system-information` to false to use Performance Data Helper counters. [`native_check_cpu_windows_test`](../../../agent/test/check_windows_cpu_test.cc) exercises both methods.

### Check drive size

The `storage` command is registered on Windows. A filesystem query can stall on an unreachable network drive. [`check_drive_size`](../../../agent/src/drive_size.cc) queues a request for `drive_size_thread`. The worker calls `os_fs_stats` and posts the result to `_completion_handler` on Asio. [Windows startup](../../../agent/src/main_win.cc) selects the [OS implementation](../../../agent/native_windows/src/check_drive_size.cc) and stops the worker after `run()`. [Storage tests](../../../agent/test/drive_size_test.cc) can supply sample data on both platforms.

### About filters

The Windows Event Log and process checks support NSClient++-style expressions. Filtering has two stages.

1. [`filter::create_filter`](../../../agent/src/filter.cc) parses a tree of comparisons and logical operators. The [Boost.Parser grammar](../../../agent/src/filter_rules.cc) uses explicit `bp::ws` tokens to separate words. Its result types match constructors on the [filter nodes](../../../agent/inc/com/centreon/agent/filter.hh).
2. `apply_checker` binds each comparison to an accessor for a concrete `testable` object. A disabled child is skipped when combining predicates. For debugging, call `set_logger` on the root and enable TRACE to see individual decisions.

![Example of a filter tree](pictures/filter_example.png)

[Filter tests](../../../agent/test/filter_test.cc) cover numeric comparisons, quoted values, lists, operator combinations and escaped paths. The [Boost.Parser cheat sheet](https://www.boost.org/doc/libs/1_87_0/doc/html/boost_parser/cheat_sheet.html) explains the grammar operators.

### Event log

[`eventlog_nscp`](../../../agent/native_windows/src/check_event_log.cc) subscribes to Windows events. [`event_container::_subscription_callback`](../../../agent/native_windows/src/event_log/container.cc) receives events outside the Asio loop. The container protects shared data with a mutex.

The primary filter selects events. Critical matches take precedence over warnings. The container retains only timestamps for OK events. A time condition such as `written > -60m` can expire, so the check also evaluates filters on retained events. The [raw and stored event representations](../../../agent/native_windows/inc/com/centreon/agent/event_log/data.hh) need different accessors. Boost.Flyweight shares repeated strings.

The check translates named output placeholders to positional formatting arguments. [`event_comparator`](../../../agent/native_windows/src/event_log/uniq.cc) groups events by `unique-index` to avoid repeating equivalent details. See the [filter](../../../agent/test/check_event_log_filter_test.cc) and [grouping](../../../agent/test/check_event_log_uniq_test.cc) tests.

### Process log

[`process_nscp`](../../../agent/native_windows/src/check_process.cc) builds a field mask from the requested filters and output so that each scan reads only the needed process data. The [process container](../../../agent/native_windows/src/process/process_container.cc) updates process states, including hung processes. The check then computes status, text and performance data. See the [process tests](../../../agent/test/check_process_test.cc).

### Network interfaces (Windows)

[`network`](../../../agent/native_windows/src/check_network.cc) calls `GetIfTable2Ex` twice using the [CPU sampling window](#cpu-sampling). It divides counter deltas by elapsed time on a steady clock. It reports inbound and outbound traffic in bits per second, percentage of link speed, errors and discards per second, and operational state.

- **Identity.** The snapshots match interfaces by LUID because an index can be reused. A new interface waits until it has a baseline. If a counter decreases, the check uses the count since reset.
- **Selection.** NDIS filter interfaces repeat adapter counters and are skipped. `physical-only` defaults to true and tests `ConnectorPresent`, which includes adapters exposed by a hypervisor. `HardwareInterface` can remain set on removed adapters. `filter-name`, `exclude-name`, `filter-description` and `exclude-description` use case-insensitive RE2 full matches on UTF-8 text.
- **Thresholds.** Unknown or zero speed suppresses percentage metrics and their thresholds. Numeric thresholds use `common::threshold`. `warning-state` and `critical-state` match lower-case IF-MIB names such as `up`, `down` and `dormant`. A pattern matching no state is a configuration error.
- **Output.** Critical problems precede warnings. A healthy summary counts interfaces by state. Per-interface details follow.

[Network tests](../../../agent/test/check_network_test.cc) feed fabricated `MIB_IF_ROW2` rows to `network_snapshot` and compare snapshots with `compute`. A mock `measure` exercises asynchronous completion and failure. The [Robot network case](../../../tests/broker-engine/cma.robot) exercises the Windows agent in the WSL setup.

## Source layout and build

[`agent/CMakeLists.txt`](../../../agent/CMakeLists.txt) builds `centagent_lib` and the platform executable. The portable core stays C++17-compatible. Windows builds with C++20. Linux links `libgcc` and `libstdc++` statically. CMA uses shared libraries and generated contracts without including Engine or Broker sources.

`SRC_COMMON` includes the selected platform's `agent_info.cc` and `check_cpu.cc`. `SRC_LINUX` adds `config.cc`. `SRC_WINDOWS` adds `config_win.cc`, filters and Windows checks. Both builds generate agent and OTLP sources under `agent/src/`, including `SRC_PB_OTEL`. Linux also orders the build after `pb_open_telemetry_lib`. Template implementations such as `native_check_base.cc`, `native_check_cpu_base.cc` and `filter_rules.cc` are included by their instantiating sources. See [build and test commands](#testing-a-change).

## Extending the agent

Use `health` as the portable example. To add a new check, follow its registration through the files below. A new argument on an existing check usually needs only parsing, measurement, help, documentation and tests.

1. **Choose a base class.** Compare [`check_health.hh`](../../../agent/inc/com/centreon/agent/check_health.hh) and [`check_health.cc`](../../../agent/src/check_health.cc) for a direct `check` subclass. [`native_check_base<N>`](../../../agent/inc/com/centreon/agent/native_check_base.hh) supports a single snapshot of counters. [`native_check_cpu<N>`](../../../agent/inc/com/centreon/agent/native_check_cpu_base.hh) compares two CPU snapshots. Keep OS-specific collectors in the matching native tree.
2. **Separate input from computation.** Validate `args` in the constructor. Health uses `common::threshold`, then `compute` returns a status and fills output and perfdata. Test with fabricated data. Follow the [argument and metric rules](../../conventions/cma.md#native-checks) for new labels. `interval` and `runtime` are existing pack names.
3. **Complete asynchronously.** Start with `if (!_start_check(timeout)) return;` as in `check_health::start_check`. Capture the run index when starting, keep the object alive and deliver the captured index to `on_completion` on success or failure. [`check_network::_on_timeout`](../../../agent/native_windows/src/check_network.cc) shows how to cancel a pending measurement.
4. **Register the JSON name.** Include the header in [`scheduler.cc`](../../../agent/src/scheduler.cc) and add a branch beside `health` in `default_check_builder`. Guard both the include and the branch for a platform-only check. Assign `result` so the shared timeout handling still runs. The existing branch passes the full constructor arguments shown below.
5. **Expose and test it.** Add the source and test to the appropriate lists, wire `help(std::ostream&)` into each supported executable and document the arguments, defaults and example in [the native check notes](#native-checks).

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

## Testing a change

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
