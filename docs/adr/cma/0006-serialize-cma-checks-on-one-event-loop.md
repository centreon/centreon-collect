# ADR-0006: Run CMA scheduling and check callbacks on one Asio event loop

- **Status:** Proposed
- **Date:** 2024-06-25

## Context

The Centreon Monitoring Agent (CMA) handles timers, check completions and
configuration updates while several checks are in flight. These operations
share the scheduler queue, the count of active checks and each check's state.

The [original agent design](https://github.com/centreon/centreon-collect/blob/7d96154b4181f8e9732191a6b6428b9655751adc/agent/doc/agent-doc.md#L5-L6)
put these operations on one thread so ordinary scheduling needs no mutex.
The [native check design](https://github.com/centreon/centreon-collect/blob/994c5d70490a9278a270863e6aca72e6fadaea5c/agent/doc/agent-doc.md#L29-L33)
kept that assumption. Running the same handlers on a pool would allow
completions and timers to update shared state concurrently unless another
mechanism serialized access.

## Decision

Run the agent's Asio `io_context` on one thread. Handle scheduling, timers
and check completions on that thread. Post incoming gRPC messages and worker
results to the loop before acting on them.

Allow multiple checks to be in flight through asynchronous I/O and plugin
processes. Offload blocking OS calls to workers and synchronize access to
data shared across thread boundaries.

## Consequences

- Ordinary scheduler callbacks run one at a time even when several checks
  finish together. Increasing `max_concurrent_checks` allows more outstanding
  checks without adding threads to the loop.
- One slow callback delays every timer and result export. A disk query
  that can hang on a network drive needs a worker and a way to return its
  result to the loop.
- In reversed mode, accepting a stream can create the scheduler on a gRPC
  thread, and a stream error can stop it there. These
  [known deviations](../../conventions/cma.md#known-deviations--do-not-copy)
  limit what callers can assume about scheduler lifetime.

## When to Amend

- Revisit if measurements show that callback work on the loop causes missed
  check intervals after blocking operations have been moved to workers.
- Revisit if a required API forces concurrent updates to scheduler state
  that cannot be handed back to the loop.
