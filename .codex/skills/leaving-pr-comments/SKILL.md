---
name: leaving-pr-comments
description: Write clear and attributable PR comments when authorized.
---

# leaving-pr-comments

Adapted for Synthia from [Theo Browne's T3 Stack](https://github.com/t3dotgg/tstack/blob/b4260d887cf22bd26617cdf86847138577d46414/skills/leaving-pr-comments/SKILL.md), MIT; see [license](../../../docs/third-party/tstack-license.md). Synthia's [AGENTS.md](../../../AGENTS.md), [CONTRIBUTING.md](../../../CONTRIBUTING.md), and user authorization take precedence. The workflow does not grant permission to publish, post, merge, enable automation, or change anyone else's branch.

Use a concise first line with the conclusion, then relevant code or proof. Distinguish facts from judgment and skip filler. For agent-authored comments on a user's behalf, use:
```md
> [!NOTE]
> 🤖 **<model or harness> responding on behalf of <user>**

Actual comment starts here.
```
Use the real model name when known or the harness alone; never invent attribution. Preview text and attachments for secrets or private details. Do not add attribution to PR descriptions/commit messages or material the user explicitly asks to post verbatim. Post only with authorization, confirm the returned comment URL, and resolve review threads only if authorized and after confirming the response.
