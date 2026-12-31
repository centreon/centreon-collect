# ADR-0002: Keep the agent token out of CA bootstrap

- **Status:** Proposed
- **Date:** 2026-12-23

## Context

In direct mode, a monitoring agent can start with a trusted fingerprint but
without the certificate authority (CA) certificate. To fetch it, the agent
must contact a server whose certificate it cannot yet verify.

Reusing the normal gRPC credentials exposed the agent's token to that server
before the agent could check its identity. Checking the returned CA afterwards
would be too late to protect the token. The
[Engine certificate service](../../../engine/modules/opentelemetry/src/certificate_service.cc)
only needs the fingerprint for this call.
[#4411](https://github.com/centreon/centreon-collect/pull/4411) removed the
token from the fetch.

## Decision

Use a [separate gRPC configuration](../../../agent/src/grpc_ca_bootstrap.cc)
for `GetCACertificate`. Omit the agent token. Send the configured SHA-256
fingerprint in `x-token` and compare the returned CA's fingerprint locally.
Discard a mismatch. Use the agent token on the normal stream only after
establishing verified TLS in this workflow.

## Consequences

- The bootstrap endpoint never receives the agent's bearer token. The
  fingerprint identifies a public certificate and cannot authenticate an agent.
- Administrators must provision a trusted fingerprint and update it when the
  CA changes. The agent must keep bootstrap credentials separate from stream
  credentials, including when connection settings change.
- This exchange applies only to [direct-mode bootstrap](../../architecture/agent/cma-startup.md#trust-and-security).
  Reversed connections do not fetch a CA this way.

## When to Amend

- Revisit if all supported installations provision a CA before first contact
  or a new enrollment service authenticates the server before requesting credentials.
