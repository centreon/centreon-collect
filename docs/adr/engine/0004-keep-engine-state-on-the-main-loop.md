# ADR-0004: Give the main loop ownership of Engine state

- **Status:** Proposed
- **Date:** 2026-11-04

## Context

Engine inherited a single-threaded monitoring core. A worker that looks up a
service while configuration reload removes its host can observe inconsistent
state. Allowing direct worker access would require a synchronization and
lifetime model covering the registries, their objects and reload together.

[#3997](https://github.com/centreon/centreon-collect/pull/3997) made the
existing main-loop ownership model an explicit
[threading rule](../../conventions/engine.md#threading) for new work.

## Decision

Keep access to live hosts, services, configuration, downtimes and comments
on the Engine main loop. Run I/O and external processes asynchronously.
Hand control operations back through `command_manager` and completed checks
through the result queue. Let the loop apply the changes.

## Consequences

- The loop serializes state changes. New producers can submit work without
  taking locks across the monitoring object graph.
- A long reload delays queued work. The [event loop](../../../engine/src/events/loop.cc)
  must also drain the queue while scheduled checks keep it busy. Waiting for
  idle time alone can starve gRPC commands and CMA results.
- Two legacy FIFO commands, `PROCESS_HOST_CHECK_RESULT` and
  `PROCESS_SERVICE_CHECK_RESULT`, access registries on the FIFO thread.
  They remain [known deviations](../../conventions/engine.md#known-deviations--do-not-copy).

## When to Amend

- Revisit when a replacement ownership model demonstrates safe concurrent
  lookups, updates and object removal during reload under sustained check load.
