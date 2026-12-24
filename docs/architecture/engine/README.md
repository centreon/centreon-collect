# Engine architecture

Component file of [`ARCHITECTURE.md`](../../../ARCHITECTURE.md). Conventions: [`../conventions/global.md`](../../conventions/global.md), then [`../conventions/engine.md`](../../conventions/engine.md). Tests: [`../testing.md`](../../testing.md).

**In short.** Centreon Engine (binary `centengine`) is the poller scheduler, a fork of Nagios 3. It reads the poller configuration, schedules host and service checks, runs them (plugins, connectors, monitoring agents), computes states (HARD/SOFT), sends notifications, runs event handlers and keeps downtimes, comments, acknowledgements and retention. Everything that changes Engine objects runs on one loop on the main thread. Every state change is written to Broker through `cbmod`, Broker code linked into the process.

| Page | Main sections |
|---|---|
| This page | [What Engine does](#what-engine-does) · [Components](#components-and-runtime-flow) · [Where to look](#where-to-look) · [Scope](#scope) · [Layout and build](#layout-and-build) · [Threading model](#threading-model) · [Contracts](#contracts) · [Configuration](#configuration) · [Logging](#logging) · [Security model](#security-model) · [Owner's agreement](#changes-that-need-the-owners-agreement-first) · [Known limits](#known-limits-of-the-current-design) |
| [From startup to shutdown](engine-startup.md) | [Startup](engine-startup.md#startup) · [Applying a configuration](engine-startup.md#applying-a-configuration) · [Reload](engine-startup.md#reload) · [Retention and status files](engine-startup.md#retention-and-status-files) · [Shutdown](engine-startup.md#shutdown) |
| [The life of a check](engine-checks.md) | [The loop](engine-checks.md#the-loop-and-timed-events) · [First checks](engine-checks.md#scheduling-the-first-checks) · [Next check](engine-checks.md#scheduling-the-next-check) · [Running a check](engine-checks.md#running-a-check) · [Reaping](engine-checks.md#reaping-and-computing-the-state) · [Freshness](engine-checks.md#freshness-and-orphaned-checks) |
| [After a state change](engine-notifications.md) | [Notifications](engine-notifications.md#notifications) · [Event handlers](engine-notifications.md#event-handlers-and-obsessive-commands) · [Downtimes](engine-notifications.md#downtimes) · [Comments and acknowledgements](engine-notifications.md#comments-and-acknowledgements) · [Flapping](engine-notifications.md#flapping) |
| [Interfaces](engine-interfaces.md) | [Events to Broker](engine-interfaces.md#events-to-broker) · [External commands](engine-interfaces.md#external-commands) · [enginerpc](engine-interfaces.md#enginerpc) · [NEB modules](engine-interfaces.md#neb-modules) · [Files](engine-interfaces.md#files) |
| [Threads, lifetimes and failures](engine-internals.md) | [Threads](engine-internals.md#threads) · [Object lifetimes](engine-internals.md#object-lifetimes) · [Failure handling](engine-internals.md#failure-handling) |
| [OpenTelemetry module](opentelemetry.md) | [Metrics to a check result](opentelemetry.md#from-metrics-to-a-check-result) · [Talking to agents](opentelemetry.md#talking-to-agents) · [Configuration](opentelemetry.md#configuration) |
| [Reference](engine-doc.md) | [Command whitelist](engine-doc.md#command-whitelist) · [Extended configuration](engine-doc.md#extended-configuration) · [Encrypted macros](engine-doc.md#encrypted-macros) |

## What Engine does

```mermaid
flowchart LR
    W["Centreon Web<br/>(via Gorgone)"] -->|"*.cfg files"| E["centengine"]
    W -->|"external commands,<br/>enginerpc"| E
    E -->|"plugins"| P["Monitored hosts"]
    E <-->|"gRPC: configuration,<br/>results"| A["Monitoring agents (CMA)"]
    E -->|"BBDO events<br/>(cbmod, same process)"| B["Broker"]
    E -->|"notification commands"| C["Contacts"]
```

The path of one check, from its event to the next one: [the life of a check](engine-checks.md).


## Where to look

| Question | Page |
|---|---|
| How does Engine start, reload, stop? What survives a restart? | [From startup to shutdown](engine-startup.md) |
| When will a check run? Why is it late? How is HARD/SOFT decided? | [The life of a check](engine-checks.md) |
| Why was (or wasn't) a contact notified? How do downtimes and acknowledgements work? | [After a state change](engine-notifications.md) |
| What does Engine send to Broker? Which external commands and RPCs exist? | [Interfaces](engine-interfaces.md) |
| Which thread runs what, who owns objects, what happens on failure? | [Threads, lifetimes and failures](engine-internals.md) |
| How do Telegraf and monitoring-agent results reach Engine? | [OpenTelemetry module](opentelemetry.md) |
| Whitelist, extended configuration, encrypted macros | [Reference](engine-doc.md) |

## Scope

| Zone | Path | Notes |
|---|---|---|
| Core | `engine/src/`, `engine/inc/com/centreon/engine/` | Scheduler, objects, checks, notifications, retention, macros, external command implementations |
| Nagios compatibility | `engine/src/compatibility/`, `engine/inc/compatibility/` | C headers (`*.h`) and globals kept for NEB modules |
| Configuration model | `common/engine_conf/` (`state.proto`, `parser.cc`, `*_helper.cc`) | Owned by Engine, compiled as `centreon_engine_conf`; also parsed by Broker `unified_sql` (`broker/unified_sql/src/stream_sql.cc`) |
| Configuration appliers | `engine/src/configuration/applier/`, `engine/src/configuration/{whitelist,extended_conf}.cc` | Turn a `configuration::State` into live objects |
| Modules | `engine/modules/external_commands/` (`externalcmd.so`), `engine/modules/opentelemetry/` (`libopentelemetry.so`) | Loaded by `broker_module=` lines through the NEB loader |
| CMA side of the OpenTelemetry module | `engine/modules/opentelemetry/**/centreon_agent/` | Governed by the [CMA architecture](../agent/README.md) and [`cma.md`](../../conventions/cma.md), not by this file |
| gRPC API | `engine/enginerpc/` (`engine.proto`, `engine_impl.cc`, `enginerpc.cc`) | Contract used by `ccc` and the Robot tests |
| Broker bridge | `engine/src/broker.cc`, `engine/inc/com/centreon/engine/broker.hh`; `broker/neb/` (`cbmod`) | Engine fills BBDO events; `cbmod` is Broker code |
| Tests | `engine/tests/` (`ut_engine`), `tests/engine/`, `tests/broker-engine/` (except `cma*`), `tests/resources/Engine.py` | See [`../testing.md`](../../testing.md) |
| Packaging | `packaging/centreon-collect/centreon-engine*.yaml`, `selinux/centreon-engine/`, `engine/scripts/`, `engine/conf/` | |

Engine depends on `common/`, `clib/`, `bbdo/` and on `broker/neb` + `broker/core` headers for `cbmod` (`engine/CMakeLists.txt` adds both include directories and links `cce_core` to `cbmod`). It reaches the agent through `agent.proto` only.

**Reference code for new work:** `command_manager.cc`, `commands/raw_v2.cc`, `commands/otel_connector.cc`, `configuration/whitelist.cc`, the protobuf appliers in `configuration/applier/`, `enginerpc/engine_impl.cc`. **Legacy, not a model:** the Nagios-derived GPL files (`commands/commands.cc`, `commands/processing.cc`, `events/`, `macros/`, `nebmods.cc`, `compatibility/`, `retention/`, `xsddefault.cc`), the `engine_logger(...) <<` stream logging and the `engine_error() <<` exceptions.

## Layout and build

```
engine/
├─ src/, inc/com/centreon/engine/   core (cce_core) + main.cc (centengine)
│   ├─ configuration/applier/        State → live objects, reload
│   ├─ checks/  commands/            checker (reaper), raw_v2, connector, forward, otel_connector
│   ├─ events/                       timed events and main loop
│   ├─ downtimes/ retention/ macros/ logging/ broker/ (NEB loader)
│   └─ compatibility/                Nagios C API
├─ modules/external_commands/        externalcmd.so: command file (FIFO) reader
├─ modules/opentelemetry/            libopentelemetry.so: OTLP server, Telegraf, CMA
├─ enginerpc/                        engine.proto, gRPC service
├─ tests/                            ut_engine (gtest)
├─ precomp_inc/precomp.hh            precompiled header
└─ conf/, scripts/, doc/
```

| Target | Kind | Defined in |
|---|---|---|
| `cce_core` | static library (shared with `WITH_SHARED_LIB`) | `engine/CMakeLists.txt`, sources in `FILES` extended by each `src/*/CMakeLists.txt` |
| `centengine` | executable (`main.cc`, `ENABLE_EXPORTS` so that modules resolve Engine symbols) | `engine/CMakeLists.txt` |
| `centenginestats` | executable | `engine/CMakeLists.txt` |
| `enginerpc`, `cerpc` | static libraries (service, generated code) | `engine/enginerpc/CMakeLists.txt` |
| `externalcmd`, `opentelemetry` | shared modules, installed in `lib64/centreon-engine/` | `engine/modules/*/CMakeLists.txt` |
| `centreon_engine_conf` | shared library (Linux only) | `common/engine_conf/CMakeLists.txt` |
| `ut_engine`, `rpc_client_engine`, `bin_connector_test_run` | tests (`WITH_TESTING`, not with `ONLY_ROBOT_CMA`) | `engine/tests/CMakeLists.txt` |
| `simumod` | test NEB module (`WITH_SIMU`) | `engine/src/simumod/` |

- Every source is listed by hand: core files in `engine/CMakeLists.txt` or the `src/<dir>/CMakeLists.txt` of their directory (`PARENT_SCOPE` lists), tests in `ut_sources` of `engine/tests/CMakeLists.txt`. A file not listed is not built.
- `WITH_DEBUG_CONFIG` adds pointer consistency checks after each apply (`applier::state::_check_*`); developers only.
- `engine.proto` is generated into the build tree; `agent.proto` (into `centreon_agent/`) and the OTLP `metrics_service` gRPC stub are generated into `modules/opentelemetry/src/`; the OTLP message classes come from `pb_open_telemetry_lib` (`bbdo/`).

## Components and runtime flow

| Component | Files | Role |
|---|---|---|
| Entry point | `src/main.cc` | Options, parse, enginerpc, retention, first apply (loads the modules), `cbm`, loop, retention on exit ([startup](engine-startup.md)) |
| Main loop | `events/loop.cc`, `events/timed_event.cc` | Two time-ordered lists of `timed_event` (high: housekeeping, low: checks), one event per pass; reload; drains `command_manager` ([the loop](engine-checks.md#the-loop-and-timed-events)) |
| Scheduling | `configuration/applier/scheduler.cc`, `service.cc`, `host.cc` | Initial spreading, next check after each result ([scheduling](engine-checks.md#scheduling-the-first-checks)) |
| Check execution | `checkable.cc`, `service::run_async_check`, `host::run_async_check`, `commands/` | Macros, whitelist, then `command::run`: `raw_v2` (process on `g_io_context`), `forward` to a `connector` or to an `otel_connector` ([running a check](engine-checks.md#running-a-check)) |
| Result reaping | `checks/checker.cc` | `finished()` (any thread) queues results under `_mut_reap`; `reap()` (`EVENT_CHECK_REAPER`) hands them to `handle_async_check_result` on the loop |
| State computation | `service::handle_async_check_result`, `host::process_check_result_3x` | Attempts, HARD/SOFT, reachability, flapping (Nagios 3 semantics) |
| Notifications, handlers | `notifier.cc`, `notification.cc`, escalations, `sehandlers.cc` | Run synchronously on the loop ([after a state change](engine-notifications.md)) |
| Downtimes, comments, acks | `downtimes/downtime_manager.cc`, `comment.cc`, `notifier` | Scheduled and expired by timed events; mirrored in Broker |
| Retention and status | `retention/`, `statusdata.cc`, `xsddefault.cc` | `retention.dat` read at start, written periodically and at shutdown; `status.dat` |
| External commands | `commands/processing.cc`, `commands/commands.cc`, `modules/external_commands/` | FIFO worker → `external_command_buffer` → executed on the loop ([external commands](engine-interfaces.md#external-commands)) |
| Command queue | `command_manager.cc` | `std::packaged_task` queue executed by the loop; used by enginerpc and the OpenTelemetry module |
| Broker bridge | `broker.cc` | `broker_*()` build legacy `neb::*` or protobuf `neb::pb_*` events (`cbm->use_protobuf()`) and `cbm->write()` them ([events to Broker](engine-interfaces.md#events-to-broker)) |
| NEB modules | `nebmods.cc`, `broker/loader.cc`, `broker/handle.cc` | `dlopen` of `broker_module` entries (a `cbmod.so` entry is refused), callback registry |

## Threading model

The Nagios core is single-threaded ([ADR-0004](../../adr/engine/0004-keep-engine-state-on-the-main-loop.md)): objects (`host::hosts`, `service::services`, timeperiods, commands, downtimes, comments) and `pb_config` are touched from the main loop, which holds `applier::state::lock()` during each pass. Other threads hand their work over: the `g_io_context` pool (size from `pool_size` of the Broker module configuration; 0 = cores, at least 3) queues check results with `checker::finished`; enginerpc and the OpenTelemetry module enqueue `std::packaged_task`s in `command_manager`; the external command worker fills `external_command_buffer`, except the two `thread_safe` commands (`PROCESS_SERVICE_CHECK_RESULT`, `PROCESS_HOST_CHECK_RESULT`) that it executes itself. A reload runs through `std::async`, but the loop waits for it. Details: [threads](engine-internals.md#threads).

## Contracts

| Contract | Files | Consumers |
|---|---|---|
| BBDO events written by Engine | `engine/src/broker.cc`, `bbdo/neb.proto`, `bbdo/events.hh`, `broker/neb/inc/com/centreon/broker/neb/internal.hh` | Broker (`unified_sql`, `lua`, `bam`, ...) of any supported version |
| enginerpc | `engine/enginerpc/engine.proto` (package `com.centreon.engine`, service `Engine`) | `ccc`, `tests/resources/Engine.py` (stubs from `tests/init-proto.sh`), `engine/tests/enginerpc/client.cc` |
| NEB API | `nebcallbacks.hh`, `nebstructs.hh`, `nebmodules.hh`, `inc/compatibility/*.h` | `externalcmd.so`, `libopentelemetry.so`, third-party modules |
| Configuration syntax | `common/engine_conf/state.proto` and the parser | Files generated by Centreon Web, deployed by Gorgone; Broker `unified_sql` parses the same files |
| External commands | `processing.cc` names and argument order | Centreon Web, Gorgone, scripts writing to `centengine.cmd` |
| Retention file | `retention/dump.cc`, `retention/*.cc` setters | The next Engine, possibly of another version; unknown keys are ignored |
| CMA and OTLP | `engine/modules/opentelemetry/**/centreon_agent/` | See the [CMA architecture](../agent/README.md) and [OpenTelemetry module](opentelemetry.md) |

`event_broker_options` (bit mask in `broker.hh`) filters which `broker_*()` send anything (`broker_bench` and the `broker_agent_*` functions ignore it). `cbm` is null during `-s` runs and until `main` creates it after the first apply; most `broker_*()` check it, but `broker_bench`, `broker_agent_stats` and `broker_agent_unknown_host` do not.

## Configuration

- **Read.** `configuration::parser::parse` (`common/engine_conf/parser.cc`) reads `centengine.cfg`, its `cfg_file`/`cfg_dir` and `resource_file`s into one `configuration::State` protobuf. Keys are mapped by protobuf reflection: key name = field name, aliases in the helper's correspondence table, special parsing in `hook()`, defaults in `_init()`, object checks in `check_validity()`. Templates are resolved in the parser. An unknown global key is logged at ERROR and ignored.
- **Extend.** `-c file.json` (repeatable) merges a JSON `State` over the parsed one at start and on each reload ([extended configuration](engine-doc.md#extended-configuration)).
- **Apply and reload.** `applier::state::apply` diffs the new `State` with `pb_config` and applies only the changes, under `_apply_lock`; retention is applied at the first load only. `SIGHUP` or a restart command re-parses everything. Broker modules, module directory, command file, external command buffer size and `use_timezone` cannot change on reload (warning). Details: [applying a configuration](engine-startup.md#applying-a-configuration), [reload](engine-startup.md#reload).
- **Verify.** `centengine -v` parses and applies without retention, scheduling or modules, prints the counts and exits with 1 on any error.

## Logging

- spdlog loggers from `common/log_v2` (`log_v2::load("centengine")`), held in globals set by `init_loggers()`: `checks_logger`, `commands_logger`, `config_logger`, `downtimes_logger`, `eventbroker_logger`, `events_logger`, `external_command_logger`, `functions_logger`, `macros_logger`, `neb_logger`, `notifications_logger`, `process_logger`, `runtime_logger`, `otl_logger`. Levels per logger come from `log_level_<name>` in `centengine.cfg`; output from `log_v2_logger` (`file` or syslog) and `log_file`.
- With `log_v2_enabled` (default), a `broker_sink_mt` at INFO is attached to every Engine logger except `neb`: INFO and above also go to Broker as log entries (the Centreon event log).
- The legacy `engine_logger(type, verbosity) <<` stream (`logging/logger.hh`, clib `logging::engine`) is still called next to most spdlog calls; it only writes when `log_legacy_enabled` is set (default off).

## Security model

Engine runs as `centreon-engine` on the poller and executes commands built from a configuration written by the central server.

- **Command whitelist.** YAML/JSON rules in `/etc/centreon-engine-whitelist` and `/usr/share/centreon-engine/whitelist.conf.d` (`whitelist::reload`). When rules exist, checks, notifications, event handlers and obsess commands run only if their processed command line matches (`checkable::command_is_allowed_by_whitelist`); a separate rule set applies to CMA commands ([ADR-0003](../../adr/engine/0003-select-allowlists-by-execution-host.md)).
- **Process execution.** `raw_v2` splits the command line with `common::process::parse_cmd_line` and starts it through `common::process`; macros are also exported as environment variables (`enable_environment_macros`).
- **Secrets in macros.** `$USERn$` come from `resource_file`. With a valid `engine-context.json`, a macro value starting with `encrypt::` is decrypted (AES-256, `credentials_decrypt`) at macro resolution (`macros/grab_value.cc`), `raw::` is stripped. Processed command lines therefore contain plain-text secrets.
- **Local interfaces.** The command FIFO (`command_file`) and enginerpc both accept unauthenticated commands. enginerpc listens with `InsecureServerCredentials` on `rpc_listen_address` (default `localhost`) and `grpc_port` (random in 50000–50999 when 0).
- **CMA CA.** `centengine -k` generates a self-signed CA and key for agent TLS (`main.cc::gen_cma_key`).

## Changes that need the owner's agreement first

Ask before writing code for:

- a change to `state.proto` semantics or the `.cfg` syntax (Centreon Web, Gorgone and Broker `unified_sql` depend on it), to external command names or arguments, or to the retention file keys;
- a change to `engine.proto`, to a BBDO event sent by `broker.cc`, or to the NEB API;
- a change to the loop, the reload sequence, `checker`, HARD/SOFT computation, notification or downtime logic;
- a new thread, a new access to Engine objects outside the loop, a new `vcpkg.json` dependency;
- anything in the security model above;
- a change under `common/engine_conf/` or elsewhere in `common/` (shared code), or in `broker/neb/` (`cbmod`, owned by Broker).

## Known limits of the current design

- The loop polls: when idle it sleeps `sleep_time`, so queued tasks and results wait up to that delay.
- The reload is started with `std::async`, but the future is destroyed at the end of its block: the loop waits for the whole reload, and the "Already reloading" branch is never reached.
- Engine includes and links Broker code (`cbmod`); a change in `broker/neb` rebuilds and can break Engine.
- Configuration is held twice: `pb_config` and the legacy globals copied by `applier::globals`. The protobuf setters in `applier::state::_apply` list every global field by hand.
- Logging is duplicated (`engine_logger` stream and spdlog) in most legacy files.
- `broker.cc` keeps two encodings of each event (legacy BBDO and protobuf).
- enginerpc and the command FIFO have no authentication; whoever can reach them can run any external command.
- Notifications, event handlers and obsessive commands run synchronously on the loop (`my_system_r`), as do the parent checks of a host with `max_check_attempts` = 1: a slow command delays every other event.
- The reload blocks the loop, so `command_manager` tasks (enginerpc calls, monitoring-agent results) wait for its whole duration.
- An exception escaping a check event stops Engine; one escaping an `io_context` handler ends that pool thread for good.
