"""Capture and verify Tracy v0.12.2 CPU and offscreen Mesh3D evidence."""

import argparse
from bisect import bisect_right
from collections import Counter, defaultdict
import hashlib
import gzip
import json
import math
import os
from pathlib import Path, PureWindowsPath
import platform
import re
import socket
import shutil
import statistics
import subprocess
import sys
from tempfile import TemporaryDirectory

import profile_graph_submission as submission

ROOT = submission.ROOT
DEFAULT = ROOT / "tmp/tracy"
CAPTURE = "tracy-capture.exe"
EXPORT = "tracy-csvexport.exe"
TOOL_HASHES = {
    CAPTURE: "6b92c64ce51278e4e01b4622fb14d6968fe472f4f95f9e1fa54c6bfabc69150d",
    EXPORT: "850b58e02388032141bb3de43de9af22bd6384f7491c3166d258d6c9b301c488",
}
MODES = ("uncompiled", "off", "unconnected", "connected")
COUNT = 1024
BATCHES = 16
WORK_COUNT = COUNT * (BATCHES + 1)
CHECKSUM = sum(i * 12347 ^ (i >> 2) for i in range(COUNT)) * (BATCHES + 1) & 0xFFFFFFFF
CPU_ZONES = {"Trace.Root", "Trace.Worker", "Trace.Child", "Trace.Work", "Trace.Disconnect"}
CPU_MESSAGES = {"Cascaded.Start", "Trace.Message", "Trace.WorkerReady"}
GRAPH_ZONES = submission.REQUIRED | submission.OPTIONAL | set(submission.ROLES) | {
    "Viewport.Tick", "execute", "gpuQuery",
}
VARIABLE_COUNTS = {"idleWait", "slotWait", "contextWait", "drainWait", "aliasBoundary", "presentFenceWait"}
EXECUTOR = {"vulkan": "VulkanGraphExecutor.cpp", "d3d12": "GPUGraphExecutor.cpp"}
BACKEND_FILE = {"vulkan": "RenderBackend_Vulkan.cpp", "d3d12": "RenderBackend_D3D12.cpp"}
SEPARATOR = "|"
TIMEOUT = 120


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sha256(path):
    with path.open("rb") as stream:
        digest = hashlib.sha256()
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            digest.update(chunk)
        return digest.hexdigest()


def write_json(path, data):
    path.write_text(json.dumps(data, separators=(",", ":"), indent=2) + "\n", encoding="utf-8", newline="\n")


def local_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def base_env():
    return {key: value for key, value in os.environ.items()
            if not key.upper().startswith(("CASCADED_", "TRACY_"))}


def finish(process):
    if process and process.poll() is None:
        process.kill()
        process.wait()


def linked_host(command, work, env, tools, *, disconnect=False, capture_seconds=None, timeout=TIMEOUT):
    port = local_port()
    trace = work / "capture.tracy"
    env.update(CASCADED_PROFILER="Tracy", CASCADED_TRACY_WAIT="1", TRACY_PORT=str(port))
    capture_cmd = [tools / CAPTURE, "-a", "127.0.0.1", "-p", str(port), "-o", trace]
    if disconnect:
        env["CASCADED_TRACY_DISCONNECT"] = "1"
        capture_cmd.extend(["-s", "1"])
    elif capture_seconds is not None:
        require(capture_seconds > 0, "capture duration must be positive")
        capture_cmd.extend(["-s", str(capture_seconds)])
    host_log, capture_log = work / "host.log", work / "capture.log"
    host = capture = None
    with host_log.open("wb") as host_out, capture_log.open("wb") as capture_out:
        try:
            host = subprocess.Popen(command, cwd=work, env=env, stdout=host_out, stderr=subprocess.STDOUT)
            capture = subprocess.Popen(capture_cmd, cwd=work, stdout=capture_out, stderr=subprocess.STDOUT)
            host_rc = host.wait(timeout=timeout + (capture_seconds or 0))
            require(host_rc == 0, f"host exit {host_rc}")
            capture_rc = capture.wait(timeout=15)
            require(capture_rc == 0, f"Tracy capture exit {capture_rc}")
        finally:
            finish(host)
            finish(capture)
    capture_text = capture_log.read_text(encoding="utf-8", errors="replace")
    require("Instrumentation failure:" not in capture_text and "done!" in capture_text
            and "Trace size" in capture_text and trace.is_file() and trace.stat().st_size > 0,
            "Tracy capture failed to save a valid nonempty trace")
    text = host_log.read_text(encoding="utf-8", errors="replace")
    # Keep traces local for the Tracy viewer. Only sanitized exports enter the audit.
    shutil.copyfile(trace, work.parent / (sha256(trace) + ".tracy"))
    return text, trace


def export(tools, trace, *args):
    proc = subprocess.run([tools / EXPORT, "-s", SEPARATOR, *args, trace], cwd=trace.parent,
                          capture_output=True, timeout=TIMEOUT)
    require(proc.returncode == 0, f"Tracy CSV export exit {proc.returncode}")
    return proc.stdout.decode("utf-8", errors="replace").splitlines()


def export_rows(tools, trace, zone_names, plot_name, message_names):
    rows = export(tools, trace, "-u", "-p")
    require(rows and rows[0].split(SEPARATOR) == ["name", "src_file", "src_line", "ns_since_start",
            "exec_time_ns", "thread", "value"], "missing Tracy zone export header")
    zones, plots, messages = [], [], []
    aliases = {}
    for row in rows[1:]:
        name = row.partition(SEPARATOR)[0]
        if name not in zone_names and name != plot_name:
            continue
        label, source, line, time, duration, thread, value = row.split(SEPARATOR)
        timestamp = int(time)
        require(timestamp >= 0, f"negative timestamp for {label}")
        if label == plot_name:
            require(not (source or line or duration or thread), f"invalid plot row for {label}")
            plots.append([timestamp, float(value)])
            continue
        # A collector may have seen the disconnect scope begin without its end.
        if label == "Trace.Disconnect" and int(duration) < 0:
            continue
        require(source and int(line) > 0 and int(duration) >= 0 and 0 <= int(thread) <= 65535,
                f"invalid zone {label}")
        alias = aliases.setdefault(int(thread), len(aliases) + 1)
        zones.append([label, PureWindowsPath(source).name, int(line), timestamp, timestamp + int(duration), alias])
    rows = export(tools, trace, "-m")
    require(rows and rows[0].split(SEPARATOR) == ["MessageName", "total_ns"], "missing Tracy messages")
    for row in rows[1:]:
        label, sep, timestamp = row.rpartition(SEPARATOR)
        if sep and label in message_names:
            messages.append([label, int(timestamp)])
    return dict(zones=zones, plots=sorted(plots), messages=sorted(messages, key=lambda row: row[1]),
                traceSha256=sha256(trace), traceBytes=trace.stat().st_size)


def trace_report(text):
    text = re.sub(r"\x1b\[[0-9;]*m", "", text)
    values = [int(value) for value in re.findall(r"^TRACE ns=(\d+)\s*$", text, re.MULTILINE)]
    rows = re.findall(r"^TRACE checksum=(\d+) bytes=(\d+) threads=(\d+) selected=([01]) connected=([01])\s*$",
                      text, re.MULTILINE)
    require(len(rows) == 1, "missing or duplicate CPU result")
    checksum, memory, threads, selected, connected = map(int, rows[0])
    return dict(ns=values, checksum=checksum, privateBytes=memory, threads=threads, selected=selected,
                connected=connected, disconnected=bool(re.search(r"^TRACE disconnected\s*$", text, re.MULTILINE)))


def check_state(row, mode, *, disconnect=False):
    expected = (int(mode in ("unconnected", "connected")), int(mode == "connected"), disconnect)
    require((row["selected"], row["connected"], row["disconnected"]) == expected, f"{mode}: connection state mismatch")
    require(len(row["ns"]) == BATCHES and all(ns > 0 for ns in row["ns"]), f"{mode}: missing CPU timing batches")
    require(row["checksum"] == CHECKSUM and row["privateBytes"] > 0 and row["threads"] > 0,
            f"{mode}: invalid workload checksum or process metrics")


def cpu_sample(evidence):
    work, anchors = [], []
    for row in evidence["zones"]:
        (work if row[0] == "Trace.Work" else anchors).append(row)
    work.sort(key=lambda row: row[3])
    evidence["zones"] = anchors
    evidence["work"] = dict(count=len(work), sites=sorted({(row[1], row[2], row[5]) for row in work}),
                            bounds=[work[0], work[-1]] if work else [])
    return evidence


def span_contains(outer, inner):
    return outer[5] == inner[5] and outer[3] <= inner[3] <= inner[4] <= outer[4]


def check_trace_identity(evidence):
    require(evidence["traceBytes"] > 0 and re.fullmatch(r"[0-9a-f]{64}", evidence["traceSha256"]),
            "missing trace identity")


def check_cpu(evidence):
    check_trace_identity(evidence)
    by_name = defaultdict(list)
    for row in evidence["zones"]:
        require(row[1] == "Trace.cpp" and row[2] > 0 and 0 <= row[3] < row[4] and row[5] > 0,
                "CPU source or zone interval mismatch")
        by_name[row[0]].append(row)
    require({key: len(rows) for key, rows in by_name.items()} ==
            {"Trace.Root": 1, "Trace.Worker": 1, "Trace.Child": 1}, "missing or duplicate CPU anchors")
    root, worker, child = (by_name[key][0] for key in ("Trace.Root", "Trace.Worker", "Trace.Child"))
    require(span_contains(worker, child) and root[5] != worker[5] and root[3] < worker[3] < worker[4] < root[4],
            "CPU worker ownership or child nesting mismatch")
    work = evidence["work"]
    require(work["count"] == WORK_COUNT and len(work["sites"]) == 1 and len(work["bounds"]) == 2,
            "incomplete CPU work zones")
    [site] = work["sites"]
    require(site[0] == "Trace.cpp" and site[1] > 0 and site[2] == root[5]
            and all(row[:3] == ["Trace.Work", *site[:2]] and row[5] == root[5] for row in work["bounds"])
            and root[4] <= work["bounds"][0][3] <= work["bounds"][1][4], "invalid CPU work source or order")
    require([value for _, value in evidence["plots"]] == [42]
            and root[3] <= evidence["plots"][0][0] <= root[4], "CPU counter value or time mismatch")
    require([name for name, _ in evidence["messages"]] == ["Cascaded.Start", "Trace.Message", "Trace.WorkerReady"],
            "CPU message set or order mismatch")
    (_, start), (_, message), (_, ready) = evidence["messages"]
    require(start <= root[3] <= message <= worker[3] and child[3] <= ready <= child[4],
            "CPU message timing mismatch")
    return dict(workZones=work["count"], mainThread=root[5], workerThread=worker[5], count=42,
                messages=[name for name, _ in evidence["messages"]],
                traceSha256=evidence["traceSha256"], traceBytes=evidence["traceBytes"])


def cpu_run(exe, mode, results, tools, *, disconnect=False):
    with TemporaryDirectory(prefix="cpu-", dir=results) as folder:
        work = Path(folder)
        env = base_env()
        if mode == "connected":
            text, trace = linked_host([exe], work, env, tools, disconnect=disconnect)
            evidence = cpu_sample(export_rows(tools, trace, CPU_ZONES, "Trace.Count", CPU_MESSAGES))
            check_cpu(evidence)
        else:
            evidence = None
            if mode == "unconnected":
                env.update(CASCADED_PROFILER="Tracy", TRACY_PORT=str(local_port()))
            process = subprocess.run([exe], cwd=work, env=env, timeout=TIMEOUT, capture_output=True)
            require(process.returncode == 0, f"{mode}: CPU host exit {process.returncode}")
            text = process.stdout.decode("utf-8", errors="replace")
        row = trace_report(text)
        check_state(row, mode, disconnect=disconnect)
        return row, evidence


def legacy_sample(text):
    require(not re.search(r"VUID-|SYNC-HAZARD|D3D12 ERROR|Validation Error:", text), "graphics API diagnostic")
    pixels = re.findall(r"\[cpu-pixels\] (\d+)", text)
    resize = re.findall(r"\[cpu-resize\] (\d+x\d+) 240x240", text)
    raw = re.findall(r"\[cpu-event\] (\d+),(\d+),(\w+),(\d+),(\d+)", text)
    require(len(pixels) == len(resize) == 1 and resize[0] in ("320x240", "240x240") and raw,
            "missing legacy pixels, resize or graph events")
    origin = min(int(row[3]) for row in raw)
    aliases = {}
    events = [[int(frame), aliases.setdefault(thread, len(aliases) + 1), name, int(start) - origin, int(end) - origin]
              for frame, thread, name, start, end in raw]
    return dict(pixels=pixels[0], resize=resize[0], events=events)


def check_legacy(legacy, baseline, backend, automatic_idle):
    analyzed = list(submission.analyze(legacy["events"], backend, "offscreen", "on", automatic_idle=automatic_idle))
    counts = Counter()
    for kind, _, stages, _ in analyzed:
        counts[kind] += 1
        counts.update(stages)
    require(legacy["pixels"] == baseline["pixels"], f"{backend}: pixel hash changed")
    require(legacy["resize"] in ("320x240", "240x240"), f"{backend}: resize result changed")
    # The baseline stores raw dispatch and deferredSubmit counts. analyze also computes this derivative.
    fixed = (set(counts) | set(baseline["counts"])) - VARIABLE_COUNTS - {"deferredDispatch"}
    expected = dict(baseline["counts"])
    if not automatic_idle:
        expected["idle"] -= expected["main"]  # remove exactly one wait per instrumented automatic graph
    mismatches = {key: [expected.get(key, 0), counts[key]] for key in fixed
                  if expected.get(key, 0) != counts[key]}
    require(not mismatches, f"{backend}: changed legacy stage counts {mismatches}")
    return counts


def check_graph(evidence, baseline, backend, *, automatic_idle=False):
    check_trace_identity(evidence)
    counts = check_legacy(evidence["legacy"], baseline, backend, automatic_idle)
    require(evidence["messages"] and [row[0] for row in evidence["messages"]] == ["Cascaded.Start"],
            f"{backend}: missing startup message")
    zones = evidence["zones"]
    ticks = sorted((row for row in zones if row[0] == "Viewport.Tick"), key=lambda row: row[3])
    require(len(ticks) == len(submission.FRAMES) and len({row[5] for row in ticks}) == 1
            and all(row[1] == "SubmissionProfile.inc" and row[2] > 0 and row[3] < row[4] for row in ticks)
            and all(left[4] <= right[3] for left, right in zip(ticks, ticks[1:])), f"{backend}: tick count, source or thread mismatch")
    require(evidence["messages"][0][1] <= ticks[0][3], f"{backend}: startup message after first tick")
    require([value for _, value in evidence["plots"]] == list(range(len(ticks)))
            and all(tick[3] <= point[0] <= tick[4] for tick, point in zip(ticks, evidence["plots"])),
            f"{backend}: frame counter values or timing mismatch")

    starts = [row[3] for row in ticks]
    grouped = [[] for _ in ticks]
    for row in zones:
        index = bisect_right(starts, row[3]) - 1
        if row[0] != "Viewport.Tick" and index >= 0 and span_contains(ticks[index], row):
            grouped[index].append(row)
    dispatches = 0
    for index, sample in enumerate(grouped):
        roots = [row for row in sample if row[0] in ("main", "upload", "presentGraph")]
        expected = Counter(main=2, upload=1) if index == 0 else Counter(main=1)
        require(Counter(row[0] for row in roots) == expected, f"{backend}/{index}: unexpected graph roots")
        for root in roots:
            stages = defaultdict(list)
            for row in sample:
                if row[0] not in ("main", "upload", "presentGraph") and span_contains(root, row):
                    stages[row[0]].append(row)
            require(submission.REQUIRED <= stages.keys(),
                    f"{backend}/{index}: missing Tracy graph stages {sorted(submission.REQUIRED - stages.keys())}")
            dispatch, = stages["dispatch"]
            require(dispatch[1] == EXECUTOR[backend] and any(span_contains(zone, dispatch) for zone in stages["submit"]),
                    f"{backend}/{index}: dispatch source or submit nesting mismatch")
            require(all(row[1] == EXECUTOR[backend] and any(span_contains(zone, row) for zone in stages["executor"])
                        for row in stages["compile"] + stages["resources"] + stages["record"])
                    and all(row[1] == BACKEND_FILE[backend] for row in stages["validate"] + stages["executor"]),
                    f"{backend}/{index}: executor phase source or nesting mismatch")
            dispatches += 1
    require(dispatches == counts["dispatch"] + counts["pairedOff"], f"{backend}: Tracy submission count mismatch")
    return dict(pixels=evidence["legacy"]["pixels"], resize=evidence["legacy"]["resize"], frames=len(ticks),
                legacyDispatches=counts["dispatch"], tracyDispatches=dispatches, legacyCounts=dict(counts),
                traceSha256=evidence["traceSha256"], traceBytes=evidence["traceBytes"])


def graph_run(build, results, tools, backend, baseline):
    with TemporaryDirectory(prefix=f"mesh-{backend}-", dir=results) as folder:
        work = Path(folder)
        report = work / "report.json"
        env = base_env()
        env.update(CASCADED_GAME_ASSEMBLY=str((build / "render-fixtures/Mesh3D/GameScripts.dll").resolve(strict=True)),
                   CASCADED_EDITOR="0", CASCADED_PIPELINE_PROBE="1", CASCADED_TEST_OFFSCREEN="1",
                   CASCADED_TEST_VIEWPORT_PROJECT="Mesh3D", CASCADED_TEST_VIEWPORT_PURPOSE="game",
                   CASCADED_SUBMISSION_PROBE="on")
        test = "TestViewportGraphs"
        text, trace = linked_host([build / "bin/GPUBackendTester.exe", "--backend", backend, "--test", test,
                                   "--headless", "1", "--report", report], work, env, tools)
        cases = json.loads(report.read_text(encoding="utf-8"))
        require(len(cases) == 1 and cases[0]["name"] == test and cases[0]["status"] == "pass",
                f"{backend}: Mesh3D workload did not pass")
        for suffix in (".log", "_validation.log"):
            log = work / "test_output" / (test + suffix)
            if log.is_file():
                text += "\n" + log.read_text(encoding="utf-8", errors="replace")
        evidence = export_rows(tools, trace, GRAPH_ZONES, "Viewport.Frame", {"Cascaded.Start"})
        evidence["legacy"] = legacy_sample(text)
        check_graph(evidence, baseline, backend)
        return evidence


def ordered_modes(pair):
    return MODES if pair % 2 else reversed(MODES)


def cost_summary(rows, pairs):
    expected = [(pair, mode) for pair in range(1, pairs + 1) for mode in ordered_modes(pair)]
    require([(row["pair"], row["mode"]) for row in rows] == expected, "missing or reordered CPU cost runs")
    groups = defaultdict(list)
    for row in rows:
        check_state(row, row["mode"])
        groups[row["mode"]].append(row)
    medians = {}
    summary = {}
    for mode, runs in groups.items():
        medians[mode] = [statistics.median(row["ns"]) / COUNT for row in runs]
        samples = sorted(value / COUNT for row in runs for value in row["ns"])
        summary[mode] = dict(batchNsPerTaskP50=statistics.median(samples),
                             batchNsPerTaskP95=samples[math.ceil(0.95 * len(samples)) - 1],
                             medianRunNsPerTask=medians[mode], privateBytes=[row["privateBytes"] for row in runs],
                             threads=[row["threads"] for row in runs])
    for mode, base in (("off", "uncompiled"), ("unconnected", "off"), ("connected", "unconnected"),
                       ("connected", "off"), ("connected", "uncompiled")):
        deltas = [a - b for a, b in zip(medians[mode], medians[base])]
        summary[f"{mode}-{base}"] = dict(pairedNsPerTask=deltas, medianNsPerTask=statistics.median(deltas))
    return summary


def analyze(samples):
    meta = samples["meta"]
    require(meta["format"] in (1, 2) and meta["tools"] == TOOL_HASHES and 3 <= meta["pairs"] <= 20,
            "unsupported format, tool identity or pair count")
    require(set(samples["graphs"]) == set(submission.BACKENDS), "missing or extra Mesh3D backend")
    check_state(samples["disconnect"]["result"], "connected", disconnect=True)
    return dict(tools=meta["tools"], sha256=meta["sha256"], cpu=check_cpu(samples["cpu"]),
                disconnect=dict(**check_cpu(samples["disconnect"]["trace"]), hostExitedAfterDrain=True),
                graphs={backend: check_graph(evidence, samples["baseline"][backend], backend,
                                             automatic_idle=meta["format"] == 1)
                        for backend, evidence in samples["graphs"].items()},
                timing=cost_summary(samples["cost"], meta["pairs"]),
                exportCoverage=dict(threadIds="Tracy-local aliases", namedThreadAndFrameEvents="not exported by v0.12.2 CLI"))


def collect(args):
    require(3 <= args.pairs <= 20, "expected 3..20 pairs")
    # The copied non-Tracy host still resolves the same CACore runtime dependencies.
    os.environ["PATH"] = str(args.build / "bin") + os.pathsep + os.environ.get("PATH", "")
    tools = {name: sha256(args.tools / name) for name in TOOL_HASHES}
    require(tools == TOOL_HASHES, "expected the pinned Tracy v0.12.2 Windows capture and CSV export executables")
    bin_dir = args.build / "bin"
    inputs = {"plain.exe": args.plain, "ProfilerTrace.exe": bin_dir / "ProfilerTrace.exe",
              "GPUBackendTester.exe": bin_dir / "GPUBackendTester.exe",
              "VulkanRenderBackend.dll": bin_dir / "VulkanRenderBackend.dll",
              "D3D12RenderBackend.dll": bin_dir / "D3D12RenderBackend.dll",
              "Mesh3D/GameScripts.dll": args.build / "render-fixtures/Mesh3D/GameScripts.dll",
              "baseline.json": args.baseline}
    identities = {name: sha256(path) for name, path in inputs.items()}
    baseline = json.loads(args.baseline.read_text(encoding="utf-8"))
    samples = dict(meta=dict(format=2, pairs=args.pairs, tools=tools, sha256=identities,
                             system=platform.system(), architecture=platform.machine(), logicalCpus=os.cpu_count()),
                   baseline=baseline, cost=[], graphs={})
    for pair in range(1, args.pairs + 1):
        for mode in ordered_modes(pair):
            print(f"CPU pair {pair}/{args.pairs} {mode}", flush=True)
            exe = args.plain if mode == "uncompiled" else inputs["ProfilerTrace.exe"]
            row, evidence = cpu_run(exe, mode, args.output, args.tools)
            samples["cost"].append(dict(pair=pair, mode=mode, **row))
            if evidence and "cpu" not in samples:
                samples["cpu"] = evidence
    print("CPU collector disconnect", flush=True)
    result, trace = cpu_run(inputs["ProfilerTrace.exe"], "connected", args.output, args.tools, disconnect=True)
    samples["disconnect"] = dict(result=result, trace=trace)
    for backend in submission.BACKENDS:
        print(f"Mesh3D offscreen {backend}", flush=True)
        samples["graphs"][backend] = graph_run(args.build, args.output, args.tools, backend, baseline[backend])
    require(identities == {name: sha256(path) for name, path in inputs.items()}
            and tools == {name: sha256(args.tools / name) for name in TOOL_HASHES}, "input changed during capture")
    return samples


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tools", type=Path, default=DEFAULT / "bin")
    parser.add_argument("--build", type=Path, default=ROOT / "out/build/x64-relWithDebugInfo")
    parser.add_argument("--output", type=Path, default=DEFAULT / "results")
    parser.add_argument("--plain", type=Path, default=DEFAULT / "plain.exe")
    parser.add_argument("--baseline", type=Path, default=ROOT /
                        "openspec/changes/archive/2026-12-16-integrate-tracy-profiler/evidence/baseline.json")
    parser.add_argument("--pairs", type=int, default=6)
    parser.add_argument("--replay", type=Path, help="Verify a saved samples.json without running executables")
    args = parser.parse_args()
    for name in ("tools", "build", "output", "plain", "baseline"):
        setattr(args, name, getattr(args, name).resolve())
    args.output.mkdir(parents=True, exist_ok=True)
    if args.replay:
        reader = gzip.open if args.replay.suffix == ".gz" else open
        with reader(args.replay, "rt", encoding="utf-8") as source:
            samples = json.load(source)
    else:
        samples = collect(args)
        write_json(args.output / "samples.json", samples)
    report = analyze(samples)
    write_json(args.output / "summary.json", report)
    print(f"PASS CPU trace, disconnect, {len(report['graphs'])} offscreen backends and {samples['meta']['pairs']} cost pairs")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, TypeError, IndexError, subprocess.TimeoutExpired) as error:
        sys.exit(f"FAIL {error}")
