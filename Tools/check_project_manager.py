#!/usr/bin/env python3
"""Dual-gate acceptance verifier for CascadedEditor built-in Project Manager (PROJ-02).

Gate 1 (default): clean-env quiet headless gate (zero popups, zero foreground activation):
- Static CJK glyph coverage check: every CJK char in ProjectManagerShell.cs / ProjectManagerStore.cs
  must exist in IMGUIContext/IMGUIContext.cpp kEditorUiExtraGlyphs.
- Negative CLI checks:
  - --headless 2 without --project or --project-manager MUST fail non-zero
  - --project-manager combined with --project MUST fail non-zero
- Dual-backend headless Project Manager smoke (--project-manager --headless 10 on Vulkan & D3D12):
  - rc == 0, boundFrames=10, 0 visible windows, 0 CEF initialization, 0 lingering processes.

Gate 2 (--interactive --backends vulkan d3d12): real-desktop interactive gate:
- Lock-screen / non-interactive desktop detection (returns exit code 3 = ENVIRONMENT_BLOCKED;
  --simulate-blocked tests exit code 3 directly).
- Launches Project Manager WITHOUT --project or --project-manager (pure zero-arg on vulkan,
  --backend d3d12 on d3d12) with isolated CASCADED_RECENT_PROJECTS_FILE in %TEMP%.
- Captures screenshots via GPU ui-screenshot (01_pm_recent.png, 02_pm_create_tab.png, 03_pm_filled.png).
- Uses real foreground SendInput clicks & Unicode typing to create an external 3D project in %TEMP%
  and click '创建并打开'.
- Verifies parent Project Manager exits cleanly (rc=0), child CascadedEditor.exe opens the new
  external 3D project with 3 entities & non-blank SceneView (04_child_editor_3d.png), WM_CLOSE exits
  cleanly, recent_projects.json persists the created project, and 0 processes linger.

Uses explicit require() checks (never bare assert), safe under `python -O`.
"""
from __future__ import annotations

import argparse
import base64
import ctypes
import ctypes.wintypes as wt
import hashlib
import json
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
EXIT_ENVIRONMENT_BLOCKED = 3

WM_CLOSE = 0x0010
SW_RESTORE = 9
INPUT_MOUSE = 0
INPUT_KEYBOARD = 1
MOUSEEVENTF_MOVE = 0x0001
MOUSEEVENTF_LEFTDOWN = 0x0002
MOUSEEVENTF_LEFTUP = 0x0004
MOUSEEVENTF_ABSOLUTE = 0x8000
MOUSEEVENTF_VIRTUALDESK = 0x4000
KEYEVENTF_KEYUP = 0x0002
KEYEVENTF_UNICODE = 0x0004
VK_CONTROL = 0x11
VK_BACK = 0x08
VK_A = 0x41

user32 = ctypes.windll.user32
kernel32 = ctypes.windll.kernel32
try:
    user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))  # DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
except Exception:
    try:
        user32.SetProcessDPIAware()
    except Exception:
        pass
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
SYNCHRONIZE = 0x00100000
STILL_ACTIVE = 259


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise RuntimeError(f"FAIL: {msg}")


def clean_env(extra: dict[str, str] | None = None) -> dict[str, str]:
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("CASCADED_")}
    if extra:
        env.update(extra)
    return env


def _extract_csharp_string_literals(text: str) -> list[str]:
    """Lexer-based C# string literal extractor (handles comments, char literals like '\"', verbatim @\"...\", and $\"...\")."""
    literals: list[str] = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        # Line comment //
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            nl = text.find("\n", i + 2)
            i = n if nl < 0 else nl + 1
            continue
        # Block comment /* ... */
        if c == "/" and i + 1 < n and text[i + 1] == "*":
            end = text.find("*/", i + 2)
            i = n if end < 0 else end + 2
            continue
        # Char literal '...' (must skip so '"' never desyncs string parsing!)
        if c == "'":
            i += 1
            while i < n:
                if text[i] == "\\":
                    i += 2
                    continue
                if text[i] == "'":
                    i += 1
                    break
                i += 1
            continue
        # Verbatim string @"..." or $@"..." or @$"..."
        is_verbatim = False
        if c == "@" and i + 1 < n and text[i + 1] == '"':
            is_verbatim = True
            i += 2
        elif (
            (c == "$" and i + 2 < n and text[i + 1] == "@" and text[i + 2] == '"')
            or (c == "@" and i + 2 < n and text[i + 1] == "$" and text[i + 2] == '"')
        ):
            is_verbatim = True
            i += 3
        elif c == "$" and i + 1 < n and text[i + 1] == '"':
            i += 2
        elif c == '"':
            i += 1
        else:
            i += 1
            continue

        buf: list[str] = []
        if is_verbatim:
            while i < n:
                if text[i] == '"':
                    if i + 1 < n and text[i + 1] == '"':
                        buf.append('"')
                        i += 2
                        continue
                    i += 1
                    break
                buf.append(text[i])
                i += 1
        else:
            while i < n:
                ch = text[i]
                if ch == "\\":
                    if i + 1 < n:
                        buf.append(text[i + 1])
                        i += 2
                        continue
                    i += 1
                    break
                if ch == '"':
                    i += 1
                    break
                buf.append(ch)
                i += 1
        literals.append("".join(buf))
    return literals


def verify_cjk_glyph_coverage() -> int:
    cpp_path = REPO_ROOT / "IMGUIContext" / "IMGUIContext.cpp"
    cpp_text = cpp_path.read_text(encoding="utf-8")
    m = re.search(r"kEditorUiExtraGlyphs\s*=(.*?);", cpp_text, re.S)
    require(m is not None, "kEditorUiExtraGlyphs constant not found in IMGUIContext/IMGUIContext.cpp")
    extra_chars = set("".join(re.findall(r'"([^"]*)"', m.group(1))))

    checked_files = [
        REPO_ROOT / "Scripting" / "Managed" / "Editor" / "ProjectManagerShell.cs",
        REPO_ROOT / "Scripting" / "Managed" / "Editor" / "ProjectManagerStore.cs",
        REPO_ROOT / "Scripting" / "Managed" / "Editor" / "ImGuiEditorShell.cs",
        REPO_ROOT / "Scripting" / "Managed" / "Editor" / "EditorSceneDocument.cs",
        REPO_ROOT / "Scripting" / "Managed" / "Editor" / "ComponentInspector.cs",
        REPO_ROOT / "Scripting" / "Managed" / "Editor" / "ScriptInspector.cs",
        REPO_ROOT / "Scripting" / "Managed" / "Editor" / "EditorConsoleLog.cs",
        REPO_ROOT / "Scripting" / "Managed" / "Editor" / "EditorPublishSettings.cs",
        REPO_ROOT / "Scripting" / "Managed" / "Editor" / "EditorPreferences.cs",
        REPO_ROOT / "Scripting" / "Managed" / "Editor" / "EngineStatsMonitor.cs",
        REPO_ROOT / "Scripting" / "Managed" / "Scene" / "SceneParentLinks.cs",
        REPO_ROOT / "Scripting" / "Managed" / "Scene" / "SceneTransformMath.cs",
    ]
    required_symbols = {"⚠", "Δ"}
    missing: list[str] = []
    total_cjk: set[str] = set()
    for src_path in checked_files:
        text = src_path.read_text(encoding="utf-8")
        file_cjk: set[str] = set()
        for lit in _extract_csharp_string_literals(text):
            for ch in lit:
                if "\u4e00" <= ch <= "\u9fff":
                    file_cjk.add(ch)
                    total_cjk.add(ch)
                    if ch not in extra_chars:
                        missing.append(ch)
        require(
            len(file_cjk) >= 1,
            f"CJK lexer extracted suspiciously few characters ({len(file_cjk)}) from {src_path.name}",
        )
    for sym in sorted(required_symbols):
        if sym not in extra_chars:
            missing.append(sym)
    missing_unique = sorted(set(missing))
    require(
        not missing_unique,
        f"CJK/symbol characters used in ProjectManager/Editor UI missing from kEditorUiExtraGlyphs: {''.join(missing_unique)}",
    )
    return len(total_cjk)


def list_pids_by_name(image_name: str) -> set[int]:
    out = subprocess.check_output(
        ["tasklist", "/FI", f"IMAGENAME eq {image_name}", "/FO", "CSV", "/NH"],
        text=True,
        errors="replace",
    )
    pids: set[int] = set()
    for line in out.splitlines():
        parts = [p.strip().strip('"') for p in line.split(",")]
        if len(parts) >= 2 and parts[0].lower() == image_name.lower() and parts[1].isdigit():
            pids.add(int(parts[1]))
    return pids


def list_visible_windows_for_pid(pid: int) -> list[tuple[int, str, tuple[int, int, int, int]]]:
    result: list[tuple[int, str, tuple[int, int, int, int]]] = []
    EnumWindowsProc = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)

    def _cb(hwnd: int, _lp: int) -> bool:
        if not user32.IsWindowVisible(hwnd):
            return True
        wpid = wt.DWORD(0)
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(wpid))
        if wpid.value == pid:
            buf = ctypes.create_unicode_buffer(512)
            user32.GetWindowTextW(hwnd, buf, 512)
            rc = wt.RECT()
            user32.GetWindowRect(hwnd, ctypes.byref(rc))
            result.append((hwnd, buf.value, (rc.left, rc.top, rc.right, rc.bottom)))
        return True

    user32.EnumWindows(EnumWindowsProc(_cb), 0)
    return result


def is_pid_alive(pid: int) -> bool:
    handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, False, pid)
    if not handle:
        return False
    try:
        code = wt.DWORD(0)
        if not kernel32.GetExitCodeProcess(handle, ctypes.byref(code)):
            return False
        return code.value == STILL_ACTIVE
    finally:
        kernel32.CloseHandle(handle)


def wait_pid_exit(pid: int, timeout: float = 20.0) -> int | None:
    handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, False, pid)
    if not handle:
        return 0
    try:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            code = wt.DWORD(0)
            if kernel32.GetExitCodeProcess(handle, ctypes.byref(code)) and code.value != STILL_ACTIVE:
                return int(code.value)
            time.sleep(0.1)
        return None
    finally:
        kernel32.CloseHandle(handle)


def kill_pid_tree(pid: int) -> None:
    subprocess.run(["taskkill", "/F", "/T", "/PID", str(pid)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def run_editor_quiet(
    exe: Path,
    args: list[str],
    *,
    env: dict[str, str],
    log_path: Path,
    timeout: int = 60,
    check_no_visible: bool = False,
) -> tuple[int, str, int]:
    log_path.parent.mkdir(parents=True, exist_ok=True)
    visible_seen = 0
    with log_path.open("wb") as fh:
        proc = subprocess.Popen(
            [str(exe), *args],
            cwd=exe.parent,
            env=env,
            stdout=fh,
            stderr=subprocess.STDOUT,
        )
        deadline = time.monotonic() + timeout
        while proc.poll() is None:
            if time.monotonic() > deadline:
                kill_pid_tree(proc.pid)
                raise RuntimeError(f"Timeout running {exe.name} {args}")
            if check_no_visible:
                visible_seen += len(list_visible_windows_for_pid(proc.pid))
            time.sleep(0.05)
        rc = proc.wait()
    text = log_path.read_text(encoding="utf-8", errors="replace")
    return rc, text, visible_seen


def run_quiet_mode(exe: Path, backends: list[str]) -> int:
    work_root = Path(tempfile.mkdtemp(prefix="cascaded-pm-quiet-")).resolve()
    try:
        # 1. Static CJK glyph coverage check
        cjk_count = verify_cjk_glyph_coverage()
        print(f"[check_project_manager] cjk_glyph_coverage=PASS ({cjk_count} unique CJK chars covered)")

        recent_file = work_root / "recent.json"
        base_env = clean_env({"CASCADED_RECENT_PROJECTS_FILE": str(recent_file)})

        # 2. Negative CLI: --headless without --project or --project-manager MUST fail
        rc, out, _ = run_editor_quiet(exe, ["--headless", "2"], env=base_env, log_path=work_root / "neg_headless.log", timeout=20)
        require(rc != 0 and "--project" in out, f"--headless without target should fail: rc={rc}\n{out}")
        print("[check_project_manager] negative_headless_no_target=PASS")

        # 3. Negative CLI: combining --project-manager and --project MUST fail
        rc, out, _ = run_editor_quiet(
            exe,
            ["--project-manager", "--project", str(REPO_ROOT / "Samples" / "TwoPass2D"), "--headless", "2"],
            env=base_env,
            log_path=work_root / "neg_conflict.log",
            timeout=20,
        )
        require(rc != 0, f"--project-manager + --project should fail: rc={rc}\n{out}")
        print("[check_project_manager] negative_conflicting_flags=PASS")

        # 4. Dual-backend headless Project Manager smoke
        before_pids = list_pids_by_name("CascadedEditor.exe")
        for backend in backends:
            rc, out, vis = run_editor_quiet(
                exe,
                ["--project-manager", "--backend", backend, "--headless", "10"],
                env=base_env,
                log_path=work_root / f"pm_{backend}.log",
                timeout=60,
                check_no_visible=True,
            )
            require(rc == 0 and vis == 0, f"PM headless ({backend}) failed rc={rc} vis={vis}:\n{out[-1500:]}")
            require("boundFrames=10" in out, f"PM headless ({backend}) missing boundFrames=10:\n{out[-1000:]}")
            require("mode=project-manager" in out, f"PM headless ({backend}) missing project-manager banner")
            require("[CEF] CefInitialize" not in out, f"PM headless ({backend}) must NOT initialize CEF!")
            print(f"[check_project_manager] project_manager_headless ({backend})=PASS (10f, 0 visible, 0 CEF)")

        after_pids = list_pids_by_name("CascadedEditor.exe") - before_pids
        require(not after_pids, f"Lingering CascadedEditor.exe PIDs after quiet mode: {after_pids}")
        print("PASS check_project_manager: clean-env quiet gate (CJK + negatives + dual-backend headless + 0 CEF) verified")
        return 0
    finally:
        shutil.rmtree(work_root, ignore_errors=True)


# ======================================================================================
# Real-Desktop Interactive Helpers (SendInput + WebSocket ui-query / ui-screenshot)
# ======================================================================================

def is_interactive_desktop_available() -> bool:
    DESKTOP_SWITCHDESKTOP = 0x0100
    hdesk = user32.OpenInputDesktop(0, False, DESKTOP_SWITCHDESKTOP)
    if not hdesk:
        return False
    user32.CloseDesktop(hdesk)
    return True


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [
        ("dx", wt.LONG),
        ("dy", wt.LONG),
        ("mouseData", wt.DWORD),
        ("dwFlags", wt.DWORD),
        ("time", wt.DWORD),
        ("dwExtraInfo", ctypes.POINTER(ctypes.c_ulong)),
    ]


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [
        ("wVk", wt.WORD),
        ("wScan", wt.WORD),
        ("dwFlags", wt.DWORD),
        ("time", wt.DWORD),
        ("dwExtraInfo", ctypes.POINTER(ctypes.c_ulong)),
    ]


class _INPUT_UNION(ctypes.Union):
    _fields_ = [("mi", MOUSEINPUT), ("ki", KEYBDINPUT)]


class INPUT(ctypes.Structure):
    _fields_ = [("type", wt.DWORD), ("u", _INPUT_UNION)]


def _send_inputs(items: list[INPUT]) -> None:
    arr = (INPUT * len(items))(*items)
    sent = user32.SendInput(len(items), arr, ctypes.sizeof(INPUT))
    require(sent == len(items), f"SendInput sent {sent}/{len(items)} events")


def send_mouse_click_screen(sx: int, sy: int) -> None:
    vx = user32.GetSystemMetrics(76)  # SM_XVIRTUALSCREEN
    vy = user32.GetSystemMetrics(77)  # SM_YVIRTUALSCREEN
    vw = max(1, user32.GetSystemMetrics(78))  # SM_CXVIRTUALSCREEN
    vh = max(1, user32.GetSystemMetrics(79))  # SM_CYVIRTUALSCREEN
    ax = int(round((sx - vx) * 65535.0 / max(1, vw - 1)))
    ay = int(round((sy - vy) * 65535.0 / max(1, vh - 1)))
    move = INPUT(type=INPUT_MOUSE)
    move.u.mi = MOUSEINPUT(ax, ay, 0, MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK, 0, None)
    down = INPUT(type=INPUT_MOUSE)
    down.u.mi = MOUSEINPUT(ax, ay, 0, MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK | MOUSEEVENTF_LEFTDOWN, 0, None)
    up = INPUT(type=INPUT_MOUSE)
    up.u.mi = MOUSEINPUT(ax, ay, 0, MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK | MOUSEEVENTF_LEFTUP, 0, None)
    _send_inputs([move])
    time.sleep(0.04)
    _send_inputs([down])
    time.sleep(0.05)
    _send_inputs([up])
    time.sleep(0.08)


def send_ctrl_a_backspace() -> None:
    def _k(vk: int, up: bool = False) -> INPUT:
        inp = INPUT(type=INPUT_KEYBOARD)
        inp.u.ki = KEYBDINPUT(vk, 0, KEYEVENTF_KEYUP if up else 0, 0, None)
        return inp

    _send_inputs([_k(VK_CONTROL)])
    time.sleep(0.02)
    _send_inputs([_k(VK_A)])
    time.sleep(0.03)
    _send_inputs([_k(VK_A, True)])
    time.sleep(0.02)
    _send_inputs([_k(VK_CONTROL, True)])
    time.sleep(0.04)
    _send_inputs([_k(VK_BACK)])
    time.sleep(0.03)
    _send_inputs([_k(VK_BACK, True)])
    time.sleep(0.05)


def send_unicode_text(text: str) -> None:
    for ch in text:
        code = ord(ch)
        d = INPUT(type=INPUT_KEYBOARD)
        d.u.ki = KEYBDINPUT(0, code, KEYEVENTF_UNICODE, 0, None)
        u = INPUT(type=INPUT_KEYBOARD)
        u.u.ki = KEYBDINPUT(0, code, KEYEVENTF_UNICODE | KEYEVENTF_KEYUP, 0, None)
        _send_inputs([d, u])
        time.sleep(0.01)
    time.sleep(0.08)


def bring_to_foreground(hwnd: int) -> bool:
    user32.ShowWindow(hwnd, SW_RESTORE)
    for _ in range(10):
        user32.SetForegroundWindow(hwnd)
        time.sleep(0.06)
        if user32.GetForegroundWindow() == hwnd:
            return True
    return user32.GetForegroundWindow() == hwnd


def client_to_screen(hwnd: int, cx: float, cy: float) -> tuple[int, int]:
    pt = wt.POINT(int(round(cx)), int(round(cy)))
    user32.ClientToScreen(hwnd, ctypes.byref(pt))
    return pt.x, pt.y


def parse_item_rect(raw: object) -> tuple[float, float, float, float] | None:
    if not isinstance(raw, str) or raw == "-" or "," not in raw:
        return None
    parts = [p.strip() for p in raw.split(",")]
    if len(parts) != 4:
        return None
    vals = [float(p) for p in parts]
    if vals[2] <= 0 or vals[3] <= 0:
        return None
    return vals[0], vals[1], vals[2], vals[3]


class MiniWsClient:
    """Minimal RFC 6455 localhost WebSocket client matching EditorService protocol."""

    def __init__(self, port: int, timeout: float = 10.0) -> None:
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=timeout)
        self.sock.settimeout(timeout)
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        req = (
            f"GET /ws HTTP/1.1\r\n"
            f"Host: localhost:{port}\r\n"
            f"Upgrade: websocket\r\n"
            f"Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            f"Sec-WebSocket-Version: 13\r\n\r\n"
        ).encode("ascii")
        self.sock.sendall(req)
        resp = b""
        while b"\r\n\r\n" not in resp:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise RuntimeError("WebSocket handshake closed")
            resp += chunk
        require(b"101" in resp.split(b"\r\n", 1)[0], f"WS handshake failed: {resp[:120]!r}")
        self._buf = resp.split(b"\r\n\r\n", 1)[1]
        self._req_id = 0

    def _recv_exact(self, n: int) -> bytes:
        while len(self._buf) < n:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise RuntimeError("WebSocket EOF")
            self._buf += chunk
        out = self._buf[:n]
        self._buf = self._buf[n:]
        return out

    def send_text(self, text: str) -> None:
        payload = text.encode("utf-8")
        mask = os.urandom(4)
        header = bytearray([0x81])
        n = len(payload)
        if n < 126:
            header.append(0x80 | n)
        elif n < 65536:
            header.append(0x80 | 126)
            header.extend(struct.pack("!H", n))
        else:
            header.append(0x80 | 127)
            header.extend(struct.pack("!Q", n))
        header.extend(mask)
        masked = bytes(b ^ mask[i & 3] for i, b in enumerate(payload))
        self.sock.sendall(bytes(header) + masked)

    def recv_text(self) -> str:
        while True:
            b1, b2 = self._recv_exact(2)
            opcode = b1 & 0x0F
            length = b2 & 0x7F
            if length == 126:
                length = struct.unpack("!H", self._recv_exact(2))[0]
            elif length == 127:
                length = struct.unpack("!Q", self._recv_exact(8))[0]
            masked = bool(b2 & 0x80)
            mask = self._recv_exact(4) if masked else b""
            data = self._recv_exact(length)
            if masked:
                data = bytes(b ^ mask[i & 3] for i, b in enumerate(data))
            if opcode == 0x8:
                raise RuntimeError("WebSocket closed by server")
            if opcode == 0x9:  # ping -> pong
                self.sock.sendall(bytes([0x8A, 0x80]) + b"\x00\x00\x00\x00")
                continue
            if opcode == 0x1:
                return data.decode("utf-8")

    def hello(self) -> dict:
        self.send_text(json.dumps({"type": "hello", "protocolVersion": 1}))
        deadline = time.monotonic() + 10.0
        while time.monotonic() < deadline:
            doc = json.loads(self.recv_text())
            if doc.get("type") == "welcome":
                return doc
        raise RuntimeError("Did not receive welcome from EditorService")

    def command(self, name: str, args: dict | None = None, timeout: float = 15.0) -> dict:
        self._req_id += 1
        rid = self._req_id
        msg = {"type": "command", "requestId": rid, "command": name, "args": args or {}}
        self.send_text(json.dumps(msg))
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            doc = json.loads(self.recv_text())
            if doc.get("requestId") == rid:
                return doc
        raise RuntimeError(f"Timeout waiting for WS response to {name} (requestId={rid})")

    def query_shell(self) -> dict:
        res = self.command("ui-query", {})
        require(bool(res.get("ok")), f"ui-query failed: {res}")
        return (res.get("value") or {}).get("shell") or {}

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass


def connect_editor_ws_for_pid(pid: int, timeout: float = 25.0) -> tuple[int, MiniWsClient]:
    port = 18500 + (pid % 500)
    deadline = time.monotonic() + timeout
    last_err: Exception | None = None
    while time.monotonic() < deadline:
        require(is_pid_alive(pid), f"CascadedEditor PID {pid} exited before WS became ready")
        try:
            ws = MiniWsClient(port, timeout=10.0)
            ws.hello()
            return port, ws
        except Exception as exc:
            last_err = exc
            time.sleep(0.15)
    raise RuntimeError(f"Could not connect to EditorService WS on port {port} (PID {pid}): {last_err}")


def decode_rgba_png(path: Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    require(data[:8] == b"\x89PNG\r\n\x1a\n", f"Invalid PNG: {path}")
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
                out[dst_off + x * 4 : dst_off + x * 4 + 3] = row[x * 3 : x * 3 + 3]
                out[dst_off + x * 4 + 3] = 255
    return w, h, bytes(out)


def check_png_non_blank(path: Path, label: str) -> None:
    require(path.is_file(), f"{label}: missing screenshot {path}")
    w, h, px = decode_rgba_png(path)
    require(w >= 320 and h >= 240, f"{label}: tiny screenshot {w}x{h}")
    step = max(1, (w * h) // 4096)
    colors: set[tuple[int, int, int]] = set()
    for i in range(0, w * h, step):
        off = i * 4
        colors.add((px[off], px[off + 1], px[off + 2]))
    require(len(colors) >= 6, f"{label}: screenshot looks blank/flat ({len(colors)} colors)")


def capture_ui_screenshot(ws: MiniWsClient, dst: Path) -> None:
    resp = ws.command("ui-screenshot", {"target": "window"}, timeout=15.0)
    require(bool(resp.get("ok")), f"ui-screenshot failed: {resp}")
    src_path_str = (resp.get("value") or {}).get("path") or ""
    require(bool(src_path_str), f"ui-screenshot missing path: {resp}")
    src = Path(src_path_str)
    require(src.is_file(), f"ui-screenshot file missing: {src}")
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dst)


def run_interactive_backend(exe: Path, backend: str, shots_dir: Path, work_root: Path) -> None:
    shots_dir.mkdir(parents=True, exist_ok=True)
    recent_file = work_root / f"recent_{backend}.json"
    parent_dir = work_root / f"Projects_{backend}"
    parent_dir.mkdir(parents=True, exist_ok=True)
    proj_name = f"DemoPM3D_{backend}"
    expected_proj_dir = (parent_dir / proj_name).resolve()

    # Stage a standalone SDK outside the repository so the Project Manager creates & builds
    # via the real Engine SDK path (works identically whether launched from repo or SDK).
    sdk_dir = work_root / f"SDK_{backend}"
    build_dir = exe.parent.parent
    st = subprocess.run(
        [sys.executable, "-B", str(REPO_ROOT / "Tools" / "stage_engine_sdk.py"),
         "--build-dir", str(build_dir), "--output", str(sdk_dir)],
        cwd=REPO_ROOT,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        timeout=240,
    )
    require(st.returncode == 0, f"[{backend}] stage_engine_sdk failed:\n{st.stdout}")
    sdk_editor = sdk_dir / "bin" / "CascadedEditor.exe"

    before_pids = list_pids_by_name("CascadedEditor.exe")
    pm_log = work_root / f"pm_interactive_{backend}.log"
    launch_args = [str(sdk_editor)] if backend == "vulkan" else [str(sdk_editor), "--backend", "d3d12"]
    env = clean_env({
        "CASCADED_RECENT_PROJECTS_FILE": str(recent_file),
        "CASCADED_DISABLE_NATIVE_DIALOGS": "1",
        "CASCADED_EDITOR_AGENT": "1",
    })

    child_pid = 0
    pm_proc: subprocess.Popen | None = None
    ws: MiniWsClient | None = None
    child_ws: MiniWsClient | None = None
    saved_cursor = wt.POINT()
    user32.GetCursorPos(ctypes.byref(saved_cursor))
    try:
        with pm_log.open("wb") as log_fh:
            pm_proc = subprocess.Popen(
                launch_args,
                cwd=sdk_editor.parent,
                env=env,
                stdout=log_fh,
                stderr=subprocess.STDOUT,
            )

            # 1. Wait for visible Project Manager window
            pm_hwnd = 0
            deadline = time.monotonic() + 25.0
            while time.monotonic() < deadline:
                require(pm_proc.poll() is None, f"[{backend}] PM exited early rc={pm_proc.returncode}")
                wins = list_visible_windows_for_pid(pm_proc.pid)
                if wins:
                    pm_hwnd = wins[0][0]
                    break
                time.sleep(0.1)
            require(pm_hwnd != 0, f"[{backend}] PM window never appeared")
            wins = list_visible_windows_for_pid(pm_proc.pid)
            require(len(wins) == 1, f"[{backend}] Expected 1 PM window, got {len(wins)}: {wins}")
            require("Project Manager" in wins[0][1], f"[{backend}] Unexpected PM title: {wins[0][1]!r}")
            require(bring_to_foreground(pm_hwnd), f"[{backend}] Failed to foreground PM window")

            pm_port, ws = connect_editor_ws_for_pid(pm_proc.pid, timeout=25.0)

            shell: dict = {}
            deadline = time.monotonic() + 15.0
            while time.monotonic() < deadline:
                shell = ws.query_shell()
                if shell.get("pm_active") == 1 and parse_item_rect(shell.get("pm_create_tab_rect")):
                    break
                time.sleep(0.1)
            require(shell.get("pm_active") == 1, f"[{backend}] pm_active != 1: {shell}")

            capture_ui_screenshot(ws, shots_dir / "01_pm_recent.png")
            check_png_non_blank(shots_dir / "01_pm_recent.png", f"pm:{backend}:01_recent")
            print(f"[pm-interactive:{backend}] 1_launch_and_recent=PASS (title={wins[0][1]!r}, port={pm_port})")

            # 2. Click '新建工程' tab via real foreground SendInput
            rect = parse_item_rect(shell.get("pm_create_tab_rect"))
            require(rect is not None, f"[{backend}] missing pm_create_tab_rect")
            sx, sy = client_to_screen(pm_hwnd, rect[0] + rect[2] * 0.5, rect[1] + rect[3] * 0.5)
            require(bring_to_foreground(pm_hwnd), f"[{backend}] lost foreground before tab click")
            send_mouse_click_screen(sx, sy)

            deadline = time.monotonic() + 10.0
            while time.monotonic() < deadline:
                shell = ws.query_shell()
                if shell.get("pm_tab") == 1 and parse_item_rect(shell.get("pm_name_input_rect")):
                    break
                time.sleep(0.1)
            require(shell.get("pm_tab") == 1, f"[{backend}] Failed to switch to Create tab: {shell}")
            capture_ui_screenshot(ws, shots_dir / "02_pm_create_tab.png")
            check_png_non_blank(shots_dir / "02_pm_create_tab.png", f"pm:{backend}:02_create_tab")

            # 3. Type project name & parent directory & click 3D template via SendInput
            name_rect = parse_item_rect(shell.get("pm_name_input_rect"))
            require(name_rect is not None, f"[{backend}] missing pm_name_input_rect")
            nsx, nsy = client_to_screen(pm_hwnd, name_rect[0] + min(80.0, name_rect[2] * 0.35), name_rect[1] + name_rect[3] * 0.5)
            send_mouse_click_screen(nsx, nsy)
            send_ctrl_a_backspace()
            send_unicode_text(proj_name)

            shell = ws.query_shell()
            dir_rect = parse_item_rect(shell.get("pm_dir_input_rect"))
            require(dir_rect is not None, f"[{backend}] missing pm_dir_input_rect")
            dsx, dsy = client_to_screen(pm_hwnd, dir_rect[0] + min(80.0, dir_rect[2] * 0.35), dir_rect[1] + dir_rect[3] * 0.5)
            send_mouse_click_screen(dsx, dsy)
            send_ctrl_a_backspace()
            send_unicode_text(str(parent_dir))

            shell = ws.query_shell()
            t3d_rect = parse_item_rect(shell.get("pm_template_3d_rect"))
            require(t3d_rect is not None, f"[{backend}] missing pm_template_3d_rect")
            tsx, tsy = client_to_screen(pm_hwnd, t3d_rect[0] + t3d_rect[2] * 0.5, t3d_rect[1] + t3d_rect[3] * 0.5)
            send_mouse_click_screen(tsx, tsy)

            time.sleep(0.15)
            shell = ws.query_shell()
            require(shell.get("pm_new_name") == proj_name, f"[{backend}] pm_new_name mismatch: {shell.get('pm_new_name')!r}")
            require(shell.get("pm_new_dir") == str(parent_dir), f"[{backend}] pm_new_dir mismatch: {shell.get('pm_new_dir')!r}")
            require(shell.get("pm_template") == "3d", f"[{backend}] pm_template mismatch: {shell.get('pm_template')!r}")
            capture_ui_screenshot(ws, shots_dir / "03_pm_filled.png")
            check_png_non_blank(shots_dir / "03_pm_filled.png", f"pm:{backend}:03_filled")
            print(f"[pm-interactive:{backend}] 2_fill_create_form=PASS (name={proj_name}, template=3d)")

            # 4. Click '创建并打开' and wait for clean process handoff
            btn_rect = parse_item_rect(shell.get("pm_create_open_btn_rect"))
            require(btn_rect is not None, f"[{backend}] missing pm_create_open_btn_rect")
            bsx, bsy = client_to_screen(pm_hwnd, btn_rect[0] + btn_rect[2] * 0.5, btn_rect[1] + btn_rect[3] * 0.5)
            send_mouse_click_screen(bsx, bsy)
            ws.close()
            ws = None

            try:
                pm_rc = pm_proc.wait(timeout=120)
            except subprocess.TimeoutExpired:
                log_tail = pm_log.read_text(encoding="utf-8", errors="replace")[-2000:]
                raise RuntimeError(f"[{backend}] Project Manager did not exit after Create & Open:\n{log_tail}")

        pm_log_text = pm_log.read_text(encoding="utf-8", errors="replace")
        require(pm_rc == 0, f"[{backend}] Project Manager exited non-zero rc={pm_rc}:\n{pm_log_text[-2000:]}")
        m_pid = re.search(r"childPid=(\d+)", pm_log_text)
        require(m_pid is not None, f"[{backend}] Missing childPid handoff log:\n{pm_log_text[-2000:]}")
        child_pid = int(m_pid.group(1))
        require(child_pid != pm_proc.pid and is_pid_alive(child_pid), f"[{backend}] Child editor PID {child_pid} not alive")
        print(f"[pm-interactive:{backend}] 3_handoff_parent_exit=PASS (parentRc=0, childPid={child_pid})")

        # 5. Verify child CascadedEditor.exe window renders the newly created 3D project
        child_hwnd = 0
        deadline = time.monotonic() + 30.0
        while time.monotonic() < deadline:
            require(is_pid_alive(child_pid), f"[{backend}] Child editor {child_pid} exited prematurely")
            cwins = list_visible_windows_for_pid(child_pid)
            if cwins:
                child_hwnd = cwins[0][0]
                break
            time.sleep(0.15)
        require(child_hwnd != 0, f"[{backend}] Child editor window never appeared")
        cwins = list_visible_windows_for_pid(child_pid)
        require(proj_name in cwins[0][1], f"[{backend}] Unexpected child editor title: {cwins[0][1]!r}")

        _, child_ws = connect_editor_ws_for_pid(child_pid, timeout=25.0)
        cshell: dict = {}
        deadline = time.monotonic() + 25.0
        while time.monotonic() < deadline:
            cshell = child_ws.query_shell()
            if cshell.get("shell_scene_rt", "0x0") != "0x0" and int(cshell.get("scene_entity_count", 0)) >= 3:
                break
            time.sleep(0.15)
        require(cshell.get("shell_scene_rt", "0x0") != "0x0", f"[{backend}] Child editor SceneView RT is 0x0: {cshell}")
        require(int(cshell.get("scene_entity_count", 0)) >= 3, f"[{backend}] Expected >=3 entities in new 3D scene: {cshell}")
        capture_ui_screenshot(child_ws, shots_dir / "04_child_editor_3d.png")
        check_png_non_blank(shots_dir / "04_child_editor_3d.png", f"pm:{backend}:04_child_3d")
        print(
            f"[pm-interactive:{backend}] 4_child_editor_3d=PASS "
            f"(rt={cshell.get('shell_scene_rt')}, entities={cshell.get('scene_entity_count')}, shots={shots_dir})"
        )

        # 6. Close child editor via WM_CLOSE and verify recent_projects.json persistence + 0 lingering processes
        child_ws.close()
        child_ws = None
        user32.PostMessageW(child_hwnd, WM_CLOSE, 0, 0)
        child_rc = wait_pid_exit(child_pid, timeout=25.0)
        require(child_rc == 0, f"[{backend}] Child editor exited with rc={child_rc} after WM_CLOSE")
        child_pid = 0

        require(recent_file.is_file(), f"[{backend}] recent_projects.json was not written")
        rec_doc = json.loads(recent_file.read_text(encoding="utf-8"))
        paths = [Path(p["path"]).resolve() for p in rec_doc.get("projects", [])]
        require(expected_proj_dir in paths, f"[{backend}] Created project {expected_proj_dir} missing from recent_projects.json: {paths}")

        leftovers = list_pids_by_name("CascadedEditor.exe") - before_pids
        require(not leftovers, f"[{backend}] Lingering CascadedEditor.exe processes: {leftovers}")
        print(f"[pm-interactive:{backend}] 5_clean_exit_and_recent_persisted=PASS")
    finally:
        user32.SetCursorPos(saved_cursor.x, saved_cursor.y)
        if ws is not None:
            ws.close()
        if child_ws is not None:
            child_ws.close()
        if pm_proc is not None and pm_proc.poll() is None:
            kill_pid_tree(pm_proc.pid)
        if child_pid and is_pid_alive(child_pid):
            kill_pid_tree(child_pid)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Verify CascadedEditor built-in Project Manager (PROJ-02).")
    parser.add_argument(
        "--exe",
        default=str(REPO_ROOT / "out" / "build" / "x64-relWithDebugInfo" / "bin" / "CascadedEditor.exe"),
        help="Path to CascadedEditor.exe",
    )
    parser.add_argument("--backends", nargs="+", choices=["vulkan", "d3d12"], default=["vulkan", "d3d12"])
    parser.add_argument("--interactive", action="store_true", help="Run real-desktop interactive SendInput verification")
    parser.add_argument("--simulate-blocked", action="store_true", help="Simulate locked desktop -> exit code 3")
    parser.add_argument("--shots-root", default=str(REPO_ROOT / "tmp"), help="Directory to save interactive screenshots")
    args = parser.parse_args(argv)

    exe = Path(args.exe).resolve()
    require(exe.is_file(), f"CascadedEditor.exe not found: {exe}")

    if not args.interactive:
        return run_quiet_mode(exe, args.backends)

    if args.simulate_blocked or not is_interactive_desktop_available():
        print("ENVIRONMENT_BLOCKED: Interactive desktop unavailable (locked or non-interactive session).", file=sys.stderr)
        return EXIT_ENVIRONMENT_BLOCKED

    work_root = Path(tempfile.mkdtemp(prefix="cascaded-pm-interactive-")).resolve()
    try:
        for backend in args.backends:
            shots_dir = Path(args.shots_root).resolve() / f"pm-shots-{backend}"
            if shots_dir.exists():
                shutil.rmtree(shots_dir, ignore_errors=True)
            run_interactive_backend(exe, backend, shots_dir, work_root)
        print(f"PASS check_project_manager --interactive: verified real desktop loop on {args.backends}")
        return 0
    finally:
        shutil.rmtree(work_root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
