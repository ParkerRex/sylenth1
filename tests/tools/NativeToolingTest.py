"""Check local tooling in disposable directories, without installing any plug-ins."""
import argparse
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPTS = ROOT / "scripts"
sys.path.insert(0, str(SCRIPTS))
from release_support import renderer_executable


class NativeToolingTest(unittest.TestCase):
    def test_uninstall_arguments(self):
        for args, status, message in [
            (["--help"], 0, "usage"), (["-h"], 0, "usage"),
            (["--dryrun"], 2, "usage"), (["--dry-run", "extra"], 2, "usage"),
            (["--help", "extra"], 2, "usage"), (["--dry-run"], 0, "would remove"),
            ([], 0, "removed"),
        ]:
            with self.subTest(args=args), tempfile.TemporaryDirectory() as home:
                plugins = Path(home) / "Library/Audio/Plug-Ins"
                bundles = [plugins / folder / (name + suffix)
                           for folder, suffix in (("Components", ".component"), ("VST3", ".vst3"))
                           for name in ("Synthia", "Synth")]
                for bundle in bundles:
                    bundle.mkdir(parents=True)
                result = subprocess.run([SCRIPTS / "uninstall-local-plugins.sh", *args],
                                        env=dict(os.environ, HOME=home), text=True, capture_output=True)
                for bundle in bundles:
                    self.assertEqual(bundle.exists(), bool(args), bundle)
                self.assertEqual(result.returncode, status, result.stderr)
                self.assertIn(message, result.stdout + result.stderr)

    def test_renderer_configuration(self):
        with tempfile.TemporaryDirectory() as temp:
            build = Path(temp)
            cache = build / "CMakeCache.txt"
            root = build / "SynthiaRender"
            release = build / "Release/SynthiaRender"
            release.parent.mkdir()
            for path in (root, release):
                path.touch(mode=0o755)
            cache.write_text("CMAKE_CONFIGURATION_TYPES:STRING=Debug;Release\n")
            self.assertEqual(renderer_executable(build, "Release"), release)
            with self.assertRaises(RuntimeError):
                renderer_executable(build, "Debug")
            cache.write_text("CMAKE_BUILD_TYPE:STRING=Release\n")
            self.assertEqual(renderer_executable(build, "Release"), root)
            with self.assertRaises(RuntimeError):
                renderer_executable(build, "Debug")
            root.unlink()
            with self.assertRaises(RuntimeError):
                renderer_executable(build, "Release")


class RenderArtifactTest(unittest.TestCase):
    renderer = None

    def test_core_outputs(self):
        if self.renderer is None:
            self.skipTest("supply --renderer to exercise native report and WAV writes")
        command = [self.renderer, "--suite", "core", "--output-dir"]
        for name, item in (("smoke.json", "smoke"), ("artifacts/pluck-core-01-dry.wav", "pluck-core-01-dry")):
            with self.subTest(blocked=name), tempfile.TemporaryDirectory() as temp:
                output = Path(temp)
                (output / name).mkdir(parents=True)
                result = subprocess.run([*command, output], cwd=ROOT, capture_output=True, text=True)
                self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
                self.assertIn(name, result.stderr)
                summary = json.loads((output / "summary.json").read_text())
                self.assertFalse(summary["passed"])
                self.assertEqual([r["name"] for r in summary["reports"] if not r["passed"]], [item])
        with tempfile.TemporaryDirectory() as temp:
            output = Path(temp)
            subprocess.run([*command, output], cwd=ROOT, check=True)
            self.assertTrue(json.loads((output / "summary.json").read_text())["passed"])
            self.assertTrue(json.loads((output / "smoke.json").read_text())["passed"])
            self.assertGreater((output / "artifacts/pluck-core-01-dry.wav").stat().st_size, 44)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--renderer", type=Path)
    args = parser.parse_args()
    if args.renderer:
        RenderArtifactTest.renderer = args.renderer.resolve()
    unittest.main(argv=[sys.argv[0]], verbosity=2)
