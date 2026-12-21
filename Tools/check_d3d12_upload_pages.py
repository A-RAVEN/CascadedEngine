"""Run isolated D3D12 upload probes or compare verified MAT-07D captures."""
import argparse
import io
from contextlib import redirect_stdout
from pathlib import Path
from statistics import median
import sys

import check_gpu_memory as memory
import check_mesh_pressure as pressure
from check_gpu_memory import read, write, require
import run_gpu_regression as regression

PROBES = ("invalid", "create", "map", "direct", "compute", "signal", "prefix", "sync-prefix")


def probe(exe, folder, mode):
    prefix = mode.endswith("prefix")
    test = "TestShaderPartial" if prefix else "TestUploadPageProbe"
    command = [str(exe), "--backend", "d3d12", "--test", test, "--headless", "1", "--report", "report.json"]
    env = dict(CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1", CASCADED_GPU_MEMORY_STATS="1")
    if prefix:
        env.update(CASCADED_SNAPSHOT_SYNC=str(int(mode == "sync-prefix")))
    else:
        env.update(CASCADED_UPLOAD_CASE=mode)
    config = dict(command=command, environment=env, timeoutSeconds=180)
    try:
        with memory.child_config(env):
            regression.execute(command, folder, config["timeoutSeconds"], 32 << 20, quiet=True)
        config["exit"] = 0
        regression.check_report(folder / "report.json", [test])
        log = "\n".join(p.read_text(encoding="utf8", errors="replace") for p in folder.rglob("*.log"))
        marker = "pending=true prefix=true suffix=false complete=true retired=true" if prefix else "[upload-probe] PASS " + mode
        require(marker in log, f"missing {mode} completion witness")
        for token in ("D3D12 ERROR", "D3D12 CORRUPTION", "DEVICE_REMOVED", "DEVICE_HUNG", "AccessViolationException"):
            require(token.lower() not in log.lower(), f"{mode} diagnostic {token}")
        print(f"{mode} PASS", flush=True)
    except Exception as exc:
        config["error"] = str(exc)
        raise
    finally:
        if folder.exists():
            write(folder / "config.json", config)


def mesh_run(directory, wait):
    work = directory / ("d3d12-wait" if wait else "d3d12-skip-wait")
    config, result = (read(work / name) for name in ("config.json", "result.json"))
    require(config["backend"] == "d3d12" and config["objects"] == 1000 and config["timing"] == "fine"
            and config["wait"] is wait, f"{work}: wrong workload")
    require(result["status"] == "pass" and result["outer_exit"] == 0 and result["frames"] == 105
            and not result["errors"] and result["capture_frame"] == 37, f"{work}: incomplete run")
    regression.check_report(work / "report.json", ["TestViewportGraphs"])
    events, draws, pixels, steps, shutdowns, ordered, diagnostics, fatal = pressure.read_log(work)
    require(not diagnostics and not fatal and ordered and steps == pressure.RELEASE_STEPS and shutdowns == [0]
            and pixels == [result["pixel_hash"]], f"{work}: shutdown, diagnostics or pixels")
    checked = pressure.check_frames(work, 1000, wait, True, events, draws)
    rows = []
    for frame in range(23, 37):
        tick = checked[frame]
        require(tick["trace"] and tick["phase"] == "motion", f"frame {frame} not traced motion")
        samples = events[frame]
        roles = [item for item in samples if item[1] == "upload"]
        require(len(roles) == 1, f"frame {frame} upload count")
        thread, _, start, end = roles[0]
        row = dict(frame=frame, upload=(end-start)/1e6, tick=tick["tick_ms"], execute=tick["execute_ms"])
        for key in ("record", "allocatorReset"):
            slices = [(b-a)/1e6 for tid, name, a, b in samples
                      if tid == thread and name == key and start <= a <= b <= end]
            require(len(slices) == 1, f"{work} frame {frame} {key} count={len(slices)}")
            row[key] = slices[0]
        rows.append(row)
    medians = {k: median(r[k] for r in rows) for k in rows[0] if k != "frame"}
    return dict(pixelHash=pixels[0], frames=len(checked), medianMs=medians, motionMs=rows)


def pure_uploads(folder, policy):
    with redirect_stdout(io.StringIO()):
        verified = memory.suite(folder, ["d3d12"], "uploads", policy=policy)
    summaries = {}
    for run in verified.values():
        data = run["data"]
        cold, warm = data["cycles"][0], data["cycles"][-1]
        def observation(c):
            return {k: c[k] for k in ("slot", "sequence", "created", "reused", "temporaryBytes", "waitNs")} | {
                k: c["graph"][k] for k in ("recordNs", "allocatorResetNs", "batchWaitNs", "queueWaitNs", "idleNs")}
        summaries[data["writes"]] = {k: v for k, v in data.items() if k != "cycles"} | {
            "cold": observation(cold), "reuse": observation(warm)}
    return summaries


def compare(args):
    comparison = {}
    for label, policy, uploads, mesh in (("before", "whole", args.before_uploads, args.before_mesh),
                                         ("after", "packed", args.after_uploads, args.after_mesh)):
        row = comparison[label] = dict(uploads=pure_uploads(uploads, policy))
        for wait in (True, False):
            mode = "wait" if wait else "skip-wait"
            row[mode] = mesh_run(mesh, wait)
            print(label, mode, row[mode]["medianMs"])
    require(len({r[k]["pixelHash"] for r in comparison.values() for k in ("wait", "skip-wait")}) == 1,
            "frame 37 readback mismatch")
    write(args.output, comparison)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    subs = parser.add_subparsers(dest="action", required=True)
    probes = subs.add_parser("probes")
    probes.add_argument("--build-dir", type=Path, default=memory.BUILD)
    probes.add_argument("--results", type=Path, required=True, help="new output directory")
    probes.add_argument("--cases", choices=PROBES, nargs="+", default=PROBES)
    comparison = subs.add_parser("compare")
    for name in ("before-uploads", "after-uploads", "before-mesh", "after-mesh", "output"):
        comparison.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    if args.action == "compare":
        compare(args)
        return
    exe = (args.build_dir / "bin/GPUBackendTester.exe").resolve(strict=True)
    root = args.results.resolve()
    root.mkdir(parents=True)
    failed = []
    for mode in args.cases:
        try:
            probe(exe, root / mode, mode)
        except (ValueError, OSError, RuntimeError) as exc:
            print(f"{mode}: {exc}", file=sys.stderr, flush=True)
            failed.append(mode)
    require(not failed, f"failed probes: {failed}")


if __name__ == "__main__":
    main()
