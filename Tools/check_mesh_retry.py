#!/usr/bin/env python3
"""Check Mesh3D upload rejection and retry through the real offscreen viewport on both backends."""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from check_mesh_pressure import (BUILD, FIXTURES, FRAMES, RELEASE_STEPS, ROOT, TEST,
                                 background_hash, instrument, read_log, write_json)


BACKENDS = ("vulkan", "d3d12")
CONTROLLED = {
    "partial": ("Partial", "Submit", 1),
    "unknown": ("Unknown", "Unknown", 0),
    "device-lost": ("DeviceLost", "DeviceLost", 0),
    "empty": ("Empty", "None", 0),
}
MODES = ("white", "red", "reject", "first-reject", "camera-static", "camera", "camera-reject", "changes", *CONTROLLED)
REJECT_FRAME = {"reject": 34, "first-reject": 0, "camera-reject": 34}
REJECTION = "Shader binding: Missing shader block Project::sceneParams"
REJECTED = ("Rejected", "Validation", 0)
DIAGNOSTIC = "Mesh3D upload failed: "
ISOLATION = "; renderer requires recreation"
TIMEOUT = 300


def prepare(work, binaries):
    project = work / "project"
    shutil.copytree(ROOT / "Samples/Mesh3D", project, ignore=shutil.ignore_patterns(
        "bin", "obj", "CAAssets*", ".cascaded", ".vs"))
    game = project / "CAResources/Game"
    shutil.copyfile(FIXTURES / "MeshRetry.cs", game / "MeshRetry.cs")
    instrument(game / "SceneRenderer.cs", [
        ("public bool Render(ViewportFrame frame)", """public bool Render(ViewportFrame frame)
        {
            if (MeshRetry.Bootstrapping) return RenderObserved(frame);
            MeshRetry.Begin(this);
            return MeshRetry.End(frame, RenderObserved(frame), GeometryUploads);
        }

        private bool RenderObserved(ViewportFrame frame)"""),
        ("var scene = frame.GetSceneSnapshot();", "var scene = MeshRetry.Input ?? frame.GetSceneSnapshot();"),
        ("SceneRuntime.SelectedCameraId is string id", "MeshRetry.CameraId(SceneRuntime.SelectedCameraId) is string id"),
        ("Update(frame, draws, view.ViewProjection(frame.Width, frame.Height))",
         "Update(frame, draws, MeshRetry.ObserveMatrix(view.ViewProjection(frame.Width, frame.Height)))"),
        ("frame.Diagnostic = failure;", "frame.Diagnostic = MeshRetry.Diagnose(failure);"),
        ("frame.Diagnostic = uploadFailure ?? diagnostic;", "frame.Diagnostic = MeshRetry.Diagnose(uploadFailure ?? diagnostic);"),
        ("if (writes.Count > 0 || typedWrites.Count > 0)",
         "MeshRetry.Plan(writes.Count, typedWrites.Count);\n                if (writes.Count > 0 || typedWrites.Count > 0)"),
        ("foreach (var write in writes)\n                        upload.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(write.Entry.Buffer), write.Bytes, 0, true);",
         """foreach (var write in writes)
                    {
                        upload.ScheduleData(Gfx.BufferHandle.FromGPUBuffer(write.Entry.Buffer), write.Bytes, 0, true);
                        MeshRetry.RecordRaw(write.Geometry, write.Key.Slot.StartsWith("indices:", StringComparison.Ordinal), write.Bytes.Length);
                    }"""),
        ("var outcome = frame.Device.ExecuteGraphWithResult(upload);",
         "var outcome = MeshRetry.Submit(frame.Device, upload, draws[0].Shader);"),
        ("mesh.Vertices.ImmutableMesh = mesh.VertexData;",
         "mesh.Vertices.ImmutableMesh = mesh.VertexData; MeshRetry.PublishVertices();"),
        ("mesh.Indices.ImmutableMesh = mesh.IndexData;",
         "mesh.Indices.ImmutableMesh = mesh.IndexData; MeshRetry.PublishIndices();"),
        ("pending.Clear();", "pending.Clear(); MeshRetry.Publish();"),
        ("graph.Rast(pass);", "graph.Rast(pass); MeshRetry.Draw(draws.Count, typedDraws);"),
    ])
    assembly = work / "dll/GameScripts.dll"
    command = [
        "dotnet", "build", str(project / "Scripting/Game/Cascaded.Game.csproj"), "-c", "Release",
        "--disable-build-servers", "--artifacts-path", str(work / "build"), "-o", str(assembly.parent),
        f"-p:GameHostAssembly={binaries / 'Scripting.Managed.dll'}", f"-p:EngineRoot={ROOT}",
        "-p:MeshEcs=true", "-p:NuGetAudit=false",
    ]
    write_json(work / "build-command.json", command)
    with (work / "build.log").open("wb") as log:
        subprocess.run(command, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=TIMEOUT)
    return assembly.resolve(strict=True)


def require(condition, message):
    if not condition:
        raise ValueError(message)


def expected(mode, frame):
    first_success = 1 if mode == "first-reject" else 0
    reject = REJECT_FRAME.get(mode) == frame
    controlled_fault = mode in CONTROLLED and frame == 34
    isolated = mode in CONTROLLED and frame > 34
    geometry = frame == 0 or (mode == "first-reject" and frame == 1)
    typed = 101 if geometry else 0
    camera_mode = mode in ("camera", "camera-reject")
    # The resize switches the perspective aspect ratio from 4:3 to 1:1.
    resize_projection = frame == 103 and mode in ("camera-static", "camera", "camera-reject")
    if resize_projection or (camera_mode and (frame == 34 or (mode == "camera-reject" and frame == 35))):
        typed = 1
    if (mode in ("red", "reject", "changes", *CONTROLLED) and frame == 34) or (mode == "reject" and frame == 35):
        typed = 100
    if mode == "changes" and frame in (31, 36):
        typed = 1 if frame == 31 else 100

    attempted = geometry or typed != 0
    rendered = not (reject or controlled_fault or isolated)
    published = attempted and rendered
    fault = REJECTED if reject else CONTROLLED[mode] if controlled_fault or isolated else None
    diagnostic = None if fault is None else DIAGNOSTIC + "/".join(map(str, fault))
    if controlled_fault or isolated:
        diagnostic += ISOLATION
    return dict(
        InputRed=frame >= 34 and (mode in ("red", "reject", "changes") or (mode in CONTROLLED and frame < 36)),
        Raw=2 * int(geometry), Typed=typed, Attempts=int(attempted), NativeCalls=int(attempted and not controlled_fault),
        VertexWrites=int(geometry), IndexWrites=int(geometry), IndexCount=6 * int(geometry),
        VertexIdentities=int(geometry and published), IndexIdentities=int(geometry and published),
        Published=int(published), GeometryUploads=int(frame >= first_success),
        Draws=100 * int(rendered), TypedDraws=100 * int(rendered), Rendered=rendered,
        MatrixChanged=resize_projection or (camera_mode and frame == 34), Fallback=not rendered, Diagnostic=diagnostic,
    ), fault if attempted else None


def inspect_frames(work, mode, events, draws):
    with (work / "rows.jsonl").open(encoding="utf-8") as stream:
        rows = [json.loads(line) for line in stream]
    require([row["Frame"] for row in rows] == list(range(len(FRAMES))), "expected 105 ordered renderer rows")
    require(sorted(events) == list(range(len(FRAMES))), "missing native frame events")
    expected_draws = []
    for row, phase in zip(rows, FRAMES):
        frame = row["Frame"]
        counts, failure_outcome = expected(mode, frame)
        wrong = {name: (row[name], want) for name, want in counts.items() if row[name] != want}
        require(not wrong, f"frame {frame} unexpected renderer evidence (actual, expected): {wrong}")
        outcome = row["Status"], row["Error"], row["Submissions"]
        if counts["Published"]:
            require(outcome[:2] == ("Success", "None") and outcome[2] > 0,
                    f"frame {frame} batch published without accepted submissions: {outcome}")
        else:
            require(outcome == (failure_outcome or (None, None, 0)), f"frame {frame} unexpected outcome {outcome}")
        if counts["Rendered"]:
            expected_draws.append((counts["Typed"], 100, 0))

        durations = [(start, end) for _, name, start, end in events[frame] if name == phase]
        require(len(durations) == 1 and durations[0][0] < durations[0][1], f"frame {frame} lacks a complete {phase} tick")
        native = Counter(name for _, name, _, _ in events[frame])
        if phase == "pairedOff":
            require(native == {phase: 1}, f"frame {frame} unexpectedly traced")
        elif frame not in (0, 103, 104):
            require(native["validate"] == 1 + counts["NativeCalls"] and native["idle"] == 0,
                    f"frame {frame} unexpected native graph count or explicit idle: {native}")
            if not counts["Rendered"]:
                # The invalid raster upload can carry the same native label as the clear-only main graph.
                require(native["deferredSubmit"] == 1,
                        f"frame {frame} should only submit the fallback graph, got {native}")
    require(draws == expected_draws, "production draw log does not match the renderer observations")
    return len(rows)


def inspect(work, mode, exit_code):
    errors = []
    report = None
    if exit_code != 0:
        errors.append(f"expected outer exit 0, got {exit_code if exit_code is not None else 'timeout'}")
    try:
        report = json.loads((work / "report.json").read_bytes())
        require(isinstance(report, list) and len(report) == 1, "expected one inner test report")
        require(report[0].get("name") == TEST and report[0].get("status") == "pass" and report[0].get("exit_code") == 0,
                "expected one passing inner test with exit 0")
    except (OSError, ValueError, AttributeError) as error:
        errors.append(str(error))

    events, draws, pixels, steps, shutdowns, ordered, diagnostics, _ = read_log(work)
    expected_rejection = int(mode in REJECT_FRAME)
    expected_failure = REJECTED if expected_rejection else CONTROLLED.get(mode)
    allowed = [REJECTION] if expected_rejection else []
    if expected_failure:
        message = DIAGNOSTIC + "/".join(map(str, expected_failure))
        allowed.append(message + ISOLATION if mode in CONTROLLED else message)
    errors.extend(line for line in diagnostics if not any(line.endswith(message) for message in allowed))
    log_path = work / "test_output" / f"{TEST}.log"
    native_log = log_path.read_text(encoding="utf-8", errors="replace") if log_path.is_file() else ""
    rejection_lines = [line for line in native_log.splitlines() if REJECTION in line]
    if len(rejection_lines) != expected_rejection:
        errors.append(f"expected {expected_rejection} native validation rejections, got {rejection_lines!r}")
    if steps != RELEASE_STEPS or shutdowns != [0] or not ordered:
        errors.append(f"unexpected managed release order or shutdown result: {steps!r}, {shutdowns!r}")
    if re.findall(r"\[cpu-resize\] (\S+) (\S+)", native_log) != [("240x240", "240x240")]:
        errors.append("missing 240x240 resize and settle evidence")
    blue = {background_hash((0, 0, 255, 255)), background_hash((255, 0, 0, 255))}
    pixel_hash = pixels[0] if len(pixels) == 1 else None
    if pixel_hash is None or (pixel_hash in blue) != (mode in CONTROLLED):
        errors.append(f"unexpected frame 37 readback for {mode}: {pixels}")
    frames = None
    try:
        frames = inspect_frames(work, mode, events, draws)
    except (OSError, ValueError, KeyError, TypeError) as error:
        errors.append(str(error))
    return dict(passed=not errors, outer_exit=exit_code, report=report, release_steps=steps, shutdown_results=shutdowns,
                frames=frames, capture_frame=37, pixel_hash=pixel_hash, rejection_lines=rejection_lines, errors=errors)


def run(work, binaries, assembly, backend, mode):
    work.mkdir()
    changed_env = dict(
        CASCADED_GAME_ASSEMBLY=str(assembly), CASCADED_EDITOR="0", CASCADED_PIPELINE_PROBE="1",
        CASCADED_TEST_OFFSCREEN="1", CASCADED_TEST_VIEWPORT_PROJECT="Mesh3D", CASCADED_TEST_VIEWPORT_PURPOSE="game",
        CASCADED_SUBMISSION_PROBE="on", CASCADED_MESH_RETRY_ROWS=str(work / "rows.jsonl"), CASCADED_MESH_RETRY_MODE=mode,
    )
    env = {key: value for key, value in os.environ.items() if not key.startswith(("CASCADED_", "TRACY_"))}
    env.update(changed_env)
    command = [str(binaries / "GPUBackendTester.exe"), "--backend", backend, "--test", TEST,
               "--headless", "1", "--report", "report.json"]
    config = dict(backend=backend, mode=mode, controlled=mode in CONTROLLED, objects=100,
                  timeout_seconds=TIMEOUT, command=command, environment=changed_env)
    write_json(work / "config.json", config)
    print(f"{backend} {mode}: {work}", flush=True)
    with (work / "host.log").open("wb") as log:
        try:
            exit_code = subprocess.run(command, cwd=work, env=env, stdout=log, stderr=subprocess.STDOUT,
                                       timeout=TIMEOUT).returncode
        except subprocess.TimeoutExpired:
            exit_code = None
    result = inspect(work, mode, exit_code)
    result.update(config)
    write_json(work / "result.json", result)
    print(f"  {'PASS' if result['passed'] else 'FAIL'}, exit {exit_code}, frames {result['frames']}, hash {result['pixel_hash']}", flush=True)
    for error in result["errors"]:
        print(f"  {error}", flush=True)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=BUILD, help="engine build containing bin/GPUBackendTester.exe")
    parser.add_argument("--results", type=Path, default=ROOT / "tmp/mesh-retry", help="parent of a fresh evidence directory")
    parser.add_argument("--backend", choices=BACKENDS, help="run only the selected backend")
    args = parser.parse_args()
    binaries = args.build_dir.resolve() / "bin"
    for file in ("GPUBackendTester.exe", "Scripting.Managed.dll"):
        if not (binaries / file).is_file():
            parser.error(f"missing engine build input {binaries / file}")
    results = args.results.resolve()
    results.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="run-", dir=results))
    print(f"Mesh3D retry evidence: {work}", flush=True)
    assembly = prepare(work, binaries)
    summaries = []
    for backend in (args.backend,) if args.backend else BACKENDS:
        cases = {mode: run(work / f"{backend}-{mode}", binaries, assembly, backend, mode) for mode in MODES}
        hashes = {mode: case["pixel_hash"] for mode, case in cases.items()}
        comparisons = {
            "retry_matches_red": None not in (hashes["reject"], hashes["red"], hashes["white"]) and
            hashes["reject"] == hashes["red"] != hashes["white"],
            "first_retry_matches_white": hashes["white"] is not None and hashes["first-reject"] == hashes["white"],
            "camera_retry_matches_camera": None not in (hashes["camera-reject"], hashes["camera"], hashes["camera-static"]) and
            hashes["camera-reject"] == hashes["camera"] != hashes["camera-static"],
        }
        passed = all(case["passed"] for case in cases.values()) and all(comparisons.values())
        summaries.append(dict(backend=backend, passed=passed, comparisons=comparisons, cases=cases))
        print(f"{backend} {'PASS' if passed else 'FAIL'} {comparisons}", flush=True)
        write_json(work / "summary.json", summaries)
    return int(not all(summary["passed"] for summary in summaries))


if __name__ == "__main__":
    raise SystemExit(main())
