# Timeperiods — the shared `common/timeperiods` library

## Contents

  - [1. Context and goal](#1-context-and-goal)
  - [2. The timeperiod concept](#2-the-timeperiod-concept)
  - [3. The original code](#3-the-original-code)
  - [4. Implementation choice](#4-implementation-choice)
  - [5. The library](#5-the-library)
  - [6. Consumers](#6-consumers)
  - [7. Behaviour changes from the original code](#7-behaviour-changes-from-the-original-code)
  - [8. Performance](#8-performance)
  - [9. Tests](#9-tests)
  - [10. Known limits](#10-known-limits)

## 1. Context and goal

The computation of *timeperiods* (monitoring and notification time windows) existed twice: in `Engine` (`common/timeperiod_utils`, shared with the agent) and in BAM (`broker/core/src/time/`). Both relied on `struct tm`, `mktime` and `localtime_r`, and switched the time zone by changing the process environment (`setenv("TZ")` then `tzset()`).

This work replaces them with a single library, `common/timeperiods`, without global state, used by `Engine` and BAM, and safe to call from several threads, hence usable in `Broker` too.

## 2. The timeperiod concept

A timeperiod is not an interval but a **recurrence engine**. It describes a repeating pattern:

- ranges per weekday (`monday 09:00-17:00`);
- exceptions (*dateranges*): calendar date (`2026-12-25`), date of every year (`december 25`), day of every month (`day 15`, `day -1` for the last one), weekday of the month (`monday 3`, "the 3rd Monday"), possibly with a skip interval (`day 1 - 15 / 5`, "one day in five");
- exclusions: a timeperiod excludes others.

An empty range (`00:00-00:00`) covers no instant: as an exception, it is the usual way to declare a holiday.

Exceptions have a precedence: the first exception type covering a day replaces the weekly ranges for that day.

The two key operations are `get_next_valid_time` (from an instant, the next covered instant) and `get_next_invalid_time` (the next instant not covered). `check_time_against_period` and `duration_intersect` (the covered duration within an interval, for BAM) derive from them.

No date library provides this model. They can turn a civil date into an instant in a time zone, or move forward by a day or a month, but not answer "what is the next instant covered by these rules?". Whatever the choice, the recurrence engine stays our own code, and only the calendar and time zone primitives change.

## 3. The original code

- **`Engine` and the agent**: `common/timeperiod_utils.cc` (~620 lines) computes directly on the protobuf configuration. `Engine` set the time zone of the host or service with `timezone_manager` / `timezone_locker` (`setenv("TZ")` + `tzset()`) around each computation.
- **BAM**: `broker/core/src/time/` (~2,000 lines, plus `Broker`'s own `timezone_manager` and `timezone_locker`). It evaluated the weekly ranges only: the exceptions and exclusions of BAM timeperiods were ignored.
- Daylight saving time was handled by hand (`tm_isdst = -1` then normalisation after `mktime`).
- Changing `TZ` is a process-wide side effect and is not thread-safe: acceptable in `Engine`, single-threaded on this path, but not in `Broker`, which computes from thread pools. Without a fixed `TZ`, glibc also calls `stat("/etc/localtime")` on every conversion, which multiplied the cost by 4 to 8.

## 4. Implementation choice

All three options require writing the recurrence engine ourselves; they differ by their primitives.

| Criterion | Original code (`struct tm`/`mktime`) | Boost.Date_Time | Abseil `absl/time` |
|---|---|---|---|
| Calendar primitives | `struct tm`, manual arithmetic | Rich: `nth_kday_of_month`, iterators | `CivilDay`, `GetWeekday`, `NextWeekday`/`PrevWeekday` |
| "3rd Monday of the month" | ~30 lines | 1 call | ~5 lines |
| Daylight saving time | Manual, fragile | Correct through `local_time` | Correct, skipped and repeated instants explicit |
| Time zone | Process-wide (`setenv TZ`) | Per object | Per object (`absl::TimeZone`, system IANA tzdata) |
| Thread-safe | No | Yes | Yes (immutable value type) |
| Dependency | None | New (compiled component, vcpkg port) | Already used everywhere |

**Chosen: Abseil.** It is already a project dependency, it handles daylight saving time correctly and it gives a time zone per call, without global state. Boost only adds the `nth_kday` vocabulary, which takes a few lines with Abseil.

## 5. The library

**Location.** `common/timeperiods/` builds the static library `timeperiods`, in the namespace `com::centreon::common::timeperiods`:

- `timeperiod`: the value class and recurrence engine;
- `daterange`, `timerange`: exceptions and time ranges;
- `timezone`: `string_to_timezone()`, which turns a time zone directive (`:Europe/Paris`, `Europe/Paris`) into an `absl::TimeZone` (`std::nullopt` for a name that cannot be loaded, the caller reports it and falls back to the local zone), and `local_timezone()`, the daemon's local time zone, resolved once.

The library does not index the timeperiods: each consumer stores them under its own key.

A `timeperiod` is built from the `engine_conf` protobuf message `Timeperiod`. The text of the directives (`monday`, `day 1 - 15 / 5`, …) is parsed by `common/engine_conf/timeperiod_helper` (`add_timeperiod_directive`).

**Time zone per call.** Every evaluation method (`check_time_against_period`, `check_time_against_period_for_notif`, `get_next_valid_time`, `get_next_invalid_time`, `duration_intersect`) takes an `absl::TimeZone`, `local_timezone()` by default. The time zone is not a property of the timeperiod: it comes from the context (host, service, contact). Calendar arithmetic uses Abseil civil days (`CivilDay`), converted to instants once per scanned day. `timezone_manager` and `timezone_locker` are removed from `Engine` and `Broker`: no `setenv`/`tzset` any more.

**`const` and thread-safe methods.** The evaluation methods do not modify the object. They assume that the exclusions form no cycle (A excludes B which excludes A): the consumer checks it once all its timeperiods are resolved, with `timeperiod::check_cycle_or_clear_exclusions`, so the searches keep no recursion bookkeeping. A diamond-shaped exclusion graph is accepted.

**Exclusions.** The constructor does not read the `exclude` directives: exclusions are bound to pointers by `timeperiod::resolve(const Keys& exclusions, const Map& all, …)`, a template that looks each key up in the consumer's collection. `exclusions` is any iterable whose elements are keys of `all` (checked at compile time by a `static_assert`): Engine passes the protobuf repeated field of names as is, without copying it. The key is that consumer's own: the name for Engine, the id for BAM. The exclusions found replace the previous ones; a key that cannot be found is reported (counted error, `msg_fmt` exception) and simply left out. `resolve` must be called again after every change of the collection, since the exclusions point into it. Then `check_cycle_or_clear_exclusions`, called on every timeperiod, returns `false` for one that excludes itself, directly or not, after clearing its exclusions, which breaks the cycle. The library logs nothing: Engine logs it, counts an error and refuses the configuration (`applier::timeperiod::check_cycles_or_clear_exclusions`, run by `applier::state` after the resolution of the timeperiods), BAM logs it and keeps the timeperiod without its exclusions.

```mermaid
flowchart TD
    cfg["cfg::Timeperiod proto"] -->|"timeperiod(proto)"| tp["timeperiod<br/>no exclusion yet"]
    tp -->|"resolve(keys, all)"| res["_exclusions: pointers into all<br/>(not owned)"]
    res -->|unknown key| miss["left out, counted, msg_fmt"]
    res --> wait{{"all the timeperiods<br/>of the consumer resolved?"}}
    wait -->|yes| cyc{"check_cycle_or_clear_exclusions()<br/>excludes itself, directly or not?"}
    cyc -->|"no: true"| ok["searches: get_next_valid_time /<br/>get_next_invalid_time, the recursion always ends"]
    cyc -->|"yes: false"| clr["_exclusions cleared: the cycle is broken,<br/>the other timeperiods of the cycle pass"]
    clr --> eng["Engine: error counted,<br/>configuration refused"]
    clr --> bam["BAM: error logged,<br/>timeperiod kept without exclusions"]
```

**Logging.** A `timeperiod` holds no logger and the library uses no global one. Construction and `resolve` log nothing: their exception carries the whole message, and the caller logs it. The searches (`check_time_against_period*`, `get_next_valid_time`, `get_next_invalid_time`, `duration_intersect`) take an optional `spdlog::logger*` as last argument, used only during the call and passed down to the exclusions: with it they trace the name and the result, without it they trace nothing.

**Search.** `get_next_valid_time` scans at most one year, day by day, starting with the exceptions in precedence order, then the weekly ranges, then the exclusions. When the timeperiod has no weekly range, the search jumps directly to the next exception start, or to the 1st of the next month when an exception of the month is over. A timeperiod with no range and no exception (`none`) answers at once. When nothing is found, the function returns -1 for a notification period, and the requested instant otherwise.

## 6. Consumers

- **`Engine`**: the collection is `engine::timeperiods` (`timeperiod_map`, by name, both declared in `globals.hh`). Only the timeperiod applier adds or removes elements. Hosts, services, contacts and escalations keep pointers to these objects and pass their time zone to each computation. Hosts, services and contacts load it once, when it is set (`get_resolved_timezone()`), and keep the configured string for macros and Broker.
- **BAM**: `reporting_stream` builds its timeperiods when the stream opens, from the reporting tables (`mod_bam_reporting_timeperiods`, `_exceptions`, `_exclusions`). A dimension dump then clears them and rebuilds them from the `dimension_timeperiod` events, which carry only the weekly ranges: the exception and exclusion events do not update them. The database text is converted to protobuf by `add_timeperiod_directive`. Timeperiods are stored by id (`bam::timeperiod_map`), and their exclusions, read as ids, are resolved against it. The name is only displayed; the id stands for it when the table gives none. An unreadable directive or a timeperiod that cannot be built is logged and dropped without stopping the module. `20-bam.so` links `timeperiods`.
- **The agent** keeps `common/timeperiod_utils` (see §10).

The sequence below shows how each consumer creates its timeperiods: the same calls to the library, from different sources, under different keys, with a different reaction to errors.

```mermaid
sequenceDiagram
    participant CFG as .cfg files
    participant AS as Engine<br/>applier::state
    participant AT as Engine<br/>applier::timeperiod
    participant TP as common::timeperiods<br/>timeperiod
    participant RS as BAM<br/>reporting_stream
    participant DB as MariaDB<br/>mod_bam_reporting_*

    rect rgb(225, 238, 255)
    Note over CFG,TP: Engine, at start and on each reload, key: name
    AS->>CFG: parser::parse
    CFG-->>AS: State with Timeperiod protos (add_timeperiod_directive)
    loop each timeperiod added by the diff
        AS->>AT: add_object(proto)
        AT->>TP: timeperiod(proto)
        AT->>AT: engine::timeperiods[name] = tp
    end
    Note over AS,AT: modify_object: set_days / set_exceptions in place<br/>remove_object: erased from engine::timeperiods
    loop each timeperiod of the State
        AS->>AT: resolve_object(proto)
        AT->>TP: resolve(exclude names, engine::timeperiods)
        TP-->>AT: msg_fmt if a name is unknown
    end
    AS->>AT: check_cycles_or_clear_exclusions(err)
    loop each timeperiod
        AT->>TP: check_cycle_or_clear_exclusions()
    end
    AT-->>AS: msg_fmt if a cycle, configuration refused (-v: printed)
    end

    rect rgb(255, 236, 220)
    Note over TP,DB: BAM, when the stream opens, key: id
    RS->>DB: SELECT timeperiods, exceptions, exclusions
    DB-->>RS: rows
    RS->>RS: protos by id (add_timeperiod_directive, unreadable cell logged)
    loop each proto
        RS->>TP: timeperiod(proto)
        RS->>RS: _timeperiods[id] = tp (failure logged, skipped)
    end
    loop each timeperiod with exclusions
        RS->>TP: resolve(excluded ids, _timeperiods)
    end
    loop each timeperiod with exclusions
        RS->>TP: check_cycle_or_clear_exclusions()
    end
    Note over TP,RS: every error is logged, the timeperiod is kept
    Note over RS,DB: dimension dump: _timeperiods cleared, then rebuilt<br/>from dimension_timeperiod (weekly ranges only)
    end
```

| | Engine | BAM |
|---|---|---|
| Source | `.cfg` files | tables `mod_bam_reporting_*`, then dimension dumps |
| Key | name | id |
| When | start and each reload | stream opening, and each dimension dump |
| Unknown exclusion, cycle | error counted, configuration refused | logged, timeperiod kept |
| Update | in place (`modify_object`) | everything cleared, then rebuilt |

## 7. Behaviour changes from the original code

These changes are intended; they fix defects of the original code. A comparator between the original algorithm (`timeperiod_utils`) and the library, over 474,000 cases and 33 exception shapes, shows no other difference.

- **Daylight saving time**: a range shortened by the switch to summer time is computed on the hour that exists; at the switch to winter time, a repeated hour is taken at its first occurrence; the skip interval of an exception (`/ N`) counts civil days, not 24-hour slices.
- **Days counted from the end of the month**: `day -1` is only valid on the last day of the month (the original code held it valid the whole month); `day -1 - 2` goes from the last day to the 2nd of the next month (the original code never found it valid).
- **Date missing in a year**: `february 29 - march 5` is not valid in years without February 29th (the original code held it valid from January 1st).
- **Exception precedence in `get_next_invalid_time`**: an exception covering the day replaces the weekly ranges, as in `get_next_valid_time`. The original code read the weekly ranges: a timeperiod excluding another one could stay invalid until midnight.
- **Cyclic exclusions**: a timeperiod that excludes itself, directly or through others, is refused. The original `Engine` code recursed until the stack overflowed.
- **Time range parsing**: hours above 24, minutes above 59 and `24:mm` with `mm > 0` are refused; the original parser accepted them.
- **BAM**: the exceptions and exclusions of timeperiods are now taken into account in the availability computation.

## 8. Performance

The google-benchmark micro-benchmarks of `common/benchmark/timeperiods_bench.cc` measure each consumer on the same timeperiod shapes: `BM_engine_*` (`Engine`), `BM_bam_*` (BAM, from the database text), `BM_agent_*` (the agent, with the original algorithm). They are built with the tests (`WITH_TESTING`):

```bash
ninja -C build timeperiods_bench
taskset -c 2 build/common/benchmark/timeperiods_bench --benchmark_repetitions=10 --benchmark_enable_random_interleaving=true
```

The program sets `TZ=:Europe/Paris`. Reference instants are fixed and in the future, because `Engine` raises a past instant to the current time. The table gives the minimum of 10 repetitions, on a single core; the noise is below 4%.

| Scenario | Before optimisations | Final |
|---|---|---|
| `BM_engine_check_24x7` | 230 ns | 82 ns |
| `BM_engine_check_workhours_outside` | 510 ns | 250 ns |
| `BM_engine_gnvt_workhours_search` (Saturday → Monday) | 499 ns | 252 ns |
| `BM_engine_gnvt_exceptions` (3rd Monday of the month) | 521 ns | 305 ns |
| `BM_engine_gnvt_exclusion` | 586 ns | 281 ns |
| `BM_engine_gnvt_exclusion_chain/16` | 594 µs | 331 µs |
| `BM_engine_gnvt_none` (`none` timeperiod) | 31 µs | 7 ns |
| `BM_engine_gnvt_long_exception_excl` (excluding a 5-year exception) | 298 µs | 1.4 µs |
| `BM_bam_duration_intersect_month_24x7` | 10.3 µs | 5.3 µs |
| `BM_bam_duration_intersect_month_exclusion` | 26.2 µs | 14.8 µs |

"Before optimisations" is the library once extracted, before the last performance changes:

- the search stops as soon as a valid instant is found;
- the local time zone is resolved once;
- a single civil day conversion per scanned day;
- the occurrence of an exception is computed directly instead of walking the exception from its start;
- a timeperiod with no range and no exception is not scanned;
- the exclusions are checked for cycles once, when the timeperiods are resolved, so the searches no longer keep the set of timeperiods being evaluated: 5 to 7% less on the exclusion chains (paired A/B measure), nothing measurable with a single exclusion.

For comparison, the agent, which keeps the original algorithm, measures 418 ns on `BM_agent_in_period_inside` and 905 ns on `BM_agent_next_valid_outside`, lookup by name included, against 81 ns and 252 ns for the equivalent `Engine` scenarios.

**Time zone of a host, a service or a contact.** `Engine` used to load it from its directive before each computation. It now loads it once, when the directive is set (`get_resolved_timezone()`). `BM_engine_timezone_resolve_named` (`:Europe/Paris`, 13 ns) and `BM_engine_timezone_resolve_empty` (no directive, 7 ns) measure that load, that is the cost saved per computation: 8 to 16% of a simple check such as `BM_engine_check_24x7`.

## 9. Tests

The unit tests are in `common/tests/timeperiods/` (`ut_common`):

- `get_next_valid_time/*`: the historical `Engine` tests, moved (weekdays, dates, skip intervals, precedence, exclusions, daylight saving time, time zones);
- `get_next_invalid_time.cc`, `calculate_time_from_*.cc`: characterisation of internal functions;
- `bam_legacy_timeperiods.cc`: replays the test configurations of the original BAM code, through the text parser; the library finds the right answer on all of them, exceptions and exclusions included;
- `exception_only_period.cc`, `empty_timerange.cc`, `unresolved_exclusion.cc`, `exclusion_cycle.cc`, `timeperiod_directive.cc`: one test per fixed defect (§7);
- `timezone_database.cc`: checks that the time zone database is available.

The `Engine` tests (`ut_engine`, filters `*imeperiod*` and `*configuration*`) and the BAM tests (`ut_broker`) cover each consumer's use. On the Robot side, the suites `bam/bam_pb.robot`, `broker-engine/notifications.robot` and `notifications2.robot` go through timeperiods.

## 10. Known limits

- **The agent** still uses `common/timeperiod_utils`, hence the original algorithm and its defects (§7). Moving it to the library is a separate piece of work.
- **Time zones**: `absl::LoadTimeZone` only knows IANA names. A POSIX string (`CET-1CEST`), which the original code accepted through `setenv`, gives the daemon's local time zone; `Engine` reports it as a configuration warning for the host, service or contact concerned. The local time zone is resolved on first use: a change of `/etc/localtime` is only seen after a restart.
- **BAM exceptions**: since version 23.04, nothing feeds the tables `mod_bam_reporting_timeperiods_exceptions` and `_exclusions` any more. The BAM computation can handle exceptions, but it receives none.
- **Exclusion chains**: the cost grows fast with depth (2.3 µs at depth 2, 37 µs at 8, 331 µs at 16), because each level runs its own day-by-day search.
