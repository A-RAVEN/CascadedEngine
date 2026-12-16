"""Check natural Tracy shutdown with missing and post-build sources. Run from the repo root."""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import mkdtemp
import time

import check_tracy as tr


def record(command, env, folder, tools, timeout):
    # The watchdog fails the test. Never disconnect on a timer to complete a capture.
    start = time.monotonic()
    text, trace = tr.linked_host(command, folder, env, tools, timeout=timeout)
    elapsed = round(time.monotonic() - start, 3)
    return text, trace, elapsed


def source_case(kind, exe, folder, tools):
    folder.mkdir()
    source = folder / "GeneratedProbe.cs"
    if kind != "missing":
        source.write_text("// local timestamp control\n", encoding="utf8")
        timestamp = int(exe.stat().st_mtime) + (-60 if kind == "older" else 60)
        os.utime(source, (timestamp, timestamp))
        tr.require((source.stat().st_mtime < exe.stat().st_mtime) == (kind == "older"),
                   "source timestamp control failed")
    env = tr.base_env()
    env["CASCADED_TRACY_TEST_SOURCE"] = str(source)
    text, trace, elapsed = record([exe], env, folder, tools, 20)
    tr.require(f"TRACE checksum={tr.CHECKSUM} " in text, "CPU workload changed")
    rows = tr.export_rows(tools, trace, {"Trace.Source", "Trace.Work"}, "Trace.Count", set())
    events = rows.pop("zones")
    probe = [z for z in events if z[0] == "Trace.Source"]
    tr.require(len(probe) == 1 and probe[0][1:3] == [source.name, 42], "missing or wrong source position")
    tr.require(len(events) == tr.WORK_COUNT + 1 and len({z[5] for z in events}) == 1
               and all(z[4] >= z[3] for z in events), "incomplete CPU zones")
    return dict(rows, probe=probe[0], workZones=len(events) - 1, elapsedSeconds=elapsed)


def editor_case(exe, folder, tools):
    folder.mkdir()
    env = tr.base_env()
    env["CASCADED_RELOAD_ACCEPTANCE"] = "1"
    test = "TestEditorAgentControl"
    report = folder / "report.json"
    command = [exe, "--backend", "vulkan", "--test", test, "--headless", "3", "--report", report]
    _, trace, elapsed = record(command, env, folder, tools, 210)
    case, = json.loads(report.read_text(encoding="utf8"))
    tr.require(case["name"] == test and case["status"] == "pass", "editor workload failed")
    log = (folder / "test_output" / (test + ".log")).read_text(encoding="utf8", errors="replace")
    tr.require("retained document: 15,1,73,False,0" in log, "editor context or resource mismatch")
    expected = {"Reload.Module": 15, "Reload.Start": 13, "Reload.Command": 6}
    rows = tr.export_rows(tools, trace, set(expected), "unused", {"Cascaded.Start"})
    tr.require(Counter(z[0] for z in rows["zones"]) == expected, "missing or duplicate reload zones")
    tr.require(all(z[1] == "ReloadProbe.cs" and z[2] > 0 and z[4] >= z[3] for z in rows["zones"]),
               "invalid reload source or duration")
    return dict(rows, elapsedSeconds=elapsed, testDurationMs=case["duration_ms"], counts=expected)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=tr.ROOT / "out/build/x64-relWithDebugInfo")
    parser.add_argument("--tools", type=Path, default=tr.DEFAULT / "bin")
    parser.add_argument("--editor", action="store_true", help="Also compile and reload scripts under Vulkan")
    args = parser.parse_args()
    tools = args.tools.resolve()
    binaries = args.build.resolve() / "bin"
    tr.require(all(tr.sha256(tools / name) == digest for name, digest in tr.TOOL_HASHES.items()),
               "unexpected Tracy tools")
    tr.DEFAULT.mkdir(parents=True, exist_ok=True)
    folder = Path(mkdtemp(dir=tr.DEFAULT, prefix="shutdown-"))
    print(folder, flush=True)
    results = {}
    for kind in ("older", "missing", "newer"):
        results[kind] = source_case(kind, binaries / "ProfilerTrace.exe", folder / kind, tools)
        print("PASS", kind, results[kind]["elapsedSeconds"], flush=True)
    if args.editor:
        results["editor"] = editor_case(binaries / "GPUBackendTester.exe", folder / "editor", tools)
        print("PASS editor", results["editor"]["elapsedSeconds"])
    tr.write_json(folder / "results.json", results)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.TimeoutExpired) as exc:
        sys.exit(f"FAIL {exc}")
