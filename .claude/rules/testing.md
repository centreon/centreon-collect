---
paths:
  - "tests/**"
  - "**/test/**"
  - "**/tests/**"
  - ".github/workflows/**"
  - ".github/scripts/**"
---

# Automated tests

This path holds automated tests or the CI that runs them. Before changing it, read `docs/testing.md` and name it in the plan: it says which test a change needs, how unit tests are written, and how CI dispatches them. For a Robot suite or keyword (`tests/**/*.robot`, `tests/resources/`), also read `docs/conventions/tests.md`.
