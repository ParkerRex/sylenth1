"""Capture and compare the guide's single synthetic note with SynthiaRender."""

import argparse
import json
import math
from pathlib import Path
import platform
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
FIXTURE = ROOT / "fixtures/control/init-note-v1.jsonl"
REQUESTS = [json.loads(line) for line in FIXTURE.read_text().splitlines()]
NOTE = REQUESTS[-1]
FRAMES = NOTE["frames"] + NOTE["tail"]


def read_samples(directory):
    # Control v1 always emits a canonical 44-byte header. Check the actual
    # bit depth and both declared lengths, including partial or extra frames.
    rate = NOTE["sample_rate"]
    size = FRAMES * 4
    header = struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + size, b"WAVE", b"fmt ", 16,
                         1, 2, rate, rate * 4, 4, 16, b"data", size)
    wav = (directory / NOTE["path"]).read_bytes()
    if len(wav) != len(header) + size or not wav.startswith(header):
        raise ValueError(f"{directory}: expected {FRAMES} stereo PCM16 frames at {rate} Hz")
    samples = struct.unpack_from(f"<{2 * FRAMES}h", wav, len(header))
    for channel in (0, 1):
        if not any(samples[channel::2]):
            raise ValueError(f"{directory}: silent channel {channel}")
    return samples


def validate(directory, report):
    if (type(report["schema_version"]) is not int or report["schema_version"] != 1
            or report["suite"] != FIXTURE.stem
            or json.dumps(report["requests"], sort_keys=True) != json.dumps(REQUESTS, sort_keys=True)):
        raise ValueError(f"{directory}: expected fixture {FIXTURE.stem}")
    for key in ("revision", "os", "os_version", "arch", "configuration", "compiler", "cmake", "juce", "nlohmann_json"):
        if not isinstance(report[key], str) or not report[key].strip():
            raise ValueError(f"{directory}: missing {key}")
    result = report["render"]
    expected = dict(path=NOTE["path"], sample_rate=NOTE["sample_rate"], block_size=NOTE["block_size"],
                    frames=FRAMES, channels=2, active_voices=0)
    for key, value in expected.items():
        if type(result[key]) is not type(value) or result[key] != value:
            raise ValueError(f"{directory}: expected {key}={value}, got {result[key]}")
    for key in ("peak", "rms"):
        if type(result[key]) not in (int, float) or not math.isfinite(result[key]) or result[key] <= 0:
            raise ValueError(f"{directory}: invalid {key}")
    return read_samples(directory)


def capture(build_dir, directory):
    build_dir = build_dir.resolve()
    cache = (build_dir / "CMakeCache.txt").read_text().splitlines()
    if f"CMAKE_HOME_DIRECTORY:INTERNAL={ROOT}" not in cache:
        raise ValueError("expected a build from this checkout")
    revision = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    if subprocess.check_output(["git", "status", "--porcelain", "--untracked-files=no"], cwd=ROOT):
        raise ValueError("capture requires a clean revision")
    subprocess.run(["cmake", "--build", build_dir, "--target", "SynthiaRender", "-j", "2"], check=True)
    renderer = build_dir / "SynthiaRender"
    build = json.loads((build_dir / "control-build.json").read_text())
    directory.mkdir(mode=0o700, parents=True)
    proc = subprocess.run([renderer, "--control", "--root", directory.resolve()], cwd=directory,
                          input=FIXTURE.read_text(), text=True, capture_output=True, timeout=60)
    replies = [json.loads(line) for line in proc.stdout.splitlines()]
    if proc.returncode or len(replies) != len(REQUESTS) or not all(r["ok"] for r in replies):
        raise ValueError(f"control failed: {proc.stderr} {proc.stdout}")
    init, applied, read, render = [r["result"] for r in replies]
    if init["name"] != "Init" or read != applied or not math.isclose(read["master.level_db"], -12, abs_tol=1e-4):
        raise ValueError(f"unexpected Init or gain: {init}, {applied}, {read}")
    report = dict(build, schema_version=1, suite=FIXTURE.stem, requests=REQUESTS, revision=revision,
                  os=platform.system(), os_version=platform.mac_ver()[0] or platform.release(),
                  arch=platform.machine(), render=render)
    validate(directory, report)
    (directory / "run.json").write_text(json.dumps(report, indent=2, allow_nan=False) + "\n")
    print(f"Captured {FIXTURE.stem} in {directory} at {revision}")


def compare(left, right):
    a, b = [json.loads((path / "run.json").read_text()) for path in (left, right)]
    x, y = validate(left, a), validate(right, b)
    for key in ("revision", "configuration", "juce", "nlohmann_json"):
        if a[key] != b[key]:
            raise ValueError(f"{key} mismatch: {a[key]} vs {b[key]}")
    limit = 0 if (a["os"], a["arch"]) == (b["os"], b["arch"]) else 1
    maximum = [0, 0]
    first = None
    for index, (before, after) in enumerate(zip(x, y)):
        frame, channel = divmod(index, 2)
        delta = abs(before - after)
        maximum[channel] = max(maximum[channel], delta)
        if delta > limit and first is None:
            first = f"frame {frame}, channel {channel} ({before} vs {after})"
    print(f"{FRAMES} frames, PCM16 limit {limit}, maximum delta {max(maximum)} "
          f"(left {maximum[0]}, right {maximum[1]})")
    if first:
        raise ValueError(f"first failure at {first}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    record = commands.add_parser("capture", help="write note.wav and run.json to a new directory")
    record.add_argument("build_dir", type=Path)
    record.add_argument("directory", type=Path)
    check = commands.add_parser("compare", help="check two capture directories")
    check.add_argument("left", type=Path)
    check.add_argument("right", type=Path)
    args = parser.parse_args()
    try:
        if args.command == "capture":
            capture(args.build_dir, args.directory)
        else:
            compare(args.left, args.right)
    except (OSError, ValueError, KeyError, TypeError, OverflowError, subprocess.SubprocessError) as error:
        sys.exit(f"control render: {error}")


if __name__ == "__main__":
    main()
