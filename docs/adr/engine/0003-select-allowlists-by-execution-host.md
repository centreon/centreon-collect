# ADR-0003: Choose the allowlist by where the check runs

- **Status:** Proposed
- **Date:** 2025-07-24

## Context

Engine dispatches checks to the poller and to monitored hosts running the
Centreon Monitoring Agent (CMA). A command allowed on a monitored host may
be forbidden on the poller. A single list either rejects the agent command
or requires the operator to allow it on the poller too.

[#2522](https://github.com/centreon/centreon-collect/pull/2522) separated
the policies. A later [forced-check regression](https://github.com/centreon/centreon-collect/pull/3871)
showed why the distinction must survive every dispatch path. A scheduled
agent check succeeded while forcing the same check applied the poller's rules.

## Decision

Have Engine select the policy by execution host for both scheduled and forced
checks. Apply the poller allowlist to local checks. For an agent check, apply
the target host's `cma-whitelist.hosts` entry if present. Otherwise use
`cma-whitelist.default`.

## Consequences

- Operators can authorize an agent command without granting the poller the
  same permission. They must maintain both policies.
- A host entry replaces the CMA default. An [empty selected rule set](../../../engine/src/configuration/whitelist.cc)
  allows every command, so an empty host entry can override a restrictive default.
- New dispatch paths must preserve the target host. The
  [host and service regression scenarios](../../../tests/broker-engine/cma2.robot)
  exercise conflicting poller and agent policies.

## When to Amend

- Revisit if a unified policy can express distinct permissions for each
  execution host and preserve them across scheduled and forced checks during migration.
