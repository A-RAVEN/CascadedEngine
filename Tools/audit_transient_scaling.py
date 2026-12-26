"""Capture the pre-registered ordinary-build comparison, preserving failed processes."""
import argparse
from datetime import datetime, timezone
import json
from pathlib import Path
import re
import subprocess
import time

import gpu_sync as gs
from transient_scaling_plan import environment, plan


TEST = "TestTransientScaling"
TIMEOUT = 180
LIMIT = 96 << 20
BINARIES = ("GPUBackendTester.exe", "D3D12RenderBackend.dll", "VulkanRenderBackend.dll")


def raw_files(root):
    return (p for p in root.rglob("*") if p.is_file() and
            p.relative_to(root).as_posix() not in {"seal.json", "summary.json"})


def seal(root, verify=False):
    actual = {p.relative_to(root).as_posix(): gs.sha(p) for p in raw_files(root)}
    path = root / "seal.json"
    if verify or path.exists():
        expected = gs.read(path)
        errors = [k for k in sorted(actual.keys() | expected.keys()) if actual.get(k) != expected.get(k)]
        gs.require(not errors, f"raw capture seal mismatch: {errors[:6]}")
    else:
        gs.write(path, actual)


def binaries(exe):
    return {name: gs.sha(exe.with_name(name)) for name in BINARIES}


def build(exe, *, probes=False):
    exe = exe.resolve(strict=True)
    cache = (exe.parents[1] / "CMakeCache.txt").read_text(encoding="utf8")
    config = [line for line in cache.splitlines() if line.startswith((
        "CA_SHADER_LIFETIME_PROBES:", "CA_WITH_TRACY:", "CMAKE_BUILD_TYPE:", "CMAKE_CXX_COMPILER:",
        "CMAKE_CXX_FLAGS_RELWITHDEBINFO:", "CMAKE_GENERATOR:", "CMAKE_HOME_DIRECTORY:"))]
    gs.require("CA_SHADER_LIFETIME_PROBES:BOOL=" + ("ON" if probes else "OFF") in config and
               "CMAKE_BUILD_TYPE:STRING=RelWithDebInfo" in config, "unexpected RelWithDebInfo probe configuration")
    source = Path(next(line.split("=", 1)[1] for line in config if line.startswith("CMAKE_HOME_DIRECTORY:")))
    head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=source, text=True).strip()
    fixtures = ["Test/GPUBackendTester/TransientScalingTest.inc", "Test/GPUBackendTester/TransientScalingStages.h",
                "Test/GPUBackendTester/TransientHistoricalTest.inc", "Test/Fixtures/GraphKernels/TestGraphSync.slang",
                "CAResources/Shaders/Test/TestNaiveTriangle.slang", "CAResources/Shaders/Test/TestBlitToScreenPass.slang"]
    fixtures.extend(p.relative_to(source).as_posix() for p in sorted((source / "Test/Fixtures/GraphKernels").glob("*Scaling*")))
    extra = source / "Test/GPUBackendTester/TransientLifetimesTest.inc"
    if extra.is_file():
        fixtures.append(extra.relative_to(source).as_posix())
        fixtures.extend(p.relative_to(source).as_posix() for p in sorted(
            (source / "Test/Fixtures/GraphKernels").glob("TestTransientLifetime*.slang")))
    files = {name: gs.sha(source / name) for name in fixtures}
    return dict(exe=str(exe), source=str(source), revision=head, config=config, binaries=binaries(exe), fixtures=files)


def compare_builds(old, current):
    builds = {key: build(exe) for key, exe in (("old", old), ("current", current))}
    gs.require(builds["old"]["revision"].startswith("b488d716") and builds["current"]["revision"].startswith("103e9c39"), "frozen baseline/current revisions")
    gs.require(builds["old"]["fixtures"] == builds["current"]["fixtures"], "public fixtures differ across revisions")
    for field in ("CA_WITH_TRACY:", "CMAKE_CXX_FLAGS_RELWITHDEBINFO:", "CMAKE_CXX_COMPILER:"):
        gs.require([c for c in builds["old"]["config"] if c.startswith(field)] ==
                   [c for c in builds["current"]["config"] if c.startswith(field)], f"different compiler options {field}")
    return builds


def freeze(root, old, current):
    builds = compare_builds(old, current)
    root.mkdir(parents=True)
    (root / "receipts").mkdir()
    gs.write(root / "plan.json", dict(format=1, test=TEST, attempts=plan(), timeout=TIMEOUT, limit=LIMIT))
    gs.write(root / "builds.json", builds)


def command(exe, api, test=TEST):
    return [str(exe), "--backend", api, "--test", test, "--headless", "1", "--report", "report.json"]


def run_one(root, entry, exe, *, test=TEST, options=None):
    folder = root / entry["id"]
    receipt = root / "receipts" / (entry["id"] + ".json")
    args = command(exe, entry["api"], test)
    env = environment(entry) if options is None else options
    gs.require(not folder.exists() and not receipt.exists(), f"output already exists for {entry['id']}")
    info = dict(id=entry["id"], args=args, env=env, utc=datetime.now(timezone.utc).isoformat(),
                exit=None, failure=None)
    start = time.perf_counter_ns()
    try:
        with gs.memory.child_config(env):
            gs.regression.execute(args, folder, TIMEOUT, LIMIT, quiet=True)
        info["exit"] = 0
    except Exception as error:
        info["failure"] = str(error)
        match = re.match(r"process exit (\d+)(?:;|$)", str(error))
        if match:
            info["exit"] = int(match[1])
    finally:
        info.update(startNs=start, endNs=time.perf_counter_ns())
        gs.write(receipt, info)
    return info


def collect(root, only=None):
    entries = plan()
    gs.require(gs.read(root / "plan.json") == dict(format=1, test=TEST, attempts=entries, timeout=TIMEOUT,
                                                  limit=LIMIT), "frozen inputs differ")
    builds = gs.read(root / "builds.json")
    for data in builds.values():
        gs.require(binaries(Path(data["exe"])) == data["binaries"], f"binaries changed: {data['exe']}")
    chosen = [e for e in entries if only is None or e["id"] in only]
    gs.require(only is None or {e["id"] for e in chosen} == set(only), "unknown attempt")
    for i, entry in enumerate(chosen, 1):
        receipt = root / "receipts" / (entry["id"] + ".json")
        if receipt.exists():
            saved = gs.read(receipt)
            gs.require(saved["id"] == entry["id"] and saved["args"] ==
                       command(builds[entry["version"]]["exe"], entry["api"]) and saved["env"] == environment(entry)
                       and (root / entry["id"]).is_dir(), "invalid existing receipt")
            continue
        info = run_one(root, entry, builds[entry["version"]]["exe"])
        print(f"{i}/{len(chosen)} {entry['id']} exit={info['exit']} {info['failure'] or ''}", flush=True)
    for data in builds.values():
        gs.require(binaries(Path(data["exe"])) == data["binaries"], "binaries changed during capture")
    if only is None:
        seal(root)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("plan", "freeze", "collect", "verify"))
    parser.add_argument("--results", type=Path)
    parser.add_argument("--old", type=Path)
    parser.add_argument("--current", type=Path, default=gs.EXE)
    parser.add_argument("--only", nargs="+", help="Run identified attempts from the frozen manifest.")
    args = parser.parse_args()
    if args.action == "plan":
        print(json.dumps(plan(), indent=2))
    elif args.results is None:
        parser.error("--results is required")
    elif args.action == "freeze":
        if args.old is None:
            parser.error("freeze requires --old")
        freeze(args.results.resolve(), args.old, args.current)
    elif args.action == "collect":
        collect(args.results.resolve(), args.only)
    else:
        from transient_scaling_check import verify
        verify(args.results.resolve())
