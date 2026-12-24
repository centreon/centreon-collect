# From startup to shutdown

[CMA at a glance](README.md) · [The life of a check](cma-checks.md) · [From measurement to Engine](cma-results.md) · [Scheduler, threads, lifetimes and failures](cma-internals.md) · [Reference](agent-doc.md)

**In short.** `centagent` reads its local settings once, sets up logging and trust, then either connects to Engine (direct mode) or waits for Engine to connect (reversed mode). On every new stream it introduces itself and waits for Engine to send the list of checks. In direct mode it reconnects by itself and keeps its scheduler. In reversed mode each stream gets a new scheduler and Engine opens the next stream.

## Local configuration

The agent reads its settings once at startup and never re-reads them, with one exception: the local custom checks file.

- **Linux** reads a JSON file given on the command line. The systemd unit runs as `centreon-monitoring-agent` with `/etc/centreon-monitoring-agent/centagent.json`. A schema validates the file; startup stops with an error if it is invalid.
- **Windows** reads the registry key `HKLM\SOFTWARE\Centreon\<service name>` (default service name `CentreonMonitoringAgent`, changed with `--service-name`). It runs as a Windows service, or in a console with `--standalone`.

`endpoint` is the only required key. The others fall into three groups (full list with defaults in the [reference](agent-doc.md#configuration)):

| Group | Keys | Meaning |
|---|---|---|
| Identity and transport | `host`, `host_template`, `endpoint`, `reversed_grpc_streaming`, `second_max_reconnect_backoff`, `max_message_length` | Who the agent is, where it connects or listens. `host` defaults to the machine host name. |
| Trust | `encryption`, `public_cert`, `private_key`, `ca_certificate`, `ca_name`, `fingerprint`, `token` | TLS mode and material, CA bootstrap, authentication token |
| Logging and local commands | `log_type`, `log_level`, `log_file`, `log_max_file_size`, `log_max_files`, `custom_check_file` | Where logs go; the file of local command definitions |

The file named by `custom_check_file` is watched. When it changes, the agent re-reads it; a file that fails to parse keeps the previous definitions. New definitions are used by checks built from the **next** configuration Engine sends, not by checks already built. Linux notices a write that closes the file in place; replacing the file by a rename can go unnoticed. Windows watches the directory for changes to the file. In reversed mode the watcher belongs to the stream's scheduler, so nothing is watched between streams.

```mermaid
flowchart TD
    S["Linux: JSON file<br/>Windows: registry"] --> V{"Valid?"}
    V -->|no| X["Stop with an error"]
    V -->|yes| L["Create the logger"]
    L --> T["Build the TLS and token settings"]
    T --> B{"Direct mode and<br/>fingerprint set?"}
    B -->|yes| C["CA bootstrap"]
    B -->|no| M
    C --> M{"reversed_grpc_streaming?"}
    M -->|false| D["Direct: connect to Engine"]
    M -->|true| R["Reversed: listen for Engine"]
```

**Where in the code**
- `agent/src/main.cc` (Linux) and `agent/src/main_win.cc` (Windows): `main`, startup order
- `agent/src/config.cc`: JSON schema and parser; `agent/src/config_win.cc`: registry reader
- `agent/inc/com/centreon/agent/config.hh`: `config::load`, getters, `config::read_custom_checks`
- `common/file_system/file_watcher.cc`: `file_watcher` (Linux and Windows watching)
- `agent/src/scheduler.cc`: `scheduler::_start_custom_checks_watcher`
- Install inputs: `agent/conf/centagent.json.in`, `agent/conf/centagent.reg`, `agent/scripts/centagent.service.in`, `agent/installer/`, `packaging/centreon-monitoring-agent/`

## Trust and security

**TLS.** `encryption` selects the mode: `full` checks the server certificate, `insecure` still checks the CA but can override the expected name with `ca_name`, `no` is plain text. In plain text the agent logs a warning at startup, and after **one hour** it closes the connection and exits; this cannot be disabled.

**Token.** The token is a JWT, and it means different things in the two modes:

- **Direct mode**: the agent sends `token` to Engine on every call except the CA bootstrap fetch (below), in the `authorization` header: as gRPC call credentials with TLS, through a client interceptor in plain text (so in clear on the network). Engine checks it, and closes the stream at the first message received after it expires; the agent then reconnects with the same, expired token.
- **Reversed mode**: `token` is the value Engine must present, and it is **required**. The agent refuses every call without a token, with a token that is not the configured one, or with an expired one; a reversed agent with no `token` setting refuses all connections. An accepted stream is closed when the token expires.

**CA bootstrap.** For a first connection without the CA certificate, an administrator can configure the SHA-256 `fingerprint` of the CA instead. This runs only in direct mode, once, before the agent starts its event loop:

1. **Probe.** The agent opens a connection to `endpoint` with its current settings and waits up to 5 s. This only opens the channel; no call is made, so the token is not sent. If it connects, nothing else happens.
2. **Fetch.** Otherwise the agent calls `CACertificateService.GetCACertificate` on a new TLS channel that **does not verify the server certificate**. The call carries only the fingerprint (as `x-token` metadata): the agent builds this channel's settings without its `token`, since the server has not proved its identity yet and Engine does not need the token here. The call has no deadline.

   On Engine's side, this service exists only when Engine's agent server uses TLS and has a CA configured; otherwise the call fails and the bootstrap stops. Engine does not check any token for this call. It compares `x-token` with the SHA-256 fingerprint of its own CA: missing, it answers `UNAUTHENTICATED`; different, `PERMISSION_DENIED`; equal, it returns its CA certificate (PEM) and logs `[SECURITY] CA bootstrap certificate delivered to peer` at CRITICAL.
3. **Check.** Only once the answer is back does the agent compare the SHA-256 fingerprint of the returned CA with `fingerprint`. A mismatch discards the CA; a match makes it the trusted CA for the session.

So the token is never sent before the CA is verified. The fingerprint, a hash of a public certificate and not a secret, is the only credential the unverified server receives. After a successful bootstrap, the token is sent on the normal stream, over a verified connection ([ADR-0002](../../adr/cma/0002-keep-agent-token-out-of-ca-bootstrap.md)).

```mermaid
flowchart TD
    P["1. Probe: open a TLS channel<br/>with current settings, 5 s<br/>no call, no token"] -->|connects| OK["Nothing to do"]
    P -->|fails| F["2. Fetch the CA<br/>server certificate NOT verified<br/>fingerprint sent, no token, no deadline"]
    F --> M{"3. Fingerprint of the<br/>returned CA matches?"}
    M -->|no| N["Discard it, keep current settings"]
    M -->|yes| U["Use it for this session<br/>log CRITICAL [SECURITY]"]
    U --> S["Try to save it<br/>Linux: file + JSON<br/>Windows: certificate store, file or registry"]
```

**Encrypted commands.** When Engine has a key and the agent says it supports encryption, Engine sends the key and salt in the configuration (over TLS). With a key, commands prefixed `encrypt::` are decrypted when checks are built; without one they are left as they are and fail when they run. Plugin arguments stay encrypted between runs and are decrypted only to start the process (one error path does not clear them, see the [known deviations](../../conventions/cma.md#known-deviations--do-not-copy)). Plugins start directly, never through a shell.

**Where in the code**
- `common/grpc/src/grpc_client.cc`, `common/grpc/src/grpc_server.cc`: TLS modes, token checks
- `agent/src/grpc_ca_bootstrap.cc`: `ca_bootstrap_workflow::run`, `ca_bootstrap_workflow::fetch_ca_with_tls_skip_verify`, `make_ca_fetch_grpc_config` (fetch settings, without the token)
- `engine/modules/opentelemetry/src/certificate_service.cc`: `certificate_service::GetCACertificate`; `engine/modules/opentelemetry/src/otl_server.cc`: `otl_server::load` (when the service exists)
- `agent/src/streaming_server.cc`: `streaming_server::Import` (reversed token check)
- `agent/src/scheduler.cc`: `default_check_builder` (decryption); `agent/src/check_exec.cc`: `check_exec::start_check`
- Rules: [security conventions](../../conventions/cma.md#security)

## Connecting to Engine

`reversed_grpc_streaming` decides who opens the bidirectional gRPC stream ([ADR-0007](../../adr/cma/0007-use-a-bidirectional-grpc-stream.md)). `endpoint` is Engine's address in direct mode and the agent's listening address in reversed mode. Once the stream is open, both modes exchange the same messages: the agent introduces itself first, then Engine sends the full configuration.

```mermaid
sequenceDiagram
    participant A as centagent
    participant E as Engine
    alt Direct mode (default)
        A->>E: open AgentService.Export (with token)
    else Reversed mode
        E->>A: open ReversedAgentService.Import (with token)
        Note over A: check token, refuse on mismatch
    end
    A->>E: init (host, version, OS, capabilities)
    E->>A: config (services, timeperiods, limits)
    loop every export period
        A->>E: otel_request (batch of results)
    end
    E-->>A: force_check, enable_event_handler, new config
```

Before the first configuration arrives, the scheduler holds placeholder settings (export every second, at most 10 checks at once, no checks). Nothing runs until Engine's configuration arrives. The messages are described in [From measurement to Engine](cma-results.md#protocol-messages).

**Where in the code**
- `agent/src/streaming_client.cc`: `streaming_client::_start`, `_create_reactor` (direct)
- `agent/src/streaming_server.cc`: `streaming_server::Import`, `server_reactor::_start` (reversed)
- `agent/native_linux/src/agent_info.cc`, `agent/native_windows/src/agent_info.cc`: `fill_agent_info`
- `agent/src/scheduler.cc`: `scheduler::default_config`
- `agent/proto/agent.proto`

## Connection loss and shutdown

The two modes react differently when a stream ends.

| | Direct mode | Reversed mode |
|---|---|---|
| Who owns the scheduler | The client, for the whole life of the process | Each accepted stream gets its own |
| A stream fails | The agent drops the stream and opens a new one **10 s** later; gRPC's own reconnect backoff is capped by `second_max_reconnect_backoff` (default 60 s) | The scheduler of that stream stops; no check runs until Engine opens a new stream and sends a configuration |
| Checks during the outage | Keep running on the last configuration | No new runs; runs in progress finish, their results go nowhere |
| Results during the outage | Batches sent while no stream exists are dropped | No results are produced |
| A new stream arrives | — | It replaces the previous one, which is closed |
| Token expiry | Engine closes the stream at the first message after expiry | The agent closes the stream when the token expires |

The diagram shows **one stream in direct mode**. The scheduler is outside it: once a configuration has arrived, checks keep running in every state. In reversed mode there is no reconnecting state: the stream simply ends, and the agent keeps listening for the next one.

```mermaid
stateDiagram-v2
    [*] --> Connecting: startup
    Connecting --> Open: stream open, init sent
    Open --> Open: config, force check, results
    Open --> Broken: read or write error, token refused or expired
    Connecting --> Broken: connection fails
    Broken --> Connecting: after 10 s
    Open --> [*]: SIGTERM, service stop or one-hour plain-text limit
```

**Shutdown.** On `SIGTERM` or `SIGINT` (and on a Windows service stop), the agent stops the scheduler, closes the stream or the listening server (the server waits up to 10 s), then stops the event loop. After the loop ends, the worker threads are stopped (the storage worker, and on Windows the file-check worker).

**Where in the code**
- `agent/src/streaming_client.cc`: `streaming_client::on_error`, `_send`, `shutdown`
- `agent/src/streaming_server.cc`: `Import`, `server_reactor::set_expiration`, `server_reactor::shutdown`, `streaming_server::shutdown`
- `agent/src/main.cc`, `agent/src/main_win.cc`: `signal_handler`, end of `main`
- `agent/src/drive_size.cc`: `check_drive_size::thread_kill`

## Logging

`log_type` sends logs to stdout (Linux default), a file, or the Windows Event Log (Windows default). `log_level` sets the verbosity. With a file, `log_max_file_size` (MiB) and `log_max_files` enable rotation; without them the file is not rotated. Warnings and above are written immediately; the rest is flushed by a periodic timer. On Linux, `SIGUSR1` makes the agent less verbose and `SIGUSR2` more verbose, without restart.

**Where in the code**
- `agent/src/log.cc`: `g_logger`, `init_log_flush_timer`
- `agent/src/main.cc`: logger creation, `signal_handler`
- Rules: [logging conventions](../../conventions/cma.md#logging)

## Troubleshooting

| Symptom | Likely cause | Existing evidence |
|---|---|---|
| The host never appears in Engine | Wrong `endpoint`, mode or TLS settings on the agent side | `BEOTEL_CENTREON_AGENT_*` cases in [`cma.robot`](../../../tests/broker-engine/cma.robot) |
| Wrong identity or capabilities | What `fill_agent_info` reports on that platform | [`agent_info.fill_agent_info_otel_fields`](../../../agent/test/agent_info_test.cc) |
| Engine cannot connect to a reversed agent | `token` missing, not a JWT, not the one Engine sends, or expired: a reversed agent without `token` refuses everything | `BEOTEL_REVERSE_CENTREON_AGENT_*` cases in [`cma.robot`](../../../tests/broker-engine/cma.robot) |
| Token refused | Which side opens the stream, and which side checks the token | `BEOTEL_CENTREON_AGENT_TOKEN_UNTRUSTED` and its `_REVERSE` case in [`cma2.robot`](../../../tests/broker-engine/cma2.robot) |
| First connection needs a CA | CA bootstrap and the configured fingerprint; a wrong server name and a wrong fingerprint are different failures | `BEOTEL_CENTREON_AGENT_CHECK_HOST_CRYPTED_WITHOUT_CERT` in [`cma.robot`](../../../tests/broker-engine/cma.robot) |
| The agent stops after one hour | Plain-text mode (`encryption: no`) | `NON_TLS_CONNECTION_WARNING_FULL` and `_REVERSED` in [`cma2.robot`](../../../tests/broker-engine/cma2.robot), tagged `unstable` |
| An edited custom command still runs the old version | New definitions apply only after Engine's next configuration | [`scheduler_test.custom_checks_file_update_reloads_commands`](../../../agent/test/scheduler_test.cc) |
| Connected but no results | Follow the first configuration, then [the life of a check](cma-checks.md) | — |
