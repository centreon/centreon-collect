# 1. Startup & lifecycle

Source: [`broker/core/src/main.cc`](../../../../broker/core/src/main.cc),
[`config/applier/init.cc`](../../../../broker/core/src/config/applier/init.cc),
[`config/applier/state.cc`](../../../../broker/core/src/config/applier/state.cc)

`main()` is short: it loads singletons, applies a configuration, starts a gRPC server, then does
nothing but sleep. All the work happens on the asio pool and on the per-endpoint threads created
by the appliers.

---

## Boot sequence

```mermaid
%%{init: {"sequence": {"useMaxWidth": false, "actorFontSize": 15, "messageFontSize": 14, "noteFontSize": 13}}}%%
sequenceDiagram
    autonumber
    participant os as OS
    participant main as main()
    participant log as log_v2 + pool
    participant parser as config::parser
    participant init as applier::init
    participant state as applier::state
    participant rpc as brokerrpc

    os->>main: exec cbd /etc/centreon-broker/central-broker.json
    main->>log: log_v2::load("cbd"), pool::load(g_io_context)
    main->>main: signals->async_wait(SIGHUP, SIGTERM)
    main->>parser: parse(configfile, false)
    parser-->>main: config::state conf
    main->>log: log_v2::apply(log_conf)<br/>BEFORE any thread starts
    main->>init: init(BROKER, conf)
    main->>state: apply(conf, run_mux = !check)
    main->>rpc: new brokerrpc(addr, 51000 + broker_id)
    Note over main: while (!gl_term) sleep(1s)
```

| Step | Code |
|---|---|
| Logger, then thread pool | [main.cc:215-217](../../../../broker/core/src/main.cc#L215-L217) |
| Signal handler armed before anything else | [main.cc:220-224](../../../../broker/core/src/main.cc#L220-L224) |
| Options `-s/-c/-D/-v/-h` | [main.cc:236-261](../../../../broker/core/src/main.cc#L236-L261), table at [main.cc:83-88](../../../../broker/core/src/main.cc#L83-L88) |
| Parse config | [main.cc:319-320](../../../../broker/core/src/main.cc#L319-L320) |
| Apply log conf **before threads** | [main.cc:322-328](../../../../broker/core/src/main.cc#L322-L328) |
| AES key file for credentials | `reload_engine_context()` [main.cc:95-116](../../../../broker/core/src/main.cc#L95-L116) |
| Load singletons | [main.cc:337](../../../../broker/core/src/main.cc#L337) → [init.cc:61](../../../../broker/core/src/config/applier/init.cc#L61) |
| Apply configuration | [main.cc:340](../../../../broker/core/src/main.cc#L340) → [state.cc:65](../../../../broker/core/src/config/applier/state.cc#L65) |
| gRPC admin/stats server | [main.cc:353-360](../../../../broker/core/src/main.cc#L353-L360) |
| Idle loop | [main.cc:365-367](../../../../broker/core/src/main.cc#L365-L367) |

## What `applier::init()` actually loads

[init.cc:61-85](../../../../broker/core/src/config/applier/init.cc#L61-L85) — order matters, each singleton is a
dependency of the next:

```mermaid
flowchart LR
    A["pool::set_pool_size(n)"] --> B["applier::state::load(peer_type)"]
    B --> C["mysql_manager::load()"]
    C --> D["file::disk_accessor::load(<br/>event_queues_total_size)"]
    D --> E["io::protocols::load()"]
    E --> F["io::events::load()"]
    F --> G["multiplexing::engine::load()<br/>state = not_started"]
    G --> H["applier::endpoint::load()"]
    H --> I["mode = initialized"]
```

`io::protocols`' constructor already registers the two built-in layers —
`file` (1-3) and `compression` (6) — before any module is loaded
([protocols.cc:119-123](../../../../broker/core/src/io/protocols.cc#L119-L123)).

## What `applier::state::apply()` does

[state.cc:65-173](../../../../broker/core/src/config/applier/state.cc#L65-L173), in order:

1. **BBDO 3 sanity check** — refuses `80-sql.so` / `20-storage.so`, `unified_sql` is mandatory
   ([state.cc:69-83](../../../../broker/core/src/config/applier/state.cc#L69-L83)).
2. **Name validation** — `poller_id`, `poller_name`, `broker_name`, every endpoint name
   ([state.cc:85-106](../../../../broker/core/src/config/applier/state.cc#L85-L106)).
3. **Identity** — `io::data::broker_id`, poller id/name, bbdo version, pool size, cache dir
   ([state.cc:108-144](../../../../broker/core/src/config/applier/state.cc#L108-L144)).
4. **Modules** — `_modules.apply(module_list, module_directory, &s)`
   ([state.cc:147](../../../../broker/core/src/config/applier/state.cc#L147)); each `.so` is `dlopen`ed with
   `RTLD_LAZY | RTLD_GLOBAL` ([modules.cc:168](../../../../broker/core/src/config/applier/modules.cc#L168)) and its
   `broker_module_init()` registers itself into `io::protocols` and `io::events`.
5. **Queue limit** — `muxer::event_queue_max_size(conf)`
   ([state.cc:162-163](../../../../broker/core/src/config/applier/state.cc#L162-L163)).
6. **Endpoints** — `endpoint::instance().apply(...)`
   ([state.cc:168](../../../../broker/core/src/config/applier/state.cc#L168)) — see
   [layer 2](02-configuration-and-endpoints.md).
7. **Start multiplexing** — `engine::start()` if `run_mux`
   ([state.cc:171-172](../../../../broker/core/src/config/applier/state.cc#L171-L172)).

`engine::start()` ([engine.cc:163-206](../../../../broker/core/multiplexing/src/engine.cc#L163-L206)) is where the
**cache file written at the previous shutdown is replayed**: events are read back from
`persistent_cache`, prepended to `_kiew`, and published as soon as the state flips to `running`.

## Reload (`SIGHUP`)

[main.cc:135-182](../../../../broker/core/src/main.cc#L135-L182). Not a restart — a re-apply, with rollback:

```mermaid
flowchart TB
    S["SIGHUP"] --> P["config::parser::parse(gl_mainconfigfiles.front())"]
    P --> L["log_v2::apply(log_conf)<br/>allow_only_atomic_changes(true)"]
    L --> A{"applier::state::apply(conf)"}
    A -->|"ok"| G["gl_state = conf"]
    A -->|"throws"| R["applier::state::apply(gl_state)<br/>= roll back to previous config"]
    G --> W["signals->async_wait(...) re-armed"]
    R --> W
```

Note the handler re-arms itself at [main.cc:188-192](../../../../broker/core/src/main.cc#L188-L192) — but only for
`SIGHUP`. `SIGTERM` returns early at [main.cc:130-134](../../../../broker/core/src/main.cc#L130-L134) without
re-arming, so a second `SIGTERM` gets the default disposition.

## Shutdown

`SIGTERM` sets `gl_term`; the main loop exits and calls `applier::deinit()`
([main.cc:373](../../../../broker/core/src/main.cc#L373)). Teardown order is the reverse of init
([init.cc:90-106](../../../../broker/core/src/config/applier/init.cc#L90-L106)):

```mermaid
flowchart LR
    A["mode = finished"] --> B["applier::endpoint::unload()<br/>feeders → failovers"]
    B --> C["multiplexing::engine::unload()"]
    C --> D["applier::state::unload()"]
    D --> E["io::events / io::protocols::unload()"]
    E --> F["mysql_manager::unload()"]
    F --> G["disk_accessor::unload()"]
    G --> H["global_cache::unload()<br/>main.cc:387"]
```

Endpoints are stopped **feeders first**, waiting up to 5 s per feeder for pending events to be
written ([endpoint.cc:282-285](../../../../broker/core/src/config/applier/endpoint.cc#L282-L285)), before the
failovers are torn down. `engine::stop()`
([engine.cc:213-251](../../../../broker/core/multiplexing/src/engine.cc#L213-L251)) flushes everything still in
`_kiew` to the subscribers, then opens the persistent cache file so that any event published after
that point survives to the next start.
