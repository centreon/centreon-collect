# ADR-0005: Keep Broker OTLP export independent of SQL storage

- **Status:** Proposed
- **Date:** 2026-10-08

## Context

A Broker pipeline can forward monitoring metrics to an OpenTelemetry
collector without writing to a database. Consuming `storage::pb_metric`
would save the exporter from parsing plugin performance data. However,
`unified_sql` produces those events. A pipeline without that output would
have no metrics to export.

The [OTLP connector](../../../broker/otlp/src/connector.cc) introduced in
[#3797](https://github.com/centreon/centreon-collect/pull/3797) records
this dependency as the reason to consume status events directly.

## Decision

Build OTLP metrics from NEB host and service status events. Resolve names and
resource identity through the Broker cache and enrich them with agent host
information when available. Keep the output usable without `unified_sql`
or a database.

## Consequences

- Operators can run the OTLP output alone or alongside SQL storage.
- The [request builder](../../../broker/otlp/src/request_builder.cc) must parse
  performance data and map metrics itself. It depends on the cache for host names.
- When the host name is unavailable, the exporter drops the status and
  [acknowledges the event](../../../broker/otlp/test/stream_test.cc) so the queue
  can advance. That acknowledgement does not imply delivery to a collector.

## When to Amend

- Revisit if a database-independent producer supplies structured metrics and
  stable host identity in every supported OTLP deployment.
