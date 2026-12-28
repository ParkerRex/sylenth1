"""Black-box control checks. All files and synthetic notes belong to this run."""

from contextlib import contextmanager
import json
import math
import os
from pathlib import Path
import signal
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import wave

from control_render import FIXTURE, NOTE, REQUESTS

RENDERER = Path(sys.argv.pop(1)).resolve()
LEVEL = "master.level_db"
MODE = "engine.tracking_filter"
TRANSPORTS = (None, "2025-06-18", "2025-11-25")
ON, OFF = NOTE["events"]
PANIC = {"type": "panic", "sample": 7219}


def command(op, **args):
    return {"version": 1, "op": op, **args}


def render(path, **args):
    return {**NOTE, "path": path, **args}


def batch(value, **more):
    return command("apply_batch", values={LEVEL: value, **more})


def lines(requests):
    return "".join((r if isinstance(r, str) else json.dumps(r)) + "\n" for r in requests)


class ControlTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(dir=RENDERER.parent)
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.cli = [RENDERER, "--control", "--root", self.root]

    def call(self, *requests, code=0, options=(), renderer=None):
        p = subprocess.run([renderer or self.cli[0], *self.cli[1:], *options], input=lines(requests), capture_output=True,
                           text=True, timeout=60, cwd=self.root)
        self.assertEqual(p.returncode, code, p.stderr + p.stdout[:500])
        responses = [json.loads(line) for line in p.stdout.splitlines()]
        self.assertEqual(len(responses), len(requests))
        for r in responses:
            self.assertEqual(r["version"], 1)
            if code == 0:
                self.assertTrue(r["ok"], str(r)[:500])
            if not r["ok"]:
                self.assertTrue(r["error"]["code"] and r["error"]["message"])
        return responses

    @contextmanager
    def session(self, protocol, *, root=None):
        """Feed replies back into the same CLI or MCP process."""
        args = [RENDERER, "--mcp" if protocol else "--control"]
        if root is not None:
            args.extend(["--root", root])
        with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              text=True, cwd=self.root) as process:
            def send(request):
                process.stdin.write(lines([request]))
                process.stdin.flush()

            request_id = 0

            def rpc(method, **params):
                nonlocal request_id
                request_id += 1
                send({"jsonrpc": "2.0", "id": request_id, "method": method, "params": params})
                return json.loads(process.stdout.readline())["result"]

            if protocol:
                init = rpc("initialize", protocolVersion=protocol, capabilities={},
                           clientInfo={"name": "control-test", "version": "1"})
                self.assertEqual(init["protocolVersion"], protocol)
                send({"jsonrpc": "2.0", "method": "notifications/initialized"})

            status = 0

            def call(op, **args):
                nonlocal status
                if protocol:
                    result = rpc("tools/call", name=op, arguments={"version": 1, **args})
                    reply = result["structuredContent"]
                    self.assertEqual(result["isError"], not reply["ok"])
                    self.assertEqual(json.loads(result["content"][0]["text"]), reply)
                    if op == "capabilities" and reply["ok"]:
                        self.assertEqual(rpc("tools/list")["tools"], reply["result"]["tools"])
                else:
                    send(command(op, **args))
                    reply = json.loads(process.stdout.readline())
                    if not reply["ok"]:
                        status = 2
                return reply

            yield call
            process.stdin.close()
            self.assertEqual(process.wait(timeout=10), status)

    def audio(self, name):
        with wave.open(str(self.root / name), "rb") as wav:
            self.assertEqual((wav.getnchannels(), wav.getsampwidth()), (2, 2))
            return list(struct.iter_unpack("<hh", wav.readframes(wav.getnframes())))

    def test_registry_and_atomic_edits(self):
        cap, desc = self.call(command("capabilities"), command("describe_parameters"))
        self.assertEqual(cap["result"]["preset_schema"], 2)
        entries = desc["result"]
        by_id = {p["id"]: p for p in entries}
        self.assertEqual(len(by_id), len(entries))
        self.assertEqual(by_id[LEVEL]["unit"], "dB")
        for entry in entries:
            self.assertTrue({"default", "type", "choices", "automatable", "unit", "minimum", "maximum"} <= entry.keys())
        choice = next(p for p in entries if p["type"] == "choice")
        switch = next(p for p in entries if p["type"] == "bool")
        self.assertIn(choice["value"], choice["choices"])
        values = {choice["id"]: choice["choices"][-1], switch["id"]: not switch["value"]}
        applied, = self.call(batch(-12.003, **values))
        self.assertAlmostEqual(applied["result"].pop(LEVEL), -12, places=3)
        self.assertEqual(applied["result"], values)
        bad = [batch(-6, z_unknown=1), batch(False), batch(12.01), batch("-9"),
               batch(-3, **{choice["id"]: 0}), batch(-4, **{choice["id"]: "bogus"}),
               batch(-6, **{switch["id"]: 1}), command("apply_batch", values={}),
               command("init", version=2), command("init", extra=True), command("launch"),
               '{"version":1,"op":"init","op":"init"}', '{"version":1,"op":"init"} trailing',
               '{"version":1,"op":"init","x":1e999}', "[" * 10000]
        first, *errors, last = self.call(batch(-12), *bad, command("read", id=LEVEL), code=2)
        self.assertTrue(all(not r["ok"] for r in errors))
        self.assertEqual(first, last)

    def test_registry_endpoints_round_trip_through_batch(self):
        desc, = self.call(command("describe_parameters"))
        for bound in ("minimum", "maximum"):
            values = {p["id"]: p[bound] for p in desc["result"] if p["type"] == "float" and p["preset"]}
            applied, captured = self.call(command("apply_batch", values=values), command("capture_preset"))
            params = captured["result"]["preset"]["parameters"]
            restored, = self.call(command("apply_batch", values={key: params[key] for key in values}))
            self.assertEqual(restored, applied)
        self.call(command("apply_batch", values={"fx.phaser_feedback": 0.95, "fx.chorus_depth_ms": 0.1}))
        bad = [batch(1e100), batch(-1e100), command("apply_batch", values={"fx.phaser_feedback": 0.951})]
        self.assertFalse(any(r["ok"] for r in self.call(*bad, code=2)))

    def test_parameter_groups_without_files(self):
        for protocol in TRANSPORTS:
            with self.subTest(protocol=protocol), self.session(protocol) as call:
                tools = call("capabilities")["result"]["tools"]
                schema = next(t["inputSchema"] for t in tools if t["name"] == "describe_parameters")
                groups = schema["properties"]["group"]["enum"]
                self.assertNotIn("group", schema["required"])
                self.assertIn("engine", groups)
                for enabled in (False, True):
                    if enabled:
                        self.assertTrue(call("apply_batch", values={MODE: True, LEVEL: -9})["ok"])
                    modes = call("describe_parameters", group="engine")["result"]
                    full = call("describe_parameters")["result"]
                    self.assertCountEqual(groups, {p["group"] for p in full})
                    self.assertEqual(modes, [p for p in full if p["group"] == "engine"])
                    self.assertEqual(len(modes), 9)
                    self.assertTrue(all(p["type"] == "bool" for p in modes))
                    self.assertIs(next(p["value"] for p in modes if p["id"] == MODE), enabled)
                for group in ("ENGINE", "", "eng"):
                    error = call("describe_parameters", group=group)["error"]
                    self.assertEqual((error["code"], error["field"]), ("unknown_group", "group"))
                self.assertEqual(call("describe_parameters")["result"], full)

    def test_restore_capture_without_files(self):
        for protocol in TRANSPORTS:
            with self.subTest(protocol=protocol), self.session(protocol) as call:
                tools = call("capabilities")["result"]["tools"]
                self.assertIn("restore_preset", [tool["name"] for tool in tools])
                self.assertTrue(call("apply_batch", values={LEVEL: -12, MODE: False})["ok"])
                before = call("describe_parameters")["result"]
                document = call("capture_preset")["result"]
                self.assertNotIn(MODE, document["preset"]["parameters"])

                self.assertTrue(call("apply_batch", values={LEVEL: -6, MODE: True})["ok"])
                changed = call("describe_parameters")["result"]
                self.assertNotEqual(before, changed)
                bad = {**document, "preset": {**document["preset"], "schema_version": 42}}
                rejected = call("restore_preset", document=bad)
                self.assertEqual(rejected["error"]["code"], "preset")
                self.assertEqual(call("describe_parameters")["result"], changed)

                self.assertTrue(call("restore_preset", document=document)["ok"])
                self.assertEqual(call("describe_parameters")["result"], before)
                self.assertEqual(call("capture_preset")["result"], document)
                self.assertEqual(list(self.root.iterdir()), [])

    def test_engine_preset_interchange(self):
        desc, = self.call(command("describe_parameters"))
        modes = {p["id"] for p in desc["result"] if p["group"] == "engine"}
        self.assertIn("engine.tracking_filter", modes)

        def toggle(value):
            return command("apply_batch", values=dict.fromkeys(modes, value))

        capture = command("capture_preset")
        enabled = "Enabled.SynthiaPreset"
        portable = "Portable.SynthiaPreset"
        _, _, _, off, _ = self.call(
            toggle(True), command("save_preset", path=enabled), toggle(False), capture,
            command("save_preset", path=portable))
        active = json.loads((self.root / enabled).read_text())["preset"]["parameters"]
        self.assertEqual({k: active[k] for k in modes}, dict.fromkeys(modes, True))
        self.assertEqual(off["result"], json.loads((self.root / portable).read_text()))
        self.assertTrue(modes.isdisjoint(off["result"]["preset"]["parameters"]))

        # A missing switch resets to its default even over an enabled session.
        _, on, _, cleared = self.call(command("load_preset", path=enabled), capture,
                                      command("load_preset", path=portable), capture)
        self.assertEqual(on["result"]["preset"]["parameters"], active)
        self.assertEqual(cleared, off)
        _, _, mixed = self.call(toggle(True), command("apply_batch", values={"engine.tracking_filter": False}), capture)
        partial = mixed["result"]["preset"]["parameters"]
        self.assertNotIn("engine.tracking_filter", partial)
        self.assertTrue(all(partial[k] for k in modes - {"engine.tracking_filter"}))

        # Unknown IDs are errors even when false. A failed load must be atomic.
        invalid = off["result"]
        invalid["preset"]["parameters"]["engine.unknown_option"] = False
        (self.root / "Invalid.SynthiaPreset").write_text(json.dumps(invalid))
        _, before, error, after = self.call(
            toggle(True), capture, command("load_preset", path="Invalid.SynthiaPreset"), capture, code=2)
        self.assertIn("unknown parameter id", error["error"]["message"])
        self.assertEqual(before, after)

    @unittest.skipUnless(os.environ.get("SYNTHIA_LEGACY_RENDERER"), "supply the 3710eba renderer for interchange")
    def test_previous_renderer_round_trip(self):
        legacy = Path(os.environ["SYNTHIA_LEGACY_RENDERER"]).resolve()
        source, saved = "Old.SynthiaPreset", "New.SynthiaPreset"
        _, _, original = self.call(batch(-13), command("save_preset", path=source),
                                    command("capture_preset"), renderer=legacy)
        original_values = original["result"]["preset"]["parameters"]
        self.assertEqual(len(original_values), 742)
        self.call(command("apply_batch", values={"engine.tracking_filter": True}),
                  command("load_preset", path=source), command("save_preset", path=saved),
                  render("new.wav"))
        _, restored, _ = self.call(command("load_preset", path=saved), command("capture_preset"),
                                   render("old.wav"), renderer=legacy)
        self.assertEqual(restored["result"]["preset"]["parameters"], original_values)
        self.assertEqual(self.audio("new.wav"), self.audio("old.wav"))

    def test_oversize_recapture_preserves_destination(self):
        path = "Keep.SynthiaPreset"
        target = self.root / path
        captured, = self.call(command("capture_preset"))
        document = captured["result"]
        # Capture repeats the display name in the envelope and generated ID.
        document["preset"]["display_name"] = "P" * 370000
        original = json.dumps(document).encode()
        self.assertLess(len(original), 1048576)
        target.write_bytes(original)
        loaded, saved, captured, reset = self.call(
            command("load_preset", path=path), command("save_preset", path=path, overwrite=True),
            command("capture_preset"), command("init"), options=["--allow-overwrite"], code=2)
        self.assertTrue(loaded["ok"] and reset["ok"])
        for result in (saved, captured):
            self.assertEqual(result["error"]["code"], "limit")
        self.assertEqual(target.read_bytes(), original)

    def test_recall_and_validate(self):
        path = "State.SynthiaPreset"
        capture = command("capture_preset")
        load = command("load_preset", path=path)
        _, before, _, _, _, init, _, after = self.call(
            batch(-13), capture, command("save_preset", path=path), command("init"),
            command("validate_preset", path=path), capture, load, capture)
        self.assertEqual(before["result"], json.loads((self.root / path).read_text()))
        self.assertEqual(before, after)
        self.assertNotEqual(init, after)
        for mutate in (lambda doc: doc.update(version=2),
                       lambda doc: doc["preset"].update(schema_version=42),
                       lambda doc: doc["preset"]["parameters"].update({LEVEL: "bad"})):
            data = json.loads(json.dumps(before["result"]))
            mutate(data)
            (self.root / path).write_text(json.dumps(data))
            _, rejected, current = self.call(batch(-13), load, capture, code=2)
            self.assertFalse(rejected["ok"])
            self.assertEqual(current, before)
        seed = command("randomize", seed=42)
        _, first, _, second = self.call(seed, capture, seed, capture)
        self.assertEqual(first, second)
        self.assertNotEqual(first, init)

    def test_audio(self):
        full, _, applied, read, quiet, repeat, split = self.call(
            render("full.wav"), *REQUESTS, render("again.wav"),
            render("split.wav", block_size=61))
        self.assertEqual(applied, read)
        self.assertTrue(math.isfinite(full["result"]["peak"]))
        self.assertGreater(full["result"]["rms"], 0)
        self.assertAlmostEqual(quiet["result"]["rms"] / full["result"]["rms"], 10 ** (-12 / 20), places=4)
        self.assertEqual(repeat["result"]["active_voices"], 0)
        self.assertEqual(split["result"]["frames"], 32192)
        samples = self.audio("full.wav")
        self.assertEqual(len(samples), 32192)
        self.assertTrue(all(s == (0, 0) for s in samples[:317]))
        self.assertTrue(all(any(s[c] for s in samples[317:4000]) for c in (0, 1)))
        self.assertTrue(all(s == (0, 0) for s in samples[-1000:]))
        self.assertEqual(self.audio(NOTE["path"]), self.audio("again.wav"))
        self.assertEqual(self.audio(NOTE["path"]), self.audio("split.wav"))

    def test_control_render_comparison(self):
        # Synthetic metadata exercises both policies without claiming a second machine.
        result = self.call(*REQUESTS)[-1]["result"]
        report = dict(schema_version=1, suite=FIXTURE.stem, requests=REQUESTS, render=result,
                      revision="test", os="test-a", os_version="1", arch="arm64",
                      configuration="Debug", compiler="test", cmake="test", juce="test", nlohmann_json="test")
        (self.root / "run.json").write_text(json.dumps(report))
        other = self.root / "other"
        other.mkdir()
        wav = bytearray((self.root / NOTE["path"]).read_bytes())

        def compare(code, message):
            (other / "run.json").write_text(json.dumps(report))
            (other / NOTE["path"]).write_bytes(wav)
            proc = subprocess.run([sys.executable, Path(__file__).with_name("control_render.py"),
                                   "compare", self.root, other], text=True, capture_output=True, timeout=10)
            self.assertEqual(proc.returncode, code, proc.stderr)
            self.assertIn(message, proc.stdout + proc.stderr)
            return proc.stdout

        compare(0, "maximum delta 0")
        struct.pack_into("<h", wav, 44 + 4 * 10 + 2, -1)
        compare(1, "frame 10, channel 1")
        report["os"] = "test-b"
        compare(0, "maximum delta 1")
        struct.pack_into("<h", wav, 44 + 4 * 10 + 2, -2)
        struct.pack_into("<h", wav, 44 + 4 * 11, 5)
        self.assertIn("maximum delta 5", compare(1, "frame 10, channel 1"))
        report["requests"] = [dict(REQUESTS[0], version=True), *REQUESTS[1:]]
        compare(1, "expected fixture")
        report["requests"] = REQUESTS
        rms = result["rms"]
        for invalid in (True, float("nan")):
            result["rms"] = invalid
            compare(1, "invalid rms")
        result["rms"] = rms
        wav[34] = 8
        compare(1, "stereo PCM16")
        wav[34] = 16
        wav[44:] = bytes(len(wav) - 44)
        compare(1, "silent channel")
        wav.pop()
        compare(1, "stereo PCM16")

    def test_sustain_and_panic(self):
        held = [ON, {"type": "sustain", "down": True, "sample": 4000}, OFF]
        mod = [{"type": "pitch", "value": 0.75, "sample": 320},
               {"type": "modulation", "value": 0.5, "sample": 370}]
        a, b, c = self.call(render("held.wav", events=held), render("panic.wav", events=held + [PANIC]),
                            render("pitch.wav", events=[ON, *mod, OFF], sample_rate=44100))
        self.assertGreater(a["result"]["active_voices"], 0)
        self.assertEqual(b["result"]["active_voices"], 0)
        held_audio, panic_audio = self.audio("held.wav"), self.audio("panic.wav")
        self.assertEqual(held_audio[:7219], panic_audio[:7219])
        self.assertTrue(any(s != (0, 0) for s in held_audio[7219:]))
        self.assertTrue(all(s == (0, 0) for s in panic_audio[7219:]))
        self.assertEqual(c["result"]["sample_rate"], 44100)

    def test_same_sample_panic_order(self):
        stop = {**PANIC, "sample": ON["sample"]}
        self.call(render("stop.wav", events=[ON, stop]), render("start.wav", events=[stop, ON]),
                  render("note.wav", events=[ON]))
        self.assertTrue(all(s == (0, 0) for s in self.audio("stop.wav")))
        self.assertEqual(self.audio("start.wav"), self.audio("note.wav"))
        self.assertTrue(any(s != (0, 0) for s in self.audio("start.wav")))

    def test_event_and_resource_limits(self):
        invalid = [render("x.wav", events=events) for events in (
            [OFF, ON], [ON, {**OFF, "sample": 8192}], [{**ON, "velocity": 0}],
            [{**ON, "note": 128}], [{**ON, "sample": 1.25}], [ON] * 4097,
            [{"type": "pitch", "value": 2, "sample": 0}], [{"type": "unknown", "sample": 0}])]
        invalid += [render("x.wav", **args) for args in (
            {"frames": 2880000}, {"tail": -1}, {"sample_rate": 1}, {"block_size": 8193},
            {"frames": 2 ** 64 - 1}, {"overwrite": 1})]
        self.assertFalse(any(r["ok"] for r in self.call(*invalid, code=2)))
        self.call(" " * 1048577, code=2)
        self.assertEqual(list(self.root.iterdir()), [])

    def test_file_boundary(self):
        target = self.root / "keep.wav"
        target.write_bytes(b"keep")
        (self.root / "link.wav").symlink_to(target)
        (self.root / "link.SynthiaPreset").symlink_to(target)
        failed = self.call(render("keep.wav"), render("keep.wav", overwrite=True), render("../escape.wav"),
                           render(str(target)), render("link.wav"), command("load_preset", path="link.SynthiaPreset"),
                           command("save_preset", path="keep.wav"), code=3)
        self.assertFalse(any(r["ok"] for r in failed))
        self.call(render("link.wav", overwrite=True), code=3, options=["--allow-overwrite"])
        self.assertEqual(target.read_bytes(), b"keep")
        self.call(render("keep.wav", overwrite=True), options=["--allow-overwrite"])
        self.audio("keep.wav")
        self.cli = [RENDERER, "--control"]
        self.call(render("denied.wav"), code=3)
        self.assertFalse((self.root / "denied.wav").exists())

    def test_publish_race(self):
        with subprocess.Popen(self.cli, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as first, \
             subprocess.Popen(self.cli, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as second:
            for process in (first, second):
                process.stdin.write(lines([render("race.wav")]))
                process.stdin.close()
            self.assertEqual(sorted(p.wait(timeout=20) for p in (first, second)), [0, 3])
            self.assertEqual(sum(json.loads(p.stdout.readline())["ok"] for p in (first, second)), 1)
        self.audio("race.wav")
        self.assertEqual(list(self.root.iterdir()), [self.root / "race.wav"])

    def test_output_schemas(self):
        try:
            from jsonschema import Draft202012Validator
        except ImportError:
            self.skipTest("install jsonschema>=4 for response schema validation")

        expected = None
        for protocol in TRANSPORTS:
            folder = self.root / (protocol or "cli")
            folder.mkdir()
            with self.subTest(protocol=protocol), self.session(protocol, root=folder) as call:
                cap = call("capabilities")
                schemas = {t["name"]: t["outputSchema"] for t in cap["result"]["tools"]}
                validators = {}
                for name, schema in schemas.items():
                    self.assertEqual(schema["type"], "object")
                    Draft202012Validator.check_schema(schema)
                    validators[name] = Draft202012Validator(schema)

                edits = {LEVEL: -12, MODE: True, "layer.1.osc.1.waveform": "Pulse"}
                path = "Schema.SynthiaPreset"
                replies = {
                    "capabilities": cap,
                    "init": call("init"),
                    "apply_batch": call("apply_batch", values=edits),
                    "read": call("read", id=MODE),
                    "describe_parameters": call("describe_parameters"),
                    "capture_preset": call("capture_preset"),
                    "save_preset": call("save_preset", path=path),
                    "validate_preset": call("validate_preset", path=path),
                    "randomize": call("randomize", seed=42),
                    "load_preset": call("load_preset", path=path),
                }
                doc = replies["capture_preset"]["result"]
                replies["restore_preset"] = call("restore_preset", document=doc)
                replies["render"] = call("render", path="note.wav", frames=8192, events=[ON, OFF])
                self.assertEqual(replies.keys(), schemas.keys())
                for name, reply in replies.items():
                    self.assertTrue(reply["ok"], name)
                    validators[name].validate(reply)
                applied = replies["apply_batch"]["result"]
                self.assertEqual(applied.keys(), edits.keys())
                self.assertAlmostEqual(applied[LEVEL], edits[LEVEL], delta=1e-5)
                self.assertIs(applied[MODE], True)
                self.assertEqual(applied["layer.1.osc.1.waveform"], "Pulse")
                self.assertGreater(replies["render"]["result"]["rms"], 0)
                self.assertEqual(len(self.audio(folder / "note.wav")), 8192)
                failed = call("apply_batch", values={LEVEL: 13})
                self.assertEqual(failed["error"]["code"], "range")
                validators["apply_batch"].validate(failed)
                if expected is None:
                    expected = replies, failed
                self.assertEqual((replies, failed), expected)

                metrics = dict(replies["render"]["result"])
                del metrics["rms"]
                self.assertFalse(validators["render"].is_valid({**replies["render"], "result": metrics}))
                error = {**failed["error"], "field": 42}
                self.assertFalse(validators["apply_batch"].is_valid({**failed, "error": error}))

    def test_mcp_uses_cli_contract(self):
        def rpc(i, method, **params):
            return {"jsonrpc": "2.0", "id": i, "method": method, "params": params}

        edits = [command("capabilities"), *REQUESTS, batch(-6, z_unknown=1), command("read", id=LEVEL),
                 command("capture_preset")]
        cli = self.call(*edits, code=2)
        note = self.root / NOTE["path"]
        expected = note.read_bytes()
        note.unlink()
        messages = [
            "bad-json",
            rpc(0, "tools/list"),
            rpc(1, "initialize", protocolVersion="2025-11-25", capabilities={},
                clientInfo={"name": "control-test", "version": "1"}),
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            rpc(2, "ping"),
            rpc(3, "tools/list"),
            rpc(4, "tools/call", name="unknown"),
            {"jsonrpc": "2.0", "method": "tools/call",
             "params": {"name": "render", "arguments": render("ignored.wav")}},
        ]
        for i, edit in enumerate(edits, 5):
            args = edit.copy()
            messages.append(rpc(str(i), "tools/call", name=args.pop("op"), arguments=args))
        proc = subprocess.run([RENDERER, "--mcp", "--root", self.root], text=True,
                              input=lines(messages), capture_output=True, cwd=self.root, timeout=30)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        bad, early, init, ping, listing, unknown, *calls = map(json.loads, proc.stdout.splitlines())
        self.assertEqual(bad["error"]["code"], -32700)
        self.assertIn("error", early)
        self.assertEqual(init["result"]["protocolVersion"], "2025-11-25")
        self.assertEqual(ping["result"], {})
        self.assertEqual(listing["result"]["tools"], cli[0]["result"]["tools"])
        for tool in listing["result"]["tools"]:
            self.assertEqual(tool["outputSchema"]["type"], "object")
        self.assertEqual(unknown["error"]["code"], -32602)
        self.assertEqual(len(calls), len(cli))
        for i, (expected_reply, rpc_reply) in enumerate(zip(cli, calls), 5):
            self.assertEqual(rpc_reply["id"], str(i))
            self.assertEqual(rpc_reply["result"]["structuredContent"], expected_reply)
            self.assertEqual(rpc_reply["result"]["isError"], not expected_reply["ok"])
            self.assertEqual(json.loads(rpc_reply["result"]["content"][0]["text"]), expected_reply)
        self.assertFalse((self.root / "ignored.wav").exists())
        self.assertEqual(note.read_bytes(), expected)

    def test_interrupt(self):
        target = self.root / "old.wav"
        target.write_bytes(b"keep")
        with subprocess.Popen([*self.cli, "--allow-overwrite"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              text=True, cwd=self.root) as process:
            try:
                process.stdin.write(lines([command("init"), render("old.wav", frames=2880000, tail=0,
                                    events=[ON], block_size=1, overwrite=True)]))
                process.stdin.flush()
                self.assertTrue(json.loads(process.stdout.readline())["ok"])
                time.sleep(0.05)
                process.send_signal(signal.SIGINT)
                self.assertEqual(process.wait(timeout=10), 130)
                self.assertEqual(json.loads(process.stdout.readline())["error"]["code"], "interrupted")
            finally:
                if process.poll() is None:
                    process.kill()
        self.assertEqual(target.read_bytes(), b"keep")
        self.assertEqual(list(self.root.iterdir()), [target])


if __name__ == "__main__":
    unittest.main()
