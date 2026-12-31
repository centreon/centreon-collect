# ADR-0001: Extend wire contracts without breaking older peers

- **Status:** Proposed
- **Date:** 2026-11-04

## Context

An operator can upgrade the central server while pollers still run an older
Broker. Engine and the monitoring agent (CMA) can also run different releases.
A breaking change would require a coordinated upgrade. Even that would leave
older events in retention files and customer Lua scripts that read BBDO fields
by name.

The project made additive evolution an explicit
[cross-component rule](../../../ARCHITECTURE.md#cross-component-rules) in
[#3997](https://github.com/centreon/centreon-collect/pull/3997).

## Decision

Extend supported BBDO, CMA and management API contracts by addition. Update
the producer and consumer in the same pull request while keeping each
compatible with supported older peers.

Give new fields unused numbers and preserve existing meaning when a field is
absent. Keep BBDO event identifiers and Lua-visible field names stable. When
Engine needs an agent to understand a new operation, check the capability
advertised in [`AgentInfo`](../../../agent/proto/agent.proto) before sending it.

## Consequences

- Operators can upgrade peers independently within the supported version range.
- Retired field numbers stay unavailable. A producer must keep existing data
  usable when an older peer ignores a new field or skips a new event.
- [BBDO negotiation](../../architecture/broker/README.md#bbdo) still rejects a
  different major version. Additive changes do not remove that boundary.

## When to Amend

- Revisit when a required change cannot be represented additively and a new
  protocol version has a migration path for peers, retained events and Lua scripts.
