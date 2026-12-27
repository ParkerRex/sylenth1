# Local control for SynthiaRender

Each process owns one Init patch. Send one JSON object per line on stdin and read one response per request on stdout. Keep the process alive to edit and render the same patch. Closing stdin ends the session. The renderer uses the existing JUCE parameter layout, preset manager and SynthEngine. It opens no editor, audio device or network listener and has no connection to a running host.

## Build and try it

Run from the repository root with CMake 3.24+, Ninja, a C++20 compiler and Python 3 for tests. Default configuration fetches pinned JUCE and [nlohmann/json 3.12.0](https://github.com/nlohmann/json/releases/tag/v3.12.0) for strict JSON parsing. For an offline configure, supply both `-DSYNTHIA_JUCE_PATH=/absolute/path/to/JUCE` and `-DFETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON=/absolute/path/to/json` using the respective source trees. Only SynthiaRender links the [MIT-licensed JSON library](third-party/nlohmann-json-license.txt).

```sh
cmake -S . -B build/headless -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DSYNTHIA_ENABLE_TESTS=ON \
  -DSYNTHIA_ENABLE_COPY_AFTER_BUILD=OFF
cmake --build build/headless --target SynthiaRender -j 5
ctest --test-dir build/headless -R '^SynthiaAgentControl$' --output-on-failure
```

This example plays a single synthetic note, releases it, saves the patch and reloads it. The render response is the JSON metrics report. The WAV and preset are the only requested artifacts.

```sh
out=$(mktemp -d "$PWD/build/control.XXXXXX")
./build/headless/SynthiaRender --control --root "$out" <<'JSON'
{"version":1,"op":"init"}
{"version":1,"op":"apply_batch","values":{"master.level_db":-12}}
{"version":1,"op":"read","id":"master.level_db"}
{"version":1,"op":"render","path":"note.wav","sample_rate":48000,"block_size":512,"frames":8192,"tail":24000,"events":[{"type":"note_on","note":60,"velocity":88,"sample":317},{"type":"note_off","note":60,"sample":4401}]}
{"version":1,"op":"save_preset","path":"Example.SynthiaPreset"}
{"version":1,"op":"init"}
{"version":1,"op":"validate_preset","path":"Example.SynthiaPreset"}
{"version":1,"op":"load_preset","path":"Example.SynthiaPreset"}
JSON
```

## Control v1

Start with `{"version":1,"op":"capabilities"}` for the product version, preset version, file permissions, limits and tool input schemas. For the CLI add `op` to each tool's arguments. Unknown operations, extra fields, duplicate object keys and unsupported versions fail. A failed request leaves the session available for subsequent requests. Each request is independent.

| Operation | Arguments besides version | Result |
| --- | --- | --- |
| `describe_parameters` | None | Registry IDs, names, groups, types, physical bounds, interval, units, choices, defaults, automation and preset flags, current values |
| `read` | `id` | Current value keyed by ID |
| `apply_batch` | Nonempty `values` map keyed by ID | Applied values after JUCE interval snapping and float conversion. The whole map must pass before any edit takes effect. Use JSON booleans, exact choice strings and physical numbers. Bounds are checked at the registry’s float precision, as in preset loading. |
| `init` | None | Restore registry defaults |
| `randomize` | Integer `seed` from 0 to 2147483647 | Replace the patch with a seeded native randomized state |
| `validate_preset`, `load_preset` | `path` | Validate the [owned preset](PRESET_SCHEMA.md) envelope v1 and payload schema 2. Only load replaces the sound, starting from defaults. |
| `capture_preset` | None | Owned patch document in memory |
| `save_preset` | `path`, optional `overwrite` | Write the captured sound with user metadata. Browser metadata from imported files is not preserved. |
| `render` | `path`, `frames`, `events`, optional `tail`, `block_size`, `sample_rate`, `overwrite` | Relative artifact path, total frames, sample rate, block size, channel count, final active voice count, pre-PCM peak and RMS |

Successful replies have `version`, `ok:true` and `result`. For example, a failed batch can return

```json
{"version":1,"ok":false,"error":{"code":"range","field":"master.level_db","message":"outside parameter range"}}
```

CLI exit codes are 0 for success, 2 for usage, input, state or audio errors, 3 for file errors and 130 for an interrupted session. Ordinary request errors accumulate the highest status until EOF. A line over 1 MiB ends the session with status 2. JSON nesting is limited to 24 levels.

## Note and controller timeline

Every render starts with a freshly prepared engine and the current patch. The default sample rate is 48000 Hz (22050–96000), block size 512 (1–8192) and tail zero. Use integers for those settings and for frame counts. Total frames including the tail must be 1–2880000. An empty event array is valid. At most 4096 events may occur in nondecreasing integer `sample` order from zero through `frames - 1`. They take effect before that sample. Ties follow input order. Tail frames extend processing without injecting note-offs.

| Event type | Additional fields |
| --- | --- |
| `note_on` | Integer `note` 0–127 and integer `velocity` 1–127 |
| `note_off` | Integer `note` 0–127 |
| `sustain` | Boolean `down` |
| `pitch` | Bipolar bend `value` from −1 to 1 |
| `modulation` | Wheel `value` from 0 to 1 |
| `all_notes_off` | None. Release notes. |
| `panic` | None. Clear voices, held notes and effect state immediately. |

Panic belongs in the event array. No live voice survives a render. The seed controls patch randomization only. Compare repeated fixed-patch renders on one build byte for byte. For cross-platform qualification of the Init example, require matching lengths and compare decoded PCM16 samples with a tolerance of one quantization step per channel. This is a test target. Cross-platform equivalence remains unverified.

## File permissions and cancellation

Without `--root`, no request can read or write files. Choose an existing, private, trusted local directory dedicated to the session. Every tool call has access to eligible files directly in that directory. Avoid shared or network-mounted locations. Paths are relative leaf names of 1–200 ASCII letters, digits, spaces, dots, underscores or hyphens. Leading dots, directory separators, links and nonregular files are rejected. Use exact `.SynthiaPreset` and `.wav` suffixes. Preset inputs and serialized captures are limited to 1 MiB each. If the expanded capture exceeds this limit, capture and save return a `limit` error and leave existing files untouched.

For replacement, both launch with `--allow-overwrite` and send `"overwrite":true` on that request. Publication stages a private file in the selected directory and uses a same-directory hard link for exclusive creation or rename for replacement. The filesystem must support these operations. SIGINT or SIGTERM stops processing. An interrupted render before publication leaves the destination alone. Once published, a complete file can survive a lost response. Check before retrying. A hard kill can leave a hidden staging file.

## MCP over stdio

Configure a local MCP client with the absolute executable and a dedicated directory. Omit the two directory arguments for an in-memory session.

```json
{
  "mcpServers": {
    "synthia": {
      "command": "/absolute/path/to/build/headless/SynthiaRender",
      "args": ["--mcp", "--root", "/absolute/path/to/chosen-directory"]
    }
  }
}
```

The adapter supports MCP 2025-11-25 and 2025-06-18. Initialize, send `notifications/initialized`, then use `tools/list` and `tools/call`. Calls run serially. The adapter exposes no command execution, host integration or background jobs. Use process signals for interruption. For example, send this request after initialization.

```json
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"apply_batch","arguments":{"version":1,"values":{"master.level_db":-12}}}}
```

The CLI reply appears verbatim as `structuredContent` and as serialized text. Failed tool executions set `isError`. Protocol errors use JSON-RPC errors. Stdout carries only protocol traffic. See [validation](VALIDATION.md#local-control) for the executable checks.
