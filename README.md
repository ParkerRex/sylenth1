# Synthia

I used to make a lot of music with [Sylenth1](https://www.lennardigital.com/sylenth1/), and I wanted to see how close AI models could get to recreating it as a benchmark.

I first tried this with Anthropic Fable 5.1 in June or July when it came out, and it kind of flopped. Later, I had a bunch of extra ChatGPT Astra tokens, threw Astra at it, and got really close.

I don't want to take away from what LennarDigital has built. Sylenth1 is awesome. This is just a recreation of that amazing plugin. I highly recommend paying for the original if you want to use it, because this isn't going to sound as good. But it's pretty cool what you can do.

**[Contribute with a coding agent](#contribute-with-a-coding-agent)** · [Build locally](#build-locally) · [CLI and MCP](docs/AGENT_CONTROL.md) · [Instrument guide](#play-and-edit)

![Synthia Part A with the Pluck Core 01 preset](docs/assets/screenshots/part-a-pluck.png)

## Contribute with a coding agent

Pick an [open issue](https://github.com/ParkerRex/sylenth1/issues) or bring a small change of your own. Paste this into your coding agent and add your issue number or idea. Review the result before it goes up.

```text
Work on one focused contribution to https://github.com/ParkerRex/sylenth1.
Use a fresh clone or fetch upstream master without disturbing local work.
Read CONTRIBUTING.md, AGENTS.md and their required docs, then read
.codex/skills/file-pr/SKILL.md and .codex/skills/sol-loop/SKILL.md.
Check open issues and PRs. Pick an issue or propose one small change.
Agree on scope with me and branch from current upstream/master.
Reproduce the problem where applicable. Make the smallest useful change,
run the checks for this platform and scope, and review the entire diff.
Rebase on current master and repeat affected checks. Show me the result.
With my approval, push only the branch to my fork and open one tested PR
against ParkerRex/sylenth1:master. Tag @ParkerRex in the PR with the issue,
tested SHA, environment, exact commands, results, gaps and AI disclosure.
Claim only platforms and hosts you tested. Leave merging to maintainers.
```

[CONTRIBUTING.md](CONTRIBUTING.md) has the fork commands, test choices and [PR template](.github/PULL_REQUEST_TEMPLATE.md). To **control the synth** from an agent, use the separate [local renderer API](docs/AGENT_CONTROL.md).

## Play and edit

Synthia is a C++20/JUCE instrument with four oscillators across two stereo parts, independent filters and amp envelopes, two modulation envelopes, two LFOs, a step arpeggiator and seven effects.

- Start with **Part A** or **Part B** in the [classic editor](docs/SCREENSHOTS.md). When an active voice retriggers, it blends into its new attack over 2 ms.
- Open **PRESETS** for [512 program slots, favorites and the file library](docs/PRESET_SCHEMA.md#program-workflow). **Audition** previews a file through live audio. Save edits before **Load into** replaces a slot and its Reset sound.
- Choose **ENGINE** below the mixer for [nine optional modes](docs/ENGINE_OPTIONS.md). All nine default to off. Choose them before playing. You can also [export level-balanced copies](docs/PRESET_SCHEMA.md#optional-level-balanced-copies) of the 17 factory presets other than Init.

Thanks to [@DVibescode](https://github.com/DVibescode) for contributions including the browser, engine modes and factory level work.

## Build locally

Use Git, CMake 3.24+, a C++20 compiler and Python 3. A fresh configure fetches pinned JUCE `8.0.18-security` and nlohmann/json `3.12.0`. See [dependency options](docs/AGENT_CONTROL.md#build-and-try-it) for local checkouts.

| Goal | Where to start |
| --- | --- |
| macOS AU, VST3 and Standalone | Install Xcode Command Line Tools. The [build targets](docs/BUILD_RELEASE.md#supported-build-target) are Apple Silicon and Intel, macOS 11+. |
| Experimental Linux VST3 | Follow the [Linux dependencies and bundle test](docs/BUILD_RELEASE.md#experimental-linux-vst3). [REAPER validation](https://github.com/ParkerRex/sylenth1/issues/72) is still open. |
| Offline rendering on macOS or Linux | [Build only SynthiaRender](docs/AGENT_CONTROL.md#build-and-try-it) and try a synthetic note over JSON lines or use local MCP over stdio. Each process owns its patch. It cannot edit a running DAW. |

For a full Debug build from the repository root, use a desktop session for editor tests.

```sh
cmake -S . -B build -DSYNTHIA_ENABLE_TESTS=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build --config Debug -j 4
ctest --test-dir build -C Debug --output-on-failure
```

Look under `build/SynthiaPlugin_artefacts/Debug/` for the formats above. Automatic installation is off by default. See [validation](docs/VALIDATION.md) for renders and host checks.

## Project status

[Native qualification](docs/exec-plans/active/2026-10-09-complete-classic-native-rebuild.md) is in progress. Host compatibility and [Sylenth1 equivalence](docs/CLASSIC_PARITY.md) each need separate evidence. [Public distribution](docs/BUILD_RELEASE.md) still requires host, licensing, signing and installation checks. Browser/Wasm and conversational editing are deferred.

See the [product contract](SPEC.md), [source map](AGENTS.md#source-map) and [documentation index](docs/index.md). Manuals and reference screenshots are for research. Use owned or explicitly licensed code, presets and assets.
