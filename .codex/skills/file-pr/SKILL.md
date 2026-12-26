---
name: file-pr
description: Prepare a concise, evidence-backed pull request when asked to open a PR.
---

# file-pr

Adapted for Synthia from [Theo Browne's T3 Stack](https://github.com/t3dotgg/tstack/blob/b4260d887cf22bd26617cdf86847138577d46414/skills/file-pr/SKILL.md), MIT; see [license](../../../docs/third-party/tstack-license.md). Synthia's [AGENTS.md](../../../AGENTS.md), [CONTRIBUTING.md](../../../CONTRIBUTING.md), and user authorization take precedence. The workflow does not grant permission to publish, post, merge, enable automation, or change anyone else's branch.

1. Check for an existing PR for the branch; inspect current base, open overlapping work and final diff. Keep scope focused. Run relevant checks and read every changed line.
2. Use a short conventional title describing the result. State the concrete problem and solution in plain language rather than listing implementation details. Include the observed baseline/reproduction for a bug and source location.
3. Fill in the repository PR template with exact commands, actual results, environment, head SHA and proof; state failures and skips. Keep tests only where they cover a realistic regression. Include current host or screenshot evidence for plugin/UI changes.
4. Disclose model and harness, including contributing agents if known; use harness alone where model identity is unavailable. Check the title, body and attachments for sensitive content.
5. With explicit authorization, open a normal PR against the current default branch; if important validation is blocked, disclose that limitation and use draft rather than claiming readiness. Do not merge. Do not post extra comments unless authorized and useful.
