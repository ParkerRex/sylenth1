"""Integration check for the optional, offline factory-level export."""

import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]


class FactoryLevelsTest(unittest.TestCase):
    def test_export(self):
        source = ROOT / "presets" / "factory"
        original = {p: p.read_bytes() for p in source.rglob("*.SynthiaPreset")}
        cmd = [sys.executable, ROOT / "scripts" / "balance-factory-levels.py", "--renderer", RENDERER]
        with tempfile.TemporaryDirectory() as directory:
            copies = Path(directory) / "copies"
            preview = subprocess.run(cmd, cwd=directory, text=True, capture_output=True, check=True)
            self.assertEqual(list(Path(directory).iterdir()), [])
            cmd.extend(["--output", copies])
            result = subprocess.run(cmd, cwd=directory, text=True, capture_output=True, check=True)
            self.assertEqual(preview.stdout, result.stdout)
            loaded = [json.loads(p.read_bytes()) for p in sorted(copies.glob("*.SynthiaPreset"))]
            expected = [json.loads(original[p]) for p in sorted(original)]
            expected = [item for item in expected if item["preset"]["display_name"] != "Init"]
            self.assertEqual(len(loaded), len(expected))
            for data, copy in zip(expected, loaded):
                self.assertEqual(copy["preset"]["id"], data["preset"]["id"] + "-balanced")
                old = data["preset"]["parameters"].pop("master.level_db")
                new = copy["preset"]["parameters"].pop("master.level_db")
                self.assertLessEqual(new - old, 6.0001)
                self.assertEqual(copy["preset"]["parameters"], data["preset"]["parameters"])
            existing = {p: p.read_bytes() for p in copies.iterdir()}
            self.assertNotEqual(subprocess.run(cmd, cwd=directory, capture_output=True).returncode, 0)
            self.assertEqual(existing, {p: p.read_bytes() for p in copies.iterdir()})
        self.assertEqual(original, {p: p.read_bytes() for p in source.rglob("*.SynthiaPreset")})


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--renderer", type=Path, required=True)
    RENDERER = parser.parse_args().renderer.resolve()
    unittest.main(argv=[sys.argv[0]])
