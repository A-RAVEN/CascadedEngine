#!/usr/bin/env python3
"""Recheck GM-02A Mesh3D evidence without running or building the engine."""
import argparse
from collections import Counter, defaultdict
import csv
import json
from pathlib import Path
from statistics import median

from check_mesh_pressure import SIZES, TEST, inspect_result
from run_gpu_regression import check_records


DESCRIPTORS = {
    "Object": (1, 80, 34),
    "Camera": (1, 64, 34),
    "Vertex": (4, 24, 36),
    "Index": (6, 4, 40),
}
SCOPES = {
    "typed_buffer_factory": "Generated typed factory including layout lookup, native buffer creation and managed wrapper",
    "raw_buffer_factory": "Managed CreateGPUBuffer call including native creation",
    "scene_params": "Per-draw SceneParams.Create",
    "binding": "Parameters list insertion, Camera/ObjectData assignments, buffer lookups, layout generation check",
    "draw_call": "DrawCall construction including vertex/index buffer lookup and binding",
    "batch": "DrawCallBatch construction including SetParam and pass.Batch",
    "rast": "graph.Rast call",
    "schedule": "Upload graph creation and all raw/typed ScheduleData calls",
    "execute": "ExecuteGraphWithResult and returned result bookkeeping",
    "wait": "WaitIdle and wait flag bookkeeping, sampled only when WaitIdle ran",
}


def read_buffers(folder, frequency):
    by_kind = defaultdict(list)
    with (folder / "rows.csv.buffers-v1").open(encoding="utf-8-sig", newline="") as stream:
        reader = csv.DictReader(stream)
        if reader.fieldnames != ["frame", "kind", "ticks", "count", "stride", "usage"]:
            raise ValueError("unexpected persistent buffer columns")
        for row in reader:
            frame, ticks, count, stride, usage = (int(row[key]) for key in
                                                  ("frame", "ticks", "count", "stride", "usage"))
            kind = row["kind"]
            if frame != 0 or ticks < 0 or (count, stride, usage) != DESCRIPTORS.get(kind):
                raise ValueError(f"unexpected persistent buffer evidence: {row}")
            by_kind[kind].append(ticks * 1000 / frequency)
    if Counter({kind: len(values) for kind, values in by_kind.items()}) != {
        "Object": 1000, "Camera": 1, "Vertex": 1, "Index": 1,
    }:
        raise ValueError("unexpected persistent buffer creation counts")
    return by_kind


def summarize(samples):
    if any(ms < 0 for ms, _ in samples):
        raise ValueError("negative CPU duration")
    total = sum(ms for ms, _ in samples)
    operations = sum(count for _, count in samples)
    return dict(samples=len(samples), operations=operations, total_ms=total if samples else None,
                median_sample_ms=median(ms for ms, _ in samples) if samples else None,
                mean_ms_per_operation=total / operations if operations else None)


def summarize_frames(frames, buffers):
    phases = defaultdict(list)
    for row in frames:
        label = "cold" if row["frame"] == 0 else row["phase"]
        phases[label].append(row)
    data = {}
    for label, rows in phases.items():
        metrics = {
            key: summarize([(row[f"fine_{stage}_ms"], 1 if stage == "rast" else row["typedDraws"])
                            for row in rows])
            for key, stage in (("scene_params", "create"), ("binding", "bind"),
                               ("draw_call", "call"), ("batch", "batch"), ("rast", "rast"))
        }
        metrics.update(
            schedule=summarize([(row["schedule_ms"], row["typed"] + row["raw"])
                                for row in rows if row["typed"] + row["raw"]]),
            execute=summarize([(row["execute_ms"], 1) for row in rows if row["returned"]]),
            wait=summarize([(row["wait_ms"], 1) for row in rows if row["idle"]]),
        )
        for kind in DESCRIPTORS:
            metrics[f"create_{kind.lower()}"] = summarize([
                (ms, 1) for ms in buffers[kind] if label == "cold"
            ])
        data[label] = dict(
            frames=[row["frame"] for row in rows],
            raw_updates=sum(row["raw"] for row in rows),
            typed_updates=sum(row["typed"] for row in rows),
            update_counts_by_frame=[row["typed"] + row["raw"] for row in rows],
            metrics=metrics,
            measured_cpu_order=sorted(
                (key for key, value in metrics.items() if value["samples"]),
                key=lambda key: metrics[key]["total_ms"], reverse=True),
        )
    return data


def inspect_case(root, backend, wait):
    folder = root / f"{backend}-{'wait' if wait else 'skip-wait'}"
    try:
        config = json.loads((folder / "config.json").read_text(encoding="utf-8"))
        expected = dict(backend=backend, wait=wait, timing="fine", objects=1000, buffer_audit_version=1)
        if not isinstance(config, dict) or any(type(config.get(key)) is not type(value) or
                                               config[key] != value for key, value in expected.items()):
            raise ValueError("case configuration does not match the fixed matrix")
        env = config["environment"]
        if (not isinstance(env, dict) or
                config["command"][1:] != ["--backend", backend, "--test", TEST, "--headless", "1",
                                       "--report", "report.json"] or
                env.get("CASCADED_EDITOR") != "0" or env.get("CASCADED_TEST_OFFSCREEN") != "1" or
                env.get("CASCADED_TEST_VIEWPORT_PROJECT") != "Mesh3D" or
                env.get("CASCADED_TEST_VIEWPORT_PURPOSE") != "game" or
                env.get("CASCADED_PIPELINE_PROBE") != "1" or env.get("CASCADED_SUBMISSION_PROBE") != "on" or
                env.get("CASCADED_MESH_PRESSURE_WAIT") != str(int(wait)) or
                env.get("CASCADED_MESH_PRESSURE_OBJECTS") != "1000" or
                env.get("CASCADED_GPU_MEMORY_STATS", "0") != "0" or
                "CASCADED_MESH_FIRST_FACE_ONLY" in env):
            raise ValueError("case command or environment does not match the fixed matrix")
        if (type(config["timed_out"]) is not bool or
                (config["outer_exit"] is not None and type(config["outer_exit"]) is not int) or
                (config["outer_exit"] is None) != config["timed_out"]):
            raise ValueError("case configuration has contradictory process exit evidence")
        frames = []
        result = inspect_result(folder, config["outer_exit"], 1000, wait, timed_out=config["timed_out"],
                                fine=True, captured_frames=frames)
        if result["status"] != "pass":
            return result
        check_records(result["report"], [TEST])
        frequency = int((folder / "rows.csv.freq").read_text(encoding="utf-8"))
        result["phases"] = summarize_frames(frames, read_buffers(folder, frequency))
        return result
    except (OSError, KeyError, TypeError, ValueError, csv.Error) as error:
        return dict(status="invalid-evidence", errors=[str(error)])


def audit(root):
    comparisons = []
    for backend in SIZES:
        wait = inspect_case(root, backend, True)
        skip = inspect_case(root, backend, False)
        hashes = [case.get("pixel_hash") for case in (wait, skip)]
        same_pixels = None if None in hashes else hashes[0] == hashes[1]
        comparisons.append(dict(backend=backend, wait=wait, skip=skip, same_pixels=same_pixels,
                                passed=all(case["status"] == "pass" for case in (wait, skip)) and same_pixels is True))
    return dict(version=1, passed=all(row["passed"] for row in comparisons), comparisons=comparisons,
                scopes=SCOPES, descriptors=DESCRIPTORS, descriptor_columns=["count", "stride_bytes", "usage_flags"],
                usage_evidence=("Raw usage is taken from the CreateGPUBuffer argument. Typed usage follows the "
                                "read-only CreateShaderBuffer contract. Count and stride are read from the "
                                "returned GPUBuffer descriptor for every sample."))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path, help="fixed-matrix run directory containing the four case folders")
    args = parser.parse_args()
    evidence = audit(args.run)
    saved = json.loads((args.run / "buffer-audit.json").read_bytes())
    if json.loads(json.dumps(evidence)) != saved:
        raise ValueError("recomputed results differ from buffer-audit.json")
    print(json.dumps(evidence, indent=2))
    return int(not evidence["passed"])


if __name__ == "__main__":
    raise SystemExit(main())
