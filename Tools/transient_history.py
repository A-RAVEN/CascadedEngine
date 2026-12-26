"""Reconstruct the 32 original allocation cases and 12 raster-sampling companions."""
from pathlib import Path
import argparse
import re

import audit_transient_scaling as capture
import gpu_sync as gs
import transient_history_origin as origin


TEST = "TestTransientHistory"


def inputs():
    for kind, count, size in (("buffer", 1, 80), ("compute", 64, 80), ("buffer", 1000, 80),
                             ("buffer", 1000, 256), ("buffer", 1000, 1028), ("buffer", 1, 80000),
                             ("buffer", 257, 124), ("buffer", 1, 31868), ("compute", 64, 1028),
                             ("cycle", 1000, 80)):
        yield kind, count, size
    for kind in ("texture", "sampled"):
        for count, size in [(n, 2048) for n in (1, 4, 5, 8, 9)] + [(1, 6144)]:
            yield kind, count, size


def plan():
    return [dict(id=f"{api}-{kind}-{size}x{count}-{version}", version=version, api=api,
                 kind=kind, count=count, size=size)
            for i, (kind, count, size) in enumerate(inputs()) for api in gs.APIS
            for version in (("old", "current") if i % 2 == 0 else ("current", "old"))]


def env(e):
    return dict(CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1", CASCADED_GPU_MEMORY_STATS="1",
                CASCADED_GPU_MEMORY_REPORT="memory.json", CASCADED_GPU_MEMORY_BACKEND=e["api"],
                CASCADED_GPU_MEMORY_RUN=e["id"], F_AUDIT_KIND=e["kind"], F_AUDIT_COUNT=str(e["count"]),
                F_AUDIT_SIZE=str(e["size"]))


def collect(root, build_manifest, source):
    entries = plan()
    if not root.exists():
        root.mkdir(parents=True)
        (root / "receipts").mkdir()
        gs.write(root / "plan.json", entries)
        gs.write(root / "builds.json", gs.read(build_manifest))
        origin.import_originals(source, root / "originals")
    builds = gs.read(root / "builds.json")
    gs.require(entries == gs.read(root / "plan.json") and builds == gs.read(build_manifest), "history manifest differs")
    for data in builds.values():
        gs.require(capture.binaries(Path(data["exe"])) == data["binaries"], "history build changed")
    for index, e in enumerate(entries, 1):
        if not (root / "receipts" / (e["id"] + ".json")).exists():
            data = capture.run_one(root, e, builds[e["version"]]["exe"], test=TEST, options=env(e))
            print(f"{index}/{len(entries)} {e['id']} exit={data['exit']}", flush=True)
    capture.seal(root)


def verify(root):
    from transient_scaling_check import check_receipt, records
    entries = plan()
    gs.require(gs.read(root / "plan.json") == entries, "historical process manifest")
    builds = gs.read(root / "builds.json")
    gs.require({p.stem for p in (root / "receipts").glob("*.json")} == {e["id"] for e in entries},
               "missing/unexpected historical process receipts")
    items = origin.originals(root / "originals")
    locations = {(e["api"], e["kind"], e["count"], e["size"]) for e in entries}
    gs.require(set(items) == locations, "original survey process denominator")
    rows = []
    previous_end = 0
    for e in entries:
        folder = root / e["id"]
        try:
            receipt, log, report = check_receipt(root, e, builds, TEST, env(e))
            gs.require(receipt["startNs"] >= previous_end, "historical alternating capture order")
            previous_end = receipt["endNs"]
            rows_in = records(log, "[history] ")
            case = gs.one(gs.select(rows_in, "kind"), "history input")
            gs.require(all(case[k] == e[k] for k in ("kind", "size", "count")) and
                       all(case[k] > 0 for k in ("luid", "vendor", "slots")), "historical device/input")
            samples = gs.read(folder / "memory.json")
            phases = [s["phase"] for s in samples]
            gs.require(all(s["backend"] == e["api"] and s["run"] == e["id"] and
                           s["status"] == "ready" for s in samples), "historical statistics identity")
            steps = gs.select(rows_in, "step")
            done = gs.select(rows_in, "complete")
            first_fail = steps[-1] if steps and steps[-1]["status"] != 3 else None
            original = items[e["api"], e["kind"], e["count"], e["size"]]
            original_refused = original["refused"]
            if first_fail:
                gs.require(first_fail["step"] == 0 and original_refused,
                           "unexpected historical capability difference; investigate this input")
                gs.require(e["version"] == "old" and receipt["exit"] and report["status"] == "fail" and
                           not any(first_fail[k] for k in ("submits", "signal", "mask", "direct", "compute")) and
                           first_fail["error"] and phases[-1] == f"{first_fail['step']}.submitted",
                           "invalid historical rejection")
            else:
                gs.require(receipt["exit"] == 0 and report["status"] == "pass", "historical process unsuccessful")
            expected = 3 * case["slots"] if e["kind"] == "cycle" else 1
            gs.require([s["step"] for s in steps] == list(range(len(steps))) and
                       len(steps) <= expected and len(done) + bool(first_fail) == len(steps) and (first_fail or len(steps) == expected),
                       "historical graph denominator")
            ordered = ["baseline"]
            for i, s in enumerate(steps):
                ordered.append(f"{i}.submitted")
                if first_fail is s:
                    break
                d = done[i]
                gs.require(s["status"] == 3 and not s["error"] and not s["present"] and
                           s["mask"] == s["signal"] > 0 and s["submits"] and (s["direct"] or s["compute"]),
                           "missing successful queue submission")
                ordered.append(f"{i}.complete")
                words = e["size"] // 4
                total = sum(words * (100001 * j + 33) + words * (words - 1) // 2
                            for j in range(e["count"])) if e["kind"] == "compute" else 0
                gs.require(d["complete"] == i and d["sum"] == total and
                           d["bytes"] == (e["size"] * e["count"] if e["kind"] == "compute" else 0),
                           "historical GPU output")
            gs.require(phases == ordered, "historical memory capture phases")
            pixels = gs.select(rows_in, "pixels")
            image_path = folder / "historical-final.rgba"
            observed_pixels = 0
            if e["kind"] == "sampled" and not first_fail:
                observed_pixels = origin.history_pixels(image_path, e["size"], e["count"])
                gs.require(len(pixels) == 1 and pixels[0]["step"] == 0 and
                           pixels[0]["pixels"] == observed_pixels, "historical final raster readback")
            else:
                gs.require(not image_path.exists() and not pixels, "spurious historical image output")
            rows.append(dict(**e, luid=case["luid"], graphs=len(steps), complete=len(done),
                             status=report["status"], originalRefused=original_refused, original=original,
                             rasterPixels=observed_pixels, failure=first_fail))
        except Exception as err:
            raise ValueError(f"{e['id']}: {err}") from err
    gs.require(len({r["luid"] for r in rows}) == 1, "historical adapter changed")
    capture.seal(root, verify=True)
    return rows


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("collect", "verify"))
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--build-manifest", type=Path)
    parser.add_argument("--originals", type=Path, help="original v2 and v3 capture root")
    args = parser.parse_args()
    if args.action == "collect":
        if args.build_manifest is None or args.originals is None:
            parser.error("--build-manifest and --originals are required")
        collect(args.results, args.build_manifest, args.originals)
    else:
        result = verify(args.results)
        gs.write(args.results / "summary.json", result)
        print(f"verified {len(result)} historical processes")
