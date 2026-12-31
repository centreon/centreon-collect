# PHP evolutions — Broker `stats_exporter` output

<!-- TOC -->
* [PHP evolutions — Broker `stats_exporter` output](#php-evolutions--broker-stats_exporter-output)
* [Introduction](#introduction)
* [Evolution 1 — A new output type: `stats_exporter`](#evolution-1--a-new-output-type-stats_exporter)
  * [In short](#in-short)
  * [Parameters of the output](#parameters-of-the-output)
    * [`endpoint`](#endpoint)
    * [`encryption`](#encryption)
    * [`certificate`, `private_key`](#certificate-private_key)
    * [`ca_certificate`](#ca_certificate)
    * [`ca_name`](#ca_name)
    * [`compression`](#compression)
    * [`keepalive_interval`](#keepalive_interval)
    * [`export_interval`](#export_interval)
    * [`export_timeout`](#export_timeout)
    * [`stale_after`](#stale_after)
    * [`forget_after`](#forget_after)
  * [What PHP must not expose](#what-php-must-not-expose)
  * [Generated configuration](#generated-configuration)
  * [Where in centreon-web](#where-in-centreon-web)
  * [Checks before generating](#checks-before-generating)
  * [Summary of who needs what](#summary-of-who-needs-what)
* [Evolution 2 — Where the output may be declared](#evolution-2--where-the-output-may-be-declared)
  * [The rule](#the-rule)
  * [One output per collector](#one-output-per-collector)
  * [The name of the output](#the-name-of-the-output)
  * [The collector](#the-collector)
* [Evolution 3 — Only with a Broker that ships the module](#evolution-3--only-with-a-broker-that-ships-the-module)
  * [The module is an optional package](#the-module-is-an-optional-package)
  * [What Broker does with an output it cannot create](#what-broker-does-with-an-output-it-cannot-create)
  * [The rule for PHP](#the-rule-for-php)
  * [Left as they are](#left-as-they-are)
  * [Compatibility](#compatibility)
<!-- TOC -->

---

# Introduction

This document gathers the changes the **PHP web interface** must make so that an
administrator can declare the new Broker output `stats_exporter`, which sends the
health of Broker and of its pollers to an OpenTelemetry collector. The output
itself is described in
[Broker stats_exporter output](../broker/doc/doc-stats-exporter.md) (configuration,
metrics, alerts) and, for developers, in
[stats_exporter module](../broker/stats_exporter/README.md).

It covers the following evolutions:

1. **A new output type in the Broker configuration form**, `stats_exporter`, with
   its parameters, the fields PHP must not expose, and the checks to make before
   generating it.
2. **Where the output may be declared**: on the `cbd` configurations (central,
   `central-rrd`, Remote Server), not in an Engine module configuration.
3. **Only with a Broker that ships the module**: `15-stats_exporter.so` is an
   optional package; a Broker without it refuses the whole configuration.

The first two evolutions are delivered together. The third one decides when PHP may
offer the output and must be delivered with them.

The line numbers below refer to centreon-web at commit `8aa3f0270b`.

---

# Evolution 1 — A new output type: `stats_exporter`

## In short

**Before.** The health of a Centreon platform (pollers connected, heartbeats, Broker
queues, SQL connections) is only visible in the Centreon interface itself or by
reading Broker's statistics files. Nothing sends it to an external monitoring stack.

**Now.** Broker has an output of type `stats_exporter`. Declared in a `cbd`
configuration, it exports every `export_interval` seconds the health of that Broker
and of the pollers it receives, as OTLP metrics over gRPC, to a collector chosen by
the administrator (OpenTelemetry Collector, Grafana Alloy, Prometheus OTLP
receiver…).

**Impact on PHP.** The output does not exist in the Broker configuration form: an
administrator cannot declare it, short of editing the generated JSON by hand.

**To do.** Add the type and its fields to the configuration database (installation
and upgrade), as described in [Where in centreon-web](#where-in-centreon-web). The
generator needs no change ([Generated configuration](#generated-configuration)).

**What does not change.** The existing outputs, the `stats` logger (already in
`cb_log`), the Broker statistics file (`json_fifo`, generated when statistics are
activated).

## Parameters of the output

All the parameters below are keys of the output object, in the `output` array of
`centreonBroker`, exactly like the keys of the other outputs. Broker reads numbers
and booleans written as strings, which is what the generator writes.

### `endpoint`

* **Type:** string `host:port`
* **Default:** none — **required**: Broker refuses the configuration without it
  (`stats_exporter: no 'endpoint' defined for endpoint '<name>'`).
* **Meaning:** address of the collector receiving the metrics over OTLP/gRPC.
* **PHP impact:** a required text field. On a central, port **4317** is usually
  taken by the OpenTelemetry server of Engine: the help text must say so, and the
  documentation should suggest another port (the examples use 5317).

### `encryption`

* **Type:** boolean (`yes` / `no`, as the radio buttons of the BBDO streams write it)
* **Default:** `no`
* **Meaning:** TLS between Broker and the collector.
* **Effect:** when `yes`, Broker reads the files named by `certificate`,
  `private_key` and `ca_certificate` **when it loads the configuration**. A file
  that cannot be read makes Broker refuse the configuration. When `no`, these three
  keys are ignored.

### `certificate`, `private_key`

* **Type:** string (absolute path of a PEM file on the Broker server)
* **Default:** empty
* **Meaning:** client certificate and key, for a collector that requires mutual
  TLS. Optional: a collector that only checks its own certificate does not need
  them.
* **PHP impact:** the paths are read **on the server running Broker**, by the
  `centreon-broker` user. Broker reads them once: a certificate renewed in place
  under the same path is only taken into account at the next restart of `cbd`
  (a reload keeps the output unchanged when its parameters are the same).

### `ca_certificate`

* **Type:** string (absolute path of a PEM file)
* **Default:** empty — the trust store of the system is used (gRPC default).
* **Meaning:** certificate of the authority that signed the collector certificate,
  or the collector certificate itself when it is self-signed.

### `ca_name`

* **Type:** string
* **Default:** empty
* **Meaning:** name expected in the collector certificate, when it differs from the
  host of `endpoint`.

### `compression`

* **Type:** boolean (`yes` / `no`)
* **Default:** `no`
* **Meaning:** gRPC compression of the exports.

### `keepalive_interval`

* **Type:** integer, seconds
* **Default:** `30`
* **Meaning:** gRPC keepalive of the channel to the collector.

### `export_interval`

* **Type:** integer, seconds, **> 0**
* **Default:** `30`
* **Meaning:** delay between two exports. Each export is a snapshot: nothing is
  buffered between two exports.

### `export_timeout`

* **Type:** integer, seconds, **> 0**
* **Default:** `10`
* **Meaning:** deadline of one export. Only one export is in flight at a time: an
  `export_timeout` greater than `export_interval` makes Broker skip exports while
  the collector is slow.

### `stale_after`

* **Type:** integer, seconds, **> 0**
* **Default:** `90`
* **Meaning:** a poller from which Broker has received no heartbeat for this long is
  reported `stale`.
* **PHP impact:** a poller sends a heartbeat every `instance_heartbeat_interval`
  seconds (Engine parameter, already in the Engine form, 30 by default). A value of
  `stale_after` lower than that interval reports every poller stale; the help text
  should advise at least three intervals.

### `forget_after`

* **Type:** integer, seconds, `0` allowed
* **Default:** `604800` (7 days); `0` keeps the pollers forever
* **Meaning:** a poller Broker has heard nothing from for this long, and which has
  no connection to it, is forgotten. A poller deleted from the configuration thus
  stops counting as unhealthy after this delay.

## What PHP must not expose

* **Filters** (`category`, `event`): Broker forces the events this output receives
  (Instance and InstanceStatus) and ignores any filter. The type must not be linked
  to the `category` or `event` fields of the other outputs.
* **`cache`**: Broker always enables the persistent cache of this output, in which
  it keeps the pollers it knows, whatever the value.

## Generated configuration

The generator `www/class/config-generate/broker.class.php` writes each field of an
output as a string under its `fieldname` (`:395`), skips an empty field (`:374`),
and turns only `category` and `event` into filters (`:381`). This is all the output
needs: **no change in the generator**. An empty optional field is not written, and
Broker then applies its default.

With the radio buttons on their default value, an output declared with only its
endpoint is generated as:

```json
{
  "name": "central-stats-exporter",
  "type": "stats_exporter",
  "endpoint": "127.0.0.1:5317",
  "encryption": "no",
  "compression": "no"
}
```

`cleanBbdoStreams()` (`:569`) does not have to remove the TLS paths when
`encryption` is `no`: Broker ignores them in that case.

## Where in centreon-web

The Broker form is driven by the `cb_*` tables. The output needs:

| Table | Content | Installation (`www/install/insertBaseConf.sql`) |
|---|---|---|
| `cb_type` | `(38, 'Stats exporter (OpenTelemetry)', 'stats_exporter', 21)` — module 21 like `event_script`; Broker loads its module from the type, not from this list | `:544`, after `(37, 'Run script on event', …)` (`:565`) |
| `cb_tag_type_relation` | `(1, 38, 0)` — tag 1 (output); `0`: several outputs allowed, see [One output per collector](#one-output-per-collector) | `:810`, after `(1, 37, 0)` (`:830`) |
| `cb_field` | new fields: `endpoint` (text), `ca_name` (text, its own description: the existing one names the "Server address" field), `keepalive_interval`, `export_interval`, `export_timeout`, `stale_after`, `forget_after` (int) | `:656` |
| `cb_type_field_relation` | the new fields, plus the existing TLS fields of the gRPC BBDO streams: `encryption` (82), `private_key` (83), `certificate` (84), `compression` (85) of `bbdo_server`, `ca_certificate` (94) of `bbdo_client`. Only `endpoint` is required. The `bbdoStreams` hook of `bbdo_server` (show the key and certificate when `encryption = yes`) can be reused | `:1002`, after `(37, 101, 0, 2)` (`:997`) |

`encryption` (82) and `compression` (85) keep their `cb_list` default `no` (`:682`).

**Upgrade** — `www/install/php/Update-next.php:37`. On an upgraded platform the ids
are not fixed: the upgrade looks the type up by `type_shortname`, the shared fields
through their BBDO type (their `fieldname` is not unique in `cb_field`), and creates
only what is missing, so that it can run twice.

## Checks before generating

Broker refuses the **whole** configuration of a `cbd` when one of its outputs is
invalid ([What Broker does with an output it cannot create](#what-broker-does-with-an-output-it-cannot-create)).
PHP should therefore refuse, in the form, what Broker would refuse:

| Field | Check | Broker message otherwise |
|---|---|---|
| `endpoint` | not empty, `host:port` | `stats_exporter: no 'endpoint' defined for endpoint '<name>'` |
| `export_interval`, `export_timeout`, `stale_after` | integer > 0 | `stats_exporter: '<key>' must be > 0 for endpoint '<name>'` |
| integer fields | digits only | `stats_exporter: '<key>' must be numeric for endpoint '<name>'` |
| `certificate`, `private_key`, `ca_certificate` | absolute path (existence can only be checked on the Broker server) | `stats_exporter: cannot read '<key>' for endpoint '<name>': …` |

Advice rather than checks: `export_timeout` lower than `export_interval`,
`stale_after` at least three times the `instance_heartbeat_interval` of the pollers.

## Summary of who needs what

| Capability | Parameter(s) PHP must set | Default when empty |
|---|---|---|
| Send the metrics | `endpoint` | — (required) |
| TLS | `encryption`, `ca_certificate`, `ca_name`; `certificate` + `private_key` for mutual TLS | no TLS, system trust store |
| Transport tuning | `compression`, `keepalive_interval` | no compression, 30 s |
| Export rhythm | `export_interval`, `export_timeout` | 30 s, 10 s |
| Poller health | `stale_after`, `forget_after` | 90 s, 7 days |

---

# Evolution 2 — Where the output may be declared

## The rule

Each `stats_exporter` output exports **the Broker that runs it** and the pollers
**that Broker receives**. Where it is declared therefore decides what is seen:

| Broker configuration | Declare it? | What it exports |
|---|---|---|
| central `cbd` (`central-broker-master`) | **yes**, the main case | the central Broker, every poller connected to it, the pollers behind a Remote Server through their heartbeats |
| `central-rrd` | optional | the RRD Broker only (its endpoints, its RRD statistics); it counts no poller |
| Remote Server `cbd` | optional | the Remote Server's Broker and the pollers connected to it |
| Engine module (`central-module`, poller modules) | **no** | not designed for it and not tested: the module describes a `cbd` and the pollers it receives |

```mermaid
flowchart LR
    classDef broker fill:#4a90d9,color:#fff;
    classDef out fill:#e2725b,color:#fff;
    classDef no fill:#ccc,color:#333;

    P1["Poller<br/>Engine + module"]:::no
    P2["Poller<br/>Engine + module"]:::no
    RS["Remote Server cbd"]:::broker
    C["central cbd<br/>central-broker-master"]:::broker
    R["central-rrd"]:::broker
    COL["OpenTelemetry collector"]:::out

    P1 -- "BBDO" --> C
    P2 -- "BBDO" --> RS
    RS -- "BBDO" --> C
    C -- "BBDO" --> R
    C -. "stats_exporter" .-> COL
    RS -. "stats_exporter (optional)" .-> COL
    R -. "stats_exporter (optional)" .-> COL
```

The configurations that run `cbd` are those linked to the `cbd` service
(`cfg_centreonbroker.daemon = 1`). PHP should offer the output only in those, or at
least warn when it is added to an Engine module configuration.

## One output per collector

Several `stats_exporter` outputs in one Broker configuration are allowed
(`cb_type_uniq = 0`), which lets one Broker feed two collectors. Two outputs to the
**same** collector, however, send it the same series twice, from the same resource
(`service.instance.id` is the Broker name). The form does not need to forbid it,
but the documentation should say it.

## The name of the output

Broker keeps the pollers it knows in the persistent cache of the output,
`<cache_directory>/<broker name>.cache.<output name>`, so that a poller still down
after a restart of `cbd` is still reported. **Renaming the output** starts a new,
empty cache: a poller that is down at that moment is no longer reported until it
reconnects. Nothing to do in PHP, but the name should not be changed for no reason.

## The collector

Centreon does not provide the collector: the administrator installs it and opens the
port between the Broker server and the collector. On a central, Engine's
OpenTelemetry server usually listens on 4317 (see [`endpoint`](#endpoint)).

---

# Evolution 3 — Only with a Broker that ships the module

## The module is an optional package

The output is implemented by `15-stats_exporter.so`, shipped by the package
**`centreon-broker-stats-exporter`**. No other Broker package depends on it: a
server where it is not installed, or a Broker older than this evolution, does not
have the module.

## What Broker does with an output it cannot create

Without the module, no factory recognises the type: Broker logs
`modules: could not load module '…15-stats_exporter.so'`, then
`endpoint applier: no matching type found for endpoint '<name>'`, and the whole
configuration is refused:

* **at start**, `cbd` stops (`Error during cbd exit: …`); the watchdog restarts it,
  and it stops again;
* **at reload**, `cbd` keeps its previous configuration
  (`main: configuration update could not succeed, reloading previous configuration`):
  the other changes of the export are not applied either.

An invalid parameter ([Checks before generating](#checks-before-generating)) has the
same effect.

## The rule for PHP

* Offer the output, or at least generate it, only for a poller whose version is the
  first one shipping the module or later. The generator already has the pattern:
  `getPollerVersion()` (`www/class/config-generate/broker.class.php:222`) and the
  minimum version of the `event_script` logger (`:39`, used at `:333`). The
  version to use is the first Centreon Collect release that ships
  `centreon-broker-stats-exporter`, **to be confirmed at release time** (the
  development branch is 27.01.0).
* Make the installation of `centreon-broker-stats-exporter` part of the procedure of
  the server where the output is declared: the version check cannot see whether the
  package is installed.

## Left as they are

* **The `stats` logger**: already in `cb_log` (id 17), it is the logger of this
  output.
* **The former top-level `stats_exporter` key** of `centreonBroker` (exporter of
  2023, removed): Broker ignores it with a warning. PHP never generated it: nothing
  to remove.
* **The Broker statistics** (`stats` object, `json_fifo`): unrelated to this output.

## Compatibility

| PHP | Broker | Result |
|---|---|---|
| without this evolution | with the module | nothing changes: the output cannot be declared |
| with this evolution | with the module and the package installed | the output works |
| with this evolution | older, or package missing | if PHP generates the output, `cbd` refuses the configuration (see above): this is what the version check of [The rule for PHP](#the-rule-for-php) prevents |
