#!/usr/bin/env python3
"""Dual-gate acceptance verifier for CascadedPlayer.exe & standalone export (PKG-01).

Gate 1 (default): clean-env quiet headless gate (zero popups, zero foreground activation):
- Negative CLI / manifest tests on CascadedPlayer.exe
- Export Samples/TwoPass2D & Samples/PhysicsSandbox3D to outside-repo %TEMP% directories
- Enforce zero editor/CEF/ImGui/WebView2/CAResources/source contamination & zero optional-package leak on 2D
- Zero-arg manifest boot (--headless + --screenshot) on Vulkan & D3D12 with real pixel non-blank & HUD verification

Gate 2 (--interactive --backends vulkan d3d12): real-desktop interactive gate:
- Zero-arg launch of exported PhysicsSandbox3D CascadedPlayer.exe from outside-repo %TEMP% directory
- Verify single visible top-level window (zero rogue popups), resize, minimize/restore throttling
- Real SendInput WASD + Space movement & HUD pixel delta
- Real SendInput HUD menu click / Esc pause menu open + slider drag + resume
- WM_CLOSE clean exit (rc=0) and zero lingering processes
- Returns exit code 3 (ENVIRONMENT_BLOCKED) if desktop is locked/non-interactive.
"""
from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wt
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
EXIT_ENVIRONMENT_BLOCKED = 3


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise RuntimeError(msg)


def clean_env() -> dict[str, str]:
    return {k: v for k, v in os.environ.items() if not k.upper().startswith("CASCADED_")}


def decode_rgba_png(path: Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    require(data[:8] == b"\x89PNG\r\n\x1a\n", f"Invalid PNG signature: {path}")
    pos = 8
    w = h = 0
    color_type = 6
    idat = bytearray()
    while pos + 8 <= len(data):
        length = struct.unpack_from(">I", data, pos)[0]
        ctype = data[pos + 4 : pos + 8]
        chunk = data[pos + 8 : pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            w, h, bit_depth, color_type = struct.unpack_from(">IIBB", chunk, 0)
            require(bit_depth == 8 and color_type in (2, 6), f"Unsupported PNG format: {bit_depth}/{color_type}")
        elif ctype == b"IDAT":
            idat.extend(chunk)
        elif ctype == b"IEND":
            break
    raw = zlib.decompress(bytes(idat))
    bpp = 4 if color_type == 6 else 3
    stride = w * bpp
    out = bytearray(w * h * 4)
    prev = bytearray(stride)
    idx = 0
    for y in range(h):
        flt = raw[idx]
        idx += 1
        row = bytearray(raw[idx : idx + stride])
        idx += stride
        if flt == 1:
            for i in range(bpp, stride):
                row[i] = (row[i] + row[i - bpp]) & 0xFF
        elif flt == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif flt == 3:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + ((a + prev[i]) >> 1)) & 0xFF
        elif flt == 4:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                row[i] = (row[i] + pr) & 0xFF
        prev = row
        dst_off = y * w * 4
        if bpp == 4:
            out[dst_off : dst_off + w * 4] = row
        else:
            for x in range(w):
                out[dst_off + x * 4 + 0] = row[x * 3 + 0]
                out[dst_off + x * 4 + 1] = row[x * 3 + 1]
                out[dst_off + x * 4 + 2] = row[x * 3 + 2]
                out[dst_off + x * 4 + 3] = 255
    return w, h, bytes(out)


def analyze_region(w: int, h: int, rgba: bytes, x0: int, y0: int, x1: int, y1: int) -> dict[str, float]:
    x0, y0 = max(0, x0), max(0, y0)
    x1, y1 = min(w, x1), min(h, y1)
    n = 0
    colors: set[tuple[int, int, int]] = set()
    sum_r = sum_g = sum_b = 0.0
    for y in range(y0, y1, 2):
        row_off = y * w * 4
        for x in range(x0, x1, 2):
            off = row_off + x * 4
            r, g, b = rgba[off], rgba[off + 1], rgba[off + 2]
            sum_r += r
            sum_g += g
            sum_b += b
            colors.add((r >> 3, g >> 3, b >> 3))
            n += 1
    n = max(1, n)
    return {"mean_r": sum_r / n, "mean_g": sum_g / n, "mean_b": sum_b / n, "unique_bins": float(len(colors))}


def region_mean_diff(
    img_a: tuple[int, int, bytes],
    img_b: tuple[int, int, bytes],
    x0: int,
    y0: int,
    x1: int,
    y1: int,
) -> float:
    wa, ha, ra = img_a
    wb, hb, rb = img_b
    require(wa == wb and ha == hb, f"Image size mismatch: {(wa, ha)} vs {(wb, hb)}")
    x0, y0 = max(0, x0), max(0, y0)
    x1, y1 = min(wa, x1), min(ha, y1)
    total = 0.0
    n = 0
    for y in range(y0, y1, 2):
        off_y = y * wa * 4
        for x in range(x0, x1, 2):
            off = off_y + x * 4
            total += (abs(ra[off] - rb[off]) + abs(ra[off + 1] - rb[off + 1]) + abs(ra[off + 2] - rb[off + 2])) / 3.0
            n += 1
    return total / max(1, n)


def count_visible_windows_for_pid(pid: int) -> list[tuple[int, str, tuple[int, int, int, int]]]:
    user32 = ctypes.windll.user32

    class RECT(ctypes.Structure):
        _fields_ = [("left", wt.LONG), ("top", wt.LONG), ("right", wt.LONG), ("bottom", wt.LONG)]

    found: list[tuple[int, str, tuple[int, int, int, int]]] = []

    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def cb(hwnd, lparam):
        wpid = wt.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(wpid))
        if wpid.value == pid and user32.IsWindowVisible(hwnd):
            r = RECT()
            user32.GetWindowRect(hwnd, ctypes.byref(r))
            if (r.right - r.left) > 50 and (r.bottom - r.top) > 50:
                buf = ctypes.create_unicode_buffer(256)
                user32.GetWindowTextW(hwnd, buf, 256)
                found.append((hwnd, buf.value, (r.left, r.top, r.right, r.bottom)))
        return True

    user32.EnumWindows(cb, 0)
    return found


def export_project(project: Path, out_dir: Path, build_dir: Path, backend: str = "all") -> None:
    cmd = [
        sys.executable,
        "-B",
        str(REPO_ROOT / "Tools" / "export_standalone.py"),
        "--project",
        str(project),
        "--output",
        str(out_dir),
        "--build-dir",
        str(build_dir),
        "--backend",
        backend,
    ]
    res = subprocess.run(cmd, cwd=REPO_ROOT, env=clean_env(), capture_output=True, text=True)
    require(res.returncode == 0, f"export_standalone failed for {project}:\n{res.stdout}\n{res.stderr}")


def run_headless_monitored(cmd: list[str], cwd: Path, env: dict[str, str], log_prefix: Path, timeout_s: float = 30.0) -> tuple[int, int, str, str]:
    """Run CascadedPlayer headless with file-backed stdout/stderr (no Win32 4KB pipe deadlock) and full-lifetime zero-window polling."""
    out_log = Path(f"{log_prefix}.out.log")
    err_log = Path(f"{log_prefix}.err.log")
    with out_log.open("w", encoding="utf-8", errors="replace") as out_f, err_log.open("w", encoding="utf-8", errors="replace") as err_f:
        proc = subprocess.Popen(cmd, cwd=str(cwd), env=env, stdout=out_f, stderr=err_f)
        vis_seen = 0
        deadline = time.monotonic() + timeout_s
        try:
            while proc.poll() is None:
                vis_seen = max(vis_seen, len(count_visible_windows_for_pid(proc.pid)))
                if time.monotonic() >= deadline:
                    proc.kill()
                    proc.wait(timeout=5)
                    raise RuntimeError(f"Headless command timed out after {timeout_s}s: {cmd}")
                time.sleep(0.03)
            rc = proc.returncode
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait(timeout=5)
    out_text = out_log.read_text(encoding="utf-8", errors="replace")
    err_text = err_log.read_text(encoding="utf-8", errors="replace")
    return rc, vis_seen, out_text, err_text


def run_pruned_export_case(build_dir: Path, scratch: Path, env: dict[str, str]) -> None:
    """PKG-02 real pruning E2E on a temp clone of PhysicsSandbox3D with orphan distractors."""
    clone = scratch / "PrunedSandboxClone"
    shutil.copytree(
        REPO_ROOT / "Samples" / "PhysicsSandbox3D",
        clone,
        ignore=shutil.ignore_patterns("bin", "obj", "Export", ".cascaded"),
    )
    ed_path = clone / "EditorProject.json"
    ed = json.loads(ed_path.read_text(encoding="utf-8-sig"))
    ed["gameAssembly"] = str((REPO_ROOT / "out" / "samples" / "PhysicsSandbox3D" / "GameScripts.dll").resolve())
    ed["publish"] = {
        "title": "Pruned Sandbox",
        "defaultScene": "Scenes/Sandbox.scene",
        "includedScenes": [],
        "alwaysInclude": ["UI/", "Audio/"],
        "backends": "all",
        "defaultBackend": "vulkan",
        "windowWidth": 1280,
        "windowHeight": 720,
        "fullscreen": True,
        "outputDir": "Export/PrunedSandbox",
        "pruneAssets": True,
    }
    ed_path.write_text(json.dumps(ed, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    assets = clone / "CAAssets"
    orphan_dir = assets / "Unused"
    orphan_dir.mkdir(parents=True, exist_ok=True)
    (orphan_dir / "Orphan.scene").write_text(
        json.dumps({"formatVersion": 4, "scene": {"name": "Orphan", "entities": []}}, indent=2) + "\n",
        encoding="utf-8",
    )
    (orphan_dir / "Orphan.mesh").write_bytes(b"CATM" + b"\x00" * 12)
    (orphan_dir / "Orphan.tex").write_bytes(b"CATX" + b"\x00" * 12)
    (orphan_dir / "Orphan.aud").write_bytes(b"CATA" + b"\x00" * 12)
    (orphan_dir / "Orphan.cue").write_text(
        json.dumps({
            "assetGuid": "60000000-0000-4000-8000-000000000001",
            "type": "audio.sound-cue",
            "version": 1,
            "data": {"Clips": ["Audio/Jump.aud"]},
        }, indent=2) + "\n",
        encoding="utf-8",
    )

    def snapshot(root: Path) -> dict[str, str]:
        snap: dict[str, str] = {}
        for item in sorted(root.rglob("*")):
            if item.is_file() and not item.is_symlink():
                snap[item.relative_to(root).as_posix()] = hashlib.sha256(item.read_bytes()).hexdigest()
        return snap

    before = snapshot(clone)
    out_dir = scratch / "PrunedSandbox3D"
    report_path = scratch / "pruned_report.json"
    cmd = [
        sys.executable, "-u", "-B", str(REPO_ROOT / "Tools" / "export_standalone.py"),
        "--project", str(clone),
        "--output", str(out_dir),
        "--build-dir", str(build_dir),
        "--prune-assets",
        "--report-json", str(report_path),
    ]
    res = subprocess.run(cmd, cwd=REPO_ROOT, env=env, capture_output=True, text=True, timeout=120)
    require(res.returncode == 0, f"pruned export failed rc={res.returncode}:\n{res.stdout}\n{res.stderr}")
    require("EXPORT_PROGRESS 1/8" in res.stdout and "EXPORT_PROGRESS 8/8" in res.stdout,
            f"pruned export did not stream EXPORT_PROGRESS stages: {res.stdout[-500:]}")
    require(not (out_dir / "CAResources").exists(), "pruned export must not contain CAResources/")
    require(not list(out_dir.rglob("AssetArtifacts.json")), "pruned export leaked AssetArtifacts.json")

    for distractor in ("Orphan.scene", "Orphan.mesh", "Orphan.tex", "Orphan.aud", "Orphan.cue"):
        require(not (out_dir / "CAAssets" / "Unused" / distractor).exists(),
                f"orphan distractor leaked into pruned export: {distractor}")
    require(not (out_dir / "CAAssets" / "Unused").exists(), "Unused/ directory leaked into pruned export")
    for rel in (
        "Scenes/Sandbox.scene",
        "UI/SandboxHud.rml",
        "UI/SandboxHud.rcss",
        "Audio/Jump.cue",
        "Audio/Jump.aud",
        "Audio/BoxImpact.cue",
        "Audio/BoxImpact.aud",
        "Audio/Footstep.cue",
        "Audio/Footstep1.aud",
        "Audio/Footstep2.aud",
        "VulkanShaderLibrary.shLib",
        "D3D12ShaderLibrary.shLib",
    ):
        require((out_dir / "CAAssets" / rel).is_file(), f"pruned export missing required asset: {rel}")

    manifest = json.loads((out_dir / "PlayerManifest.json").read_text(encoding="utf-8"))
    require(manifest.get("windowTitle") == "Pruned Sandbox", f"manifest windowTitle mismatch: {manifest}")
    require(manifest.get("fullscreen") is True, f"manifest fullscreen mismatch: {manifest}")
    require(manifest.get("defaultScene") == "Scenes/Sandbox.scene", f"manifest defaultScene mismatch: {manifest}")
    require(manifest.get("defaultBackend") == "vulkan" and manifest.get("assetRoot") == "CAAssets",
            f"manifest backend/assetRoot mismatch: {manifest}")

    report = json.loads(report_path.read_text(encoding="utf-8"))
    require(report.get("pruned") is True, f"report pruned flag mismatch: {report}")
    require(report.get("keptCount", -1) + report.get("prunedCount", -1) == report.get("totalSourceAssets"),
            f"report totals inconsistent: {report}")
    require(report.get("savedBytes", 0) > 0 and report.get("prunedCount", 0) == 5,
            f"report pruning stats unexpected: {report}")
    require("Unused/Orphan.scene" in report.get("prunedAssets", []), f"report missing pruned scene: {report}")
    require("UI/SandboxHud.rml" in report.get("keptAssets", []) and "Audio/Jump.aud" in report.get("keptAssets", []),
            f"report missing kept UI/audio assets: {report}")
    require("UI/" in report.get("seeds", []) and "Audio/" in report.get("seeds", []),
            f"report seeds missing alwaysInclude prefixes: {report.get('seeds')}")
    require(snapshot(clone) == before, "pruned export modified source clone project")
    print(
        f"[check_standalone_player] pruned_export=PASS (kept={report['keptCount']}, pruned={report['prunedCount']}, "
        f"savedBytes={report['savedBytes']}, title/fullscreen manifest verified)"
    )

    exe_pruned = out_dir / "CascadedPlayer.exe"
    # Strict JSON boolean validation for fullscreen (string/int must be rejected before window creation).
    bad_fs = scratch / "bad_fullscreen.json"
    bad_doc = dict(manifest)
    bad_doc["fullscreen"] = "yes"
    bad_fs.write_text(json.dumps(bad_doc), encoding="utf-8")
    r_bad_fs = subprocess.run(
        [str(exe_pruned), "--manifest", str(bad_fs), "--headless", "2"],
        cwd=str(out_dir), env=env, capture_output=True, text=True, timeout=15,
    )
    bad_doc["fullscreen"] = 1
    bad_fs.write_text(json.dumps(bad_doc), encoding="utf-8")
    r_bad_fs_int = subprocess.run(
        [str(exe_pruned), "--manifest", str(bad_fs), "--headless", "2"],
        cwd=str(out_dir), env=env, capture_output=True, text=True, timeout=15,
    )
    bad_fs.unlink(missing_ok=True)
    require(r_bad_fs.returncode != 0 and "fullscreen" in (r_bad_fs.stderr + r_bad_fs.stdout).lower(),
            f"string fullscreen must be rejected: rc={r_bad_fs.returncode} {r_bad_fs.stderr}")
    require(r_bad_fs_int.returncode != 0 and "fullscreen" in (r_bad_fs_int.stderr + r_bad_fs_int.stdout).lower(),
            f"integer fullscreen must be rejected: rc={r_bad_fs_int.returncode} {r_bad_fs_int.stderr}")

    for be in ("vulkan", "d3d12"):
        shot = scratch / f"pruned_sandbox3d_{be}.png"
        rc, vis_seen, out, err = run_headless_monitored(
            [str(exe_pruned), "--backend", be, "--headless", "10", "--screenshot", str(shot)],
            out_dir, env, scratch / f"pruned_sandbox3d_{be}",
        )
        require(rc == 0, f"Pruned PhysicsSandbox3D ({be}) failed rc={rc}:\n{out}\n{err}")
        require(vis_seen == 0, f"Pruned PhysicsSandbox3D ({be}) fullscreen manifest opened a visible window in headless mode!")
        require(shot.is_file(), f"Pruned PhysicsSandbox3D ({be}) missing screenshot {shot}")
        w, h, rgba = decode_rgba_png(shot)
        full_st = analyze_region(w, h, rgba, 0, 0, w, h)
        hud_st = analyze_region(w, h, rgba, 20, 20, 260, 140)
        sky_st = analyze_region(w, h, rgba, w - 200, 20, w - 20, 120)
        require(full_st["unique_bins"] >= 10, f"Pruned PhysicsSandbox3D ({be}) frame looks blank: {full_st}")
        require(hud_st["mean_b"] < sky_st["mean_b"] - 25.0,
                f"Pruned PhysicsSandbox3D ({be}) missing RuntimeUI HUD overlay (hud={hud_st}, sky={sky_st})")
        print(
            f"[check_standalone_player] pruned_sandbox3d ({be})=PASS "
            f"({w}x{h}, bins={int(full_st['unique_bins'])}, hudB={hud_st['mean_b']:.1f} vs skyB={sky_st['mean_b']:.1f}, 0 visible)"
        )


def run_quiet_gate(build_dir: Path) -> None:
    player_exe = build_dir / "bin" / "CascadedPlayer.exe"
    require(player_exe.is_file(), f"Missing {player_exe}")
    env = clean_env()

    # 1. Negative CLI tests
    r_help = subprocess.run([str(player_exe), "--help"], env=env, capture_output=True, text=True, timeout=15)
    require(r_help.returncode == 0 and "PlayerManifest.json" in r_help.stdout, f"--help failed: {r_help.returncode}")

    r_no_mf = subprocess.run([str(player_exe)], cwd=tempfile.gettempdir(), env=env, capture_output=True, text=True, timeout=15)
    require(r_no_mf.returncode != 0, "Expected non-zero exit when PlayerManifest.json is missing")

    r_bad_be = subprocess.run([str(player_exe), "--backend", "opengl"], env=env, capture_output=True, text=True, timeout=15)
    require(r_bad_be.returncode != 0, "Expected non-zero exit on invalid --backend")

    r_miss_mf = subprocess.run([str(player_exe), "--manifest", "nonexistent_manifest.json"], env=env, capture_output=True, text=True, timeout=15)
    require(r_miss_mf.returncode != 0, "Expected non-zero exit on missing --manifest")

    r_bad_w = subprocess.run([str(player_exe), "--width", "100"], env=env, capture_output=True, text=True, timeout=15)
    require(r_bad_w.returncode != 0, "Expected non-zero exit on out-of-range --width")

    r_bad_h = subprocess.run([str(player_exe), "--height", "99999"], env=env, capture_output=True, text=True, timeout=15)
    require(r_bad_h.returncode != 0, "Expected non-zero exit on out-of-range --height")

    r_bad_asm = subprocess.run([str(player_exe), "--project", str(REPO_ROOT / "Samples" / "PhysicsSandbox3D"), "--assembly", "no_such_game.dll"], env=env, capture_output=True, text=True, timeout=15)
    require(r_bad_asm.returncode != 0, "Expected non-zero exit on missing --assembly")
    print("[check_standalone_player] negative_cli_checks=PASS")

    scratch = Path(tempfile.mkdtemp(prefix="cascaded-standalone-quiet-"))
    try:
        # 2. Export & verify TwoPass2D (ZERO optional packages, ZERO .scene, ZERO editor/CEF/ImGui/WebView2)
        exp_2d = scratch / "TwoPass2D"
        export_project(REPO_ROOT / "Samples" / "TwoPass2D", exp_2d, build_dir, backend="all")
        leaked_2d = [
            p.name
            for p in exp_2d.rglob("*.dll")
            if any(tok in p.name.lower() for tok in ("jolt", "math3d", "audio", "runtimeui"))
        ]
        require(not leaked_2d, f"TwoPass2D export leaked optional package DLLs: {leaked_2d}")
        require(not (exp_2d / "CAResources").exists(), "TwoPass2D export must not contain CAResources/")

        exe_2d = exp_2d / "CascadedPlayer.exe"
        for be in ("vulkan", "d3d12"):
            shot = scratch / f"twopass2d_{be}.png"
            rc, vis_seen, out, err = run_headless_monitored(
                [str(exe_2d), "--backend", be, "--headless", "6", "--screenshot", str(shot)],
                exp_2d,
                env,
                scratch / f"twopass2d_{be}",
            )
            require(rc == 0, f"TwoPass2D ({be}) failed rc={rc}:\n{out}\n{err}")
            require(vis_seen == 0, f"TwoPass2D ({be}) opened visible window in headless mode!")
            require(shot.is_file(), f"TwoPass2D ({be}) missing screenshot {shot}")
            w, h, rgba = decode_rgba_png(shot)
            st = analyze_region(w, h, rgba, 0, 0, w, h)
            require(st["unique_bins"] >= 2, f"TwoPass2D ({be}) screenshot looks blank: {st}")
            print(f"[check_standalone_player] TwoPass2D ({be})=PASS ({w}x{h}, bins={int(st['unique_bins'])}, 0 visible)")

        # 3. Export & verify PhysicsSandbox3D (outside-repo zero-arg manifest boot, zero CAResources/.wav, HUD + 3D rendered)
        exp_3d = scratch / "PhysicsSandbox3D"
        export_project(REPO_ROOT / "Samples" / "PhysicsSandbox3D", exp_3d, build_dir, backend="all")
        require(not (exp_3d / "CAResources").exists(), "PhysicsSandbox3D export must not contain CAResources/")
        require((exp_3d / "CAAssets" / "Scenes" / "Sandbox.scene").is_file(), "Missing CAAssets/Scenes/Sandbox.scene in export")
        require((exp_3d / "CAAssets" / "UI" / "SandboxHud.rml").is_file(), "Missing CAAssets/UI/SandboxHud.rml in export")
        require((exp_3d / "CAAssets" / "Audio" / "Jump.aud").is_file(), "Missing pre-imported CAAssets/Audio/Jump.aud in export")
        require(not list(exp_3d.rglob("*.wav")), "Raw .wav source file leaked into export!")

        exe_3d = exp_3d / "CascadedPlayer.exe"
        # Negative path-escape & hostile PlayerManifest.json tests
        r_esc = subprocess.run(
            [str(exe_3d), "--scene", "../PlayerManifest.json", "--headless", "2"],
            cwd=str(exp_3d),
            env=env,
            capture_output=True,
            text=True,
            timeout=15,
        )
        require(r_esc.returncode != 0, "Path-escaping --scene override must fail")

        bad_json = scratch / "malformed.json"
        bad_json.write_text('{ "projectName": "Broken", "assetRoot": "CAAssets", GARBAGE_NO_CLOSE', encoding="utf-8")
        r_bad_json = subprocess.run(
            [str(exe_3d), "--manifest", str(bad_json), "--headless", "2"],
            cwd=str(exp_3d),
            env=env,
            capture_output=True,
            text=True,
            timeout=15,
        )
        require(r_bad_json.returncode != 0, "Malformed truncated PlayerManifest.json must be rejected")

        bad_dim = exp_3d / "bad_dim_manifest.json"
        bad_dim.write_text(
            json.dumps({
                "projectName": "PhysicsSandbox3D",
                "defaultScene": "Scenes/Sandbox.scene",
                "defaultBackend": "vulkan",
                "gameAssembly": "Game/GameScripts.dll",
                "assetRoot": "CAAssets",
                "windowWidth": 99999,
                "windowHeight": 720,
            }),
            encoding="utf-8",
        )
        r_bad_dim = subprocess.run(
            [str(exe_3d), "--manifest", str(bad_dim), "--headless", "2"],
            cwd=str(exp_3d),
            env=env,
            capture_output=True,
            text=True,
            timeout=15,
        )
        bad_dim.unlink(missing_ok=True)
        require(r_bad_dim.returncode != 0, "Out-of-range manifest windowWidth must be rejected")

        nested_mf = exp_3d / "nested_manifest.json"
        nested_mf.write_text(
            json.dumps({
                "metadata": {"defaultScene": "Wrong.scene", "windowWidth": 400},
                "projectName": "PhysicsSandbox3D",
                "defaultScene": "Scenes/Sandbox.scene",
                "defaultBackend": "vulkan",
                "gameAssembly": "Game/GameScripts.dll",
                "assetRoot": "CAAssets",
                "windowWidth": 1280,
                "windowHeight": 720,
            }),
            encoding="utf-8",
        )
        rc_nested, vis_nested, out_n, err_n = run_headless_monitored(
            [str(exe_3d), "--manifest", str(nested_mf), "--headless", "2"],
            exp_3d,
            env,
            scratch / "nested_mf",
        )
        nested_mf.unlink(missing_ok=True)
        require(rc_nested == 0 and vis_nested == 0, f"Nested metadata JSON manifest failed rc={rc_nested}:\n{out_n}\n{err_n}")

        # Adversarial export guard: missing .aud referenced by .cue and stray .png in CAAssets/ must both be rejected
        clone_proj = scratch / "CloneMissingAud"
        shutil.copytree(REPO_ROOT / "Samples" / "PhysicsSandbox3D", clone_proj, ignore=shutil.ignore_patterns("bin", "obj", "Export"))
        for aud in (clone_proj / "CAAssets").rglob("*.aud"):
            aud.unlink()
        ed_mf_path = clone_proj / "EditorProject.json"
        ed_mf = json.loads(ed_mf_path.read_text(encoding="utf-8-sig"))
        ed_mf["gameAssembly"] = str((REPO_ROOT / "out" / "samples" / "PhysicsSandbox3D" / "GameScripts.dll").resolve())
        ed_mf_path.write_text(json.dumps(ed_mf, indent=2), encoding="utf-8")
        r_miss_aud = subprocess.run(
            [sys.executable, "-B", str(REPO_ROOT / "Tools" / "export_standalone.py"),
             "--project", str(clone_proj), "--output", str(scratch / "BadAudOut"),
             "--build-dir", str(build_dir), "--backend", "vulkan"],
            cwd=REPO_ROOT, env=env, capture_output=True, text=True, timeout=30,
        )
        require(r_miss_aud.returncode != 0 and ".aud" in (r_miss_aud.stderr + r_miss_aud.stdout),
                f"export_standalone must reject missing referenced .aud: rc={r_miss_aud.returncode} {r_miss_aud.stdout} {r_miss_aud.stderr}")

        (clone_proj / "CAAssets" / "stray.png").write_bytes(b"\x89PNG\r\n\x1a\n")
        r_png = subprocess.run(
            [sys.executable, "-B", str(REPO_ROOT / "Tools" / "check_assets.py"), "--project", str(clone_proj)],
            cwd=REPO_ROOT, env=env, capture_output=True, text=True, timeout=15,
        )
        require(r_png.returncode != 0, "check_assets.py must reject raw .png inside CAAssets/")
        print("[check_standalone_player] hostile_manifest_and_missing_aud_checks=PASS")

        for be in ("vulkan", "d3d12"):
            shot = scratch / f"sandbox3d_{be}.png"
            # Notice: NO --project, NO --manifest, NO --scene, NO --assembly! Pure PlayerManifest.json boot!
            rc, vis_seen, out, err = run_headless_monitored(
                [str(exe_3d), "--backend", be, "--headless", "10", "--screenshot", str(shot)],
                exp_3d,
                env,
                scratch / f"sandbox3d_{be}",
            )
            require(rc == 0, f"PhysicsSandbox3D ({be}) failed rc={rc}:\n{out}\n{err}")
            require(vis_seen == 0, f"PhysicsSandbox3D ({be}) opened visible window in headless mode!")
            require(shot.is_file(), f"PhysicsSandbox3D ({be}) missing screenshot {shot}")
            w, h, rgba = decode_rgba_png(shot)
            full_st = analyze_region(w, h, rgba, 0, 0, w, h)
            hud_st = analyze_region(w, h, rgba, 20, 20, 260, 140)
            sky_st = analyze_region(w, h, rgba, w - 200, 20, w - 20, 120)
            require(full_st["unique_bins"] >= 10, f"PhysicsSandbox3D ({be}) frame looks blank: {full_st}")
            # Top-left HUD card is dark navy glass (mean_b > mean_r, darker than bright sky blue on top-right)
            require(hud_st["mean_b"] < sky_st["mean_b"] - 25.0,
                    f"PhysicsSandbox3D ({be}) missing top-left RuntimeUI HUD overlay (hud={hud_st}, sky={sky_st})")
            print(
                f"[check_standalone_player] PhysicsSandbox3D ({be})=PASS "
                f"({w}x{h}, bins={int(full_st['unique_bins'])}, hudB={hud_st['mean_b']:.1f} vs skyB={sky_st['mean_b']:.1f}, 0 visible)"
            )

        # 4. PKG-02 real pruned export E2E on a sandbox clone with orphan distractors + publish defaults
        run_pruned_export_case(build_dir, scratch, env)

        # 5. PKG-03 managed split purity + fail-closed check when Scripting.Editor.dll is absent
        tools_dir = str(REPO_ROOT / "Tools")
        if tools_dir not in sys.path:
            sys.path.insert(0, tools_dir)
        import export_standalone as exp_mod

        for label, exp_root in (("TwoPass2D", exp_2d), ("PhysicsSandbox3D", exp_3d)):
            require(not list(exp_root.rglob("*Scripting.Editor*")), f"{label} leaked Scripting.Editor")
            require(not list(exp_root.rglob("*WebView2*")), f"{label} leaked WebView2")
            dep_violations, dep_summary = exp_mod.audit_export_dependencies(exp_root)
            require(not dep_violations, f"{label} 3-channel dependency audit failed: {dep_violations}")
            require(dep_summary.get("clrChecked", 0) >= 2, f"{label} unexpected clrChecked: {dep_summary}")

        # Verify CascadedEditor.exe fails closed when Scripting.Editor.dll is removed (CASCADED_EDITOR=1)
        no_ed_bin = scratch / "editor_missing_assembly_bin"
        no_ed_bin.mkdir(parents=True, exist_ok=True)
        src_bin = build_dir / "bin"
        for item in src_bin.iterdir():
            low = item.name.lower()
            if low.startswith("scripting.editor"):
                continue
            if item.is_file() and item.suffix.lower() in (".exe", ".dll", ".json"):
                shutil.copy2(item, no_ed_bin / item.name)
        for sub in ("EditorConfigs", "EditorShaders", "EditorShaders.shader-manifests", "PresentationShaders", "PresentationShaders.shader-manifests"):
            if (src_bin / sub).is_dir():
                shutil.copytree(src_bin / sub, no_ed_bin / sub)
        r_no_ed = subprocess.run(
            [str(no_ed_bin / "CascadedEditor.exe"), "--project-manager", "--backend", "vulkan", "--headless", "2"],
            cwd=str(no_ed_bin),
            env=env,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=30,
        )
        combined_ed = r_no_ed.stdout + "\n" + r_no_ed.stderr
        require(r_no_ed.returncode == 3, f"CascadedEditor.exe without Scripting.Editor.dll must fail closed (rc=3), got {r_no_ed.returncode}:\n{combined_ed}")
        require("Scripting.Editor.dll" in combined_ed, f"Fail-closed error must name Scripting.Editor.dll:\n{combined_ed}")
        print("[check_standalone_player] pkg03_purity_and_fail_closed_editor=PASS")
    finally:
        shutil.rmtree(scratch, ignore_errors=True)
    print("PASS check_standalone_player: clean-env quiet gate (2D + 3D + zero-bloat + zero-arg manifest + screenshots) verified")


def capture_window_client_rgba(hwnd: int, out_png: Path) -> tuple[int, int, bytes]:
    user32 = ctypes.windll.user32
    gdi32 = ctypes.windll.gdi32

    class RECT(ctypes.Structure):
        _fields_ = [("left", wt.LONG), ("top", wt.LONG), ("right", wt.LONG), ("bottom", wt.LONG)]

    class BITMAPINFOHEADER(ctypes.Structure):
        _fields_ = [
            ("biSize", wt.DWORD), ("biWidth", wt.LONG), ("biHeight", wt.LONG),
            ("biPlanes", wt.WORD), ("biBitCount", wt.WORD), ("biCompression", wt.DWORD),
            ("biSizeImage", wt.DWORD), ("biXPelsPerMeter", wt.LONG), ("biYPelsPerMeter", wt.LONG),
            ("biClrUsed", wt.DWORD), ("biClrImportant", wt.DWORD),
        ]

    rc = RECT()
    require(bool(user32.GetClientRect(hwnd, ctypes.byref(rc))), "GetClientRect failed")
    w, h = rc.right - rc.left, rc.bottom - rc.top
    require(w > 0 and h > 0, f"Invalid client rect: {w}x{h}")

    class POINT(ctypes.Structure):
        _fields_ = [("x", wt.LONG), ("y", wt.LONG)]

    pt = POINT(0, 0)
    user32.ClientToScreen(hwnd, ctypes.byref(pt))

    hdc_screen = user32.GetDC(0)
    hdc_mem = gdi32.CreateCompatibleDC(hdc_screen)
    hbmp = gdi32.CreateCompatibleBitmap(hdc_screen, w, h)
    old = gdi32.SelectObject(hdc_mem, hbmp)
    try:
        gdi32.BitBlt(hdc_mem, 0, 0, w, h, hdc_screen, pt.x, pt.y, 0x00CC0020)
        bmi = BITMAPINFOHEADER()
        bmi.biSize = ctypes.sizeof(BITMAPINFOHEADER)
        bmi.biWidth = w
        bmi.biHeight = -h  # top-down
        bmi.biPlanes = 1
        bmi.biBitCount = 32
        bmi.biCompression = 0
        buf = ctypes.create_string_buffer(w * h * 4)
        gdi32.GetDIBits(hdc_mem, hbmp, 0, h, buf, ctypes.byref(bmi), 0)
        bgra = buf.raw
        rgba = bytearray(len(bgra))
        rgba[0::4] = bgra[2::4]
        rgba[1::4] = bgra[1::4]
        rgba[2::4] = bgra[0::4]
        rgba[3::4] = b"\xff" * (w * h)
        # Write PNG via zlib
        raw = bytearray()
        stride = w * 4
        for y in range(h):
            raw.append(0)
            raw.extend(rgba[y * stride : (y + 1) * stride])
        comp = zlib.compress(bytes(raw), level=6)

        def chunk(ctype: bytes, payload: bytes) -> bytes:
            return struct.pack(">I", len(payload)) + ctype + payload + struct.pack(">I", zlib.crc32(ctype + payload) & 0xFFFFFFFF)

        ihdr = struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)
        out_png.parent.mkdir(parents=True, exist_ok=True)
        out_png.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", comp) + chunk(b"IEND", b""))
        return w, h, bytes(rgba)
    finally:
        gdi32.SelectObject(hdc_mem, old)
        gdi32.DeleteObject(hbmp)
        gdi32.DeleteDC(hdc_mem)
        user32.ReleaseDC(0, hdc_screen)


def is_desktop_interactive() -> bool:
    user32 = ctypes.windll.user32
    hdesk = user32.OpenInputDesktop(0, False, 0x0001)
    if not hdesk:
        return False
    user32.CloseDesktop(hdesk)
    return True


def send_vk(vk: int, hold_s: float = 0.08) -> None:
    user32 = ctypes.windll.user32
    scan = user32.MapVirtualKeyW(vk, 0)
    user32.keybd_event(vk, scan, 0, 0)
    time.sleep(hold_s)
    user32.keybd_event(vk, scan, 0x0002, 0)


def send_left_click_client(hwnd: int, cx: int, cy: int, hold_s: float = 0.05) -> None:
    user32 = ctypes.windll.user32

    class POINT(ctypes.Structure):
        _fields_ = [("x", wt.LONG), ("y", wt.LONG)]

    pt = POINT(cx, cy)
    user32.ClientToScreen(hwnd, ctypes.byref(pt))
    user32.SetCursorPos(pt.x, pt.y)
    time.sleep(0.05)
    user32.mouse_event(0x0002, 0, 0, 0, 0)  # LEFTDOWN
    time.sleep(hold_s)
    user32.mouse_event(0x0004, 0, 0, 0, 0)  # LEFTUP


def send_left_drag_client(hwnd: int, x0: int, y0: int, x1: int, y1: int) -> None:
    user32 = ctypes.windll.user32

    class POINT(ctypes.Structure):
        _fields_ = [("x", wt.LONG), ("y", wt.LONG)]

    p0 = POINT(x0, y0)
    p1 = POINT(x1, y1)
    user32.ClientToScreen(hwnd, ctypes.byref(p0))
    user32.ClientToScreen(hwnd, ctypes.byref(p1))
    user32.SetCursorPos(p0.x, p0.y)
    time.sleep(0.05)
    user32.mouse_event(0x0002, 0, 0, 0, 0)
    for step in range(1, 7):
        nx = int(p0.x + (p1.x - p0.x) * step / 6)
        ny = int(p0.y + (p1.y - p0.y) * step / 6)
        user32.SetCursorPos(nx, ny)
        time.sleep(0.025)
    user32.mouse_event(0x0004, 0, 0, 0, 0)


def _wait_player_pipe(pid: int, instance_dir: Path, timeout_s: float = 20.0) -> str:
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        if instance_dir.is_dir():
            for p in instance_dir.glob("*.json"):
                try:
                    meta = json.loads(p.read_text(encoding="utf-8"))
                except Exception:
                    continue
                if int(meta.get("pid", 0)) == pid and meta.get("pipeName"):
                    return str(meta["pipeName"])
        time.sleep(0.05)
    raise RuntimeError(f"Timed out waiting for CascadedPlayer CommandBus pipe (pid={pid})")


def _player_rpc(pipe_name: str, method: str, params: dict | None = None, timeout_ms: int = 10000) -> dict:
    tools_dir = str(REPO_ROOT / "Tools")
    if tools_dir not in sys.path:
        sys.path.insert(0, tools_dir)
    import cascaded  # noqa: E402
    resp = cascaded.rpc_call(pipe_name, method, params or {}, timeout_ms)
    if "error" in resp:
        raise RuntimeError(f"Player RPC '{method}' failed: {resp['error']}")
    return resp.get("result", {})


def run_interactive_backend(build_dir: Path, backend: str, shots_dir: Path, input_mode: str = "background") -> None:
    user32 = ctypes.windll.user32
    try:
        user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))  # DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
    except Exception:
        pass
    is_bg = (input_mode == "background")
    scratch = Path(tempfile.mkdtemp(prefix=f"cascaded-standalone-live-{backend}-"))
    if shots_dir.exists():
        shutil.rmtree(shots_dir, ignore_errors=True)
    shots_dir.mkdir(parents=True, exist_ok=True)
    try:
        exp_3d = scratch / "PhysicsSandbox3D"
        export_project(REPO_ROOT / "Samples" / "PhysicsSandbox3D", exp_3d, build_dir, backend=backend)
        exe_3d = exp_3d / "CascadedPlayer.exe"
        out_log = scratch / "stdout.log"
        err_log = scratch / "stderr.log"
        out_f = out_log.open("w", encoding="utf-8", errors="replace")
        err_f = err_log.open("w", encoding="utf-8", errors="replace")
        env = clean_env()
        instance_dir = scratch / "instances"
        if is_bg:
            instance_dir.mkdir(parents=True, exist_ok=True)
            env["CASCADED_INSTANCE_DIR"] = str(instance_dir)
            cmd = [str(exe_3d), "--background-input"]
        else:
            # Pure zero-arg launch! PlayerManifest.json sets defaultBackend = backend.
            cmd = [str(exe_3d)]
        proc = subprocess.Popen(
            cmd,
            cwd=str(exp_3d),
            env=env,
            stdout=out_f,
            stderr=err_f,
        )
        try:
            hwnd = 0
            pipe_name = ""
            if is_bg:
                pipe_name = _wait_player_pipe(proc.pid, instance_dir, timeout_s=20.0)
            deadline = time.monotonic() + 20.0
            while time.monotonic() < deadline:
                require(proc.poll() is None, f"CascadedPlayer exited prematurely rc={proc.returncode}")
                wins = count_visible_windows_for_pid(proc.pid)
                if wins:
                    require(len(wins) == 1, f"Expected single player window, got {len(wins)}: {wins}")
                    hwnd = wins[0][0]
                    break
                time.sleep(0.1)
            require(hwnd != 0, f"CascadedPlayer ({backend}) window did not appear")

            def assert_no_focus_steal(stage: str) -> None:
                if not is_bg:
                    return
                fg = user32.GetForegroundWindow()
                if fg:
                    fg_pid = wt.DWORD(0)
                    user32.GetWindowThreadProcessId(fg, ctypes.byref(fg_pid))
                    require(int(fg_pid.value) != proc.pid,
                            f"Background-input CascadedPlayer ({backend}) stole OS foreground focus at {stage}!")

            def capture_frame(out_png: Path) -> tuple[int, int, bytes]:
                assert_no_focus_steal(f"capture:{out_png.name}")
                if is_bg:
                    _player_rpc(pipe_name, "player.screenshot", {"path": str(out_png).replace("\\", "/")}, timeout_ms=15000)
                    return decode_rgba_png(out_png)
                return capture_window_client_rgba(hwnd, out_png)

            def bg_or_fg_key(glfw_key: int, vk: int, hold_s: float = 0.08) -> None:
                if is_bg:
                    _player_rpc(pipe_name, "input.key", {"key": glfw_key, "action": "down"})
                    time.sleep(hold_s)
                    _player_rpc(pipe_name, "input.key", {"key": glfw_key, "action": "up"})
                else:
                    send_vk(vk, hold_s=hold_s)
                assert_no_focus_steal(f"key:{glfw_key}")

            def bg_or_fg_click(cx: int, cy: int, hold_s: float = 0.06) -> None:
                if is_bg:
                    _player_rpc(pipe_name, "input.mouse_move", {"x": float(cx), "y": float(cy)})
                    time.sleep(0.03)
                    _player_rpc(pipe_name, "input.mouse_button", {"button": 0, "action": "down", "x": float(cx), "y": float(cy)})
                    time.sleep(hold_s)
                    _player_rpc(pipe_name, "input.mouse_button", {"button": 0, "action": "up", "x": float(cx), "y": float(cy)})
                else:
                    send_left_click_client(hwnd, cx, cy, hold_s=hold_s)
                assert_no_focus_steal(f"click:{cx},{cy}")

            def bg_or_fg_drag(x0: int, y0: int, x1: int, y1: int) -> None:
                if is_bg:
                    _player_rpc(pipe_name, "input.mouse_move", {"x": float(x0), "y": float(y0)})
                    time.sleep(0.03)
                    _player_rpc(pipe_name, "input.mouse_button", {"button": 0, "action": "down", "x": float(x0), "y": float(y0)})
                    time.sleep(0.04)
                    for step in range(1, 7):
                        nx = x0 + (x1 - x0) * step / 6.0
                        ny = y0 + (y1 - y0) * step / 6.0
                        _player_rpc(pipe_name, "input.mouse_move", {"x": float(nx), "y": float(ny)})
                        time.sleep(0.025)
                    _player_rpc(pipe_name, "input.mouse_button", {"button": 0, "action": "up", "x": float(x1), "y": float(y1)})
                else:
                    send_left_drag_client(hwnd, x0, y0, x1, y1)
                assert_no_focus_steal("drag")

            if is_bg:
                assert_no_focus_steal("startup")
                _player_rpc(pipe_name, "input.focus", {"focused": True})
            else:
                user32.ShowWindow(hwnd, 9)
                user32.SetForegroundWindow(hwnd)

            # Wait for first rendered GPU frame (pipeline compile + first swapchain present)
            img0 = None
            render_deadline = time.monotonic() + 15.0
            while time.monotonic() < render_deadline:
                require(proc.poll() is None, f"CascadedPlayer exited while waiting for first frame rc={proc.returncode}")
                time.sleep(0.25)
                if not is_bg:
                    user32.SetForegroundWindow(hwnd)
                try:
                    cand = capture_frame(shots_dir / "01_initial.png")
                except Exception:
                    continue
                interior = analyze_region(*cand, 40, 40, cand[0] - 40, cand[1] - 40)
                if interior["unique_bins"] >= 8:
                    img0 = cand
                    break
            require(img0 is not None, f"CascadedPlayer ({backend}) never presented a non-blank frame within 15s")
            if not is_bg:
                require(user32.GetForegroundWindow() == hwnd, f"Could not bring CascadedPlayer ({backend}) to foreground")
                time.sleep(0.35)
                img0 = capture_frame(shots_dir / "01_initial.png")

            # 1. Baseline 3D + HUD frame
            w0, h0, _ = img0
            hud0 = analyze_region(*img0, 20, 20, 260, 140)
            sky0 = analyze_region(*img0, w0 - 200, 20, w0 - 20, 120)
            require(hud0["mean_b"] < sky0["mean_b"] - 25.0, f"Missing HUD on standalone window ({backend}): hud={hud0}, sky={sky0}")
            print(f"[standalone:{backend}:{input_mode}] 1_launch_and_hud=PASS ({w0}x{h0}, 1 window)")

            # 2. WASD + Space gameplay input (D strafes clear of the front orange crate, then W + Space)
            bg_or_fg_key(ord("D"), ord("D"), hold_s=0.35)
            bg_or_fg_key(ord("W"), ord("W"), hold_s=0.25)
            bg_or_fg_key(32, 0x20, hold_s=0.10)  # Space
            time.sleep(0.25)
            img_move = capture_frame(shots_dir / "02_after_wasd_jump.png")
            move_diff = region_mean_diff(img0, img_move, 0, 0, w0, h0)
            require(move_diff > 1.5, f"WASD+Space did not change standalone player frame ({backend}): diff={move_diff:.2f}")
            print(f"[standalone:{backend}:{input_mode}] 2_wasd_jump_gameplay=PASS (diff={move_diff:.2f})")

            # 3. Click HUD '菜单' button -> Pause & Audio Settings overlay opens!
            bg_or_fg_click(68, 86, hold_s=0.06)
            time.sleep(0.30)
            img_pause = capture_frame(shots_dir / "03_pause_menu_clicked.png")
            center_diff = region_mean_diff(img_move, img_pause, w0 // 3, h0 // 3, 2 * w0 // 3, 2 * h0 // 3)
            require(center_diff > 10.0, f"Clicking HUD menu button did not open Pause overlay ({backend}): centerDiff={center_diff:.2f}")
            print(f"[standalone:{backend}:{input_mode}] 3_hud_button_click_pause_menu=PASS (centerDiff={center_diff:.2f})")

            # 4. Drag master volume slider thumb left, click '继续游戏', then verify Esc opens/closes Pause overlay.
            bg_or_fg_drag(736, 327, 620, 327)
            time.sleep(0.25)
            img_drag = capture_frame(shots_dir / "04_after_slider_drag.png")
            slider_diff = region_mean_diff(img_pause, img_drag, 560, 315, 795, 340)
            require(slider_diff > 2.5, f"Dragging master volume slider did not update UI ({backend}): sliderDiff={slider_diff:.2f}")
            bg_or_fg_click(562, 419, hold_s=0.06)  # '继续游戏' button
            time.sleep(0.30)
            img_resumed_btn = capture_frame(shots_dir / "05_resumed_after_button.png")
            btn_resume_diff = region_mean_diff(img_drag, img_resumed_btn, w0 // 3, h0 // 3, 2 * w0 // 3, 2 * h0 // 3)
            require(btn_resume_diff > 10.0, f"Clicking '继续游戏' button did not close Pause overlay ({backend}): diff={btn_resume_diff:.2f}")
            bg_or_fg_key(256, 0x1B, hold_s=0.06)  # GLFW_KEY_ESCAPE = 256
            time.sleep(0.25)
            img_esc_open = capture_frame(shots_dir / "05b_pause_after_esc.png")
            esc_open_diff = region_mean_diff(img_resumed_btn, img_esc_open, w0 // 3, h0 // 3, 2 * w0 // 3, 2 * h0 // 3)
            require(esc_open_diff > 10.0, f"Pressing Esc did not open Pause overlay ({backend}): diff={esc_open_diff:.2f}")
            bg_or_fg_key(256, 0x1B, hold_s=0.06)  # Esc closes pause overlay
            time.sleep(0.25)
            img_resumed = capture_frame(shots_dir / "05c_resumed_after_esc.png")
            resume_diff = region_mean_diff(img_esc_open, img_resumed, w0 // 3, h0 // 3, 2 * w0 // 3, 2 * h0 // 3)
            require(resume_diff > 10.0, f"Pressing Esc did not close Pause overlay ({backend}): resumeDiff={resume_diff:.2f}")
            print(f"[standalone:{backend}:{input_mode}] 4_slider_drag_button_resume_and_esc_toggle=PASS (sliderDiff={slider_diff:.2f}, btnDiff={btn_resume_diff:.2f}, escDiff={resume_diff:.2f})")

            # 5. Resize -> verify non-blank frame -> minimize -> restore -> WM_CLOSE clean exit
            if is_bg:
                _player_rpc(pipe_name, "window.state", {"action": "resize", "width": 960, "height": 540})
            else:
                user32.SetWindowPos(hwnd, 0, 120, 80, 960, 540, 0x0004)  # SWP_NOZORDER
            time.sleep(0.35)
            img_resized = capture_frame(shots_dir / "06_after_resize.png")
            rw, rh, _ = img_resized
            require(rw != w0 or rh != h0, f"Window resize did not change client rect ({backend}): {(rw, rh)} vs {(w0, h0)}")
            resized_stats = analyze_region(*img_resized, 40, 40, rw - 40, rh - 40)
            require(resized_stats["unique_bins"] >= 8, f"Resized frame blank ({backend}): {resized_stats}")
            if is_bg:
                _player_rpc(pipe_name, "window.state", {"action": "minimize"})
                time.sleep(0.35)
                _player_rpc(pipe_name, "window.state", {"action": "restore"})
                time.sleep(0.35)
                assert_no_focus_steal("after_restore")
            else:
                user32.ShowWindow(hwnd, 6)  # SW_MINIMIZE
                time.sleep(0.35)
                user32.ShowWindow(hwnd, 9)  # SW_RESTORE
                time.sleep(0.35)
            user32.PostMessageW(hwnd, 0x0010, 0, 0)  # WM_CLOSE
            proc.wait(timeout=12)
            out_f.close()
            err_f.close()
            out = out_log.read_text(encoding="utf-8", errors="replace")
            err = err_log.read_text(encoding="utf-8", errors="replace")
            require(proc.returncode == 0, f"CascadedPlayer ({backend}) non-zero exit rc={proc.returncode}:\n{out}\n{err}")
            print(f"[standalone:{backend}:{input_mode}] 5_resize_minimize_restore_and_clean_exit=PASS (resized={rw}x{rh}, shots={shots_dir})")
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait(timeout=5)
            try:
                out_f.close()
            except Exception:
                pass
            try:
                err_f.close()
            except Exception:
                pass
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Verify CascadedPlayer.exe and standalone export (PKG-01 / ED-11).")
    parser.add_argument("--build-dir", default=str(REPO_ROOT / "out" / "build" / "x64-relWithDebugInfo"))
    parser.add_argument("--interactive", action="store_true")
    parser.add_argument("--input-mode", choices=["background", "foreground"], default="background")
    parser.add_argument("--backends", nargs="+", choices=["vulkan", "d3d12"], default=["vulkan", "d3d12"])
    parser.add_argument("--simulate-blocked", action="store_true")
    args = parser.parse_args(argv)
    build_dir = Path(args.build_dir).resolve()

    if not args.interactive:
        run_quiet_gate(build_dir)
        return 0

    if args.input_mode == "foreground" and (args.simulate_blocked or not is_desktop_interactive()):
        print("ENVIRONMENT_BLOCKED: Interactive unlocked desktop required for --interactive --input-mode foreground verification.")
        return EXIT_ENVIRONMENT_BLOCKED
    if args.simulate_blocked:
        print("ENVIRONMENT_BLOCKED: Simulated blocked desktop.")
        return EXIT_ENVIRONMENT_BLOCKED

    for be in args.backends:
        run_interactive_backend(build_dir, be, REPO_ROOT / "tmp" / f"standalone-shots-{be}", input_mode=args.input_mode)
    print(f"PASS check_standalone_player --interactive ({args.input_mode}): verified player loop on {args.backends}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
