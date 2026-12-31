# From startup to shutdown

[Engine at a glance](README.md) · [The life of a check](engine-checks.md) · [After a state change](engine-notifications.md) · [Interfaces](engine-interfaces.md) · [Threads, lifetimes and failures](engine-internals.md) · [OpenTelemetry module](opentelemetry.md) · [Reference](engine-doc.md)

**In short.** At start, Engine parses `centengine.cfg` and its object files into one protobuf `State`, starts enginerpc, reads the retention file, then applies the configuration: live objects are created, retained states restored, checks scheduled and NEB modules loaded. Only then does it create `cbmod`, the Broker bridge, and enter its loop. A reload (SIGHUP or `RESTART_PROGRAM`) parses everything again and applies only the differences; nothing restarts. SIGTERM ends the loop, saves retention and unloads the modules.

## Startup

```mermaid
sequenceDiagram
    participant M as main (main thread)
    participant P as parser
    participant R as enginerpc
    participant A as applier::state
    participant L as events::loop
    M->>M: options, loggers, io_context pool
    M->>P: parse centengine.cfg and object files
    M->>M: merge -c JSON files, read poller ids
    M->>R: start gRPC server (rpc_listen_address, grpc_port)
    M->>M: parse retention file (errors only logged)
    M->>A: first apply (objects, retention, scheduling, modules)
    M->>M: status data, downtimes, cbmod created
    M->>L: run() until shutdown
```

1. **Options.** `-c`/`--extended-config` (repeatable), `-f`/`--config-file` or a positional path, `-v` (verify), `-s` (test scheduling), `-x` (skip circular path checks), `-k` (generate the CMA CA and key), `-D`, `-V`, `-h`.
2. **Parse.** `configuration::parser::parse` reads everything into one `State`, then the extended JSON files are merged over it ([extended configuration](engine-doc.md#extended-configuration)).
3. **Broker configuration.** `broker_module_cfg_file` must be set, or Engine exits. Poller ids are read from it now, because the first apply needs them before `cbmod` exists.
4. **enginerpc** starts listening, before anything is applied.
5. **Retention** (`state_retention_file`) is parsed now and applied during the first apply. A parse error is only logged.
6. **Signals.** SIGHUP asks for a reload, SIGTERM for a shutdown, SIGPIPE is ignored.
7. **Modules.** Each `broker_module` line is registered (loaded later, during the first apply).
8. **First apply** (below). It loads the modules at its end.
9. **Status and Broker.** Status data and downtimes are initialised, then `cbmod` is created. It is created this late on purpose, so that the configuration is not sent to Broker twice. Then the event loop starts on the main thread.

An exception anywhere in this sequence logs `Error: ...` and Engine exits with status 1 (Broker hears nothing: `cbmod` does not exist yet).

**Where in the code**
- `engine/src/main.cc`: `main`
- `common/engine_conf/parser.cc`: `parser::parse`; `engine/src/configuration/extended_conf.cc`
- `engine/src/retention/parser.cc`; `engine/src/utils.cc`: `setup_sighandler`, `sighandler`

## Applying a configuration

The same code applies the first configuration and every reload. It compares the new `State` with the current one (`pb_config`) and changes only what differs.

```mermaid
flowchart TD
    A["Expand templates<br/>per object type"] --> D["Diff with pb_config<br/>added, modified, removed"]
    D --> L["Take _apply_lock"]
    L --> G["Logging, globals, macros"]
    G --> O["Each object type in order:<br/>modify, remove, add, then resolve links"]
    O --> R["First apply only:<br/>restore retention"]
    R --> S["Schedule checks<br/>(new and changed objects)"]
    S --> K["Reload credentials key,<br/>copy globals to pb_config,<br/>reload whitelist"]
    K --> F{"First apply?"}
    F -->|yes| N["Load NEB modules,<br/>PROCESS_START"]
    F -->|no| RL["Reload logging, cbmod,<br/>NEB modules"]
```

- **Order of object types:** timeperiods, connectors, commands, contacts, contact groups, severities, tags, hosts, host groups, services, anomaly detections, service groups, then dependencies and escalations. Links between objects are resolved after the objects exist.
- **Within a type:** modifications first, then removals, then additions.
- **Keys that cannot change on reload:** `broker_module`, `broker_module_directory`, `command_file`, `external_command_buffer_slots`, `use_timezone`. A change logs a warning and is ignored until restart.
- **On failure.** At first load, the exception ends Engine. On a reload, Engine logs `Cannot apply new configuration` and, if the failure happened while applying objects, applies the saved previous configuration again. A failure while expanding or diffing leaves everything as it was.
- **Retention** is applied only at the first load: program globals, comments, downtimes, contacts, hosts, services. It is skipped if `retain_state_information` is off. Saved next-check times are applied only with `use_retained_scheduling_info` (off by default), and the scheduler then spreads every first check again from now anyway ([first checks](engine-checks.md#scheduling-the-first-checks)).

**Where in the code**
- `engine/src/configuration/applier/state.cc`: `applier::state::apply`, `_processing`, `_expand`, `_apply` (per type), `lock`
- `engine/src/configuration/applier/*.cc`: one applier per object type (`add_object`, `modify_object`, `remove_object`, `resolve_object`)
- `engine/src/retention/applier/state.cc`; `engine/src/configuration/applier/scheduler.cc`: `scheduler::apply`

## Reload

```mermaid
sequenceDiagram
    participant S as SIGHUP or RESTART_PROGRAM
    participant L as events::loop (main thread)
    participant T as reload task
    S->>L: sighup = true
    L->>L: reopen log files
    L->>T: std::async(apply_conf)
    T->>T: parse cfg_main again, merge -c files
    T->>T: applier::state::apply (diff only)
    Note over L,T: the loop waits for the whole reload
    T-->>L: reloading = false
```

- **Triggers.** SIGHUP, or the external commands `RESTART_PROGRAM` and `RESTART_PROCESS`, which schedule an event that only sets `sighup`. There is no re-exec: a restart command is a reload.
- **What is re-read.** The main file and every object file, the extended JSON files, `engine-context.json` and the whitelist. The retention file is **not** re-read: the live state of hosts and services is kept, and only changed objects are touched. Only the external command `READ_STATE_INFORMATION` re-reads and re-applies it at runtime.
- **After the apply.** Object changes have already been sent to Broker by the appliers. Logging is reapplied, `cbm->reload()` tells Broker the new configuration is loaded, and each NEB module gets its reload call ([OpenTelemetry module](opentelemetry.md#lifecycle)).
- **Blocking.** The reload is started with `std::async`, but the future is destroyed at the end of its block, so the loop waits until the reload ends. Each loop iteration also takes the apply lock. A known limit of the current design ([README](README.md#known-limits-of-the-current-design)).
- **A failing reload** logs `Error: ...` and Engine continues with the previous or restored configuration.

**Where in the code**
- `engine/src/events/loop.cc`: `apply_conf`, `loop::_dispatching`
- `engine/src/events/timed_event.cc` (`EVENT_PROGRAM_RESTART`); `engine/src/commands/commands.cc`: `cmd_signal_process`

## Retention and status files

| File | Written | Read |
|---|---|---|
| `state_retention_file` (`retention.dat`) | Every `retention_update_interval` minutes (`EVENT_RETENTION_SAVE`, only with `retain_state_information`), at shutdown, on `SAVE_STATE_INFORMATION` | Once, at start |
| `status_file` (`status.dat`) | Every `status_update_interval` seconds (`EVENT_STATUS_SAVE`) | Never by Engine; removed at shutdown |

The retention file holds program settings, hosts, services, contacts, comments and downtimes. Its keys are a contract with the next Engine, possibly of another version ([conventions](../../conventions/engine.md#retention)).

**Where in the code**
- `engine/src/retention/dump.cc`: `dump::save`; `engine/src/retention/parser.cc`
- `engine/src/configuration/applier/scheduler.cc`: `_apply_misc_event`
- `engine/src/statusdata.cc`, `engine/src/xsddefault.cc`

## Shutdown

SIGTERM, or `SHUTDOWN_PROGRAM` / `SHUTDOWN_PROCESS`, sets `sigshutdown`. The loop checks it at the top of each iteration and leaves; it also leaves when no event is scheduled at all.

1. Broker is told the loop ended and the process is shutting down.
2. Retention is saved and `status.dat` removed.
3. enginerpc stops.
4. `cleanup`: the checker stops, connectors are stopped, commands cleared, NEB modules unloaded.
5. Loggers flush, `cbmod` is destroyed, the asio context stops.

**Where in the code**
- `engine/src/main.cc` (end of `main`); `engine/src/utils.cc`: `cleanup`
- `engine/src/nebmods.cc`: `neb_unload_all_modules`

## Verify and test modes

- **`-v`** parses and applies the configuration (without the `-c` JSON files, retention, scheduling or `broker_module` lines; modules of `broker_module_directory` can still be loaded), prints the object counts, warnings and errors, and exits with 1 if there was any error.
- **`-s`** parses (without the `-c` JSON files), reads retention, applies with scheduling, prints the scheduling summary and exits.

**Where in the code**
- `engine/src/main.cc` (`verify_config`, `test_scheduling` branches); `engine/src/configuration/applier/state.cc` (scheduling summary)
