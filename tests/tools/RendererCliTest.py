"""Run with python3 tests/tools/RendererCliTest.py --renderer ./build/SynthiaRender."""
import argparse
import json
import struct
import subprocess
import tempfile
import unittest
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FACTORY = ROOT / "presets/factory"
INIT = FACTORY / "Init/Init.SynthiaPreset"


def midi(path, *, overlap=True, extend=False):
    # 480 ticks/quarter at the default 120 BPM. Release C4 at exactly 500 ms.
    track = bytes.fromhex("00 90 3c 59")
    if overlap:
        track += bytes.fromhex("78 90 43 59 81 70 80 43 00 78 80 3c 00")
    else:
        track += bytes.fromhex("83 60 80 3c 00")
    if extend:
        # An unused controller advances the render horizon by one second.
        track += bytes.fromhex("87 40 b0 0b 7f")
    track += bytes.fromhex("00 ff 2f 00")
    path.write_bytes(struct.pack(">4sIHHH4sI", b"MThd", 6, 0, 1, 480, b"MTrk", len(track)) + track)
    return path


class RendererCliTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        # Keep any accidental writes to the CLI's default locations inside the test.
        for name in ("presets", "fixtures", "tests"):
            (self.folder / name).symlink_to(ROOT / name, target_is_directory=True)

    def invoke(self, *args, status=0):
        result = subprocess.run([self.renderer, *args], cwd=self.folder, text=True, capture_output=True)
        self.assertEqual(result.returncode, status, result.stdout + result.stderr)

    def preset(self, parameters):
        data = json.loads(INIT.read_text())
        data["preset"]["parameters"].update(parameters)
        path = self.folder / "test.SynthiaPreset"
        path.write_text(json.dumps(data))
        return path

    def render(self, preset, fixture, mode):
        wav = self.folder / "render.wav"
        report = self.folder / "render.json"
        self.invoke("--preset", preset, "--fixture", fixture, mode, "--output", wav, "--report", report)
        with wave.open(str(wav), "rb") as reader:
            pcm = reader.readframes(reader.getnframes())
        return json.loads(report.read_text()), pcm

    def test_delayed_release(self):
        preset = self.preset({
            "master.level_db": -10, "layer.1.amp_env.release_ms": 1000,
            "global.sync": False, "fx.delay_enabled": True, "fx.delay_mix": 1,
            "fx.delay_feedback": 0, "fx.delay_time_left_ms": 1000, "fx.delay_time_right_ms": 1000,
        })
        report, pcm = self.render(preset, midi(self.folder / "notes.mid"), "--wet")
        _, extended = self.render(preset, midi(self.folder / "long.mid", extend=True), "--wet")
        self.assertGreater(len(extended), len(pcm))
        self.assertEqual(pcm, extended[:len(pcm)])
        # Stereo PCM16. The old 1.1 s post-release cutoff lost most of the echo.
        frame = report["last_event_sample"] + int(1.2 * report["sample_rate"])
        self.assertTrue(any(pcm[frame * 4:]))
        self.assertFalse(any(pcm[-4096:]))
        self.assertFalse(any(extended[len(pcm):]))

    def test_note_motion_is_diagnostic(self):
        single = midi(self.folder / "single.mid", overlap=False)
        overlap = midi(self.folder / "overlap.mid")
        mono = self.preset({"voice.mode": "MonoLegato", "lfo.mono": True, "lfo.gate_mode": "Mono"})
        for preset, fixture, motion in ((INIT, single, False), (mono, overlap, False), (INIT, overlap, True)):
            with self.subTest(preset=preset, fixture=fixture):
                report, _ = self.render(preset, fixture, "--dry")
                self.assertTrue(report["passed"])
                self.assertEqual(report["note_local_motion_passed"], motion)
                output = self.folder / "compare.json"
                self.invoke("--offline-realtime-compare-test", "--preset", preset,
                            "--fixture", fixture, "--output", output)
                comparison = json.loads(output.read_text())
                self.assertTrue(comparison["both_finite"] and comparison["same_state_equivalent"])

    def test_explicit_options_survive_mode_order(self):
        mode = "--offline-realtime-compare-test"
        for preset, status in ((INIT, 0), (self.folder / "missing.SynthiaPreset", 1)):
            for first in (True, False):
                with self.subTest(preset=preset, mode_first=first):
                    output = self.folder / f"compare-{first}-{status}.json"
                    options = ["--preset", preset, "--output", output]
                    self.invoke(*([mode, *options] if first else [*options, mode]), status=status)
                    self.assertTrue(output.is_file(), output)
                    report = json.loads(output.read_text())
                    self.assertEqual(report["passed"], status == 0)
                    if status == 0:
                        self.assertEqual(Path(report["preset"]), preset)
        output = self.folder / "registry.json"
        self.invoke("--output", output, "--list-parameters")
        self.assertTrue(output.is_file(), output)
        self.assertTrue(json.loads(output.read_text())["passed"])

    def test_benchmark_factory_ids(self):
        presets = sorted(FACTORY.rglob("*.SynthiaPreset"))
        self.assertTrue(presets)
        for index, path in enumerate(presets):
            preset_id = json.loads(path.read_text())["preset"]["id"]
            with self.subTest(preset_id=preset_id):
                output = self.folder / f"bench-{index}.json"
                self.invoke("--bench", "--bench-preset", preset_id, "--bench-reps", "1",
                            "--bench-seconds", "0.5", "--bench-notes", "A3", "--output", output)
                self.assertTrue((ROOT / json.loads(output.read_text())["preset"]).samefile(path))

    def test_quoted_report_paths(self):
        folder = self.folder / 'Set "A" \\ Mix'
        self.invoke("--suite", "core", "--output-dir", folder)
        summary = json.loads((folder / "summary.json").read_text())
        self.assertEqual(summary["output_dir"], str(folder))
        for item in summary["reports"]:
            path = Path(item["path"])
            self.assertEqual(path.parent, folder)
            json.loads(path.read_text())
        dry = json.loads((folder / "pluck-core-01-dry.json").read_text())
        self.assertEqual(Path(dry["artifact_wav"]), folder / "artifacts/pluck-core-01-dry.wav")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--renderer", required=True, type=Path)
    args, remaining = parser.parse_known_args()
    RendererCliTest.renderer = args.renderer.resolve()
    unittest.main(argv=[__file__, *remaining], verbosity=2)
