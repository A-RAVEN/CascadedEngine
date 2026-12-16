"""Collect paired CPU scheduler measurements. task_bench_report.py works offline on the resulting directory."""
import argparse
from collections import Counter, defaultdict
import ctypes
import gzip
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import statistics
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BIN = ROOT / "out/build/x64-relWithDebugInfo/bin"
MANAGED = ROOT / "Test/ThreadManagedBench/bin/Release/net8.0"
TARGETS = {"throughput": "TaskThroughput.exe", "latency": "TaskLatency.exe", "managed": "WorkerTestHost.dll"}


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def digest(files):
    h = hashlib.sha256()
    for f in files:
        h.update(f.read_bytes())
    return h.hexdigest()


def affinity():
    process, system = ctypes.c_size_t(), ctypes.c_size_t()
    kernel = ctypes.windll.kernel32
    kernel.GetCurrentProcess.restype = ctypes.c_void_p
    kernel.GetProcessAffinityMask.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t),
                                             ctypes.POINTER(ctypes.c_size_t)]
    require(kernel.GetProcessAffinityMask(kernel.GetCurrentProcess(), ctypes.byref(process),
                                         ctypes.byref(system)), "cannot read process affinity")
    return hex(process.value)


def clean_env():
    return {k: v for k, v in os.environ.items() if not k.upper().startswith(("CASCADED_", "TRACY_"))}


def invoke(command, timeout, *, expected_failure=False):
    try:
        run = subprocess.run(command, capture_output=True, timeout=timeout, env=clean_env())
    except subprocess.TimeoutExpired as exc:
        tail = (exc.stderr or exc.stdout or b"")[-512:].decode(errors="replace")
        raise RuntimeError(f"timeout {command}, last stage: {tail}") from exc
    if expected_failure:
        require(run.returncode == 6, f"invalid negative control {command}: {run.returncode}")
        return
    require(run.returncode == 0, f"{command} failed {run.returncode}: {run.stderr[-900:]!r}")
    # CACore may emit a trailing color reset immediately before the first JSON row.
    output = re.sub(rb"\x1b\[[0-9;]*m", b"", run.stdout)
    rows = [json.loads(line) for line in output.splitlines() if line.startswith(b"{")]
    require(rows, f"empty benchmark {command}")
    return rows


def controls(directory):
    exe = directory / TARGETS["throughput"]
    for fault in ("duplicate", "missing", "affinity"):
        invoke([exe, "4", fault], 15, expected_failure=True)
    try:
        invoke([sys.executable, "-c", "import time; print('barrier',flush=True); time.sleep(30)"], 2)
    except RuntimeError as exc:
        require("timeout" in str(exc) and "barrier" in str(exc), "timeout lost last stage")
    else:
        raise RuntimeError("timeout not detected")


def record_trace(directory, output, tools):
    import check_tracy as tr
    with tempfile.TemporaryDirectory(dir=output) as tmp:
        _, trace = tr.linked_host([directory / TARGETS["throughput"], "4", "trace"],
                                  Path(tmp), clean_env(), tools)
        zones = defaultdict(list)
        for line in tr.export(tools, trace, "-u")[1:]:
            name, _, _, start, duration, thread, *_ = line.split("|")
            if name.startswith("Bench."):
                zones[name].append([int(start), int(duration), int(thread)])
        batches = sorted(zones["Bench.Batch"])
        require(len(batches) == 12, "missing batches")
        counts = Counter()
        for start, duration, main in batches:
            for name, expected in (("Bench.Light", 120), ("Bench.Heavy", 8)):
                group = [(t, d, w) for t, d, w in zones[name] if start <= t and t + d <= start + duration]
                require(len(group) == expected and all(w != main for _, _, w in group),
                        f"bad trace boundaries or thread: {name}")
                counts.update(w for _, _, w in group)
        report = dict(trace=tr.sha256(trace), worker_counts=counts, zones=zones,
                      unit="ns", fields=["start", "duration", "thread"])
        (output / "trace.json").write_text(json.dumps(report), encoding="utf8")
        for name, rows in zones.items():
            durations = [d for _, d, _ in rows]
            print(name, len(rows), "median/ns", statistics.median(durations), "max/ns", max(durations))
        print("trace", report["trace"], counts)


def collect(args):
    out = args.output.resolve()
    out.mkdir(exist_ok=True, parents=True)
    if args.trace:
        record_trace(args.bin, out, args.trace.resolve())
        return
    if args.distribution:
        args.modes = ["throughput"]
    if args.controls:
        controls(args.bin)
    output = out / "samples.jsonl.gz"
    require(not output.exists(), f"{output} already exists")
    host = dict(machine=platform.processor() + f" / {os.cpu_count()} / {platform.platform()}",
                config=args.config, affinity=affinity(), seed=0x24681357, capture="off")
    versions = {"a": args.reference_version or args.version, "b": args.version}
    require(bool(args.reference) == bool(args.reference_version), "reference and reference-version must match")
    locations = {"a": args.reference or args.bin, "b": args.bin}
    assemblies = {"a": args.reference_managed or args.managed, "b": args.managed}
    fingerprints = {}
    for side, folder in locations.items():
        for mode in args.modes:
            files = [folder / TARGETS[mode]]
            if mode == "managed":
                files += [assemblies[side] / f for f in ("ThreadManagedBench.dll", "Scripting.Managed.dll")]
            fingerprints[side, mode] = digest(files)
    require(args.pairs >= 5, "at least five pairs required")
    with gzip.open(output, "wt", encoding="utf8") as stream:
        for pair in range(args.pairs):
            for mode in args.modes:
                for workers in args.workers:
                    for order, side in enumerate("ab" if pair % 2 == 0 else "ba"):
                        cmd = [locations[side] / TARGETS[mode], str(workers)]
                        if args.distribution:
                            cmd.append("distribution")
                        if mode == "managed":
                            cmd[:0] = ["dotnet", assemblies[side] / "ThreadManagedBench.dll"]
                        rows = invoke(cmd, args.timeout)
                        sample = dict(host, version=versions[side], binary=fingerprints[side, mode],
                                      mode=mode, workers=workers, pair=pair, order=order, side=side, rows=rows)
                        stream.write(json.dumps(sample, separators=(",", ":")) + "\n")
                print(f"pair {pair + 1}/{args.pairs} {mode}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--bin", type=Path, default=BIN)
    parser.add_argument("--managed", type=Path, default=MANAGED)
    parser.add_argument("--reference", type=Path)
    parser.add_argument("--reference-managed", type=Path)
    parser.add_argument("--reference-version")
    parser.add_argument("--version", default=subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip())
    parser.add_argument("--config", default="RelWithDebInfo")
    parser.add_argument("--workers", nargs="+", type=int, default=[1, 4, 8])
    parser.add_argument("--modes", nargs="+", choices=list(TARGETS), default=list(TARGETS))
    parser.add_argument("--pairs", type=int, default=5)
    parser.add_argument("--timeout", type=int, default=45)
    parser.add_argument("--controls", action="store_true")
    parser.add_argument("--distribution", action="store_true",
                        help="only measure ParallelFor with periodic, clustered and single hot items")
    parser.add_argument("--trace", type=Path, help="Tracy tools directory; run only the isolated diagnostic")
    collect(parser.parse_args())
