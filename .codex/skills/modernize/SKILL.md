---
name: modernize
description: Update an existing authorized contribution to current upstream.
---

# modernize

Adapted for Synthia from [Theo Browne's T3 Stack](https://github.com/t3dotgg/tstack/blob/b4260d887cf22bd26617cdf86847138577d46414/skills/modernize/SKILL.md), MIT; see [license](../../../docs/third-party/tstack-license.md). Synthia's [AGENTS.md](../../../AGENTS.md), [CONTRIBUTING.md](../../../CONTRIBUTING.md), and user authorization take precedence. The workflow does not grant permission to publish, post, merge, enable automation, or change anyone else's branch.

Check base/head, current upstream, conflicts and duplicated work. Read what has changed since branch creation and identify semantic conflicts even if Git can merge automatically. Rebase or cherry-pick only the requested branch when authorized, preserving others' work. Re-run affected verification at the new head; do not carry over a prior pass status. Explain any deliberately superseded implementation. No automatic merge, deletion or closing of a different PR.
