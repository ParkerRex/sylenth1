# Maintainer notes: Tobi-inspired contribution craft

These are Parker's Synthia-specific recommendations adapted from his Tobi Lütke maintainer research, not a policy Tobi authored or an endorsement. Public background: [Tobi's interview](https://fs.blog/knowledge-project-podcast/tobi-lutke-3/) and [the host's explanation of the slop grenade](https://fs.blog/slop-grenade/). SPEC.md, AGENTS.md and CONTRIBUTING.md define this project's actual contracts.

## Responsibility
Do not hand a reviewer work that you did not read, verify, and prune. Humans are accountable for each submitted line, whether typed or generated. Tests are evidence, not a substitute for understanding a diff. Explain the behavior, the failure the check detects, and what remains unverified. Disclose the model and harness; never guess their identities.

## Scope and correctness
- Name one behavior per PR. Check the current base and open issues/PRs before editing. Keep dependency changes, refactors, ports and formatting separate unless technically inseparable.
- Reproduce a bug on a named baseline before fixing its mechanism; report missing reproduction honestly. Do not suppress errors, silently overwrite state, or weaken checks just to pass.
- Preserve supported parameter IDs, presets, state and native build contracts unless the change explicitly revises the spec. Treat state, MIDI ownership and realtime/concurrency boundaries as high-risk.
- Remove unused complexity; do not introduce speculative abstractions or broaden the product without discussion.

## Proof and design
- Define observable behavior and a realistic failure first. Reuse the strongest existing test. Where coverage is missing, add one focused behavior regression that fails for the intended reason on the baseline.
- Prefer a local contract test for local logic and real host or integration evidence for behavior at those boundaries. Use independent expectations, owned fixtures and actual commands, not assertions that merely mirror implementation.
- Use small explicit functions, named domain types, direct errors and comments explaining why. Dependencies are deliberate. Performance claims require before/after measurements with setup and tradeoffs.
- Update the single authoritative document with the code; do not append contradictory instructions.

## Hand-off
Review every line and the final PR text. Provide the problem, resulting behavior, cause, exact commands and results (including skips, failures, versions and head SHA), material limits, and AI assistance. Rebase your own branch only with authorization and repeat affected checks. Maintain a small diff; address concrete defects and decline distractions with evidence. Passing tests does not grant permission to publish, merge, or modify other contributors' branches. A submitted PR is not shipped code until merged; release acceptance is separate.
