#!/usr/bin/env python3
"""End-to-end external-project & read-only Engine SDK verification suite (PROJ-01).

Runs completely outside the source repository (in %TEMP%) with stripped CASCADED_* env:
1. Stages a self-contained Engine SDK via Tools/stage_engine_sdk.py and snapshots all files/mtimes.
2. Creates Empty, 2D, and 3D external projects via <SDK>/tools/cascaded_project.py new.
3. Validates check_assets.py (0 errors) and cascaded_project.py info on all 3 projects.
4. Verifies cold-start auto-compilation of an unbuilt external project (TwoDApp) in CascadedEditor.exe.
5. Builds all 3 projects via <SDK>/tools/cascaded_project.py build and verifies package isolation.
6. Verifies dual-backend headless loading of all 3 projects via <SDK>/bin/CascadedEditor.exe.
7. Verifies live .cs + .slang hot-reload on external ThreeDApp (observing shader_active & shader_assembly increment).
8. Exports 2D and 3D external projects via <SDK>/tools/export_standalone.py and runs zero-arg
   CascadedPlayer.exe --headless --screenshot on Vulkan & D3D12, asserting non-blank rendered pixels.
9. Verifies all negative cases (non-empty dir, illegal name, unknown package, SDK-dir target,
   missing CascadedEngineSdk CASCADED001, unknown MSBuild package CASCADED003, malformed JSON, v2 path escape).
10. Verifies strict read-only zero-write invariant on the Engine SDK directory.

Uses explicit require() checks (never bare assert) so it is safe under `python -O`.
"""
from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wt
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
import zlib
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
WM_CLOSE = 0x0010


def require(cond: bool, message: str) -> None:
    if not cond:
        raise RuntimeError(f"FAIL: {message}")


def clean_env(extra: dict[str, str] | None = None) -> dict[str, str]:
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("CASCADED_")}
    if extra:
        env.update(extra)
    return env


def run_logged(
    cmd: list[str],
    *,
    cwd: Path,
    env: dict[str, str],
    log_path: Path,
    timeout: int = 180,
) -> tuple[int, str]:
    log_path.parent.mkdir(parents=True, exist_ok=True)
    with log_path.open("wb") as fh:
        proc = subprocess.run(
            cmd,
            cwd=cwd,
            env=env,
            stdout=fh,
            stderr=subprocess.STDOUT,
            timeout=timeout,
        )
    text = log_path.read_text(encoding="utf-8", errors="replace")
    return proc.returncode, text


def snapshot_directory(root: Path) -> dict[str, tuple[int, int]]:
    snap: dict[str, tuple[int, int]] = {}
    for item in sorted(root.rglob("*")):
        rel = item.relative_to(root).as_posix()
        st = item.stat()
        if item.is_file():
            snap[rel] = (st.st_size, st.st_mtime_ns)
        elif item.is_dir():
            snap[rel + "/"] = (-1, 0)
    return snap


def close_pid_windows(pid: int) -> int:
    user32 = ctypes.windll.user32
    hwnds: list[int] = []
    EnumWindowsProc = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)

    def _cb(hwnd: int, _lparam: int) -> bool:
        wpid = wt.DWORD(0)
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(wpid))
        if wpid.value == pid:
            hwnds.append(hwnd)
        return True

    user32.EnumWindows(EnumWindowsProc(_cb), 0)
    for h in hwnds:
        user32.PostMessageW(h, WM_CLOSE, 0, 0)
    return len(hwnds)


def parse_readings(path: Path) -> dict[str, str]:
    result: dict[str, str] = {}
    if not path.is_file():
        return result
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return result
    for line in text.splitlines():
        if "=" in line and not line.startswith("["):
            k, v = line.split("=", 1)
            result[k.strip()] = v.strip()
    return result


def decode_rgba_png(path: Path, label: str) -> tuple[int, int, bytes]:
    require(path.is_file(), f"{label}: screenshot missing at {path}")
    data = path.read_bytes()
    require(data[:8] == b"\x89PNG\r\n\x1a\n", f"{label}: expected PNG signature at {path}")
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
            require(bit_depth == 8 and color_type in (2, 6), f"{label}: unsupported PNG {bit_depth}/{color_type}")
        elif ctype == b"IDAT":
            idat.extend(chunk)
        elif ctype == b"IEND":
            break
    require(w >= 64 and h >= 64, f"{label}: unexpected PNG dimensions {w}x{h}")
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


def check_png_non_blank(png_path: Path, label: str) -> None:
    width, height, pixels = decode_rgba_png(png_path, label)
    step = max(1, (width * height) // 4096)
    colors: set[tuple[int, int, int]] = set()
    non_zero = 0
    for i in range(0, width * height, step):
        off = i * 4
        rgb = (pixels[off], pixels[off + 1], pixels[off + 2])
        colors.add(rgb)
        if rgb != (0, 0, 0):
            non_zero += 1
    require(non_zero > 0, f"{label}: screenshot is completely black")
    require(len(colors) >= 4, f"{label}: screenshot looks flat/blank (only {len(colors)} unique sampled colors)")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Verify PROJ-01 external projects and read-only Engine SDK.")
    parser.add_argument(
        "--build-dir",
        default=str(REPO_ROOT / "out" / "build" / "x64-relWithDebugInfo"),
        help="Engine CMake build directory",
    )
    parser.add_argument("--keep-temp", action="store_true", help="Preserve temporary external workspace on exit")
    args = parser.parse_args(argv)

    build_dir = Path(args.build_dir).resolve()
    work_root = Path(tempfile.mkdtemp(prefix="cascaded-ext-proj-")).resolve()
    logs_dir = work_root / "logs"
    logs_dir.mkdir(parents=True, exist_ok=True)
    print(f"[check_external_project] build_dir={build_dir} | work_root={work_root}", flush=True)

    try:
        # Ensure work_root is strictly outside the source repository.
        try:
            work_root.relative_to(REPO_ROOT)
            raise RuntimeError(f"work_root must be outside repository: {work_root}")
        except ValueError:
            pass

        # 1. Assemble standalone Engine SDK outside repository.
        sdk_dir = work_root / "EngineSDK"
        rc, out = run_logged(
            [sys.executable, "-B", str(REPO_ROOT / "Tools" / "stage_engine_sdk.py"),
             "--build-dir", str(build_dir), "--output", str(sdk_dir)],
            cwd=REPO_ROOT,
            env=clean_env(),
            log_path=logs_dir / "stage_sdk.log",
            timeout=240,
        )
        require(rc == 0, f"stage_engine_sdk.py failed (rc={rc}):\n{out}")
        # SDK-01: verify staged RuntimeUI default shader & sdk/docs onboarding docs (without unshipped Ecs.md).
        sdk_runtimeui_shader = sdk_dir / "sdk" / "packages" / "RuntimeUI" / "resources" / "Shaders" / "RuntimeUi.slang"
        require(sdk_runtimeui_shader.is_file(), f"Missing staged RuntimeUI shader: {sdk_runtimeui_shader}")
        for doc_name in ("SDK-Quickstart.md", "project-rendering.md", "RuntimeUI.md"):
            require((sdk_dir / "sdk" / "docs" / doc_name).is_file(), f"Missing staged SDK doc: sdk/docs/{doc_name}")
        require(not (sdk_dir / "sdk" / "docs" / "Ecs.md").exists(), "Unexpected unshipped sdk/docs/Ecs.md")
        sdk_before = snapshot_directory(sdk_dir)
        print(f"  [1/10] Staged standalone Engine SDK ({len(sdk_before)} entries)", flush=True)

        proj_cli = sdk_dir / "tools" / "cascaded_project.py"
        assets_cli = sdk_dir / "tools" / "check_assets.py"
        export_cli = sdk_dir / "tools" / "export_standalone.py"
        editor_exe = sdk_dir / "bin" / "CascadedEditor.exe"

        # 2. Create Empty, 2D, 3D external projects completely outside repo with stripped env.
        projects_root = work_root / "Projects"
        projects_root.mkdir(parents=True, exist_ok=True)
        specs = [
            ("EmptyApp", "empty", []),
            ("TwoDApp", "2d", []),
            ("ThreeDApp", "3d", ["Math3D", "Rendering"]),
        ]
        proj_dirs: dict[str, Path] = {}
        for name, tmpl, expected_pkgs in specs:
            pdir = projects_root / name
            proj_dirs[name] = pdir
            rc, out = run_logged(
                [sys.executable, "-B", str(proj_cli), "new", str(pdir), "--name", name, "--template", tmpl],
                cwd=projects_root,
                env=clean_env(),
                log_path=logs_dir / f"new_{name}.log",
            )
            require(rc == 0, f"cascaded_project.py new {name} failed (rc={rc}):\n{out}")
            require(not (pdir / "build.py").exists(), f"{name}: must not contain handwritten build.py")
            if "RuntimeUI" not in expected_pkgs:
                require(
                    not (pdir / "CAResources" / "Shaders" / "RuntimeUi.slang").exists(),
                    f"{name}: non-RuntimeUI project must not receive CAResources/Shaders/RuntimeUi.slang",
                )
            csproj_text = (pdir / "Scripting" / "Game" / "Cascaded.Game.csproj").read_text(encoding="utf-8")
            require("..\\..\\..\\.." not in csproj_text, f"{name}: csproj contains repo-relative path")

            # Verify `info` subcommand.
            rc, info_out = run_logged(
                [sys.executable, "-B", str(proj_cli), "info", str(pdir)],
                cwd=projects_root,
                env=clean_env(),
                log_path=logs_dir / f"info_{name}.log",
            )
            require(rc == 0, f"cascaded_project.py info {name} failed (rc={rc}):\n{info_out}")
            info_doc = json.loads(info_out)
            require(info_doc.get("valid") is True, f"{name}: info valid != True")
            require(info_doc.get("schemaVersion") == 2, f"{name}: expected schemaVersion 2")
            require(info_doc.get("name") == name, f"{name}: name mismatch")
            require(info_doc.get("packages") == expected_pkgs, f"{name}: packages mismatch {info_doc.get('packages')}")

            # Verify check_assets.py 0 errors.
            rc, chk_out = run_logged(
                [sys.executable, "-B", str(assets_cli), "--project", str(pdir)],
                cwd=projects_root,
                env=clean_env(),
                log_path=logs_dir / f"check_assets_{name}_pre.log",
            )
            require(rc == 0, f"check_assets.py failed on {name} (rc={rc}):\n{chk_out}")
        print("  [2/10] Created EmptyApp, TwoDApp, ThreeDApp & passed check_assets.py", flush=True)

        # 3. Cold-start auto-compile test on unbuilt external TwoDApp (no .cascaded/build/GameScripts.dll yet!).
        twod_dir = proj_dirs["TwoDApp"]
        require(not (twod_dir / ".cascaded" / "build" / "GameScripts.dll").exists(), "TwoDApp should start unbuilt")
        cold_readings = logs_dir / "cold_start_readings.txt"
        cold_log = logs_dir / "cold_start_editor.log"
        with cold_log.open("wb") as log_fh:
            cold_proc = subprocess.Popen(
                [str(editor_exe), "--project", str(twod_dir), "--backend", "vulkan", "--headless", "4000"],
                cwd=projects_root,
                env=clean_env({
                    "CASCADED_EDITOR_READINGS_FILE": str(cold_readings),
                    "CASCADED_EDITOR_FRAME_DIAGNOSTICS": "1",
                }),
                stdout=log_fh,
                stderr=subprocess.STDOUT,
            )
            deadline = time.monotonic() + 90.0
            cold_activated = False
            last_cold: dict[str, str] = {}
            while time.monotonic() < deadline:
                if cold_proc.poll() is not None:
                    break
                last_cold = parse_readings(cold_readings)
                active_ver = int(last_cold.get("shader_active", "0") or "0")
                asm_id = last_cold.get("shader_assembly", "")
                if active_ver >= 1 and asm_id and asm_id != "00000000-0000-0000-0000-000000000000":
                    cold_activated = True
                    break
                time.sleep(0.25)
            if cold_proc.poll() is None:
                close_pid_windows(cold_proc.pid)
                try:
                    cold_proc.wait(timeout=20)
                except subprocess.TimeoutExpired:
                    cold_proc.kill()
                    cold_proc.wait(timeout=5)
        cold_text = cold_log.read_text(encoding="utf-8", errors="replace")
        require(
            cold_activated,
            f"Cold-start auto-compile on unbuilt TwoDApp failed. readings={last_cold}\nlog:\n{cold_text[-2000:]}",
        )
        require(cold_proc.returncode == 0, f"Cold-start editor exited with rc={cold_proc.returncode}:\n{cold_text[-2000:]}")
        print(
            f"  [3/10] Cold-start auto-compile passed (shader_active={last_cold.get('shader_active')}, "
            f"assembly={last_cold.get('shader_assembly')})",
            flush=True,
        )

        # 4. Build all 3 external projects via <SDK>/tools/cascaded_project.py build and verify package isolation.
        for name, _, expected_pkgs in specs:
            pdir = proj_dirs[name]
            rc, out = run_logged(
                [sys.executable, "-B", str(proj_cli), "build", str(pdir), "--backend", "all"],
                cwd=projects_root,
                env=clean_env(),
                log_path=logs_dir / f"build_{name}.log",
                timeout=180,
            )
            require(rc == 0, f"cascaded_project.py build {name} failed (rc={rc}):\n{out}")
            build_out = pdir / ".cascaded" / "build"
            require((build_out / "GameScripts.dll").is_file(), f"{name}: missing .cascaded/build/GameScripts.dll")
            present_pkgs = {
                p.name.lower()
                for p in build_out.iterdir()
                if p.is_file() and p.name.lower().startswith("cascaded.") and p.suffix.lower() == ".dll"
            }
            expected_dlls = {f"cascaded.{pkg.lower()}.dll" for pkg in expected_pkgs}
            require(
                present_pkgs == expected_dlls,
                f"{name}: optional package mismatch. present={sorted(present_pkgs)} expected={sorted(expected_dlls)}",
            )
            if "Jolt" not in expected_pkgs:
                require(not (build_out / "CascadedJoltNative.dll").exists(), f"{name}: Jolt native leaked")
            if "Audio" not in expected_pkgs:
                require(not (build_out / "CascadedAudioNative.dll").exists(), f"{name}: Audio native leaked")
            if "RuntimeUI" not in expected_pkgs:
                require(not (build_out / "CascadedRuntimeUiNative.dll").exists(), f"{name}: RuntimeUI native leaked")

            rc, chk_out = run_logged(
                [sys.executable, "-B", str(assets_cli), "--project", str(pdir)],
                cwd=projects_root,
                env=clean_env(),
                log_path=logs_dir / f"check_assets_{name}_post.log",
            )
            require(rc == 0, f"check_assets.py post-build failed on {name} (rc={rc}):\n{chk_out}")
        print("  [4/10] Built all 3 external projects & verified strict package isolation", flush=True)

        # 5. Dual-backend headless load of all 3 projects via standalone Engine SDK CascadedEditor.exe.
        for name, _, _ in specs:
            pdir = proj_dirs[name]
            for backend in ("vulkan", "d3d12"):
                rc, out = run_logged(
                    [str(editor_exe), "--project", str(pdir), "--backend", backend, "--headless", "10"],
                    cwd=projects_root,
                    env=clean_env(),
                    log_path=logs_dir / f"editor_{name}_{backend}.log",
                    timeout=120,
                )
                require(rc == 0, f"External SDK Editor {name}/{backend} failed (rc={rc}):\n{out[-2000:]}")
                require("boundFrames=10" in out, f"External SDK Editor {name}/{backend} missing boundFrames=10:\n{out[-1500:]}")
        print("  [5/10] External SDK CascadedEditor.exe dual-backend headless load passed (6/6)", flush=True)

        # 6. Live .cs + .slang hot-reload on external ThreeDApp via standalone SDK CascadedEditor.exe.
        threed_dir = proj_dirs["ThreeDApp"]
        reload_readings = logs_dir / "hot_reload_readings.txt"
        reload_log = logs_dir / "hot_reload_editor.log"
        with reload_log.open("wb") as log_fh:
            reload_proc = subprocess.Popen(
                [str(editor_exe), "--project", str(threed_dir), "--backend", "vulkan", "--headless", "6000"],
                cwd=projects_root,
                env=clean_env({
                    "CASCADED_EDITOR_READINGS_FILE": str(reload_readings),
                    "CASCADED_EDITOR_FRAME_DIAGNOSTICS": "1",
                }),
                stdout=log_fh,
                stderr=subprocess.STDOUT,
            )
            base_readings: dict[str, str] = {}
            deadline = time.monotonic() + 45.0
            while time.monotonic() < deadline:
                if reload_proc.poll() is not None:
                    break
                cur = parse_readings(reload_readings)
                if cur.get("shader_assembly") and cur.get("shader_assembly") != "00000000-0000-0000-0000-000000000000":
                    base_readings = cur
                    break
                time.sleep(0.2)
            require(
                bool(base_readings),
                f"Hot-reload baseline never became ready:\n{reload_log.read_text(encoding='utf-8', errors='replace')[-2000:]}",
            )
            base_active = int(base_readings.get("shader_active", "0") or "0")
            base_asm = base_readings.get("shader_assembly", "")

            # Edit both .slang and .cs in the external 3D project on disk (ED-12: ForwardPbr.slang).
            slang_file = threed_dir / "CAResources" / "Shaders" / "ForwardPbr.slang"
            slang_src = slang_file.read_text(encoding="utf-8")
            slang_file.write_text(
                slang_src + "\n// ED-12 live hot-reload probe\n",
                encoding="utf-8",
            )
            cs_file = threed_dir / "CAResources" / "Game" / "GameProject.cs"
            cs_src = cs_file.read_text(encoding="utf-8")
            cs_file.write_text(
                cs_src.replace("public void OnEngineReady() { }", "public void OnEngineReady() { /* hot-reloaded */ }"),
                encoding="utf-8",
            )

            reloaded = False
            after_readings: dict[str, str] = {}
            deadline = time.monotonic() + 90.0
            while time.monotonic() < deadline:
                if reload_proc.poll() is not None:
                    break
                cur = parse_readings(reload_readings)
                cur_active = int(cur.get("shader_active", "0") or "0")
                cur_asm = cur.get("shader_assembly", "")
                if cur_active > base_active and cur_asm and cur_asm != base_asm:
                    reloaded = True
                    after_readings = cur
                    break
                time.sleep(0.25)
            if reload_proc.poll() is None:
                close_pid_windows(reload_proc.pid)
                try:
                    reload_proc.wait(timeout=20)
                except subprocess.TimeoutExpired:
                    reload_proc.kill()
                    reload_proc.wait(timeout=5)
        reload_text = reload_log.read_text(encoding="utf-8", errors="replace")
        require(
            reloaded,
            f"External ThreeDApp live .cs+.slang hot-reload failed. base={base_readings} last={parse_readings(reload_readings)}\n"
            f"log:\n{reload_text[-2500:]}",
        )
        require(reload_proc.returncode == 0, f"Hot-reload editor exited rc={reload_proc.returncode}:\n{reload_text[-2000:]}")
        print(
            f"  [6/10] External ThreeDApp live .cs+.slang hot-reload passed "
            f"(shader_active {base_active}->{after_readings.get('shader_active')}, assembly changed)",
            flush=True,
        )

        # 6b. Live non-code asset auto-reimport & hot-reload (ASSET-07) on external TwoDApp via standalone SDK Editor.
        def _make_solid_png(r: int, g: int, b: int) -> bytes:
            def _chunk(ctype: bytes, payload: bytes) -> bytes:
                crc = zlib.crc32(ctype + payload) & 0xFFFFFFFF
                return struct.pack(">I", len(payload)) + ctype + payload + struct.pack(">I", crc)
            ihdr = struct.pack(">IIBBBBB", 1, 1, 8, 6, 0, 0, 0)
            idat = zlib.compress(bytes([0, r, g, b, 255]))
            return b"\x89PNG\r\n\x1a\n" + _chunk(b"IHDR", ihdr) + _chunk(b"IDAT", idat) + _chunk(b"IEND", b"")

        reimp_readings = logs_dir / "asset_reimport_readings.txt"
        reimp_log = logs_dir / "asset_reimport_editor.log"
        reimp_tmp = work_root / "reimp_tmp"
        reimp_tmp.mkdir(parents=True, exist_ok=True)
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
            sock.bind(("127.0.0.1", 0))
            reimp_port = sock.getsockname()[1]
        with reimp_log.open("wb") as log_fh:
            reimp_proc = subprocess.Popen(
                [str(editor_exe), "--project", str(twod_dir), "--backend", "vulkan", "--headless", "6000"],
                cwd=projects_root,
                env=clean_env({
                    "CASCADED_TMP_DIR": str(reimp_tmp),
                    "CASCADED_EDITOR_PORT": str(reimp_port),
                    "CASCADED_EDITOR_READINGS_FILE": str(reimp_readings),
                    "CASCADED_EDITOR_FRAME_DIAGNOSTICS": "1",
                    "CASCADED_ASSET_WATCH_DEBOUNCE_MS": "50",
                }),
                stdout=log_fh,
                stderr=subprocess.STDOUT,
            )

            def _wait_reading(pred, timeout_s: float = 30.0) -> dict[str, str]:
                dl = time.monotonic() + timeout_s
                last: dict[str, str] = {}
                while time.monotonic() < dl:
                    if reimp_proc.poll() is not None:
                        break
                    last = parse_readings(reimp_readings)
                    if pred(last):
                        return last
                    time.sleep(0.1)
                return last

            try:
                base_r = _wait_reading(lambda r: r.get("asset_watch_active") == "1", 30.0)
                require(
                    base_r.get("asset_watch_active") == "1",
                    f"ASSET-07 watcher not active on external TwoDApp: {base_r}\n{reimp_log.read_text(encoding='utf-8', errors='replace')[-1500:]}",
                )
                base_cnt = int(base_r.get("asset_reimport_count", "0") or "0")
                base_gen = int(base_r.get("asset_hot_reload_gen", "0") or "0")
                iso_assets = reimp_tmp / f"ed-{reimp_proc.pid}" / "CAAssets"
                require(iso_assets.is_dir(), f"Isolated headless CAAssets root missing: {iso_assets}")

                # Add valid PNG + OBJ into CAResources/ while editor is running
                live_png = twod_dir / "CAResources" / "Textures" / "LiveTile.png"
                live_obj = twod_dir / "CAResources" / "Models" / "LiveTri.obj"
                live_png.parent.mkdir(parents=True, exist_ok=True)
                live_obj.parent.mkdir(parents=True, exist_ok=True)
                red_png = _make_solid_png(220, 40, 30)
                live_png.write_bytes(red_png)
                live_obj.write_text("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", encoding="utf-8")

                r1 = _wait_reading(
                    lambda r: int(r.get("asset_reimport_count", "0") or "0") >= base_cnt + 2
                    and int(r.get("asset_hot_reload_gen", "0") or "0") > base_gen,
                    20.0,
                )
                require(
                    int(r1.get("asset_reimport_count", "0") or "0") >= base_cnt + 2
                    and int(r1.get("asset_hot_reload_gen", "0") or "0") > base_gen,
                    f"ASSET-07 live PNG/OBJ auto-reimport failed: {r1}",
                )
                live_tex = iso_assets / "Textures" / "LiveTile.tex"
                live_mesh = iso_assets / "Models" / "LiveTri.mesh"
                require(live_tex.is_file() and live_tex.read_bytes()[:4] == b"CATX", f"Expected valid CATX at {live_tex}")
                require(live_mesh.is_file() and live_mesh.read_bytes()[:4] == b"CAMH", f"Expected valid CAMH at {live_mesh}")
                tex_bytes_v1 = live_tex.read_bytes()

                # ED-08: Live HTTP /api/thumb verification against running EditorService (200 PNG, 304 ETag, HEAD, 200 .tex PNG, 4xx guards)
                def _thumb_req(rel_path: str, *, method: str = "GET", headers: dict[str, str] | None = None) -> tuple[int, dict[str, str], bytes]:
                    url = f"http://localhost:{reimp_port}/api/thumb?path={urllib.parse.quote(rel_path, safe='/')}"
                    req = urllib.request.Request(url, method=method, headers=headers or {})
                    try:
                        with urllib.request.urlopen(req, timeout=10) as resp:
                            return resp.status, {k.lower(): v for k, v in resp.headers.items()}, resp.read()
                    except urllib.error.HTTPError as he:
                        body = he.read() if method != "HEAD" else b""
                        return he.code, {k.lower(): v for k, v in he.headers.items()}, body

                st_png, hdr_png, body_png = _thumb_req("Textures/LiveTile.png")
                require(st_png == 200 and body_png == red_png and "image/png" in hdr_png.get("content-type", ""),
                        f"ED-08 /api/thumb PNG failed: status={st_png} ct={hdr_png.get('content-type')} len={len(body_png)}")
                etag_png = hdr_png.get("etag", "")
                require(bool(etag_png), f"ED-08 /api/thumb PNG missing ETag: {hdr_png}")

                st_304, _, body_304 = _thumb_req("Textures/LiveTile.png", headers={"If-None-Match": etag_png})
                require(st_304 == 304 and len(body_304) == 0, f"ED-08 /api/thumb ETag 304 failed: status={st_304} len={len(body_304)}")

                st_head, hdr_head, body_head = _thumb_req("Textures/LiveTile.png", method="HEAD")
                require(st_head == 200 and len(body_head) == 0 and int(hdr_head.get("content-length", "0")) == len(red_png),
                        f"ED-08 /api/thumb HEAD failed: status={st_head} cl={hdr_head.get('content-length')} len={len(body_head)}")

                st_tex, hdr_tex, body_tex = _thumb_req("Textures/LiveTile.tex")
                require(st_tex == 200 and "image/png" in hdr_tex.get("content-type", "") and body_tex[:8] == b"\x89PNG\r\n\x1a\n",
                        f"ED-08 /api/thumb CATX .tex failed: status={st_tex} ct={hdr_tex.get('content-type')} hdr={body_tex[:8]!r}")

                st_trav, _, _ = _thumb_req("../EditorProject.json")
                require(st_trav in (400, 403), f"ED-08 /api/thumb traversal should return 400/403, got {st_trav}")
                st_cs, _, _ = _thumb_req("Game/GameProject.cs")
                require(st_cs == 415, f"ED-08 /api/thumb .cs should return 415, got {st_cs}")
                st_post, _, _ = _thumb_req("Textures/LiveTile.png", method="POST")
                require(st_post == 405, f"ED-08 /api/thumb POST should return 405, got {st_post}")

                cnt_after_add = int(r1["asset_reimport_count"])
                skip_before = int(r1.get("asset_reimport_skipped", "0") or "0")

                # Overwrite with identical PNG -> hash skip (no redundant import) & exact .tex bytes preserved
                live_png.write_bytes(red_png)
                r2 = _wait_reading(lambda r: int(r.get("asset_reimport_skipped", "0") or "0") > skip_before, 15.0)
                require(
                    int(r2.get("asset_reimport_skipped", "0") or "0") > skip_before
                    and int(r2.get("asset_reimport_count", "0") or "0") == cnt_after_add
                    and live_tex.read_bytes() == tex_bytes_v1,
                    f"ASSET-07 identical PNG overwrite should skip without reimporting: {r2}",
                )

                # Overwrite with corrupt PNG -> error counter increments, editor stays alive & on-disk LiveTile.tex preserved byte-for-byte
                err_before = int(r2.get("asset_reimport_errors", "0") or "0")
                live_png.write_bytes(b"\x89PNG\x00\x01")
                r3 = _wait_reading(lambda r: int(r.get("asset_reimport_errors", "0") or "0") > err_before, 15.0)
                require(
                    int(r3.get("asset_reimport_errors", "0") or "0") > err_before
                    and "LiveTile.png" in r3.get("asset_last_error", "")
                    and live_tex.read_bytes() == tex_bytes_v1,
                    f"ASSET-07 corrupt PNG error or old-product preservation failed: {r3}",
                )

                # Recover with valid green PNG -> count increments, last_error clears & LiveTile.tex bytes updated
                live_png.write_bytes(_make_solid_png(30, 210, 60))
                r4 = _wait_reading(lambda r: int(r.get("asset_reimport_count", "0") or "0") > cnt_after_add, 15.0)
                require(
                    int(r4.get("asset_reimport_count", "0") or "0") > cnt_after_add
                    and r4.get("asset_last_error") == "-"
                    and live_tex.read_bytes() != tex_bytes_v1,
                    f"ASSET-07 recovery after corrupt PNG failed: {r4}",
                )

                # External edit directly under active CAAssets/ (create & modify .rml) -> bumps asset_hot_reload_gen
                gen_before_ext = int(r4.get("asset_hot_reload_gen", "0") or "0")
                ext_rml = iso_assets / "UI" / "ExternalHot.rml"
                ext_rml.parent.mkdir(parents=True, exist_ok=True)
                ext_rml.write_text("<rml><body>v1</body></rml>", encoding="utf-8")
                r5 = _wait_reading(lambda r: int(r.get("asset_hot_reload_gen", "0") or "0") > gen_before_ext, 15.0)
                require(
                    int(r5.get("asset_hot_reload_gen", "0") or "0") > gen_before_ext,
                    f"ASSET-07 external CAAssets/ create did not bump hot_reload_gen: {r5}",
                )
                gen_after_create = int(r5["asset_hot_reload_gen"])
                ext_rml.write_text("<rml><body>v2</body></rml>", encoding="utf-8")
                r6 = _wait_reading(lambda r: int(r.get("asset_hot_reload_gen", "0") or "0") > gen_after_create, 15.0)
                require(
                    int(r6.get("asset_hot_reload_gen", "0") or "0") > gen_after_create,
                    f"ASSET-07 external CAAssets/ modify did not bump hot_reload_gen: {r6}",
                )
            finally:
                if reimp_proc.poll() is None:
                    close_pid_windows(reimp_proc.pid)
                    try:
                        reimp_proc.wait(timeout=20)
                    except subprocess.TimeoutExpired:
                        reimp_proc.kill()
                        reimp_proc.wait(timeout=5)
                # Remove temporary live test inputs so subsequent export stays clean
                shutil.rmtree(twod_dir / "CAResources" / "Textures", ignore_errors=True)
                shutil.rmtree(twod_dir / "CAResources" / "Models", ignore_errors=True)
        require(
            reimp_proc.returncode == 0,
            f"ASSET-07 editor exited rc={reimp_proc.returncode}:\n{reimp_log.read_text(encoding='utf-8', errors='replace')[-2000:]}",
        )
        print("  [6b/10] External TwoDApp live PNG/OBJ auto-reimport, hash-skip, corrupt preservation, recovery & CAAssets external hot-reload passed", flush=True)

        # 7. Export TwoDApp & ThreeDApp via standalone SDK export_standalone.py and run zero-arg CascadedPlayer.exe!
        exports_root = work_root / "Exports"
        shots_root = work_root / "Shots"
        shots_root.mkdir(parents=True, exist_ok=True)
        for name, expected_pkg_dlls in (("TwoDApp", set()), ("ThreeDApp", {"cascaded.math3d.dll", "cascaded.rendering.dll"})):
            pdir = proj_dirs[name]
            exp_dir = exports_root / name
            rc, out = run_logged(
                [
                    sys.executable, "-B", str(export_cli),
                    "--project", str(pdir),
                    "--output", str(exp_dir),
                    "--backend", "all",
                    "--engine-sdk", str(sdk_dir),
                ],
                cwd=projects_root,
                env=clean_env(),
                log_path=logs_dir / f"export_{name}.log",
                timeout=180,
            )
            require(rc == 0, f"export_standalone.py {name} failed (rc={rc}):\n{out}")
            game_dir = exp_dir / "Game"
            exported_pkgs = {
                p.name.lower()
                for p in game_dir.iterdir()
                if p.is_file() and p.name.lower().startswith("cascaded.") and p.suffix.lower() == ".dll"
            }
            require(
                exported_pkgs == expected_pkg_dlls,
                f"Export {name} package leak/mismatch: got={sorted(exported_pkgs)} expected={sorted(expected_pkg_dlls)}",
            )
            require(not (game_dir / "Cascaded.AssetGenerator.dll").exists(), f"Export {name}: Analyzer DLL leaked")

            player_exe = exp_dir / "CascadedPlayer.exe"
            require(player_exe.is_file(), f"Export {name}: missing CascadedPlayer.exe")
            for backend in ("vulkan", "d3d12"):
                shot = shots_root / f"{name}_{backend}.png"
                rc, pout = run_logged(
                    [str(player_exe), "--backend", backend, "--headless", "5", "--screenshot", str(shot)],
                    cwd=exp_dir,
                    env=clean_env(),
                    log_path=logs_dir / f"player_{name}_{backend}.log",
                    timeout=120,
                )
                require(rc == 0, f"Standalone Player {name}/{backend} failed (rc={rc}):\n{pout[-2000:]}")
                check_png_non_blank(shot, f"{name}/{backend}")
        print("  [7/10] External SDK standalone export & dual-backend CascadedPlayer.exe render verified (4/4)", flush=True)

        # 7b. Multi-package combinations (Jolt transitive Math3D, Audio+RuntimeUI, 3d mandatory Math3D) & Unicode paths/scenes.
        multi_specs = [
            (
                "ThreeDJoltApp",
                "3d",
                "Jolt",
                {"cascaded.math3d.dll", "cascaded.rendering.dll", "cascaded.jolt.dll"},
                {"CascadedJoltNative.dll"},
                {"CascadedAudioNative.dll", "CascadedRuntimeUiNative.dll"},
            ),
            (
                "TwoDMultiApp",
                "2d",
                "Audio,RuntimeUI",
                {"cascaded.audio.dll", "cascaded.runtimeui.dll"},
                {"CascadedAudioNative.dll", "CascadedRuntimeUiNative.dll"},
                {"CascadedJoltNative.dll"},
            ),
            (
                "ThreeDAudioApp",
                "3d",
                "Audio",
                {"cascaded.math3d.dll", "cascaded.rendering.dll", "cascaded.audio.dll"},
                {"CascadedAudioNative.dll"},
                {"CascadedJoltNative.dll", "CascadedRuntimeUiNative.dll"},
            ),
        ]
        for mname, mtmpl, mpkgs, expected_managed, expected_native, forbidden_native in multi_specs:
            mdir = projects_root / mname
            rc, out = run_logged(
                [sys.executable, "-B", str(proj_cli), "new", str(mdir), "--name", mname, "--template", mtmpl, "--packages", mpkgs],
                cwd=projects_root,
                env=clean_env(),
                log_path=logs_dir / f"new_{mname}.log",
            )
            require(rc == 0, f"cascaded_project.py new {mname} failed (rc={rc}):\n{out}")
            rc, out = run_logged(
                [sys.executable, "-B", str(proj_cli), "build", str(mdir), "--backend", "vulkan"],
                cwd=projects_root,
                env=clean_env(),
                log_path=logs_dir / f"build_{mname}.log",
                timeout=180,
            )
            require(rc == 0, f"cascaded_project.py build {mname} failed (rc={rc}):\n{out}")
            mbuild = mdir / ".cascaded" / "build"
            present_managed = {
                p.name.lower()
                for p in mbuild.iterdir()
                if p.is_file() and p.name.lower().startswith("cascaded.") and p.suffix.lower() == ".dll"
            }
            require(
                present_managed == expected_managed,
                f"{mname}: multi-package managed DLL mismatch got={sorted(present_managed)} expected={sorted(expected_managed)}",
            )
            for nat in expected_native:
                require((mbuild / nat).is_file(), f"{mname}: missing expected native DLL {nat}")
            for nat in forbidden_native:
                require(not (mbuild / nat).exists(), f"{mname}: unexpected native DLL leaked {nat}")

            if mname in ("ThreeDJoltApp", "TwoDMultiApp"):
                mexp = exports_root / mname
                rc, out = run_logged(
                    [
                        sys.executable, "-B", str(export_cli),
                        "--project", str(mdir),
                        "--output", str(mexp),
                        "--backend", "vulkan",
                        "--engine-sdk", str(sdk_dir),
                    ],
                    cwd=projects_root,
                    env=clean_env(),
                    log_path=logs_dir / f"export_{mname}.log",
                    timeout=180,
                )
                require(rc == 0, f"export_standalone.py {mname} failed (rc={rc}):\n{out}")
                mgame = mexp / "Game"
                exp_managed = {
                    p.name.lower()
                    for p in mgame.iterdir()
                    if p.is_file() and p.name.lower().startswith("cascaded.") and p.suffix.lower() == ".dll"
                }
                require(
                    exp_managed == expected_managed,
                    f"Export {mname}: managed DLL mismatch got={sorted(exp_managed)} expected={sorted(expected_managed)}",
                )
                for nat in expected_native:
                    require((mgame / nat).is_file(), f"Export {mname}: missing expected native DLL {nat}")
                for nat in forbidden_native:
                    require(not (mgame / nat).exists(), f"Export {mname}: unexpected native DLL leaked {nat}")

        # 7c. Non-ASCII (Chinese) project path, Chinese defaultScene, and Chinese CASCADED_TMP_DIR.
        cn_proj = projects_root / "中文工程"
        cn_tmp = work_root / "中文临时目录"
        cn_tmp.mkdir(parents=True, exist_ok=True)
        rc, out = run_logged(
            [sys.executable, "-B", str(proj_cli), "new", str(cn_proj), "--name", "中文工程", "--template", "2d"],
            cwd=projects_root,
            env=clean_env(),
            log_path=logs_dir / "new_cn.log",
        )
        require(rc == 0, f"Chinese project creation failed (rc={rc}):\n{out}")
        orig_scene = cn_proj / "CAAssets" / "Scenes" / "Main.scene"
        cn_scene = cn_proj / "CAAssets" / "Scenes" / "主场景.scene"
        shutil.move(str(orig_scene), str(cn_scene))
        cn_manifest_path = cn_proj / "EditorProject.json"
        cn_manifest = json.loads(cn_manifest_path.read_text(encoding="utf-8"))
        cn_manifest["defaultScene"] = "Scenes/主场景.scene"
        cn_manifest_path.write_text(json.dumps(cn_manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        rc, out = run_logged(
            [sys.executable, "-B", str(proj_cli), "build", str(cn_proj), "--backend", "vulkan"],
            cwd=projects_root,
            env=clean_env({"CASCADED_TMP_DIR": str(cn_tmp)}),
            log_path=logs_dir / "build_cn.log",
            timeout=180,
        )
        require(rc == 0, f"Chinese project build failed (rc={rc}):\n{out}")
        rc, out = run_logged(
            [str(editor_exe), "--project", str(cn_proj), "--backend", "vulkan", "--headless", "5"],
            cwd=projects_root,
            env=clean_env({"CASCADED_TMP_DIR": str(cn_tmp)}),
            log_path=logs_dir / "editor_cn.log",
            timeout=120,
        )
        require(rc == 0, f"Chinese project/tmp/scene Editor headless load failed (rc={rc}):\n{out[-2000:]}")
        require("boundFrames=5" in out, f"Chinese project Editor missing boundFrames=5:\n{out[-1500:]}")
        require("Scenes/主场景.scene" in out, f"Chinese defaultScene not preserved cleanly in Editor log:\n{out[-1500:]}")
        cn_exp = exports_root / "中文导出"
        rc, out = run_logged(
            [
                sys.executable, "-B", str(export_cli),
                "--project", str(cn_proj),
                "--output", str(cn_exp),
                "--backend", "vulkan",
                "--engine-sdk", str(sdk_dir),
            ],
            cwd=projects_root,
            env=clean_env({"CASCADED_TMP_DIR": str(cn_tmp)}),
            log_path=logs_dir / "export_cn.log",
            timeout=180,
        )
        require(rc == 0, f"Chinese project export failed (rc={rc}):\n{out}")
        rc, pout = run_logged(
            [str(cn_exp / "CascadedPlayer.exe"), "--backend", "vulkan", "--headless", "3"],
            cwd=cn_exp,
            env=clean_env({"CASCADED_TMP_DIR": str(cn_tmp)}),
            log_path=logs_dir / "player_cn.log",
            timeout=120,
        )
        require(rc == 0, f"Chinese project standalone player failed (rc={rc}):\n{pout[-2000:]}")
        print("  [7b/10] Multi-package (Jolt, Audio+RuntimeUI, 3D+Audio) & Chinese Unicode paths/scenes/tmp passed", flush=True)

        # 7d. SCRIPT-01: External project with attached EntityBehavior runs in CascadedPlayer.exe and stays inert in Editor Edit mode.
        beh_dir = projects_root / "BehaviorApp"
        rc, out = run_logged(
            [sys.executable, "-B", str(proj_cli), "new", str(beh_dir), "--name", "BehaviorApp", "--template", "2d"],
            cwd=projects_root,
            env=clean_env(),
            log_path=logs_dir / "new_BehaviorApp.log",
        )
        require(rc == 0, f"cascaded_project.py new BehaviorApp failed (rc={rc}):\n{out}")
        beh_cs = beh_dir / "CAResources" / "Game" / "OrbitProofBehavior.cs"
        beh_cs.write_text(
            """using System;
using System.Globalization;
using System.IO;
using Scripting.Managed;
using Scripting.Managed.Scene;

namespace GameScripts
{
    [EntityScript("ext.orbit-proof", DisplayName = "Orbit Proof")]
    public sealed class OrbitProofBehavior : EntityBehavior
    {
        [Inspectable]
        public float StepX = 1.0f;

        [Inspectable]
        public string Tag = "default";

        private int updates;
        private int fixedSteps;

        private static void AppendProof(string line)
        {
            string proof = Environment.GetEnvironmentVariable("TEST_BEHAVIOR_PROOF_FILE");
            if (!string.IsNullOrEmpty(proof))
                File.AppendAllText(proof, line + "\\n");
        }

        public override void OnStart()
        {
            AppendProof($"START:{Tag}:{StepX.ToString("0.###", CultureInfo.InvariantCulture)}");
        }

        public override void OnFixedUpdate(double fixedDeltaSeconds)
        {
            ++fixedSteps;
        }

        public override void OnUpdate(GameUpdateContext update)
        {
            ++updates;
            var p = Transform.Position;
            Transform.Position = SceneValues.Vec(p.x + StepX, p.y, p.z);
        }

        public override void OnDestroy()
        {
            AppendProof($"DESTROY:updates={updates}:fixed={fixedSteps}:x={Transform.Position.x.ToString("0.###", CultureInfo.InvariantCulture)}");
        }
    }
}
""",
            encoding="utf-8",
        )
        beh_scene_path = beh_dir / "CAAssets" / "Scenes" / "Main.scene"
        beh_scene = json.loads(beh_scene_path.read_text(encoding="utf-8"))
        beh_scene["formatVersion"] = 5
        for ent in beh_scene.get("scene", {}).get("entities", []):
            ent.setdefault("components", [])
        require(len(beh_scene["scene"]["entities"]) >= 1, "BehaviorApp Main.scene has no entities")
        beh_scene["scene"]["entities"][0]["scripts"] = [
            {
                "id": "ext.orbit-proof",
                "enabled": True,
                "fields": {"StepX": 2.5, "Tag": "standalone-ok"},
            }
        ]
        beh_scene_path.write_text(json.dumps(beh_scene, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

        rc, out = run_logged(
            [sys.executable, "-B", str(proj_cli), "build", str(beh_dir), "--backend", "vulkan"],
            cwd=projects_root,
            env=clean_env(),
            log_path=logs_dir / "build_BehaviorApp.log",
            timeout=180,
        )
        require(rc == 0, f"BehaviorApp build failed (rc={rc}):\n{out}")
        rc, chk_out = run_logged(
            [sys.executable, "-B", str(assets_cli), "--project", str(beh_dir)],
            cwd=projects_root,
            env=clean_env(),
            log_path=logs_dir / "check_assets_BehaviorApp.log",
        )
        require(rc == 0, f"check_assets.py failed on BehaviorApp (rc={rc}):\n{chk_out}")

        # Editor Edit mode must load cleanly WITHOUT executing EntityBehavior!
        edit_proof = logs_dir / "behavior_edit_proof.txt"
        rc, out = run_logged(
            [str(editor_exe), "--project", str(beh_dir), "--backend", "vulkan", "--headless", "5"],
            cwd=projects_root,
            env=clean_env({"TEST_BEHAVIOR_PROOF_FILE": str(edit_proof)}),
            log_path=logs_dir / "editor_BehaviorApp.log",
            timeout=120,
        )
        require(rc == 0 and "boundFrames=5" in out, f"BehaviorApp Editor load failed (rc={rc}):\n{out[-2000:]}")
        require(not edit_proof.exists(), f"SCRIPT-01 violation: EntityBehavior executed during Editor Edit mode! {edit_proof}")

        # Export standalone and run CascadedPlayer.exe -> MUST run OnStart, OnUpdate, OnFixedUpdate, OnDestroy!
        beh_exp = exports_root / "BehaviorApp"
        rc, out = run_logged(
            [
                sys.executable, "-B", str(export_cli),
                "--project", str(beh_dir),
                "--output", str(beh_exp),
                "--backend", "vulkan",
                "--engine-sdk", str(sdk_dir),
            ],
            cwd=projects_root,
            env=clean_env(),
            log_path=logs_dir / "export_BehaviorApp.log",
            timeout=180,
        )
        require(rc == 0, f"BehaviorApp export failed (rc={rc}):\n{out}")
        player_proof = logs_dir / "behavior_player_proof.txt"
        rc, pout = run_logged(
            [str(beh_exp / "CascadedPlayer.exe"), "--backend", "vulkan", "--headless", "6"],
            cwd=beh_exp,
            env=clean_env({"TEST_BEHAVIOR_PROOF_FILE": str(player_proof)}),
            log_path=logs_dir / "player_BehaviorApp.log",
            timeout=120,
        )
        require(rc == 0, f"BehaviorApp CascadedPlayer.exe failed (rc={rc}):\n{pout[-2000:]}")
        require(player_proof.is_file(), f"BehaviorApp proof file not written by CascadedPlayer.exe:\n{pout[-1500:]}")
        proof_lines = [ln.strip() for ln in player_proof.read_text(encoding="utf-8").splitlines() if ln.strip()]
        require(
            any(ln == "START:standalone-ok:2.5" for ln in proof_lines),
            f"BehaviorApp missing OnStart proof line: {proof_lines}",
        )
        destroy_lines = [ln for ln in proof_lines if ln.startswith("DESTROY:")]
        require(len(destroy_lines) == 1, f"BehaviorApp missing OnDestroy proof line: {proof_lines}")
        # Parse DESTROY:updates=<n>:fixed=<m>:x=<f> numerically so substring traps cannot mask regressions.
        kv = dict(part.split("=", 1) for part in destroy_lines[0].split(":")[1:] if "=" in part)
        beh_updates = int(kv.get("updates", "0"))
        beh_fixed = int(kv.get("fixed", "0"))
        beh_x = float(kv.get("x", "0"))
        require(
            beh_updates >= 1 and beh_fixed >= 1 and beh_x > 0.0,
            f"BehaviorApp OnUpdate/OnFixedUpdate/Transform mutation invalid in CascadedPlayer.exe: {destroy_lines[0]}",
        )
        print(f"  [7d/10] SCRIPT-01 external EntityBehavior verified (edit-mode inert + CascadedPlayer.exe live: {destroy_lines[0]})", flush=True)

        # 7e. SDK-01: Pure read-only Engine SDK external RuntimeUI E2E (auto-provisioned default shader, RegisterGraph,
        #             Chinese HUD + slider/button interaction + BlocksGameplayInput + destroy/recreate single-fire + 960x540 resize)
        #             on BOTH Vulkan and D3D12 with ZERO engine runtime hooks.
        ui_dir = projects_root / "UiProbe"
        rc, out = run_logged(
            [
                sys.executable, "-B", str(proj_cli), "new", str(ui_dir),
                "--name", "UiProbe", "--template", "2d", "--packages", "RuntimeUI",
            ],
            cwd=projects_root,
            env=clean_env(),
            log_path=logs_dir / "new_UiProbe.log",
        )
        require(rc == 0, f"cascaded_project.py new UiProbe failed (rc={rc}):\n{out}")
        ui_proj_shader = ui_dir / "CAResources" / "Shaders" / "RuntimeUi.slang"
        require(ui_proj_shader.is_file(), f"UiProbe missing auto-provisioned {ui_proj_shader}")
        require(
            ui_proj_shader.read_bytes() == sdk_runtimeui_shader.read_bytes(),
            "UiProbe auto-provisioned RuntimeUi.slang differs from SDK source shader",
        )

        ui_assets_dir = ui_dir / "CAAssets" / "UI"
        ui_assets_dir.mkdir(parents=True, exist_ok=True)
        (ui_assets_dir / "Hud.rcss").write_text(
            """body, div, button, input { display: block; }
body {
    margin: 0;
    padding: 0;
    width: 100%;
    height: 100%;
    pointer-events: none;
    font-family: sans-serif;
    font-size: 16px;
    color: #ffffff;
}
#hud-panel {
    position: absolute;
    left: 24px;
    top: 24px;
    width: 340px;
    height: 210px;
    background-color: rgba(24, 34, 56, 235);
    border: 2px #58a6ff;
    pointer-events: auto;
}
#hud-title {
    position: absolute;
    left: 16px;
    top: 14px;
    width: 300px;
    height: 30px;
    font-size: 20px;
    color: #ffffff;
}
#hud-val {
    position: absolute;
    left: 16px;
    top: 52px;
    width: 300px;
    height: 24px;
    color: #9be9a8;
}
#gain-slider {
    position: absolute;
    left: 16px;
    top: 84px;
    width: 260px;
    height: 26px;
    background-color: #3a4a68;
    pointer-events: auto;
}
#gain-slider sliderbar {
    display: block;
    width: 18px;
    height: 26px;
    background-color: #ffcc00;
}
#reset-btn {
    position: absolute;
    left: 16px;
    top: 128px;
    width: 120px;
    height: 38px;
    background-color: #e05a2b;
    color: #ffffff;
    pointer-events: auto;
}
""",
            encoding="utf-8",
        )
        (ui_assets_dir / "Hud.rml").write_text(
            """<rml>
<head>
  <link type="text/rcss" href="Hud.rcss" />
</head>
<body data-model="hud">
  <div id="hud-panel">
    <div id="hud-title">中文控制台</div>
    <div id="hud-val">{{ value_text }}</div>
    <input id="gain-slider" type="range" min="0" max="1" step="0.05" data-value="gain" />
    <button id="reset-btn" data-event-click="reset('btn')">重置</button>
  </div>
</body>
</rml>
""",
            encoding="utf-8",
        )

        (ui_dir / "CAResources" / "Game" / "GameProject.cs").write_text(
            """using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using Cascaded.RuntimeUI;
using Scripting.Generated.Bindings;
using Scripting.Generated.Graph;
using Scripting.Managed;
using Gfx = Scripting.Generated.Bindings.GraphicsBackend;

public sealed class GameProject : IGameScript, IProjectRendering
{
    public void RegisterPipelines(RenderPipelines registrations)
    {
        registrations.RegisterGraph(ViewportPurpose.Preview, () => new UiProbePipeline(false));
        registrations.RegisterGraph(ViewportPurpose.Game, () => new UiProbePipeline(true));
    }

    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}

internal sealed class UiProbePipeline : IViewportPipeline
{
    private static readonly float[] QuadVertices =
    {
        -0.55f, -0.55f,  0.18f, 0.80f, 0.94f,
         0.55f, -0.55f,  0.96f, 0.62f, 0.24f,
         0.55f,  0.55f,  0.34f, 0.88f, 0.56f,

        -0.55f, -0.55f,  0.18f, 0.80f, 0.94f,
         0.55f,  0.55f,  0.34f, 0.88f, 0.56f,
        -0.55f,  0.55f,  0.92f, 0.34f, 0.52f,
    };

    private readonly bool enableHud;
    private RuntimeUiContext ui;
    private RuntimeUiDataModel model;
    private RuntimeUiGpuRenderer renderer;
    private float gain = 0.50f;
    private int resetCount;
    private int renderCount;
    private readonly List<string> proofLines = new();

    public UiProbePipeline(bool enableHud)
    {
        this.enableHud = enableHud;
    }

    private void CreateUiSession(string contentRoot, uint w, uint h)
    {
        DisposeUiSession();
        if (string.IsNullOrWhiteSpace(contentRoot))
            throw new InvalidOperationException("UiProbe missing Scene.ContentRoot");
        gain = 0.50f;
        resetCount = 0;

        ui = new RuntimeUiContext("uiprobe", contentRoot, (int)w, (int)h, 1.0f);
        ui.TryLoadDefaultSystemFonts();
        model = ui.CreateDataModel("hud")
            .BindFloat("gain", gain, v =>
            {
                gain = v;
                model.SetString("value_text", $"增益 {gain.ToString("0.00", CultureInfo.InvariantCulture)}");
            })
            .BindString("value_text", "增益 0.50")
            .BindAction("reset", _ =>
            {
                ++resetCount;
                gain = 0.50f;
                model.SetFloat("gain", gain);
                model.SetString("value_text", "增益 0.50");
            })
            .Seal();

        uint doc = ui.LoadDocument("UI/Hud.rml", showImmediately: true);
        if (doc == 0)
            throw new InvalidOperationException("UiProbe failed to load UI/Hud.rml");
        renderer = new RuntimeUiGpuRenderer();
    }

    private void DisposeUiSession()
    {
        renderer?.Dispose();
        renderer = null;
        ui?.Dispose();
        ui = null;
        model = null;
    }

    private static ViewportNavigation MakeNav(float x, float y, ViewportNavFlags flags)
        => new ViewportNavigation(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.016f, x, y, flags);

    private void FlushProof(string path)
    {
        if (!string.IsNullOrEmpty(path))
            File.WriteAllLines(path, proofLines);
    }

    public bool Render(ViewportFrame frame)
    {
        var layout = new VertexInputsDescriptor
        {
            stride = 20,
            attributes = new[]
            {
                new VertexAttribute { semanticName = "POSITION", format = VertexInputFormat.eR32G32_SFloat, offset = 0 },
                new VertexAttribute { semanticName = "COLOR", format = VertexInputFormat.eR32G32B32_SFloat, offset = 8 },
            },
        };

        var vbuf = Gfx.BufferHandle.FromName("uiprobe_quad_vertices");
        frame.Graph
            .AllocBuffer(vbuf, new Gfx.GPUBufferDescriptor { count = 6, stride = 20 })
            .ScheduleData(vbuf, MemoryMarshal.AsBytes(QuadVertices.AsSpan()).ToArray(), 0, true);

        var clear = AttachmentConfig.Clear(GraphicsClearValue.ClearColor(0.09f, 0.14f, 0.20f, 1.0f));
        frame.Graph.Rast(RenderPass.New(frame.Color, clear)
            .SetShaderInfo(new ShaderInfo { path = "Shaders/Quad2D" })
            .Batch(DrawCallBatch.New()
                .VertexStream("quad", layout)
                .DrawCall(DrawCall.New().SetVertexBuffer("quad", vbuf).Draw(6))));

        if (!enableHud)
            return true;

        string contentRoot = frame.GetSceneSnapshot()?.ContentRoot;
        if (ui == null)
            CreateUiSession(contentRoot, frame.Width, frame.Height);
        else
            ui.SetViewport((int)frame.Width, (int)frame.Height, 1.0f);

        ++renderCount;
        string proofPath = Environment.GetEnvironmentVariable("UIPROBE_PROOF_FILE");
        if (string.IsNullOrEmpty(proofPath))
        {
            var nav = frame.Navigation;
            ui.FeedViewportNavigation(in nav);
        }
        else if (frame.Width == 1280 && frame.Height == 720)
        {
            // Slider absolute coords: left=24+16=40, top=24+84=108, width=260, height=26 (mid y=121)
            // Reset button absolute coords: left=24+16=40, top=24+128=152, width=120, height=38 (center 100,171)
            if (renderCount == 2)
            {
                var emptyNav = MakeNav(900f, 500f, ViewportNavFlags.Hovered | ViewportNavFlags.Focused);
                ui.FeedViewportNavigation(in emptyNav);
                ui.Update(0.016);
                proofLines.Add($"empty_blocks={(ui.BlocksGameplayInput ? 1 : 0)}");
            }
            else if (renderCount == 3)
            {
                var sDown = MakeNav(170f, 121f, ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.LeftPressed | ViewportNavFlags.LeftDown);
                ui.FeedViewportNavigation(in sDown);
                var sDrag = MakeNav(290f, 121f, ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.LeftDown);
                ui.FeedViewportNavigation(in sDrag);
                proofLines.Add($"drag_blocks={(ui.BlocksGameplayInput ? 1 : 0)}");
            }
            else if (renderCount == 4)
            {
                var sUp = MakeNav(290f, 121f, ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.LeftReleased);
                ui.FeedViewportNavigation(in sUp);
                ui.Update(0.016);
                proofLines.Add($"after_drag_gain={gain.ToString("0.00", CultureInfo.InvariantCulture)}");
                proofLines.Add($"after_drag_text={model.GetString("value_text")}");
            }
            else if (renderCount == 5)
            {
                var click = MakeNav(100f, 171f, ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.LeftPressed | ViewportNavFlags.LeftReleased);
                ui.FeedViewportNavigation(in click);
                ui.Update(0.016);
                proofLines.Add($"after_reset_gain={gain.ToString("0.00", CultureInfo.InvariantCulture)}");
                proofLines.Add($"reset_count={resetCount}");
            }
            else if (renderCount == 6)
            {
                // Simulate Play -> Stop -> Play restart lifecycle
                CreateUiSession(contentRoot, frame.Width, frame.Height);
                ui.Update(0.016);
            }
            else if (renderCount == 7)
            {
                var click = MakeNav(100f, 171f, ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.LeftPressed | ViewportNavFlags.LeftReleased);
                ui.FeedViewportNavigation(in click);
                ui.Update(0.016);
                proofLines.Add($"restart_resets={resetCount}");
                FlushProof(proofPath);
            }
        }
        else if (frame.Width == 960 && frame.Height == 540)
        {
            if (renderCount == 2)
            {
                var sDown = MakeNav(170f, 121f, ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.LeftPressed | ViewportNavFlags.LeftDown);
                ui.FeedViewportNavigation(in sDown);
                var sDrag = MakeNav(285f, 121f, ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.LeftDown);
                ui.FeedViewportNavigation(in sDrag);
                proofLines.Add($"resize_w={frame.Width}");
                proofLines.Add($"resize_h={frame.Height}");
                proofLines.Add($"resize_blocks={(ui.BlocksGameplayInput ? 1 : 0)}");
            }
            else if (renderCount == 3)
            {
                var sUp = MakeNav(285f, 121f, ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.LeftReleased);
                ui.FeedViewportNavigation(in sUp);
                ui.Update(0.016);
                proofLines.Add($"resize_gain={gain.ToString("0.00", CultureInfo.InvariantCulture)}");
            }
            else if (renderCount == 4)
            {
                var click = MakeNav(100f, 171f, ViewportNavFlags.Hovered | ViewportNavFlags.Focused | ViewportNavFlags.LeftPressed | ViewportNavFlags.LeftReleased);
                ui.FeedViewportNavigation(in click);
                ui.Update(0.016);
                proofLines.Add($"resize_resets={resetCount}");
                FlushProof(proofPath);
            }
        }

        ui.Update(0.016);
        return renderer.RenderOverlay(frame, ui);
    }

    public void Dispose()
    {
        DisposeUiSession();
    }
}
""",
            encoding="utf-8",
        )

        rc, out = run_logged(
            [sys.executable, "-B", str(proj_cli), "build", str(ui_dir), "--backend", "all"],
            cwd=projects_root,
            env=clean_env(),
            log_path=logs_dir / "build_UiProbe.log",
            timeout=180,
        )
        require(rc == 0, f"UiProbe build failed (rc={rc}):\n{out}")
        rc, chk_out = run_logged(
            [sys.executable, "-B", str(assets_cli), "--project", str(ui_dir)],
            cwd=projects_root,
            env=clean_env(),
            log_path=logs_dir / "check_assets_UiProbe.log",
        )
        require(rc == 0, f"check_assets.py failed on UiProbe (rc={rc}):\n{chk_out}")

        ui_exp = exports_root / "UiProbe"
        rc, out = run_logged(
            [
                sys.executable, "-B", str(export_cli),
                "--project", str(ui_dir),
                "--output", str(ui_exp),
                "--backend", "all",
                "--engine-sdk", str(sdk_dir),
            ],
            cwd=projects_root,
            env=clean_env(),
            log_path=logs_dir / "export_UiProbe.log",
            timeout=180,
        )
        require(rc == 0, f"UiProbe export failed (rc={rc}):\n{out}")

        ui_player = ui_exp / "CascadedPlayer.exe"
        require(ui_player.is_file(), f"UiProbe export missing {ui_player}")
        for backend in ("vulkan", "d3d12"):
            # Invocation 1: pure first-frame screenshot (zero env overrides, zero engine hooks)
            shot1 = shots_root / f"UiProbe_{backend}_first.png"
            rc, pout1 = run_logged(
                [str(ui_player), "--backend", backend, "--headless", "3", "--screenshot", str(shot1)],
                cwd=ui_exp,
                env=clean_env(),
                log_path=logs_dir / f"player_UiProbe_{backend}_1.log",
                timeout=120,
            )
            require(rc == 0, f"UiProbe/{backend} first-frame player failed (rc={rc}):\n{pout1[-2000:]}")
            require("not mounted" not in pout1 and "RuntimeUI upload failed" not in pout1,
                    f"UiProbe/{backend} first-frame emitted RuntimeUI error:\n{pout1[-2000:]}")
            w1, h1, px1 = decode_rgba_png(shot1, f"UiProbe/{backend}/first")
            require((w1, h1) == (1280, 720), f"UiProbe/{backend} first-frame expected 1280x720, got {w1}x{h1}")
            # Verify HUD panel background at (330, 50)
            off_panel = (50 * w1 + 330) * 4
            pr, pg, pb = px1[off_panel], px1[off_panel + 1], px1[off_panel + 2]
            require(pr < 55 and pg < 65 and pb > 35 and pb < 95,
                    f"UiProbe/{backend} HUD panel color unexpected at (330,50): RGB=({pr},{pg},{pb})")
            # Verify orange reset button background at (145, 175) (right side of 120px button, away from left-aligned CJK text)
            off_btn = (175 * w1 + 145) * 4
            br, bg, bb = px1[off_btn], px1[off_btn + 1], px1[off_btn + 2]
            require(br > 180 and 55 < bg < 130 and bb < 80,
                    f"UiProbe/{backend} Reset button color unexpected at (145,175): RGB=({br},{bg},{bb})")
            # Verify Chinese title glyphs inside (36..220, 34..72)
            cjk_bright = 0
            for yy in range(34, 72):
                for xx in range(36, 220):
                    o = (yy * w1 + xx) * 4
                    if px1[o] > 180 and px1[o + 1] > 180 and px1[o + 2] > 180:
                        cjk_bright += 1
            require(cjk_bright >= 20, f"UiProbe/{backend} Chinese HUD title rendered too few bright pixels: {cjk_bright}")
            # Verify 2D scene outside HUD (center-right colorful quad inside x=640..950, y=360..540)
            scene_colors: set[tuple[int, int, int]] = set()
            for yy in range(360, 540, 8):
                for xx in range(640, 950, 8):
                    o = (yy * w1 + xx) * 4
                    scene_colors.add((px1[o], px1[o + 1], px1[o + 2]))
            require(len(scene_colors) >= 8, f"UiProbe/{backend} 2D scene outside HUD looks flat: {len(scene_colors)} colors")

            # Invocation 2: slider drag + BlocksGameplayInput + reset + Play->Stop->Play restart single-fire
            shot2 = shots_root / f"UiProbe_{backend}_interact.png"
            proof2 = logs_dir / f"uiprobe_proof_{backend}_interact.txt"
            rc, pout2 = run_logged(
                [str(ui_player), "--backend", backend, "--headless", "9", "--screenshot", str(shot2)],
                cwd=ui_exp,
                env=clean_env({"UIPROBE_PROOF_FILE": str(proof2)}),
                log_path=logs_dir / f"player_UiProbe_{backend}_2.log",
                timeout=120,
            )
            require(rc == 0, f"UiProbe/{backend} interact player failed (rc={rc}):\n{pout2[-2000:]}")
            require("not mounted" not in pout2 and "RuntimeUI upload failed" not in pout2,
                    f"UiProbe/{backend} interact emitted RuntimeUI error:\n{pout2[-2000:]}")
            kv2 = parse_readings(proof2)
            require(kv2.get("empty_blocks") == "0", f"UiProbe/{backend} empty area blocked gameplay: {kv2}")
            require(kv2.get("drag_blocks") == "1", f"UiProbe/{backend} slider drag did not block gameplay: {kv2}")
            require(float(kv2.get("after_drag_gain", "0")) > 0.70, f"UiProbe/{backend} slider drag gain too low: {kv2}")
            require(kv2.get("after_drag_text") == f"增益 {kv2.get('after_drag_gain')}" and kv2.get("after_drag_text") != "增益 0.50",
                    f"UiProbe/{backend} bound text did not update on slider drag: {kv2}")
            require(kv2.get("after_reset_gain") == "0.50" and kv2.get("reset_count") == "1",
                    f"UiProbe/{backend} reset click failed: {kv2}")
            require(kv2.get("restart_resets") == "1",
                    f"UiProbe/{backend} destroy+recreate reset fired unexpected count: {kv2}")

            # Invocation 3: real 960x540 viewport resize + re-interaction
            shot3 = shots_root / f"UiProbe_{backend}_resize.png"
            proof3 = logs_dir / f"uiprobe_proof_{backend}_resize.txt"
            rc, pout3 = run_logged(
                [
                    str(ui_player), "--backend", backend,
                    "--width", "960", "--height", "540",
                    "--headless", "6", "--screenshot", str(shot3),
                ],
                cwd=ui_exp,
                env=clean_env({"UIPROBE_PROOF_FILE": str(proof3)}),
                log_path=logs_dir / f"player_UiProbe_{backend}_3.log",
                timeout=120,
            )
            require(rc == 0, f"UiProbe/{backend} 960x540 resize player failed (rc={rc}):\n{pout3[-2000:]}")
            w3, h3, _ = decode_rgba_png(shot3, f"UiProbe/{backend}/resize")
            require((w3, h3) == (960, 540), f"UiProbe/{backend} resize screenshot expected 960x540, got {w3}x{h3}")
            kv3 = parse_readings(proof3)
            require(kv3.get("resize_w") == "960" and kv3.get("resize_h") == "540",
                    f"UiProbe/{backend} resize viewport mismatch: {kv3}")
            require(kv3.get("resize_blocks") == "1" and float(kv3.get("resize_gain", "0")) > 0.70 and kv3.get("resize_resets") == "1",
                    f"UiProbe/{backend} post-resize interaction failed: {kv3}")

        print("  [7e/10] SDK-01 external RuntimeUI E2E passed on Vulkan & D3D12 (auto-shader, Chinese HUD, drag/reset/BlocksGameplayInput, restart single-fire, 960x540 resize)", flush=True)

        # 7f. ASSET-06 End-to-End: Real C# --import-artifacts + real HTTP DDC + moved-asset GUID +
        #     sparse sourceless checkout + CLI sync-artifacts + Editor startup auto-hydration +
        #     dual-backend sparse load + zero-manifest export & CascadedPlayer render.
        art_dir = projects_root / "ArtifactCacheApp"
        rc, out = run_logged(
            [sys.executable, "-B", str(proj_cli), "new", str(art_dir), "--name", "ArtifactCacheApp",
             "--template", "3d", "--packages", "Audio"],
            cwd=projects_root,
            env=clean_env(),
            log_path=logs_dir / "new_ArtifactCacheApp.log",
        )
        require(rc == 0, f"cascaded_project.py new ArtifactCacheApp failed (rc={rc}):\n{out}")

        # Author real source PNG, OBJ, and WAV inside CAResources/.
        def _png_chunk(tag: bytes, payload: bytes) -> bytes:
            import zlib as _z
            crc = _z.crc32(tag + payload) & 0xFFFFFFFF
            return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", crc)

        def _write_tiny_png(dst: Path) -> None:
            import zlib as _z
            dst.parent.mkdir(parents=True, exist_ok=True)
            ihdr = struct.pack(">IIBBBBB", 2, 2, 8, 6, 0, 0, 0)
            row = b"\x00" + (b"\x20\x90\xe0\xff" * 2)
            idat = _z.compress(row * 2)
            dst.write_bytes(b"\x89PNG\r\n\x1a\n" + _png_chunk(b"IHDR", ihdr) + _png_chunk(b"IDAT", idat) + _png_chunk(b"IEND", b""))

        def _write_tiny_wav(dst: Path) -> None:
            import math as _m
            dst.parent.mkdir(parents=True, exist_ok=True)
            sr = 22050
            n_frames = sr // 10
            pcm = bytearray()
            for i in range(n_frames):
                v = int(12000 * _m.sin(2.0 * _m.pi * 440.0 * i / sr))
                pcm.extend(struct.pack("<h", v))
            data_size = len(pcm)
            hdr = struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + data_size, b"WAVE", b"fmt ", 16, 1, 1, sr, sr * 2, 2, 16, b"data", data_size)
            dst.write_bytes(hdr + bytes(pcm))

        _write_tiny_png(art_dir / "CAResources" / "Textures" / "Hero.png")
        (art_dir / "CAResources" / "Models").mkdir(parents=True, exist_ok=True)
        (art_dir / "CAResources" / "Models" / "Crate.obj").write_text(
            "v -0.5 -0.5 0.0\nv 0.5 -0.5 0.0\nv 0.0 0.5 0.0\nf 1 2 3\n",
            encoding="utf-8",
        )
        _write_tiny_wav(art_dir / "CAResources" / "Audio" / "Click.wav")

        # Build both Vulkan & D3D12 shaders + GameScripts.dll first.
        for bkn in ("vulkan", "d3d12"):
            rc, out = run_logged(
                [sys.executable, "-B", str(proj_cli), "build", str(art_dir), "--backend", bkn],
                cwd=projects_root,
                env=clean_env(),
                log_path=logs_dir / f"build_ArtifactCacheApp_{bkn}.log",
                timeout=180,
            )
            require(rc == 0, f"ArtifactCacheApp build {bkn} failed (rc={rc}):\n{out}")

        # Start real staged HTTP artifact cache server with Bearer token via env var.
        cache_server_py = sdk_dir / "tools" / "artifact_cache_server.py"
        require(cache_server_py.is_file(), f"staged SDK missing tools/artifact_cache_server.py: {cache_server_py}")
        ddc_storage = work_root / "asset06_http_ddc"
        ddc_storage.mkdir(parents=True, exist_ok=True)
        ddc_token_var = "ASSET06_E2E_DDC_TOKEN"
        ddc_token_val = "e2e-secret-token-987654"
        ddc_env = clean_env({ddc_token_var: ddc_token_val})

        srv_proc = subprocess.Popen(
            [sys.executable, "-B", str(cache_server_py),
             "--storage-dir", str(ddc_storage),
             "--port", "0",
             "--token-env", ddc_token_var,
             "--quiet"],
            cwd=projects_root,
            env=ddc_env,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        try:
            ready_line = srv_proc.stdout.readline().strip()
            require(ready_line.startswith("ARTIFACT_CACHE_SERVER_READY "), f"artifact_cache_server.py did not emit READY: {ready_line!r}")
            ddc_url = ready_line.split(" ", 1)[1].strip()

            # Configure EditorProject.json artifactCache (env-only token, zero plaintext secrets!).
            art_proj_json = art_dir / "EditorProject.json"
            art_proj_doc = json.loads(art_proj_json.read_text(encoding="utf-8"))
            art_proj_doc["artifactCache"] = {
                "localDir": ".cascaded/ddc",
                "remoteUrl": ddc_url,
                "authTokenEnvVar": ddc_token_var,
                "push": True,
            }
            art_proj_json.write_text(json.dumps(art_proj_doc, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

            # Run real C# --import-artifacts --push-cache via cascaded_project.py import-artifacts!
            rc, out = run_logged(
                [sys.executable, "-B", str(proj_cli), "import-artifacts", "--project", str(art_dir), "--push"],
                cwd=projects_root,
                env=ddc_env,
                log_path=logs_dir / "asset06_import_artifacts.log",
                timeout=120,
            )
            require(rc == 0, f"cascaded_project.py import-artifacts failed (rc={rc}):\n{out}")

            manifest_file = art_dir / "AssetArtifacts.json"
            require(manifest_file.is_file(), "import-artifacts must generate <project>/AssetArtifacts.json")
            manifest_doc = json.loads(manifest_file.read_text(encoding="utf-8"))
            by_prod = {e["productPath"]: e for e in manifest_doc.get("entries", [])}
            for expected_prod in ("Textures/Hero.tex", "Models/Crate.mesh", "Audio/Click.aud"):
                require(expected_prod in by_prod, f"AssetArtifacts.json missing {expected_prod}: {sorted(by_prod)}")
                require((art_dir / "CAAssets" / expected_prod).is_file(), f"imported product missing on disk: {expected_prod}")

            # Embed a stale MeshPath + valid MeshGuid into Main.scene & add a .cue referencing Click.aud by GUID.
            crate_guid = by_prod["Models/Crate.mesh"]["assetGuid"]
            click_guid = by_prod["Audio/Click.aud"]["assetGuid"]
            scene_file = art_dir / "CAAssets" / "Scenes" / "Main.scene"
            scene_doc = json.loads(scene_file.read_text(encoding="utf-8"))
            scene_doc["formatVersion"] = max(int(scene_doc.get("formatVersion", 5)), 5)
            scene_body = scene_doc.setdefault("scene", {"name": "ArtifactCacheApp", "entities": []})
            scene_body.setdefault("entities", []).append({
                "id": "10000000-0000-4000-8000-000000000099",
                "name": "MovedCrate",
                "transform": {"position": [0.0, 1.2, 0.0], "rotation": [0.0, 0.0, 0.0], "scale": [1.0, 1.0, 1.0]},
                "meshRenderer": {
                    "shaderPath": "Shaders/ForwardPbr",
                    "meshPath": "Models/OldGonePath.mesh",
                    "meshGuid": crate_guid,
                    "color": [0.2, 0.9, 0.4],
                },
                "components": [],
            })
            scene_file.write_text(json.dumps(scene_doc, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
            cue_file = art_dir / "CAAssets" / "Audio" / "Click.cue"
            cue_file.parent.mkdir(parents=True, exist_ok=True)
            cue_file.write_text(json.dumps({
                "type": "audio.sound-cue",
                "version": 1,
                "assetGuid": "11111111-2222-4333-8444-555555555556",
                "data": {"clips": [json.dumps({"guid": click_guid, "path": "Audio/OldClick.aud"})]},
            }, indent=2) + "\n", encoding="utf-8")

            # Convert to SPARSE SOURCELESS CHECKOUT: delete CAResources/, delete all 3 managed products, cold L1!
            shutil.rmtree(art_dir / "CAResources")
            for p in ("Textures/Hero.tex", "Models/Crate.mesh", "Audio/Click.aud"):
                (art_dir / "CAAssets" / p).unlink()
            l1_dir = art_dir / ".cascaded" / "ddc"
            if l1_dir.exists():
                shutil.rmtree(l1_dir)

            # Verify cascaded_project.py info accepts sparse sourceless checkout.
            rc, out = run_logged(
                [sys.executable, "-B", str(proj_cli), "info", str(art_dir)],
                cwd=projects_root,
                env=ddc_env,
                log_path=logs_dir / "asset06_sparse_info.log",
            )
            require(rc == 0, f"cascaded_project.py info must accept sparse project (rc={rc}):\n{out}")

            # Path A: CLI sync-artifacts --pull-only from cold L1 via HTTP DDC + check_assets --verify-artifact-hashes.
            rc, out = run_logged(
                [sys.executable, "-B", str(proj_cli), "sync-artifacts", "--project", str(art_dir), "--pull-only"],
                cwd=projects_root,
                env=ddc_env,
                log_path=logs_dir / "asset06_sync_pull.log",
                timeout=90,
            )
            require(rc == 0, f"sync-artifacts --pull-only failed (rc={rc}):\n{out}")
            for p in ("Textures/Hero.tex", "Models/Crate.mesh", "Audio/Click.aud"):
                require((art_dir / "CAAssets" / p).is_file(), f"CLI pull failed to hydrate {p}")

            rc, out = run_logged(
                [sys.executable, "-B", str(REPO_ROOT / "Tools" / "check_assets.py"),
                 "--project", str(art_dir), "--verify-artifact-hashes"],
                cwd=REPO_ROOT,
                env=ddc_env,
                log_path=logs_dir / "asset06_check_assets.log",
            )
            require(rc == 0, f"check_assets.py --verify-artifact-hashes failed on sparse project (rc={rc}):\n{out}")

            # Path B: Real CascadedEditor.exe startup auto-hydration from cold L1 + HTTP DDC on sourceless project!
            for p in ("Textures/Hero.tex", "Models/Crate.mesh", "Audio/Click.aud"):
                (art_dir / "CAAssets" / p).unlink()
            if l1_dir.exists():
                shutil.rmtree(l1_dir)
            for bkn in ("vulkan", "d3d12"):
                headless_n = "60" if bkn == "vulkan" else "12"
                rc, out = run_logged(
                    [str(editor_exe), "--project", str(art_dir), "--backend", bkn, "--headless", headless_n],
                    cwd=projects_root,
                    env=ddc_env,
                    log_path=logs_dir / f"asset06_sparse_editor_{bkn}.log",
                    timeout=120,
                )
                require(rc == 0, f"Sparse CascadedEditor.exe ({bkn}) failed (rc={rc}):\n{out[-2000:]}")
                require(f"boundFrames={headless_n}" in out, f"Sparse CascadedEditor.exe ({bkn}) missing boundFrames={headless_n}:\n{out[-1500:]}")
                require(not (art_dir / "CAResources").exists(), f"Sparse Editor ({bkn}) must NOT create empty CAResources/")
                if bkn == "vulkan":
                    require("已从 DDC 自动水合" in out, f"Expected Editor startup auto-hydration log on cold L1:\n{out[-2000:]}")

            # Re-hydrate project CAAssets/ and verify zero-manifest standalone export + frozen GUID path + dual-backend render!
            rc, out = run_logged(
                [sys.executable, "-B", str(proj_cli), "sync-artifacts", "--project", str(art_dir), "--pull-only"],
                cwd=projects_root,
                env=ddc_env,
                log_path=logs_dir / "asset06_resync_for_export.log",
                timeout=90,
            )
            require(rc == 0, f"re-sync for export failed (rc={rc}):\n{out}")
            art_exp = exports_root / "ArtifactCacheApp"
            rc, out = run_logged(
                [sys.executable, "-B", str(export_cli),
                 "--project", str(art_dir),
                 "--output", str(art_exp),
                 "--backend", "all",
                 "--engine-sdk", str(sdk_dir)],
                cwd=projects_root,
                env=ddc_env,
                log_path=logs_dir / "asset06_export.log",
                timeout=180,
            )
            require(rc == 0, f"export_standalone.py on sparse ArtifactCacheApp failed (rc={rc}):\n{out}")
            require(not (art_exp / "AssetArtifacts.json").exists(), "CascadedPlayer export must contain ZERO AssetArtifacts.json")
            require(not (art_exp / ".cascaded").exists(), "CascadedPlayer export must contain ZERO .cascaded/")
            exported_scene = (art_exp / "CAAssets" / "Scenes" / "Main.scene").read_text(encoding="utf-8")
            require("Models/Crate.mesh" in exported_scene and "Models/OldGonePath.mesh" not in exported_scene,
                    f"Exported scene did not freeze moved GUID mesh path:\n{exported_scene}")
            exported_cue = (art_exp / "CAAssets" / "Audio" / "Click.cue").read_text(encoding="utf-8")
            require("Audio/Click.aud" in exported_cue and "Audio/OldClick.aud" not in exported_cue,
                    f"Exported cue did not freeze moved GUID audio path:\n{exported_cue}")

            for bkn in ("vulkan", "d3d12"):
                shot = shots_root / f"ArtifactCacheApp_{bkn}.png"
                rc, pout = run_logged(
                    [str(art_exp / "CascadedPlayer.exe"), "--backend", bkn, "--headless", "5", "--screenshot", str(shot)],
                    cwd=art_exp,
                    env=clean_env(),
                    log_path=logs_dir / f"asset06_player_{bkn}.log",
                    timeout=120,
                )
                require(rc == 0, f"Sparse exported CascadedPlayer ({bkn}) failed (rc={rc}):\n{pout[-2000:]}")
                check_png_non_blank(shot, f"ArtifactCacheApp/{bkn}")
        finally:
            try:
                srv_proc.terminate()
                srv_proc.wait(timeout=5)
            except Exception:
                try:
                    srv_proc.kill()
                except Exception:
                    pass

        print("  [7f/10] ASSET-06 E2E passed (real C# import-artifacts + HTTP DDC + moved GUID + sparse CLI/Editor startup hydration + dual-backend sparse Editor & zero-manifest Player render)", flush=True)

        # 8. Negative test cases.
        neg_root = work_root / "Negative"
        neg_root.mkdir(parents=True, exist_ok=True)

        # 8a. Non-empty directory refused without --force (existing sentinel preserved).
        non_empty = neg_root / "NonEmpty"
        non_empty.mkdir()
        sentinel = non_empty / "keep.txt"
        sentinel.write_text("do-not-delete", encoding="utf-8")
        rc, out = run_logged(
            [sys.executable, "-B", str(proj_cli), "new", str(non_empty), "--name", "BlockedApp", "--template", "empty"],
            cwd=neg_root,
            env=clean_env(),
            log_path=logs_dir / "neg_nonempty.log",
        )
        require(rc != 0, "Expected non-zero exit when target dir is non-empty")
        require(sentinel.read_text(encoding="utf-8") == "do-not-delete", "Existing file in non-empty dir was damaged")

        # 8b. Illegal project name refused.
        rc, _ = run_logged(
            [sys.executable, "-B", str(proj_cli), "new", str(neg_root / "BadName"), "--name", "Bad/Name", "--template", "empty"],
            cwd=neg_root,
            env=clean_env(),
            log_path=logs_dir / "neg_badname.log",
        )
        require(rc != 0, "Expected non-zero exit for illegal project name")

        # 8c. Unknown package refused by CLI.
        rc, _ = run_logged(
            [sys.executable, "-B", str(proj_cli), "new", str(neg_root / "BadPkg"), "--name", "BadPkg", "--template", "3d", "--packages", "BogusPkg"],
            cwd=neg_root,
            env=clean_env(),
            log_path=logs_dir / "neg_badpkg_cli.log",
        )
        require(rc != 0, "Expected non-zero exit for unknown CLI package")

        # 8d. Target inside Engine SDK refused.
        rc, _ = run_logged(
            [sys.executable, "-B", str(proj_cli), "new", str(sdk_dir / "InsideSdk"), "--name", "InsideSdk", "--template", "empty"],
            cwd=neg_root,
            env=clean_env(),
            log_path=logs_dir / "neg_inside_sdk.log",
        )
        require(rc != 0, "Expected non-zero exit when creating project inside Engine SDK")

        # 8e. Missing CascadedEngineSdk produces explicit CASCADED001 error from dotnet build.
        rc, out = run_logged(
            ["dotnet", "build", str(proj_dirs["EmptyApp"] / "Scripting" / "Game" / "Cascaded.Game.csproj"),
             "--nologo", "--disable-build-servers", "-p:NuGetAudit=false"],
            cwd=neg_root,
            env=clean_env(),
            log_path=logs_dir / "neg_missing_sdk.log",
        )
        require(rc != 0 and "CASCADED001" in out, f"Expected CASCADED001 error when CascadedEngineSdk missing:\n{out}")

        # 8f. Unknown package in MSBuild produces explicit CASCADED003 error.
        rc, out = run_logged(
            ["dotnet", "build", str(proj_dirs["EmptyApp"] / "Scripting" / "Game" / "Cascaded.Game.csproj"),
             "--nologo", "--disable-build-servers", "-p:NuGetAudit=false",
             f"-p:CascadedEngineSdk={sdk_dir}", "-p:CascadedPackages=BogusPkg"],
            cwd=neg_root,
            env=clean_env(),
            log_path=logs_dir / "neg_unknown_pkg_msbuild.log",
        )
        require(rc != 0 and "CASCADED003" in out, f"Expected CASCADED003 error for unknown MSBuild package:\n{out}")

        # 8g. Malformed EditorProject.json refused by CascadedEditor.exe.
        bad_json_proj = neg_root / "MalformedJson"
        (bad_json_proj / "CAResources").mkdir(parents=True)
        (bad_json_proj / "EditorProject.json").write_text("{ not valid json", encoding="utf-8")
        rc, out = run_logged(
            [str(editor_exe), "--project", str(bad_json_proj), "--headless", "2"],
            cwd=neg_root,
            env=clean_env(),
            log_path=logs_dir / "neg_bad_json.log",
        )
        require(rc != 0, f"Expected non-zero exit for malformed EditorProject.json:\n{out}")

        # 8h. v2 EditorProject.json with escaping gameAssembly refused by CascadedEditor.exe.
        escape_proj = neg_root / "EscapeV2"
        (escape_proj / "CAResources").mkdir(parents=True)
        (escape_proj / "EditorProject.json").write_text(
            json.dumps({"schemaVersion": 2, "name": "EscapeV2", "gameAssembly": "../../escape.dll"}),
            encoding="utf-8",
        )
        rc, out = run_logged(
            [str(editor_exe), "--project", str(escape_proj), "--headless", "2"],
            cwd=neg_root,
            env=clean_env(),
            log_path=logs_dir / "neg_escape_v2.log",
        )
        require(rc != 0, f"Expected non-zero exit for v2 escaping gameAssembly:\n{out}")

        # 8i. defaultScene escaping CAAssets/ (still inside project root) refused by BOTH Editor AND export_standalone.py.
        escape_scene_proj = neg_root / "EscapeScene"
        (escape_scene_proj / "CAResources").mkdir(parents=True)
        (escape_scene_proj / "CAAssets").mkdir(parents=True)
        (escape_scene_proj / "outside.scene").write_text("{}", encoding="utf-8")
        (escape_scene_proj / "EditorProject.json").write_text(
            json.dumps({"schemaVersion": 2, "name": "EscapeScene", "defaultScene": "../outside.scene"}),
            encoding="utf-8",
        )
        rc, out = run_logged(
            [str(editor_exe), "--project", str(escape_scene_proj), "--headless", "2"],
            cwd=neg_root,
            env=clean_env(),
            log_path=logs_dir / "neg_escape_scene_editor.log",
        )
        require(rc != 0, f"Expected Editor to reject defaultScene='../outside.scene':\n{out}")
        shutil.copy2(proj_dirs["EmptyApp"] / ".cascaded" / "build" / "GameScripts.dll", escape_scene_proj / "GameScripts.dll")
        rc, out = run_logged(
            [
                sys.executable, "-B", str(export_cli),
                "--project", str(escape_scene_proj),
                "--output", str(neg_root / "EscapeSceneOut"),
                "--assembly", str(escape_scene_proj / "GameScripts.dll"),
                "--backend", "vulkan",
                "--engine-sdk", str(sdk_dir),
            ],
            cwd=neg_root,
            env=clean_env(),
            log_path=logs_dir / "neg_escape_scene_export.log",
        )
        require(rc != 0, f"Expected export_standalone.py to reject defaultScene='../outside.scene':\n{out}")

        # 8j. Duplicate schemaVersion key & NUL \u0000 escape refused by CascadedEditor.exe.
        dup_key_proj = neg_root / "DupKey"
        (dup_key_proj / "CAResources").mkdir(parents=True)
        (dup_key_proj / "EditorProject.json").write_text(
            '{"schemaVersion":2,"schemaVersion":1,"gameAssembly":"../../escape.dll"}',
            encoding="utf-8",
        )
        rc, out = run_logged(
            [str(editor_exe), "--project", str(dup_key_proj), "--headless", "2"],
            cwd=neg_root,
            env=clean_env(),
            log_path=logs_dir / "neg_dup_key.log",
        )
        require(rc != 0, f"Expected Editor to reject duplicate JSON keys:\n{out}")

        nul_key_proj = neg_root / "NulEscape"
        (nul_key_proj / "CAResources").mkdir(parents=True)
        (nul_key_proj / "EditorProject.json").write_text(
            '{"schemaVersion":2,"name":"Bad\\u0000Name"}',
            encoding="utf-8",
        )
        rc, out = run_logged(
            [str(editor_exe), "--project", str(nul_key_proj), "--headless", "2"],
            cwd=neg_root,
            env=clean_env(),
            log_path=logs_dir / "neg_nul_escape.log",
        )
        require(rc != 0, f"Expected Editor to reject \\u0000 in JSON string:\n{out}")
        print("  [8/10] All 11 negative test cases rejected cleanly", flush=True)

        # 9. Strict read-only zero-write invariant on Engine SDK directory.
        sdk_after = snapshot_directory(sdk_dir)
        added = sorted(set(sdk_after) - set(sdk_before))
        removed = sorted(set(sdk_before) - set(sdk_after))
        modified = sorted(k for k in sdk_before if k in sdk_after and sdk_before[k] != sdk_after[k])
        require(
            not added and not removed and not modified,
            f"Read-only Engine SDK was modified during test! added={added[:10]} removed={removed[:10]} modified={modified[:10]}",
        )
        print("  [9/10] Read-only Engine SDK zero-write snapshot invariant verified (0 files added/removed/modified)", flush=True)

        print("  [10/10] PASS check_external_project (all external SDK, template, hot-reload, export, negative & read-only checks passed)", flush=True)
        return 0
    finally:
        if not args.keep_temp:
            shutil.rmtree(work_root, ignore_errors=True)
        else:
            print(f"[check_external_project] Kept workspace: {work_root}", flush=True)


if __name__ == "__main__":
    raise SystemExit(main())
