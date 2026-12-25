#!/usr/bin/env python3
"""Run the MAT-07 Mesh3D upload-wait comparison through TestViewportGraphs."""
import argparse
from collections import defaultdict
import csv
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

from check_mesh_views import BUILD, ROOT, instrument
from profile_graph_submission import FRAMES


TEST = "TestViewportGraphs"
FIXTURES = ROOT / "Test/Fixtures/MeshPressure"
SIZES = {"vulkan": 10_000, "d3d12": 1_000}
BUFFER_AUDIT_VERSION = 2
POOL_STRATEGIES = {"exclusive": "0", "pooled": "1"}
POOL_AUDIT_LOG = "pool-audit.log"
TIMEOUT = 1_500
COUNTS = "frame raw typed draws typedDraws idle returned commit status error submissions allocated".split()
NO_RESULT = -1
# GraphStatus::Success and GraphError::None in GraphSubmission.h.
GRAPH_SUCCESS = 3
GRAPH_NO_ERROR = 0
STAGES = "setup sync collect snapshot prepare schedule execute wait publish group batches rast release".split()
FINE_STAGES = "create bind call batch rast".split()
RELEASE_STEPS = [
    "1/4 参数结构表面对象", "2/4 纹理表面对象", "3/4 图 → 离屏目标",
    "4/4 后端表面对象", "释放完成",
]
DIAGNOSTICS = (
    "vulkanlinearmemorymanager:", "allocuploadstagingbuffer failed", "validation error:", "vuid-",
    "sync-hazard", "d3d12 error", "graph failed", "mesh3d upload failed", "shader binding:", "tick 抛异常",
    "解析托管入口 shutdown 失败",
)
FATAL = ("fatal error", "fatal exception", "unhandled error", "unhandled exception", "accessviolationexception")
DRAW = re.compile(r"typedUploads=(\d+) typedDraws=(\d+) legacyDraws=(\d+)")
EVENT = re.compile(r"\[cpu-event\] (\d+),(\d+),(\w+),(\d+),(\d+)")
PIXELS = re.compile(r"\[cpu-pixels\] (\d+)")
STEP = "[托管侧 关闭顺序] "
SHUTDOWN = re.compile(r"\[CSharpHost\] 托管 Shutdown 返回 (-?\d+)")


def prepare(work, binaries, fine, buffer_audit=False):
    project = work / "project"
    shutil.copytree(ROOT / "Samples/Mesh3D", project, ignore=shutil.ignore_patterns(
        "bin", "obj", "CAAssets*", ".cascaded", ".vs"))
    game = project / "CAResources/Game"
    shutil.copyfile(FIXTURES / "MeshPressure.cs", game / "MeshPressure.cs")
    instrument(game / "Ecs/MeshViews.cs", [
        ("Sync(scene, generation);", "Sync(scene, generation); MeshPressure.Mark(MeshPressure.Stage.Sync);"),
        ("Collect(scene, result);", "Collect(scene, result); MeshPressure.Mark(MeshPressure.Stage.Collect);"),
    ])
    renderer = game / "SceneRenderer.cs"
    instrument(renderer, [
        ("var scene = frame.GetSceneSnapshot();", "var scene = MeshPressure.Start(frame.GetSceneSnapshot());"),
        ("var draws = Snapshot(", "MeshPressure.Mark(MeshPressure.Stage.Setup); var draws = Snapshot("),
        ("if (diagnostic.Length != 0)", """MeshPressure.Mark(MeshPressure.Stage.Snapshot);
            MeshPressure.Draws = draws.Count;
            if (diagnostic.Length != 0)"""),
        ("if (writes.Count > 0 || typedWrites.Count > 0)", """MeshPressure.RawUploads = writes.Count;
                MeshPressure.TypedUploads = typedWrites.Count;
                MeshPressure.Mark(MeshPressure.Stage.Prepare);
                if (writes.Count > 0 || typedWrites.Count > 0)"""),
        ("var outcome = frame.Device.ExecuteGraphWithResult(upload);", """MeshPressure.Mark(MeshPressure.Stage.Schedule);
                    var outcome = frame.Device.ExecuteGraphWithResult(upload);
                    MeshPressure.Returned = 1;
                    MeshPressure.Status = (int)outcome.status;
                    MeshPressure.Error = (int)outcome.error;
                    MeshPressure.Submissions = outcome.submissions;
                    MeshPressure.Mark(MeshPressure.Stage.Execute);"""),
        ("foreach (var write in typedWrites) write.Commit();", """if (MeshPressure.Wait)
                    {
                        frame.Device.WaitIdle();
                        MeshPressure.Idle = 1;
                    }
                    MeshPressure.Mark(MeshPressure.Stage.Wait);
                    foreach (var write in typedWrites) write.Commit();"""),
        ("foreach (var write in writes) write.Replaced?.Dispose();",
         "foreach (var write in writes) write.Replaced?.Dispose();\n                    MeshPressure.Committed = 1;"),
        ("AddView(frame, draws, typedWrites.Count);",
         "MeshPressure.Mark(MeshPressure.Stage.Publish);\n            AddView(frame, draws, typedWrites.Count);"),
        ("ReleaseUnused(used);", "ReleaseUnused(used); MeshPressure.End();"),
        ("const string blockName = SceneColor.SceneParameters.Name;",
         "MeshPressure.Mark(MeshPressure.Stage.Group); const string blockName = SceneColor.SceneParameters.Name;"),
        ("graph.Rast(pass);", """MeshPressure.TypedDraws = typedDraws;
                MeshPressure.Mark(MeshPressure.Stage.Batches);
                graph.Rast(pass);
                MeshPressure.Mark(MeshPressure.Stage.Rast);"""),
    ])
    if fine:
        shutil.copyfile(FIXTURES / "MeshPressureTiming.cs", game / "MeshPressureTiming.cs")
        instrument(renderer, [
            ("var scene = SceneParams.Create(frame.Device, binding.Type.Library);", """MeshPressureTiming.Start();
                            var scene = SceneParams.Create(frame.Device, binding.Type.Library);
                            MeshPressureTiming.Mark(MeshPressureTiming.Stage.Create);"""),
            ("var call = DrawCall.New()", "MeshPressureTiming.Mark(MeshPressureTiming.Stage.Bind); var call = DrawCall.New()"),
            ("pass.Batch(DrawCallBatch.New()", "MeshPressureTiming.Mark(MeshPressureTiming.Stage.Call); pass.Batch(DrawCallBatch.New()"),
            ('VertexStream("vertices", layout).DrawCall(call));',
             'VertexStream("vertices", layout).DrawCall(call)); MeshPressureTiming.Mark(MeshPressureTiming.Stage.Batch);'),
            ("graph.Rast(pass);", """MeshPressureTiming.Start();
                graph.Rast(pass);
                MeshPressureTiming.Mark(MeshPressureTiming.Stage.Rast);"""),
            ("MeshPressure.End();", "MeshPressure.End(); MeshPressureTiming.End();"),
        ])
    if buffer_audit:
        shutil.copyfile(FIXTURES / "MeshBufferAudit.cs", game / "MeshBufferAudit.cs")
        instrument(renderer, [
            ("var buffer = frame.Device.CreateGPUBuffer(usage | EBufferUsage.eDataDst, (ulong)bytes.Length / stride, stride);",
             """var begin = System.Diagnostics.Stopwatch.GetTimestamp();
                    var buffer = frame.Device.CreateGPUBuffer(usage | EBufferUsage.eDataDst, (ulong)bytes.Length / stride, stride);
                    var ticks = System.Diagnostics.Stopwatch.GetTimestamp() - begin;
                    MeshBufferAudit.Record(usage switch
                    {
                        EBufferUsage.eVertexBuffer => MeshBufferAudit.Kind.Vertex,
                        EBufferUsage.eIndexBuffer => MeshBufferAudit.Kind.Index,
                        _ => throw new InvalidOperationException($"Unexpected raw buffer usage: {usage}")
                    }, ticks, buffer, (int)(usage | EBufferUsage.eDataDst));"""),
            ("entry = new TypedEntry<T>(create(frame.Device, key.Type.Library, 1));",
             """var begin = System.Diagnostics.Stopwatch.GetTimestamp();
                    var buffer = create(frame.Device, key.Type.Library, 1);
                    var ticks = System.Diagnostics.Stopwatch.GetTimestamp() - begin;
                    MeshBufferAudit.Record(typeof(T) == typeof(CameraData) ? MeshBufferAudit.Kind.Camera :
                        typeof(T) == typeof(SceneObject) ? MeshBufferAudit.Kind.Object :
                        throw new InvalidOperationException($"Unexpected typed buffer: {typeof(T)}"), ticks, buffer.Resource,
                        (int)(EBufferUsage.eStructuredBuffer | EBufferUsage.eDataDst));
                    entry = new TypedEntry<T>(buffer);"""),
            ("MeshPressureTiming.End();", "MeshPressureTiming.End(); MeshBufferAudit.End();"),
        ])
    assembly = work / "dll/GameScripts.dll"
    command = [
        "dotnet", "build", str(project / "Scripting/Game/Cascaded.Game.csproj"), "-c", "Release",
        "--disable-build-servers", "--artifacts-path", str(work / "build"), "-o", str(assembly.parent),
        f"-p:GameHostAssembly={binaries / 'Scripting.Managed.dll'}",
        f"-p:EngineRoot={ROOT}", "-p:MeshEcs=true", "-p:NuGetAudit=false",
    ]
    (work / "build-command.json").write_text(json.dumps(command, indent=2) + "\n", encoding="utf-8")
    with (work / "build.log").open("wb") as log:
        subprocess.run(command, check=True, stdout=log, stderr=subprocess.STDOUT)
    return assembly.resolve(strict=True)


def background_hash(color):
    value = 1_469_598_103_934_665_603
    for byte in bytes(color) * (320 * 240):
        value = ((value ^ byte) * 1_099_511_628_211) & 0xFFFFFFFFFFFFFFFF
    return value


def typed_uploads(frame, objects):
    if frame == 0:
        return objects + 1
    if frame in (71, 72):
        return 1
    # Frame 87 repeats the same position as 37. The position first changes on 88.
    if 21 <= frame <= 37 or 39 <= frame <= 70 or 88 <= frame <= 102:
        return objects
    return 0


def phase(frame):
    if 8 <= frame <= 20 or 73 <= frame <= 86:
        return "static"
    if 23 <= frame <= 36 or 89 <= frame <= 102:
        return "motion"
    # Preserve the historical label for changes to the one shared material.
    if 41 <= frame <= 54:
        return "one"
    if 57 <= frame <= 70:
        return "all"
    if frame in (71, 72):
        return "single-entity"
    return "other"


def read_log(work):
    events, draws, pixels, steps, shutdowns, diagnostics = defaultdict(list), [], [], [], [], []
    fatal = False
    host = work / "host.log"
    shutdown_line = None
    step_lines = []
    for path in (host, *sorted((work / "test_output").glob(f"{TEST}*.log"))):
        if not path.is_file():
            continue
        with path.open(encoding="utf-8", errors="replace") as stream:
            for line_number, line in enumerate(stream, start=1):
                if path == host:
                    if line.startswith(STEP):
                        steps.append(line[len(STEP):].strip())
                        step_lines.append(line_number)
                    if match := SHUTDOWN.search(line):
                        shutdowns.append(int(match[1]))
                        shutdown_line = line_number
                if "[cpu-event]" in line and (match := EVENT.search(line)):
                    frame, thread, name, start, end = match.groups()
                    events[int(frame)].append((int(thread), name, int(start), int(end)))
                if "[cpu-pixels]" in line and (match := PIXELS.search(line)):
                    pixels.append(int(match[1]))
                if "probe=mesh-parameters" in line and (match := DRAW.search(line)):
                    draws.append(tuple(map(int, match.groups())))
                folded = line.lower()
                fatal_line = any(marker in folded for marker in FATAL)
                if (fatal_line or any(marker in folded for marker in DIAGNOSTICS)
                        or ("shutdown" in folded and "抛异常" in folded)):
                    if len(diagnostics) < 20:
                        diagnostics.append(f"{path.name}:{line_number}: {line.strip()[:400]}")
                    fatal |= fatal_line
    ordered = shutdown_line is not None and all(position < shutdown_line for position in step_lines)
    return events, draws, pixels, steps, shutdowns, ordered, diagnostics, fatal


def read_frames(path, fields):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        table = csv.DictReader(stream)
        if not set(fields).issubset(table.fieldnames or ()):
            raise ValueError(f"{path.name} lacks required columns")
        data = [{field: int(row[field]) for field in fields} for row in table]
    if [row["frame"] for row in data] != list(range(len(FRAMES))):
        raise ValueError(f"{path.name} must contain frames 0 through {len(FRAMES) - 1} in order")
    return data


def check_frames(work, objects, wait, fine, events, draws):
    path = work / "rows.csv"
    rows = read_frames(path, COUNTS + STAGES)
    frequency = int(path.with_suffix(".csv.freq").read_text(encoding="utf-8"))
    if frequency <= 0:
        raise ValueError(f"invalid Stopwatch frequency: {frequency}")
    if len(draws) != len(FRAMES) or sorted(events) != list(range(len(FRAMES))):
        raise ValueError(f"expected {len(FRAMES)} draw and trace records, got {len(draws)} and {len(events)}")
    fine_rows = []
    if fine:
        fine_fields = ["frame", "tid", "g0", "g1", "g2"] + [
            prefix + name for prefix in ("", "b", "n") for name in FINE_STAGES]
        fine_rows = read_frames(path.with_suffix(".csv.fine"), fine_fields)
    result = []
    for frame, (row, planned, drawn) in enumerate(zip(rows, FRAMES, draws)):
        raw, typed = 2 if frame == 0 else 0, typed_uploads(frame, objects)
        upload = int(raw + typed > 0)
        expected = dict(raw=raw, typed=typed, draws=objects, typedDraws=objects,
                        idle=int(wait) * upload, returned=upload, commit=upload,
                        status=GRAPH_SUCCESS if upload else NO_RESULT,
                        error=GRAPH_NO_ERROR if upload else NO_RESULT)
        wrong = {key: (row[key], value) for key, value in expected.items() if row[key] != value}
        submissions = row["submissions"]
        if (upload and submissions < 1) or (not upload and submissions != 0):
            wrong["submissions"] = (submissions, "positive" if upload else 0)
        if wrong or drawn != (typed, objects, 0):
            raise ValueError(f"frame {frame}: wrong counters {wrong} or renderer draw report {drawn}")
        samples = events[frame]
        clock = [(start, end) for _, name, start, end in samples if name == planned]
        if len(clock) != 1 or clock[0][1] <= clock[0][0]:
            raise ValueError(f"frame {frame}: invalid {planned} tick trace")
        traced = planned != "pairedOff"
        if not traced and len(samples) != 1:
            raise ValueError(f"frame {frame}: pairedOff unexpectedly contains graph events")
        roles = [(name, start, end) for _, name, start, end in samples if name in ("main", "upload", "idle")]
        if traced and frame not in (0, 103, 104):
            expected_roles = ["upload"] * upload + ["idle"] * row["idle"] + ["main"]
            if [name for name, _, _ in roles] != expected_roles:
                raise ValueError(f"frame {frame}: unexpected graph submission order {roles}")
        if min(row[name] for name in STAGES + ["allocated"]) < 0:
            raise ValueError(f"frame {frame}: negative managed timing or allocation")
        data = {key: row[key] for key in COUNTS}
        data.update(phase=phase(frame), trace=int(traced), tick_ms=(clock[0][1] - clock[0][0]) / 1e6)
        data.update({f"{key}_ms": row[key] * 1000 / frequency for key in STAGES})
        for role in ("upload", "idle", "main"):
            data[f"native_{role}_ms"] = sum(end - start for name, start, end in roles if name == role) / 1e6 if traced else ""
        if fine_rows:
            detail = fine_rows[frame]
            fine_counts = [detail["n" + name] for name in FINE_STAGES]
            if fine_counts != [objects, objects, objects, objects, 1]:
                raise ValueError(f"frame {frame}: unexpected fine timing operation counts {fine_counts}")
            data.update({f"fine_{name}_ms": detail[name] * 1000 / frequency for name in FINE_STAGES})
            data.update({f"fine_{name}_bytes": detail["b" + name] for name in FINE_STAGES})
            data.update({key: detail[key] for key in ("tid", "g0", "g1", "g2")})
        result.append(data)
    return result


def inspect_result(work, returncode, objects, wait, *, timed_out=False, fine=False, captured_frames=None):
    errors = []
    outer_exit_hex = f"0x{returncode & 0xFFFFFFFF:08X}" if returncode is not None else None
    if timed_out:
        errors.append(f"host exceeded {TIMEOUT} seconds")
    elif returncode != 0:
        errors.append(f"outer host exit {outer_exit_hex or 'unavailable'}")

    report_path = work / "report.json"
    report = None
    report_state = "missing"
    if report_path.is_file() and report_path.stat().st_size:
        report_state = "invalid"
        try:
            report = json.loads(report_path.read_bytes())
            if (isinstance(report, list) and len(report) == 1 and isinstance(report[0], dict)
                    and report[0].get("name") == TEST):
                report_state = "pass" if report[0].get("status") == "pass" and report[0].get("exit_code") == 0 else "failed"
        except (ValueError, UnicodeError) as error:
            errors.append(f"failed to parse report.json: {error}")
    if report_state != "pass":
        errors.append(f"expected one passing {TEST} report with inner exit 0, got {report_state}")

    events, draws, pixels, steps, shutdowns, ordered, diagnostics, fatal = read_log(work)
    if steps != RELEASE_STEPS or shutdowns != [0] or not ordered:
        errors.append(f"unexpected managed release order or Shutdown result: {steps!r}, {shutdowns!r}")
    errors.extend(diagnostics)
    pixel_hash = None
    if len(pixels) == 1 and pixels[0] not in {
        background_hash((0, 0, 255, 255)), background_hash((255, 0, 0, 255)),
    }:
        pixel_hash = pixels[0]
    else:
        errors.append(f"frame 37 must have exactly one readback distinct from pure background, got {pixels}")

    frame_count = None
    try:
        frames = check_frames(work, objects, wait, fine, events, draws)
        frame_count = len(frames)
        if captured_frames is None:
            with (work / "timings.csv").open("w", encoding="utf-8", newline="") as stream:
                writer = csv.DictWriter(stream, frames[0].keys())
                writer.writeheader()
                writer.writerows(frames)
        else:
            captured_frames.extend(frames)
    except (OSError, KeyError, TypeError, ValueError, csv.Error) as error:
        errors.append(f"frame evidence: {error}")

    if timed_out:
        status = "timeout"
    elif fatal or (returncode is not None and returncode & 0xC0000000 == 0xC0000000):
        status = "crash"
    elif returncode != 0:
        status = "process-failure"
    elif report_state != "pass":
        status = f"{report_state}-report"
    else:
        status = "invalid-evidence" if errors else "pass"
    return dict(status=status, outer_exit=returncode, outer_exit_hex=outer_exit_hex,
                report_state=report_state, report=report, release_steps=steps, shutdown_results=shutdowns,
                frames=frame_count, capture_frame=37, pixel_hash=pixel_hash, errors=errors)


def write_json(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def case_name(backend, wait, strategy=None):
    allocation = f"-{strategy}" if strategy else ""
    return f"{backend}{allocation}-{'wait' if wait else 'skip-wait'}"


def run(work, binaries, assembly, backend, objects, wait, fine, buffer_audit=False, strategy=None):
    work.mkdir()
    changed_env = dict(
        CASCADED_GAME_ASSEMBLY=str(assembly), CASCADED_EDITOR="0", CASCADED_PIPELINE_PROBE="1",
        CASCADED_TEST_OFFSCREEN="1", CASCADED_TEST_VIEWPORT_PROJECT="Mesh3D", CASCADED_TEST_VIEWPORT_PURPOSE="game",
        CASCADED_SUBMISSION_PROBE="on", CASCADED_MESH_PRESSURE_CSV=str(work / "rows.csv"),
        CASCADED_MESH_PRESSURE_OBJECTS=str(objects), CASCADED_MESH_PRESSURE_WAIT=str(int(wait)),
    )
    if buffer_audit:
        changed_env["CASCADED_GPU_MEMORY_STATS"] = "0"
    if strategy:
        changed_env.update(CASCADED_D3D12_BUFFER_POOL=POOL_STRATEGIES[strategy],
                           CASCADED_POOL_AUDIT=str(work / POOL_AUDIT_LOG))
    env = {key: value for key, value in os.environ.items() if not key.startswith(("CASCADED_", "TRACY_"))}
    env.update(changed_env)
    command = [str(binaries / "GPUBackendTester.exe"), "--backend", backend, "--test", TEST,
               "--headless", "1", "--report", "report.json"]
    config = dict(backend=backend, objects=objects, wait=wait, timing="fine" if fine else "coarse",
                  timeout_seconds=TIMEOUT, command=command, environment=changed_env)
    if buffer_audit:
        config.update(buffer_audit_version=BUFFER_AUDIT_VERSION, strategy=strategy)
    write_json(work / "config.json", config)
    print(f"{case_name(backend, wait, strategy)}: {objects} objects, {work}", flush=True)
    start = time.monotonic()
    returncode = None
    timed_out = False
    with (work / "host.log").open("wb") as log:
        try:
            returncode = subprocess.run(command, env=env, cwd=work, stdout=log, stderr=subprocess.STDOUT,
                                        timeout=TIMEOUT).returncode
        except subprocess.TimeoutExpired:
            timed_out = True
    elapsed = round(time.monotonic() - start, 3)
    if buffer_audit:
        config.update(outer_exit=returncode, timed_out=timed_out)
        write_json(work / "config.json", config)
    result = inspect_result(work, returncode, objects, wait, timed_out=timed_out, fine=fine)
    result.update(config, elapsed_seconds=elapsed)
    write_json(work / "result.json", result)
    print(f"  {result['status']}, exit {result['outer_exit_hex']}, {elapsed}s, "
          f"frames {result['frames']}, pixel hash {result['pixel_hash']}", flush=True)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=BUILD, help="engine build containing bin/GPUBackendTester.exe")
    parser.add_argument("--results", type=Path, default=ROOT / "tmp/mesh-pressure", help="parent of a fresh evidence directory")
    parser.add_argument("--backend", choices=SIZES, help="run only the selected backend")
    parser.add_argument("--objects", type=int, help="override object count for a profiling comparison")
    parser.add_argument("--fine", action="store_true", help="also sample per-object parameter and batch operations")
    parser.add_argument("--buffer-audit", action="store_true",
                        help="audit persistent buffer creation and compare both D3D12 allocation strategies")
    args = parser.parse_args()
    if args.objects is not None and args.objects <= 0:
        parser.error("--objects must be positive")
    if args.buffer_audit and (not args.fine or args.objects != 1000 or args.backend):
        parser.error("--buffer-audit requires --objects 1000 --fine and both backends")
    binaries = args.build_dir.resolve() / "bin"
    for file in ("GPUBackendTester.exe", "Scripting.Managed.dll"):
        if not (binaries / file).is_file():
            parser.error(f"missing engine build input {binaries / file}")
    results = args.results.resolve()
    results.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="run-", dir=results))
    print(f"Mesh3D pressure evidence: {work}", flush=True)
    assembly = prepare(work, binaries, args.fine, args.buffer_audit)
    comparisons = []
    for backend in [args.backend] if args.backend else SIZES:
        objects = args.objects or SIZES[backend]
        strategies = POOL_STRATEGIES if args.buffer_audit and backend == "d3d12" else (None,)
        for strategy in strategies:
            pair = [run(work / case_name(backend, wait, strategy), binaries, assembly, backend, objects,
                        wait, args.fine, args.buffer_audit, strategy) for wait in (True, False)]
            hashes = [case["pixel_hash"] for case in pair]
            same_pixels = None if None in hashes else hashes[0] == hashes[1]
            passed = all(case["status"] == "pass" for case in pair) and same_pixels is True
            comparison = dict(backend=backend, objects=objects, passed=passed, same_pixels=same_pixels, cases=pair)
            if strategy:
                comparison["strategy"] = strategy
            comparisons.append(comparison)
            label = f"{backend} {strategy}" if strategy else backend
            print(f"{label} {'PASS' if passed else 'FAIL'} (frame 37 readback match: {same_pixels})", flush=True)
            write_json(work / "summary.json", comparisons)
    if args.buffer_audit:
        from mesh_buffer_audit import audit
        evidence = audit(work, version=BUFFER_AUDIT_VERSION)
        write_json(work / "buffer-audit.json", evidence)
        print(f"Buffer audit {'PASS' if evidence['passed'] else 'FAIL'}: {work / 'buffer-audit.json'}", flush=True)
        return int(not evidence["passed"])
    return int(not all(comparison["passed"] for comparison in comparisons))


if __name__ == "__main__":
    raise SystemExit(main())
