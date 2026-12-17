# Centreon Monitoring Agent documentation {#mainpage}

Start with the [CMA architecture](README.md) for deployment, connection modes, ownership and review guidance. For a change to a check, [trace a result](cma-checks.md) or [add a native check](cma-checks.md#add-a-native-check). This page explains scheduling and individual collectors.

## Configuration

The [local settings](README.md#local-configuration) identify the host and endpoint. Engine supplies `MessageToAgent.config` over gRPC. Each [`AgentConfiguration`](../../../agent/proto/agent.proto) replaces the previous snapshot. The scheduler starts empty and builds checks when the snapshot arrives on the Asio event loop.

Set `custom_check_file` to the path of the [sample INI file](../../../agent/conf/custom_check.ini) for this example. It defines `check_echo` as `/usr/bin/echo "$ARG2$ $ARG1$"`. The following `Service.command_line` resolves to a plugin that prints `second first` on Linux.

```json
{"check":"custom","args":{"name":"check_echo","ARG1":"first","ARG2":"second"}}
```

[`check_custom`](../../../agent/src/check_exec.cc) resolves that name and substitutes the arguments at construction. [`config::read_custom_checks`](../../../agent/inc/com/centreon/agent/config.hh) keeps the last good definitions on reload failure. After a successful edit, the next Engine snapshot rebuilds checks with the new definitions. See [`config.custom_check_command_refreshed_after_reload`](../../../agent/test/config_test.cc).

## Scheduler

### Predict the first starts

[`scheduler::update`](../../../agent/src/scheduler.cc) groups services by the smaller of their normal and retry intervals. It visits groups in ascending order, taking the last remaining service in each group per pass. This interleaves frequent and infrequent checks.

For four services, suppose the group keys are 60, 60, 120 and 180 seconds. The smallest key divided by four gives a 15 s gap. If the scheduler sets up the first slot at 12:00:01, these are the **expected** times.

| Visit | Group | Expected start |
|---|---|---|
| First service drawn from the 60 s group | 60 s | 12:00:01 |
| First service drawn from the 120 s group | 120 s | 12:00:16 |
| First service drawn from the 180 s group | 180 s | 12:00:31 |
| Remaining service from the 60 s group | 60 s | 12:00:46 |

The first expected start is one second after setup to separate results around a reload. The gap is computed in whole milliseconds with a 10 ms floor. A default 60 s retry interval can put a service with a much longer normal interval in the 60 s group.

### Explain a late start

The gap above spaces first starts. A separate timer step controls how often the scheduler looks for work. For a gap of `D` milliseconds, `update` starts with `D / 2 + rand() % (D / 10)` using integer division. It reduces the step by a tenth while any group interval leaves a remainder over 5 s. This is why a test should allow timing tolerance.

[`_waiting_check_queue`](../../../agent/inc/com/centreon/agent/scheduler.hh) is an `absl::btree_map` indexed by slot. A timer tick can launch several due checks if capacity permits. [`_start_waiting_check`](../../../agent/src/scheduler.cc) handles event handlers, concurrency and timeperiods. [Timeperiod tests](../../../agent/test/check_timeperiod_test.cc) include deferral and the force-check exception.

After completion, [`increment_start_expected_to_after_min_timepoint`](../../../agent/inc/com/centreon/agent/check.hh) advances the appropriate absolute schedule. For a 60 s normal interval, a check expected at 12:00:01 that finishes HARD at 12:00:05 still targets 12:01:01. `_insert_in_queue` searches forward for a free slot. A change between HARD and SOFT switches schedules. See [retry and recovery examples](cma-checks.md#read-the-result).

## Native checks

A native command uses a JSON `check` name and optional `args`. [`default_check_builder`](../../../agent/src/scheduler.cc) selects the implementation. The [extension guide](cma-checks.md#add-a-native-check) shows the current constructor arguments, timeout handling, CMake lists and tests. The following notes describe existing names used by Monitoring Connectors, including `OS-Linux-Centreon-Monitoring-Agent` and `OS-Windows-Centreon-Monitoring-Agent`. Plugin return codes follow the [Nagios guidelines](https://nagios-plugins.org/doc/guidelines.html#AEN41).

### Check health

[`health`](../../../agent/src/check_health.cc) reads the latest interval and runtime per command from the snapshot's shared `checks_statistics`. The first measurement can return UNKNOWN if no command has completed yet. Optional `warning-interval`, `critical-interval`, `warning-runtime` and `critical-runtime` are ranges in seconds, disabled when omitted. The `interval` and `runtime` metrics are maxima. See the [worked example](cma-checks.md#from-configuration-to-a-check-object).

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
