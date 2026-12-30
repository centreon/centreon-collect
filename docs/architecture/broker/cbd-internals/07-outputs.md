# 7. Outputs

Sources: [`unified_sql/src/`](../../../../broker/unified_sql/src/), [`core/sql/src/`](../../../../broker/core/sql/src/),
[`rrd/src/`](../../../../broker/rrd/src/), [`bam/src/`](../../../../broker/bam/src/)

An output is just an `io::stream` at the end of a `failover`. It must honour one contract:

> **`write()` returns the number of events it takes responsibility for.**
> That number becomes `muxer::ack_events(n)` and is what releases memory and retention.

Returning 0 is legal and means "not committed yet" — the failover will call `flush()` later
([failover.cc:434-448](../../../../broker/core/src/processing/failover.cc#L434-L448)).

---

## unified_sql

### Dispatch

`stream::write()` ([unified_sql/src/stream.cc:711](../../../../broker/unified_sql/src/stream.cc#L711)) is a pure
dispatcher:

```cpp
uint16_t cat  = category_of_type(type);
uint16_t elem = element_of_type(type);
if (cat == io::neb)
  (this->*(neb_processing_table[elem]))(data);      // jump table, stream.cc:49-108
```

| Category | Handling | Line |
|---|---|---|
| `io::neb` | 50-entry member-function-pointer table | [stream.cc:722-727](../../../../broker/unified_sql/src/stream.cc#L722-L727) |
| `io::bbdo` | `rebuild_graphs`, `remove_graphs`, `remove_poller` | [stream.cc:728-746](../../../../broker/unified_sql/src/stream.cc#L728-L746) |
| `io::local` | `pb_stop` (a poller stopped) | [stream.cc:747-751](../../../../broker/unified_sql/src/stream.cc#L747-L751) |
| anything else | logged and dropped | [stream.cc:752-758](../../../../broker/unified_sql/src/stream.cc#L752-L758) |

The muxer filter is **derived from that table** at compile time
([stream.cc:776-798](../../../../broker/unified_sql/src/stream.cc#L776-L798)) — an event with no handler never
even reaches the queue.

### One event, end to end

Taking `pb_service_status`
([stream_sql.cc:4572](../../../../broker/unified_sql/src/stream_sql.cc#L4572)):

```mermaid
%%{init: {"sequence": {"useMaxWidth": false, "actorFontSize": 15, "messageFontSize": 14, "noteFontSize": 13}}}%%
sequenceDiagram
    autonumber
    participant fo as failover
    participant us as unified_sql::stream
    participant bb as bulk_bind (_sscr_bind)
    participant tm as _queues_timer (5s)
    participant my as mysql_connection thread
    participant db as MariaDB

    fo->>us: write(pb_service_status)
    us->>us: _host_instance_known(host_id)?<br/>drop if unknown poller — stream_sql.cc:4586
    us->>us: conn = choose_connection_by_instance(<br/>_cache_host_instance[host_id])
    us->>bb: bind row (state, output, perfdata, …)<br/>stream_sql.cc:4610-4646
    tm->>us: _check_queues() every 5s
    us->>my: run_statement(*_sscr_update, conn) when bind is ready<br/>stream_storage.cc:852-860
    my->>db: bulk INSERT .. ON DUPLICATE KEY UPDATE
    us->>us: write(): now >= _next_loop_timeout (10s)<br/>or _count >= _max_pending_queries → _finish_actions()
    us-->>fo: return _ack
```

- **unknown host → event dropped**, with a warning
  ([stream_sql.cc:4586-4592](../../../../broker/unified_sql/src/stream_sql.cc#L4586-L4592)). This is the usual
  reason "the poller sends but nothing appears in the DB".
- **connection sharding is `instance_id % connections_count()`**
  ([mysql.cc:371-373](../../../../broker/core/sql/src/mysql.cc#L371-L373)) — per-poller ordering is preserved
  because a poller's events always land on the same connection.
- **stale results are skipped**: a passive check, a `next_check` newer than `now - 5 min`, or an
  initial state ([stream_sql.cc:4594-4596](../../../../broker/unified_sql/src/stream_sql.cc#L4594-L4596)).
- **two independent flush triggers**: the 5 s `_queues_timer`
  ([stream_storage.cc:1010-1016](../../../../broker/unified_sql/src/stream_storage.cc#L1010-L1016)) which sends *ready*
  bulk binds, and the counter/timeout in `write()`
  ([stream.cc:762-767](../../../../broker/unified_sql/src/stream.cc#L762-L767)) which **commits**.

### Acknowledgement

```cpp
void stream::_finish_actions() {          // stream.cc:652
  _mysql.commit();
  for (uint32_t& v : _action) v = actions::none;
  _ack += _processed;                     // everything processed becomes acknowledged
  _processed = 0;
}
```

`write()` then returns `_ack` and zeroes it
([stream.cc:769-773](../../../../broker/unified_sql/src/stream.cc#L769-L773)); `flush()` does the same after
forcing `_finish_actions()` if nothing is pending
([stream.cc:813-819](../../../../broker/unified_sql/src/stream.cc#L813-L819)). Until the DB commits, events stay
in the muxer queue — and past `event_queue_max_size`, on disk.

### The second hop: perfdata → RRD

`unified_sql` does not only write; it **republishes**. While processing a service status with
perfdata ([stream_storage.cc:69](../../../../broker/unified_sql/src/stream_storage.cc#L69)):

- a `storage::pb_status` per index
  ([stream_storage.cc:138-147](../../../../broker/unified_sql/src/stream_storage.cc#L138-L147));
- a `storage::pb_metric` per metric, batched and published in one call
  ([stream_storage.cc:358-388](../../../../broker/unified_sql/src/stream_storage.cc#L358-L388));
- rows appended to the `data_bin` multi-insert
  ([stream_storage.cc:340-352](../../../../broker/unified_sql/src/stream_storage.cc#L340-L352)).

They go back into the engine through `multiplexing::publisher()`, where the **RRD muxer** picks them
up. That is why RRD graphs stop updating when `unified_sql` is stuck: the RRD output is downstream
of the SQL output, not parallel to it.

```mermaid
flowchart LR
    E["engine"] --> MS["muxer sql"] --> US["unified_sql::stream"]
    US -->|"INSERT services / data_bin"| DB[("MariaDB")]
    US -->|"publisher().write(pb_metric / pb_status)"| E
    E --> MR["muxer rrd"] --> RS["rrd::output"] --> RRD[("rrdcached")]
```

A metric belonging to a locked index is deliberately **not** republished
([stream_storage.cc:379-384](../../../../broker/unified_sql/src/stream_storage.cc#L379-L384)) — that is how a
rebuild in progress avoids concurrent writes to the same `.rrd`.

## The MySQL layer

[`core/sql/`](../../../../broker/core/sql/src/) is a small async ORM-less driver.

```mermaid
%%{init: {"flowchart": {"useMaxWidth": false}}}%%
flowchart LR
    S["unified_sql::stream"] -->|"run_statement(stmt, conn)"| M["mysql facade<br/>mysql.cc"]
    M -->|"choose_connection_by_instance()<br/>or choose_best_connection()"| C1["mysql_connection #0<br/>_tasks_list"]
    M --> C2["mysql_connection #1<br/>_tasks_list"]
    C1 --> T1["thread _run()<br/>mysql_connection.cc:918"]
    C2 --> T2["thread _run()"]
    T1 --> DB[("MariaDB")]
    T2 --> DB
```

| Element | Line |
|---|---|
| task pushed to a connection | [mysql_connection.cc:1279](../../../../broker/core/sql/src/mysql_connection.cc#L1279) |
| worker thread creation | [mysql_connection.cc:1247](../../../../broker/core/sql/src/mysql_connection.cc#L1247) |
| worker loop, swaps `_tasks_list` out under lock | [mysql_connection.cc:1007-1018](../../../../broker/core/sql/src/mysql_connection.cc#L1007-L1018) |
| reconnect loop with 10 s backoff | [mysql_connection.cc:1020-1037](../../../../broker/core/sql/src/mysql_connection.cc#L1020-L1037) |
| connect + SSL options | [mysql_connection.cc:930-985](../../../../broker/core/sql/src/mysql_connection.cc#L930-L985) |
| explicit `commit()` | [mysql.cc:72](../../../../broker/core/sql/src/mysql.cc#L72) |
| load balancing by pending count | `choose_best_connection()` [mysql.cc:316](../../../../broker/core/sql/src/mysql.cc#L316) |

`_tasks_list` is unbounded: if the DB slows down, the queue grows in RAM inside the connection,
*upstream of* the muxer's accounting. Combined with un-acked events piling in the muxer, that is the
classic memory-growth signature.

Bulk paths (`mysql_bulk_bind`, `mysql_multi_insert`) are used only when the server advertises
support; otherwise the code falls back to plain prepared statements
(`_bulk_prepared_statement` checks throughout `stream_sql.cc`).

## RRD

Registered 1→7 ([rrd/src/main.cc:122](../../../../broker/rrd/src/main.cc#L122)), so an RRD endpoint has no
transport stack — but the *central* RRD output is usually a TCP endpoint towards a second `cbd`
running the RRD module.

`rrd::output<T>` is templated over the backend
([rrd/src/output.cc](../../../../broker/rrd/src/output.cc)): `lib` (direct librrd),
`cached<local::stream_protocol::socket>` (rrdcached over UNIX socket), or
`cached<ip::tcp::socket>` (rrdcached over TCP) — constructors at
[output.cc:76](../../../../broker/rrd/src/output.cc#L76), [:105](../../../../broker/rrd/src/output.cc#L105),
[:138](../../../../broker/rrd/src/output.cc#L138).

`write()` ([output.cc:190](../../../../broker/rrd/src/output.cc#L190)) handles `pb_metric`, `pb_status`,
index/metric mappings, rebuild and remove-graph messages, creating the `.rrd` file on demand via
`creator` ([rrd/src/creator.cc](../../../../broker/rrd/src/creator.cc)). `read()` always throws
([output.cc:166](../../../../broker/rrd/src/output.cc#L166)) — RRD is write-only.

## BAM

Two streams from the same module:

| Stream | File | Role |
|---|---|---|
| `monitoring_stream` | [bam/src/monitoring_stream.cc](../../../../broker/bam/src/monitoring_stream.cc) | computes BA/KPI states in real time |
| `reporting_stream` | [bam/src/reporting_stream.cc](../../../../broker/bam/src/reporting_stream.cc) | writes BA/KPI events to the reporting DB |

`monitoring_stream::write()` ([monitoring_stream.cc:422](../../../../broker/bam/src/monitoring_stream.cc#L422))
feeds service/host statuses, acks and downtimes into `_applier.book_service().update(...)`
([:459-537](../../../../broker/bam/src/monitoring_stream.cc#L459-L537)), which recomputes the impacted BAs and
emits `pb_ba_status` / `KpiStatus` events through an `event_cache_visitor` before they are published.

`update()` ([monitoring_stream.cc:350-385](../../../../broker/bam/src/monitoring_stream.cc#L350-L385)) is called by
the failover on a config change: it re-reads the BAM configuration from the DB, re-applies it, and
rebuilds — which is why a BAM reload does not need a `cbd` restart.
