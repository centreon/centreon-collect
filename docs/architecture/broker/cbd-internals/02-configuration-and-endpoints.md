# 2. Configuration & endpoints

Source: [`config/parser.cc`](../../../../broker/core/src/config/parser.cc),
[`config/applier/endpoint.cc`](../../../../broker/core/src/config/applier/endpoint.cc),
[`config/applier/modules.cc`](../../../../broker/core/src/config/applier/modules.cc)

A JSON file becomes a set of running threads in three moves: **parse** → **diff** → **build a
stack of `io::endpoint` objects and wrap it in a processing thread**.

```mermaid
%%{init: {"flowchart": {"useMaxWidth": false}}}%%
flowchart LR
    J["central-broker.json"] --> P["config::parser::parse()<br/>parser.cc:155"]
    P --> S["config::state<br/>+ list&lt;config::endpoint&gt;"]
    S --> AP["applier::endpoint::apply()<br/>endpoint.cc:96"]
    AP --> D["_diff_endpoints()<br/>endpoint.cc:551"]
    D --> CE["_create_endpoint()<br/>OSI stack, endpoint.cc:473"]
    CE --> Q{"is_acceptor?"}
    Q -->|"yes"| ACC["processing::acceptor<br/>endpoint.cc:188"]
    Q -->|"no"| FO["muxer + processing::failover<br/>endpoint.cc:243-246"]
```

---

## Parsing

[`parser::parse()`](../../../../broker/core/src/config/parser.cc#L155) walks the `centreonBroker` object key by
key. Notable keys:

| Key | Effect | Code |
|---|---|---|
| `broker_id`, `broker_name`, `poller_id`, `poller_name` | identity, validated later by the state applier | [parser.cc:188-191](../../../../broker/core/src/config/parser.cc#L188-L191) |
| `bbdo_version` | `"3.0.1"` → major/minor/patch triplet | [parser.cc:215-233](../../../../broker/core/src/config/parser.cc#L215-L233) |
| `grpc.rpc_port`, `grpc.listen_address` | the admin/stats gRPC server | [parser.cc:192-214](../../../../broker/core/src/config/parser.cc#L192-L214) |
| `event_queue_max_size` | per-muxer in-memory limit | [parser.cc:305](../../../../broker/core/src/config/parser.cc#L305) |
| `event_queues_total_size` | global disk budget for retention (`disk_accessor`) | [parser.cc:308-311](../../../../broker/core/src/config/parser.cc#L308-L311) |
| `output` | one `config::endpoint(io_type::output)` per entry | [parser.cc:312-344](../../../../broker/core/src/config/parser.cc#L312-L344) |
| `input` | one `config::endpoint(io_type::input)` per entry | [parser.cc:345-377](../../../../broker/core/src/config/parser.cc#L345-L377) |
| `log` | loggers, levels, flush period | [parser.cc:378](../../../../broker/core/src/config/parser.cc#L378) |

Filter defaults differ by direction, and this is the anti-ping-pong rule:

- an **output** starts with `read_filters = {all}` **and** `write_filters = {all}`
  ([parser.cc:316-318](../../../../broker/core/src/config/parser.cc#L316-L318));
- an **input** starts with `read_filters = {all}` only — no write filters
  ([parser.cc:349-352](../../../../broker/core/src/config/parser.cc#L349-L352)), so events are not sent back out
  the way they came in.

`_parse_endpoint()` ([parser.cc:578](../../../../broker/core/src/config/parser.cc#L578)) fills the remaining
fields, and any unknown key is kept verbatim in `cfg.params` so module factories can read their own
options.

## Diffing (this is what makes `SIGHUP` cheap)

[`applier::endpoint::apply()`](../../../../broker/core/src/config/applier/endpoint.cc#L96):

1. every factory gets a chance to fill defaults via `set_default_values()`
   ([endpoint.cc:114-119](../../../../broker/core/src/config/applier/endpoint.cc#L114-L119));
2. `_diff_endpoints()` ([endpoint.cc:551](../../../../broker/core/src/config/applier/endpoint.cc#L551)) splits the
   new list into *to create* / *to delete*, comparing full `config::endpoint` values;
3. deleted ones get `exit()` + `delete` ([endpoint.cc:129-143](../../../../broker/core/src/config/applier/endpoint.cc#L129-L143));
4. **surviving ones are only `update()`d** ([endpoint.cc:147-151](../../../../broker/core/src/config/applier/endpoint.cc#L147-L151))
   — an unchanged endpoint keeps its thread, its connection and its queue across a reload;
5. new ones are built and `start()`ed ([endpoint.cc:158-259](../../../../broker/core/src/config/applier/endpoint.cc#L158-L259)).

## Building the OSI stack

[`_create_endpoint()`](../../../../broker/core/src/config/applier/endpoint.cc#L473) walks the `io::protocols`
registry bottom-up. Each protocol declares an `osi_from`/`osi_to` range at registration
([protocols.hh:36-52](../../../../broker/core/inc/com/centreon/broker/io/protocols.hh#L36-L52)).

```mermaid
flowchart TB
    L1["level 1: find the protocol whose osi_from == 1<br/>and has_endpoint(cfg) → base endpoint<br/>endpoint.cc:480-505"]
    L1 --> LOOP{"level <= 7 ?"}
    LOOP -->|"yes"| F["find protocol with osi_from == level<br/>and has_endpoint(cfg)"]
    F --> W["current->from(endp); endp = current<br/>endpoint.cc:526-527"]
    W --> LOOP
    LOOP -->|"no"| R["return topmost endpoint (BBDO)"]
```

Registered layers:

| Range | Name | Registered at |
|---|---|---|
| 1–3 | `file` | [protocols.cc:121](../../../../broker/core/src/io/protocols.cc#L121) (built-in) |
| 1–4 | `TCP` | [tcp/src/main.cc:75](../../../../broker/tcp/src/main.cc#L75) |
| 1–4 | `GRPC` | [grpc/src/main.cc](../../../../broker/grpc/src/main.cc) |
| 1–7 | `unified_sql`, `RRD`, `BAM`, `graphite`, `influxdb`, `lua`, `OTLP`… | e.g. [unified_sql/src/main.cc:160](../../../../broker/unified_sql/src/main.cc#L160), [rrd/src/main.cc:122](../../../../broker/rrd/src/main.cc#L122) |
| 5 | `TLS` | [tls/src/main.cc:69](../../../../broker/tls/src/main.cc#L69) |
| 6 | `compression` | [protocols.cc:122](../../../../broker/core/src/io/protocols.cc#L122) (built-in) |
| 7 | `BBDO` | [bbdo/internal.cc:60](../../../../broker/core/bbdo/internal.cc#L60) |

An output like `unified_sql` covers 1–7 by itself, so the loop stops immediately: no TCP, no BBDO,
the stream *is* the endpoint. A poller connection covers 1–4 (TCP) + 5 (TLS) + 7 (BBDO), so three
objects get chained with `from()`.

If no protocol matches level 1 → `no matching type found for endpoint`
([endpoint.cc:507-509](../../../../broker/core/src/config/applier/endpoint.cc#L507-L509)); if the chain cannot
reach level 7 → `no matching protocol found`
([endpoint.cc:533-536](../../../../broker/core/src/config/applier/endpoint.cc#L533-L536)).

## Acceptor or failover?

`_create_endpoint()` returns `is_acceptor` by reference, and that single flag decides which
processing thread wraps the stack ([endpoint.cc:166-246](../../../../broker/core/src/config/applier/endpoint.cc#L166-L246)):

```mermaid
flowchart LR
    E["io::endpoint stack"] --> Q{"is_acceptor"}
    Q -->|"true"| A["processing::acceptor(e, name, r_filter, w_filter)<br/>NO muxer here — each feeder creates its own"]
    Q -->|"false"| M["muxer::create(name, engine, r_filter, w_filter, persistent=true)"]
    M --> F["_create_failover(cfg, params, mux, e, list)"]
```

The comment at [endpoint.cc:171-180](../../../../broker/core/src/config/applier/endpoint.cc#L171-L180) is worth
reading: with *one-peer-retention* the TCP roles are reversed but Broker stays the "acceptor" side,
because a failover needs its peer to acknowledge events before it can release them.

## Filters

`parse_filters()` ([endpoint.cc:616](../../../../broker/core/src/config/applier/endpoint.cc#L616)) turns the
configured category/event names into a `muxer_filter` bitmask. Two constraints are then enforced
against what the stream itself declares:

- **forbidden** events are subtracted ([endpoint.cc:229-238](../../../../broker/core/src/config/applier/endpoint.cc#L229-L238));
- **mandatory** events are added back ([endpoint.cc:201-212](../../../../broker/core/src/config/applier/endpoint.cc#L201-L212)).

`unified_sql` is the clearest example: its filter is *derived from the code*, built at compile time
from the non-null entries of `neb_processing_table`
([unified_sql/src/stream.cc:776-798](../../../../broker/unified_sql/src/stream.cc#L776-L798)) — it cannot be
configured to receive an event it has no handler for.

## Failover chains

[`_create_failover()`](../../../../broker/core/src/config/applier/endpoint.cc#L397) is recursive: the endpoint's
first failover becomes a `processing::failover` of its own
([endpoint.cc:427-428](../../../../broker/core/src/config/applier/endpoint.cc#L427-L428)), and the remaining ones
are attached as *secondary endpoints*
([endpoint.cc:431-452](../../../../broker/core/src/config/applier/endpoint.cc#L431-L452)) which receive a copy of
every event. An acceptor cannot be a failover
([endpoint.cc:422-426](../../../../broker/core/src/config/applier/endpoint.cc#L422-L426)).

## Module loading

`modules::apply()` ([modules.cc:39](../../../../broker/core/src/config/applier/modules.cc#L39)) → `load_file()`
([modules.cc:164](../../../../broker/core/src/config/applier/modules.cc#L164)) → `dlopen(RTLD_LAZY | RTLD_GLOBAL)`
([modules.cc:168](../../../../broker/core/src/config/applier/modules.cc#L168)). Each `.so` must export:

| Symbol | Purpose |
|---|---|
| `broker_module_version` | version check against `CENTREON_BROKER_VERSION` |
| `broker_module_parents` | dependency list, e.g. unified_sql needs `10-neb.so` ([unified_sql/src/main.cc:52-55](../../../../broker/unified_sql/src/main.cc#L52-L55)) |
| `broker_module_init` | registers events + protocol ([unified_sql/src/main.cc:77-163](../../../../broker/unified_sql/src/main.cc#L77-L163)) |
| `broker_module_deinit` | unregisters them |

`broker_module_init()` is where a module declares **what events exist**
(`io::events::register_event`) and **what layer it can build**
(`io::protocols::instance().reg(name, factory, osi_from, osi_to)`).
