"""Capture or replay the P1 Profiler benchmark with the P0 timing workload."""

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import statistics
import subprocess
import sys
from functools import lru_cache

BIN = Path(__file__).resolve().parents[1] / "out/build/x64-relWithDebugInfo/bin"
EXES = {"clipped": "ProfilerBenchClipped.exe", "off": "ProfilerBench.exe", "on": "ProfilerBench.exe"}
FILES = ("ProfilerBench.exe", "ProfilerBenchClipped.exe", "ThreadManager.dll")
PATHS = ("direct", "pool")
MODES = ("clipped", "off", "on")
BATCH = 1024
BATCHES = 32
WARMUPS = 4
SEED = 1729
TIMEOUT = 30


def require(condition, message):
    if not condition:
        raise ValueError(message)


def cases(pairs):
    for pair in range(1, pairs + 1):
        for path in PATHS:
            for mode in MODES if pair % 2 else reversed(MODES):
                yield pair, path, mode


def fingerprints(bin_dir):
    return {name: hashlib.sha256((bin_dir / name).read_bytes()).hexdigest() for name in FILES}


def invoke(bin_dir, pair, path, mode):
    run = dict(pair=pair, path=path, mode=mode, status="complete")
    try:
        process = subprocess.run([bin_dir / EXES[mode], mode, path], cwd=bin_dir,
                                 capture_output=True, timeout=TIMEOUT)
        stdout, stderr = process.stdout, process.stderr
        if process.returncode:
            run["status"] = f"exit {process.returncode}"
    except subprocess.TimeoutExpired as exc:
        stdout, stderr = exc.stdout or b"", exc.stderr or b""
        run["status"] = "timeout"
    if stderr:
        run["stderr"] = stderr.decode(errors="replace")
    for line in stdout.decode(errors="replace").splitlines():
        if "P1 " not in line:
            continue
        _, _, payload = line.partition("P1 ")
        try:
            kind, *fields = payload.split()
            require(kind in ("start", "probe", "cold", "work", "events"), "unknown record")
            sample = {}
            for field in fields:
                key, value = field.split("=", 1)
                require(key not in sample, "duplicate field")
                sample[key] = value if key == "config" else int(value)
            run.setdefault(kind, []).append(sample)
        except ValueError:
            run["status"] = "invalid output"
            run["invalidLine"] = line
            break
    return run


def write_json(path, data):
    path.parent.mkdir(exist_ok=True, parents=True)
    path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8", newline="\n")


def capture(file, bin_dir, pairs):
    require(5 <= pairs <= 100, "expected 5..100 pairs")
    binary_ids = fingerprints(bin_dir)
    meta = dict(format=1, pairs=pairs, config="RelWithDebInfo", clock="steady_clock/ns",
                seed=SEED, batchSize=BATCH, batches=BATCHES, warmups=WARMUPS, sha256=binary_ids,
                system=platform.platform(), processor=platform.processor(), logicalCpus=os.cpu_count(),
                timeoutSeconds=TIMEOUT)
    runs = []
    for case in cases(pairs):
        runs.append(invoke(bin_dir, *case))
        if runs[-1]["status"] != "complete":
            break
    write_json(file, dict(meta=meta, runs=runs))
    require(binary_ids == fingerprints(bin_dir), "binaries changed during capture")


def work(i):
    x = i + SEED
    for _ in range(8):
        x = ((x ^ (x >> 16)) * 0x45D9F3B) & 0xFFFFFFFF
    return x | 1


@lru_cache(None)
def checksum(batch):
    return sum(work(i) for i in range((batch - 1) * BATCH, batch * BATCH))


def check_run(run, config):
    require(run["status"] == "complete", "incomplete process: " + run["status"])
    pool = run["path"] == "pool"
    enabled = run["mode"] == "on"
    clipped = run["mode"] == "clipped"
    start, = run["start"]
    require(start == dict(config=config, seed=SEED, workers=4 if pool else 0,
                          clipped=int(clipped), active=int(enabled)), "configuration mismatch")

    probe, = run["probe"]
    require(probe["active"] == int(enabled or clipped), "unexpected probe starting state")
    require((probe["evaluated"], probe["registers"], probe["callbacks"], probe["clockReads"]) ==
            ((6, 5, 8, 8) if enabled else (0, 0, 0, 0)), "probe activity mismatch")
    require(probe["allocations"] > 0 if enabled else probe["allocations"] == 0, "probe allocation mismatch")

    require(len(run["work"]) == BATCHES, "truncated workload")
    for batch, sample in enumerate(run["work"], 1):
        require((sample["batch"], sample["count"], sample["sum"]) == (batch, BATCH, checksum(batch))
                and sample["ns"] > 0, f"work mismatch at batch {batch}")
    if pool:
        require("cold" not in run, "unexpected direct cold probe")
    else:
        cold, = run["cold"]
        require(cold["value"] == work(0) and cold["ns"] >= 0, "cold scope mismatch")

    events, = run["events"]
    require(events["malformed"] == events["remaining"] == 0, "invalid nesting or undrained events")
    require(events["registers"] >= 2 if enabled and pool else events["registers"] == 2 * enabled,
            "scope registrations mismatch")
    expected = ((BATCHES + WARMUPS) * BATCH + int(not pool)) * enabled
    for field in ("outerBegins", "innerBegins", "outerEnds", "innerEnds"):
        require(events[field] == expected, f"{field} mismatch")


def distribution(values):
    return dict(p50=statistics.median(values), p95=sorted(values)[math.ceil(len(values) * 0.95) - 1])


def analyze(meta, runs):
    require(meta["format"] == 1 and 5 <= meta["pairs"] <= 100 and meta["config"] == "RelWithDebInfo"
            and meta["clock"] == "steady_clock/ns" and all(len(meta["sha256"][name]) == 64 for name in FILES)
            and (meta["seed"], meta["batchSize"], meta["batches"], meta["warmups"]) ==
            (SEED, BATCH, BATCHES, WARMUPS), "invalid experiment or build identity")
    expected = list(cases(meta["pairs"]))
    for index, case in enumerate(expected):
        label = "/".join(map(str, case))
        require(index < len(runs), f"missing {label}")
        run = runs[index]
        try:
            require(tuple(run[key] for key in ("pair", "path", "mode")) == case, "unpaired or reordered")
            check_run(run, meta["config"])
        except (KeyError, ValueError, TypeError) as exc:
            raise ValueError(f"{label}: {exc}") from exc
    require(len(runs) == len(expected), "unexpected extra runs")

    timing = {}
    for path in PATHS:
        reports = timing[path] = {}
        costs = {}
        for mode in MODES:
            selected = [run for run in runs if run["path"] == path and run["mode"] == mode]
            batches = [[sample["ns"] / BATCH for sample in run["work"]] for run in selected]
            costs[mode] = [statistics.median(batch) for batch in batches]
            report = reports[mode] = dict(batchNsPerTask=distribution([value for batch in batches for value in batch]),
                                          tasksPerSecond=distribution([1e9 / statistics.mean(batch) for batch in batches]))
            if path == "direct":
                report["coldPairNs"] = distribution([run["cold"][0]["ns"] for run in selected])
        for mode, base in (("off", "clipped"), ("on", "off"), ("on", "clipped")):
            delta = [a - b for a, b in zip(costs[mode], costs[base])]
            report = reports[f"{mode}-{base}"] = dict(nsPerTask=delta, medianNsPerTask=statistics.median(delta))
            if path == "direct":
                report["medianNsPerScope"] = report["medianNsPerTask"] / 2
    return dict(pairs=meta["pairs"], runs=len(runs), timing=timing)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--capture", type=Path, help="capture fresh samples to a JSON file")
    source.add_argument("--replay", type=Path, help="verify saved JSON samples")
    parser.add_argument("--bin", type=Path, default=BIN)
    parser.add_argument("--pairs", type=int, default=6)
    parser.add_argument("--summary", type=Path)
    args = parser.parse_args()
    file = args.capture or args.replay
    require(not args.summary or args.summary.resolve() != file.resolve(), "summary would overwrite samples")
    if args.capture:
        capture(file, args.bin.resolve(), args.pairs)
    samples = json.loads(file.read_text(encoding="utf-8"))
    report = analyze(samples["meta"], samples["runs"])
    if args.summary:
        write_json(args.summary, report)
    else:
        print(json.dumps(report, indent=2))
    print(f"PASS {report['runs']} processes, {report['pairs']} pairs", file=sys.stderr)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, TypeError, KeyError, IndexError) as error:
        sys.exit(f"FAIL {error}")
