# Broker RRD stream — writing graphs and keeping late points

<!-- TOC -->
* [Broker RRD stream — writing graphs and keeping late points](#broker-rrd-stream--writing-graphs-and-keeping-late-points)
  * [1. Place of the module in Broker](#1-place-of-the-module-in-broker)
    * [Events received](#events-received)
  * [2. Components](#2-components)
    * [Configuration of the output](#configuration-of-the-output)
  * [3. RRD files](#3-rrd-files)
    * [3.1 Layout](#31-layout)
    * [3.2 Creation and template cache](#32-creation-and-template-cache)
    * [3.3 Values written](#33-values-written)
    * [3.4 librrd and rrdcached](#34-librrd-and-rrdcached)
  * [4. Writing a point](#4-writing-a-point)
    * [4.1 Contract with the failover](#41-contract-with-the-failover)
    * [4.2 Sequence](#42-sequence)
    * [4.3 Routing](#43-routing)
  * [5. Rebuild and removal of graphs](#5-rebuild-and-removal-of-graphs)
    * [5.1 Rebuild](#51-rebuild)
    * [5.2 Writing a rebuild batch](#52-writing-a-rebuild-batch)
    * [5.3 Removal](#53-removal)
  * [6. Retention: the problem and the principles](#6-retention-the-problem-and-the-principles)
    * [6.1 Why points arrive late](#61-why-points-arrive-late)
    * [6.2 Principles](#62-principles)
    * [6.3 Life cycle of a buffer](#63-life-cycle-of-a-buffer)
  * [7. Buffers](#7-buffers)
    * [7.1 Memory and budget](#71-memory-and-budget)
    * [7.2 Buffer files](#72-buffer-files)
    * [7.3 Start](#73-start)
    * [7.4 Lost buffer: recovery by a rebuild](#74-lost-buffer-recovery-by-a-rebuild)
  * [8. Merges](#8-merges)
    * [8.1 Choice of the buffer to merge](#81-choice-of-the-buffer-to-merge)
    * [8.2 Mutual exclusion with writes](#82-mutual-exclusion-with-writes)
    * [8.3 Stop and lifetime](#83-stop-and-lifetime)
  * [9. Merging a batch](#9-merging-a-batch)
    * [9.1 Algorithm](#91-algorithm)
    * [9.2 Building the temporary file](#92-building-the-temporary-file)
    * [9.3 COUNTER and DERIVE: the primer](#93-counter-and-derive-the-primer)
    * [9.4 After the merge](#94-after-the-merge)
    * [9.5 Failures](#95-failures)
  * [10. Concurrency](#10-concurrency)
  * [11. Operations](#11-operations)
    * [11.1 Logs](#111-logs)
    * [11.2 Statistics](#112-statistics)
  * [12. Accepted limits](#12-accepted-limits)
  * [13. Tests](#13-tests)
<!-- TOC -->

This document describes the RRD module of `Broker` (`broker/rrd/`, library `70-rrd.so`): where its events come from, how it writes the RRD files of the metric and status graphs, and how it keeps the points RRD refuses because they are older than the last update of their file, to merge them into this file later. The diagrams follow the code; the files named are in `broker/rrd/src/` unless stated otherwise.

## 1. Place of the module in Broker

The RRD stream does not read the database: it receives events already computed by `unified_sql`. On a standard platform, two `cbd` processes run on the central:

- `central-broker` receives the events of the pollers, writes them to the database with `unified_sql` and publishes, for each check, a point of each metric (`pb_metric`) and a point of the status of the service (`pb_status`);
- `central-rrd` receives them through a BBDO output (`centreon-broker-rrd`, TCP, port 5670 in `broker/config/central-broker.json.in`) and writes them to the RRD files with its `rrd` output.

```mermaid
flowchart LR
    subgraph poller["Poller"]
        E["centengine + cbmod"]
    end
    subgraph central["cbd central-broker"]
        U["unified_sql<br/>stream_storage.cc, rebuilder.cc"]
        MX1["muxer of the output<br/>centreon-broker-rrd"]
    end
    subgraph rrdcbd["cbd central-rrd"]
        IN["BBDO input :5670"]
        MX2["muxer of the rrd output"]
        F["failover<br/>(thread of the output)"]
        S["rrd::stream&lt;T&gt;"]
        RM["retention_manager"]
    end
    E -->|BBDO| U
    U -->|"pb_metric, pb_status,<br/>RebuildMessage,<br/>RemoveGraphsMessage"| MX1
    MX1 -->|BBDO TCP| IN
    IN --> MX2 --> F --> S
    S -->|"librrd or rrdcached"| RRD[("metrics/&lt;metric_id&gt;.rrd<br/>status/&lt;index_id&gt;.rrd")]
    S --> RM
    RM --> PROT[("&lt;id&gt;.prot")]
    RM -->|"merge, asio pool"| RRD
```

### Events received

The filter of the endpoint (`connector.cc`, `_rrd_stream_filter`) accepts only these events:

| Event | Producer | Handling |
|---|---|---|
| `storage::pb_metric` (BBDO 3) | `unified_sql`, `stream_storage.cc`: one per perfdata metric and per check, unless the index is locked | Point of the metric `metric_id`: `time`, `value`, `value_type`, `interval` (check interval × `interval_length`), `rrd_len` |
| `storage::pb_status` (BBDO 3) | `unified_sql`, `stream_storage.cc`: one per check done | Point of the status of the index `index_id`: `time`, `state` (last HARD state), `interval`, `rrd_len` |
| `storage::metric`, `storage::status` (BBDO 2) | `unified_sql` of a `cbd` in BBDO 2 | Converted to protobuf by their `convert_to_pb()` (`bbdo/storage/`), then handled as in BBDO 3: a single code path |
| `storage::pb_rebuild_message` | `unified_sql`, `rebuilder.cc` | Rebuild of the graphs from `data_bin` (§ 5) |
| `storage::pb_remove_graph_message`, `storage::remove_graph` | `unified_sql`, `stream.cc` (metrics or indexes removed) | Removal of the files and of their retention (§ 5.3) |

An event of another type gives a WARNING "RRD: unknown BBDO message received". `write_metrics` and `write_status` set to `false` make the stream ignore the metrics and the statuses respectively.

## 2. Components

| File | Role |
|---|---|
| `main.cc` | Entry point of the module: registers the `storage` events and the `RRD` layer (levels 1 to 7); parent `10-neb.so` |
| `factory.cc` | Reads the configuration of the `rrd` endpoint and builds the `connector` |
| `connector.cc` | Endpoint: declares the filter, resolves the paths (`realpath`, trailing `/`) and opens the `stream` that matches the backend |
| `stream.cc` | `stream<T>`: dispatches each event, writes the points, handles rebuilds and removals; owns the backend and the `retention_manager` |
| `lib.cc`, `lib.hh` | librrd backend: `rrd_update_r`, `rrd_updatex_r`, `rrd_lastupdate_r`, `rrd_info_r` |
| `cached.hh` | rrdcached backend (Unix socket or TCP on `localhost`): `UPDATE`, `FLUSH`, `FORGET`; files are created through librrd |
| `backend.hh` | Common interface, `update_result`, `last_update_in_refusal()` |
| `creator.cc` | Creation of the RRD files: template cache, `rrd_create_r2()`, merge sources |
| `retention_manager.cc` | Buffers of the refused points, memory budget, `.prot` files, choice and run of the merges |
| `merge.cc` | Merge of a batch into an RRD file with `rrd_create --source` |
| `proto/rrd_retention.proto` | Format of the buffer files (`MetricRetentionBatch`, `StatusRetentionBatch`) |

```mermaid
classDiagram
    class connector {
        open() stream
    }
    class stream~T~ {
        write(d) int
        flush() int
        stop() int
        statistics(tree)
        -_write_point(k, params, p)
        -_rebuild_data(rm)
        -_remove(k)
        -_end_rebuild(k, last)
    }
    class backend {
        <<interface>>
        open(path)
        open(path, len, from, step, type)
        update(t, value) update_result
        update(deque)
        remove(path)
        flush(path)
    }
    class lib
    class cached~T~
    class creator {
        create(...)
        create_exact(..., sources)
    }
    class retention_manager {
        route(k, t) route_decision
        set_last_update(k, t)
        add(k, params, p, last_update, rebuilding)
        remove(k)
        take_rebuilt(k)
        evaluate()
        stop()
    }
    class merge_into_rrd {
        <<function>>
    }
    connector ..> stream : creates
    stream *-- backend : _backend
    stream *-- retention_manager : _retention
    backend <|-- lib
    backend <|-- cached
    cached *-- lib : file creation
    lib *-- creator
    retention_manager ..> merge_into_rrd : on the pool
    merge_into_rrd ..> creator
    merge_into_rrd ..> lib
```

`stream<T>` is instantiated for three backends: `lib` (librrd directly), `cached<local::stream_protocol::socket>` (key `path`) and `cached<ip::tcp::socket>` (key `port`). `connector::open()` chooses in this order: `path`, then `port`, otherwise librrd.

### Configuration of the output

| Key | Role | Default |
|---|---|---|
| `metrics_path` | Directory of the metric RRD files and of their buffers; required with `write_metrics` | — |
| `status_path` | Directory of the status RRD files and of their buffers; required with `write_status` | — |
| `write_metrics`, `write_status` | Write the metrics, the statuses | `true` |
| `path` | Unix socket of rrdcached | librrd |
| `port` | TCP port of rrdcached on `localhost` | librrd |
| `cache_size` | Number of RRD file templates kept by the `creator` | 16 |
| `retention_buffer_orphan_interval` | A buffer that received nothing during this time is merged (s) | 3600 |
| `retention_merge_samples_threshold` | A buffer that reaches this number of points is merged | 2048 |
| `retention_buffer_memory_limit` | Memory of the points of all the buffers of the output, in bytes, at least 1 MiB; above it, the biggest ones go to disk | 268435456 (256 MiB) |

The three retention keys refuse 0 and a non-numeric value (`msg_fmt` naming the endpoint). An unknown key is ignored; `ignore_update_errors`, which had no effect, is ignored with a WARN that names the endpoint.

## 3. RRD files

### 3.1 Layout

Each metric has its file `<metrics_path>/<metric_id>.rrd`, each service has its status file `<status_path>/<index_id>.rrd`. `creator::_open()` creates them with `rrd_create_r2()`:

| Item | Value |
|---|---|
| Base step | 1 s |
| Data source | `DS:value:<TYPE>:<10 × interval>:U:U`: a single DS named `value`, of type GAUGE, COUNTER, DERIVE or ABSOLUTE (GAUGE for a status), heartbeat of 10 intervals |
| Fine archive | `RRA:AVERAGE:0.5:<interval>:<rrd_len / interval + 1>` |
| Hourly archive | `RRA:AVERAGE:0.5:3600:<rrd_len / 3600 + 1>`, only if the interval is under 3600 s |
| Permissions | `rrd_create` creates `rw-r-----`; the group is given write access, which rrdcached needs |

The interval comes from the event (60 s if it is 0); `creator` uses 300 s and 31 days if the interval or `rrd_len` reach it as 0. `lib::info()` reads this layout back (interval = `pdp_per_row` of the first archive × base step, retention, type): the merge uses it to create the file again with the same layout.

### 3.2 Creation and template cache

The first point of an identifier creates its file with a start at `t − 1`, so that this point is accepted. To avoid a call to `rrd_create` for each new metric, `creator::create()` keeps up to `cache_size` empty templates, one per combination (retention, interval, type), in the metrics directory (`tmpl_<from>_<len>_<step>_<type>.rrd`), and copies a template (`sendfile`) when its start is before the requested one. The cache is emptied at reload (`stream::update()` → `backend::clean()`). The rebuild and the merge create files without template.

### 3.3 Values written

`rrd_value()` (`merge.cc`) formats a value as RRD reads it, for the direct write as for the merge:

| Type | Value written |
|---|---|
| GAUGE | float (`{:f}`) |
| COUNTER, ABSOLUTE | unsigned integer |
| DERIVE | signed integer |
| Status | `100` (OK), `75` (WARNING), `0` (CRITICAL), `U` (UNKNOWN or other) |

A status point keeps the `Engine` state (capped at 3), not the value written: each state thus takes one byte in the buffer files.

The rebuild (`_rebuild_data`) writes the statuses the same way, `U` included: the UNKNOWN period stays a hole in the graph, as with a direct write, instead of receiving the previous state spread by the heartbeat.

### 3.4 librrd and rrdcached

| | librrd (`lib`) | rrdcached (`cached<T>`) |
|---|---|---|
| Write of a point | `rrd_update_r()` | `UPDATE <file> <t>:<v>`; rrdcached keeps the point in memory and writes it later |
| Refusal of a point too old | Message "illegal attempt to update using time X when last update time is Y" | Same message, with `Y.000000` |
| Other error | ERROR "RRD: failed to update value in file", point lost | Same; a connection error throws, and the failover handles it (reconnection) |
| Creation | `creator` | `creator` (rrdcached does not create files) |
| Write of a rebuild | `rrd_updatex_r(RRD_SKIP_PAST_UPDATES)` | `FLUSH`, then librrd as on the left |
| Removal | `remove()` | `FORGET`, then `remove()` |
| `flush(path)` before a merge | nothing | `FLUSH`, which throws on failure |

A refusal is not an error of the backend: `update()` returns an `update_result`: its `outcome` (`written`, `refused` or `failed`) and, with a refusal, the `last_update` read in it, and the stream decides (§ 4). `last_update_in_refusal()` reads Y in the message, fractional part ignored; 0 if the message does not have this form. With rrdcached, the merge calls `flush()` from a pool thread while the stream writes from the failover thread: the socket is guarded by `_socket_m`.

**Versions.** The module needs librrd 1.5.0 at least: `rrd_updatex_r()` with `RRD_SKIP_PAST_UPDATES` (`update --skip-past-updates`) and `rrd_create_r2()` with sources (`create --source`) come from this version, and the build fails with an older one. The packaged distributions all ship a more recent one: 1.7.0 (EL8), 1.7.2 (EL9, Debian 12 and 13, Ubuntu 22.04 and 24.04), 1.8.0 (EL10). Two behaviours were checked on 1.7.2 only: the rules building the temporary file (§ 9.2) and the form of the refusal message read by `last_update_in_refusal()`. If this message changes, each refusal gives the unknown format WARNING and the point goes to the buffer with an unknown L (§ 4.3): nothing is lost, but each next point is tried again.

## 4. Writing a point

### 4.1 Contract with the failover

The stream is driven by the thread of its `failover` (`broker/core/src/processing/failover.cc`):

| Call | When | What the stream does | Returns |
|---|---|---|---|
| `write(d)` | For each event read from the muxer | Handles the event, then `_retention->evaluate()` | 1: the event is acknowledged at once |
| `flush()` | When neither the muxer nor the stream has anything to read: right after writes, otherwise at most once a second | `_retention->evaluate()` | 0 |
| `stop()` | At stop, and at a reload that creates the stream again | `_retention->stop()` (§ 8.3) | 0 |
| `update()` | At a reload that keeps the stream | Empties the template cache | — |
| `read()` | — | Throws `exceptions::shutdown`: the stream produces nothing | — |
| `statistics()` | Statistics of the endpoint | Those of the retention (§ 11.2) | — |

Acknowledging a buffered point loses nothing at a clean stop: `stop()` writes the buffers to disk. On the other hand, a write to a file being merged waits for the end of the merge before returning: the event is acknowledged only once written, and the next ones stay in the muxer (§ 8.2).

### 4.2 Sequence

```mermaid
sequenceDiagram
    participant F as failover
    participant S as stream
    participant R as retention_manager
    participant B as backend
    F->>S: write(pb_metric)
    S->>R: event_received()
    alt metric being rebuilt
        S->>R: add(k, params, p, 0, rebuilding = true)
    else
        S->>S: _write_point(k, params, p)
        S->>R: route(k, t)
        Note over S,R: k has a buffer: merge_guard(k) waits for the end of a merge of this file, then route(k, t) again
        alt duplicate (t == known L)
            S-->>S: ERROR "ignored update error"
        else buffer (t < known L)
            S->>R: add(k, params, p, 0)
        else write, write_with_buffer
            S->>B: open(path), otherwise creation (start t − 1)
            S->>B: update(t, value)
            alt written
                S->>R: set_last_update(k, t), if k has a buffer
            else refused, Y == t
                S-->>S: ERROR "ignored update error"
            else refused, Y < t or unknown
                S-->>S: WARNING "late point … buffered for merge"
                S->>R: add(k, params, p, Y)
            else other error
                S-->>S: ERROR "failed to update value", point lost
            end
        end
    end
    S->>R: evaluate()
    S-->>F: 1
```

### 4.3 Routing

A point is always tried directly, unless the retention already knows the last update L of its file, learnt from a refusal and kept in the buffer of the identifier (`retention_manager::route()`):

```mermaid
flowchart TD
    P["point (k, t)"] --> Q{"buffer of k<br/>with a known L?"}
    Q -->|no| W["direct write"]
    Q -->|"yes, t > L"| W
    Q -->|"yes, t == L"| DUP["duplicate ERROR<br/>point dropped"]
    Q -->|"yes, t < L"| BUF["buffer<br/>no attempt (DEBUG)"]
    W --> RES{"result"}
    RES -->|written| OK["set_last_update(k, t):<br/>L moves on if a buffer exists"]
    RES -->|"refused, Y == t"| DUP
    RES -->|"refused, Y < t"| LATE["late point WARNING<br/>buffer, L = Y"]
    RES -->|"refused, Y unreadable"| LATE2["unknown format WARNING<br/>buffer, L unknown"]
    RES -->|other error| ERR["ERROR, point lost"]
```

Consequences:

- **Data in order costs nothing more.** Ordered data are written directly, without buffer or merge: the only extra cost is the lookup of the identifier in the buffer table.
- **One refusal per episode.** After the first refusal, L is known: the next older points go to the buffer without a write attempt, with a DEBUG log. The WARNING is thus logged once per out-of-order episode and per identifier. A point written successfully moves L on.
- **The exact duplicate stays an ERROR.** A point at L is the last point already written: `Engine` should never send it twice. It reveals a duplicate sent by `Engine`; the teardown of the Robot tests (`tests/resources/resources.resource`) fails if it finds it. Only the duplicate of L is detected: a duplicate of an older point goes to the buffer like a late point, and the merge handles it harmlessly.
- **If Y can't be read**, the point goes to the buffer with an unknown L: the next point is tried again, and gives a WARNING again if it is refused.

## 5. Rebuild and removal of graphs

### 5.1 Rebuild

A rebuild, requested from the Centreon interface, builds the metric and status files again from `data_bin`. `unified_sql` (`rebuilder.cc`) sends three kinds of `RebuildMessage`:

```mermaid
sequenceDiagram
    participant U as unified_sql (rebuilder)
    participant S as RRD stream
    participant R as retention_manager
    participant B as backend
    U->>S: START {metric_id → index_id}
    loop for each metric, then its status
        S->>S: _remove(k): waits for a merge of the file
        S->>R: remove(k): buffer and .prot removed
        S->>B: remove(file)
    end
    Note over S: identifiers marked "being rebuilt"
    U-)S: current pb_metric of a metric being rebuilt
    S->>R: add(k, …, rebuilding = true): set aside, never merged
    U->>S: DATA {metric_id → points from data_bin}
    S->>B: creation without template (start = 1st point − interval)
    S->>B: update(batch) with RRD_SKIP_PAST_UPDATES
    Note over S: last_rebuilt = time of the last rebuilt point
    U->>S: END {metric_id → index_id}
    S->>R: take_rebuilt(k): points set aside (memory and disk)
    loop for each point set aside
        alt t == last_rebuilt
            S-->>S: DEBUG, already written by the rebuild
        else
            S->>S: _write_point(k, params, p): normal routing
        end
    end
```

- The statuses are rebuilt from the `status` field of the points of the metrics: 100, 75, 0, or `U` for a state above 2 (§ 3.3); an index shared by several metrics is rebuilt once.
- The current points received between START and END go to the buffer of their identifier, marked `rebuilding`: it benefits from the memory budget and from the write to disk at stop, and it is left out of the choice of merges until END. Waiting for them by blocking the stream is not possible: END comes through the muxer, behind them.
- At END, a point more recent than the rebuild is written directly; a point at `last_rebuilt` is dropped without the duplicate ERROR; an older point is refused by RRD and goes to the retention: it may be missing from `data_bin` (backlog point arrived after the database was read), and the merge keeps it.
- A rebuild interrupted by a stop of `cbd` does not resume at restart: the points set aside are on disk and will be merged as late points.

### 5.2 Writing a rebuild batch

`backend::update(deque)` writes a sorted batch in one call with `RRD_SKIP_PAST_UPDATES`: a point that is not more recent than the last update is skipped instead of making all the next points lost. With rrdcached, the file is first flushed with `FLUSH`, then written by librrd, since an rrdcached `UPDATE` stops at the first refused value.

### 5.3 Removal

`RemoveGraphsMessage` (list of metrics and indexes) and the old `remove_graph` remove the file and the retention of each identifier (`stream::_remove()`): the `merge_guard` is taken (waiting for the end of a merge of this file), the buffer and its `.prot` are removed, then the RRD file (`FORGET` first with rrdcached). Both also remove the identifier from the running rebuilds.

## 6. Retention: the problem and the principles

### 6.1 Why points arrive late

RRD accepts a point only if it is strictly after the last update (L) of its file. The points of an identifier do not always arrive in order: backlog of a poller after an outage, queues of a muxer reloaded from disk, RRD file written by another tool, later pollers in high availability. Such a point is refused by RRD: the retention keeps it until it can be merged into its file.

### 6.2 Principles

1. **No point lost**, whatever the type (GAUGE, COUNTER, DERIVE, ABSOLUTE, status): a point refused because it is late is kept, then merged into its file.
2. **Data in order costs nothing more**: ordered data are written directly (§ 4.3).
3. **The duplicate ERROR stays a detector** reserved to the exact duplicate; a late point gives a WARNING, once per episode.
4. **No design for crashes**: a crash already loses what the muxer queues and rrdcached keep in memory. On the other hand, **a clean stop or a reload loses nothing**, unless the buffers can't be written (full disk, permissions): their points are then missing from the graphs, but they stay in the `data_bin` table, and a rebuild of these graphs recovers them (see § 7.4).
5. **The format of the buffers can evolve** from one `Broker` version to the next without being misread: protobuf, fields never reused.

### 6.3 Life cycle of a buffer

There is one buffer per identifier (`key` = identifier and "status" boolean) that had at least one late point, or one point set aside by a rebuild.

```mermaid
stateDiagram-v2
    [*] --> Memory: add() after a refusal
    [*] --> Disk: start, .prot file found
    Memory --> Memory: add() of a point
    Memory --> Disk: memory budget exceeded or stop()
    Disk --> Mixed: add() of a point
    Mixed --> Disk: memory budget exceeded or stop()
    Memory --> Merging: chosen (orphan, size, complete episode, end of episode)
    Disk --> Merging: chosen
    Mixed --> Merging: chosen
    Merging --> [*]: success, no point left
    Merging --> Primer: success, COUNTER or DERIVE
    Merging --> Disk: failure, points written to disk, retry delay
    Primer --> Memory: add() of a point
    Primer --> [*]: orphan without point (_scan)
    Memory --> [*]: remove() or START of a rebuild
    Disk --> [*]: remove() or START of a rebuild
    [*] --> SetAside: add() during a rebuild
    SetAside --> SetAside: add() of a point, memory budget exceeded or stop()
    SetAside --> [*]: take_rebuilt() at the END of the rebuild, or remove()
```

"Mixed" is a buffer with points on disk and in memory. New points always go to memory; those on disk are read only at the merge. The "SetAside" state is a buffer marked `rebuilding`: never merged, its points, in memory or on disk, are written by the stream at the END of the rebuild (§ 5.1). The "Primer" state is an empty buffer that only keeps the last merged point of a COUNTER or DERIVE (§ 9.3) and its date L.

Content of a buffer (`retention_manager::buffer`):

| Field | Role |
|---|---|
| `params` | Interval, `rrd_len`, type: to create the file again if it is gone, and for the end of episode criterion |
| `memory_points` | Points in memory, in their arrival order |
| `primer` | Primer of a COUNTER or DERIVE |
| `on_disk`, `disk_points` | `.prot` file present and number of points in it |
| `last_update` | L known from a refusal, 0 if unknown (§ 4.3) |
| `episode_end`, `newest_time` | L known at the first point of the episode (empty buffer), and newest time among the points of the episode: for the complete episode criterion |
| `last_activity`, `events_at_activity` | Reception of the last point (`steady_clock`) and number of events received by the stream at that time (§ 8.1) |
| `no_merge_before`, `failure_count`, `last_error` | Retry delay after a failed merge (§ 9.5) |
| `in_merge`, `rebuilding` | Being merged; set aside by a rebuild |
| `generation` | Changes when the buffer is removed and created again: a merge thus recognizes a buffer that is not its own anymore |

## 7. Buffers

### 7.1 Memory and budget

The points of a buffer are in one `std::vector<retention_point>` (`memory_points`), in the format of the merge: a merge **moves** them into its request without copying them when the buffer has no file, and only the write to disk converts them to the `times` and `values` fields. The `_memory` counter follows the **allocated capacity** of the vector, not its size, plus a flat 256 bytes per buffer: it is adjusted by the change of capacity at each addition, and a vector doubles its capacity when full. When points leave the memory (written to disk, merged), the vector is replaced by a new one: `clear()` would keep its capacity and the budget would never be freed.

When the memory of the points (`_memory` minus the flat parts) exceeds `retention_buffer_memory_limit`, `_spill_if_needed()` sorts the buffers by capacity and appends the biggest ones to their file, from the biggest to the smallest, until the memory is under **half** the limit. The gap of half the limit avoids sorting and writing again at each point once the limit is reached; the biggest first writes the fewest files for the memory freed. The points written are not merged sooner: they count for the size threshold and wait for their criterion. After a failed write, no other one is tried for 60 s. The flat parts do not count in the limit: writing a buffer to disk does not free its own, and with many buffers (a million flat parts make 256 MiB), the memory would never go down and each point would trigger a sort and a write. The total memory is thus at most the limit plus 256 bytes per buffer. A limit under 1 MiB is refused by the configuration: the buffers would go to disk almost at each point.

### 7.2 Buffer files

The buffer of an identifier has a single file, next to its RRD file: `<metrics_path>/<metric_id>.prot` or `<status_path>/<index_id>.prot`. Each write **appends** a message to it (`_append_to_disk()`, `O_APPEND`):

```
<metric_id>.prot = MetricRetentionBatch | MetricRetentionBatch | …
                   interval rrd_len value_type times[] values[] (primer_time primer_value)
```

| Message | Fields | Size per point |
|---|---|---|
| `MetricRetentionBatch` | `interval`, `rrd_len`, `value_type`, packed `times` and `values`, `optional` `primer_time` and `primer_value` | about 13 bytes |
| `StatusRetentionBatch` | `interval`, `rrd_len`, packed `times` and `states` (one byte per state) | about 6 bytes |

Protobuf reads concatenated messages as their merge: `repeated` fields are put end to end, and for a scalar present, the last one wins. The primer is `optional`: in proto3, a scalar at 0 is not written, and without explicit presence a primer of value 0 would take the value of a previous primer. An append whose write fails is undone by truncating the file to its previous size; the points stay in memory. The format has no version number: a field is never reused, a new field takes a new number.

### 7.3 Start

The constructor of the `retention_manager` goes through `metrics_path` and `status_path` (`_load()`):

- the `*.rrd.tmp` and `*.rrd.to_merge` left by an interrupted merge are removed (INFO);
- each `<id>.prot` becomes an empty buffer in memory, marked "on disk", **without loading its points**: `read_header()` goes through the field tags with a `CodedInputStream`, reads `interval`, reads only the length of the packed field of the values and skips it. The number of points follows: 8 bytes per value of a metric, 1 byte per state of a status. The start time thus does not depend on the volume of the buffers, and the memory stays bounded even after a backlog of several gigabytes;
- a file whose content can't be decoded (truncated, corrupted) is removed with an ERROR giving its path, its size, and the graph to rebuild (see § 7.4); a file that can't be opened is kept with an ERROR, and ignored until the next start;
- the last activity of a buffer read back is the start time: it is not declared "end of episode" at once, since a stop often happens in the middle of a backlog, which the muxer and the pollers resume afterwards.

The `rrd_len` and the type of a buffer read back are known only at the merge, when the file is read in full.

### 7.4 Lost buffer: recovery by a rebuild

A buffer can be lost: unreadable `.prot` file (cbd killed during a write, failed truncation on a full disk), or failed write at stop. The stream does not try to repair the file: `unified_sql` inserts each point into the `data_bin` table at the same place where it creates the `pb_metric` sent to RRD (`stream_storage.cc`), so a buffered point is also in the database. A rebuild of the graphs of the service recovers it. The ERROR names the graph to rebuild: the metric for a metric buffer, the index for a status buffer.

Limits:

- with `store_in_data_bin` disabled, nothing is in the database and the points are lost;
- `data_bin` stores the value as a `float` (about 7 significant digits): the rebuild of a COUNTER or DERIVE of large value gives approximate rates;
- the rebuild is manual: someone has to read the ERROR or notice the hole in the graph;
- a status is in `data_bin` only with a metric: the status buffer of a service without perfdata can't be recovered;
- a rebuilt status is the `status` column of `data_bin`, the current state (`ss.state()`), while the status written live is the last hard state (`ss.last_hard_state()`, `stream_storage.cc`): with SOFT states, the rebuilt status differs from the lost one.

## 8. Merges

### 8.1 Choice of the buffer to merge

Merges run **one at a time**. A buffer is a candidate according to four criteria, in this order of priority (`_eligible()`):

| Criterion | Condition | Role |
|---|---|---|
| Orphan | Nothing received for `retention_buffer_orphan_interval` (3600 s) | Safety net: long interval, stopped flow, buffer read back at start without traffic |
| Size | At least `retention_merge_samples_threshold` points (2048), memory and disk, **and** nothing received for 2 s (`settle_delay`), except at 4 times the threshold | The graphs are rebuilt by steps during a very long backlog |
| Complete episode | The newest point of the episode, plus one interval, reaches the L known at the start of the episode, **and** nothing received for 2 s (`settle_delay`) | A backlog received at once (a poller that reconnects) is merged as soon as it ends, without waiting 3 intervals |
| End of episode | Nothing received for 3 intervals of the metric (`activity_threshold`), **and** the stream received other events since | Normal case: a buffer that no longer grows matches a finished out-of-order episode |

No criterion applies to a buffer being merged, being rebuilt, empty, or whose retry delay is still running. The 2 s wait of the size and complete episode criteria lets a burst end: a backlog received at once is merged in one go, instead of being cut at the threshold with a tail waiting for the end of its episode. A buffer that never calms down (points more frequent than 2 s) is merged anyway at 4 times the threshold, to bound the memory. A backlog with a gap (poller stopped part of the time) is never complete: it waits for the end of its episode. The condition on the other events prevents a pause of the whole flow (poller disconnected, `Engine` stopped) from declaring all the buffers finished at once and merging them a second time when the flow resumes. The size threshold does not depend on the memory budget: a merge rewrites the whole RRD file, its cost depends on the size of the file and not on the number of points, hence a threshold of a few thousand points (2048 points are a bit more than a week at 5 min).

```mermaid
flowchart TD
    EV["evaluate()<br/>write(), flush()"] --> B{"merge posted<br/>or stopping?"}
    B -->|yes| X["nothing"]
    B -->|no| C{"candidates waiting<br/>or scan due?"}
    C -->|no| X
    C -->|yes| POST["_post_job(): _busy = true<br/>task posted on the pool"]
    POST --> RUN["_run_job() on a pool thread"]
    RUN --> NJ["_next_job()"]
    NJ --> L{"candidate list empty?"}
    L -->|"yes, scan due"| SCAN["_scan(): orphans (oldest first),<br/>big ones (biggest first),<br/>complete episodes (oldest first),<br/>finished episodes (oldest first)"]
    L -->|"yes, otherwise"| IDLE["_busy = false"]
    SCAN --> L2{"candidates?"}
    L2 -->|no| IDLE
    L2 -->|yes| POP
    L -->|no| POP["pop a candidate"]
    POP --> RE{"still there and<br/>criterion still true?"}
    RE -->|no| L
    RE -->|yes| M["_merge(job)"]
    M --> NEXT{"stop requested?"}
    NEXT -->|no| POST2["post the next task"]
    POST2 --> RUN
    NEXT -->|yes| IDLE
```

- **Evaluation**: `evaluate()` is called after each event by `write()`, and by `flush()`, which the failover calls when the queue is empty, then when idle at most once a second. It boils down to an O(1) test, without lock when no buffer exists and no summary is pending (`_summary_pending`), or while a job is posted (`_job_posted`, copy of `_busy`: the job posts the next one itself); all the buffers are scanned at most every 2 s (`scan_interval`). A buffer that reaches the size threshold does not trigger a scan at once: it waits until it stops growing (`settle_delay`), and the next scan finds it. No dedicated timer.
- **Candidate list**: a scan fills a list of identifiers (never pointers), popped afterwards. Each candidate is checked again just before its merge, since it may have received a point or disappeared since the scan.
- **Chaining**: at the end of a merge, the task itself posts the next one, without waiting for traffic. Only one task exists at a time (`_busy`): the shared pool runs only one merge of this output at a time, without a dedicated thread.
- The scan also removes the buffers that only keep a primer and have become orphans.

### 8.2 Mutual exclusion with writes

A write and a merge of the same file never overlap. The merge sets `_merging_key` (the identifier being merged) under `_merging_key_m` when it starts on the pool, not when it is posted. The `merge_guard` of the stream takes `_merging_key_m` (`absl::Mutex`, `LockWhen`) once the target file is no longer being merged; it keeps the mutex during the whole write, so a merge that starts also waits for the end of the write in progress. `_merging_key` is annotated `ABSL_GUARDED_BY(_merging_key_m)` and `merge_guard` is an annotated scoped lock: clang with `-Wthread-safety` checks that `_merging_key` is never read or written outside the lock.

The stream takes the `merge_guard` only for an identifier that has a buffer. A merge only runs on an identifier with a buffer, and only the stream creates buffers: without buffer, no merge of this file runs, and none can start during the write. A merge that just ended renamed its file before removing the buffer under `_data_m`, which `route()` takes: the write sees the merged file. So `route()` answers `write` for an identifier without buffer, written without `merge_guard` nor `set_last_update()`, and `write_with_buffer`, `buffer` or `duplicate` otherwise; the stream then takes the `merge_guard` and asks `route()` again, since the merge waited for may have changed or removed the buffer. A point of an identifier without buffer thus takes one read lock of `_data_m`, even while other files are merged, and none at all when no buffer exists (`has_buffers()`, atomic counter `_buffer_count`).

```mermaid
sequenceDiagram
    participant F as failover thread
    participant P as pool thread
    participant M as _merging_key_m
    P->>M: _merging_key = k (merge of k)
    F->>M: merge_guard(k): _merging_key == k, wait
    Note over F: the stream is blocked,<br/>the next events stay<br/>in the muxer, unacknowledged
    P->>P: FLUSH, rrd_create --source, fsync, rename
    P->>M: _merging_key = empty, Unlock
    M-->>F: wake up (condition of LockWhen evaluated again)
    F->>F: route, write in the merged file
    F->>M: end of the merge_guard
```

The blocking happens only if a point targets the file during its merge, and lasts at most the remaining time of this merge. A write to another file goes through without waiting. The alternative, keeping these events in RAM and acknowledging them, would lose them at a clean stop.

### 8.3 Stop and lifetime

The merge task captures `this`, as `docs/conventions/broker.md` § Streams, endpoints, events asks for an object that owns files: the `retention_manager` owns the `.prot` buffer files, and `stop()` waits for the running task (`_not_busy`) before it saves the buffers. With `shared_from_this()`, the last owner could be this task, and the buffers would be saved on a pool thread after the next stream had read them.

```mermaid
sequenceDiagram
    participant F as failover
    participant S as stream
    participant R as retention_manager
    participant P as pool
    F->>S: stop()
    S->>R: stop()
    R->>R: _stopping = true
    alt merge running
        R->>R: Await(!_busy), without time limit
        P->>R: end of the merge, posts nothing, _busy = false
    else task posted but not started
        P->>R: sees _stopping, _busy = false, no merge
    end
    loop each buffer with points in memory
        R->>R: _write_to_disk()
    end
    R-->>S: INFO "N retention buffers written to disk"
```

- The wait has no limit: a merge is bounded in time and `rrd_create_r2()` can't be interrupted. A limited wait would lose the batch in progress and, at a reload, let the old merge rename a file the new stream already writes to.
- A buffer that only contains a primer is not written: otherwise, one small file per merged counter.
- The destructor of the `retention_manager` calls `stop()` if it was not called. In the stream, `_retention` is declared after `_backend`: it is destroyed first, while the backend it uses for `FLUSH` still exists.

## 9. Merging a batch

### 9.1 Algorithm

`merge_into_rrd()` (`merge.cc`) merges a batch into its RRD file with librrd, never through rrdcached. The batch gathers the points of the `.prot` file (if any) and those in memory; it is sorted by time (stable sort) and keeps one point per time, the last received: `rrd_update` would stop at the first time that does not increase and lose the next ones.

```mermaid
flowchart TD
    A["batch: .prot + memory<br/>sorted, deduplicated"] --> E{"RRD file exists?"}
    E -->|no| NEW["create &lt;rrd&gt;.tmp with the parameters of the buffer<br/>(start = 1st point − interval)<br/>write the points, fsync, rename"]
    E -->|yes| FL["flush(): rrdcached FLUSH<br/>(failure → merge failed)"]
    FL --> LU["L = rrd_lastupdate_r()<br/>layout = rrd_info_r()"]
    LU --> SPLIT["split the batch:<br/>before L / at L (ignored, DEBUG) / after L"]
    SPLIT --> BF{"points before L?"}
    BF -->|yes| TM["create &lt;rrd&gt;.to_merge: fine archive only,<br/>updates from temp_updates()"]
    TM --> TMP["create &lt;rrd&gt;.tmp: rrd_create_r2<br/>start = exact L<br/>sources = .to_merge then &lt;rrd&gt;"]
    TMP --> SY["fsync, mode and group of the original file"]
    SY --> RN["rename &lt;rrd&gt;.tmp → &lt;rrd&gt;"]
    RN --> AF
    BF -->|no| AF["write the points after L<br/>in the file"]
    AF --> CL["temporary files removed<br/>(on error too)"]
```

Key points:

- **The batch wins over the file.** `rrd_create --source` takes, for each row, the value of the first source that knows it. The temporary file of the batch comes first: a late point replaces a row the file had filled, for example by interpolation over the heartbeat of 10 intervals.
- **Exact start at L.** The result starts at the `last_update` of the file, read by `rrd_lastupdate_r()` after the `FLUSH` and while the writes to this file are blocked. With this start, the row being filled, the last raw value (`last_ds`) and the accumulators of the file are kept, and the next rate of a COUNTER is right. Without a start, the result would take the `last_update` of the temporary file, up to one hour in the future, and the current points would be refused.
- **Points after L**: a point of the batch after L (rebuild, L unknown at the refusal) is simply written after the `rename`.
- **No file**: if it is gone (manual removal, `remove_graph` followed by late points), it is created again from the batch with the parameters kept in the buffer.
- **`fsync` before `rename`**: `rrd_create` writes without `fsync`. After a crash of the machine, a `rename` that reached the disk before the content would leave an empty file, and the whole history of the metric would be lost. The result also gets the mode and group of the original, so that rrdcached can still write to it.
- **No `FORGET`** after the merge: rrdcached has nothing pending for this file after the `FLUSH`, and the writes are blocked until the `rename`.
- **On error**, the RRD file is untouched (the `rename` is the last step before writing the points after L) and the temporary files are removed.

### 9.2 Building the temporary file

A naive merge loses or invents rows. `temp_updates()` builds the updates of the temporary file with these rules, checked on rrdtool 1.7.2:

| Rule | Reason |
|---|---|
| Fine archive only in `.to_merge` | librrd chooses the candidates of a row by source, then by resolution: an hourly archive of the temporary file would come before the real fine rows of the file and overwrite them. The result keeps its two archives; its hourly archive is computed again from the fine rows of both sources |
| An update `U` at `t − interval` before any point at least two intervals after the previous one | An update stands for the whole interval since the previous one: without this `U`, the heartbeat of 10 intervals would spread the point over the gap before it, and these invented values would overwrite the real rows of the file. A shorter gap is the jitter of the checks (61 s for an interval of 60 s), not a missing point: a `U` there would make the next rate of a COUNTER or DERIVE unknown |
| A final update `U` at the end of the hour of the last point (at least one interval after it) | A row is written only once an update passes it: without this `U`, the last point would stay in the row being filled of the temporary file. At the end of the hour, it also lets librrd compute the hour of the result with the merged points |
| The temporary file starts one interval before its first point (or before the primer) | The first point is accepted and fills its own row |

Example, interval 300 s, L = 10800, batch of three late points:

```
batch            : 9000:a   9300:b   9900:c
.to_merge start  : 8700
updates          : 9000:a   9300:b   9600:U   9900:c   10800:U
                                     └ gap     └ point  └ end of the hour of 9900
<rrd>.tmp        : start 10800 (= L), sources .to_merge then <rrd>
```

### 9.3 COUNTER and DERIVE: the primer

RRD stores only rates: the rate of a COUNTER or DERIVE point is computed from the previous point. The first point of a batch has no predecessor in the temporary file, so its rate is unknown. After a successful merge of a COUNTER or DERIVE, the last merged point becomes the **primer** of the buffer (`primer`); the next merge writes it first in the temporary file, separated from the first point by a `U` if it is at least two intervals before it (same rule as above). The primer is kept apart from the points: a buffer that only contains it triggers no merge, and it is written to the `.prot` only with points. It disappears when the buffer becomes an orphan.

### 9.4 After the merge

```mermaid
flowchart TD
    R["result of merge_into_rrd()"] --> G{"buffer still there,<br/>same generation?"}
    G -->|no| DROP["nothing: the buffer was removed<br/>(remove, rebuild), with its points"]
    G -->|yes| OK{"success?"}
    OK -->|yes| S1["merge counters, failures reset<br/>.prot removed<br/>primer = last point (COUNTER, DERIVE)"]
    S1 --> S2{"no point left,<br/>no primer?"}
    S2 -->|yes| ER["buffer removed:<br/>end of the episode, L forgotten"]
    S2 -->|no| KEEP["buffer kept with L"]
    OK -->|no| F1["memory points put back first<br/>then written to the .prot<br/>retry delay, failure counted"]
```

If the buffer was removed before the merge started, the merge does nothing. If it is removed during the merge (`remove_graph`, START of a rebuild), the removal waits for the end of the merge under the `merge_guard`, then removes the merged file; no file is created again by the `rename`.

### 9.5 Failures

Possible causes: corrupted RRD file, permissions, full disk, failed rrdcached `FLUSH`. A failing buffer is never given up: its retry delay starts at 120 s (`retry_delay`) and doubles at each consecutive failure up to 3600 s (`max_retry_delay`): 120, 240, 480, 960, 1920, then 3600 s. It is reset after a success. The buffer thus resumes by itself when the cause disappears; a corrupted file costs only one attempt per hour, until the rebuild that removes it. The memory points of a failed merge are appended at once to the `.prot` file, after those of the disk, which stayed there: a crash before the next merge does not lose them, and a failing buffer no longer takes memory. If this write fails too (full disk), they stay in memory. New late points keep going to the buffer, bounded by the memory budget. A `.prot` file whose content can't be decoded at merge time is removed with an ERROR, and the merge goes on with the points in memory. A `.prot` file that can't be opened (too many open files, permissions) is kept: the merge fails and is retried like any other.

## 10. Concurrency

| Thread | Runs |
|---|---|
| Failover thread of the output | `write()`, `flush()`, `stop()`, `update()` of the stream: routing, direct write, rebuild, removal, `evaluate()`, buffers written to disk (budget, stop) |
| A thread of the shared asio pool (`common::pool`) | `_run_job()`: choice and run of a merge, then posting of the next one; one task per output at a time |

| Lock | Guards |
|---|---|
| `retention_manager::_data_m` (`absl::Mutex`) | Buffer table, memory counter, `_busy`, `_stopping`, candidates, statistics. Never held during `merge_into_rrd()`; held while a `.prot` is written (budget, stop, failed merge) and while `take_rebuilt()` reads a `.prot` |
| `_merging_key_m` (`absl::Mutex`) | Identifier being merged (`_merging_key`); held by the `merge_guard` during a whole write of the stream, if the identifier has a buffer |
| `cached::_socket_m` | rrdcached socket, shared by the stream (`UPDATE`) and the merge (`FLUSH`) |

## 11. Operations

### 11.1 Logs

Logger `rrd`.

| Level | Message | When |
|---|---|---|
| ERROR | `RRD: ignored update error in file '…': time … is the last update time of the file` | Exact duplicate of the last point, at each duplicate. Makes the teardown of the Robot tests fail |
| WARNING | `RRD: late point at … for '…', older than its last update …: buffered for merge` | First late point of an episode |
| WARNING | `RRD: late point at … for '…', the last update of the file can't be read in the refusal: buffered for merge` | Refusal whose date can't be read |
| ERROR | `RRD: failed to update value in file '…': …` | Other write error: point lost |
| DEBUG | `RRD: late point at … for '…' buffered` | Next point of an episode, without a write attempt |
| DEBUG | `RRD: … points merged into '…' in … ms` / `RRD: merge into '…' failed: …` | Each merge |
| INFO | `RRD: … retention merges done (… points, … ms on average), … buffers waiting` | Summary, at most every 10 min, if merges were done |
| ERROR | `RRD: … retention buffers can't be merged into their RRD file (…), last error: …` | Summary of the failures, at most every 10 min, up to 10 files named |
| INFO | `RRD: all the retention buffers can be merged again` | End of the failures |
| INFO | `RRD: … retention buffers found on disk` / `RRD: … retention buffers written to disk` | Start, stop |
| INFO | `RRD: removing '…' left by an interrupted merge` | Start |
| ERROR | `RRD: retention buffer '…' (… bytes) is unreadable, it is removed: …` | `.prot` file whose content can't be decoded; the message names the graph to rebuild |
| ERROR | `RRD: cannot open retention buffer '…': …, it is ignored until the next start` | `.prot` file that can't be opened at start; it is kept |
| WARN | `RRD: 'ignore_update_errors' of endpoint '…' is no longer used, it can be removed` | Configuration that still sets this key, at the creation of the endpoint |
| WARN | `RRD: cannot remove retention buffer '…', it is emptied: …` | `.prot` file whose points are merged or dropped and that can't be removed; emptied, it is removed at the next start |
| ERROR | `RRD: cannot remove nor empty retention buffer '…': …, its points will be merged again` | Same, and the file can't be emptied either: its old points come back at the next merge, rebuild or start |
| ERROR | `RRD: … retention buffers (… points) could not be written to disk, …` | Stop: buffers not written (full disk, permissions), points to recover with a rebuild |
| ERROR | `RRD: could not open/stat/write/truncate retention buffer '…'` | Failed write of a `.prot` |
| DEBUG | `RRD: memory limit of the retention reached, … buffers written to disk, … bytes left in memory` | Memory budget exceeded |

Merges are logged at DEBUG and failures are grouped: a one-week backlog on 100,000 metrics or a full disk would otherwise produce hundreds of thousands of lines.

### 11.2 Statistics

Added to those of the endpoint (`stream::statistics()`):

| Key | Value |
|---|---|
| `retention_buffers` | Number of buffers |
| `retention_memory` | Memory counted for the buffers, in bytes |
| `retention_merges` | Successful merges since the start |
| `retention_merged_points` | Points merged since the start |
| `retention_merge_average_ms` | Average duration of a merge |
| `retention_failing_buffers` | Buffers whose last merge failed |

## 12. Accepted limits

- **Passive services**: a merged point covers only its own interval, whereas written directly it would have covered the whole gap since the previous point (up to 10 intervals). No point is lost.
- **First point of a COUNTER or DERIVE episode**: without a primer, its rate is unknown and can't be rebuilt; one rate row stays empty per episode and per counter. The same if `cbd` restarts between two merges of a backlog and no point arrives before: the primer was not written.
- **Hour in progress in the file**: if the last merged point falls in the hour the file has not finished, the hourly accumulator of the result comes from the file alone. The fine archive is exact; the difference shows only in long-period graphs. The end of episode criterion (3 intervals) protects the fine archive from the same problem: do not lower it under one interval.
- **Duplicate detector**: only the duplicate of L is reported; an older duplicate is merged without its own log.
- **Disk cost**: each merge rewrites the whole file (about 450 KB for 180 days at 5 min), without pacing. The statistics let the load be watched; a pause proportional to the duration of the previous merge would be the first remedy.
- **Crash**: the points in memory are lost, like those of the muxer queues and of rrdcached; those of a failed merge are already on disk (§ 9.5).
- **Last update in the future**: if L is in the future (clock of a poller ahead, `rrdtool update` from another tool), every current point is late. No criterion normally fires: the buffer receives a point per interval, and the episode is complete only when the clock catches up with L. The graph stays frozen until then, or until the buffer reaches `retention_merge_samples_threshold` points (34 h at 1 min with 2048), then the cycle starts again. No point is lost. If the future date comes from another tool, a rebuild of the graph creates the file again from the database and corrects L; if it comes from a poller, the future point is in the database too, and only fixing its clock then waiting for L ends the delay.
- **Clock going backwards**: the failover no longer calls `flush()` when idle until the clock has caught up with its next timeout; the merges then wait for traffic.
- **Rebuild interrupted** by a stop of `cbd`: it does not resume.

## 13. Tests

Unit tests (`broker/rrd/test/`, in `ut_broker`):

| File | Suite | Covers |
|---|---|---|
| `merge.cc` | `rrd_merge_test`, `rrd_merge_format_test` | Building of the temporary file, priority of the batch, exact start, COUNTER and DERIVE, value formats |
| `retention_manager.cc` | `rrd_retention_manager_test` | Routing, memory budget, `.prot` files and header reading, choice of the merges with an injectable clock, failures and retries, stop |
| `stream_retention.cc` | `rrd_stream_retention_test` | The stream end to end: duplicate, late point, rebuild, removal, BBDO 2 events |
| `rrd.cc`, `lib.cc`, `cached.cc`, `factory.cc`, `exceptions.cc` | `Rrd`, `RRDLib`, `RRDCached`, `RRDFactory`, `RrdExceptions` | Backends, configuration |

```bash
(cd build && tests/ut_broker --gtest_filter='rrd_*:RRD*:Rrd*')
```

Robot tests: `tests/broker-engine/rrd.robot` (writes, rebuild, removal), `rrdcached.robot` (rebuild and removal with rrdcached), `rrd-from-db.robot` and `rrdcached-from-db.robot` (removal through the query of the PHP, with librrd and rrdcached), and `tests/broker-engine/rrd-retention.robot` (BERRDLATE1 with librrd, BERRDLATE2 with rrdcached, BERRDDUP1 for the duplicate, BERRDRESTART1 for the buffers written at stop and merged after restart, BERRDSPILL1 for the buffers written to disk when the memory limit is reached, then merged). `unified_sql` drops a status older than the previous one of its service, so a late result never reaches the RRD output: the late points of these tests come from RRD files updated by another tool.
