#!/usr/bin/env python3
"""Reproducible zero-focus-steal editor frame-pacing & CAPF attribution harness (PERF-01).

Pure Python standard library. Launches `CascadedEditor.exe --background-input`
with `CASCADED_EDITOR_SLOW_FRAME_MS=0.001` (satisfies `Editor/Main.cpp` `value > 0.0`
so EVERY frame emits its 5-stage timing without threshold truncation) plus
`Profiler_Builtin.dll` (`profiler.start` / `profiler.stop` via `CLI-01` CommandBus).

Supports:
  - Single-scenario capture (`--project`, `--backend`, `--duration-s`, `--cef-url`,
    `--reload-file`, `--play-mode-reload`)
  - Full 3-group controlled comparison matrix (`--matrix`):
      1. Empty project vs Samples/PhysicsSandbox3D (Vulkan & D3D12)
      2. CEF assets.html vs CASCADED_CEF_PANEL_URL=about:blank
      3. Idle steady-state vs live .cs hot-reload & play-mode .cs save
"""
from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wintypes
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from typing import Any

sys.dont_write_bytecode = True

for _stream in (sys.stdout, sys.stderr):
    if hasattr(_stream, "reconfigure"):
        _stream.reconfigure(encoding="utf-8", errors="replace")

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOLS_DIR = REPO_ROOT / "Tools"
sys.path.insert(0, str(TOOLS_DIR))
import cascaded  # noqa: E402
import profiler_cli  # noqa: E402

SLOW_FRAME_RE = re.compile(
    r"\[CascadedEditor\]\[SlowFrame\]\s+"
    r"frame=(\d+)\s+bound=(\d+)\s+totalMs=([0-9.]+)\s+"
    r"windowPump=([0-9.]+)\s+mainPump=([0-9.]+)\s+scriptTick=([0-9.]+)\s+"
    r"imgui=([0-9.]+)\s+gpuExecute=([0-9.]+)\s+modalResize=(\d+)"
)

HOTSPOT_NAMES = (
    "Editor.ServiceTick",
    "Editor.ServiceEvents",
    "Editor.CefPump",
    "Editor.AdvanceScripts",
    "Editor.RenderDocument",
    "Editor.ImGuiRender",
    "Editor.SubmitFrame",
    "contextWait",
    "validate",
    "resources",
    "executor.resources",
    "GPUGraph.Execute",
    "GPUGraph.Compile",
)


def default_editor_exe(config: str = "RelWithDebInfo") -> Path:
    build_dir = "x64-relWithDebugInfo" if config.lower() == "relwithdebinfo" else "x64-debug"
    return REPO_ROOT / "out" / "build" / build_dir / "bin" / "CascadedEditor.exe"


def get_foreground_pid() -> int:
    if os.name != "nt":
        return 0
    user32 = ctypes.windll.user32
    hwnd = user32.GetForegroundWindow()
    if not hwnd:
        return 0
    pid = wintypes.DWORD(0)
    user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
    return int(pid.value)


def percentile(values: list[float], pct: float) -> float:
    if not values:
        return 0.0
    ordered = sorted(values)
    idx = (len(ordered) - 1) * (pct / 100.0)
    lo = int(math.floor(idx))
    hi = int(math.ceil(idx))
    if lo == hi:
        return round(ordered[lo], 3)
    frac = idx - lo
    return round(ordered[lo] * (1.0 - frac) + ordered[hi] * frac, 3)


def summarize_frames(frames: list[dict[str, Any]], label: str) -> dict[str, Any]:
    totals = [f["totalMs"] for f in frames]
    duration_s = sum(totals) / 1000.0
    minutes = max(duration_s / 60.0, 1e-6)
    over_16 = sum(1 for v in totals if v > 16.67)
    over_50 = sum(1 for v in totals if v > 50.0)
    ge_100 = sum(1 for v in totals if v >= 100.0)
    slowest = sorted(frames, key=lambda f: f["totalMs"], reverse=True)[:10]
    stage_p95 = {}
    stage_max = {}
    for key in ("windowPump", "mainPump", "scriptTick", "imgui", "gpuExecute"):
        vals = [f[key] for f in frames]
        stage_p95[key] = percentile(vals, 95.0)
        stage_max[key] = round(max(vals), 3) if vals else 0.0
    return {
        "window": label,
        "count": len(frames),
        "wallDurationMs": round(sum(totals), 2),
        "p50Ms": percentile(totals, 50.0),
        "p95Ms": percentile(totals, 95.0),
        "p99Ms": percentile(totals, 99.0),
        "maxMs": round(max(totals), 3) if totals else 0.0,
        "over16_67Count": over_16,
        "over50Count": over_50,
        "ge100Count": ge_100,
        "over16_67PerMin": round(over_16 / minutes, 2),
        "over50PerMin": round(over_50 / minutes, 2),
        "ge100PerMin": round(ge_100 / minutes, 2),
        "stageP95Ms": stage_p95,
        "stageMaxMs": stage_max,
        "slowestFrames": slowest,
    }


def wait_for_instance_pipe(pid: int, instance_dir: Path, timeout_s: float = 30.0) -> str:
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        if instance_dir.is_dir():
            for path in instance_dir.glob("*.json"):
                try:
                    meta = json.loads(path.read_text(encoding="utf-8"))
                except Exception:
                    continue
                if int(meta.get("pid", 0)) == pid and meta.get("pipeName"):
                    return str(meta["pipeName"])
        time.sleep(0.1)
    raise RuntimeError(f"Timed out waiting for CommandBus instance metadata for pid={pid}")


def rpc_call(pipe_name: str, method: str, params: dict[str, Any] | None = None, timeout_s: float = 15.0) -> dict[str, Any]:
    return cascaded.rpc_call(pipe_name, method, params or {}, int(timeout_s * 1000))


def post_wm_close_to_pid(pid: int) -> None:
    if os.name != "nt" or pid <= 0:
        return
    user32 = ctypes.windll.user32
    WM_CLOSE = 0x0010
    WNDENUMPROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

    def _cb(hwnd: int, _lparam: int) -> bool:
        p = wintypes.DWORD(0)
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(p))
        if int(p.value) == pid and user32.IsWindowVisible(hwnd):
            user32.PostMessageW(hwnd, WM_CLOSE, 0, 0)
        return True

    user32.EnumWindows(WNDENUMPROC(_cb), 0)


def analyze_capf(capf_path: Path) -> dict[str, Any]:
    if not capf_path.is_file():
        return {"present": False, "error": f"CAPF not written: {capf_path}"}
    try:
        parsed = profiler_cli.parse_capf(capf_path)
        summary = profiler_cli.summarize_capf(parsed, str(capf_path))
    except Exception as exc:
        return {"present": True, "error": str(exc)}

    markers = summary.get("markers", [])
    top_self = sorted(markers, key=lambda z: float(z.get("selfTotalMs") or 0.0), reverse=True)[:15]
    top_max = sorted(markers, key=lambda z: float(z.get("maxMs") or 0.0), reverse=True)[:15]
    watched = {}
    for z in markers:
        name = str(z.get("name", ""))
        if any(h == name or name.endswith("." + h) or h in name for h in HOTSPOT_NAMES):
            watched[name] = {
                "count": int(z.get("count", 0)),
                "total_ms": round(float(z.get("inclusiveTotalMs") or 0.0), 3),
                "self_ms": round(float(z.get("selfTotalMs") or 0.0), 3),
                "p95_ms": round(float(z.get("p95Ms") or 0.0), 3),
                "max_ms": round(float(z.get("maxMs") or 0.0), 3),
            }
    loss_info = summary.get("loss", {})
    totals_info = summary.get("totals", {})
    return {
        "present": True,
        "lossy": bool(loss_info.get("lossy", False)),
        "zoneCount": int(totals_info.get("zones", 0)),
        "captureDurationMs": round(float(summary.get("captureWindowMs") or 0.0), 2),
        "watchedHotspots": watched,
        "topBySelfMs": [
            {
                "name": z.get("name"),
                "count": int(z.get("count", 0)),
                "self_ms": round(float(z.get("selfTotalMs") or 0.0), 3),
                "p95_ms": round(float(z.get("p95Ms") or 0.0), 3),
                "max_ms": round(float(z.get("maxMs") or 0.0), 3),
            }
            for z in top_self
        ],
        "topByMaxMs": [
            {
                "name": z.get("name"),
                "count": int(z.get("count", 0)),
                "total_ms": round(float(z.get("inclusiveTotalMs") or 0.0), 3),
                "p95_ms": round(float(z.get("p95Ms") or 0.0), 3),
                "max_ms": round(float(z.get("maxMs") or 0.0), 3),
            }
            for z in top_max
        ],
    }


def ensure_empty_project(work_root: Path) -> Path:
    del work_root
    return REPO_ROOT / "Samples" / "Empty"


def run_scenario(
    *,
    name: str,
    editor_exe: Path,
    project_dir: Path,
    backend: str,
    duration_s: float,
    cold_frames: int,
    capf_path: Path,
    cef_url: str | None = None,
    trigger_reload: bool = False,
    reload_in_play: bool = False,
) -> dict[str, Any]:
    instance_dir = Path(tempfile.mkdtemp(prefix="cascaded_fp_inst_"))
    capf_path.parent.mkdir(parents=True, exist_ok=True)
    if capf_path.exists():
        capf_path.unlink()

    env = os.environ.copy()
    env["CASCADED_EDITOR_SLOW_FRAME_MS"] = "0.001"
    env["CASCADED_EDITOR_NO_PREFS"] = "1"
    env["CASCADED_INSTANCE_DIR"] = str(instance_dir)
    if cef_url:
        env["CASCADED_CEF_PANEL_URL"] = cef_url
    else:
        env.pop("CASCADED_CEF_PANEL_URL", None)

    capf_arg = str(capf_path).replace("\\", "/")
    cmd = [
        str(editor_exe),
        "--project",
        str(project_dir),
        "--backend",
        backend,
        "--width",
        "1280",
        "--height",
        "720",
        "--background-input",
        "--exec",
        f'profiler.start {{"path":"{capf_arg}","maxBytes":134217728}}',
    ]

    frames: list[dict[str, Any]] = []
    stderr_lines: list[str] = []
    capf_first_frame: int | None = None
    lock = threading.Lock()

    proc = subprocess.Popen(
        cmd,
        cwd=editor_exe.parent,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
        bufsize=1,
    )

    def drain_stream(stream: Any, is_err: bool) -> None:
        nonlocal capf_first_frame
        for raw in stream:
            line = raw.rstrip("\r\n")
            m = SLOW_FRAME_RE.search(line)
            if m:
                rec = {
                    "frame": int(m.group(1)),
                    "bound": int(m.group(2)),
                    "totalMs": float(m.group(3)),
                    "windowPump": float(m.group(4)),
                    "mainPump": float(m.group(5)),
                    "scriptTick": float(m.group(6)),
                    "imgui": float(m.group(7)),
                    "gpuExecute": float(m.group(8)),
                    "modalResize": int(m.group(9)),
                }
                with lock:
                    frames.append(rec)
            elif is_err:
                with lock:
                    if len(stderr_lines) < 200:
                        stderr_lines.append(line)

    t_out = threading.Thread(target=drain_stream, args=(proc.stdout, False), daemon=True)
    t_err = threading.Thread(target=drain_stream, args=(proc.stderr, True), daemon=True)
    t_out.start()
    t_err.start()

    focus_stolen_samples = 0
    focus_checks = 0
    reload_info: dict[str, Any] = {}
    pipe_name = ""
    modified_cs_path: Path | None = None
    original_cs_text: str | None = None

    try:
        pipe_name = wait_for_instance_pipe(proc.pid, instance_dir, timeout_s=35.0)
        # Wait until at least cold_frames bound frames have elapsed, or timeout.
        cold_deadline = time.monotonic() + 30.0
        while time.monotonic() < cold_deadline:
            if proc.poll() is not None:
                raise RuntimeError(f"Editor exited early (rc={proc.returncode})")
            with lock:
                cur_bound = frames[-1]["bound"] if frames else 0
                if capf_first_frame is None and frames:
                    # --exec profiler.start dispatches on boundFrames >= 1
                    for f in frames:
                        if f["bound"] >= 1:
                            capf_first_frame = f["frame"]
                            break
            if get_foreground_pid() == proc.pid:
                focus_stolen_samples += 1
            focus_checks += 1
            if cur_bound >= cold_frames:
                break
            time.sleep(0.05)

        steady_start = time.monotonic()
        reload_done = False
        play_started = False

        if trigger_reload or reload_in_play:
            cs_candidates = sorted((project_dir / "CAResources" / "Game").rglob("*.cs"))
            if cs_candidates:
                modified_cs_path = cs_candidates[0]
                original_cs_text = modified_cs_path.read_text(encoding="utf-8")

        while time.monotonic() - steady_start < duration_s:
            if proc.poll() is not None:
                raise RuntimeError(f"Editor exited during steady capture (rc={proc.returncode})")
            elapsed = time.monotonic() - steady_start
            if get_foreground_pid() == proc.pid:
                focus_stolen_samples += 1
            focus_checks += 1

            if reload_in_play and not play_started and elapsed >= 2.0:
                try:
                    rpc_call(pipe_name, "scene.play", {}, timeout_s=10.0)
                except Exception:
                    pass
                play_started = True

            if (trigger_reload or reload_in_play) and not reload_done and elapsed >= 4.0 and modified_cs_path and original_cs_text is not None:
                marker = f"\n// perf01_reload_probe_{int(time.time())}\n"
                modified_cs_path.write_text(original_cs_text + marker, encoding="utf-8")
                with lock:
                    reload_bound = frames[-1]["bound"] if frames else 0
                reload_info = {
                    "touchedFile": str(modified_cs_path.relative_to(project_dir)),
                    "atSteadyElapsedS": round(elapsed, 2),
                    "atBoundFrame": reload_bound,
                    "inPlayMode": reload_in_play,
                }
                reload_done = True

            time.sleep(0.1)

        if play_started:
            try:
                rpc_call(pipe_name, "scene.stop", {}, timeout_s=10.0)
            except Exception:
                pass

        try:
            rpc_call(pipe_name, "profiler.stop", {}, timeout_s=15.0)
        except Exception as exc:
            stderr_lines.append(f"[harness] profiler.stop error: {exc}")

        # Give FlushPendingStopOutOfFrame a moment to write CAPF.
        time.sleep(0.6)
    finally:
        if modified_cs_path is not None and original_cs_text is not None:
            try:
                modified_cs_path.write_text(original_cs_text, encoding="utf-8")
            except Exception:
                pass
        if proc.poll() is None:
            post_wm_close_to_pid(proc.pid)
            try:
                proc.wait(timeout=8.0)
            except subprocess.TimeoutExpired:
                proc.terminate()
                try:
                    proc.wait(timeout=5.0)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait(timeout=5.0)
        t_out.join(timeout=3.0)
        t_err.join(timeout=3.0)
        shutil.rmtree(instance_dir, ignore_errors=True)

    with lock:
        all_frames = list(frames)

    cold = [f for f in all_frames if f["bound"] <= cold_frames]
    steady = [f for f in all_frames if f["bound"] > cold_frames and f["modalResize"] == 0]
    capf_summary = analyze_capf(capf_path)

    return {
        "scenario": name,
        "project": str(project_dir),
        "backend": backend,
        "cefUrl": cef_url or "default(assets.html)",
        "coldFrameCutoff": cold_frames,
        "capfFirstCoveredFrame": capf_first_frame,
        "totalParsedFrames": len(all_frames),
        "focusChecks": focus_checks,
        "focusStolenSamples": focus_stolen_samples,
        "reloadProbe": reload_info or None,
        "coldStart": summarize_frames(cold, "cold_start"),
        "steadyState": summarize_frames(steady, "steady_state"),
        "capf": capf_summary,
        "stderrTail": stderr_lines[-20:],
    }


def format_report_text(results: list[dict[str, Any]]) -> str:
    lines: list[str] = []
    for r in results:
        c = r["coldStart"]
        s = r["steadyState"]
        lines.append(
            f"=== {r['scenario']} ({r['backend']}, cef={r['cefUrl']}) ==="
        )
        lines.append(
            f"  Frames: total={r['totalParsedFrames']} cold={c['count']} steady={s['count']} "
            f"capf_first_frame={r['capfFirstCoveredFrame']} focus_stolen={r['focusStolenSamples']}/{r['focusChecks']}"
        )
        lines.append(
            f"  ColdStart : p50={c['p50Ms']}ms p95={c['p95Ms']}ms p99={c['p99Ms']}ms max={c['maxMs']}ms "
            f"(>50ms={c['over50Count']}, >=100ms={c['ge100Count']})"
        )
        lines.append(
            f"  Steady    : p50={s['p50Ms']}ms p95={s['p95Ms']}ms p99={s['p99Ms']}ms max={s['maxMs']}ms "
            f"dur={s['wallDurationMs']/1000.0:.1f}s "
            f"(>16.67={s['over16_67Count']}/{s['over16_67PerMin']}/m, "
            f">50={s['over50Count']}/{s['over50PerMin']}/m, "
            f">=100={s['ge100Count']}/{s['ge100PerMin']}/m)"
        )
        lines.append(
            f"  Stage Max : {s['stageMaxMs']} | Stage P95: {s['stageP95Ms']}"
        )
        if s["slowestFrames"]:
            top3 = s["slowestFrames"][:3]
            for sf in top3:
                lines.append(
                    f"    slow steady frame={sf['frame']} bound={sf['bound']} total={sf['totalMs']}ms "
                    f"(win={sf['windowPump']} main={sf['mainPump']} script={sf['scriptTick']} "
                    f"imgui={sf['imgui']} gpu={sf['gpuExecute']})"
                )
        capf = r.get("capf", {})
        if capf.get("watchedHotspots"):
            lines.append("  CAPF Watched Hotspots:")
            for k, v in sorted(capf["watchedHotspots"].items(), key=lambda kv: kv[1]["max_ms"], reverse=True)[:8]:
                lines.append(
                    f"    {k}: count={v['count']} self={v['self_ms']}ms p95={v['p95_ms']}ms max={v['max_ms']}ms"
                )
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description="Zero-focus-steal editor frame-pacing & CAPF harness (PERF-01).")
    parser.add_argument("--config", default="RelWithDebInfo", choices=("RelWithDebInfo", "Debug"))
    parser.add_argument("--editor-exe", type=Path, default=None)
    parser.add_argument("--matrix", action="store_true", help="Run the full 3-group controlled comparison matrix.")
    parser.add_argument("--project", type=Path, default=REPO_ROOT / "Samples" / "PhysicsSandbox3D")
    parser.add_argument("--backend", default="vulkan", choices=("vulkan", "d3d12"))
    parser.add_argument("--duration-s", type=float, default=15.0, help="Steady-state sampling seconds after cold frames.")
    parser.add_argument("--cold-frames", type=int, default=60)
    parser.add_argument("--cef-url", default=None)
    parser.add_argument("--trigger-reload", action="store_true")
    parser.add_argument("--reload-in-play", action="store_true")
    parser.add_argument("--json-out", type=Path, default=None)
    parser.add_argument("--assert-steady-ge100-zero", action="store_true")
    parser.add_argument("--assert-zero-focus-steal", action="store_true", default=True)
    args = parser.parse_args()

    editor_exe = args.editor_exe or default_editor_exe(args.config)
    if not editor_exe.is_file():
        print(f"ERROR: CascadedEditor.exe not found at {editor_exe}", file=sys.stderr)
        return 2

    work_dir = REPO_ROOT / "tmp" / "perf01_frame_pacing"
    work_dir.mkdir(parents=True, exist_ok=True)
    sandbox_dir = REPO_ROOT / "Samples" / "PhysicsSandbox3D"

    results: list[dict[str, Any]] = []
    if args.matrix:
        empty_dir = ensure_empty_project(work_dir)
        matrix_specs = [
            ("1a_empty_vulkan", empty_dir, "vulkan", None, False, False),
            ("1b_empty_d3d12", empty_dir, "d3d12", None, False, False),
            ("1c_sandbox_vulkan", sandbox_dir, "vulkan", None, False, False),
            ("1d_sandbox_d3d12", sandbox_dir, "d3d12", None, False, False),
            ("2a_sandbox_vulkan_cef_blank", sandbox_dir, "vulkan", "about:blank", False, False),
            ("3a_empty_vulkan_hot_reload", empty_dir, "vulkan", None, True, False),
            ("3b_empty_vulkan_play_reload", empty_dir, "vulkan", None, False, True),
        ]
        for sc_name, proj, backend, cef_url, do_reload, do_play_reload in matrix_specs:
            print(f"[PERF-01] Running {sc_name} ({backend}, {args.duration_s}s steady)...", flush=True)
            res = run_scenario(
                name=sc_name,
                editor_exe=editor_exe,
                project_dir=proj,
                backend=backend,
                duration_s=args.duration_s,
                cold_frames=args.cold_frames,
                capf_path=work_dir / f"{sc_name}.capf",
                cef_url=cef_url,
                trigger_reload=do_reload,
                reload_in_play=do_play_reload,
            )
            results.append(res)
    else:
        proj_resolved = args.project.resolve()
        res = run_scenario(
            name=f"{proj_resolved.name}_{args.backend}",
            editor_exe=editor_exe,
            project_dir=proj_resolved,
            backend=args.backend,
            duration_s=args.duration_s,
            cold_frames=args.cold_frames,
            capf_path=work_dir / f"single_{args.backend}.capf",
            cef_url=args.cef_url,
            trigger_reload=args.trigger_reload,
            reload_in_play=args.reload_in_play,
        )
        results.append(res)

    print(format_report_text(results))
    if args.json_out:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(json.dumps(results, indent=2, ensure_ascii=False), encoding="utf-8")

    failed = False
    for r in results:
        if args.assert_zero_focus_steal and r["focusStolenSamples"] > 0:
            print(f"FAIL: {r['scenario']} stole OS foreground focus ({r['focusStolenSamples']} samples)", file=sys.stderr)
            failed = True
        if args.assert_steady_ge100_zero and r["steadyState"]["ge100Count"] > 0:
            print(f"FAIL: {r['scenario']} had {r['steadyState']['ge100Count']} steady frames >= 100ms", file=sys.stderr)
            failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
