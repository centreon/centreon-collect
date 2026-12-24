# Architecture Decision Records

Write one record in English per structuring decision in `docs/adr/<component>/NNNN-<slug>.md`.
Use the component that owns the decision, or `global/` for a policy shared across components.
Keep one numbering sequence across all folders. Moving a record preserves its number.
The existing design is described in [`ARCHITECTURE.md`](../../ARCHITECTURE.md) and the component files.

With Claude Code, `/create-adr` drafts the record from this file and opens its pull request.

## When to write one

At least one of these is true:

- several serious options were debated;
- going back is expensive (migration, compatibility between agent, Engine and Broker versions, customer impact);
- the choice will be questioned and the reason must stay traceable.

Choosing a protocol, a language or an exchange format is an ADR. A style rule is a convention.

## Lifecycle

- Written before or with the pull request that implements it, validated by the people the decision concerns.
- `Proposed` when the pull request opens, `Accepted` when it merges. An accepted ADR is never rewritten: only its status changes.
- A changed decision is a new ADR that marks the old one `Superseded by ADR-NNNN`, and updates the architecture or conventions sections it affects.
- The matching architecture or conventions section states the rule in one line and links the ADR.
- An ADR written after the fact for a decision already in place gives the real date of the decision.

## Template

```markdown
# ADR-NNNN: [Decision stated as an imperative]

- **Status:** Proposed | Accepted | Superseded by ADR-NNNN
- **Date:** YYYY-MM-DD

## Context

[The problem, the current practice and why it is not settled. Then the alternatives weighed and why each lost.]

## Decision

[The rule, in a few imperative sentences.]

## Consequences

- [What changes, what it costs, the exceptions.]

## When to Amend

- [The facts that would reopen this decision.]
```

- Title: the decision as an imperative ("Send agent check results as OTLP"), not the topic ("Result format").
- Context includes the rejected alternatives and why: that is what keeps the debate closed.
- When to Amend: objective facts that would justify a new ADR (end of support of a distribution, new protocol version...).
- Compatible with Nygard and MADR: MADR's "Considered Options" and "Decision Drivers" go into Context.

## Records

### Global

- [ADR-0001: Extend wire contracts without breaking older peers](global/0001-extend-wire-contracts-by-addition.md) — Proposed

### CMA

- [ADR-0002: Keep the agent token out of CA bootstrap](cma/0002-keep-agent-token-out-of-ca-bootstrap.md) — Proposed
- [ADR-0006: Run CMA scheduling and check callbacks on one Asio event loop](cma/0006-serialize-cma-checks-on-one-event-loop.md) — Proposed
- [ADR-0007: Exchange CMA results and Engine configuration on one bidirectional gRPC stream](cma/0007-use-a-bidirectional-grpc-stream.md) — Proposed

### Engine

- [ADR-0003: Choose the allowlist by where the check runs](engine/0003-select-allowlists-by-execution-host.md) — Proposed
- [ADR-0004: Give the main loop ownership of Engine state](engine/0004-keep-engine-state-on-the-main-loop.md) — Proposed

### Broker

- [ADR-0005: Keep Broker OTLP export independent of SQL storage](broker/0005-keep-otlp-export-independent-of-sql.md) — Proposed
