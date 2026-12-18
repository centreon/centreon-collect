# Engine reference {#mainpage}

[Engine at a glance](README.md) · [From startup to shutdown](engine-startup.md) · [The life of a check](engine-checks.md) · [After a state change](engine-notifications.md) · [Interfaces](engine-interfaces.md) · [Threads, lifetimes and failures](engine-internals.md) · [OpenTelemetry module](opentelemetry.md)

**In short.** Three features that are configured outside `centengine.cfg`: the command whitelist, the extended JSON configuration, and encrypted macros. This page is a lookup reference; the pages above explain how Engine works.

## Command whitelist

When whitelist files exist, Engine runs a command only if its final command line (macros replaced by their values, script and arguments) matches one rule. Without any file or rule, every command is allowed.

**What it filters.** Host and service checks, notifications, event handlers and obsessive commands (OCSP/OCHP), plus a separate rule set (`cma-whitelist`) for monitoring-agent hosts and services: it applies to the commands Engine sends to agents and also to every command Engine runs itself for those objects, notifications included. An empty `cma-whitelist` allows everything, whatever the `whitelist` rules say.

**Files.** Every regular file of `/etc/centreon-engine-whitelist` and `/usr/share/centreon-engine/whitelist.conf.d`, YAML or JSON. Engine expects files owned by `root:centreon-engine` with mode 0640 and directories with mode 750; it logs an error otherwise but still reads them. An unreadable file or an invalid regular expression is logged and skipped.

```yaml
whitelist:
  wildcard:
    - /usr/lib64/nagios/plugins/check_icmp *
  regex:
    - /usr/lib/centreon/plugins/centreon_linux_snmp\.pl .*
cma-whitelist:
  default:
    wildcard:
      - /usr/lib64/nagios/plugins/*
  hosts:
    - hostname: host_1
      regex:
        - /opt/plugins/check_.*
```

```json
{ "whitelist": { "regex": [ "/tmp/var/lib/centreon-engine/check.pl [1-9] 1.0.0.0" ] } }
```

**Matching.**
1. Double slashes in the command line are reduced to one (not for CMA commands).
2. `wildcard` rules are tried first (`fnmatch` with `FNM_PATHNAME | FNM_PERIOD`: `*` does not cross a `/`), then `regex` rules (RE2, matched against the **whole** line).
3. One matching rule is enough.
4. CMA commands: if the agent's host has an entry under `cma-whitelist.hosts`, only that entry applies; otherwise `cma-whitelist.default` applies. A rule set without any rule allows everything.

**A refused command** is not run. A check gets an UNKNOWN result with the output "UNKNOWN: this command cannot be executed because of security restrictions on the poller. A whitelist has been defined, and it does not include this command." A refused notification, event handler or obsessive command is skipped and logged. A refused CMA command is left out of the agent's configuration.

**Reload.** The whitelist is rebuilt at the end of each configuration apply (not with `-v`): a new instance with a new identifier. Each host and service caches its last verdict per command type. The cache keeps a single identifier for all types, so after a reload a command whose line did not change can keep its old verdict until another command of the same object is checked again.

**Where in the code**
- `engine/src/configuration/whitelist.cc`: `whitelist::reload`, `whitelist::is_allowed_by_engine`, `whitelist::is_allowed_by_cma`, `command_blacklist_output`
- `engine/src/checkable.cc`: `checkable::command_is_allowed_by_whitelist`
- `engine/src/configuration/applier/state.cc` (reload after apply); `engine/modules/opentelemetry/src/conf_helper.cc` (CMA commands)

## Extended configuration

One or more JSON files passed on the command line override `centengine.cfg`. Gorgone does not manage these files.

```sh
/usr/sbin/centengine --extended-config=/tmp/centengine_extend.json /etc/centreon-engine/centengine.cfg
/usr/sbin/centengine -c /tmp/file1.json -c /tmp/file2.json /etc/centreon-engine/centengine.cfg
```

In the second line, `file1.json` overrides `centengine.cfg` and `file2.json` overrides both.

**Format.** The JSON form of the `State` protobuf message (`common/engine_conf/state.proto`). Use the protobuf field name: most are the `centengine.cfg` key names, but `.cfg` aliases do not work (for example `max_parallel_service_checks`, not `max_concurrent_checks`).

```json
{ "send_recovery_notifications_anyways": true }
```

**When and how.**
- At start, right after `centengine.cfg` is parsed, and at every reload, before the configuration is applied. Each file is read again from disk every time.
- Merged into the parsed configuration with protobuf `MergeFrom`: a scalar in the file replaces the parsed value, a list is **appended** to the parsed one, and a scalar set to its default (`false`, `0`, `""`) cannot override a parsed value.
- A file that does not exist or is not valid JSON at start stops Engine. At reload, such a file is logged ("fail to read json content") and ignored.
- Valid JSON that does not match `State` (unknown key, wrong type, alias) is dropped without any log, at start and at reload (a [known deviation](../../conventions/engine.md#known-deviations--do-not-copy)).

**Where in the code**
- `engine/src/main.cc`: options `extended-config,c` and `config-file,f`
- `engine/src/configuration/extended_conf.cc`: `extended_conf::load_all`, `extended_conf::update_state`
- `engine/src/events/loop.cc` (call at reload)

## Encrypted macros

Macro values can be stored encrypted in the configuration and are decrypted when a command line is built.

**Keys.** `/etc/centreon-engine/engine-context.json`:

```json
{ "app_secret": "<base64 key>", "salt": "<base64 key>" }
```

The file is read at start and at every reload, after the objects, retention and scheduling are applied: command lines expanded during that apply (connector lines, for instance) still use the previous keys. Engine checks the keys by encrypting and decrypting a test string. A missing or empty file changes nothing; an invalid one logs an error and the previous keys stay in use. There is no switch in `centengine.cfg`: decryption is on as soon as valid keys are loaded.

**Decryption.** At the end of the resolution of any macro (`$USERn$`, custom variables, others), when keys are loaded:
- a value starting with `encrypt::` is decrypted (AES-256-CBC with an HMAC). If decryption fails, an error is logged and the value is kept as it is;
- a value starting with `raw::` loses its prefix;
- any other value is unchanged.

Without keys, values are returned unchanged, prefixes included.

**Consequences.**
- Processed command lines contain the secrets in clear, so they must never be logged ([logging conventions](../../conventions/engine.md#logging)).
- Engine reports to Broker whether it has keys (`is_encryption_ready`).
- Commands sent to a Centreon Monitoring Agent are re-encrypted with these keys, and the keys are sent to the agent, only over TLS and when the agent says it can decrypt ([talking to agents](opentelemetry.md#talking-to-agents)).

**Where in the code**
- `engine/src/configuration/applier/state.cc` (loading `engine-context.json`), `engine/src/globals.cc`: `credentials_decrypt`
- `common/crypto/aes256.cc`: `aes256`
- `engine/src/macros/grab_value.cc`: `grab_macro_value_r`
