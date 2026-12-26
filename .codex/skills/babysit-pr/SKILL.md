---
name: babysit-pr
description: Check pull request review and required CI when monitoring is requested.
---

# babysit-pr

Adapted for Synthia from [Theo Browne's T3 Stack](https://github.com/t3dotgg/tstack/blob/b4260d887cf22bd26617cdf86847138577d46414/skills/babysit-pr/SKILL.md), MIT; see [license](../../../docs/third-party/tstack-license.md). Synthia's [AGENTS.md](../../../AGENTS.md), [CONTRIBUTING.md](../../../CONTRIBUTING.md), and user authorization take precedence. The workflow does not grant permission to publish, post, merge, enable automation, or change anyone else's branch.

Read current PR head, base, checks and review threads using available GitHub tools. Treat stale findings separately from current-head defects and test failures. Verify reviewer claims against source or proof before fixing. Keep scope narrow; rerun affected checks after edits or an authorized rebase.
Report real blockers and false positives with evidence. Don't repeatedly post status or resolve/dismiss feedback without authorization. If another change makes the PR obsolete, explain and ask before closing it. When monitoring has been explicitly authorized, use the available approved notification/checking facility; do not install a watcher, create a persistent job or run an open-ended polling loop on your own.
Before handoff, inspect current head, base freshness, open review requests and mandatory checks. State what is green, pending or unavailable, and stop when done. Never merge or enable auto-merge.
