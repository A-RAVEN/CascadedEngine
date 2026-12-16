"""Run or replay the managed profiler checks in the headless Vulkan asset test."""

import argparse
from collections import defaultdict
import gzip
import json
import math
from pathlib import Path
import re
import subprocess
import sys
from tempfile import mkdtemp

from check_profiler_cost import checksum, work
from check_tracy import (DEFAULT as TRACY_ROOT, TOOL_HASHES, base_env, check_trace_identity,
                         export_rows, linked_host, require, sha256, span_contains)
from check_viewport_graphs import ROOT, run

TEST = "TestCSharpAssets"
BACKEND = "vulkan"
MODES = ("off", "absent", "record", "record-stop", "tracy")
RECORDED = ("record", "record-stop")
BINARIES = ("GPUBackendTester.exe", "CSharpHost.dll", "VulkanRenderBackend.dll", "Scripting.Managed.dll")
FIXTURE = Path("render-fixtures/ProfilerGame/GameScripts.dll")
ITERATIONS = 1024
PIXELS = [[0, 0, 255, 255], [0, 255, 0, 255], [0, 0, 255, 255], [255, 0, 0, 255]]
FILE_BYTES = [44, 116]
NESTED = ("Managed.Outer", "Native.CreateResource", "Managed.Callback")
AFTER = "Managed.AfterCallback"
LIFETIME = ("Managed.Lifetime.Shared", "Managed.Lifetime.Static", "Managed.Lifetime.Phase")
ORDER = ("Managed.OrderOuter", "Managed.OrderInner", "Managed.OrderGuard")
TRACY_MESSAGES = {"Cascaded.Start", "Managed.Mark"}
DIAGNOSTIC = re.compile(r"VUID-|SYNC-HAZARD|D3D12 ERROR|Validation Error:")
EVENT = re.compile(r"([+\-MCA]) (\d+) (\d+) (\d+) ([\w.]+) (\S+) (\d+)\s*")


def read(path):
    return path.read_text(encoding="utf-8", errors="replace")


def write(path, data, *, compact=False):
    path.write_text(json.dumps(data, indent=None if compact else 2,
                               separators=(",", ":") if compact else None, allow_nan=False) + "\n",
                    encoding="utf-8", newline="\n")


def fingerprints(build):
    files = {name: build / "bin" / name for name in BINARIES}
    files[FIXTURE.as_posix()] = build / FIXTURE
    return {name: sha256(path) for name, path in files.items()}


def native_report(path):
    reports = json.loads(read(path))
    require(len(reports) == 1 and reports[0]["name"] == TEST and reports[0]["status"] == "pass",
            "native asset workload did not pass")
    return {key: reports[0][key] for key in ("name", "status")}


def parse_event_log(text):
    events = []
    aliases = {}
    for line in text.splitlines():
        _, marker, event = line.partition("[profile-event] ")
        if not marker:
            continue
        match = EVENT.fullmatch(event)
        require(match is not None, "malformed native profile event or missing thread ID")
        kind, depth, identity, source_line, name, value, thread = match.groups()
        sample = float(value)
        require(math.isfinite(sample) and int(thread) > 0, "invalid native event value or thread ID")
        alias = aliases.setdefault(thread, len(aliases) + 1)
        events.append([kind, int(depth), int(identity), int(source_line), name, sample, alias])
    return events


def parse_host_log(text):
    text = re.sub(r"\x1b\[[0-9;]*m", "", text)
    require(not DIAGNOSTIC.search(text), "graphics API diagnostic in asset workload")
    crossings = re.findall(r"\[profile-crossings\] (\d+) (\d+)\s*$", text, re.MULTILINE)
    require(len(crossings) == 1, "missing or repeated native crossing counts")
    rows = re.findall(r"TestCSharpAssets 渲染像素：[^\r\n]+", text)
    require(len(rows) == 1, "missing or repeated asset pixel readout")
    pixels = [list(map(int, value.split(","))) for value in re.findall(r"\(([0-9,]+)\)", rows[0])]
    sizes = re.findall(r"TestCSharpAssets 落盘对照：贴图 (\d+) 字节、网格 (\d+) 字节", text)
    require(len(sizes) == 1, "missing or repeated serialized asset size readout")
    return dict(crossings=list(map(int, crossings[0])), pixels=pixels, fileBytes=list(map(int, sizes[0])),
                events=parse_event_log(text))


def check_managed(report, mode):
    active = mode in (*RECORDED, "tracy")
    supported = mode in RECORDED
    stopping = mode == "record-stop"
    expected_kinds = ["benchmark", "lifetime", "resourceCallback"] if active else ["benchmark", "resourceCallback"]
    require([row["kind"] for row in report] == expected_kinds, "unexpected or missing managed report records")
    benchmark, callback = report[0], report[-1]
    calls = 6 if active else 0
    want_mode = "record" if supported else "tracy" if active else "off"
    require((benchmark["mode"], benchmark["active"], benchmark["iterations"], benchmark["callsPerIteration"],
             benchmark["scopeProbeCalls"]) == (want_mode, active, ITERATIONS, calls, 22 if active else 0),
            "managed mode, activation or scope disposal mismatch")
    baseline, first, hot, control = (benchmark[key] for key in ("baseline", "first", "hot", "allocatingControl"))
    for row in (baseline, first, hot, control):
        require(all(type(row[key]) is int and row[key] >= 0 for key in
                    ("elapsedNs", "allocatedBytes", "calls", "registrations", "checksum")), "invalid measurement")
    require(baseline["elapsedNs"] > 0 and hot["elapsedNs"] > 0 and control["elapsedNs"] > 0, "missing timing sample")
    require(baseline["checksum"] == hot["checksum"] == control["checksum"] == checksum(1)
            and first["checksum"] == work(0), "managed workload checksum mismatch")
    require(baseline["allocatedBytes"] == baseline["calls"] == baseline["registrations"] == 0,
            "baseline allocated or crossed into native code")
    require(first["calls"] == (8 if active else 0) and first["registrations"] == int(active), "first marker mismatch")
    require(hot["calls"] == calls * ITERATIONS and hot["allocatedBytes"] == hot["registrations"] == 0,
            "warm marker allocated, registered or crossed an unexpected number of times")
    require(control["allocatedBytes"] >= 256 and control["calls"] == control["registrations"] == 0,
            "allocation negative control failed")

    activity = benchmark["asyncResult"]
    require((activity["supported"], activity["ended"], activity["repeated"], activity["calls"]) ==
            (supported, supported, False, 8 if supported else 0), "asynchronous activity result mismatch")
    require(activity["beginThread"] > 0 and (activity["endThread"] > 0 and
            activity["endThread"] != activity["beginThread"] if supported else activity["endThread"] == 0),
            "asynchronous activity did not use the expected thread")
    require((callback["errorCode"], callback["errorTextPreserved"], callback["callbackCount"],
             callback["hasResource"]) == (1014, True, 1, False), "resource factory error contract mismatch")
    require((callback["enabledBefore"], callback["enabledInCallback"], callback["enabledAfter"], callback["stopRequested"]) ==
            (active, active and not stopping, active and not stopping, stopping), "resource callback profiler state mismatch")
    require(callback["totalCalls"] > hot["calls"] if active else callback["totalCalls"] == 0, "unexpected total managed crossings")

    lifetime = report[1] if active else None
    if lifetime is not None:
        require(all(lifetime[key] is True for key in ("contextCollected", "versionCollected", "cacheCollected",
                    "cacheRetired", "survivorOpen", "counted")), "a retired script version or cache was retained")
        require([lifetime[key] for key in ("oldRegistrations", "survivorRegistrations", "replacementRegistrations",
                                         "survivorWarmRegistrations")] == [3, 3, 3, 0], "script-version cache isolation mismatch")
    return dict(benchmark=benchmark, callback=callback, lifetime=lifetime,
                hotMinusBaselineNsPerTask=(hot["elapsedNs"] - baseline["elapsedNs"]) / ITERATIONS)


def check_pairs(events):
    stacks = defaultdict(list)
    sites = {}
    for row in events:
        kind, depth, identity, line, name, value, thread = row
        require(kind in {"+", "-", "M", "C", "A"} and 0 <= depth <= 256 and identity > 0 and line > 0 and thread > 0
                and math.isfinite(value) and (name.startswith("Managed.") or name == "Native.CreateResource"),
                "invalid recorded profile event")
        require(sites.setdefault(identity, (line, name)) == (line, name), "one marker ID has multiple sources")
        stack = stacks[thread]
        if kind == "-":
            require(stack and row[1:5] == stack[-1][1:5], f"unpaired or out-of-order end for {name}")
            stack.pop()
        else:
            require(not stack or depth > stack[-1][1], f"invalid nested depth for {name}")
            if kind == "+":
                stack.append(row)
    require(not any(stacks.values()), "unterminated recorded scope")


def select(events, names):
    return [row for row in events if row[4] in names]


def check_order(rows, expected, depths, label):
    actual = [(row[0], row[4]) for row in rows]
    require(actual == expected, f"{label} sequence mismatch: {actual[:12]}")
    depth = rows[0][1]
    require([row[1] - depth for row in rows] == depths and len({row[6] for row in rows}) == 1,
            f"{label} nesting depth or thread mismatch")


def check_loop(events, name, values):
    rows = select(events, {name})
    require(len(rows) == 3 * len(values) and len({(row[2], row[3], row[6]) for row in rows}) == 1,
            f"{name}: marker identity, thread or sample count mismatch")
    for index, expected in enumerate(values):
        chunk = rows[index * 3:index * 3 + 3]
        check_order(chunk, [("+", name), ("C", name), ("-", name)], [0, 1, 0], name)
        require(chunk[1][5] == expected, f"{name}: wrong counter at sample {index}")


def check_record(events, stopping):
    require(events, "record backend emitted no filtered events")
    check_pairs(events)
    nested = [("+", name) for name in NESTED] + [("-", name) for name in reversed(NESTED)]
    outer = [i for i, row in enumerate(events) if (row[0], row[4]) == ("+", NESTED[0])]
    require(len(outer) == 1, "missing or duplicate outer resource scope")
    index = outer[0]
    chain = events[index:index + 6]
    check_order(chain, nested, [0, 1, 2, 2, 1, 0], "resource callback")
    after = select(events, {AFTER})
    if stopping:
        require(not after and index + 6 == len(events), "stop admitted additional events after the resource failure")
    else:
        check_order(after, [("+", AFTER), ("-", AFTER)], [0, 0], "resource recovery")
        require(after == events[index + 6:index + 8] and after[0][6] == chain[0][6], "resource recovery order mismatch")

    disposed = select(events, set(ORDER))
    order = [("+", ORDER[0]), ("+", ORDER[1]), ("-", ORDER[1]),
             ("+", ORDER[2]), ("-", ORDER[2]), ("-", ORDER[0])]
    check_order(disposed, order, [0, 1, 1, 1, 1, 0], "copied and out-of-order Dispose")
    check_loop(events, "Managed.Warmup", range(64))
    check_loop(events, "Managed.Hot", [0, *range(ITERATIONS)])
    marks = [(row[0], row[4], row[5]) for row in select(events, {"Managed.Mark", "Managed.Value", "Managed.Async"})]
    require(marks == [("A", "Managed.Async", 0), ("M", "Managed.Mark", 0), ("C", "Managed.Value", 42)],
            "recorded managed asynchronous begin, mark, or counter mismatch")

    lifetime = select(events, set(LIFETIME))
    require(len(lifetime) == 20 and len({row[6] for row in lifetime}) == 1, "missing script-version phase events")
    for index in range(4):
        chunk = lifetime[index * 5:index * 5 + 5]
        phase = [("+", LIFETIME[0]), ("+", LIFETIME[1]), ("C", LIFETIME[2]), ("-", LIFETIME[1]), ("-", LIFETIME[0])]
        check_order(chunk, phase, [0, 1, 2, 1, 0], "script-version phase")
        require(chunk[2][5] == index + 1, "script-version phase value mismatch")
    source_sites = [(row[2], row[3]) for row in lifetime[::5]]
    old, survivor, replacement, survivor_warm = source_sites
    require(old == survivor == survivor_warm and old[0] != replacement[0] and old[1] != replacement[1],
            "replacement source aliased the old site, or survivor source changed")
    return dict(events=len(events), resourceThread=chain[0][6], callbackOrder=nested,
                phases=[1, 2, 3, 4], sourceSites=source_sites, hotSamples=ITERATIONS + 1)


def check_tracy(evidence):
    check_trace_identity(evidence)
    zones = evidence["zones"]
    outer, = [row for row in zones if row[0] == NESTED[0]]
    native, = [row for row in zones if row[0] == NESTED[1] and span_contains(outer, row)]
    callback, = [row for row in zones if row[0] == NESTED[2]]
    after, = [row for row in zones if row[0] == AFTER]
    require(span_contains(native, callback) and outer[4] <= after[3] < after[4] and outer[5] == after[5]
            and all(row[2] > 0 and row[3] < row[4] for row in (outer, native, callback, after)),
            "Tracy resource callback or recovery nesting mismatch")
    require([row[1] for row in (outer, native, callback, after)] ==
            ["ResourceAssetProbe.cs", "CSharpHost.cpp", "ResourceAssetProbe.cs", "ResourceAssetProbe.cs"],
            "Tracy resource callback source mismatch")
    require([name for name, _ in evidence["messages"]] == ["Cascaded.Start", "Managed.Mark"]
            and [value for _, value in evidence["plots"]] == [42], "missing or duplicate Tracy mark or counter")
    require(evidence["messages"][0][1] <= evidence["messages"][1][1]
            <= evidence["plots"][0][0] <= outer[3], "Tracy mark or counter timing mismatch")
    return dict(traceSha256=evidence["traceSha256"], traceBytes=evidence["traceBytes"],
                resourceThread=outer[5], callbackZones=[outer, native, callback, after], counter=42)


def reject_bad_layout(build, folder):
    folder.mkdir()
    managed = folder / "managed.jsonl"
    env = base_env()
    env.update(CASCADED_EDITOR="0", CASCADED_MANAGED_PROFILE_TEST="1",
               CASCADED_PROFILER_BAD_LAYOUT="1", CASCADED_MANAGED_PROFILE_REPORT=str(managed))
    command = [build / "bin/GPUBackendTester.exe", "--backend", BACKEND, "--test", TEST,
               "--headless", "1", "--report", folder / "report.json"]
    log = folder / "host.log"
    with log.open("wb") as stream:
        result = subprocess.run(command, cwd=folder, env=env, stdout=stream,
                                stderr=subprocess.STDOUT, timeout=60)
    text = read(log) + "".join(read(path) for path in (folder / "test_output").glob("*.log"))
    return dict(exitCode=result.returncode, bootError="Boot 返回错误码 5" in text,
                versionError="Profiler 函数表的版本、大小或写入长度不符" in text,
                enteredProbe=managed.exists())


def collect_case(mode, args, folder):
    folder.mkdir()
    managed = folder / "managed.jsonl"
    env = base_env()
    env.update(CASCADED_EDITOR="0", CASCADED_MANAGED_PROFILE_TEST="1", CASCADED_MANAGED_PROFILE_REPORT=str(managed))
    if mode == "absent":
        env["CASCADED_PROFILER_ABSENT"] = "1"
    if mode in RECORDED:
        env["CASCADED_PROFILER"] = "Record"
    if mode == "record-stop":
        env["CASCADED_MANAGED_PROFILE_STOP"] = "1"
    if mode in (*RECORDED, "tracy"):
        env["CASCADED_PROFILER_LIFETIME"] = str(args.build / FIXTURE)

    exe = args.build / "bin/GPUBackendTester.exe"
    path = folder / "report.json"
    evidence = None
    if mode == "tracy":
        text, trace = linked_host([exe, "--backend", BACKEND, "--test", TEST, "--headless", "1", "--report", path],
                                  folder, env, args.tools)
        for suffix in (".log", "_validation.log"):
            log = folder / "test_output" / (TEST + suffix)
            if log.is_file():
                text += "\n" + read(log)
        evidence = export_rows(args.tools, trace, {*NESTED, AFTER}, "Managed.Value", TRACY_MESSAGES)
    else:
        text = run(exe, folder, "report", BACKEND, TEST, env)

    rows = [json.loads(line) for line in read(managed).splitlines() if line.strip()]
    return dict(mode=mode, native=native_report(path), managed=rows, host=parse_host_log(text), tracy=evidence)


def check_case(case):
    mode = case["mode"]
    require(case["native"] == dict(name=TEST, status="pass"), "asset workload did not pass")
    result = check_managed(case["managed"], mode)
    host = case["host"]
    require(host["pixels"] == PIXELS and host["fileBytes"] == FILE_BYTES, "rendered pixels or serialized asset sizes changed")
    operations, checks = host["crossings"]
    require(operations == checks and operations + checks == result["callback"]["totalCalls"],
            "native operations and generated error checks did not match managed crossings")
    result.update(pixels=host["pixels"], fileBytes=host["fileBytes"], nativeOperations=operations, nativeChecks=checks)
    if mode in RECORDED:
        result["record"] = check_record(host["events"], mode == "record-stop")
    else:
        require(not host["events"], "unexpected custom recorder events")
    if mode == "tracy":
        result["tracy"] = check_tracy(case["tracy"])
    else:
        require(case["tracy"] is None, "unexpected Tracy trace")
    return result


def analyze(samples):
    meta = samples["meta"]
    require(meta["badLayout"] == dict(exitCode=3, bootError=True, versionError=True, enteredProbe=False),
            "bad profiler ABI version did not fail before the test workload")
    require(meta["format"] == 1 and meta["backend"] == BACKEND and meta["test"] == TEST and meta["headless"] == 1,
            "unsupported managed profiler sample format")
    expected = MODES if meta["tracy"] else MODES[:-1]
    require(meta["tools"] == (TOOL_HASHES if meta["tracy"] else {}), "unexpected Tracy tool identity")
    require(set(meta["sha256"]) == {*BINARIES, FIXTURE.as_posix()}
            and all(re.fullmatch(r"[0-9a-f]{64}", value) for value in meta["sha256"].values()), "missing artifact identity")
    require([case["mode"] for case in samples["cases"]] == list(expected), "missing, duplicated, or reordered modes")
    results = {}
    for case in samples["cases"]:
        mode = case["mode"]
        try:
            require(case["sha256"] == meta["sha256"], "binaries or fixture changed between modes")
            results[mode] = check_case(case)
        except (KeyError, ValueError, TypeError, IndexError) as error:
            raise ValueError(f"{mode}: {error}") from error
    return dict(build=meta, modes=results)


def collect(args, folder):
    modes = MODES[:-1] if args.no_tracy else MODES
    tools = {} if args.no_tracy else {name: sha256(args.tools / name) for name in TOOL_HASHES}
    require(tools == ({} if args.no_tracy else TOOL_HASHES), "Tracy capture and export tool hashes did not match v0.12.2")
    identity = fingerprints(args.build)
    layout = reject_bad_layout(args.build, folder / "bad-layout")
    evidence = dict(meta=dict(format=1, badLayout=layout, backend=BACKEND, test=TEST, headless=1, tracy=not args.no_tracy,
                              sha256=identity, tools=tools), cases=[])
    for mode in modes:
        print(f"{TEST} {BACKEND} {mode}", flush=True)
        try:
            case = collect_case(mode, args, folder / mode)
            case["sha256"] = fingerprints(args.build)
            require(case["sha256"] == identity, "binaries or fixture changed during capture")
            evidence["cases"].append(case)
            write(folder / "samples.json", evidence, compact=True)
            check_case(case)
        except (OSError, ValueError, KeyError, TypeError, IndexError, RuntimeError, subprocess.TimeoutExpired) as error:
            raise ValueError(f"{mode}: {error}; logs: {folder / mode}") from error
    return evidence


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=ROOT / "out/build/x64-relWithDebugInfo")
    parser.add_argument("--tools", type=Path, default=TRACY_ROOT / "bin")
    parser.add_argument("--output", type=Path, default=ROOT / "tmp/managed-profiler")
    parser.add_argument("--no-tracy", action="store_true", help="Run only the native record and disabled controls")
    parser.add_argument("--replay", type=Path, help="Verify a saved samples.json without running the host")
    args = parser.parse_args()
    args.output = args.output.resolve()
    args.output.mkdir(parents=True, exist_ok=True)
    if args.replay:
        if args.replay.suffix == ".gz":
            with gzip.open(args.replay, "rt", encoding="utf-8") as stream:
                samples = json.load(stream)
        else:
            samples = json.loads(read(args.replay))
    else:
        args.build, args.tools = args.build.resolve(), args.tools.resolve()
        folder = Path(mkdtemp(prefix="run-", dir=args.output))
        print(f"Local logs: {folder}", flush=True)
        samples = collect(args, folder)
    summary = analyze(samples)
    if not args.replay:
        write(args.output / "samples.json", samples, compact=True)
    write(args.output / "summary.json", summary)
    print(f"PASS {len(summary['modes'])} managed profiler modes")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError, TypeError, IndexError, subprocess.TimeoutExpired) as error:
        sys.exit(f"FAIL {error}")
