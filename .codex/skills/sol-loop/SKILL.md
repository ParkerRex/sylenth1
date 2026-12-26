---
name: sol-loop
description: Run a bounded second-model review when requested.
---

# sol-loop

Adapted for Synthia from [Theo Browne's T3 Stack](https://github.com/t3dotgg/tstack/blob/b4260d887cf22bd26617cdf86847138577d46414/skills/sol-loop/SKILL.md), MIT; see [license](../../../docs/third-party/tstack-license.md). Synthia's [AGENTS.md](../../../AGENTS.md), [CONTRIBUTING.md](../../../CONTRIBUTING.md), and user authorization take precedence. The workflow does not grant permission to publish, post, merge, enable automation, or change anyone else's branch.

Use an independent reviewer if available; report the actual model and harness, do not assume a specific provider or model exists. Reviewers are read-only, must not edit, publish, or spawn more reviewers. Start with scope, base SHA, changed paths, the intended behavior, and checks (including missing or failing checks). The reviewer should inspect surrounding code and return only evidence-backed real defects: blocker, should-fix, or nit; file:line, failure, suggested minimal remedy. Favor small changes; skip style and speculative edge cases.
Verify each finding yourself. Fix real defects with the smallest change and direct proof; dispute incorrect findings with concrete evidence. Rerun relevant checks. Up to three rounds, five only for security/state/concurrency or an explicitly requested budget; stop early if only nits remain or changes are documentation-only, and stop if the scope grows materially. Follow up only on outstanding defects and changed behavior.
Report checked revision, rounds, verdict, tradeoffs and unresolved problems. Hitting a round cap is not approval. Do not push during review; publish only when authorized. No independent model? Report the limitation and do the best direct review available.
