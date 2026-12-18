# Threads, lifetimes and failures

[Engine at a glance](README.md) · [From startup to shutdown](engine-startup.md) · [The life of a check](engine-checks.md) · [After a state change](engine-notifications.md) · [Interfaces](engine-interfaces.md) · [OpenTelemetry module](opentelemetry.md) · [Reference](engine-doc.md)

**In short.** Engine's objects are touched by the main loop, and by the reload thread while the loop waits for it. Other threads (process I/O, enginerpc, the command pipe, modules) never change them directly: they queue a check result for the reaper or a task for `command_manager`, and the loop runs it. Objects live in static maps of shared pointers owned by the configuration appliers. Plugin failures become UNKNOWN results; an exception that escapes a check event stops Engine.

## Threads

| Thread | What runs there | How it reaches the loop |
|---|---|---|
| **Main thread** | `events::loop`: timed events, reaper, notifications, handlers, appliers, `broker_*()` | — |
| **`g_io_context` pool** (`common::pool`) | Plugin and connector I/O and completion, `cbmod`/Broker I/O, timers of modules | `checker::finished` (queue under `_mut_reap`) |
| **enginerpc** (gRPC sync server threads) | `engine_impl::*` | `command_manager::enqueue`, then wait on the future |
| **Command pipe worker** (`externalcmd.so`) | Reads `command_file` | `external_command_buffer`, drained on the loop; passive results executed on the worker |
| **OpenTelemetry module** (gRPC) | OTLP and agent streams | `command_manager::enqueue`; the task then builds the result on the loop ([module](opentelemetry.md#threads-and-locks)) |
| **Reload** (`std::async`) | `apply_conf`: parse and apply | The loop waits for it |

```mermaid
flowchart LR
    IO["g_io_context pool<br/>plugins, connectors"] -->|"checker::finished"| RQ["Result queue<br/>_mut_reap"]
    RPC["enginerpc threads"] -->|"enqueue task"| CM["command_manager<br/>_queue_m"]
    OT -->|"enqueue task"| CM
    FIFO["Command pipe worker"] -->|"push"| EB["external_command_buffer"]
    RQ -->|"reaper event"| L["Main loop"]
    CM -->|"execute()"| L
    EB -->|"EVENT_COMMAND_CHECK"| L
```

- **Pool size.** Set by `pool_size` of the Broker module configuration, read when `cbmod` is created; 0 (the default) means the number of cores, at least 3. The pool only grows.
- **When `command_manager` runs.** On idle passes of the loop, when a due check could not start, and after a check event if the last run is more than 5 s old. Never after a high-priority event. An enginerpc call waits for one of these moments, and for the whole duration of a reload.
- **The apply lock.** Each loop pass holds `applier::state::lock()` (`_apply_lock`), sleep included; the apply of a configuration takes the same lock. Since the loop waits for the reload anyway, the lock mainly orders the loop against threads that read objects.
- **Rule.** Touch Engine objects only on the loop (or in the appliers, during a reload); from any other thread, enqueue a task ([threading conventions](../../conventions/engine.md#threading)). The two thread-safe external commands are the exception that breaks it ([known deviations](../../conventions/engine.md#known-deviations--do-not-copy)).

**Where in the code**
- `engine/src/events/loop.cc`: `loop::_dispatching`
- `common/src/pool.cc`: `pool::set_pool_size`; `broker/core/src/config/applier/init.cc`
- `engine/src/command_manager.cc`: `enqueue`, `execute`, `is_execution_overdue`
- `engine/src/checks/checker.cc`: `finished`, `add_check_result_to_reap`, `reap`
- `engine/src/configuration/applier/state.cc`: `lock`, `unlock`, `_processing`

## Object lifetimes

```mermaid
flowchart TB
    AP["Appliers<br/>configuration/applier"] -->|"insert, erase"| MAPS["Static maps<br/>host::hosts, service::services,<br/>commands, connectors, timeperiods..."]
    MAPS --> S["service"]
    S -.->|"weak_ptr"| H["host"]
    S -->|"shared_ptr"| CMD["check command"]
    CR["check_result<br/>in checker queues"] -.->|"raw notifier*"| S
    S -->|"~notifier: checker::forget"| CR
```

- **Owners.** Hosts, services, commands, connectors, timeperiods, contacts, comments and downtimes live in static maps of `shared_ptr` (`host::hosts`, `hosts_by_id`, `service::services`, `services_by_id`...). Only appliers insert and erase. The maps have no lock: they are safe because appliers run while the loop does not.
- **Links.** Pointers between objects (check period, event handler, a service's host as `weak_ptr`) are set in `resolve_object` and rebuilt on each reload.
- **A removed host or service.** When its last reference goes, its destructor calls `checker::forget`; the next reap drops its pending results. A result that arrives later for an unknown command id is dropped with a warning.
- **A running plugin of a removed service** is not killed unless its command object is destroyed too (`~raw_v2` kills its running processes).

**Where in the code**
- `engine/src/host.cc`, `engine/src/service.cc` (static maps); `engine/src/configuration/applier/*.cc`
- `engine/src/notifier.cc`: `notifier::~notifier`; `engine/src/checks/checker.cc`: `forget`
- `engine/src/commands/raw_v2.cc`: `raw_v2::~raw_v2`

## Failure handling

| Failure | Behaviour | Seen as |
|---|---|---|
| Plugin exceeds its timeout | Process killed | UNKNOWN "(Process Timeout)" |
| Plugin cannot be started | WARN "Service check command execution failed" | UNKNOWN "(Execute command failed)" |
| Plugin crashes or exits with a code outside 0–3 | — | UNKNOWN |
| Command refused by the whitelist | Not run | UNKNOWN with the whitelist message |
| Connector process dies | Restarted at once; pending queries re-sent; a 1 s timer fails expired ones | UNKNOWN "(Process Timeout)" for expired queries |
| Exception while handling one result | Logged, next result handled | That result lost |
| Exception in a check event | Leaves the loop: Engine logs `Error:` and exits with status 1 | Engine stops |
| Exception in a `command_manager` task | Stored in the task's future: lost if nobody waits, rethrown in the enginerpc thread otherwise | — |
| Exception in a `g_io_context` handler | CRITICAL "catch in io_context run"; that pool thread ends and is not replaced | Fewer I/O threads |
| Invalid configuration on reload | `Cannot apply new configuration`; previous configuration re-applied | — |
| Unreadable retention file at start | Logged; Engine starts without retained state | States reset |
| Invalid `engine-context.json` | Logged; previous keys kept | — |

**Where in the code**
- `engine/src/commands/raw_v2.cc`: `_on_complete`; `common/process/src/process.cc`
- `engine/src/commands/connector.cc`: `_on_process_end`, `_timeout_timer_handler`
- `engine/src/checks/checker.cc`: `reap`; `engine/src/main.cc` (outer `catch`)
- `engine/src/configuration/applier/state.cc`: `apply`
