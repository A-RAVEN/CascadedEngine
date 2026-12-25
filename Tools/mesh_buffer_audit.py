#!/usr/bin/env python3
"""Recheck GM-02A or GM-06C Mesh3D evidence without running or building the engine."""
import argparse
from collections import Counter, defaultdict
import csv
import json
from pathlib import Path, PurePosixPath, PureWindowsPath
import re
from statistics import median

from check_mesh_pressure import BUFFER_AUDIT_VERSION, POOL_AUDIT_LOG, POOL_STRATEGIES, SIZES, TEST, case_name, inspect_result
from run_gpu_regression import check_records


DESCRIPTORS = {
    "Object": (1, 80, 34),
    "Camera": (1, 64, 34),
    "Vertex": (4, 24, 36),
    "Index": (6, 4, 40),
}
OBJECTS = 1000
POOL_PAGE_BYTES = 64 * 1024
POOL_ROW = re.compile(r"buffer ([0-9]+) ([0-9]+) ([0-9]+) ([0-9]+) ([0-9]+) ([01])")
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
        "Object": OBJECTS, "Camera": 1, "Vertex": 1, "Index": 1,
    }:
        raise ValueError("unexpected persistent buffer creation counts")
    return by_kind


def full_allocation(path, strategy):
    with path.with_name("rows.csv.buffers-v1").open(encoding="utf-8-sig", newline="") as stream:
        kinds = [row["kind"] for row in csv.DictReader(stream)]
    lines = path.read_text(encoding="ascii").splitlines()
    if len(lines) != 2 * len(kinds):
        raise ValueError(f"buffer inventory mismatch: {len(kinds)} caller rows, {len(lines)} native records")
    seen, pages, owners, objects = set(), {}, set(), []
    times = Counter()
    for index, kind in enumerate(kinds):
        intent, result = (line.split() for line in lines[2 * index:2 * index + 2])
        if intent[0] != "request" or result[0] != "result" or len(result) != 13:
            raise ValueError(f"missing native result for request {index + 1}")
        pool, generation, request, n, stride, usage = map(int, intent[1:])
        owners.add((pool, generation))
        if not pool or not generation or request != index + 1 or DESCRIPTORS[kind] != (n, stride, usage):
            raise ValueError(f"native request mismatch at {index + 1} ({kind})")
        serial, sid, page, base, size, reserved, allocated, pooled = map(int, result[1:9])
        reason = result[9]
        ns, actual_n, actual_stride = map(int, result[10:])
        compatible = usage == 34
        shared = compatible and strategy == "pooled"
        if (serial != request or sid <= 0 or page <= 0 or sid in seen or ns < 0 or
                (n, stride) != (actual_n, actual_stride) or reserved != size or size != stride * n or
                pooled != int(shared) or allocated < (POOL_PAGE_BYTES if shared else size)):
            raise ValueError(f"bad result for {kind} request {request}")
        seen.add(sid)
        times[kind] += ns
        if not shared:
            expected = "disabled" if compatible else "usage"
        elif page in pages:
            expected = "reuse"
        else:
            expected = "no_fit" if kind == "Object" and objects else "new_class"
        if (reason != expected or page in pages and (not shared or pages[page] != (kind, allocated)) or
                (kind != "Object" or not shared) and base):
            raise ValueError(f"wrong page or reason for {kind} request {request}")
        pages[page] = (kind, allocated)
        if kind == "Object":
            objects.append((sid, page, base, size, allocated, pooled))
    if len(owners) != 1:
        raise ValueError("mixed owner identities")
    return dict(object_inventory(strategy, objects), scene_requests=len(kinds), scene_resources=len(pages),
                scene_allocated_bytes=sum(pair[1] for pair in pages.values()), creation_ns=dict(times))


def read_pool_audit(path, strategy):
    # Historical v2 recorded only the object group.
    objects = []
    for line in path.read_text(encoding="ascii").splitlines():
        match = POOL_ROW.fullmatch(line)
        if not match:
            raise ValueError(f"{path.name}: malformed allocation record")
        objects.append(tuple(map(int, match.groups())))
    return object_inventory(strategy, objects)


def object_inventory(strategy, objects):
    pooled = strategy == "pooled"
    stride = DESCRIPTORS["Object"][1]
    capacity = POOL_PAGE_BYTES if pooled else stride
    slices = set()
    physical = {}
    for line_number, (identity, physical_id, base, size, allocated, is_pooled) in enumerate(objects, 1):
        if identity <= 0 or physical_id <= 0 or identity in slices:
            raise ValueError(f"object:{line_number}: missing physical identity or invalid slice identity")
        if is_pooled != pooled:
            raise ValueError(f"object:{line_number}: allocation does not use {strategy} storage")
        if size != stride or base % stride or base + size > capacity or allocated < capacity:
            raise ValueError(f"object:{line_number}: invalid slice bounds, alignment, or allocation size")
        slices.add(identity)
        page = physical.setdefault(physical_id, (allocated, []))
        if page[0] != allocated:
            raise ValueError(f"object:{line_number}: inconsistent allocation size for resource {physical_id}")
        page[1].append(base)
    if len(slices) != OBJECTS:
        raise ValueError(f"expected {OBJECTS} object buffer mappings, got {len(slices)}")
    slots = capacity // stride
    expected_resources = (OBJECTS + slots - 1) // slots
    if len(physical) != expected_resources:
        raise ValueError(f"expected {expected_resources} {strategy} physical resources, got {len(physical)}")
    resources = []
    for identity, (allocated, bases) in sorted(physical.items()):
        # Equal-length slices start at stride multiples, so an overlap implies a repeated base.
        if len(bases) != len(set(bases)):
            raise ValueError(f"overlapping live slices in physical resource {identity}")
        resources.append(dict(physical_id=identity, capacity_bytes=capacity, allocated_bytes=allocated,
                              object_count=len(bases), nonzero_offsets=sum(base != 0 for base in bases)))
    return dict(strategy=strategy, objects=len(slices), logical_bytes=len(slices) * stride,
                physical_resources=len(physical), allocated_bytes=sum(row["allocated_bytes"] for row in resources),
                resources=resources)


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


def check_pool_settings(config, folder, strategy):
    env = config["environment"]
    if config["strategy"] != strategy or env.get("CASCADED_GPU_MEMORY_STATS") != "0":
        raise ValueError("unexpected strategy or memory statistics setting")
    csv_text = env["CASCADED_MESH_PRESSURE_CSV"]
    csv_path = PureWindowsPath(csv_text)
    if not csv_path.is_absolute():
        csv_path = PurePosixPath(csv_text)
    if not csv_path.is_absolute() or csv_path.name != "rows.csv" or csv_path.parent.name != folder.name:
        raise ValueError("case CSV path does not identify the recorded case")
    if strategy:
        if (env.get("CASCADED_D3D12_BUFFER_POOL") != POOL_STRATEGIES[strategy] or
                env.get("CASCADED_POOL_AUDIT") != str(csv_path.with_name(POOL_AUDIT_LOG))):
            raise ValueError("case pool policy or native log path does not match the fixed matrix")
    elif "CASCADED_D3D12_BUFFER_POOL" in env or "CASCADED_POOL_AUDIT" in env:
        raise ValueError("Vulkan case specifies a D3D12 buffer policy or probe")


def inspect_case(root, backend, wait, version=1, strategy=None):
    folder = root / case_name(backend, wait, strategy)
    try:
        config = json.loads((folder / "config.json").read_text(encoding="utf-8"))
        expected = dict(backend=backend, wait=wait, timing="fine", objects=OBJECTS, buffer_audit_version=version)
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
                env.get("CASCADED_MESH_PRESSURE_OBJECTS") != str(OBJECTS) or
                env.get("CASCADED_GPU_MEMORY_STATS", "0") != "0" or
                "CASCADED_MESH_FIRST_FACE_ONLY" in env):
            raise ValueError("case command or environment does not match the fixed matrix")
        if version >= 2:
            check_pool_settings(config, folder, strategy)
        if (type(config["timed_out"]) is not bool or
                (config["outer_exit"] is not None and type(config["outer_exit"]) is not int) or
                (config["outer_exit"] is None) != config["timed_out"]):
            raise ValueError("case configuration has contradictory process exit evidence")
        frames = []
        result = inspect_result(folder, config["outer_exit"], OBJECTS, wait, timed_out=config["timed_out"],
                                fine=True, captured_frames=frames)
        if result["status"] != "pass":
            return result
        check_records(result["report"], [TEST])
        frequency = int((folder / "rows.csv.freq").read_text(encoding="utf-8"))
        result["phases"] = summarize_frames(frames, read_buffers(folder, frequency))
        if version >= 2:
            assembly = env["CASCADED_GAME_ASSEMBLY"]
            tester = config["command"][0]
            if not all(isinstance(path, str) and path for path in (assembly, tester)):
                raise ValueError("missing tester executable or managed fixture path")
            result["inputs"] = dict(tester=tester, assembly=assembly)
            result["submissions_by_frame"] = [row["submissions"] for row in frames]
            if strategy:
                reader = full_allocation if version >= 3 else read_pool_audit
                result["allocation"] = reader(folder / POOL_AUDIT_LOG, strategy)
        return result
    except (OSError, KeyError, TypeError, ValueError, csv.Error) as error:
        return dict(status="invalid-evidence", errors=[str(error)])


def case_pair(root, backend, version, strategy=None):
    wait = inspect_case(root, backend, True, version, strategy)
    skip = inspect_case(root, backend, False, version, strategy)
    hashes = [case.get("pixel_hash") for case in (wait, skip)]
    same_pixels = None if None in hashes else hashes[0] == hashes[1]
    result = dict(backend=backend, wait=wait, skip=skip, same_pixels=same_pixels,
                  passed=all(case["status"] == "pass" for case in (wait, skip)) and same_pixels is True)
    if strategy:
        result["strategy"] = strategy
    return result


def compare_strategies(exclusive, pooled, mode):
    hashes = [case.get("pixel_hash") for case in (exclusive, pooled)]
    same_pixels = None if None in hashes else hashes[0] == hashes[1]
    allocated = [case.get("allocation", {}).get("allocated_bytes") for case in (exclusive, pooled)]
    reduction = None if None in allocated else allocated[0] - allocated[1]
    return dict(wait=mode == "wait", capture_frame=37, exclusive_pixel_hash=hashes[0], pooled_pixel_hash=hashes[1],
                same_pixels=same_pixels, exclusive_allocated_bytes=allocated[0], pooled_allocated_bytes=allocated[1],
                allocation_reduction_bytes=reduction, passed=same_pixels is True and reduction is not None and reduction > 0)


def audit(root, *, version=1):
    if type(version) is not int or version not in (1, 2, BUFFER_AUDIT_VERSION):
        raise ValueError(f"unsupported Mesh3D buffer audit version: {version!r}")
    comparisons = []
    for backend in SIZES:
        strategies = POOL_STRATEGIES if version >= 2 and backend == "d3d12" else (None,)
        comparisons.extend(case_pair(root, backend, version, strategy) for strategy in strategies)
    result = dict(version=version, passed=all(row["passed"] for row in comparisons), comparisons=comparisons,
                  scopes=SCOPES, descriptors=DESCRIPTORS, descriptor_columns=["count", "stride_bytes", "usage_flags"],
                  usage_evidence=("Raw usage is taken from the CreateGPUBuffer argument. Typed usage follows the "
                                  "read-only CreateShaderBuffer contract. Count and stride are read from the "
                                  "returned GPUBuffer descriptor for every sample."))
    if version >= 2:
        d3d12 = {pair["strategy"]: pair for pair in comparisons if pair["backend"] == "d3d12"}
        across = [compare_strategies(d3d12["exclusive"][mode], d3d12["pooled"][mode], mode)
                  for mode in ("wait", "skip")]
        inputs = [pair[mode].get("inputs") for pair in comparisons for mode in ("wait", "skip")]
        same_inputs = None if None in inputs else all(item == inputs[0] for item in inputs)
        result.update(passed=result["passed"] and same_inputs is True and all(row["passed"] for row in across),
                      same_inputs=same_inputs, d3d12_strategy_comparisons=across,
                      allocation_evidence=("Native D3D12 probe records successful eligible object allocations. "
                                           "Allocated bytes are counted once per physical resource within each process."),
                      timing_scope="D3D12 creation timings include the native allocation probe in both strategies.")
    if version >= 3:
        result["allocation_evidence"] = "Native request and result pairs for all scene buffers, with Object costs also reported separately."
        for mode in ("wait", "skip"):
            before, after = [d3d12[k][mode].get("allocation", {}).get("scene_allocated_bytes")
                             for k in ("exclusive", "pooled")]
            if before is None or after is None or not 0 < after < before:
                result["passed"] = False
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path, help="fixed-matrix run directory containing buffer-audit.json and its case folders")
    args = parser.parse_args()
    saved = json.loads((args.run / "buffer-audit.json").read_bytes())
    evidence = audit(args.run, version=saved["version"])
    if json.loads(json.dumps(evidence)) != saved:
        raise ValueError("recomputed results differ from buffer-audit.json")
    print(json.dumps(evidence, indent=2))
    return int(not evidence["passed"])


if __name__ == "__main__":
    raise SystemExit(main())
