#!/usr/bin/env python3
"""Compare viewport factories in isolated game hosts, with optional pre-migration assemblies."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
PROJECTS = ("Clear", "TwoPass2D", "Mesh3D", "Empty")
BACKENDS = ("vulkan", "d3d12")
PURPOSES = ("preview", "game")


def run(exe, results, tag, backend, test, env, quiet=False, *, frames=1, capture_frame=None):
    log = results / f"{tag}.log"
    report = results / f"{tag}.json"
    report.unlink(missing_ok=True)
    command = [exe, "--backend", backend, "--test", test, "--headless", str(frames), "--report", report]
    if capture_frame is not None:
        command.extend(["--capture", str(capture_frame)])
    if quiet:
        command.extend(["--suite", "quiet"])
    # Each headless process cleans old logs in its working directory on startup.
    with tempfile.TemporaryDirectory(prefix="host-", dir=results) as work:
        with log.open("wb") as stream:
            child = subprocess.run(command, env=env, cwd=work, timeout=120, stdout=stream, stderr=subprocess.STDOUT)
        output = log.read_text(encoding="utf-8", errors="replace")
        if test == "TestReferencedSceneMeshes":
            for image in (Path(work) / "test_output").glob("scene-*.png"):
                shutil.copyfile(image, results / image.name)
        for suffix in (".log", "_validation.log"):
            path = Path(work) / "test_output" / (test + suffix)
            if path.exists():
                output += "\n" + path.read_text(encoding="utf-8", errors="replace")
    log.write_text(output, encoding="utf-8")
    cases = json.loads(report.read_text(encoding="utf-8")) if report.exists() else []
    if child.returncode or len(cases) != 1 or cases[0]["name"] != test or cases[0]["status"] != "pass":
        raise RuntimeError(f"{log} exit={child.returncode} report={cases}")
    if re.search(r"VUID-|SYNC-HAZARD|D3D12 ERROR|Validation Error:", output):
        raise RuntimeError(f"{log} graphics API diagnostic")
    return output


def capture(args, backend, sample, purpose, legacy):
    fixtures = args.build / "render-fixtures"
    if legacy and sample == "Clear":
        assembly = fixtures / "ClearLegacy/GameScripts.dll"
    else:
        assembly = (args.legacy_fixtures if legacy else fixtures) / sample / "GameScripts.dll"
    env = dict(os.environ, CASCADED_GAME_ASSEMBLY=str(assembly.resolve(strict=True)),
               CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1", CASCADED_PIPELINE_PROBE="1",
               CASCADED_TEST_VIEWPORT_PROJECT=sample, CASCADED_TEST_VIEWPORT_PURPOSE=purpose,
               CASCADED_TEST_VIEWPORT_LEGACY=str(int(legacy)))
    tag = "-".join([backend, sample, purpose, "legacy" if legacy else "current"])
    text = run(args.exe, args.results, tag, backend, "TestViewportGraphs", env)
    frames = [dict(re.findall(r"(\w+)=(\w+)", line)) for line in text.splitlines() if "[viewport-graphs]" in line]
    if [frame["size"] for frame in frames] != ["320x240", "240x240", "320x240"]:
        raise RuntimeError(f"{tag} incomplete frames: {frames}")
    hashes = [frame["hash"] for frame in frames]
    if hashes[0] != hashes[2]:
        raise RuntimeError(f"{tag} resize changed the restored image: {hashes}")
    print(tag, frames[0], hashes[1], flush=True)
    return hashes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=ROOT / "out/build/x64-debug")
    parser.add_argument("--results", type=Path, default=ROOT / "tmp/viewport-graphs")
    parser.add_argument("--backend", choices=BACKENDS)
    parser.add_argument("--project", choices=PROJECTS)
    parser.add_argument("--purpose", choices=PURPOSES)
    parser.add_argument("--legacy-fixtures", type=Path, help="Also compare against a pre-migration render-fixtures directory")
    args = parser.parse_args()
    args.exe = args.build.resolve() / "bin/GPUBackendTester.exe"
    args.results = args.results.resolve()
    args.results.mkdir(parents=True, exist_ok=True)
    failures = []
    for backend in ([args.backend] if args.backend else BACKENDS):
        for sample in ([args.project] if args.project else PROJECTS):
            for purpose in ([args.purpose] if args.purpose else PURPOSES):
                try:
                    baseline = None
                    if args.legacy_fixtures or sample == "Clear":
                        baseline = capture(args, backend, sample, purpose, True)
                    actual = capture(args, backend, sample, purpose, False)
                    if baseline and actual != baseline:
                        raise RuntimeError(f"{backend} {sample} {purpose}: {actual} != legacy {baseline}")
                except (RuntimeError, OSError, ValueError, subprocess.TimeoutExpired) as exc:
                    print(exc, file=sys.stderr, flush=True)
                    failures.append(str(exc))
        if not args.project and not args.purpose:
            for test in ("TestProjectRenderPipelines", "TestReferencedSceneMeshes"):
                env = dict(os.environ, CASCADED_EDITOR="0")
                env.pop("CASCADED_GAME_ASSEMBLY", None)
                try:
                    run(args.exe, args.results, backend + "-" + test, backend, test, env, quiet=True)
                    print(backend, test, "pass", flush=True)
                except (RuntimeError, OSError, ValueError, subprocess.TimeoutExpired) as exc:
                    print(exc, file=sys.stderr, flush=True)
                    failures.append(str(exc))
    return int(bool(failures))


if __name__ == "__main__":
    sys.exit(main())
