#!/usr/bin/env python3
"""Measure owned factory patches and optionally export separate, level-balanced copies."""

import argparse
import json
import math
from pathlib import Path
import statistics
import subprocess
import tempfile


FACTORY = Path(__file__).resolve().parents[1] / "presets" / "factory"
NOTES = (48, 60, 72)
PEAK_LIMIT_DB = -6.0
MAX_BOOST_DB = 6.0


def db(amplitude):
    if not math.isfinite(amplitude) or amplitude <= 0:
        raise ValueError("silent or nonfinite factory measurement")
    return 20 * math.log10(amplitude)


def measure(renderer, patches):
    """Use a new control session and a fresh render for every isolated note."""
    requests = []
    with tempfile.TemporaryDirectory(prefix="synthia-levels-") as folder:
        for index, patch in enumerate(patches):
            name = f"patch-{index}.SynthiaPreset"
            (Path(folder) / name).write_text(json.dumps(patch), encoding="utf-8")
            requests.append(dict(version=1, op="load_preset", path=name))
            for note in NOTES:
                requests.append(dict(
                    version=1, op="render", path=f"{index}-{note}.wav",
                    sample_rate=48000, block_size=256, frames=48000, tail=12000,
                    events=[dict(type="note_on", note=note, velocity=96, sample=0),
                            dict(type="note_off", note=note, sample=36000)]))
        run = subprocess.run([renderer, "--control", "--root", folder],
                             input="".join(json.dumps(r) + "\n" for r in requests),
                             text=True, capture_output=True, timeout=300)
        replies = [json.loads(line) for line in run.stdout.splitlines()]
        for reply in replies:
            if not reply["ok"]:
                raise ValueError(str(reply["error"]))
        if run.returncode or len(replies) != len(requests):
            raise ValueError(f"incomplete renderer response ({run.returncode})")

    stride = 1 + len(NOTES)
    for i in range(0, len(replies), stride):
        notes = [r["result"] for r in replies[i + 1:i + stride]]
        yield db(math.sqrt(statistics.mean(n["rms"] ** 2 for n in notes))), db(max(n["peak"] for n in notes))


def balance(renderer, output):
    if output is not None:
        output = output.resolve()
        if output.exists() or FACTORY in output.parents:
            raise ValueError("choose a new directory outside the shipped factory bank")
    patches = []
    for path in sorted(FACTORY.rglob("*.SynthiaPreset")):
        if path.is_symlink() or FACTORY not in path.resolve().parents:
            raise ValueError("expected a regular factory file")
        data = json.loads(path.read_text(encoding="utf-8"))
        if data["preset"]["display_name"] != "Init":
            patches.append(data)

    before = list(measure(renderer, patches))
    target = statistics.median(rms for rms, _ in before)
    for data, (rms, peak) in zip(patches, before):
        patch = data["preset"]
        params = patch["parameters"]
        delta = min(target - rms, MAX_BOOST_DB, PEAK_LIMIT_DB - peak)
        params["master.level_db"] = round(max(-48, min(12, params["master.level_db"] + delta)), 2)
        patch["id"] += "-balanced"
        patch["display_name"] += " (Balanced)"
        data["presetName"] = patch["display_name"]
        data["bank"] = "Balanced"

    # Validate every copy through the renderer before creating any user files.
    after = list(measure(renderer, patches))
    for patch, (old, _), (new, peak) in zip(patches, before, after):
        if peak > PEAK_LIMIT_DB + 0.01:
            raise ValueError(f"measured peak limit exceeded for {patch['presetName']}")
        print(f"{patch['presetName']:<36} RMS {old:6.2f} -> {new:6.2f}   peak {peak:6.2f} dBFS")
    if output is not None:
        output.mkdir()
        for index, patch in enumerate(patches, 1):
            with (output / f"Balanced-{index:02}.SynthiaPreset").open("x", encoding="utf-8") as dest:
                json.dump(patch, dest, indent=2, ensure_ascii=False)
                dest.write("\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--renderer", type=Path, required=True)
    parser.add_argument("--output", type=Path, help="new directory for copies, omit to measure only")
    args = parser.parse_args()
    try:
        balance(args.renderer.resolve(), args.output)
    except (KeyError, OSError, ValueError, subprocess.SubprocessError) as error:
        parser.error(str(error))
