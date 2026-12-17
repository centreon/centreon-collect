# BA downtimes and inherited downtimes

This document explains how the BAM module of `Broker` follows the downtimes of services, KPIs and BAs, how a BA inherits a downtime from its KPIs, and what happens when `Engine` or `Broker` stops, restarts or reloads. It describes the behaviour after the fix of MON-212913 (plan, in French: [`doc/mon-212913-bam-downtime-plan-fr.md`](../mon-212913-bam-downtime-plan-fr.md)).

French version: [`inherited-downtimes-fr.md`](bam-inherited-downtimes-fr.md).

## 1. Overview

A BA is published in `Engine` as a virtual service `ba_<id>` of the host `_Module_BAM_<poller_id>`, where `poller_id` is the one of the central `cbd`. It can be in downtime for two reasons:

- **its own downtime**: a user set a downtime on the virtual service `ba_<id>`;
- **an inherited downtime**: the BA is configured as `inherit` and all its KPIs in error are in downtime. BAM then asks `Engine`, with an external command, to set a downtime on the virtual service.

```mermaid
flowchart LR
  subgraph Engine["Engine (poller)"]
    S1["service A"]
    S2["service B"]
    V["virtual service ba_1<br/>host _Module_BAM_1"]
    CB["cbmod"]
  end
  subgraph Broker["central cbd"]
    US["unified_sql<br/>(downtimes table)"]
    subgraph BAM["BAM module"]
      MS["monitoring_stream"]
      SB["service_book"]
      K1["KPI A"]
      K2["KPI B"]
      BA["BA 1"]
      RS["reporting_stream"]
    end
  end
  S1 & S2 & V --> CB
  CB -- "pb_downtime, pb_service_status,<br/>pb_instance, pb_instance_configuration" --> MS
  CB --> US
  MS --> SB
  SB -- "downtime_update()" --> K1 & K2
  SB -- "downtime_update()<br/>(downtimes set on the BA)" --> BA
  K1 & K2 -- "notify_parents_of_change()" --> BA
  BA -- "pb_inherited_downtime" --> MS
  MS -- "SCHEDULE_SVC_DOWNTIME /<br/>DEL_SVC_DOWNTIME_FULL" --> Engine
  BA & K1 & K2 -- "events" --> RS
```

## 2. The actors

| Actor | Role |
|---|---|
| `cbmod` (in `Engine`) | sends `Broker` the downtimes, the statuses and the state of the instance (`pb_instance` at stop and start, `pb_instance_configuration` at the end of loading) |
| `unified_sql` | writes the `downtimes` table of the storage database |
| `monitoring_stream` | entry point of BAM: converts BBDO 2 events (`bbdo2_to_bbdo3()`), gives them to `service_book`, turns the `pb_inherited_downtime` into external commands |
| `service_book` | keeps, **per service**, the list of running downtimes, the state of each `Engine` instance, and the downtimes BAM set; tells its listeners (KPIs, BAs) only when a service enters or leaves downtime |
| `kpi_service` | KPI of a service; only knows "my service is in downtime or not" |
| `ba` | BA; combines its own downtime and its inherited downtime, computes the inheritance, reconciles with `Engine` |
| `reporting_stream` | writes the BA and KPI events (`mod_bam_reporting_ba_events`…) read by the availability reports |

Files: `broker/bam/src/service_book.cc`, `ba.cc`, `kpi_service.cc`, `monitoring_stream.cc`, `broker/core/src/bbdo2_to_bbdo3.cc`.

## 3. The two downtime sources of a BA

```mermaid
flowchart TD
  O["_own_downtime<br/>(a downtime set on ba_1 runs)"] --> OR{"OR"}
  I["_inherited_downtime<br/>(BAM wants an inherited downtime)"] --> OR
  OR --> D["_in_downtime of the BA"]
  D -- "changed?" --> E["new BA event<br/>(reporting)"]
```

The two sources are kept apart: the end of the inherited downtime does not take the BA out of its own downtime, and the other way round (`ba::_update_in_downtime()`). The BA opens a new event only when the combination changes.

The inherited downtime BAM sets in `Engine` comes back to `Broker` as a downtime of the service `ba_1`. `service_book` recognizes it by its author (`Centreon Broker BAM Module`) and its comment (`Automatic downtime triggered by BA downtime inheritance`) and keeps it apart (`bam_downtimes`): it does **not** count as an own downtime of the BA. Otherwise the BA would count the same downtime twice and would stay in downtime until the removal comes back.

## 4. The inheritance rule

A BA in `inherit` computes its inherited downtime again each time one of its KPIs changes (`ba::_compute_inherited_downtime()`).

```mermaid
flowchart TD
  A["a KPI of the BA changes"] --> B{"BA in inherit?"}
  B -- no --> Z["nothing"]
  B -- yes --> C{"BA not OK<br/>and each KPI not OK<br/>in downtime?"}
  C -- "yes, no inherited<br/>downtime yet" --> D["inherited downtime = true"]
  C -- "no, an inherited<br/>downtime exists" --> F["inherited downtime = false"]
  C -- "no change" --> Z
  D --> G{"commands suspended?<br/>(central Engine stopped<br/>or starting)"}
  F --> G
  G -- no --> H["pb_inherited_downtime →<br/>SCHEDULE_SVC_DOWNTIME or<br/>DEL_SVC_DOWNTIME_FULL"]
  G -- yes --> I["no command:<br/>the reconciliation will do it"]
```

The commands sent by `monitoring_stream`:

- `SCHEDULE_SVC_DOWNTIME;_Module_BAM_<poller>;ba_<id>;<now>;4102444799;1;0;0;<author>;<comment>`: fixed downtime until 2099;
- `DEL_SVC_DOWNTIME_FULL;_Module_BAM_<poller>;ba_<id>;;;1;0;;<author>;<comment>`: removes the downtimes of this service with this author and this comment.

## 5. How `service_book` follows a downtime

Each `pb_downtime` received goes through `service_book::update()`. The service is in downtime only while its list is not empty: several overlapping downtimes are handled naturally.

```mermaid
flowchart TD
  A["pb_downtime received"] --> B{"service listened to<br/>by a KPI or a BA?"}
  B -- no --> Z["ignored"]
  B -- yes --> C{"author and comment<br/>of BAM?"}
  C -- yes --> C1["kept in bam_downtimes<br/>(for the reconciliation)"]
  C -- no --> D{"known and<br/>without end?"}
  D -- yes --> D1["announced again: confirmed<br/>if it was pending"]
  D -- no --> E{"end of a known downtime<br/>and instance stopped?"}
  E -- yes --> E1["pending:<br/>the service stays in downtime"]
  E -- no --> F{"started, no end,<br/>but scheduled end passed<br/>and instance not running?"}
  F -- yes --> F1["ignored: already over<br/>during the stop"]
  F -- no --> G{"started<br/>without end?"}
  G -- yes --> G1["added to the list;<br/>if the list was empty:<br/>downtime_update(true)"]
  G -- no --> H{"end, cancellation<br/>or deletion?"}
  H -- no --> H1["not started yet: nothing"]
  H -- yes --> I["removed from the list;<br/>if the list becomes empty:<br/>downtime_update(false)"]
```

For each downtime, `service_book` keeps its `Engine` instance and its **scheduled end**: `end_time` for a fixed downtime, `actual_start_time + duration` for a flexible one.

### Overlapping downtimes (D1)

```mermaid
gantt
  title A long and a short downtime on the same service
  dateFormat HH:mm
  axisFormat %H:%M
  section Downtimes
  long (1 h)              :10:00, 60m
  short (10 min)          :10:10, 10m
  section Service in downtime
  list not empty          :crit, 10:00, 60m
```

The end of the short downtime only removes its id: the list still holds the long one, the KPI and the BA stay in downtime. Before the fix, a BA kept a single boolean for its own downtimes, and the end of the short one ended everything.

## 6. Normal operation

### A downtime set on the services of a BA in `inherit`

```mermaid
sequenceDiagram
  participant U as User
  participant E as Engine
  participant SB as service_book
  participant K as KPI
  participant BA as BA 1
  participant MS as monitoring_stream
  U->>E: downtime on service A
  E->>SB: pb_downtime (started)
  SB->>K: downtime_update(true)
  K->>BA: notify_parents_of_change()
  BA->>BA: all KPIs in error in downtime, inherited = true
  BA->>MS: pb_inherited_downtime(in_downtime=true)
  MS->>E: SCHEDULE_SVC_DOWNTIME on ba_1
  E->>SB: pb_downtime on ba_1, BAM author
  SB->>SB: kept in bam_downtimes,<br/>not in the downtime list of ba_1
  Note over SB,BA: the inherited downtime does not become<br/>an own downtime of the BA
  Note over E,SB: later, end of the downtime on service A
  E->>SB: pb_downtime (actual_end_time)
  SB->>K: downtime_update(false)
  K->>BA: notify_parents_of_change()
  BA->>MS: pb_inherited_downtime(in_downtime=false)
  MS->>E: DEL_SVC_DOWNTIME_FULL on ba_1
  E->>SB: pb_downtime ba_1 deleted
  SB->>SB: removed from bam_downtimes
```

### Inherited and own downtime together (D2)

```mermaid
gantt
  title BA 1, two independent sources
  dateFormat HH:mm
  axisFormat %H:%M
  section Sources
  inherited downtime (service in downtime) :10:00, 30m
  downtime set on the BA                   :10:10, 60m
  section BA in downtime
  inherited OR own                         :crit, 10:00, 70m
```

The service becomes OK at 10:30: BAM removes **only** its inherited downtime (`DEL_SVC_DOWNTIME_FULL` filters on author and comment), the BA stays in downtime thanks to the downtime set by the user.

## 7. The state of the `Engine` instances

When `Engine` stops, `cbmod` sends `pb_instance(running=false)`, then removes **each** of its downtimes: these removals look like a real end (`actual_end_time` and `deletion_time` set). When it starts, it sends `pb_instance(running=true)`, announces again its downtimes still valid (read in `retention.dat`), then `pb_instance_configuration(loaded=true)`. A reload of `Engine` only sends `loaded=true`.

`service_book` therefore follows each instance with three states. "Starting" is a transient state: `Engine` already runs and announces its downtimes again, but BAM is in step with it only after `loaded=true`. Until then, a missing downtime proves nothing.

**The normal cycle**, from a stopped `Engine`:

```mermaid
stateDiagram-v2
  state "stopped" as stopped
  state "starting" as starting
  state "running" as running
  [*] --> stopped
  stopped --> starting: running=true
  starting --> running: loaded=true
  running --> stopped: running=false
```

The `running=true` event does not lead to "running": for BAM, the instance runs only at `loaded=true`.

**What happens to the downtimes** during this cycle:

```mermaid
sequenceDiagram
  participant E as Engine
  participant SB as service_book
  Note over SB: running<br/>no pending downtime
  E->>SB: running=false
  Note over SB: stopped
  E->>SB: removal of dt 1 and dt 2
  Note over SB: dt 1 and dt 2 pending,<br/>the service stays in downtime
  E->>SB: running=true
  Note over SB: starting
  E->>SB: dt 1 announced again
  Note over SB: dt 1 confirmed,<br/>dt 2 still pending
  E->>SB: loaded=true
  Note over SB: dt 2 ends,<br/>reconciliation of the inherited downtimes (central)
  Note over SB: running<br/>no pending downtime
```

**The special cases**, outside the normal cycle:

```mermaid
stateDiagram-v2
  state "running" as running
  state "stopped" as stopped
  state "starting" as starting
  running --> starting: crash then restart,<br/>running=true without running=false
  starting --> stopped: stop during the start,<br/>running=false
  running --> running: reload of Engine,<br/>loaded=true alone
```

- **Crash**: no `running=false` nor removal is received. At `running=true`, all the known downtimes of the instance become "pending".
- **Stop during the start**: the "pending" downtimes stay so, until the next start.
- **Reload**: nothing changes, no downtime ends.
- **Unknown instance** (`cbd` started without cache, or instance missing from the cache): it is "running".

The details, state by state:

| Instance | Event received | Effect |
|---|---|---|
| running | `running=false` | the instance becomes "stopped" |
| stopped | end or removal of a known downtime of this instance | the downtime becomes "pending"; the KPI or BA stays in downtime |
| stopped or running | `running=true` | the instance becomes "starting"; **all** its known downtimes become "pending" |
| starting | a "pending" downtime announced again | it is confirmed and goes on |
| starting | `loaded=true` | the unconfirmed downtimes end; reconciliation of the inherited downtimes if it is the central instance; the instance is "running" again |
| starting | `running=false` | the instance is "stopped" again, the "pending" ones stay so |
| starting | end or removal of a downtime | real end: the downtime ends |
| running | `loaded=true` alone | reload of `Engine`: nothing |

A "pending" downtime is a downtime removed by the stop of `Engine`, which would have gone on without this stop. It waits for the new `Engine` to announce it again (it goes on) or not (it ends).

**A "running" instance never has a "pending" downtime**:
- when it enters this state, at `loaded=true`, all the downtimes still "pending" end;
- during the whole state, a removed downtime really ends, since `Engine` runs: the downtime leaves the list.

"Pending" downtimes therefore exist only for a stopped instance (all those removed by the stop) or a starting one (those it did not announce again yet).

**End date of an unconfirmed downtime**: `min(scheduled end, start_time of the new Engine)`, never closing the current event before its start. The `start_time` of the instance is used rather than the reception date, because `cbd` may receive these events much later.

**Inherited downtime commands suspended**: while the **central** instance (the one holding `_Module_BAM_<poller>`) is stopped or starting, no BA sends `SCHEDULE_SVC_DOWNTIME` or `DEL_SVC_DOWNTIME_FULL`. A command sent during the window could come back after `loaded=true` and double the downtime. The reconciliation does the work at the end of the window.

## 8. `Engine` stops then restarts (D4)

```mermaid
sequenceDiagram
  participant E as Engine
  participant SB as service_book
  participant K as KPI
  participant BA as BA 1
  Note over SB: service A, downtimes 1 (long) and 2 (short)
  E->>SB: pb_instance(running=false)
  SB->>BA: commands suspended (central instance)
  E->>SB: pb_downtime 1 removed
  SB->>SB: 1 pending
  E->>SB: pb_downtime 2 removed
  SB->>SB: 2 pending
  Note over K,BA: KPI and BA stay in downtime, no event
  Note over E: Engine stopped
  E->>SB: pb_instance(running=true, start_time=T)
  SB->>SB: all the downtimes of the instance pending
  E->>SB: pb_downtime 1 (announced again)
  SB->>SB: 1 confirmed
  E->>SB: pb_instance_configuration(loaded=true)
  SB->>SB: 2 not confirmed, ends at min(scheduled end, T)
  Note over K: the list still holds 1, still in downtime
  SB->>BA: commands resumed, reconciliation (§ 11)
```

Before the fix, BAM ended the downtimes when the stop removed them: the BA left its downtime at each `Engine` restart, that is at each configuration deployment.

### A downtime ends while `Engine` is stopped

```mermaid
gantt
  title Downtime 2 ends during the stop
  dateFormat HH:mm
  axisFormat %H:%M
  section Engine
  running              :10:00, 15m
  stopped              :crit, 10:15, 10m
  running              :10:25, 20m
  section Downtimes
  1 (long)             :10:00, 45m
  2 (scheduled end 10h20) :10:05, 15m
```

`Engine` does not announce downtime 2 again at its restart, it is already over: at `loaded=true`, BAM ends it at `min(10:20, 10:25) = 10:20`. Downtime 1 is announced again and goes on.

For a **flexible downtime**, the scheduled end is `actual_start_time + duration`, not the end of its window. `Engine` starts a flexible downtime again at its restart; this case is covered by the unit tests `BamDowntimeInstances.*FlexibleDowntime*`.

### `Engine` crash

```mermaid
sequenceDiagram
  participant E as Engine
  participant SB as service_book
  Note over SB: downtimes 1 and 2 running
  Note over E: kill -9, neither running=false nor removals
  E->>SB: pb_instance(running=true)
  SB->>SB: 1 and 2 pending
  E->>SB: pb_downtime 1 (read in retention.dat)
  SB->>SB: 1 confirmed
  E->>SB: loaded=true
  SB->>SB: 2 ends
```

`running=true` makes all the downtimes of the instance pending: this is what catches the crash, where no removal came. `Engine` only keeps the retention of its last save.

### `Engine` reload

```mermaid
sequenceDiagram
  participant E as Engine
  participant SB as service_book
  E->>SB: pb_instance_configuration(loaded=true)
  SB->>SB: instance running, nothing
```

No re-announcement, so no reconciliation: otherwise BAM would set again an inherited downtime `Engine` already has (duplicate).

### `Engine` that does not come back, poller gone

Without timer or thread, `monitoring_stream::write()` and `flush()` call `service_book::expire_downtimes()` at most once a minute:

```mermaid
flowchart TD
  A["write() or flush()"] --> B{"last check<br/>more than a minute ago?"}
  B -- no --> Z["nothing"]
  B -- yes --> C["for each downtime whose scheduled end is passed<br/>(index _by_end, ordered by scheduled end)"]
  C --> D{"pending and<br/>scheduled end passed?"}
  D -- yes --> F["ends at its scheduled end"]
  D -- no --> E{"scheduled end passed<br/>by more than 10 min?"}
  E -- yes --> F
  E -- no --> Z
```

The first case covers a stopped `Engine` that does not restart. The second covers a poller removed without `running=false` (network cut, deleted machine): no downtime stays stuck, while the end sent by a living `Engine` arrives within a second.

The downtimes with a scheduled end are also ordered by this end in an index of `service_book` (`_by_end`, an `absl::btree_set`). The check walks the index from the oldest end and stops at the first one that is not passed: its cost does not depend on the number of followed services. Each addition or removal of a downtime updates the index (`_add_downtime()`, `_erase_downtime()`, `purge()`), in O(log n), without walking it.

### A downtime already over announced again

While `Engine` was stopped, BAM may have ended a downtime at its scheduled end (check above). If `Engine` reads it in its retention and announces it again, `service_book` sees that its scheduled end is passed and ignores it: the KPI does not go back in downtime.

### Several pollers

Each downtime keeps its instance. The restart of a poller only touches the downtimes of its services; those of another poller, on the KPIs of the same BA, do not move. Only the central instance suspends the inherited downtime commands and triggers the reconciliation.

## 9. `Broker` restarts (D3)

When it stops, BAM writes its cache (`~monitoring_stream()` → `_write_cache()`): service states, inherited downtimes of the BAs, **state of the instances that are not running** (`InstanceState` in `ServicesBookState`, `bbdo/bam_state.proto`) and, for each of them, **its pending downtimes** (`PendingDowntime`). The running downtimes are not in the cache: at start, they are read again from the `downtimes` table of the storage database, which `unified_sql` keeps up to date.

### Opening of the BAM stream

The `monitoring_stream` stream is opened by the thread of its failover:
- when `cbd` starts;
- after an error: an exception in `write()` or `update()` makes the failover destroy the stream, which writes the cache if the stream read it, then open it again;
- when the reload of `cbd` creates the BAM endpoint again, because its own configuration changed.

In all these cases, the sequence is the same. The constructor only prepares the queries; the configuration is applied by the first `update()`, that the failover asks for right after `open()`, before writing any event to the stream:

```mermaid
sequenceDiagram
  participant F as BAM failover
  participant MS as monitoring_stream
  participant AP as BAM applier
  participant C as BAM cache
  participant DB as storage database
  participant SB as service_book
  participant P as publisher
  F->>MS: open() → constructor: _prepare() only
  F->>F: _update = true
  F->>MS: update() (first one: _load())
  MS->>P: reading of the configuration: dimensions (BAs, BVs, KPIs, timeperiods)
  MS->>AP: apply(configuration read in the database)
  Note over AP: BAs, boolean expressions and KPIs created,<br/>no BA status or event, no command
  MS->>C: _read_cache()
  C-->>SB: service states, stopped or starting instances,<br/>their pending downtimes
  C-->>AP: inherited downtimes of the BAs
  MS->>DB: _seed_downtimes(): SELECT ... FROM downtimes WHERE started=1<br/>AND cancelled=0 AND actual_end_time IS NULL AND deletion_time IS NULL
  DB-->>SB: running downtimes, update(pb_downtime) without visitor
  Note over SB: a later re-announcement by Engine is a known downtime, ignored
  MS->>MS: _cache_loaded = true
  MS->>P: _rebuild(): BAs to rebuild (must_be_rebuild)
  MS->>P: initialize(): status and event of each BA
```

- **No BA is published before the cache is read**: the dimensions are published when the configuration is read, and `apply()` publishes directly the virtual hosts and services of the created BAs, but the statuses and events of the BAs are published once, with their restored state (inherited downtimes, service states). Before, the constructor called `update()` and the failover called it again right after: the BAM configuration was read twice at each opening, and the BAs were published a first time without the cache.
- **No inherited downtime command at the opening**: the inherited downtimes of the cache are the ones `Engine` already has. If the central instance was stopped or starting, the commands are suspended and the reconciliation happens at `loaded` (§ 11).
- **The own downtime of a BA comes from `service_book`, not from its last event**: the event only tells whether the BA was in downtime, not whether the downtime was inherited. `applier::ba::_new_ba()` gives the BA the downtimes set by a user on its virtual service (`service_book::has_user_downtime()`); at the opening, the list is still empty, and `_seed_downtimes()` then gives them, as well as the cache (`apply_services_state()`) for the downtimes of a stopped instance waiting for their confirmation.
- **The cache is read here only**: it is written when the stream is destroyed, so a reload would read a stale one.
- **A stream that did not read the cache does not write it**: if the first `update()` fails (circular configuration, SQL error) or if `cbd` stops during the opening, the stream is destroyed without having read the cache; it would replace it by an empty one, and the inherited downtimes, the stopped instances and the pending downtimes would be lost at each attempt.

### Opening and reload

| | Opening of the stream | Reload of `cbd` (§ 10) |
|---|---|---|
| Trigger | the failover, after `open()` | SIGHUP → `endpoint::apply()` → `failover::update()` |
| BAM configuration | read in the database | read again in the database |
| BAs and KPIs | all created | kept with their state; modified KPIs created again; BA whose type changes created again |
| BAM cache, `_seed_downtimes()` | read | no |
| Visitor given to `applier::state::apply()` | null | `event_cache_visitor` |
| Inherited downtime commands | none | the differences with before the reload |
| BA statuses and events | `initialize()` publishes everything | the changed BAs publish their new state, then `initialize()` publishes the statuses again |

- **Clean stop of `cbd`**: the table is up to date; the KPI is already in downtime according to its last event, the BA gets its own downtime from the table through `_seed_downtimes()`.
- **`cbd` killed (`kill -9`)**: the cache is not written, the instances start again as "running". The table stays right: a downtime removed while `cbd` was down is no longer running in it, it leaves no ghost id.
- **Database lag**: the events still queued arrive afterwards, in order, and catch up.
- **`cbd` restarted between `running=true` and `loaded=true`**: it finds the instance "starting" in its cache, with the downtimes it did not announce again yet.
- **`cbd` restarted while `Engine` is stopped**: see below.

```mermaid
flowchart LR
  subgraph stop["cbd stop"]
    A1["service_book"] -- "stopped /<br/>starting instances,<br/>pending downtimes" --> CA["BAM cache"]
  end
  subgraph start["cbd start"]
    CA2["BAM cache"] -- "instances, pending downtimes,<br/>service states, inherited downtimes" --> B1["service_book / BA"]
    DB["downtimes table"] -- "running downtimes" --> B1
  end
  CA -.-> CA2
```

### Content of the BAM cache

While `cbd` runs, the live state is in `service_book`:
- `_instances` gives, for each `Engine` instance, its state and its start time;
- the downtime list of each service gives, for each downtime, its instance, its scheduled end and whether it is "pending".

The cache is only an image of it, written when `cbd` stops and read again when it starts. It holds one `ServicesBookState` (`bbdo/bam_state.proto`) and one `InheritedDowntime` (`bbdo/bam.proto`) per BA that has an inherited downtime.

```mermaid
classDiagram
  class ServicesBookState {
    service : ServiceState[*]
    instance : InstanceState[*]
  }
  class ServiceState {
    host_id, service_id
    current_state, last_hard_state
    last_check, state_type, acknowledged
  }
  class InstanceState {
    instance_id
    state : 1 stopped, 2 starting
    start_time
    downtime : PendingDowntime[*]
  }
  class PendingDowntime {
    host_id, service_id
    id
    expected_end
  }
  class InheritedDowntime {
    ba_id
    in_downtime
  }
  ServicesBookState *-- ServiceState
  ServicesBookState *-- InstanceState
  InstanceState *-- PendingDowntime
```

An `InstanceState` is written only for an instance that is not running. Its content depends on the state of the instance when `cbd` stops:

| Instance state | `InstanceState` | `PendingDowntime` |
|---|---|---|
| running | none | none |
| stopped | yes, `state = 1` | all its downtimes removed by the stop |
| starting | yes, `state = 2` | those it did not announce again yet |

- **One `PendingDowntime` per downtime.** Two "pending" downtimes on the same service give two `PendingDowntime`, with the same `host_id`/`service_id` and different `id`s. They are in the same `InstanceState`, since a service is monitored by one poller only.
- **An instance missing from the cache is "running".** This is also the case after a `kill -9` of `cbd` or at the first start, without cache.
- **The running downtimes are not in the cache**: the seeding reads them again from the `downtimes` table.

Example: the one month downtime and the recurrent downtime of the ticket, on service 314 of host 16, when `cbd` stops while `Engine` is stopped:

```
InstanceState {
  instance_id: 1
  state: 1            # stopped
  start_time: …
  downtime { host_id: 16  service_id: 314  id: 7   expected_end: <in one month> }
  downtime { host_id: 16  service_id: 314  id: 12  expected_end: <tonight 10 pm> }
}
```

When `Engine` comes back, downtime 7 is announced again and confirmed; downtime 12, over during the stop, is not announced again and ends at `loaded=true`, dated 10 pm. The service stays in downtime thanks to downtime 7.

### `cbd` restarted while `Engine` is stopped

When `Engine` stops, `unified_sql` marks all its downtimes as cancelled and ended in the table (`_clean_tables()`). The seeding cannot find the pending downtimes: only the cache knows them.

```mermaid
sequenceDiagram
  participant E as Engine
  participant SB as service_book
  participant C as BAM cache
  participant DB as downtimes table
  participant K as KPI
  E->>SB: instance running=false
  E->>SB: DOWNTIME_DELETE (dt 2, scheduled end 10.20)
  Note over SB: dt 2 pending, KPI still in downtime
  E->>DB: (unified_sql) dt 2 cancelled, actual_end_time set
  Note over SB,C: cbd stops
  SB->>C: InstanceState(stopped, downtime = [dt 2, end 10.20])
  Note over SB,C: cbd starts
  C->>SB: stopped instance, dt 2 pending
  DB-->>SB: seeding, dt 2 no longer running, nothing
  Note over K: in downtime according to its last event
  Note over E: 10.20, dt 2 ends during the stop
  E->>SB: instance running=true
  Note over E: dt 2 over, not announced again
  E->>SB: instance_configuration loaded=true
  SB->>K: downtime_update(false, 10.20)
  Note over K: leaves downtime, dated by the scheduled end
```

Without these downtimes in the cache, the list would be empty at `loaded`: the KPI, in downtime according to its last event, would stay so until the next downtime of its service, and the BA would keep its inherited downtime.

## 10. `Broker` reloads (D5, D8, D9)

A reload of `cbd` (SIGHUP, and each time `Engine` is restarted from the Centreon interface) keeps the BAM streams and reads the BAM configuration again from the database:

```mermaid
sequenceDiagram
  participant EP as endpoint applier
  participant F as BAM failover
  participant MS as monitoring_stream
  participant AP as BAM applier
  participant BA as BA
  participant P as publisher
  EP->>EP: configuration of the endpoint unchanged: endpoint kept
  EP->>F: update(): _update = true (reload thread)
  F->>F: _update.exchange(false)
  F->>MS: update() (failover thread, under _stream_m)
  MS->>AP: reload(configuration read in the database, event_cache_visitor)
  AP->>AP: 1. snapshot: BAs with an inherited downtime (by id)
  AP->>AP: 2. BAs, boolean expressions and KPIs applied, without visitor
  Note over AP: unchanged KPIs and BAs kept with their state,<br/>modified KPIs created again, downtimes kept in service_book,<br/>purge of the services without listener
  AP->>BA: 3a. compute_after_reload() for each BA, without visitor
  Note over BA: inherited downtime computed again, parents told
  AP->>BA: 3b. publish_after_reload() for each BA
  BA->>MS: inherited downtime command, status, event:<br/>only what differs from the snapshot
  MS->>P: commit of the event_cache_visitor
  MS->>P: _rebuild(): BAs to rebuild, initialize(): statuses
```

- **D8**: the BAM factory added to the endpoints a `timestamp` parameter that changed at each reading: the BAM streams were destroyed and created again at each reload, with all their state. This parameter is removed.
- **D5**: `configuration::kpi::operator==` and `configuration::ba::operator==` compare the configuration only; the state read in the database only initializes a created KPI. `kpi_service::set_initial_event()` does nothing for a KPI that already has an event.
- The downtime list is in `service_book`, per service: it survives the re-creation of a KPI (real configuration change). The entries without listener are erased only at the end of `applier::state::apply()`.
- The cache is read at the opening of the stream only, never on reload: it does not replace the living state by the one of the last stop.

### The three steps of a reload (D9, MON-219701)

A modified BA is kept with its state: its new configuration (name, levels, downtime behaviour) is given to the kept object. During the reload, the KPIs are attached one by one, and each attachment tells the parent BAs without visitor (`applier::kpi::_resolve_kpi()`): the BAs go through intermediate states that must be neither published nor sent to `Engine`. Hence three steps, in `applier::state::reload()`:

1. **Snapshot** (`applier::ba::bas_with_inherited_downtime()`), before any removal: the BAs with an inherited downtime, that is, the ones on which `Engine` has one. It is indexed by id, as a BA whose type changes is removed and created again with the same id: `Engine` still has its downtime, it must not be asked for a second one.
2. **Application** of the BAs, boolean expressions and KPIs, as before, without visitor. When the downtime behaviour of a BA changes, `ba::set_downtime_behaviour()` applies all its impacts again (`ba::_recompute()`, each type only giving its starting values through `_reset_computed_values()`): with `dt_ignore_kpi`, the computed values depend on the behaviour, and `ba_impact` computes them by differences, which an impact unapplied with another behaviour than the one it was applied with would make wrong.
3. **Publication** (`applier::ba::finish_reload()`), in two passes over all the BAs:
   - `ba::compute_after_reload()`, without visitor: inherited downtime computed again (or removed if the BA no longer inherits), then the parents are told, which follows the chains of BAs by recursion. The KPIs only tell the parents of their BA: without this pass, a BA that starts inheriting, or that lost its last KPI, would wait for the next change of a KPI;
   - `ba::publish_after_reload()`, once all the BAs are computed: the command to `Engine` if the presence of the inherited downtime differs from the snapshot (unless the commands are suspended: the reconciliation at `loaded` takes care of it), the status and a new event if the state or the downtime of the BA is no longer the one of its current event. This new event starts at the reload; dated by the last change of a KPI, it would have the `start_time` of the current event and replace it in the reporting (like D7).

A BA created by the reload (new, or whose type changes) takes its own downtime from the downtimes set by a user on its virtual service, that `service_book` kept (`service_book::has_user_downtime()`, without the downtimes set by BAM), as at the opening, and not from its last event in `mod_bam`, that does not tell whether the downtime was inherited. Otherwise, a BA in inherited downtime whose type changes would stay in downtime at the end of the one of its KPI, even after a restart of `cbd`. Its virtual host and service are not published again either: `Engine` and the database already have them, and publishing them disabled then enabled the service in the database with a downtime depth of 0, the BA looking out of downtime until the next status from `Engine`.

Only the final state is published, once per BA, and the order of the BAs does not matter. A BA created while the commands are suspended is suspended too: `service_book` keeps the suspension and applies it in `listen()`.

Example, the e2e scenario "two chained BAs": BA2 is in inherited downtime and is the KPI of BA1; the user makes BA1 inherit, then exports the configuration.

| Step | BA1 | `Engine` |
|---|---|---|
| snapshot | no inherited downtime | no downtime on `ba_1` |
| application | behaviour `dt_inherit`, the attachment of the KPIs puts it in inherited downtime, without command | unchanged |
| publication | inherited downtime ≠ snapshot: command; new event in downtime, dated by the reload | `SCHEDULE_SVC_DOWNTIME` on `ba_1` |

Before, a BA kept the behaviour it was created with until `cbd` restarted, a change of levels reached the parents only at the next change of a KPI, and an inherited downtime set or removed by the reload was never sent to `Engine`.

### Reloads close together

The failover notes the request in a `std::atomic_bool`, that it clears **before** calling `update()`. A request coming during an `update()` (two configuration exports close together) is handled at the next turn, and several requests coming during the same `update()` give only one, which reads the latest configuration. Before, it was a `volatile bool` cleared after the call: the request coming during the `update()` was lost, and BAM kept the configuration before the last one until the next reload.

### Configuration deployment: `Engine` restarts then `Broker` reloads

This is the production case of the ticket: each configuration deployment does both.

```mermaid
sequenceDiagram
  participant E as Engine
  participant B as cbd (BAM)
  participant K as KPI / BA
  E->>B: running=false, removals
  B->>B: downtimes pending
  E->>B: running=true, re-announcements, loaded=true
  B->>B: confirmed / ended, reconciliation
  Note over B: SIGHUP of cbd
  B->>B: streams kept, configuration read again,<br/>KPIs and service_book kept
  Note over K: still in downtime while a downtime runs
```

The other order (reload of `Broker`, then restart of `Engine`) goes the same way: each step keeps the state of the previous one.

## 11. Downtime set on a BA and reconciliation with `Engine` (D6)

`Engine` writes and reads in `retention.dat` all its downtimes, those of the `ba_*` services included. Before the fix, it filtered those of `_Module_BAM_*`, so that BAM would not set its inherited downtime again on top of the one read in the retention; but it also lost the downtimes set by a user on a BA.

Now, at the `loaded=true` that ends the start of the central instance, each BA compares the inherited downtime it wants with the BAM downtimes `Engine` announced again on `ba_<id>`:

```mermaid
flowchart TD
  A["loaded=true of the central instance<br/>at the end of its start"] --> B["commands resumed"]
  B --> C["for each BA: n = BAM downtimes<br/>announced again on ba_id"]
  C --> D{"BA still in inherit?"}
  D -- no --> D1["wanted inherited downtime = no"]
  D -- yes --> D2["wanted = its computation"]
  D1 & D2 --> E{"wanted?"}
  E -- yes --> F{"n?"}
  F -- "n = 1" --> F1["nothing: confirmed"]
  F -- "n = 0" --> F2["SCHEDULE_SVC_DOWNTIME"]
  F -- "n > 1" --> F3["DEL_SVC_DOWNTIME_FULL<br/>then SCHEDULE_SVC_DOWNTIME"]
  E -- no --> G{"n?"}
  G -- "n = 0" --> G1["nothing"]
  G -- "n ≥ 1" --> G2["DEL_SVC_DOWNTIME_FULL"]
```

| BAM wants an inherited downtime | `Engine` announced again | Action | When it happens |
|---|---|---|---|
| yes | one | nothing | normal case |
| yes | none | `SCHEDULE_SVC_DOWNTIME` | older `Engine` still filtering, retention lost |
| yes | several | all removed, then a new one | legacy of the old behaviour |
| no | at least one | `DEL_SVC_DOWNTIME_FULL` | the removal was asked while `Engine` was stopped and lost, or the BA stopped inheriting |
| no | none | nothing | — |

A downtime set by a user on the BA is not concerned: it does not have the author and comment of BAM, it is announced again and confirmed like the one of a service.

```mermaid
sequenceDiagram
  participant U as User
  participant E as Engine
  participant SB as service_book
  participant BA as BA 1
  U->>E: one month downtime on ba_1
  E->>SB: pb_downtime on ba_1
  SB->>BA: downtime_update(true), own downtime
  Note over E: Engine restart
  E->>SB: running=false, downtime removed
  SB->>SB: pending
  E->>SB: running=true, re-announcement (read in retention.dat)
  SB->>SB: confirmed
  E->>SB: loaded=true
  Note over BA: still in downtime
```

### The BA stops inheriting while `Engine` is stopped

The policy of the BA changes from `inherit` to something else while `Engine` is stopped, then `cbd` restarts. `Engine` reads the inherited downtime in its retention and announces it again: at `loaded=true`, the BA no longer wants it and BAM sends `DEL_SVC_DOWNTIME_FULL`.

## 12. Reporting (D7)

A BA event is dated by `_last_kpi_update`, the date of the last change of a KPI. `reporting_stream` finds an event by `(ba_id, start_time)`: a new event with the same key makes an `UPDATE` of the existing row. Before the fix, the start or end of a downtime set on the BA did not move this date: the event in downtime was closed with `end_time == start_time`, then written again out of downtime.

```mermaid
sequenceDiagram
  participant BA as BA 1
  participant RS as reporting_stream
  Note over BA: last KPI change at 10:00
  BA->>RS: event (start 10:00, in downtime)
  Note over BA: end of a downtime of the BA at 10:30
  BA->>BA: _last_kpi_update = max(10:00, 10:30)
  BA->>RS: end of the event at 10:30
  BA->>RS: new event (start 10:30, out of downtime)
  Note over RS: two distinct rows,<br/>the row in downtime is kept
```

`kpi_service::downtime_update()` bounds in the same way a date received afterwards (downtime ended at its scheduled end while `Engine` was stopped) to the start of the current event.

## 13. BBDO 2

BBDO 2 events (`neb::downtime`, `neb::instance`, `neb::instance_configuration`) are converted to protobuf by `bbdo2_to_bbdo3()` at the entry of `monitoring_stream::write()`. `service_book` has one path per event type; all the cases above apply in BBDO 2 (tests `BEBAMDTOVLB*`).

## 14. Known limits

- **Author and comment of BAM**: a user who would set a downtime with exactly the same author and comment would be taken for BAM.
- **Version skew**: a recent `Engine` (without filter) with an older central `cbd` (which sets its inherited downtime again) adds an inherited downtime at each restart. The update usually starts with the central; to mention in the release notes.
- **KPI events**: the `(start_time)` collision of D7 also exists for KPI events (a downtime start and a state change in the same second). Out of scope.
- **`cbd` killed (`kill -9`) while `Engine` is stopped**: the cache is not written, the pending downtimes are lost. A downtime over during the stop leaves the KPI in downtime until the next downtime of its service.
- **Old pollers**: an instance that would never send `loaded=true` stays "starting"; only the 10 min margin unblocks its downtimes.
- **Event opened on reload**: it is dated by the reload. A KPI that changes in the same second, or whose event, earlier than the reload, is handled after it, opens an event with the same `start_time`, that replaces the previous one in the reporting (D7 family).
- **BA that stops inheriting during a restart of `cbd` alone**: the first `update()` does not compute the inherited downtimes again, the BA keeps the one of the cache until the next reload of `cbd` or restart of `Engine` (reconciliation, § 11).
- **BA removed while in inherited downtime**: no `DEL_SVC_DOWNTIME_FULL` is sent; `Engine` keeps the downtime until the service `ba_N` disappears.

## 15. Tests

| Case | Robot (BBDO 3) | Robot (BBDO 2) | Unit |
|---|---|---|---|
| Overlapping downtimes on the BA (D1) | `BEBAMDTOVL1` | | `BaOverlappingOwnDowntimes`, `BaOverlappingOwnDowntimesPb` |
| Overlapping downtimes on the services, inheritance rule | `BEBAMDTOVL2` | `BEBAMDTOVLB2` | `BamBA.KpiServiceDt*` |
| `Broker` restarts (D3) | `BEBAMDTOVL3`, `BEBAMDTOVL5` | | |
| Inherited and own (D2) | `BEBAMDTOVL4` | | `BaInheritedDowntimeOutlivesOwnOne`, `BaOwnDowntimeOutlivesInheritedOne` |
| Dating of the BA events (D7) | checked by all the `BEBAMDTOVL*` | | `BaDowntimeEventsAreDatedByTheDowntime` |
| `Engine` restarts then `Broker` reloads (D4, D5, D8) | `BEBAMDTOVL6` | `BEBAMDTOVLB6` | `EngineStopKeepsDowntimes`, `BamDowntimesReload.ReloadKeepsKpiDowntimes` |
| `Broker` reloads then `Engine` restarts | `BEBAMDTOVL7` | | |
| Downtime over while `Engine` is stopped | `BEBAMDTOVL8` | | `UnannouncedDowntimeEndsAtLoaded` |
| User downtime on the BA (D6) | `BEBAMDTOVL9` | `BEBAMDTOVLB9` | `engine/tests/bam_virtual_host.cc` |
| The BA stops inheriting during the stop | `BEBAMDTOVL10` | | `UnwantedInheritedDowntimeAnnouncedIsRemoved` |
| `Engine` reload | `BEBAMDTOVL11` | | `EngineReloadChangesNothing` |
| `Engine` crash | `BEBAMDTOVL12` | | `EngineCrashUnannouncedDowntimeEnds` |
| `cbd` killed, downtime removed meanwhile | `BEBAMDTOVL14` | | |
| `cbd` restarted while `Engine` is stopped | `BEBAMDTOVL16` | | `BrokerRestartKeepsDowntimesWaitingForEngine`, `BrokerRestartDowntimeAnnouncedAgainIsKept`, `BrokerRestartKeepsTheOwnDowntimeOfTheBa` |
| Several pollers | | | `OtherInstanceRestartIgnored` |
| `Engine` that does not come back, poller gone | | | `PendingDowntimeEndsAtItsEndWithoutRestart`, `RunningDowntimeEndsAfterTheMargin` |
| Flexible downtime | | | `PendingFlexibleDowntimeEndsAfterItsDuration`, `UnannouncedFlexibleDowntimeEndsAfterItsDuration` |
| A downtime already over announced again | | | `FinishedDowntimeAnnouncedAgainIgnored` |
| Reconciliation of the inherited downtime | | | `InheritedDowntimeAnnouncedAgainIsKept`, `InheritedDowntimeNotAnnouncedIsSetAgain` |
| No command during the window | | | `NoInheritedCommandDuringTheWindow` |
| A `Broker` reload keeps the BAM streams | `BAM_RELOAD_ON_CBD_RELOAD` | | |
| The configuration of a BA changes on a `Broker` reload (D9) | `BEBAMIDTCHAIN1`, `BEBAMIDTCHAIN2`, `BEBAMIDTTYPE1` | | `BamDowntimesReload.ReloadStartsInheritingDowntimes`, `ReloadInheritsARunningDowntime`, `ReloadStopsInheritingDowntimes`, `ReloadOfLevelsUpdatesTheParentBa`, `ReloadParentInheritsTheDowntimeOfItsChildBa`, `ReloadRemovesTheInheritedDowntimeOfTheParentBa`, `ReloadFromIgnoreKpiComputesTheWorstBaAgain`, `ReloadToIgnoreKpiComputesTheImpactBaAgain`, `ReloadFromIgnoreKpiComputesTheImpactBaAgain`, `ReloadOfTheTypeOfABaSetsNoSecondDowntime`, `ReloadOfTheTypeOfABaKeepsItsOwnDowntime`, `ReloadWhileEngineIsStoppedSendsNoCommand` |
| BBDO 2 conversion | | | `bbdo2_to_bbdo3_test.cc` |

The Robot tests are in `tests/bam/pb_inherited_downtime.robot` (`Broker` runs, `Engine` stops or restarts), `tests/bam/pb_inherited_downtime_broker.robot` (`Broker` restarts, is killed or reloads), `tests/bam/inherited_downtime.robot` and `tests/bam/bam_pb.robot`; the unit tests in `broker/bam/test/ba/downtimes.cc` and `downtimes_instances.cc`.
