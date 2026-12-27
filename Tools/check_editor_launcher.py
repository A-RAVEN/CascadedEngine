#!/usr/bin/env python3
"""Process-level acceptance test for standalone dimension-agnostic CascadedEditor.exe (3D-15).

Verifies:
1. Negative CLI cases: missing --project, nonexistent --project, invalid --backend -> non-zero exit + diagnostic.
2. Safe fallback on missing --scene Missing.scene -> exit 0 + readable diagnostic, no crash.
3. Pure 2D project (Samples/TwoPass2D) on Vulkan and D3D12 (--headless 5, zero visible windows, clean exit).
4. Project-side 3D physics sandbox (Samples/PhysicsSandbox3D, when built) on Vulkan and D3D12
   (--headless 5, auto-opens Scenes/Sandbox.scene via EditorProject.json, zero visible windows, clean exit).
"""
import argparse
import ctypes
import subprocess
import sys
import threading
import time
from pathlib import Path


def snapshot_visible_windows_for_pids(pids: set[int]) -> int:
    user32 = ctypes.windll.user32
    found = 0

    @ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)
    def enum_cb(hwnd, _lparam):
        nonlocal found
        if user32.IsWindowVisible(hwnd):
            pid = ctypes.c_ulong(0)
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
            if pid.value in pids:
                found += 1
        return True

    user32.EnumWindows(enum_cb, 0)
    return found


def run_editor(exe: Path, args: list[str], cwd: Path, timeout: int = 60, check_no_visible: bool = False):
    proc = subprocess.Popen(
        [str(exe), *args],
        cwd=cwd,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    visible_seen = 0
    stop_watch = threading.Event()

    def watch():
        nonlocal visible_seen
        while not stop_watch.is_set():
            if proc.poll() is not None:
                break
            visible_seen += snapshot_visible_windows_for_pids({proc.pid})
            time.sleep(0.05)

    watcher = None
    if check_no_visible:
        watcher = threading.Thread(target=watch, daemon=True)
        watcher.start()

    try:
        stdout, stderr = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        stdout, stderr = proc.communicate()
        raise AssertionError(f"CascadedEditor timed out ({timeout}s): args={args}\nstdout={stdout[-500:]}\nstderr={stderr[-500:]}")
    finally:
        stop_watch.set()
        if watcher is not None:
            watcher.join(timeout=1.0)

    return proc.returncode, stdout, stderr, visible_seen


def require(condition: bool, message: str) -> None:
    """Explicit acceptance check that cannot be stripped under python -O / PYTHONOPTIMIZE."""
    if not condition:
        raise RuntimeError(message)


def list_launcher_temp_entries(repo_root: Path) -> set[str]:
    tmp_dir = repo_root / "tmp"
    if not tmp_dir.is_dir():
        return set()
    return {p.name for p in tmp_dir.iterdir() if p.name.startswith("editor-launcher-")}


def main() -> int:
    repo_root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description="Verify standalone CascadedEditor.exe (2D + 3D + negatives).")
    parser.add_argument(
        "--exe",
        default=str(repo_root / "out" / "build" / "x64-relWithDebugInfo" / "bin" / "CascadedEditor.exe"),
        help="Path to CascadedEditor.exe",
    )
    parser.add_argument(
        "--backends",
        nargs="+",
        default=["vulkan", "d3d12"],
        choices=["vulkan", "d3d12"],
    )
    args = parser.parse_args()

    exe = Path(args.exe).resolve()
    if not exe.is_file():
        raise SystemExit(f"ERROR: CascadedEditor.exe not found at {exe}")

    temp_before = list_launcher_temp_entries(repo_root)

    # 1. --help exits 0
    rc, out, err, _ = run_editor(exe, ["--help"], repo_root, timeout=15)
    require(rc == 0 and "--project" in out, f"--help failed: rc={rc}, out={out}, err={err}")
    print("[check_editor_launcher] --help=PASS")

    # 2. Negative: missing --project
    rc, out, err, _ = run_editor(exe, [], repo_root, timeout=15)
    require(rc != 0 and "--project" in err, f"missing --project should fail: rc={rc}, err={err}")
    print("[check_editor_launcher] negative_missing_project=PASS")

    # 3. Negative: nonexistent --project
    rc, out, err, _ = run_editor(exe, ["--project", "Samples/DoesNotExistProject"], repo_root, timeout=15)
    require(rc != 0 and "Invalid --project" in err, f"missing project dir should fail: rc={rc}, err={err}")
    print("[check_editor_launcher] negative_bad_project=PASS")

    # 4. Negative: unknown --backend
    rc, out, err, _ = run_editor(exe, ["--project", "Samples/TwoPass2D", "--backend", "opengl"], repo_root, timeout=15)
    require(rc != 0 and "Unsupported --backend" in err, f"invalid backend should fail: rc={rc}, err={err}")
    print("[check_editor_launcher] negative_bad_backend=PASS")

    # 5. Missing initial scene degrades safely (exit 0 + readable diagnostic)
    rc, out, err, vis = run_editor(
        exe,
        ["--project", "Samples/TwoPass2D", "--scene", "Missing.scene", "--backend", args.backends[0], "--headless", "5"],
        repo_root,
        check_no_visible=True,
    )
    combined = out + "\n" + err
    require(rc == 0, f"missing --scene crashed editor: rc={rc}\n{combined[-800:]}")
    require(vis == 0, f"headless missing-scene showed {vis} visible window(s)")
    require("打开初始场景失败" in combined or "Missing.scene" in combined, f"missing scene diagnostic absent:\n{combined[-800:]}")
    print("[check_editor_launcher] missing_initial_scene_safe=PASS")

    # 6. Pure 2D project (Samples/TwoPass2D) on all requested backends
    for backend in args.backends:
        rc, out, err, vis = run_editor(
            exe,
            ["--project", "Samples/TwoPass2D", "--backend", backend, "--headless", "5"],
            repo_root,
            check_no_visible=True,
        )
        combined = out + "\n" + err
        require(rc == 0, f"TwoPass2D ({backend}) failed rc={rc}:\n{combined[-1000:]}")
        require(vis == 0, f"TwoPass2D ({backend}) showed {vis} visible window(s)")
        require(
            "ImGui shell callback bound" in combined and "clean exit" in combined,
            f"TwoPass2D ({backend}) missing shell/exit markers:\n{combined[-1000:]}",
        )
        print(f"[check_editor_launcher] TwoPass2D ({backend})=PASS (0 visible windows)")

    # 7. Project-side 3D physics sandbox (Samples/PhysicsSandbox3D) on all requested backends
    sandbox_dll = repo_root / "out" / "samples" / "PhysicsSandbox3D" / "GameScripts.dll"
    if not sandbox_dll.is_file():
        raise SystemExit(f"ERROR: {sandbox_dll} missing; run 'python Samples/PhysicsSandbox3D/build.py' first.")
    for backend in args.backends:
        rc, out, err, vis = run_editor(
            exe,
            ["--project", "Samples/PhysicsSandbox3D", "--backend", backend, "--headless", "5"],
            repo_root,
            check_no_visible=True,
        )
        combined = out + "\n" + err
        require(rc == 0, f"PhysicsSandbox3D ({backend}) failed rc={rc}:\n{combined[-1000:]}")
        require(vis == 0, f"PhysicsSandbox3D ({backend}) showed {vis} visible window(s)")
        require("scene=Scenes/Sandbox.scene" in combined, f"EditorProject.json defaultScene not applied:\n{combined[-1000:]}")
        require(
            "ImGui shell callback bound" in combined and "clean exit" in combined,
            f"PhysicsSandbox3D ({backend}) missing shell/exit markers:\n{combined[-1000:]}",
        )
        require(
            "已自动打开初始场景：Scenes/Sandbox.scene" in combined,
            f"PhysicsSandbox3D ({backend}) did not auto-open Scenes/Sandbox.scene:\n{combined[-1000:]}",
        )
        print(f"[check_editor_launcher] PhysicsSandbox3D ({backend})=PASS (auto-opened Scenes/Sandbox.scene, 0 visible windows)")

    # 8. Confirm zero lingering CascadedEditor.exe / CEF subprocesses remain after clean exit.
    time.sleep(0.5)
    tasklist = subprocess.run(
        ["tasklist", "/FI", f"IMAGENAME eq {exe.name}", "/NH"],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=10,
    )
    lingering = [ln for ln in tasklist.stdout.splitlines() if exe.name.lower() in ln.lower()]
    require(not lingering, f"Lingering {exe.name} process(es) after exit: {lingering}")
    print(f"[check_editor_launcher] zero_lingering_processes=PASS ({exe.name})")

    # 9. Confirm zero new tmp/editor-launcher-* directories (including .shader-manifests) leaked.
    temp_after = list_launcher_temp_entries(repo_root)
    leaked = sorted(temp_after - temp_before)
    require(not leaked, f"Headless launcher leaked tmp entries: {leaked}")
    print("[check_editor_launcher] zero_temp_leaks=PASS")

    print("PASS check_editor_launcher: 2D (TwoPass2D) + 3D (PhysicsSandbox3D) + negatives all verified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
