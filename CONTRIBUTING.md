# Contributing to Synthia

Synthia is an experiment in recreating the classic Sylenth1 workflow with owned C++/JUCE code. Contributions should improve one concrete behavior, test, or document at a time. Start with [SPEC.md](SPEC.md), [the documentation index](docs/index.md), and [AGENTS.md](AGENTS.md).

Use original or explicitly licensed code, assets, and presets. Credit the reference instrument honestly. Passing Synthia tests or producing a similar screenshot does not establish Sylenth1 audio or pixel equivalence. Do not copy vendor logos, screenshot backplates, proprietary factory presets, or algorithms extracted from binaries into the product. Read [the conformance record](docs/CLASSIC_PARITY.md) before making fidelity claims.

## Get the source

Fork [ParkerRex/sylenth1](https://github.com/ParkerRex/sylenth1) on GitHub, then replace `YOUR_USERNAME` below with your account:

```sh
git clone https://github.com/YOUR_USERNAME/sylenth1.git
cd sylenth1
git remote add upstream https://github.com/ParkerRex/sylenth1.git
git fetch upstream --prune
git switch -c codex/describe-your-change upstream/master
```

The upstream default branch is currently `master`. `origin` is your fork and `upstream` is Parker's repository. Use a precise branch name such as `codex/fix-program-reset`. Preserve any existing uncommitted work before switching branches or rebasing.

## Before editing

Check [open issues](https://github.com/ParkerRex/sylenth1/issues) and [pull requests](https://github.com/ParkerRex/sylenth1/pulls) for overlapping work. Agree on the problem and scope before a large change. Fix the smallest thing that actually solves the problem; do not mix platform ports, DSP changes, formatting sweeps, or dependency upgrades.

Humans and agents follow the same expectations: understand the final diff, use the existing architecture, verify behavior, and own any mistakes. No particular AI model or harness is required. Our [maintainer notes](docs/maintainer-profile.md) explain the Tobi-inspired contribution philosophy. The following local, tool-neutral workflows adapt Theo Browne's MIT-licensed T3 Stack with Synthia-specific authorization and review gates (see [third-party notice](docs/third-party/tstack-license.md)). They are readable guidance, not executable setup steps.

| Workflow | Use |
| --- | --- |
| [file-pr](.codex/skills/file-pr/SKILL.md) | Prepare a focused PR |
| [sol-loop](.codex/skills/sol-loop/SKILL.md) | Bounded independent review |
| [babysit-pr](.codex/skills/babysit-pr/SKILL.md) | Review and CI when monitoring is requested |
| [leaving-pr-comments](.codex/skills/leaving-pr-comments/SKILL.md) | Evidence-backed, attributed feedback |
| [full-stop](.codex/skills/full-stop/SKILL.md) | Finish through verified handoff |
| [modernize](.codex/skills/modernize/SKILL.md) | Bring a contribution onto current upstream |
| [takeover](.codex/skills/takeover/SKILL.md) | Continue existing work with permission |

Read the relevant skill explicitly; the repository requirements and user authorization take precedence.

## Platform contributions

macOS remains the current target (AU, VST3, Standalone). Linux builds an [experimental VST3](docs/BUILD_RELEASE.md#experimental-linux-vst3). Help verify it in [REAPER](https://github.com/ParkerRex/sylenth1/issues/72). Windows portability work is welcome. Neither platform is a qualified release. Prefer shared C++20/JUCE code and narrowly scoped platform-specific build or resource handling. Keep the existing parameter IDs, preset/state schema, realtime rules, and macOS formats intact. Avoid introducing a separate DSP engine or copying proprietary material for a port.

For a portability PR, provide:
- OS/distribution version, CPU architecture, compiler, CMake and JUCE version; exact configure/build commands, including system dependency installation when relevant.
- Which formats built, which host and version actually scanned/loaded the binary, and whether editor open/close, note playback, bundled preset loading and save/reopen worked.
- Any platform-specific changes to bundle/resource lookup, and evidence that installed builds find the intended owned resources. Check from a different working directory.
- Tests run, gaps (including macOS regression proof if you cannot run it), and a small reproduction if the baseline failed.

Keep changes reviewable as source, not opaque binaries or build directories. A successful build on one distro or architecture is not a promise of support on every system. Maintainers decide which platform checks are required for merging and release.

## Build and verify your change

Start with the [build prerequisites for your platform](README.md#build-locally). For CLI or MCP changes, the [renderer-only build and test](docs/AGENT_CONTROL.md#build-and-try-it) is a quick first check. For the full suite, run from the repository root with a display available for editor tests.

```sh
cmake -S . -B build -DSYNTHIA_ENABLE_TESTS=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build --config Debug -j 6
ctest --test-dir build -C Debug --output-on-failure
```

Define the observable result first, then choose an existing check that could disprove it. [VALIDATION.md](docs/VALIDATION.md) maps behavior to tests and renders. Add a focused regression test when it protects an audible bug, persistence contract, MIDI ownership, or another consequential failure. Avoid tests that only repeat implementation details or prove unchanged deletions.

Before submitting code changes, run the default quality gate:

```sh
CMAKE_BUILD_PARALLEL_LEVEL=6 scripts/check-quality.sh
```

For documentation-only changes, check the edited links and command paths and run `git diff --check`. A build is unnecessary when executable behavior did not change. Keep build outputs, generated reports, and WAVs under `build/`.

UI changes need inspected captures of the affected states; use [the screenshot guide](docs/SCREENSHOTS.md). For plugin changes, follow the [macOS Ableton checks](docs/VALIDATION.md#host-integration) and the [Linux VST3 procedure](docs/BUILD_RELEASE.md#experimental-linux-vst3) as applicable. Record the tested binary, host environment, and missing checks. If you cannot run a host check, say so in the PR. Historical evidence and unit tests do not replace that check.

## Commit and prepare the PR

Update the relevant durable document when user-visible behavior changes. Keep unrelated refactors, formatting, and dependency updates out of the PR.

Review and commit only the files you intended to change:

```sh
git status -sb
git diff --check
git diff
# Stage your specific changed files, for example:
git add src/dsp/Arpeggiator.cpp tests/smoke/SynthDspCoreTest.cpp docs/VALIDATION.md
git commit -m "fix: release held notes when arp stops"
```

The paths above illustrate a DSP fix; stage the files relevant to your own change. Use a short conventional commit and PR title that names the behavior.

Fetch and rebase onto the latest upstream default branch before submitting:

```sh
git fetch upstream --prune
git rebase upstream/master
```

Resolve conflicts carefully and preserve other contributors' changes. After rebasing, repeat the checks affected by the change and record the tested revision with `git rev-parse HEAD`. Read every line of the final diff and PR description before pushing your branch to your fork:

```sh
git diff --check upstream/master...HEAD
git diff upstream/master...HEAD
git push -u origin HEAD
```

If you already pushed this branch and the rebase changed its history, use `git push --force-with-lease origin HEAD` only for your own contribution branch. Never force-push the upstream default branch.

## Open a pull request

Open a normal PR with adequate evidence against `ParkerRex/sylenth1`'s `master` branch. Use [GitHub's compare page](https://github.com/ParkerRex/sylenth1/compare) and select your fork and branch, or use the GitHub CLI:

```sh
gh pr create --repo ParkerRex/sylenth1 --base master --head YOUR_USERNAME:YOUR_BRANCH --web
```

Replace both placeholders; `YOUR_BRANCH` is the branch you pushed, including its `codex/` prefix. The command opens GitHub's creation form. Submit it as a normal pull request when the required evidence is available. If material validation cannot be completed, a draft is allowed only with the owner's authorization; state the exact blocker, and do not mark it ready or merge before proof.

Use the [PR template](.github/PULL_REQUEST_TEMPLATE.md). Tag @ParkerRex in the description and link the issue if applicable. Keep it short and concrete.

- **Summary:** describe the problem, resulting behavior, cause, and relevant source location. For bug fixes, give repeatable reproduction steps against a named baseline commit. Claim baseline failure only when you observed it; otherwise state the missing evidence.
- **Test plan:** list the exact commands run and their results, with pass counts when available. Name the tested revision, environment, failures, skips, and material limits. Use checked boxes only for verification you completed. Include inspected screenshots for UI changes and host evidence for plugin-facing changes.
- **Performance:** when relevant, include measured before/after results, workload/build/host conditions, and tradeoffs. Do not label estimates as measurements.
- **Disclosure:** end with a brief accurate account of AI model and harness assistance. If none was used, say so. Do not include private maintainer research or profiles.

Respond to review findings by checking the source and reproducing the issue where possible. Fix real problems; explain why a finding is false when evidence supports that conclusion. Maintainers decide when a PR is ready to merge. Agents must not merge without permission. Keep review comments actionable and tied to a concrete bug, regression, or missing proof; avoid speculative nits. If the reviewer cannot verify a claim, say why rather than inventing a result. The contributor owns the submitted change regardless of how it was produced.
