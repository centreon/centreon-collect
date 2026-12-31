# After a state change

[Engine at a glance](README.md) · [From startup to shutdown](engine-startup.md) · [The life of a check](engine-checks.md) · [Interfaces](engine-interfaces.md) · [Threads, lifetimes and failures](engine-internals.md) · [OpenTelemetry module](opentelemetry.md) · [Reference](engine-doc.md)

**In short.** Once a result has been turned into a state, Engine decides what follows: whether to notify contacts (filtered by downtimes, acknowledgements, flapping, periods and delays), whether to run event handlers and obsessive commands, and whether a flexible downtime starts. Notifications, event handlers and obsessive commands run **synchronously** on the loop, each with its own timeout. Downtimes, comments and acknowledgements change those decisions and are kept in the retention file.

```mermaid
flowchart TD
    R["Result handled<br/>(engine-checks)"] --> D["Pending flexible downtime?<br/>start it"]
    D --> F["Flapping detection<br/>(after the handlers for SOFT results)"]
    F --> N["notify(): filters, escalations,<br/>contacts"]
    N --> H["Event handlers<br/>global, then object"]
    H --> O["Obsessive command<br/>OCSP / OCHP"]
    O --> B["Status to Broker"]
```

## Notifications

`notifier::notify` is called on **every** result of a HARD problem or a recovery, not only on a state change. Re-notification has no timer of its own: each new result is a chance to notify again. A service problem is notified only while its host is UP: when the host is down, only the host notifies. A notification goes through, in order:

1. Global `enable_notifications` and the object's notifications flag.
2. Not in a downtime (a service is also in downtime when its host is).
3. Inside the object's `notification_period`.
4. Not flapping.
5. A HARD state. A volatile service stops here: every result of a problem is notified, skipping the filters below.
6. Not acknowledged.
7. A problem state allowed by the object's notification options.
8. The first notification waits `first_notification_delay` × `interval_length` after the HARD change.
9. Notification dependencies allow it.
10. Re-notification only after `notification_interval` × `interval_length` (0 = no re-notification of the same problem; a new HARD change notifies again).

A **recovery** is sent only if a problem notification was sent before; when it is refused because of a downtime, flapping, a SOFT state, the period or `recovery_notification_delay`, a later result retries it. `send_recovery_notifications_anyways` ignores the period; outside the period it then also skips the downtime, flapping, HARD and delay checks. Contacts still apply their own filters.

Other types: acknowledgement, flapping start, stop and disabled, downtime start, end and cancelled, and custom (`SEND_CUSTOM_SVC_NOTIFICATION`), each with its own simpler filters.

**Contacts.** If one or more escalations apply (by notification number, escalation period), only their contact groups are notified, with the shortest escalation interval; otherwise the object's contacts and contact groups. Each contact then applies its own switch, notification period and state options. A recovery goes only to the current recipients that also received the problem notification.

**Execution.** For each contact and each notification command: macros (including `$NOTIFICATIONTYPE$`, `$NOTIFICATIONNUMBER$`), the [whitelist](engine-doc.md#command-whitelist), then the command runs through `my_system_r` with `notification_timeout` (default 30 s). The loop waits for it. The notification number counts problem notifications and is reset by a recovery.

Engine sends no Broker event per notification; the log line `SERVICE NOTIFICATION:` (with `log_notifications`) reaches Broker as a log entry.

**Where in the code**
- `engine/src/notifier.cc`: `notifier::notify`, `_is_notification_viable_normal`, `_is_notification_viable_recovery`, `get_contacts_to_notify`
- `engine/src/notification.cc`: `notification::execute`; `engine/src/escalation.cc`: `escalation::is_viable`
- `engine/src/contact.cc`: `contact::should_be_notified`; `engine/src/service.cc`, `engine/src/host.cc`: `notify_contact`
- `engine/src/utils.cc`: `my_system_r`

## Event handlers and obsessive commands

- **When.** A service handler runs on a HARD change, on each SOFT problem retry, on a recovery, and on every problem result of a volatile service. A host handler runs on a host state change.
- **What.** The global handler (`global_service_event_handler`, `global_host_event_handler`), then the object's own handler. Needs `enable_event_handlers` and the object's handler flag.
- **How.** Synchronously, through `my_system_r` with `event_handler_timeout` (default 30 s), after the whitelist check. A timeout is logged as a warning.
- **Monitoring-agent objects.** Engine never runs handlers of a CMA host or service: the agent runs them, and only if it said it manages event handlers; otherwise nobody runs them ([CMA event handlers](../agent/cma-checks.md#event-handlers)).
- **Obsessive commands.** With `obsess_over_services` / `obsess_over_hosts` (off by default) and the object's obsess flag, `ocsp_command` / `ochp_command` run after each result, synchronously (`ocsp_timeout`, `ochp_timeout`, default 15 s).

**Where in the code**
- `engine/src/service.cc`: `service::handle_service_event`, `service::obsessive_compulsive_service_check_processor`
- `engine/src/sehandlers.cc`: `handle_host_event`, `run_global_*_event_handler`, `obsessive_compulsive_host_check_processor`

## Downtimes

```mermaid
stateDiagram-v2
    [*] --> Scheduled: schedule_downtime
    Scheduled --> InEffect: fixed: start_time reached
    Scheduled --> Pending: flexible: object OK at start
    Pending --> InEffect: state change between start and end
    Pending --> [*]: end_time passed, never started
    InEffect --> [*]: fixed: end_time / flexible: start + duration
    Scheduled --> [*]: deleted (cancelled)
    InEffect --> [*]: deleted (cancelled)
```

- **Creation.** External commands (`SCHEDULE_SVC_DOWNTIME`, `SCHEDULE_HOST_DOWNTIME`, group variants) or enginerpc. Refused when start ≥ end or end is past; duration is capped at 366 days. A downtime on a service also covers its anomaly-detection services.
- **Fixed** downtimes start at `start_time` and end at `end_time`. **Flexible** ones start at `start_time` if the object already has a problem, otherwise at its first state change (SOFT included) before `end_time`, and last `duration`.
- **Triggered** downtimes have no start event of their own: their parent starts them. `SCHEDULE_AND_PROPAGATE_HOST_DOWNTIME` also schedules one on each child host (independent, or triggered by the parent with the `TRIGGERED` variant).
- **Effect.** While in effect, the object's downtime depth is above 0: problem, recovery and custom notifications stop. A downtime-start notification goes out before the depth is raised, and an end or cancelled notification when it drops back to 0.
- **Traces.** A downtime comment is added while it exists; Broker gets add, start, stop (normal or cancelled) and delete events. Downtimes are saved in the retention file and restored with their ids.

**Where in the code**
- `engine/src/downtimes/downtime_manager.cc`: `schedule_downtime`, `check_pending_flex_service_downtime`, `check_for_expired_downtime`
- `engine/src/downtimes/service_downtime.cc`, `host_downtime.cc`: `subscribe`, `handle`, `unschedule`
- `engine/src/commands/commands.cc`: `schedule_and_propagate_downtime`

## Comments and acknowledgements

- **Comments** are of four kinds: user, downtime, flapping, acknowledgement. Engine creates the last three itself (non-persistent, except acknowledgement comments when asked). A comment can expire. Broker gets add and delete events.
- **Acknowledgements** (`ACKNOWLEDGE_SVC_PROBLEM`, enginerpc) are refused on an OK or UP object. They stop normal notifications, optionally send an acknowledgement notification, and add a comment.
  - **Normal**: removed at the next state change.
  - **Sticky**: kept until the object recovers.
  - An `acknowledgement_timeout` per object can expire them.

**Where in the code**
- `engine/src/comment.cc`; `engine/src/commands/commands.cc`: `acknowledge_service_problem`, `acknowledge_host_problem`, `remove_service_acknowledgement`
- `engine/src/service.cc`: `check_for_expired_acknowledgement`

## Flapping

- **History.** Each object keeps its last 21 states. Every change in that history counts, newer changes weighing more (0.75 for the oldest, 1.25 for the newest); the result is a percentage of state change.
- **Decision.** At or above the high threshold the object starts flapping (if its state is not OK, or it already flaps); below the low threshold it stops; in between nothing changes. Thresholds: per object `low_flap_threshold` / `high_flap_threshold`, otherwise the global ones (defaults 20 % and 30 %).
- **Switches.** Global `enable_flap_detection` (off by default), per-object `flap_detection_enabled`, and `flap_detection_options` (which states count).
- **Effect.** A flapping comment, a flapping-start notification, and no problem or recovery notifications while it lasts; flapping stop sends a flapping-stop notification, then a recovery if due. Detection runs before notifications, so the change that starts flapping is not notified.

**Where in the code**
- `engine/src/service.cc`: `service::check_for_flapping`, `set_flap`, `clear_flap`, `handle_flap_detection_disabled`; `engine/src/host.cc`: `host::check_for_flapping`
- `engine/src/flapping.cc` (global enable and disable)
