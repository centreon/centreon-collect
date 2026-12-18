# Interfaces

[Engine at a glance](README.md) · [From startup to shutdown](engine-startup.md) · [The life of a check](engine-checks.md) · [After a state change](engine-notifications.md) · [Threads, lifetimes and failures](engine-internals.md) · [OpenTelemetry module](opentelemetry.md) · [Reference](engine-doc.md)

**In short.** Engine talks to the outside in five ways. It writes events to Broker through `cbmod`, linked into the same process. It accepts external commands from a named pipe and from enginerpc, a gRPC API without authentication. It loads NEB modules (`externalcmd.so`, `libopentelemetry.so`). And it writes files: logs, `status.dat`, `retention.dat`.

```mermaid
flowchart LR
    W["Centreon Web, Gorgone,<br/>scripts"] -->|"[ts] CMD;args"| FIFO["Command pipe<br/>externalcmd.so"]
    CCC["ccc, Robot tests"] -->|"gRPC Engine service"| RPC["enginerpc"]
    FIFO --> E["Engine loop"]
    RPC -->|"command_manager"| E
    E -->|"broker_*()"| CB["cbmod<br/>(Broker code, same process)"]
    CB -->|"BBDO"| B["Broker"]
    E --> F["centengine.log,<br/>status.dat, retention.dat"]
    E <-->|"NEB API"| M["NEB modules<br/>externalcmd, opentelemetry"]
```

## Events to Broker

Every change Broker must know about goes through a `broker_*()` function of `engine/src/broker.cc`. It builds an event and calls `cbm->write()`. `cbmod` is Broker code linked into Engine: it pushes the event into Broker's muxer in the same process, and Broker's own outputs send it on (BBDO to the central Broker).

| Family | Functions | Sent when |
|---|---|---|
| Instance | `broker_program_state` | Loop start (instance running, then the whole initial configuration) and loop end |
| Program status | `broker_program_status` | Every `instance_heartbeat_interval` seconds (default 30) |
| Host and service status | `broker_host_status`, `broker_service_status` | After results and attribute changes |
| Checks | `broker_host_check`, `broker_service_check` | Check processed |
| Downtimes, comments, acknowledgements | `broker_downtime_data`, `broker_comment_data`, `broker_acknowledgement_data` | Added, started, ended, removed |
| Configuration changes | `broker_adaptive_*`, `broker_custom_variable`, `broker_group`, `broker_group_member`, `broker_relation_data` | Object added, changed or removed (start and reload) |
| Logs | `broker_log_data`, `broker_log_data_legacy` | Log lines at INFO and above (the Centreon event log) |
| External commands | `broker_external_command` | Called before and after each external command; only some custom-variable changes produce an event for Broker |
| Agents | `broker_agent_stats`, `broker_agent_host_info`, `broker_agent_unknown_host` | From the OpenTelemetry module |

- **Two encodings.** With BBDO 3 (`cbm->use_protobuf()`), events are protobuf `pb_*`; otherwise legacy structures. Agent events exist only in protobuf.
- **Filtering.** Each function returns at once if `cbm` does not exist yet or if its bit is missing from `event_broker_options` (default: all bits). The agent and bench functions ignore the option.
- **At startup** `cbm` is created after the first apply, so nothing is sent before the loop starts; then the loop-start event sends the full configuration in one go. On reload, `cbm->reload()` sends a new instance configuration event.
- **Not sent.** Engine sends no event for state changes, notifications or flapping as such; Broker sees them through status, check and comment events.

Adding an event or field: [conventions](../../conventions/engine.md#adding-a-broker-event-or-field). Contract: [Broker architecture](../broker/README.md).

**Where in the code**
- `engine/src/broker.cc`, `engine/inc/com/centreon/engine/broker.hh` (`BROKER_*` bits)
- `broker/neb/src/cbmod.cc`: `cbmod::cbmod`, `cbmod::write`, `cbmod::reload`
- `engine/src/main.cc` (creation of `cbm`); `engine/src/statusdata.cc`: `update_program_status`

## External commands

```mermaid
sequenceDiagram
    participant C as Writer
    participant W as FIFO worker thread
    participant Q as external_command_buffer
    participant L as Engine loop
    C->>W: one command line, e.g. SCHEDULE_SVC_CHECK
    alt PROCESS_SERVICE_CHECK_RESULT or PROCESS_HOST_CHECK_RESULT
        W->>W: executed at once on the worker
    else any other command
        W->>Q: push (waits 250 ms while full)
        L->>Q: EVENT_COMMAND_CHECK: pop all
        L->>L: processing::execute
    end
```

- **The pipe.** `externalcmd.so` creates `command_file` as a FIFO if needed and reads it on its own thread (poll every 500 ms). Lines go to `external_command_buffer` (`external_command_buffer_slots`, default 4096).
- **Draining.** The loop empties the buffer on `EVENT_COMMAND_CHECK` (every `command_check_interval`; with the default −1, on each idle pass of the loop). The event reaches the module through the NEB callback `NEBCALLBACK_EXTERNAL_COMMAND_DATA`, so it needs the `BROKER_EXTERNALCOMMAND_DATA` bit of `event_broker_options`. `check_external_commands` (default on) turns it off.
- **Format.** `[timestamp] NAME;arg1;arg2...`. The name is looked up in `processing::_lst_command` (about 170 commands); an unknown name is logged, a name starting with `_` is a custom command with no action.
- **Thread-safe commands.** `PROCESS_SERVICE_CHECK_RESULT` and `PROCESS_HOST_CHECK_RESULT` run on the worker thread itself and so can be reaped before commands written earlier in the same tick. They read hosts and services without the loop's lock: a [known deviation](../../conventions/engine.md#known-deviations--do-not-copy).

| Family | Examples |
|---|---|
| Process | `RESTART_PROGRAM` (a reload), `SHUTDOWN_PROGRAM`, `SAVE_STATE_INFORMATION` |
| Global switches | `ENABLE_NOTIFICATIONS`, `START_EXECUTING_SVC_CHECKS`, `ENABLE_EVENT_HANDLERS` |
| Checks and results | `SCHEDULE_SVC_CHECK`, `SCHEDULE_FORCED_SVC_CHECK`, `PROCESS_SERVICE_CHECK_RESULT` |
| Downtimes, acknowledgements, comments | `SCHEDULE_SVC_DOWNTIME`, `ACKNOWLEDGE_SVC_PROBLEM`, `ADD_HOST_COMMENT` |
| Attributes | `CHANGE_CUSTOM_SVC_VAR`, `CHANGE_NORMAL_SVC_CHECK_INTERVAL`, `CHANGE_SVC_MODATTR` |
| Notifications | `ENABLE_SVC_NOTIFICATIONS`, `SEND_CUSTOM_SVC_NOTIFICATION` |

Names and argument order are a contract with Centreon Web and Gorgone ([adding a command](../../conventions/engine.md#adding-an-external-command)).

**Where in the code**
- `engine/modules/external_commands/src/utils.cc`: `open_command_file`, `command_file_worker_thread`; `src/main.cc`: `callback_external_command`
- `engine/src/commands/processing.cc`: `_lst_command`, `processing::execute`, `processing::is_thread_safe`
- `engine/src/commands/commands.cc`: `check_for_external_commands`, `cmd_*`

## enginerpc

A gRPC service `Engine` (`engine/enginerpc/engine.proto`, about 100 calls): read objects and counters, process passive results, add comments, acknowledgements and downtimes, schedule checks, change variables, toggle notifications, read statistics and change log levels.

- **Server.** Listens on `rpc_listen_address` (default `localhost`) and `grpc_port` (a random port in 50000–50999 when 0), with `InsecureServerCredentials`: no TLS, no authentication. It starts before the first apply.
- **Execution.** Most calls wrap their work in a `std::packaged_task`, enqueue it in `command_manager` and wait on its future: the work runs on the loop, serialized with everything else. `GetVersion` and `SendBench` answer directly. Passive-result calls answer OK as soon as the task is queued, before Engine has checked or processed the result.
- **Users.** `ccc` and the Robot tests (`tests/resources/Engine.py`).

**Where in the code**
- `engine/enginerpc/enginerpc.cc`, `engine/enginerpc/engine_impl.cc` (model: `engine_impl::GetStats`)
- `engine/src/command_manager.cc`: `command_manager::enqueue`, `command_manager::execute`

## NEB modules

- **Loading.** Each `broker_module=<path> <args>` line, plus every `*.so` of `broker_module_directory`, is loaded at the first apply. A module must export `__neb_api_version` = 3 and `nebmodule_init`; `nebmodule_deinit` is called at shutdown and `nebmodule_reload` after each reload. A line naming `cbmod.so` is refused: `cbmod` is linked into Engine.
- **Callbacks.** `neb_register_callback(type, handle, priority, function)`. Most callback types were replaced by `cbmod` and are commented out; today the only callback Engine fires is `NEBCALLBACK_EXTERNAL_COMMAND_DATA`, used by `externalcmd.so`.
- **Modules in the repository.** `externalcmd.so` (above), `libopentelemetry.so` ([OpenTelemetry module](opentelemetry.md)), and `simumod` (tests only, `WITH_SIMU`).

**Where in the code**
- `engine/src/broker/loader.cc`: `loader::add_module`, `load_directory`; `engine/src/broker/handle.cc`
- `engine/src/nebmods.cc`: `neb_load_all_modules`, `neb_reload_all_modules`, `neb_register_callback`, `neb_make_callbacks`
- `engine/inc/com/centreon/engine/nebcallbacks.hh`, `nebmodules.hh`

## Files

| File | Key | Content |
|---|---|---|
| Log | `log_file`, `log_v2_logger` (`file` or syslog), `log_level_<category>` | spdlog loggers; `cbmod` and Broker library logs go to the same file |
| Status | `status_file`, `status_update_interval` (default 60 s) | Current state of every object, for tools that read it |
| Retention | `state_retention_file`, `retention_update_interval` (default 60 min) | States, comments, downtimes kept across restarts ([retention](engine-startup.md#retention-and-status-files)) |
| Command pipe | `command_file` | Input, see above |

**Where in the code**
- `engine/src/xsddefault.cc`, `engine/src/retention/dump.cc`, `common/log_v2/`
- `engine/inc/compatibility/locations.h` (default file names)
