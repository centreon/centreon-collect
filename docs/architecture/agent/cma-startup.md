# Trace CMA startup and connection loss

[CMA architecture](README.md) · [Who connects](README.md#transport) · [Configuration conventions](../../conventions/cma.md#local-configuration) · [Security rules](../../conventions/cma.md#security)

If a host never appears, check the settings for the running instance first. If it connects but produces no results, follow the stream to the first `config` message and then [trace a check](cma-checks.md).

## Local configuration

[`config::load`](../../../agent/inc/com/centreon/agent/config.hh) loads the local settings once. Startup creates the logger and gRPC configuration, runs any CA bootstrap and starts the selected transport.

| Platform | Entry and settings | Installation inputs |
|---|---|---|
| Linux | [`main.cc`](../../../agent/src/main.cc) takes a JSON path. The [systemd unit](../../../agent/scripts/centagent.service.in) runs as `centreon-monitoring-agent` with the installed JSON file, typically `/etc/centreon-monitoring-agent/centagent.json`. [`config.cc`](../../../agent/src/config.cc) validates it. | [Template](../../../agent/conf/centagent.json.in), [installer](../../../agent/installer/scripts_linux/install_cma.sh), [RPM and DEB packaging](../../../packaging/centreon-monitoring-agent/) |
| Windows | [`main_win.cc`](../../../agent/src/main_win.cc) runs as a service or with `--standalone`. [`config_win.cc`](../../../agent/src/config_win.cc) reads `HKLM\SOFTWARE\Centreon\<service name>`. `--service-name` overrides `CentreonMonitoringAgent`. | [Registry example](../../../agent/conf/centagent.reg), [Inno Setup](../../../agent/installer/installer.iss.in), [silent install](../../../agent/installer/install_cma.ps1) |

- Identity and transport use `host`, `host_template`, `endpoint` (the only required key), `reversed_grpc_streaming`, `second_max_reconnect_backoff` and `max_message_length` (MiB).
- Trust settings are `encryption`, `public_cert`, `private_key`, `ca_certificate`, `ca_name`, `fingerprint` and `token`. JSON accepts `ca` and `ca_common_name` as mutually exclusive alternatives to their respective canonical keys.
- Only `custom_check_file` has a live reload path. The scheduler watches the [local command file](../../../agent/conf/custom_check.ini) via `common::file_watcher`. A bad reload preserves the last good map. A successful one affects checks built from the next snapshot.

[Linux configuration tests](../../../agent/test/config_test.cc) exercise endpoint validation, aliases, tokens and command reload. The [JSON template](../../../agent/conf/centagent.json.in) still uses a Boolean for `encryption`. The schema expects a string. Check the [known deviations](../../conventions/cma.md#known-deviations--do-not-copy) before copying a setting.

## Security model

- **Transport.** `full` verifies the server over TLS. In the [shared client](../../../common/grpc/src/grpc_client.cc), `insecure` still checks the CA and can override the expected name with `ca_name`. `no` selects plain text for demos. Both entry points warn and stop after one hour in this mode.
- **Bootstrap.** In direct mode with `fingerprint`, [`ca_bootstrap_workflow::run`](../../../agent/src/grpc_ca_bootstrap.cc) probes the existing settings for up to 5 s before the event loop starts. If that fails, the unary fetch uses `TLS_SKIP_VERIFY_CA` and has no RPC deadline. Only a matching SHA-256 fingerprint allows the fetched CA into memory. CMA logs the trust change at CRITICAL with `[SECURITY]` and tries to persist it in an agent-owned file plus JSON on Linux, or the Local Machine store with a file and registry fallback on Windows.
- **Commands.** Engine can supply key and salt over TLS when CMA advertises `encryption_ready`. The builder decrypts protected commands with AES-256. [`check_exec`](../../../agent/src/check_exec.cc) splits the command with `parse_cmd_line` and keeps protected arguments encrypted between starts. See the [security rules](../../conventions/cma.md#security) and [known deviations](../../conventions/cma.md#known-deviations--do-not-copy) for cleanup and logging risks.

## Stream lifetime

| Mode | Who creates the scheduler? | What happens on disconnect? |
|---|---|---|
| Standard | [`streaming_client::_start`](../../../agent/src/streaming_client.cc) loads a scheduler before `_create_reactor` opens the RPC. CMA supplies the token. | The client keeps the scheduler and creates a new reactor 10 s after an error. `second_max_reconnect_backoff` bounds channel backoff separately. `_send` skips a batch if no reactor exists. |
| Reversed | [`streaming_server::Import`](../../../agent/src/streaming_server.cc) checks the token first. A refusal returns an `ImmediateFinishReactor`. An accepted call replaces the previous stream and `server_reactor::_start` loads a fresh scheduler. | Shutdown stops that scheduler. A finite JWT expiry also closes the stream. Engine opens the next RPC. |

Both paths pass `scheduler::default_config()`, a metric sender and `default_check_builder` to [`scheduler::load`](../../../agent/inc/com/centreon/agent/scheduler.hh). Each new stream starts with `fill_agent_info` from [Linux](../../../agent/native_linux/src/agent_info.cc) or [Windows](../../../agent/native_windows/src/agent_info.cc). The initial scheduler settings are an export period of 1 s, a concurrency limit of 10 and no checks. They are placeholders until the first snapshot.

[Shared gRPC code](../../../common/grpc/) supplies `grpc_client_base` and `grpc_server_base` for channels, servers, TLS and keepalive. [`bireactor`](../../../agent/src/bireactor.cc) has one pending read and at most one write in flight. A large write delays subsequent batches. `register_stream` keeps each reactor in `_instances` until `OnDone` posts its removal to Asio. The registry itself stays allocated because threads can terminate in any order.

## Logging

[`g_logger`](../../../agent/src/log.cc) serves the agent and gRPC. `log_type` selects stdout, a file or Windows Event Log (Windows default). `log_level` sets verbosity. `log_file`, `log_max_file_size` and `log_max_files` control file logging and rotation. WARN and above flush immediately, with `init_log_flush_timer` for periodic flushing. On Linux `SIGUSR1` reduces verbosity and `SIGUSR2` increases it. Observe the [logging and secret rules](../../conventions/cma.md#logging).

## Match a symptom to a test

| Symptom | Inspect | Existing evidence |
|---|---|---|
| Wrong identity or capabilities | `fill_agent_info` on both platforms | [`agent_info.fill_agent_info_otel_fields`](../../../agent/test/agent_info_test.cc) |
| Token refused | Which side accepts the call and checks the token | [`BEOTEL_CENTREON_AGENT_TOKEN_UNTRUSTED` and its `_REVERSE` case](../../../tests/broker-engine/cma2.robot) |
| First connection needs a CA | `ca_bootstrap_workflow::run` and the configured fingerprint | [`BEOTEL_CENTREON_AGENT_CHECK_HOST_CRYPTED_WITHOUT_CERT`](../../../tests/broker-engine/cma.robot) exercises successful bootstrap. A bad server name and a wrong CA fingerprint are different failures. |
| Plain-text session stops | One-hour timers in both entry points | [`NON_TLS_CONNECTION_WARNING_FULL` and `NON_TLS_CONNECTION_WARNING_FULL_REVERSED`](../../../tests/broker-engine/cma2.robot) are tagged `unstable` and skipped by [normal CI](../../testing.md#layout-and-ci-dispatch). |
| Edited custom command still runs the previous version | Map reload and subsequent snapshot rebuild | [`scheduler_test.custom_checks_file_update_reloads_commands`](../../../agent/test/scheduler_test.cc) and the [local echo example](agent-doc.md#configuration) |
