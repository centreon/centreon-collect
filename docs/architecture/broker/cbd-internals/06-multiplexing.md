# 6. The multiplexing core

Source: [`core/multiplexing/src/engine.cc`](../../../../broker/core/multiplexing/src/engine.cc),
[`muxer.cc`](../../../../broker/core/multiplexing/src/muxer.cc),
[`publisher.cc`](../../../../broker/core/multiplexing/src/publisher.cc),
[`muxer.hh`](../../../../broker/core/multiplexing/inc/com/centreon/broker/multiplexing/muxer.hh)

One engine, N muxers. The engine is a singleton owning a single queue (`_kiew`); every endpoint —
input or output — owns a `muxer` that is subscribed to it.

```mermaid
%%{init: {"flowchart": {"useMaxWidth": false}}}%%
flowchart TB
    subgraph inputs
      F1["feeder A muxer"]
      F2["feeder B muxer"]
      FO["failover of an output<br/>(reverse direction)"]
    end
    F1 -->|"muxer::write()"| E
    F2 -->|"muxer::write()"| E
    FO -->|"muxer::write()"| E

    E["multiplexing::engine (singleton)<br/>_kiew deque + _muxers vector"]
    E -->|"1. write everything"| GC[("global_cache")]
    E -->|"2. first muxer on this thread,<br/>others via asio::post"| M1

    M1["muxer central-broker-master-sql"] --> Q1["_events list + _pos cursor"] --> S1["failover → unified_sql::stream"]
    E --> M2["muxer central-broker-master-rrd"] --> S2["failover → rrd"]
    E --> M3["muxer centreon-bam-monitoring"] --> S3["failover → bam"]

    Q1 -.->|"queue full"| RF[("retention file<br/>&lt;cache_dir&gt;.queue.&lt;name&gt;")]
```

---

## `multiplexing::engine`

| Method | Line | Role |
|---|---|---|
| `instance_ptr()` | [engine.cc:44](../../../../broker/core/multiplexing/src/engine.cc#L44) | the singleton |
| `publish(event)` / `publish(deque)` | [engine.cc:100](../../../../broker/core/multiplexing/src/engine.cc#L100) / [:126](../../../../broker/core/multiplexing/src/engine.cc#L126) | append to `_kiew`, then trigger a send |
| `_send_to_subscribers()` | [engine.cc:378](../../../../broker/core/multiplexing/src/engine.cc#L378) | the actual fan-out |
| `start()` | [engine.cc:163](../../../../broker/core/multiplexing/src/engine.cc#L163) | replay the cache file, flip to `running` |
| `stop()` | [engine.cc:213](../../../../broker/core/multiplexing/src/engine.cc#L213) | drain, then open the cache file |
| `subscribe()` / `unsubscribe_muxer()` | [engine.cc:258](../../../../broker/core/multiplexing/src/engine.cc#L258) / [:274](../../../../broker/core/multiplexing/src/engine.cc#L274) | muxer registry |

### Three states

```mermaid
stateDiagram-v2
    [*] --> not_started: engine::load()
    not_started --> running: engine::start() replays the cache file
    running --> stopped: engine::stop()
    not_started --> stopped: engine::stop()
    note right of not_started
        publish() queues into _kiew, nothing sent yet
    end note
    note right of stopped
        publish() writes to _cache_file
        events survive to the next start
    end note
```

`publish()` switches on that state ([engine.cc:104-119](../../../../broker/core/multiplexing/src/engine.cc#L104-L119)):
queued while `not_started`, sent while `running`, written to the persistent cache while `stopped`.

### Fan-out

`_send_to_subscribers()` ([engine.cc:378-450](../../../../broker/core/multiplexing/src/engine.cc#L378-L450)):

1. a `compare_exchange_strong` on `_sending_to_subscribers` makes it **single-flight** — a second
   caller returns immediately ([engine.cc:380-383](../../../../broker/core/multiplexing/src/engine.cc#L380-L383));
2. `_kiew` is swapped out under the lock, so producers keep publishing during the send
   ([engine.cc:407-408](../../../../broker/core/multiplexing/src/engine.cc#L407-L408));
3. **`global_cache` is fed first** — outputs may need it
   ([engine.cc:410-416](../../../../broker/core/multiplexing/src/engine.cc#L410-L416));
4. the first muxer is served on the calling thread, all the others via `asio::post`
   ([engine.cc:429-448](../../../../broker/core/multiplexing/src/engine.cc#L429-L448)); exceptions inside a posted
   lambda are caught so a pool thread cannot die
   ([engine.cc:437-445](../../../../broker/core/multiplexing/src/engine.cc#L437-L445));
5. a shared `callback_caller` fires when the last muxer is done and resets the single-flight flag
   ([engine.cc:418-422](../../../../broker/core/multiplexing/src/engine.cc#L418-L422)).

The same batch (`shared_ptr<deque>`) is handed to every muxer — events are shared, not copied.

## `multiplexing::publisher`

A trivial `io::stream` whose `write()` forwards to `engine::publish()`
([publisher.cc:57](../../../../broker/core/multiplexing/src/publisher.cc#L57),
[:71](../../../../broker/core/multiplexing/src/publisher.cc#L71)) and whose `read()` throws. It is what modules
use to inject events without knowing about the engine — `unified_sql` republishing `pb_metric` is
the canonical case.

## `multiplexing::muxer`

Read the class doc first:
[muxer.hh:29-50](../../../../broker/core/multiplexing/inc/com/centreon/broker/multiplexing/muxer.hh#L29-L50).

### Three methods, two directions

| Method | Called by | Effect |
|---|---|---|
| `write()` [muxer.cc:574](../../../../broker/core/multiplexing/src/muxer.cc#L574) / [:599](../../../../broker/core/multiplexing/src/muxer.cc#L599) | feeder / failover | applies `_read_filter`, then `engine::publish()` — **does not enqueue** |
| `publish()` [muxer.cc:349](../../../../broker/core/multiplexing/src/muxer.cc#L349) | engine only | applies `_write_filter`, enqueues or spills to disk |
| `read()` [muxer.cc:450](../../../../broker/core/multiplexing/src/muxer.cc#L450) | failover | returns `*_pos`, advances the cursor |

That asymmetry is the whole trick: **input muxers push up to the engine, output muxers buffer down
to their stream.**

### The queue and its cursor

`_events` is a list with two markers: `_events.begin()` is the oldest **un-acknowledged** event,
`_pos` is the **read cursor**.

```mermaid
%%{init: {"flowchart": {"useMaxWidth": false}}}%%
flowchart LR
    subgraph q["_events"]
      direction LR
      A["e1"] --> B["e2"] --> C["e3"] --> D["e4"] --> E["e5"]
    end
    BEG(["_events.begin()<br/>oldest un-acked"]) -.-> A
    POS(["_pos<br/>next to read"]) -.-> D
    ACK["ack_events(2) → pop e1, e2"] -.-> A
    NACK["nack_events() → _pos = begin()<br/>re-send e1..e5"] -.-> A
```

- `_push_to_queue()` ([muxer.cc:703](../../../../broker/core/multiplexing/src/muxer.cc#L703)) appends and, if the
  cursor had reached the end, points it at the new event and signals `_no_event_cv`.
- `ack_events(n)` ([muxer.cc:227](../../../../broker/core/multiplexing/src/muxer.cc#L227)) pops `n` events from the
  front, **refuses to cross `_pos`** (logs *"attempt to acknowledge more events than available"*),
  then refills memory from the retention file up to `event_queue_max_size`.
- `nack_events()` ([muxer.cc:527](../../../../broker/core/multiplexing/src/muxer.cc#L527)) rewinds `_pos` to the
  head — used by `failover` on every reconnection.
- `read()` blocks on `_no_event_cv` only when `deadline == -1`; with `deadline == 0` it returns
  immediately ([muxer.cc:456-472](../../../../broker/core/multiplexing/src/muxer.cc#L456-L472)), which is what the
  failover loop uses.

### Push mode (feeders)

Instead of polling, a feeder registers itself with `set_action_on_new_data()`
([muxer.cc:786](../../../../broker/core/multiplexing/src/muxer.cc#L786)). `publish()` then calls
`_execute_reader_if_needed()` ([muxer.cc:310-342](../../../../broker/core/multiplexing/src/muxer.cc#L310-L342)),
which posts a task on the asio pool that reads everything available, calls `on_events()`, and
acknowledges what was written. If the handler cannot write everything, the muxer **unregisters the
handler** ([muxer.cc:331-337](../../../../broker/core/multiplexing/src/muxer.cc#L331-L337)) rather than looping.

### Retention

Two different files, both under `cache_dir`:

| File | Name | Written when |
|---|---|---|
| queue file | `<cache_dir>.queue.<muxer name>` ([muxer.cc:692](../../../../broker/core/multiplexing/src/muxer.cc#L692)) | the in-memory queue is full ([muxer.cc:402-410](../../../../broker/core/multiplexing/src/muxer.cc#L402-L410)) |
| memory file | `<cache_dir>.memory.<muxer name>` ([muxer.cc:679](../../../../broker/core/multiplexing/src/muxer.cc#L679)) | at destruction, if `persistent` ([muxer.cc:628-642](../../../../broker/core/multiplexing/src/muxer.cc#L628-L642)) |

Both are read back in the constructor
([muxer.cc:95-135](../../../../broker/core/multiplexing/src/muxer.cc#L95-L135)): first the memory file (the whole
in-RAM queue as it was at shutdown), then the queue file up to `event_queue_max_size`. The startup
log line *"multiplexing: '<name>' starts with N in queue and the queue file is enable/disable"*
([muxer.cc:140-143](../../../../broker/core/multiplexing/src/muxer.cc#L140-L143)) tells you exactly what was
recovered.

`persistent` is `true` for output muxers ([endpoint.cc:243-245](../../../../broker/core/src/config/applier/endpoint.cc#L243-L245))
and `false` for feeder muxers ([feeder.cc:91-95](../../../../broker/core/src/processing/feeder.cc#L91-L95)) — a
poller connection's backlog is not meant to outlive the connection, and the feeder explicitly
deletes its queue files on stop ([feeder.cc:247](../../../../broker/core/src/processing/feeder.cc#L247)).

### Muxer reuse across reloads

`muxer::create()` ([muxer.cc:161-198](../../../../broker/core/multiplexing/src/muxer.cc#L161-L198)) keeps a static
`_running_muxers` map keyed by name. On `SIGHUP`, an endpoint that keeps its name **gets its
existing muxer back with its queue intact** — only the filters are replaced. This is why renaming
an endpoint in the config silently orphans its retention file.

## Filters

`muxer_filter` ([muxer_filter.hh](../../../../broker/core/multiplexing/inc/com/centreon/broker/multiplexing/muxer_filter.hh))
is a bitmask: one 64-bit word per category, one bit per element. Built at configuration time by
`parse_filters()` ([endpoint.cc:616](../../../../broker/core/src/config/applier/endpoint.cc#L616)) and constrained
by the stream's mandatory/forbidden sets. `unified_sql` computes its own at compile time from its
dispatch table ([unified_sql/src/stream.cc:776-798](../../../../broker/unified_sql/src/stream.cc#L776-L798)).

Filtering happens twice, deliberately:
`_read_filter` on the way **in** (`muxer::write`) and `_write_filter` on the way **out**
(`muxer::publish`).

## `global_cache`

[`core/cache/src/global_cache.cc`](../../../../broker/core/cache/src/global_cache.cc) — a
boost-interprocess `managed_mapped_file` ([global_cache.cc:297](../../../../broker/core/cache/src/global_cache.cc#L297))
holding host/service names, metric mappings and similar lookups. It is fed by the engine **before**
any muxer sees the batch ([engine.cc:410-416](../../../../broker/core/multiplexing/src/engine.cc#L410-L416)), so an
output that needs a name can resolve it while processing the very event that created it. The file
grows by remapping when full ([global_cache.cc:447-452](../../../../broker/core/cache/src/global_cache.cc#L447-L452)),
and is unloaded last, after `applier::deinit()`
([main.cc:387](../../../../broker/core/src/main.cc#L387)).
