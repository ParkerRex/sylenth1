#!/usr/bin/env python3
"""Exercise native release rejection paths in disposable fixtures, never installed plugins."""
from __future__ import annotations

import importlib.util
import plistlib
import shutil
import tempfile
from pathlib import Path
from collections.abc import Callable

from release_support import ROOT, BUNDLES, artifact_directory, check_bundles, project_version, run


def expect_failure(label: str, operation: Callable[[], object]) -> None:
    try:
        operation()
    except (OSError, ValueError, RuntimeError):
        print(f"PASS: rejects {label}")
        return
    raise RuntimeError(f"accepted invalid fixture: {label}")


def main() -> None:
    spec = importlib.util.spec_from_file_location("release_builder", ROOT / "scripts/build-release-bundles.py")
    builder = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(builder)
    with tempfile.TemporaryDirectory(prefix="synthia-release-test-") as temporary:
        directory = Path(temporary)
        source = directory / "minimal.c"
        source.write_text("int main(void) { return 0; }\n")
        executable = directory / "universal"
        run("xcrun", "clang", "-arch", "arm64", "-arch", "x86_64", "-mmacosx-version-min=11.0", source, "-o", executable)
        artifacts = directory / "SynthiaPlugin_artefacts/Release"
        version = project_version()
        for fmt, name in BUNDLES.items():
            bundle = artifacts / fmt / name
            (bundle / "Contents/MacOS").mkdir(parents=True)
            shutil.copy2(executable, bundle / "Contents/MacOS/Synthia")
            factory = bundle / "Contents/Resources/factory"
            factory.parent.mkdir(parents=True)
            shutil.copytree(ROOT / "presets/factory", factory)
            metadata = {"CFBundleIdentifier": "com.parkerx.synthia", "CFBundleName": "Synthia",
                        "CFBundleExecutable": "Synthia", "CFBundleShortVersionString": version,
                        "CFBundleVersion": version, "CFBundlePackageType": "APPL" if fmt == "Standalone" else "BNDL"}
            if fmt == "AU":
                major, minor, patch = map(int, version.split("."))
                metadata["AudioComponents"] = [{"manufacturer": "PkRx", "subtype": "SynA", "type": "aumu",
                                                "version": (major << 16) | (minor << 8) | patch}]
            (bundle / "Contents/Info.plist").write_bytes(plistlib.dumps(metadata))
            run("codesign", "--force", "--sign", "-", "--timestamp=none", bundle)
        check_bundles(artifacts)
        print("PASS: universal ad-hoc signed native fixtures, metadata and all factory bytes")
        installer = ROOT / "scripts/install-local-plugins.sh"
        for fmt, name in BUNDLES.items():
            run("codesign", "--remove-signature", artifacts / fmt / name)
        preview = run(installer, directory, "Release", "--dry-run")
        if "install preflight passed" not in preview or "ad-hoc sign installed copies" not in preview:
            raise RuntimeError("unsigned developer install preflight did not reach the dry-run boundary")
        print("PASS: unsigned raw build bundles pass developer install preflight without installation")
        expect_failure("skip-signing with unsigned source plugins", lambda: run(
            "env", "SYNTHIA_SKIP_ADHOC_SIGN=1", installer, directory, "Release", "--dry-run"))
        for fmt in ("AU", "VST3"):
            run("codesign", "--force", "--sign", "-", artifacts / fmt / BUNDLES[fmt])
        preview = run("env", "SYNTHIA_SKIP_ADHOC_SIGN=1", installer, directory, "Release", "--dry-run")
        if "preserve verified source signatures" not in preview:
            raise RuntimeError("signed source plugin preservation preflight failed")
        print("PASS: skip-signing verifies AU/VST3 while allowing an unsigned unused standalone")
        damaged = artifacts / "AU/Synthia.component/Contents/Resources/install-preflight-test.txt"
        damaged.write_text("invalid signature fixture")
        expect_failure("skip-signing with damaged source signature", lambda: run(
            "env", "SYNTHIA_SKIP_ADHOC_SIGN=1", installer, directory, "Release", "--dry-run"))
        damaged.unlink()
        for fmt, name in BUNDLES.items():
            run("codesign", "--force", "--sign", "-", artifacts / fmt / name)
        standalone = artifacts / "Standalone/Synthia.app"
        plist = standalone / "Contents/Info.plist"
        original = plist.read_bytes()
        changed = plistlib.loads(original)
        changed["CFBundleIdentifier"] = "com.invalid.instrument"
        plist.write_bytes(plistlib.dumps(changed))
        expect_failure("wrong product identity", lambda: check_bundles(artifacts))
        plist.write_bytes(original)
        run("codesign", "--force", "--sign", "-", standalone)
        preset = next((standalone / "Contents/Resources/factory").rglob("*.SynthiaPreset"))
        original_preset = preset.read_bytes()
        preset.write_bytes(original_preset + b"\n")
        expect_failure("modified factory preset", lambda: check_bundles(artifacts))
        preset.write_bytes(original_preset)
        # A non-preset resource invalidates the code signature without changing factory expectations.
        resource = standalone / "Contents/Resources/release-test.txt"
        resource.write_text("fixture")
        expect_failure("invalid sealed signature", lambda: check_bundles(artifacts))
        resource.unlink()
        main_binary = standalone / "Contents/MacOS/Synthia"
        run("xcrun", "clang", "-arch", "arm64", "-mmacosx-version-min=11.0", source, "-o", main_binary)
        expect_failure("missing Intel slice", lambda: check_bundles(artifacts, "unsigned"))
        run("xcrun", "clang", "-arch", "arm64", "-arch", "x86_64", "-mmacosx-version-min=12.0", source, "-o", main_binary)
        expect_failure("raised minimum macOS", lambda: check_bundles(artifacts, "unsigned"))
        expect_failure("fallback to a stale configuration", lambda: artifact_directory(directory, "RelWithDebInfo"))
        shutil.copy2(executable, main_binary)
        run("codesign", "--force", "--sign", "-", standalone)
        expect_failure("ad-hoc signature presented as distribution", lambda: check_bundles(artifacts, "distribution", "ABCDEFGHIJ"))
        import argparse
        options = argparse.Namespace(jobs=1, build_dir=directory, juce_path=None, signing_mode="distribution",
                                     config="Release", package=True, install_local=False, identity=None,
                                     team_id=None, notary_profile=None)
        expect_failure("missing distribution credentials", lambda: builder.preflight(options))
        options.signing_mode = "developer"
        juce_checkout = directory / "juce"
        header = juce_checkout / "modules/juce_core/system/juce_StandardHeader.h"
        header.parent.mkdir(parents=True)
        options.juce_path = juce_checkout
        header.write_text("#define JUCE_MAJOR_VERSION 8\n#define JUCE_MINOR_VERSION 0\n#define JUCE_BUILDNUMBER 13\n")
        expect_failure("outdated JUCE checkout", lambda: builder.preflight(options))
        header.write_text("#define JUCE_MAJOR_VERSION 8\n#define JUCE_MINOR_VERSION 0\n#define JUCE_BUILDNUMBER 18\n")
        builder.preflight(options)
        print("PASS: JUCE 8.0.18 version macros accepted for the pinned security tag")
        options.juce_path = None
        (directory / "CMakeCache.txt").write_text("FETCHCONTENT_SOURCE_DIR_JUCE:PATH=/old/checkout\n")
        expect_failure("cached FetchContent JUCE source override", lambda: builder.preflight(options))
        disconnected_build = directory / "disconnected-cmake"
        stale_source = disconnected_build / "_deps/juce-src"
        stale_source.mkdir(parents=True)
        (stale_source / "CMakeLists.txt").write_text("message(FATAL_ERROR \"stale JUCE source was evaluated\")\n")
        (disconnected_build / "CMakeCache.txt").write_text("FETCHCONTENT_FULLY_DISCONNECTED:BOOL=ON\n")
        options.build_dir = disconnected_build
        expect_failure("fully disconnected stale populated JUCE cache", lambda: builder.preflight(options))
        options.build_dir = directory
        try:
            run("cmake", "-S", ROOT, "-B", disconnected_build, "-DFETCHCONTENT_FULLY_DISCONNECTED=ON")
        except RuntimeError as error:
            if "FETCHCONTENT_FULLY_DISCONNECTED can retain stale JUCE sources" not in str(error):
                raise
            print("PASS: fully disconnected populated cache rejected before evaluation")
        else:
            raise RuntimeError("accepted fully disconnected populated cache")
        # Configure must stop before even attempting to fetch the retired dependency.
        stale_build = directory / "stale-cmake"
        try:
            run("cmake", "-S", ROOT, "-B", stale_build, "-DSYNTHIA_JUCE_GIT_TAG=8.0.13")
        except RuntimeError as error:
            if "Cached JUCE 8.0.13 is retired" not in str(error):
                raise
            print("PASS: retired CMake pin rejected with reset instructions")
        else:
            raise RuntimeError("accepted retired CMake pin")
        (directory / "CMakeCache.txt").write_text("CMAKE_HOME_DIRECTORY:INTERNAL=/unrelated/checkout\n")
        expect_failure("foreign-checkout CMake cache", lambda: builder.preflight(options))
    print("Release tooling fixtures passed; no installed plugin or credential was accessed.")


if __name__ == "__main__":
    main()
