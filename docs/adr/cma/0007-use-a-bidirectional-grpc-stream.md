# ADR-0007: Exchange CMA results and Engine configuration on one bidirectional gRPC stream

- **Status:** Proposed
- **Date:** 2024-06-25

## Context

Engine needs to send configuration changes to connected agents as they happen.
Some deployments also require the poller to open the connection, for example
when the agent runs in a DMZ. A design limited to agent-initiated result
uploads would require polling or a separate channel for configuration updates
and would leave those deployments without a way to connect.

The [original protocol](https://github.com/centreon/centreon-collect/blob/7d96154b4181f8e9732191a6b6428b9655751adc/agent/proto/agent.proto#L26-L51)
defined both connection directions. The [Engine design note](https://github.com/centreon/centreon-collect/blob/612c91a7c2828a762f7bb058c66cfda9cf267e61/engine/modules/opentelemetry/doc/opentelemetry.md#L211-L216)
records the deployment and configuration requirements.

## Decision

Use one long-lived bidirectional gRPC stream per CMA session. Let the agent
connect to Engine in direct mode or Engine connect to the agent in reversed
mode. Use the same [message types](../../../agent/proto/agent.proto) in both
directions. The agent identifies itself first, Engine supplies configuration
and the agent returns results on that stream.

## Consequences

- Engine can push new configuration without waiting for the next result.
  Both connection modes must support the same protocol changes.
- A broken stream interrupts both configuration updates and result delivery.
  [Recovery differs by mode](../../architecture/agent/cma-startup.md#connection-loss-and-shutdown).
  In direct mode checks continue on the last configuration and batches sent
  while disconnected are lost. In reversed mode the scheduler stops until
  Engine reconnects and supplies configuration.
- The separate [CA bootstrap call](0002-keep-agent-token-out-of-ca-bootstrap.md)
  precedes the authenticated session in deployments that use it.

## When to Amend

- Revisit if an agent must serve multiple Engines concurrently or if control
  and result traffic must remain independently available during an outage.
