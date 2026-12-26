---
name: full-stop
description: Finish a requested task through a verified pull request handoff, not merge.
---

# full-stop

Adapted for Synthia from [Theo Browne's T3 Stack](https://github.com/t3dotgg/tstack/blob/b4260d887cf22bd26617cdf86847138577d46414/skills/full-stop/SKILL.md), MIT; see [license](../../../docs/third-party/tstack-license.md). Synthia's [AGENTS.md](../../../AGENTS.md), [CONTRIBUTING.md](../../../CONTRIBUTING.md), and user authorization take precedence. The workflow does not grant permission to publish, post, merge, enable automation, or change anyone else's branch.

Complete the requested scope and prove the behavior via repository checks; report any unavailable verification. Review against the current base, use file-pr, and open a PR only with explicit authorization. If monitoring was requested, use babysit-pr; otherwise report current check state and hand off. Stop at ready-for-maintainer-review or at a concrete blocker, with exact head SHA, proof, review status, risks and open/merged state.
Never merge, enable/disable auto-merge, change a merge queue, push default branch, force-push, create a watcher or change permissions just because this skill is loaded. If an existing PR needs status changes or a rebase, obtain approval where necessary. A draft is appropriate when material proof is blocked. User instructions and project scope still apply.
