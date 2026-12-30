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
| Logger, then thread pool | [main.cc:222-224](../../../../broker/core/src/main.cc#L222-L224) |
| Signal handler armed before anything else | [main.cc:227-231](../../../../broker/core/src/main.cc#L227-L231) |
| Options `-s/-c/-D/-v/-h` | [main.cc:243-268](../../../../broker/core/src/main.cc#L243-L268), table at [main.cc:85-90](../../../../broker/core/src/main.cc#L85-L90) |
| Parse config | [main.cc:326-327](../../../../broker/core/src/main.cc#L326-L327) |
| Apply log conf **before threads** | [main.cc:329-335](../../../../broker/core/src/main.cc#L329-L335) |
| AES key file for credentials | `reload_engine_context()` [main.cc:97-118](../../../../broker/core/src/main.cc#L97-L118) |
| Load singletons | [main.cc:344](../../../../broker/core/src/main.cc#L344) → [init.hh:41-48](../../../../broker/core/inc/com/centreon/broker/config/applier/init.hh#L41-L48) |
| Apply configuration | [main.cc:347](../../../../broker/core/src/main.cc#L347) → [state.cc:66](../../../../broker/core/src/config/applier/state.cc#L66) |
| gRPC admin/stats server | [main.cc:360-367](../../../../broker/core/src/main.cc#L360-L367) |
| Idle loop | [main.cc:372-374](../../../../broker/core/src/main.cc#L372-L374) |

## What `applier::init()` actually loads

[init.hh:41-48](../../../../broker/core/inc/com/centreon/broker/config/applier/init.hh#L41-L48), then
[init.cc:58-77](../../../../broker/core/src/config/applier/init.cc#L58-L77) — order matters, each singleton is a
dependency of the next:

```mermaid
flowchart LR
    A["pool::set_pool_size(n)"] --> B["applier::state::load(broker_state)"]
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

[state.cc:66-162](../../../../broker/core/src/config/applier/state.cc#L66-L162), in order:

1. **BBDO 3 sanity check** — refuses `80-sql.so` / `20-storage.so`, `unified_sql` is mandatory
   ([state.cc:70-84](../../../../broker/core/src/config/applier/state.cc#L70-L84)).
2. **Name validation** — `poller_id`, `poller_name`, `broker_name`, every endpoint name
   ([state.cc:86-107](../../../../broker/core/src/config/applier/state.cc#L86-L107)).
3. **Identity** — `io::data::broker_id`, poller id/name, bbdo version, pool size, cache dir
   ([state.cc:109-133](../../../../broker/core/src/config/applier/state.cc#L109-L133)).
4. **Modules** — `_modules.apply(module_list, module_directory, &s)`
   ([state.cc:136](../../../../broker/core/src/config/applier/state.cc#L136)); each `.so` is `dlopen`ed with
   `RTLD_LAZY | RTLD_GLOBAL` ([modules.cc:168](../../../../broker/core/src/config/applier/modules.cc#L168)) and its
   `broker_module_init()` registers itself into `io::protocols` and `io::events`.
5. **Queue limit** — `muxer::event_queue_max_size(conf)`
   ([state.cc:151-152](../../../../broker/core/src/config/applier/state.cc#L151-L152)).
6. **Endpoints** — `endpoint::instance().apply(...)`
   ([state.cc:157](../../../../broker/core/src/config/applier/state.cc#L157)) — see
   [layer 2](02-configuration-and-endpoints.md).
7. **Start multiplexing** — `engine::start()` if `run_mux`
   ([state.cc:160-161](../../../../broker/core/src/config/applier/state.cc#L160-L161)).

`engine::start()` ([engine.cc:163-206](../../../../broker/core/multiplexing/src/engine.cc#L163-L206)) is where the
**cache file written at the previous shutdown is replayed**: events are read back from
`persistent_cache`, prepended to `_kiew`, and published as soon as the state flips to `running`.

## Reload (`SIGHUP`)

[main.cc:137-184](../../../../broker/core/src/main.cc#L137-L184). Not a restart — a re-apply, with rollback:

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

Note the handler re-arms itself at [main.cc:190-194](../../../../broker/core/src/main.cc#L190-L194) — but only for
`SIGHUP`. `SIGTERM` returns early at [main.cc:132-136](../../../../broker/core/src/main.cc#L132-L136) without
re-arming, so a second `SIGTERM` gets the default disposition.

## Shutdown

`SIGTERM` sets `gl_term`; the main loop exits and calls `applier::deinit()`
([main.cc:380](../../../../broker/core/src/main.cc#L380)). Teardown order is the reverse of init
([init.cc:82-98](../../../../broker/core/src/config/applier/init.cc#L82-L98)):

```mermaid
flowchart LR
    A["mode = finished"] --> B["applier::endpoint::unload()<br/>feeders → failovers"]
    B --> C["multiplexing::engine::unload()"]
    C --> D["applier::state::unload()"]
    D --> E["io::events / io::protocols::unload()"]
    E --> F["mysql_manager::unload()"]
    F --> G["disk_accessor::unload()"]
    G --> H["global_cache::unload()<br/>main.cc:394"]
```

Endpoints are stopped **feeders first**, waiting up to 5 s per feeder for pending events to be
written ([endpoint.cc:282-285](../../../../broker/core/src/config/applier/endpoint.cc#L282-L285)), before the
failovers are torn down. `engine::stop()`
([engine.cc:213-251](../../../../broker/core/multiplexing/src/engine.cc#L213-L251)) flushes everything still in
`_kiew` to the subscribers, then opens the persistent cache file so that any event published after
that point survives to the next start.
