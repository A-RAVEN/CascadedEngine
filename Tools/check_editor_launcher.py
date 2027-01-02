#!/usr/bin/env python3
"""Product-level acceptance harness for standalone CascadedEditor.exe (ED-02).

Modes:
1. Default quiet mode (unattended gate, zero visible windows, clean env stripped of CASCADED_*):
   - Negative CLI cases & safe fallback on missing --scene.
   - 2D (Samples/TwoPass2D) & 3D (Samples/PhysicsSandbox3D) on Vulkan & D3D12:
     * --headless 15 vs --headless 35 steady frame metrics (boundFrames=35, steadyMaxFrameMs,
       per-steady-frame log delta < 256 B/frame, total log < 64 KiB).
     * Zero unsolicited startup builds / zero .cascaded/ mutations.
   - Slow-frame watchdog self-test (CASCADED_EDITOR_SLOW_FRAME_MS=1 -> C++ 5-stage + C# 4-stage).
   - Atomic ReloadRelease freshness test (newer EditorProject.json gameAssembly invalidates stale
     .cascaded/shader-reload assembly + .shLib pair).
   - Zero lingering processes and zero tmp/editor-launcher-* leaks.
   - RENDER-02 D3: missing /anim-graph.html returns the explicit Chinese 503 diagnostic page while
     /assets.html stays 200 (file temporarily hidden + restored).

2. --interactive mode (real desktop gate, exit code 3 = ENVIRONMENT_BLOCKED on locked desktop):
   - Real foreground Win32 SendInput (mouse/wheel/scancode keys; cursor restored in finally).
   - Structured ui-query (zero hardcoded button coordinates; CDP enabled via CASCADED_CEF_CDP_PORT
     for the embedded CEF mode-switch oracle/page-eval only) + GPU ui-screenshot.
   - Full user loop on Vulkan & D3D12: DPI -> maximize (<=1s sync) -> minimize 1s / restore ->
     custom resize -> LMB pick (Gizmo pixels) -> RMB drag camera diff / wheel / F/W/E/R ->
     Play window W/Space + resize + OS X close + Inspector Stop close -> keyframe PNG export ->
     RENDER-02 embedded CEF panel assets.html <-> anim-graph.html switching via View menu and
     EditorWeb return button (real SendInput), editor.panel.mode CommandBus RPC round-trip and
     zero external browser processes -> zero Sandbox.scene mutation & zero lingering processes.
"""
import argparse
import base64
import ctypes
from ctypes import wintypes
import csv
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib

sys.dont_write_bytecode = True
_TOOLS_DIR = Path(__file__).resolve().parent
if str(_TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(_TOOLS_DIR))
import cascaded  # noqa: E402

EXIT_ENVIRONMENT_BLOCKED = 3


def require(condition: bool, message: str) -> None:
    """Explicit acceptance check that cannot be stripped under python -O / PYTHONOPTIMIZE."""
    if not condition:
        raise RuntimeError(message)


def clean_env() -> dict[str, str]:
    """Strip all inherited CASCADED_* environment variables to test true default product behavior."""
    return {k: v for k, v in os.environ.items() if not k.upper().startswith("CASCADED_")}


# ======================================================================================
# Win32 Helpers (window discovery, foreground guard, SendInput, process CPU time)
# ======================================================================================

user32 = ctypes.windll.user32
gdi32 = ctypes.windll.gdi32
kernel32 = ctypes.windll.kernel32

SRCCOPY = 0x00CC0020
DIB_RGB_COLORS = 0
BI_RGB = 0


class RECT(ctypes.Structure):
    _fields_ = [
        ("left", wintypes.LONG),
        ("top", wintypes.LONG),
        ("right", wintypes.LONG),
        ("bottom", wintypes.LONG),
    ]


class BITMAPINFOHEADER(ctypes.Structure):
    _fields_ = [
        ("biSize", wintypes.DWORD),
        ("biWidth", wintypes.LONG),
        ("biHeight", wintypes.LONG),
        ("biPlanes", wintypes.WORD),
        ("biBitCount", wintypes.WORD),
        ("biCompression", wintypes.DWORD),
        ("biSizeImage", wintypes.DWORD),
        ("biXPelsPerMeter", wintypes.LONG),
        ("biYPelsPerMeter", wintypes.LONG),
        ("biClrUsed", wintypes.DWORD),
        ("biClrImportant", wintypes.DWORD),
    ]


class BITMAPINFO(ctypes.Structure):
    _fields_ = [
        ("bmiHeader", BITMAPINFOHEADER),
        ("bmiColors", wintypes.DWORD * 3),
    ]

SW_SHOWNORMAL = 1
SW_RESTORE = 9
SW_MAXIMIZE = 3
SW_MINIMIZE = 6
SWP_NOZORDER = 0x0004
WM_CLOSE = 0x0010


def enable_dpi_awareness() -> None:
    """Match CascadedEditor's Per-Monitor-V2 physical coordinates for SetWindowPos/ClientToScreen/SendInput."""
    try:
        user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))  # DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
    except Exception:
        try:
            user32.SetProcessDPIAware()
        except Exception:
            pass

SM_XVIRTUALSCREEN = 76
SM_YVIRTUALSCREEN = 77
SM_CXVIRTUALSCREEN = 78
SM_CYVIRTUALSCREEN = 79

INPUT_MOUSE = 0
INPUT_KEYBOARD = 1

MOUSEEVENTF_MOVE = 0x0001
MOUSEEVENTF_LEFTDOWN = 0x0002
MOUSEEVENTF_LEFTUP = 0x0004
MOUSEEVENTF_RIGHTDOWN = 0x0008
MOUSEEVENTF_RIGHTUP = 0x0010
MOUSEEVENTF_WHEEL = 0x0800
MOUSEEVENTF_VIRTUALDESK = 0x4000
MOUSEEVENTF_ABSOLUTE = 0x8000

KEYEVENTF_KEYUP = 0x0002
KEYEVENTF_SCANCODE = 0x0008
MAPVK_VK_TO_VSC = 0

PROCESS_QUERY_LIMITED_INFORMATION = 0x1000


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [
        ("dx", wintypes.LONG),
        ("dy", wintypes.LONG),
        ("mouseData", wintypes.DWORD),
        ("dwFlags", wintypes.DWORD),
        ("time", wintypes.DWORD),
        ("dwExtraInfo", ctypes.c_size_t),
    ]


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [
        ("wVk", wintypes.WORD),
        ("wScan", wintypes.WORD),
        ("dwFlags", wintypes.DWORD),
        ("time", wintypes.DWORD),
        ("dwExtraInfo", ctypes.c_size_t),
    ]


class HARDWAREINPUT(ctypes.Structure):
    _fields_ = [
        ("uMsg", wintypes.DWORD),
        ("wParamL", wintypes.WORD),
        ("wParamH", wintypes.WORD),
    ]


class _INPUT_UNION(ctypes.Union):
    _fields_ = [("mi", MOUSEINPUT), ("ki", KEYBDINPUT), ("hi", HARDWAREINPUT)]


class INPUT(ctypes.Structure):
    _anonymous_ = ("_u",)
    _fields_ = [("type", wintypes.DWORD), ("_u", _INPUT_UNION)]


class POINT(ctypes.Structure):
    _fields_ = [("x", wintypes.LONG), ("y", wintypes.LONG)]


class FILETIME(ctypes.Structure):
    _fields_ = [("dwLowDateTime", wintypes.DWORD), ("dwHighDateTime", wintypes.DWORD)]


def get_cursor_pos() -> tuple[int, int]:
    pt = POINT()
    user32.GetCursorPos(ctypes.byref(pt))
    return pt.x, pt.y


def set_cursor_pos(x: int, y: int) -> None:
    user32.SetCursorPos(int(x), int(y))


def client_to_screen(hwnd: int, cx: float, cy: float) -> tuple[int, int]:
    pt = POINT(int(round(cx)), int(round(cy)))
    ok = user32.ClientToScreen(ctypes.c_void_p(hwnd), ctypes.byref(pt))
    require(bool(ok), f"ClientToScreen failed for hwnd={hwnd:#x}")
    return pt.x, pt.y


def _send_inputs(items: list[INPUT]) -> None:
    arr = (INPUT * len(items))(*items)
    sent = user32.SendInput(len(items), ctypes.byref(arr), ctypes.sizeof(INPUT))
    require(sent == len(items), f"SendInput sent {sent}/{len(items)} events (desktop/UIPI blocked?)")


def _abs_mouse_coords(sx: int, sy: int) -> tuple[int, int]:
    vx = user32.GetSystemMetrics(SM_XVIRTUALSCREEN)
    vy = user32.GetSystemMetrics(SM_YVIRTUALSCREEN)
    vw = max(1, user32.GetSystemMetrics(SM_CXVIRTUALSCREEN))
    vh = max(1, user32.GetSystemMetrics(SM_CYVIRTUALSCREEN))
    nx = int(round(((sx - vx) * 65535.0) / max(1, vw - 1)))
    ny = int(round(((sy - vy) * 65535.0) / max(1, vh - 1)))
    return max(0, min(65535, nx)), max(0, min(65535, ny))


def send_mouse_move(sx: int, sy: int) -> None:
    nx, ny = _abs_mouse_coords(sx, sy)
    inp = INPUT(type=INPUT_MOUSE)
    inp.mi = MOUSEINPUT(nx, ny, 0, MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK, 0, 0)
    _send_inputs([inp])


def send_mouse_button(flag: int, sx: int, sy: int) -> None:
    nx, ny = _abs_mouse_coords(sx, sy)
    inp = INPUT(type=INPUT_MOUSE)
    inp.mi = MOUSEINPUT(nx, ny, 0, MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK | flag, 0, 0)
    _send_inputs([inp])


def send_mouse_click(sx: int, sy: int, button: str = "left", hold_s: float = 0.04) -> None:
    down = MOUSEEVENTF_LEFTDOWN if button == "left" else MOUSEEVENTF_RIGHTDOWN
    up = MOUSEEVENTF_LEFTUP if button == "left" else MOUSEEVENTF_RIGHTUP
    send_mouse_move(sx, sy)
    time.sleep(0.03)
    send_mouse_button(down, sx, sy)
    time.sleep(hold_s)
    send_mouse_button(up, sx, sy)


def send_mouse_drag(sx0: int, sy0: int, sx1: int, sy1: int, button: str = "right", steps: int = 12) -> None:
    down = MOUSEEVENTF_LEFTDOWN if button == "left" else MOUSEEVENTF_RIGHTDOWN
    up = MOUSEEVENTF_LEFTUP if button == "left" else MOUSEEVENTF_RIGHTUP
    send_mouse_move(sx0, sy0)
    time.sleep(0.03)
    send_mouse_button(down, sx0, sy0)
    time.sleep(0.03)
    for i in range(1, steps + 1):
        t = i / steps
        send_mouse_move(int(round(sx0 + (sx1 - sx0) * t)), int(round(sy0 + (sy1 - sy0) * t)))
        time.sleep(0.015)
    send_mouse_button(up, sx1, sy1)


def send_mouse_wheel(sx: int, sy: int, delta: int) -> None:
    send_mouse_move(sx, sy)
    time.sleep(0.02)
    inp = INPUT(type=INPUT_MOUSE)
    inp.mi = MOUSEINPUT(0, 0, ctypes.c_uint32(delta).value, MOUSEEVENTF_WHEEL, 0, 0)
    _send_inputs([inp])


def send_key(vk: int, hold_s: float = 0.05) -> None:
    scan = user32.MapVirtualKeyW(vk, MAPVK_VK_TO_VSC)
    down = INPUT(type=INPUT_KEYBOARD)
    down.ki = KEYBDINPUT(0, scan, KEYEVENTF_SCANCODE, 0, 0)
    up = INPUT(type=INPUT_KEYBOARD)
    up.ki = KEYBDINPUT(0, scan, KEYEVENTF_SCANCODE | KEYEVENTF_KEYUP, 0, 0)
    _send_inputs([down])
    time.sleep(hold_s)
    _send_inputs([up])



_VK_TO_GLFW = {
    0x1B: 256,  # VK_ESCAPE -> GLFW_KEY_ESCAPE
    0x0D: 257,  # VK_RETURN -> GLFW_KEY_ENTER
    0x09: 258,  # VK_TAB -> GLFW_KEY_TAB
    0x08: 259,  # VK_BACK -> GLFW_KEY_BACKSPACE
    0x2E: 261,  # VK_DELETE -> GLFW_KEY_DELETE
    0x27: 262,  # VK_RIGHT -> GLFW_KEY_RIGHT
    0x25: 263,  # VK_LEFT -> GLFW_KEY_LEFT
    0x28: 264,  # VK_DOWN -> GLFW_KEY_DOWN
    0x26: 265,  # VK_UP -> GLFW_KEY_UP
    0x10: 340,  # VK_SHIFT -> GLFW_KEY_LEFT_SHIFT
    0x11: 341,  # VK_CONTROL -> GLFW_KEY_LEFT_CONTROL
    0x12: 342,  # VK_MENU -> GLFW_KEY_LEFT_ALT
}


def vk_to_glfw_key(vk: int) -> int:
    if vk in _VK_TO_GLFW:
        return _VK_TO_GLFW[vk]
    return vk  # Space (32), 0-9 (48-57), A-Z (65-90) match GLFW identically


def get_foreground_pid() -> int:
    fg = user32.GetForegroundWindow()
    if not fg:
        return 0
    pid = ctypes.c_ulong(0)
    user32.GetWindowThreadProcessId(ctypes.c_void_p(fg), ctypes.byref(pid))
    return int(pid.value)


def wait_for_command_pipe(inst_dir: Path, pid: int, timeout_s: float = 20.0) -> str:
    inst_file = inst_dir / f"inst-{pid}.json"
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        if inst_file.is_file():
            try:
                data = json.loads(inst_file.read_text(encoding="utf-8"))
                pipe = str(data.get("pipeName", ""))
                if pipe:
                    return pipe
            except Exception:
                pass
        time.sleep(0.08)
    raise RuntimeError(f"Timed out waiting for CommandBus instance file {inst_file}")


class InteractiveInputDriver:
    """Unified input & window controller supporting zero-focus-steal background mode and foreground SendInput mode."""

    def __init__(self, mode: str, main_hwnd: int, proc_pid: int, pipe_name: str | None = None):
        self.mode = mode
        self.main_hwnd = main_hwnd
        self.proc_pid = proc_pid
        self.pipe_name = pipe_name
        self._rpc = None
        if mode == "background":
            tools_dir = str(Path(__file__).resolve().parent)
            if tools_dir not in sys.path:
                sys.path.insert(0, tools_dir)
            import cascaded as cascaded_cli
            self._rpc = cascaded_cli.rpc_call
            require(bool(self.pipe_name), "Background input mode requires CommandBus pipe_name")

    def _call(self, method: str, params: dict) -> dict:
        resp = self._rpc(self.pipe_name, method, params, 5000)
        require("error" not in resp, f"Background RPC {method} failed: {resp}")
        return resp.get("result", {})

    def ensure_ready(self, label: str, timeout_s: float = 2.0) -> bool:
        if self.mode == "background":
            fg_pid = get_foreground_pid()
            require(
                fg_pid != self.proc_pid,
                f"Background mode stole OS foreground focus during '{label}' (fg_pid={fg_pid}, editor_pid={self.proc_pid})",
            )
            return True
        return try_bring_foreground(self.main_hwnd, timeout_s=timeout_s)

    def window_state(self, action: str, width: int = 0, height: int = 0) -> None:
        if self.mode == "background":
            params: dict = {"action": action}
            if width > 0:
                params["width"] = int(width)
            if height > 0:
                params["height"] = int(height)
            self._call("window.state", params)
            self.ensure_ready(f"window.state:{action}")
            return
        if action == "maximize":
            user32.ShowWindow(ctypes.c_void_p(self.main_hwnd), SW_MAXIMIZE)
        elif action == "minimize":
            user32.ShowWindow(ctypes.c_void_p(self.main_hwnd), SW_MINIMIZE)
        elif action == "restore":
            user32.ShowWindow(ctypes.c_void_p(self.main_hwnd), SW_RESTORE)
        elif action == "resize":
            user32.ShowWindow(ctypes.c_void_p(self.main_hwnd), SW_SHOWNORMAL)
            user32.SetWindowPos(ctypes.c_void_p(self.main_hwnd), None, 80, 60, int(width), int(height), SWP_NOZORDER)

    def click_client(self, cx: float, cy: float, button: str = "left", hold_s: float = 0.05) -> None:
        if self.mode == "background":
            btn_idx = 0 if button == "left" else (1 if button == "right" else 2)
            self._call("input.mouse_move", {"x": float(cx), "y": float(cy)})
            time.sleep(0.04)
            self._call("input.mouse_button", {"button": btn_idx, "action": "down", "x": float(cx), "y": float(cy)})
            time.sleep(max(hold_s, 0.05))
            self._call("input.mouse_button", {"button": btn_idx, "action": "up", "x": float(cx), "y": float(cy)})
            time.sleep(0.04)
            return
        sx, sy = client_to_screen(self.main_hwnd, cx, cy)
        send_mouse_click(sx, sy, button=button, hold_s=hold_s)

    def drag_client(self, cx0: float, cy0: float, cx1: float, cy1: float, button: str = "right", steps: int = 12) -> None:
        if self.mode == "background":
            btn_idx = 0 if button == "left" else (1 if button == "right" else 2)
            self._call("input.mouse_move", {"x": float(cx0), "y": float(cy0)})
            time.sleep(0.03)
            self._call("input.mouse_button", {"button": btn_idx, "action": "down", "x": float(cx0), "y": float(cy0)})
            time.sleep(0.04)
            for i in range(1, steps + 1):
                t = i / steps
                self._call("input.mouse_move", {"x": float(cx0 + (cx1 - cx0) * t), "y": float(cy0 + (cy1 - cy0) * t)})
                time.sleep(0.018)
            self._call("input.mouse_button", {"button": btn_idx, "action": "up", "x": float(cx1), "y": float(cy1)})
            time.sleep(0.04)
            return
        sx0, sy0 = client_to_screen(self.main_hwnd, cx0, cy0)
        sx1, sy1 = client_to_screen(self.main_hwnd, cx1, cy1)
        send_mouse_drag(sx0, sy0, sx1, sy1, button=button, steps=steps)

    def wheel_client(self, cx: float, cy: float, delta: int) -> None:
        if self.mode == "background":
            self._call("input.mouse_move", {"x": float(cx), "y": float(cy)})
            time.sleep(0.03)
            self._call("input.mouse_wheel", {"dx": 0.0, "dy": float(delta) / 120.0, "x": float(cx), "y": float(cy)})
            time.sleep(0.04)
            return
        sx, sy = client_to_screen(self.main_hwnd, cx, cy)
        send_mouse_wheel(sx, sy, delta)

    def key(self, vk: int, hold_s: float = 0.05) -> None:
        if self.mode == "background":
            gkey = vk_to_glfw_key(vk)
            self._call("input.key", {"key": gkey, "action": "down"})
            time.sleep(max(hold_s, 0.05))
            self._call("input.key", {"key": gkey, "action": "up"})
            time.sleep(0.04)
            return
        send_key(vk, hold_s=hold_s)

def list_visible_windows_for_pid(pid: int) -> list[tuple[int, str]]:
    found: list[tuple[int, str]] = []

    @ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)
    def enum_cb(hwnd, _lparam):
        if user32.IsWindowVisible(hwnd):
            wpid = ctypes.c_ulong(0)
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(wpid))
            if wpid.value == pid:
                buf = ctypes.create_unicode_buffer(512)
                user32.GetWindowTextW(hwnd, buf, 512)
                found.append((int(hwnd), buf.value))
        return True

    user32.EnumWindows(enum_cb, 0)
    return found


def snapshot_visible_windows_for_pids(pids: set[int]) -> int:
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


def try_bring_foreground(hwnd: int, timeout_s: float = 3.0) -> bool:
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        if user32.IsIconic(ctypes.c_void_p(hwnd)):
            user32.ShowWindow(ctypes.c_void_p(hwnd), SW_RESTORE)
        user32.BringWindowToTop(ctypes.c_void_p(hwnd))
        user32.SetForegroundWindow(ctypes.c_void_p(hwnd))
        time.sleep(0.08)
        fg = int(user32.GetForegroundWindow() or 0)
        if fg == hwnd:
            return True
    return False


def get_process_cpu_seconds(pid: int) -> float:
    handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
    if not handle:
        return 0.0
    try:
        c, e, k, u = FILETIME(), FILETIME(), FILETIME(), FILETIME()
        if not kernel32.GetProcessTimes(handle, ctypes.byref(c), ctypes.byref(e), ctypes.byref(k), ctypes.byref(u)):
            return 0.0
        kt = (k.dwHighDateTime << 32) | k.dwLowDateTime
        ut = (u.dwHighDateTime << 32) | u.dwLowDateTime
        return (kt + ut) / 1e7
    finally:
        kernel32.CloseHandle(handle)


# ======================================================================================
# Minimal RFC 6455 WebSocket Client (Python stdlib only)
# ======================================================================================

class EditorWsClient:
    def __init__(self, port: int, timeout: float = 10.0):
        self.port = port
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=timeout)
        self.sock.settimeout(timeout)
        self._buf = bytearray()
        self._next_id = 100
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        req = (
            f"GET /ws HTTP/1.1\r\n"
            f"Host: localhost:{port}\r\n"
            f"Upgrade: websocket\r\n"
            f"Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            f"Sec-WebSocket-Version: 13\r\n\r\n"
        )
        self.sock.sendall(req.encode("ascii"))
        header = b""
        while b"\r\n\r\n" not in header:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise RuntimeError("WebSocket handshake closed unexpectedly")
            header += chunk
        head, rest = header.split(b"\r\n\r\n", 1)
        self._buf.extend(rest)
        status_line = head.split(b"\r\n", 1)[0].decode("ascii", errors="replace")
        require(" 101 " in status_line, f"WebSocket upgrade failed: {status_line}")

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass

    def _read_exact(self, n: int) -> bytes:
        while len(self._buf) < n:
            chunk = self.sock.recv(max(4096, n - len(self._buf)))
            if not chunk:
                raise RuntimeError("WebSocket EOF")
            self._buf.extend(chunk)
        out = bytes(self._buf[:n])
        del self._buf[:n]
        return out

    def send_text(self, text: str) -> None:
        payload = text.encode("utf-8")
        mask = os.urandom(4)
        header = bytearray([0x81])
        length = len(payload)
        if length < 126:
            header.append(0x80 | length)
        elif length < 65536:
            header.append(0x80 | 126)
            header.extend(struct.pack("!H", length))
        else:
            header.append(0x80 | 127)
            header.extend(struct.pack("!Q", length))
        header.extend(mask)
        masked = bytes(b ^ mask[i & 3] for i, b in enumerate(payload))
        self.sock.sendall(bytes(header) + masked)

    def recv_text(self) -> str:
        while True:
            b0, b1 = self._read_exact(2)
            opcode = b0 & 0x0F
            masked = bool(b1 & 0x80)
            length = b1 & 0x7F
            if length == 126:
                length = struct.unpack("!H", self._read_exact(2))[0]
            elif length == 127:
                length = struct.unpack("!Q", self._read_exact(8))[0]
            mask = self._read_exact(4) if masked else None
            data = self._read_exact(length)
            if mask:
                data = bytes(b ^ mask[i & 3] for i, b in enumerate(data))
            if opcode == 0x8:
                raise RuntimeError("WebSocket closed by server")
            if opcode == 0x9:  # ping -> pong
                self.sock.sendall(bytes([0x8A, 0x80, 0, 0, 0, 0]))
                continue
            if opcode == 0x1:
                return data.decode("utf-8", errors="replace")

    def hello(self) -> dict:
        self.send_text(json.dumps({"type": "hello", "protocolVersion": 1}))
        deadline = time.monotonic() + 10.0
        while time.monotonic() < deadline:
            msg = json.loads(self.recv_text())
            if msg.get("type") == "welcome":
                return msg
        raise RuntimeError("Did not receive welcome from EditorService")

    def command(self, name: str, args: dict, timeout: float = 10.0) -> dict:
        self._next_id += 1
        req_id = self._next_id
        self.send_text(json.dumps({"type": "command", "requestId": req_id, "command": name, "args": args}))
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            msg = json.loads(self.recv_text())
            if msg.get("type") == "result" and msg.get("requestId") == req_id:
                return msg
        raise RuntimeError(f"Timed out waiting for result of {name} (requestId={req_id})")


# ======================================================================================
# Pure-Python PNG Decoder (RGBA8 / RGB8) for GPU ui-screenshot pixel assertions
# ======================================================================================

def decode_png_rgba(path: Path) -> tuple[int, int, bytes]:
    raw = path.read_bytes()
    require(raw[:8] == b"\x89PNG\r\n\x1a\n", f"Not a PNG file: {path}")
    pos = 8
    width = height = bit_depth = color_type = 0
    idat = bytearray()
    while pos < len(raw):
        length = struct.unpack("!I", raw[pos : pos + 4])[0]
        ctype = raw[pos + 4 : pos + 8]
        data = raw[pos + 8 : pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            width, height, bit_depth, color_type, comp, filt, interlace = struct.unpack("!IIBBBBB", data)
            require(bit_depth == 8 and interlace == 0 and color_type in (2, 6),
                    f"Unsupported PNG format ({width}x{height} bd={bit_depth} ct={color_type} int={interlace})")
        elif ctype == b"IDAT":
            idat.extend(data)
        elif ctype == b"IEND":
            break
    bpp = 4 if color_type == 6 else 3
    stride = width * bpp
    decomp = zlib.decompress(bytes(idat))
    out = bytearray(width * height * 4)
    prev = bytearray(stride)
    idx = 0
    for y in range(height):
        ftype = decomp[idx]
        idx += 1
        row = bytearray(decomp[idx : idx + stride])
        idx += stride
        if ftype == 1:  # Sub
            for i in range(bpp, stride):
                row[i] = (row[i] + row[i - bpp]) & 0xFF
        elif ftype == 2:  # Up
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif ftype == 3:  # Average
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + ((a + prev[i]) >> 1)) & 0xFF
        elif ftype == 4:  # Paeth
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                row[i] = (row[i] + pr) & 0xFF
        elif ftype != 0:
            raise RuntimeError(f"Unsupported PNG filter {ftype}")
        prev = row
        dst_base = y * width * 4
        if bpp == 4:
            out[dst_base : dst_base + width * 4] = row
        else:
            for x in range(width):
                out[dst_base + x * 4] = row[x * 3]
                out[dst_base + x * 4 + 1] = row[x * 3 + 1]
                out[dst_base + x * 4 + 2] = row[x * 3 + 2]
                out[dst_base + x * 4 + 3] = 255
    return width, height, bytes(out)


def encode_png_rgba(path: Path, width: int, height: int, rgba: bytes) -> None:
    """Minimal pure-Python RGBA8 PNG encoder (stdlib zlib only)."""
    def chunk(ctype: bytes, payload: bytes) -> bytes:
        crc = zlib.crc32(ctype + payload) & 0xFFFFFFFF
        return struct.pack("!I", len(payload)) + ctype + payload + struct.pack("!I", crc)

    raw_rows = bytearray()
    stride = width * 4
    for y in range(height):
        raw_rows.append(0)  # Filter type None
        raw_rows.extend(rgba[y * stride : (y + 1) * stride])
    ihdr = struct.pack("!IIBBBBB", width, height, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw_rows), 6)) + chunk(b"IEND", b"")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(png)


def capture_foreground_client_dwm(hwnd: int, save_to: Path) -> tuple[int, int, bytes]:
    """Capture live DWM-composited desktop pixels of an unoccluded foreground window client area (works on Vulkan & D3D12 flip swapchains, no PrintWindow)."""
    rc = RECT()
    require(bool(user32.GetClientRect(ctypes.c_void_p(hwnd), ctypes.byref(rc))), f"GetClientRect failed for {hwnd:#x}")
    w = rc.right - rc.left
    h = rc.bottom - rc.top
    require(w > 16 and h > 16, f"Window client rect too small to capture: {w}x{h}")
    sx, sy = client_to_screen(hwnd, 0, 0)

    screen_dc = user32.GetDC(None)
    require(bool(screen_dc), "GetDC(NULL) failed")
    mem_dc = gdi32.CreateCompatibleDC(screen_dc)
    hbmp = gdi32.CreateCompatibleBitmap(screen_dc, w, h)
    try:
        old = gdi32.SelectObject(mem_dc, hbmp)
        ok = gdi32.BitBlt(mem_dc, 0, 0, w, h, screen_dc, sx, sy, SRCCOPY)
        gdi32.SelectObject(mem_dc, old)
        require(bool(ok), f"BitBlt from DWM desktop failed for {w}x{h} at ({sx},{sy})")

        bmi = BITMAPINFO()
        bmi.bmiHeader.biSize = ctypes.sizeof(BITMAPINFOHEADER)
        bmi.bmiHeader.biWidth = w
        bmi.bmiHeader.biHeight = -h  # top-down DIB
        bmi.bmiHeader.biPlanes = 1
        bmi.bmiHeader.biBitCount = 32
        bmi.bmiHeader.biCompression = BI_RGB
        buf = (ctypes.c_ubyte * (w * h * 4))()
        lines = gdi32.GetDIBits(mem_dc, hbmp, 0, h, ctypes.byref(buf), ctypes.byref(bmi), DIB_RGB_COLORS)
        require(lines == h, f"GetDIBits returned {lines}/{h} scanlines")
        bgra = bytes(buf)
        # Convert BGRA -> RGBA (force opaque A=255 for desktop composite)
        rgba = bytearray(w * h * 4)
        rgba[0::4] = bgra[2::4]
        rgba[1::4] = bgra[1::4]
        rgba[2::4] = bgra[0::4]
        rgba[3::4] = b"\xff" * (w * h)
        rgba_bytes = bytes(rgba)
        encode_png_rgba(save_to, w, h, rgba_bytes)
        return w, h, rgba_bytes
    finally:
        if hbmp:
            gdi32.DeleteObject(hbmp)
        if mem_dc:
            gdi32.DeleteDC(mem_dc)
        user32.ReleaseDC(None, screen_dc)


def analyze_crop(w: int, h: int, rgba: bytes, rect: tuple[float, float, float, float]) -> dict[str, float]:
    x0 = max(0, min(w - 1, int(rect[0]) + 4))
    y0 = max(0, min(h - 1, int(rect[1]) + 4))
    x1 = max(x0 + 1, min(w, int(rect[0] + rect[2]) - 4))
    y1 = max(y0 + 1, min(h, int(rect[1] + rect[3]) - 4))
    total = 0
    white = 0
    black = 0
    gizmo_rgb = 0
    step = 2
    for y in range(y0, y1, step):
        row_off = y * w * 4
        for x in range(x0, x1, step):
            o = row_off + x * 4
            r, g, b = rgba[o], rgba[o + 1], rgba[o + 2]
            total += 1
            if r >= 250 and g >= 250 and b >= 250:
                white += 1
            if r <= 5 and g <= 5 and b <= 5:
                black += 1
            if (r >= 200 and g <= 90 and b <= 90) or (g >= 200 and r <= 90 and b <= 90) or (b >= 200 and r <= 90 and g <= 90):
                gizmo_rgb += 1
    return {
        "total": float(total),
        "white_ratio": white / max(1, total),
        "black_ratio": black / max(1, total),
        "gizmo_pixels": float(gizmo_rgb),
    }


def crop_mean_abs_diff(
    img_a: tuple[int, int, bytes],
    img_b: tuple[int, int, bytes],
    rect: tuple[float, float, float, float],
) -> float:
    wa, ha, pa = img_a
    wb, hb, pb = img_b
    w, h = min(wa, wb), min(ha, hb)
    x0 = max(0, min(w - 1, int(rect[0]) + 4))
    y0 = max(0, min(h - 1, int(rect[1]) + 4))
    x1 = max(x0 + 1, min(w, int(rect[0] + rect[2]) - 4))
    y1 = max(y0 + 1, min(h, int(rect[1] + rect[3]) - 4))
    diff_sum = 0
    count = 0
    for y in range(y0, y1, 2):
        oa_row = y * wa * 4
        ob_row = y * wb * 4
        for x in range(x0, x1, 2):
            oa = oa_row + x * 4
            ob = ob_row + x * 4
            diff_sum += abs(pa[oa] - pb[ob]) + abs(pa[oa + 1] - pb[ob + 1]) + abs(pa[oa + 2] - pb[ob + 2])
            count += 3
    return diff_sum / max(1, count)


def parse_rect(text: str) -> tuple[float, float, float, float] | None:
    if not text or text == "-":
        return None
    parts = text.split(",")
    if len(parts) != 4:
        return None
    try:
        vals = tuple(float(p) for p in parts)
    except ValueError:
        return None
    return vals  # type: ignore[return-value]


def parse_size(text: str) -> tuple[int, int] | None:
    if not text or "x" not in text:
        return None
    parts = text.split("x", 1)
    try:
        return int(parts[0]), int(parts[1])
    except ValueError:
        return None


# ======================================================================================
# Subprocess Runners & Quiet Mode Helpers
# ======================================================================================

def run_editor(
    exe: Path,
    args: list[str],
    cwd: Path,
    timeout: int = 60,
    check_no_visible: bool = False,
    env: dict[str, str] | None = None,
):
    proc = subprocess.Popen(
        [str(exe), *args],
        cwd=cwd,
        env=env if env is not None else clean_env(),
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
        raise RuntimeError(
            f"CascadedEditor timed out ({timeout}s): args={args}\nstdout={stdout[-500:]}\nstderr={stderr[-500:]}"
        )
    finally:
        stop_watch.set()
        if watcher is not None:
            watcher.join(timeout=1.0)

    return proc.returncode, stdout, stderr, visible_seen


def list_launcher_temp_entries(repo_root: Path) -> set[str]:
    tmp_dir = repo_root / "tmp"
    if not tmp_dir.is_dir():
        return set()
    return {p.name for p in tmp_dir.iterdir() if p.name.startswith("editor-launcher-")}


def snapshot_tree(root: Path) -> list[tuple[str, int, int]]:
    if not root.exists():
        return []
    items = []
    for p in sorted(root.rglob("*")):
        st = p.stat()
        items.append((str(p.relative_to(root)), st.st_size, int(st.st_mtime_ns)))
    return items


def parse_exit_metrics(stdout: str) -> dict[str, float]:
    m = re.search(
        r"\[CascadedEditor\] clean exit \(frames=(\d+), boundFrames=(\d+), callbackBound=(\d+), "
        r"steadySamples=(\d+), steadyMaxFrameMs=([0-9.]+), steadyP95FrameMs=([0-9.]+), slowFrames=(\d+)\)",
        stdout,
    )
    require(m is not None, f"Missing structured clean exit metrics in stdout:\n{stdout[-1200:]}")
    return {
        "frames": float(m.group(1)),
        "boundFrames": float(m.group(2)),
        "callbackBound": float(m.group(3)),
        "steadySamples": float(m.group(4)),
        "steadyMaxFrameMs": float(m.group(5)),
        "steadyP95FrameMs": float(m.group(6)),
        "slowFrames": float(m.group(7)),
    }


def check_zero_lingering(exe_name: str, wait_s: float = 3.0) -> None:
    deadline = time.monotonic() + max(0.5, wait_s)
    lingering: list[str] = []
    while True:
        time.sleep(0.25)
        tasklist = subprocess.run(
            ["tasklist", "/FI", f"IMAGENAME eq {exe_name}", "/NH"],
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=10,
        )
        lingering = [ln for ln in tasklist.stdout.splitlines() if exe_name.lower() in ln.lower()]
        if not lingering or time.monotonic() >= deadline:
            break
    require(not lingering, f"Lingering {exe_name} process(es) after exit: {lingering}")


def check_atomic_reload_freshness(exe: Path, repo_root: Path, backend: str) -> None:
    """Verify newer EditorProject.json gameAssembly invalidates stale .cascaded/shader-reload pair."""
    sandbox_dll = repo_root / "out" / "samples" / "PhysicsSandbox3D" / "GameScripts.dll"
    scratch = Path(tempfile.mkdtemp(dir=repo_root / "tmp", prefix="editor-freshness-"))
    try:
        proj = scratch / "Project"
        shutil.copytree(
            repo_root / "Samples" / "TwoPass2D",
            proj,
            ignore=shutil.ignore_patterns("CAAssets", "CAAssets.shader-manifests", ".cascaded", "bin", "obj"),
        )
        # Put a valid GameScripts.dll in project-local build/ (newer) and a stale copy in .cascaded/shader-reload/ (older)
        two_pass_dll = exe.parent.parent / "render-fixtures" / "TwoPass2D" / "GameScripts.dll"
        src_dll = two_pass_dll if two_pass_dll.is_file() else sandbox_dll
        fresh_dir = proj / "prebuilt"
        fresh_dir.mkdir(parents=True, exist_ok=True)
        fresh_dll = fresh_dir / "GameScripts.dll"
        shutil.copy2(src_dll, fresh_dll)

        # Create a valid-hash older reload release with a deliberately broken shLib payload
        store = proj / ".cascaded" / "shader-reload" / backend
        rel_id = "stale-release-001"
        rel_root = store / rel_id
        (rel_root / "game").mkdir(parents=True, exist_ok=True)
        (rel_root / "CAAssets").mkdir(parents=True, exist_ok=True)
        (rel_root / "CAAssets.shader-manifests").mkdir(parents=True, exist_ok=True)
        stale_dll = rel_root / "game" / "GameScripts.dll"
        shutil.copy2(src_dll, stale_dll)
        lib_name = "VulkanShaderLibrary.shLib" if backend == "vulkan" else "D3D12ShaderLibrary.shLib"
        stale_lib = rel_root / "CAAssets" / lib_name
        stale_lib.write_bytes(b"INVALID_STALE_SHLIB_MUST_NOT_BE_MOUNTED")
        stale_manifest = rel_root / "CAAssets.shader-manifests" / f"{lib_name}.manifest"
        stale_manifest.write_text(f"shLib-v4\n{backend}\n{hashlib.sha256(stale_lib.read_bytes()).hexdigest()}\n", encoding="utf-8")

        def sha(p: Path) -> str:
            return hashlib.sha256(p.read_bytes()).hexdigest()

        (store / "current").write_text(
            f"{rel_id} {sha(stale_dll)} {sha(stale_lib)} {sha(stale_manifest)}\n", encoding="utf-8"
        )
        # Set stale DLL older by 60 seconds and fresh DLL to now
        now_ts = time.time()
        os.utime(stale_dll, (now_ts - 60, now_ts - 60))
        os.utime(fresh_dll, (now_ts, now_ts))

        (proj / "EditorProject.json").write_text(
            json.dumps({"gameAssembly": "prebuilt/GameScripts.dll"}), encoding="utf-8"
        )

        rc, out, err, vis = run_editor(
            exe,
            ["--project", str(proj), "--backend", backend, "--headless", "15"],
            repo_root,
            timeout=60,
            check_no_visible=True,
        )
        combined = out + "\n" + err
        require(rc == 0, f"Atomic freshness run failed rc={rc}:\n{combined[-1000:]}")
        require(vis == 0, f"Atomic freshness run showed {vis} visible window(s)")
        require(
            str(fresh_dll.resolve()).lower() in out.lower(),
            f"Editor did not prefer newer EditorProject.json gameAssembly ({fresh_dll}):\n{out[:1000]}",
        )
        require(
            "Project shader mount warning" not in err,
            f"Stale ReloadRelease .shLib was NOT invalidated atomically:\n{err[-1000:]}",
        )
        print(f"[check_editor_launcher] atomic_reload_freshness ({backend})=PASS")
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


# ======================================================================================
# Default Quiet Acceptance Mode (Task 2.1)
# ======================================================================================

def run_quiet_mode(exe: Path, repo_root: Path, backends: list[str]) -> int:
    is_debug = "debug" in str(exe).lower() and "relwithdebuginfo" not in str(exe).lower()
    steady_budget_ms = 500.0 if is_debug else 200.0
    temp_before = list_launcher_temp_entries(repo_root)

    # 1-4. CLI help & negative checks
    rc, out, err, _ = run_editor(exe, ["--help"], repo_root, timeout=15)
    require(rc == 0 and "--project" in out, f"--help failed: rc={rc}, out={out}, err={err}")
    print("[check_editor_launcher] --help=PASS")

    rc, out, err, _ = run_editor(exe, ["--headless", "2"], repo_root, timeout=15)
    require(rc != 0 and "--project" in err, f"headless missing --project should fail: rc={rc}, err={err}")
    print("[check_editor_launcher] negative_missing_project=PASS")

    rc, out, err, _ = run_editor(exe, ["--project", "Samples/DoesNotExistProject"], repo_root, timeout=15)
    require(rc != 0 and "Invalid --project" in err, f"missing project dir should fail: rc={rc}, err={err}")
    print("[check_editor_launcher] negative_bad_project=PASS")

    rc, out, err, _ = run_editor(exe, ["--project", "Samples/TwoPass2D", "--backend", "opengl"], repo_root, timeout=15)
    require(rc != 0 and "Unsupported --backend" in err, f"invalid backend should fail: rc={rc}, err={err}")
    print("[check_editor_launcher] negative_bad_backend=PASS")

    # 5. Missing initial scene safe fallback
    rc, out, err, vis = run_editor(
        exe,
        ["--project", "Samples/TwoPass2D", "--scene", "Missing.scene", "--backend", backends[0], "--headless", "5"],
        repo_root,
        check_no_visible=True,
    )
    combined = out + "\n" + err
    require(rc == 0 and vis == 0, f"missing --scene failed rc={rc} vis={vis}:\n{combined[-800:]}")
    require("打开初始场景失败" in combined or "Missing.scene" in combined, f"missing scene diagnostic absent:\n{combined[-800:]}")
    print("[check_editor_launcher] missing_initial_scene_safe=PASS")

    # 6. Pure 2D project (Samples/TwoPass2D) --headless 35 on all backends (clean env)
    for backend in backends:
        rc, out, err, vis = run_editor(
            exe,
            ["--project", "Samples/TwoPass2D", "--backend", backend, "--headless", "35"],
            repo_root,
            check_no_visible=True,
        )
        combined = out + "\n" + err
        out_bytes = len(out.encode("utf-8")) + len(err.encode("utf-8"))
        require(rc == 0 and vis == 0, f"TwoPass2D ({backend}) failed rc={rc} vis={vis}:\n{combined[-1000:]}")
        require("ImGui shell callback bound" in combined, f"TwoPass2D ({backend}) missing callback bound")
        m = parse_exit_metrics(out)
        require(int(m["boundFrames"]) == 35, f"TwoPass2D ({backend}) boundFrames={m['boundFrames']} != 35")
        require(int(m["steadySamples"]) >= 20, f"TwoPass2D ({backend}) steadySamples={int(m['steadySamples'])} < 20")
        require(
            m["steadyMaxFrameMs"] < steady_budget_ms,
            f"TwoPass2D ({backend}) steadyMaxFrameMs={m['steadyMaxFrameMs']:.2f}ms >= {steady_budget_ms}ms",
        )
        require("正在编译版本" not in combined, f"TwoPass2D ({backend}) triggered unsolicited startup build:\n{combined[-1000:]}")
        require(out_bytes < 65536, f"TwoPass2D ({backend}) total log {out_bytes}B >= 65536B")
        print(
            f"[check_editor_launcher] TwoPass2D ({backend})=PASS "
            f"(35f, samples={int(m['steadySamples'])}, steadyMax={m['steadyMaxFrameMs']:.2f}ms, p95={m['steadyP95FrameMs']:.2f}ms, bytes={out_bytes}, 0 visible)"
        )

    # 7. Project-side 3D physics sandbox (Samples/PhysicsSandbox3D): 15f vs 35f clean env
    sandbox_dll = repo_root / "out" / "samples" / "PhysicsSandbox3D" / "GameScripts.dll"
    require(sandbox_dll.is_file(), f"{sandbox_dll} missing; run 'python Samples/PhysicsSandbox3D/build.py' first.")
    cascaded_dir = repo_root / "Samples" / "PhysicsSandbox3D" / ".cascaded"
    for backend in backends:
        before_cascaded = snapshot_tree(cascaded_dir)
        rc15, out15, err15, vis15 = run_editor(
            exe,
            ["--project", "Samples/PhysicsSandbox3D", "--backend", backend, "--headless", "15"],
            repo_root,
            check_no_visible=True,
        )
        require(rc15 == 0 and vis15 == 0, f"PhysicsSandbox3D ({backend}) 15f failed rc={rc15} vis={vis15}")
        bytes15 = len(out15.encode("utf-8")) + len(err15.encode("utf-8"))

        rc35, out35, err35, vis35 = run_editor(
            exe,
            ["--project", "Samples/PhysicsSandbox3D", "--backend", backend, "--headless", "35"],
            repo_root,
            check_no_visible=True,
        )
        combined = out35 + "\n" + err35
        bytes35 = len(out35.encode("utf-8")) + len(err35.encode("utf-8"))
        after_cascaded = snapshot_tree(cascaded_dir)

        require(rc35 == 0 and vis35 == 0, f"PhysicsSandbox3D ({backend}) 35f failed rc={rc35} vis={vis35}:\n{combined[-1000:]}")
        require("scene=Scenes/Sandbox.scene" in combined, f"EditorProject.json defaultScene not applied:\n{combined[-1000:]}")
        require("已自动打开初始场景：Scenes/Sandbox.scene" in combined, f"Sandbox.scene not auto-opened:\n{combined[-1000:]}")
        m = parse_exit_metrics(out35)
        require(int(m["boundFrames"]) == 35, f"PhysicsSandbox3D ({backend}) boundFrames={m['boundFrames']} != 35")
        require(int(m["steadySamples"]) >= 20, f"PhysicsSandbox3D ({backend}) steadySamples={int(m['steadySamples'])} < 20")
        require(
            m["steadyMaxFrameMs"] < steady_budget_ms,
            f"PhysicsSandbox3D ({backend}) steadyMaxFrameMs={m['steadyMaxFrameMs']:.2f}ms >= {steady_budget_ms}ms",
        )
        require("正在编译版本" not in combined, f"PhysicsSandbox3D ({backend}) triggered unsolicited startup build:\n{combined[-1000:]}")
        delta_per_frame = (bytes35 - bytes15) / 20.0
        require(
            delta_per_frame < 256.0,
            f"PhysicsSandbox3D ({backend}) steady log delta {delta_per_frame:.1f} B/frame >= 256 B/frame "
            f"(15f={bytes15}B, 35f={bytes35}B)",
        )
        require(bytes35 < 65536, f"PhysicsSandbox3D ({backend}) total 35f log {bytes35}B >= 65536B")
        require(
            before_cascaded == after_cascaded,
            f"Unsolicited .cascaded/ mutation during clean startup ({backend}): before={before_cascaded} after={after_cascaded}",
        )
        print(
            f"[check_editor_launcher] PhysicsSandbox3D ({backend})=PASS "
            f"(35f, samples={int(m['steadySamples'])}, steadyMax={m['steadyMaxFrameMs']:.2f}ms, p95={m['steadyP95FrameMs']:.2f}ms, "
            f"logDelta={delta_per_frame:.1f}B/f, total={bytes35}B, 0 rebuilds, 0 visible)"
        )

    # 8. RENDER-02 D3: missing /anim-graph.html returns explicit Chinese 503 while /assets.html stays 200.
    check_missing_anim_graph_static_503(exe, repo_root, backends[0])
    print("[check_editor_launcher] anim_graph_missing_503_and_assets_intact=PASS")

    # 9. Slow-frame watchdog self-test (1ms threshold)
    slow_env = clean_env()
    slow_env["CASCADED_EDITOR_SLOW_FRAME_MS"] = "1"
    rc, out, err, vis = run_editor(
        exe,
        ["--project", "Samples/PhysicsSandbox3D", "--backend", backends[0], "--headless", "15"],
        repo_root,
        check_no_visible=True,
        env=slow_env,
    )
    require(rc == 0 and vis == 0, f"Slow-frame self-test failed rc={rc} vis={vis}")
    for token in ("[CascadedEditor][SlowFrame]", "windowPump=", "mainPump=", "scriptTick=", "imgui=", "gpuExecute=", "modalResize=0"):
        require(token in err, f"Slow-frame self-test missing C++ watchdog token '{token}':\n{err[-1200:]}")
    for token in ("[CascadedHost][SlowTick]", "editorService=", "cef=", "scene=", "game="):
        require(token in err, f"Slow-frame self-test missing C# watchdog token '{token}':\n{err[-1200:]}")
    print("[check_editor_launcher] slow_frame_watchdog_selftest=PASS (C++ 5-stage + C# 4-stage)")

    # 9. Atomic ReloadRelease freshness check (all requested backends)
    for backend in backends:
        check_atomic_reload_freshness(exe, repo_root, backend)

    # 10. Zero lingering processes & zero temp leaks
    check_zero_lingering(exe.name)
    print(f"[check_editor_launcher] zero_lingering_processes=PASS ({exe.name})")

    temp_after = list_launcher_temp_entries(repo_root)
    leaked = sorted(temp_after - temp_before)
    require(not leaked, f"Headless launcher leaked tmp entries: {leaked}")
    print("[check_editor_launcher] zero_temp_leaks=PASS")

    print("PASS check_editor_launcher: clean-env quiet gate (2D + 3D + logDelta + watchdog + freshness + negatives + anim-graph 503) verified")
    return 0


# ======================================================================================
# Interactive Real-Desktop Acceptance Mode (Task 2.2)
# ======================================================================================

def query_editor(ws: EditorWsClient) -> tuple[dict, dict]:
    res = ws.command("ui-query", {})
    require(bool(res.get("ok")), f"ui-query failed: {res}")
    val = res.get("value", {})
    return val.get("cpp", {}), val.get("shell", {})


def query_editor_full(ws: EditorWsClient) -> tuple[dict, dict, dict]:
    res = ws.command("ui-query", {})
    require(bool(res.get("ok")), f"ui-query failed: {res}")
    val = res.get("value", {})
    return val.get("cpp", {}), val.get("shell", {}), val.get("page", {})


def _as_int(value, default: int = 0) -> int:
    try:
        return int(value)
    except (TypeError, ValueError):
        return default


def free_local_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def http_get_local(port: int, path: str, timeout: float = 3.0) -> tuple[int, str]:
    import http.client
    conn = http.client.HTTPConnection("localhost", port, timeout=timeout)
    try:
        conn.request("GET", path)
        resp = conn.getresponse()
        body = resp.read().decode("utf-8", errors="replace")
        return resp.status, body
    finally:
        conn.close()


def snapshot_external_browser_pids() -> set[int]:
    """Snapshot external browser process PIDs (zero-new-browser check for embedded CEF switching)."""
    browser_tokens = ("chrome", "msedge", "firefox", "iexplore", "opera", "brave", "vivaldi", "safari")
    try:
        res = subprocess.run(
            ["tasklist", "/FO", "CSV", "/NH"],
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=15,
        )
    except Exception:
        return set()
    pids: set[int] = set()
    for row in csv.reader(res.stdout.splitlines()):
        if len(row) < 2:
            continue
        image = row[0].strip().lower()
        if any(token in image for token in browser_tokens):
            try:
                pids.add(int(row[1]))
            except ValueError:
                pass
    return pids


def check_missing_anim_graph_static_503(exe: Path, repo_root: Path, backend: str) -> None:
    """RENDER-02 D3: /anim-graph.html missing must return the explicit Chinese 503 page, not a silent 404."""
    web_root = exe.parent / "editor-web"
    anim_page = web_root / "anim-graph.html"
    assets_page = web_root / "assets.html"
    require(anim_page.is_file() and assets_page.is_file(),
            f"editor-web pages missing under {web_root}; build EditorWeb and stage bin/editor-web first")
    original_bytes = anim_page.read_bytes()
    backup = anim_page.with_name(f".{anim_page.name}.cef503-{os.getpid()}.bak")
    if backup.exists():
        backup.unlink()
    port = free_local_port()
    inst_dir = Path(tempfile.mkdtemp(prefix="cascaded-editor-503-"))
    env = clean_env()
    env["CASCADED_EDITOR_PORT"] = str(port)
    env["CASCADED_INSTANCE_DIR"] = str(inst_dir)
    proc = subprocess.Popen(
        [str(exe), "--project", "Samples/TwoPass2D", "--backend", backend, "--headless", "100000"],
        cwd=repo_root,
        env=env,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    moved = False
    visible_seen = 0
    try:
        deadline = time.monotonic() + 20.0
        ready = False
        last_state = ""
        while time.monotonic() < deadline:
            require(proc.poll() is None, f"Editor exited before HTTP static server became ready (rc={proc.returncode})")
            visible_seen += snapshot_visible_windows_for_pids({proc.pid})
            try:
                st_a, _ = http_get_local(port, "/assets.html")
                st_g, _ = http_get_local(port, "/anim-graph.html")
                last_state = f"assets={st_a} anim-graph={st_g}"
                if st_a == 200 and st_g == 200:
                    ready = True
                    break
            except OSError as exc:
                last_state = str(exc)
            time.sleep(0.1)
        require(ready, f"Editor static server on port {port} did not serve 200 for assets/anim-graph: {last_state}")
        # Hide anim-graph.html -> explicit Chinese 503 page while /assets.html stays healthy 200.
        anim_page.replace(backup)
        moved = True
        st_missing, body_missing = http_get_local(port, "/anim-graph.html")
        require(st_missing == 503, f"/anim-graph.html missing must return 503, got {st_missing}")
        require("动画拓扑页面未构建" in body_missing and "anim-graph.html" in body_missing,
                f"503 diagnostic page missing explicit Chinese reason: {body_missing[:300]}")
        st_assets, _ = http_get_local(port, "/assets.html")
        require(st_assets == 200, f"/assets.html must remain 200 when anim-graph.html is missing, got {st_assets}")
        # Restore -> 200 with original bytes.
        backup.replace(anim_page)
        moved = False
        st_restored, body_restored = http_get_local(port, "/anim-graph.html")
        require(st_restored == 200 and body_restored.encode("utf-8", errors="replace") == original_bytes,
                f"/anim-graph.html did not recover to 200 after restore: status={st_restored}")
        visible_seen += snapshot_visible_windows_for_pids({proc.pid})
        require(visible_seen == 0, f"Static 503 probe ran with visible window(s) ({backend}): {visible_seen}")
    finally:
        if moved and backup.exists():
            backup.replace(anim_page)
        elif backup.exists():
            backup.unlink()
        if proc.poll() is None:
            proc.kill()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                pass
        shutil.rmtree(inst_dir, ignore_errors=True)


def capture_editor_screenshot(ws: EditorWsClient, save_to: Path) -> tuple[int, int, bytes]:
    res = ws.command("ui-screenshot", {"target": "window"}, timeout=15.0)
    require(bool(res.get("ok")), f"ui-screenshot failed: {res}")
    src = Path(res["value"]["path"])
    require(src.is_file(), f"ui-screenshot path missing: {src}")
    save_to.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, save_to)
    return decode_png_rgba(save_to)


def wait_scene_rt_sync(
    ws: EditorWsClient,
    timeout_s: float = 1.0,
    min_client_w: int | None = None,
    max_client_w: int | None = None,
    min_sv_w: float | None = None,
) -> tuple[dict, dict, float]:
    t0 = time.monotonic()
    last_cpp, last_shell = {}, {}
    while time.monotonic() - t0 <= timeout_s:
        last_cpp, last_shell = query_editor(ws)
        client_sz = parse_size(str(last_cpp.get("shell_client", "")))
        rt_sz = parse_size(str(last_shell.get("shell_scene_rt", "")))
        sv_rect = parse_rect(str(last_shell.get("shell_rect_sceneview", "")))
        if client_sz and rt_sz and sv_rect and sv_rect[2] > 10 and sv_rect[3] > 10:
            size_ok = (
                (min_client_w is None or client_sz[0] >= min_client_w)
                and (max_client_w is None or client_sz[0] <= max_client_w)
                and (min_sv_w is None or sv_rect[2] >= min_sv_w)
            )
            rt_matches = abs(rt_sz[0] - round(sv_rect[2])) <= 2 and abs(rt_sz[1] - round(sv_rect[3])) <= 2
            if size_ok and rt_matches:
                return last_cpp, last_shell, time.monotonic() - t0
        time.sleep(0.05)
    raise RuntimeError(
        f"SceneView RT did not synchronize within {timeout_s:.2f}s "
        f"(client={last_cpp.get('shell_client')}, rt={last_shell.get('shell_scene_rt')}, "
        f"sv_rect={last_shell.get('shell_rect_sceneview')})"
    )


def run_interactive_backend(
    exe: Path,
    repo_root: Path,
    backend: str,
    shots_dir: Path,
    simulate_blocked: bool = False,
    input_mode: str = "background",
) -> int:
    sandbox_assets = repo_root / "Samples" / "PhysicsSandbox3D" / "CAAssets"
    sandbox_resources = repo_root / "Samples" / "PhysicsSandbox3D" / "CAResources"
    sandbox_scene = sandbox_assets / "Scenes" / "Sandbox.scene"
    temp_ed06_dir = sandbox_assets / f"_TempVerifyED06_{backend}"
    if temp_ed06_dir.exists():
        shutil.rmtree(temp_ed06_dir, ignore_errors=True)
    if (sandbox_resources / f"_TempVerifyED06_{backend}").exists():
        shutil.rmtree(sandbox_resources / f"_TempVerifyED06_{backend}", ignore_errors=True)
    scene_before = sandbox_scene.read_bytes()
    port = 18610 + (0 if backend == "vulkan" else 1)
    readings_file = Path(tempfile.gettempdir()) / f"cascaded-interactive-{backend}-{os.getpid()}.txt"
    if readings_file.exists():
        readings_file.unlink()
    if shots_dir.exists():
        shutil.rmtree(shots_dir, ignore_errors=True)
    shots_dir.mkdir(parents=True, exist_ok=True)

    bg_inst_dir = shots_dir / "_cmd_instances"
    bg_inst_dir.mkdir(parents=True, exist_ok=True)
    env = clean_env()
    env["CASCADED_EDITOR_AGENT"] = "1"
    env["CASCADED_EDITOR_PORT"] = str(port)
    env["CASCADED_EDITOR_READINGS_FILE"] = str(readings_file)
    env["CASCADED_EDITOR_NO_PREFS"] = "1"
    env["CASCADED_INSTANCE_DIR"] = str(bg_inst_dir)
    # RENDER-02 D3: enable CDP oracle/page-eval for the embedded CEF mode-switch stage
    # (assets.html <-> anim-graph.html, EditorWeb back-button click, editor.panel.mode RPC).
    env["CASCADED_CEF_CDP_PORT"] = str(free_local_port())

    orig_cursor = get_cursor_pos()
    stdout_log_path = shots_dir / "editor_stdout.log"
    stderr_log_path = shots_dir / "editor_stderr.log"
    stdout_f = open(stdout_log_path, "w", encoding="utf-8", errors="replace")
    stderr_f = open(stderr_log_path, "w", encoding="utf-8", errors="replace")
    cmd = [str(exe), "--project", "Samples/PhysicsSandbox3D", "--backend", backend, "--width", "1280", "--height", "720"]
    if input_mode == "background":
        cmd.append("--background-input")
    proc = subprocess.Popen(
        cmd,
        cwd=repo_root,
        env=env,
        stdout=stdout_f,
        stderr=stderr_f,
    )
    ws: EditorWsClient | None = None
    try:
        # Wait for visible main window + WebSocket ready
        main_hwnd = 0
        deadline = time.monotonic() + 20.0
        while time.monotonic() < deadline:
            require(proc.poll() is None, f"CascadedEditor ({backend}) exited prematurely rc={proc.returncode}")
            wins = list_visible_windows_for_pid(proc.pid)
            for hwnd, title in wins:
                if "CascadedEditor" in title:
                    main_hwnd = hwnd
                    break
            if main_hwnd:
                try:
                    ws = EditorWsClient(port, timeout=5.0)
                    ws.hello()
                    break
                except OSError:
                    time.sleep(0.15)
            else:
                time.sleep(0.1)
        require(main_hwnd != 0 and ws is not None, f"CascadedEditor ({backend}) window/WS did not become ready")

        # Wait until shell is bound and SceneView + top toolbar/menu are laid out
        ready_deadline = time.monotonic() + 15.0
        cpp, shell = {}, {}
        while time.monotonic() < ready_deadline:
            try:
                cpp, shell = query_editor(ws)
                if (
                    parse_size(str(shell.get("shell_scene_rt", ""))) not in (None, (0, 0))
                    and parse_rect(str(shell.get("shell_rect_sceneview", ""))) is not None
                    and parse_rect(str(shell.get("toolbar_play_rect", ""))) is not None
                    and parse_rect(str(shell.get("menu_file_rect", ""))) is not None
                ):
                    break
            except Exception:
                pass
            time.sleep(0.15)
        require(
            parse_rect(str(shell.get("toolbar_play_rect", ""))) is not None,
            f"Editor ({backend}) toolbar_play_rect not ready: shell={shell}",
        )

        pipe_name = wait_for_command_pipe(bg_inst_dir, proc.pid, timeout_s=20.0) if input_mode == "background" else None
        drv = InteractiveInputDriver(input_mode, main_hwnd, proc.pid, pipe_name)
        if simulate_blocked or not drv.ensure_ready("initial", timeout_s=3.0):
            print(f"[interactive:{backend}] ENVIRONMENT_BLOCKED: cannot acquire foreground focus for SendInput")
            return EXIT_ENVIRONMENT_BLOCKED

        # 1. DPI + initial state + GPU screenshot
        dpi = float(shell.get("dpi_scale", 0.0))
        cpp_dpi = float(cpp.get("shell_dpi_scale", "0"))
        require(dpi > 0.0 and cpp_dpi > 0.0, f"Invalid DPI scale: shell={dpi}, cpp={cpp_dpi}")
        require(int(shell.get("scene_play", -1)) == 0, f"Unexpected initial scene_play={shell.get('scene_play')}")
        sv_node = str(cpp.get("shell_dock_node_sceneview", "-"))
        gm_node = str(cpp.get("shell_dock_node_game", "-"))
        require(sv_node != "-" and sv_node == gm_node, f"SceneView and Game must share center dock node ({backend}): sv={sv_node} game={gm_node}")
        require(str(cpp.get("shell_dock_tab_sceneview", "")) == "SceneView", f"Center dock node must default to SceneView tab ({backend}): {cpp.get('shell_dock_tab_sceneview')}")
        require(parse_rect(str(cpp.get("shell_rect_sceneview", "-"))) is not None, f"Missing C++ shell_rect_sceneview in ui-query ({backend}): {cpp}")
        require(str(cpp.get("shell_rect_game_image", "-")) == "-", f"Hidden Game tab must report '-' for shell_rect_game_image ({backend}): {cpp}")
        init_client = parse_size(str(cpp.get("shell_client", "")))
        require(init_client is not None and init_client[0] >= 1200, f"Bad initial client size: {init_client}")
        # Let CEF Asset Browser finish its initial WebSocket list-assets paint before capturing 01_initial.png
        time.sleep(0.45)
        init_img = capture_editor_screenshot(ws, shots_dir / "01_initial.png")
        sv_rect = parse_rect(str(shell["shell_rect_sceneview"]))
        require(sv_rect is not None, "Missing initial shell_rect_sceneview")
        init_stats = analyze_crop(*init_img, sv_rect)
        require(
            init_stats["white_ratio"] < 0.85 and init_stats["black_ratio"] < 0.95,
            f"Initial SceneView looks blank/white ({backend}): {init_stats}",
        )
        print(f"[interactive:{backend}] 1_initial_and_dpi=PASS (dpi={dpi:.2f}, client={init_client}, rt={shell['shell_scene_rt']})")

        # 2. Maximize -> <= 1.0s RT/layout sync + GPU screenshot
        drv.window_state("maximize")
        cpp_max, shell_max, max_elapsed = wait_scene_rt_sync(ws, timeout_s=1.0, min_client_w=init_client[0] + 100, min_sv_w=sv_rect[2] + 50)
        max_img = capture_editor_screenshot(ws, shots_dir / "02_maximized.png")
        max_sv = parse_rect(str(shell_max["shell_rect_sceneview"]))
        require(max_sv is not None and max_sv[2] > sv_rect[2] + 50, f"SceneView did not expand on maximize: {sv_rect} -> {max_sv}")
        max_stats = analyze_crop(*max_img, max_sv)
        require(max_stats["white_ratio"] < 0.85 and max_stats["black_ratio"] < 0.95, f"Maximized SceneView blank: {max_stats}")
        print(f"[interactive:{backend}] 2_maximize_sync=PASS (elapsed={max_elapsed:.3f}s, client={cpp_max['shell_client']}, rt={shell_max['shell_scene_rt']})")

        # 3. Minimize 1.0s (alive + CPU throttled) -> Restore
        drv.window_state("minimize")
        time.sleep(0.25)
        require(bool(user32.IsIconic(ctypes.c_void_p(main_hwnd))), f"Window did not enter iconic state ({backend})")
        cpu0 = get_process_cpu_seconds(proc.pid)
        time.sleep(1.0)
        require(proc.poll() is None, f"Editor crashed while minimized ({backend})")
        cpu_delta = get_process_cpu_seconds(proc.pid) - cpu0
        require(cpu_delta < 0.60, f"Minimize CPU spin detected ({backend}): cpu_delta={cpu_delta:.3f}s in 1.0s wall")
        drv.window_state("restore")
        require(drv.ensure_ready("after_restore", timeout_s=3.0), "Failed to restore window after minimize")
        cpp_res, shell_res, res_elapsed = wait_scene_rt_sync(ws, timeout_s=2.0)
        print(f"[interactive:{backend}] 3_minimize_restore=PASS (minCpu={cpu_delta:.3f}s/1s, restore={res_elapsed:.3f}s, rt={shell_res['shell_scene_rt']})")

        # 4. Custom resize via SW_SHOWNORMAL + SetWindowPos -> <= 1.0s sync
        drv.window_state("resize", width=1120, height=740)
        cpp_cust, shell_cust, cust_elapsed = wait_scene_rt_sync(ws, timeout_s=1.0, max_client_w=1150)
        cust_sv = parse_rect(str(shell_cust["shell_rect_sceneview"]))
        require(cust_sv is not None, "Missing SceneView rect after custom resize")
        capture_editor_screenshot(ws, shots_dir / "05_custom_resize.png")
        print(f"[interactive:{backend}] 4_custom_resize=PASS (elapsed={cust_elapsed:.3f}s, client={cpp_cust['shell_client']}, rt={shell_cust['shell_scene_rt']})")

        # 5. Real SendInput LMB click inside SceneView -> entity selected + RGB Gizmo visible
        require(drv.ensure_ready("before_lmb_pick", timeout_s=2.0), "Lost foreground before LMB pick")
        picked = "-"
        offsets = [(0.50, 0.50), (0.50, 0.56), (0.44, 0.52), (0.56, 0.52), (0.50, 0.44), (0.38, 0.54), (0.62, 0.54), (0.50, 0.62)]
        for fx, fy in offsets:
            cx = cust_sv[0] + cust_sv[2] * fx
            cy = cust_sv[1] + cust_sv[3] * fy
            drv.click_client(cx, cy, "left", hold_s=0.05)
            time.sleep(0.12)
            _, sh_now = query_editor(ws)
            sel = str(sh_now.get("scene_selection", "-"))
            if sel and sel != "-":
                picked = sel
                break
        require(picked != "-", f"Real SendInput LMB click inside SceneView never selected an entity ({backend})")
        pick_img = capture_editor_screenshot(ws, shots_dir / "03_picked_gizmo.png")
        pick_stats = analyze_crop(*pick_img, cust_sv)
        require(
            pick_stats["gizmo_pixels"] >= 20,
            f"Picked entity '{picked}' but RGB Gizmo pixels not visible in SceneView ({backend}): {pick_stats}",
        )
        print(f"[interactive:{backend}] 5_sendinput_pick_gizmo=PASS (selection={picked}, gizmoPixels={int(pick_stats['gizmo_pixels'])})")

        # 6. Real SendInput RMB drag + mouse wheel + F/W/E/R keys -> visible camera pixel change
        sv_cx = cust_sv[0] + cust_sv[2] * 0.5
        sv_cy = cust_sv[1] + cust_sv[3] * 0.5
        drv.drag_client(sv_cx, sv_cy, sv_cx + 140, sv_cy - 50, button="right", steps=14)
        time.sleep(0.15)
        drag_img = capture_editor_screenshot(ws, shots_dir / "04_after_camera_drag.png")
        cam_diff = crop_mean_abs_diff(pick_img, drag_img, cust_sv)
        require(cam_diff > 3.0, f"RMB drag did not visibly change SceneView pixels ({backend}): meanAbsDiff={cam_diff:.2f}")

        drv.wheel_client(sv_cx, sv_cy, 480)
        time.sleep(0.15)
        wheel_img = capture_editor_screenshot(ws, shots_dir / "04b_after_wheel.png")
        wheel_diff = crop_mean_abs_diff(drag_img, wheel_img, cust_sv)
        require(wheel_diff > 0.8, f"Mouse wheel zoom did not visibly change SceneView pixels ({backend}): meanAbsDiff={wheel_diff:.2f}")

        for vk in (ord("E"), ord("R"), ord("W")):
            drv.key(vk, hold_s=0.04)
            time.sleep(0.06)
        drv.key(ord("F"), hold_s=0.05)
        time.sleep(0.15)
        frame_img = capture_editor_screenshot(ws, shots_dir / "04c_after_frame_key.png")
        frame_diff = crop_mean_abs_diff(wheel_img, frame_img, cust_sv)
        require(frame_diff > 1.0, f"'F' frame-selected key did not visibly refocus SceneView ({backend}): meanAbsDiff={frame_diff:.2f}")
        _, sh_after_keys = query_editor(ws)
        require(str(sh_after_keys.get("scene_selection", "-")) != "-", "Selection unexpectedly cleared after tool keys")
        print(f"[interactive:{backend}] 6_sendinput_camera_and_keys=PASS (orbitDiff={cam_diff:.2f}, wheelDiff={wheel_diff:.2f}, frameKeyDiff={frame_diff:.2f})")

        # Helper: click any top menu/toolbar button using exact rect from ui-query (zero hardcoded coordinates)
        def click_ui_rect(field_name: str) -> None:
            require(drv.ensure_ready(f"click:{field_name}", timeout_s=2.0), f"Lost foreground before clicking {field_name}")
            _, sh_btn = query_editor(ws)
            btn_rect = parse_rect(str(sh_btn.get(field_name, "-")))
            require(btn_rect is not None and btn_rect[2] > 4 and btn_rect[3] > 4, f"Missing {field_name} in ui-query: {sh_btn}")
            drv.click_client(btn_rect[0] + btn_rect[2] * 0.5, btn_rect[1] + btn_rect[3] * 0.5, "left", hold_s=0.05)

        def wait_play_state(expected_play: int, timeout_s: float = 10.0) -> int:
            dl = time.monotonic() + timeout_s
            while time.monotonic() < dl:
                require(proc.poll() is None, f"Editor crashed while waiting scene_play={expected_play} ({backend})")
                _, sh_p = query_editor(ws)
                play_hwnd = 0
                for hwnd, title in list_visible_windows_for_pid(proc.pid):
                    if hwnd != main_hwnd and "场景窗口" in title:
                        play_hwnd = hwnd
                        break
                if int(sh_p.get("scene_play", -1)) == expected_play:
                    if expected_play == 1 and play_hwnd != 0:
                        return play_hwnd
                    if expected_play == 0 and play_hwnd == 0:
                        return 0
                time.sleep(0.1)
            raise RuntimeError(f"Timed out waiting for scene_play={expected_play} ({backend})")

        # 6b. File menu Close Scene -> empty state -> reopen via real SendInput click on Hierarchy empty-state button
        click_ui_rect("menu_file_rect")
        time.sleep(0.15)
        click_ui_rect("menu_close_rect")
        dl_close = time.monotonic() + 5.0
        while time.monotonic() < dl_close:
            _, sh_cl = query_editor(ws)
            if int(sh_cl.get("scene_has_document", 1)) == 0 and parse_rect(str(sh_cl.get("empty_open_default_rect", "-"))) is not None:
                break
            time.sleep(0.08)
        _, sh_closed = query_editor(ws)
        require(int(sh_closed.get("scene_has_document", -1)) == 0, f"File->Close did not close scene ({backend}): {sh_closed}")
        require(parse_rect(str(sh_closed.get("empty_open_default_rect", "-"))) is not None, f"Missing empty-state reopen button: {sh_closed}")
        click_ui_rect("empty_open_default_rect")
        dl_reopen = time.monotonic() + 6.0
        while time.monotonic() < dl_reopen:
            _, sh_ro = query_editor(ws)
            if int(sh_ro.get("scene_has_document", 0)) == 1:
                break
            time.sleep(0.1)
        _, sh_reopened = query_editor(ws)
        require(int(sh_reopened.get("scene_has_document", 0)) == 1, f"Empty-state button did not reopen Sandbox.scene: {sh_reopened}")
        print(f"[interactive:{backend}] 6b_file_close_and_empty_reopen=PASS")

        # 7a. ED-04 Default Docked Game View Play: auto-focus, 0 popup windows, SendInput W/Space, Pause/Step, focus-loss isolation, Stop
        _, sh_pre_play = query_editor(ws)
        require(str(sh_pre_play.get("scene_play_mode", "")) == "docked", f"Default play mode must be docked ({backend}): {sh_pre_play}")
        require(int(sh_pre_play.get("shell_game_visible", -1)) == 0, f"Game tab should be hidden by default ({backend}): {sh_pre_play}")
        require(int(sh_pre_play.get("shell_game_renders", -1)) == 0, f"Hidden Game tab must do 0 GPU renders ({backend}): {sh_pre_play}")
        click_ui_rect("toolbar_play_rect")
        dl_dock = time.monotonic() + 8.0
        while time.monotonic() < dl_dock:
            require(proc.poll() is None, f"Editor crashed entering docked Play ({backend})")
            _, sh_d = query_editor(ws)
            if (
                int(sh_d.get("scene_play", 0)) == 1
                and int(sh_d.get("shell_game_visible", 0)) == 1
                and int(sh_d.get("shell_game_focused", 0)) == 1
                and str(sh_d.get("shell_game_rt", "0x0")) != "0x0"
            ):
                break
            time.sleep(0.08)
        f_dock, sh_play_before = query_editor(ws)
        require(int(sh_play_before.get("scene_play", 0)) == 1, f"Docked Play did not start ({backend}): {sh_play_before}")
        require(int(sh_play_before.get("shell_game_visible", 0)) == 1, f"Docked Play did not switch to Game tab ({backend}): {sh_play_before}")
        require(int(sh_play_before.get("shell_game_focused", 0)) == 1, f"Docked Play did not focus Game tab ({backend}): {sh_play_before}")
        popup_windows = [t for h, t in list_visible_windows_for_pid(proc.pid) if h != main_hwnd and "场景窗口" in t]
        require(not popup_windows, f"Docked Play unexpectedly spawned popup OS window ({backend}): {popup_windows}")
        game_crop = parse_rect(str(f_dock.get("shell_rect_game_image", "-")))
        require(game_crop is not None and game_crop[2] > 60 and game_crop[3] > 60, f"Invalid docked Game crop rect ({backend}): {f_dock} {sh_play_before}")
        digest_before = str(sh_play_before.get("scene_play_transforms_digest", "-"))
        require(digest_before != "-", f"Missing scene_play_transforms_digest in docked Play ({backend})")
        game_img_before = capture_editor_screenshot(ws, shots_dir / "06_game_docked_before.png")
        game_stats_before = analyze_crop(*game_img_before, game_crop)
        require(
            game_stats_before["white_ratio"] < 0.85 and game_stats_before["black_ratio"] < 0.95,
            f"Docked Game view looks blank/white before input ({backend}): {game_stats_before}",
        )

        # Send real W + Space directly to focused docked Game view
        require(drv.ensure_ready("docked_game_input", timeout_s=3.0), f"Lost foreground before docked Game input ({backend})")
        drv.key(ord("W"), hold_s=0.45)
        time.sleep(0.05)
        drv.key(0x20, hold_s=0.15)  # VK_SPACE
        time.sleep(0.20)
        _, sh_play_after = query_editor(ws)
        digest_after = str(sh_play_after.get("scene_play_transforms_digest", "-"))
        require(
            digest_after != "-" and digest_after != digest_before,
            f"Docked Game W/Space SendInput did not change live Play transforms ({backend}): before={digest_before} after={digest_after}",
        )
        game_img_after = capture_editor_screenshot(ws, shots_dir / "07_game_docked_after.png")
        game_diff = crop_mean_abs_diff(game_img_before, game_img_after, game_crop)
        require(
            game_diff > 1.5,
            f"Docked Game view pixels did not visibly change after W/Space ({backend}): meanAbsDiff={game_diff:.2f}",
        )

        # Toolbar Pause -> verify freeze -> Step -> verify StepIndex advances by exact +1 and stays paused
        click_ui_rect("toolbar_pause_rect")
        time.sleep(0.15)
        _, sh_paused = query_editor(ws)
        require(int(sh_paused.get("scene_paused", 0)) == 1, f"Toolbar Pause did not pause docked Play ({backend}): {sh_paused}")
        step_before = int(sh_paused.get("scene_play_step_index", -1))
        require(step_before >= 0, f"Missing scene_play_step_index while paused ({backend}): {sh_paused}")
        digest_paused_1 = str(sh_paused.get("scene_play_transforms_digest", "-"))
        time.sleep(0.20)
        _, sh_paused_2 = query_editor(ws)
        require(
            int(sh_paused_2.get("scene_play_step_index", -1)) == step_before
            and str(sh_paused_2.get("scene_play_transforms_digest", "-")) == digest_paused_1,
            f"Simulation advanced while docked Play was paused ({backend}): before={step_before} after={sh_paused_2.get('scene_play_step_index')}",
        )
        click_ui_rect("toolbar_step_rect")
        dl_step = time.monotonic() + 3.0
        sh_stepped = sh_paused_2
        while time.monotonic() < dl_step:
            _, sh_stepped = query_editor(ws)
            if int(sh_stepped.get("scene_play_step_index", -1)) == step_before + 1:
                break
            time.sleep(0.05)
        require(
            int(sh_stepped.get("scene_paused", 0)) == 1
            and int(sh_stepped.get("scene_play_step_index", -1)) == step_before + 1,
            f"Toolbar Step did not advance exactly +1 fixed step while staying paused ({backend}): before={step_before} after={sh_stepped}",
        )

        # Unpause and test focus-loss input isolation by clicking Inspector + focus-regain restoration
        click_ui_rect("toolbar_pause_rect")
        time.sleep(0.10)
        f_insp, _ = query_editor(ws)
        insp_rect = parse_rect(str(f_insp.get("shell_winrect_inspector", "-")))
        require(insp_rect is not None, f"Missing Inspector winrect ({backend})")
        drv.click_client(insp_rect[0] + 24, insp_rect[1] + 28, "left", hold_s=0.05)
        time.sleep(0.15)
        _, sh_defoc = query_editor(ws)
        require(int(sh_defoc.get("shell_game_focused", 1)) == 0, f"Game stayed focused after clicking Inspector ({backend}): {sh_defoc}")
        # Wait briefly for any residual physics velocity from earlier jump to settle, then verify unfocused W does NOT move player
        dl_settle = time.monotonic() + 3.0
        settled_digest = str(sh_defoc.get("scene_play_transforms_digest", "-"))
        while time.monotonic() < dl_settle:
            time.sleep(0.15)
            _, sh_s = query_editor(ws)
            cur_d = str(sh_s.get("scene_play_transforms_digest", "-"))
            if cur_d == settled_digest and cur_d != "-":
                break
            settled_digest = cur_d
        drv.key(ord("W"), hold_s=0.25)
        time.sleep(0.12)
        _, sh_after_unfocused_w = query_editor(ws)
        require(
            int(sh_after_unfocused_w.get("shell_game_focused", 1)) == 0
            and str(sh_after_unfocused_w.get("scene_play_transforms_digest", "-")) == settled_digest,
            f"Unfocused W leaked into docked Game input ({backend}): before={settled_digest} after={sh_after_unfocused_w}",
        )
        # Click back inside Game viewport -> verify focus restored and W drives transforms again
        drv.click_client(game_crop[0] + game_crop[2] * 0.5, game_crop[1] + game_crop[3] * 0.5, "left", hold_s=0.05)
        time.sleep(0.12)
        _, sh_refoc = query_editor(ws)
        require(int(sh_refoc.get("shell_game_focused", 0)) == 1, f"Clicking Game viewport did not restore focus ({backend}): {sh_refoc}")
        drv.key(ord("W"), hold_s=0.30)
        time.sleep(0.12)
        _, sh_after_refoc_w = query_editor(ws)
        require(
            str(sh_after_refoc_w.get("scene_play_transforms_digest", "-")) != settled_digest,
            f"Refocused Game viewport did not respond to W ({backend}): digest stayed {settled_digest}",
        )
        # Verify Play.Busy read-only guard on asset-authoring create/rename/move/delete and scene-asset-action during active docked Play
        p_cat = ws.command("asset-authoring", {"action": "catalog", "paths": []})
        p_gen = str(p_cat.get("value", {}).get("generation", "")) if p_cat.get("ok") else ""
        for p_act, p_args in (
            ("create", {"action": "create", "generation": p_gen, "directory": "", "typeId": "builtin.folder", "name": "_PlayBlockedDir"}),
            ("rename", {"action": "rename", "path": "Shaders/SandboxLit.slang", "newName": "SandboxLitBlocked.slang"}),
            ("move", {"action": "move", "path": "Shaders/SandboxLit.slang", "directory": "Scenes"}),
            ("delete", {"action": "delete", "path": "Shaders/SandboxLit.slang"}),
        ):
            p_res = ws.command("asset-authoring", p_args)
            require(not p_res.get("ok"), f"Play.Busy must reject asset-authoring {p_act} ({backend}): {p_res}")
        p_inst = ws.command("scene-asset-action", {"action": "instantiate-scene", "path": "Scenes/Sandbox.scene"})
        require(not p_inst.get("ok"), f"Play.Busy must reject scene-asset-action instantiate-scene ({backend}): {p_inst}")
        # Stop docked Play
        click_ui_rect("toolbar_play_rect")
        dl_stop = time.monotonic() + 8.0
        while time.monotonic() < dl_stop:
            _, sh_st = query_editor(ws)
            if int(sh_st.get("scene_play", 1)) == 0:
                break
            time.sleep(0.08)
        _, sh_stopped = query_editor(ws)
        require(int(sh_stopped.get("scene_play", 1)) == 0 and int(sh_stopped.get("scene_paused", 1)) == 0,
                f"Docked Play stop failed ({backend}): {sh_stopped}")
        print(
            f"[interactive:{backend}] 7a_docked_game_play_input_pause_step_focus=PASS "
            f"(digestChanged=True, gamePixelDiff={game_diff:.2f}, popupWindows=0)"
        )

        # 7b. Edit-mode Game preview + aspect presets (16:9, 1280x720, Free) + Popup mode smoke test
        time.sleep(0.15)
        f_edit_game, sh_edit_game = query_editor(ws)
        require(int(sh_edit_game.get("shell_game_visible", 0)) == 1, f"Game tab should remain visible after Stop ({backend})")
        edit_game_crop = parse_rect(str(f_edit_game.get("shell_rect_game_image", "-"))) or game_crop
        edit_game_img = capture_editor_screenshot(ws, shots_dir / "08_game_edit_preview.png")
        edit_game_stats = analyze_crop(*edit_game_img, edit_game_crop)
        require(
            edit_game_stats["white_ratio"] < 0.85 and edit_game_stats["black_ratio"] < 0.95,
            f"Edit-mode Game preview looks blank ({backend}): {edit_game_stats}",
        )
        click_ui_rect("game_preset_16_9_rect")
        time.sleep(0.15)
        _, sh_169 = query_editor(ws)
        require(str(sh_169.get("game_aspect_preset", "")) == "16:9", f"Failed switching Game preset to 16:9 ({backend}): {sh_169}")
        click_ui_rect("game_preset_1280x720_rect")
        time.sleep(0.20)
        _, sh_720 = query_editor(ws)
        require(
            str(sh_720.get("game_aspect_preset", "")) == "1280x720" and str(sh_720.get("shell_game_rt", "")) == "1280x720",
            f"Failed switching Game preset to 1280x720 ({backend}): {sh_720}",
        )
        capture_editor_screenshot(ws, shots_dir / "09_game_preset_1280x720.png")
        click_ui_rect("game_preset_free_rect")
        time.sleep(0.10)
        # Toggle to Popup mode -> start Play -> confirm popup OS window -> close via WM_CLOSE -> restore Docked
        click_ui_rect("game_mode_toggle_rect")
        time.sleep(0.15)
        _, sh_pop_mode = query_editor(ws)
        require(str(sh_pop_mode.get("scene_play_mode", "")) == "popup", f"Failed switching to popup play mode ({backend}): {sh_pop_mode}")
        click_ui_rect("toolbar_play_rect")
        play_hwnd = wait_play_state(1, timeout_s=10.0)
        require(play_hwnd != 0, f"Popup mode Play did not open OS window ({backend})")
        time.sleep(0.20)
        user32.PostMessageW(ctypes.c_void_p(play_hwnd), WM_CLOSE, 0, 0)
        wait_play_state(0, timeout_s=10.0)
        click_ui_rect("game_mode_toggle_rect")
        time.sleep(0.12)
        _, sh_back_docked = query_editor(ws)
        require(str(sh_back_docked.get("scene_play_mode", "")) == "docked", f"Failed restoring docked play mode ({backend}): {sh_back_docked}")
        # Verify Window menu panel hide (Console) + Reset Default Layout restoration
        click_ui_rect("menu_window_rect")
        time.sleep(0.12)
        click_ui_rect("menu_window_console_rect")
        time.sleep(0.15)
        _, sh_hide_console = query_editor(ws)
        require(int(sh_hide_console.get("shell_window_console", -1)) == 0, f"Window->Console did not hide Console ({backend}): {sh_hide_console}")
        click_ui_rect("menu_window_rect")
        time.sleep(0.12)
        click_ui_rect("menu_window_reset_rect")
        time.sleep(0.20)
        _, sh_reset_layout = query_editor(ws)
        require(int(sh_reset_layout.get("shell_window_console", 0)) == 1, f"Window->Reset Default Layout did not restore Console ({backend}): {sh_reset_layout}")
        # ED-09: Verify real SendInput clicks on Toolbar Snap, Console Collapse & Clear, Hierarchy Fold, and Inspector KeepWorld
        require(int(sh_reset_layout.get("scene_snap_enabled", -1)) == 0, f"Expected initial snap disabled ({backend}): {sh_reset_layout}")
        require(int(sh_reset_layout.get("console_entry_count", 0)) > 0, f"Expected non-empty structured Console log ({backend}): {sh_reset_layout}")
        click_ui_rect("toolbar_snap_toggle_rect")
        time.sleep(0.12)
        _, sh_snap_on = query_editor(ws)
        require(int(sh_snap_on.get("scene_snap_enabled", 0)) == 1, f"Toolbar Snap toggle failed ({backend}): {sh_snap_on}")
        click_ui_rect("toolbar_snap_step_rect")
        time.sleep(0.12)
        _, sh_snap_step = query_editor(ws)
        require(str(sh_snap_step.get("scene_snap_step", "")) == "1", f"Toolbar Snap step cycle failed ({backend}): {sh_snap_step}")
        # Restore Snap state cleanly
        click_ui_rect("toolbar_snap_toggle_rect")
        time.sleep(0.10)
        click_ui_rect("toolbar_snap_step_rect")
        time.sleep(0.10)
        click_ui_rect("toolbar_snap_step_rect")
        time.sleep(0.10)

        # Bring Console tab to front via Window->Console (hide -> show focuses Console), then click Collapse & Clear via SendInput
        click_ui_rect("menu_window_rect")
        time.sleep(0.12)
        click_ui_rect("menu_window_console_rect")
        time.sleep(0.12)
        click_ui_rect("menu_window_rect")
        time.sleep(0.12)
        click_ui_rect("menu_window_console_rect")
        time.sleep(0.18)
        _, sh_console_front = query_editor(ws)
        require(sh_console_front.get("console_collapse_rect", "-") != "-", f"Console collapse rect unavailable when focused ({backend}): {sh_console_front}")
        require(sh_console_front.get("console_clear_rect", "-") != "-", f"Console clear rect unavailable when focused ({backend}): {sh_console_front}")
        collapse_before = int(sh_console_front.get("console_collapse_enabled", 1))
        click_ui_rect("console_collapse_rect")
        time.sleep(0.12)
        _, sh_collapse_toggled = query_editor(ws)
        require(int(sh_collapse_toggled.get("console_collapse_enabled", -1)) == (0 if collapse_before else 1), f"Console collapse toggle failed ({backend}): {sh_collapse_toggled}")
        click_ui_rect("console_collapse_rect")
        time.sleep(0.10)
        count_before_clear = int(sh_console_front.get("console_entry_count", 0))
        require(count_before_clear >= 10, f"Expected >= 10 Console entries before clear ({backend}): {sh_console_front}")
        click_ui_rect("console_clear_rect")
        time.sleep(0.12)
        _, sh_console_cleared = query_editor(ws)
        count_after_clear = int(sh_console_cleared.get("console_entry_count", -1))
        # Note: query_editor(ws) issues 2 ui-query WebSocket commands right after Clear(), which may enqueue up to 2 '[编辑器] 命令已入队' entries.
        require(
            0 <= count_after_clear <= 3 and count_after_clear < count_before_clear // 4,
            f"Console clear button did not clear entries ({backend}): before={count_before_clear}, after={count_after_clear}, snap={sh_console_cleared}",
        )

        # Verify Hierarchy fold toggle on PillarBase via SendInput (collapse & restore)
        _, sh_before_fold = query_editor(ws)
        require(sh_before_fold.get("hierarchy_fold_rect", "-") != "-", f"Hierarchy fold rect unavailable ({backend}): {sh_before_fold}")
        require(int(sh_before_fold.get("hierarchy_fold_collapsed", -1)) == 0, f"Expected PillarBase expanded initially ({backend}): {sh_before_fold}")
        click_ui_rect("hierarchy_fold_rect")
        time.sleep(0.12)
        _, sh_after_fold = query_editor(ws)
        require(int(sh_after_fold.get("hierarchy_fold_collapsed", -1)) == 1, f"Hierarchy fold click did not collapse PillarBase ({backend}): {sh_after_fold}")
        click_ui_rect("hierarchy_fold_rect")
        time.sleep(0.12)
        _, sh_fold_restored = query_editor(ws)
        require(int(sh_fold_restored.get("hierarchy_fold_collapsed", -1)) == 0, f"Hierarchy fold restore failed ({backend}): {sh_fold_restored}")

        # Select PillarBase in Hierarchy (just to the right of its fold button) via SendInput, then verify Inspector KeepWorld checkbox toggle
        fold_rect = parse_rect(str(sh_fold_restored.get("hierarchy_fold_rect", "-")))
        require(fold_rect is not None, f"Missing hierarchy_fold_rect ({backend})")
        drv.click_client(fold_rect[0] + fold_rect[2] + 24.0, fold_rect[1] + fold_rect[3] * 0.5, "left", hold_s=0.05)
        time.sleep(0.15)
        _, sh_before_kw = query_editor(ws)
        require(str(sh_before_kw.get("scene_selection", "-")) != "-", f"Clicking PillarBase in Hierarchy did not select entity ({backend}): {sh_before_kw}")
        require(sh_before_kw.get("inspector_keep_world_rect", "-") != "-", f"Inspector KeepWorld rect missing after selecting entity ({backend}): {sh_before_kw}")
        kw_before = int(sh_before_kw.get("inspector_keep_world_enabled", 1))
        click_ui_rect("inspector_keep_world_rect")
        time.sleep(0.12)
        _, sh_after_kw = query_editor(ws)
        require(int(sh_after_kw.get("inspector_keep_world_enabled", -1)) == (0 if kw_before else 1), f"Inspector KeepWorld toggle failed ({backend}): {sh_after_kw}")
        click_ui_rect("inspector_keep_world_rect")
        time.sleep(0.10)
        # Restore default layout so Asset Browser is back in front for step 7c
        click_ui_rect("menu_window_rect")
        time.sleep(0.12)
        click_ui_rect("menu_window_reset_rect")
        time.sleep(0.20)
        print(f"[interactive:{backend}] 7b_game_edit_preview_presets_and_popup_smoke=PASS (incl. ED-09 snap, console clear/collapse, hierarchy fold, inspector)")

        # 7c. ED-05/ED-06/3D-08/3D-09 Unity Asset Browser live authoring (catalog/create/directories/rename/move/reveal/delete) + sub-scene instantiation
        cat_res = ws.command("asset-authoring", {"action": "catalog", "paths": []})
        require(bool(cat_res.get("ok")), f"asset-authoring catalog failed ({backend}): {cat_res}")
        cat_val = cat_res.get("value", {})
        cat_gen = str(cat_val.get("generation", ""))
        cat_ids = [i.get("typeId") for i in cat_val.get("items", []) if i.get("source") == "builtin"]
        require(
            cat_ids == ["builtin.folder", "builtin.csharp-script", "builtin.entity-behavior", "builtin.scene", "builtin.shader"],
            f"Unexpected builtin asset creators ({backend}): {cat_ids}",
        )
        tmp_dir_name = temp_ed06_dir.name
        c_dir = ws.command(
            "asset-authoring",
            {"action": "create", "generation": cat_gen, "directory": "", "typeId": "builtin.folder", "name": tmp_dir_name},
        )
        require(bool(c_dir.get("ok")) and c_dir["value"].get("path") == tmp_dir_name, f"Create folder failed: {c_dir}")
        c_sub = ws.command(
            "asset-authoring",
            {"action": "create", "generation": cat_gen, "directory": tmp_dir_name, "typeId": "builtin.folder", "name": "Sub"},
        )
        require(bool(c_sub.get("ok")) and c_sub["value"].get("path") == f"{tmp_dir_name}/Sub", f"Create subfolder failed: {c_sub}")
        ls1 = ws.command("list-assets", {})
        require(bool(ls1.get("ok")) and tmp_dir_name in ls1["value"].get("directories", []), f"Empty dir missing in list-assets: {ls1}")
        c_scn = ws.command(
            "asset-authoring",
            {"action": "create", "generation": cat_gen, "directory": tmp_dir_name, "typeId": "builtin.scene", "name": "TempStage"},
        )
        require(bool(c_scn.get("ok")) and c_scn["value"].get("path") == f"{tmp_dir_name}/TempStage.scene", f"Create scene failed: {c_scn}")
        # Verify 3D-08 hybrid identity + ASSET-05a separation: .scene lives in CAAssets (not CAResources) with assetGuid & zero .meta
        created_scene_file = temp_ed06_dir / "TempStage.scene"
        require(created_scene_file.is_file(), f"Created .scene missing under CAAssets ({backend}): {created_scene_file}")
        require(not (sandbox_resources / tmp_dir_name / "TempStage.scene").exists(),
                f"ASSET-05a violation: .scene must NOT be written under CAResources ({backend})")
        created_scene_json = json.loads(created_scene_file.read_text(encoding="utf-8"))
        orig_guid = str(created_scene_json.get("assetGuid", ""))
        require(len(orig_guid) == 36, f"New .scene missing assetGuid header ({backend}): {created_scene_json}")
        require(not (temp_ed06_dir / "TempStage.scene.meta").exists(), f"Engine .scene must NOT generate .meta ({backend})")
        r_scn = ws.command(
            "asset-authoring",
            {"action": "rename", "path": f"{tmp_dir_name}/TempStage.scene", "newName": "TempStage2"},
        )
        require(bool(r_scn.get("ok")) and r_scn["value"].get("path") == f"{tmp_dir_name}/TempStage2.scene", f"Rename scene failed: {r_scn}")
        # 3D-08: Move scene into Sub/ via asset-authoring: move and confirm GUID is preserved
        m_scn = ws.command(
            "asset-authoring",
            {"action": "move", "path": f"{tmp_dir_name}/TempStage2.scene", "directory": f"{tmp_dir_name}/Sub"},
        )
        moved_scene_rel = f"{tmp_dir_name}/Sub/TempStage2.scene"
        require(bool(m_scn.get("ok")) and m_scn["value"].get("path") == moved_scene_rel, f"Move scene failed: {m_scn}")
        moved_scene_file = temp_ed06_dir / "Sub" / "TempStage2.scene"
        moved_scene_json = json.loads(moved_scene_file.read_text(encoding="utf-8"))
        require(str(moved_scene_json.get("assetGuid", "")) == orig_guid, f"Move scene changed assetGuid ({backend})")
        # Populate 2 entities in TempStage2.scene and instantiate it into Sandbox.scene via 3D-09 scene-asset-action: instantiate-scene
        moved_scene_json["scene"]["entities"] = [
            {
                "id": "11111111-1111-4111-8111-111111111111",
                "name": "TempPropRoot",
                "transform": {"position": [0.0, 2.0, 0.0], "rotation": [0.0, 0.0, 0.0], "scale": [1.0, 1.0, 1.0]},
                "components": [],
                "meshRenderer": None,
            },
            {
                "id": "22222222-2222-4222-8222-222222222222",
                "name": "TempPropChild",
                "transform": {"position": [0.0, 1.0, 0.0], "rotation": [0.0, 0.0, 0.0], "scale": [1.0, 1.0, 1.0]},
                "components": [],
                "meshRenderer": None,
            },
        ]
        moved_scene_file.write_text(json.dumps(moved_scene_json, indent=2), encoding="utf-8")
        _, sh_before_inst = query_editor(ws)
        count_before_inst = int(sh_before_inst.get("scene_entity_count", 0))
        require(count_before_inst > 0, f"Expected Sandbox.scene entities > 0 before instantiate-scene ({backend}): {sh_before_inst}")
        inst_res = ws.command("scene-asset-action", {"action": "instantiate-scene", "path": moved_scene_rel})
        require(bool(inst_res.get("ok")), f"scene-asset-action instantiate-scene failed ({backend}): {inst_res}")
        time.sleep(0.15)
        _, sh_after_inst = query_editor(ws)
        count_after_inst = int(sh_after_inst.get("scene_entity_count", 0))
        require(
            count_after_inst == count_before_inst + 2,
            f"instantiate-scene entity count mismatch ({backend}): before={count_before_inst}, after={count_after_inst}",
        )
        # Self-nesting Sandbox.scene into itself must be rejected with E_SCENE_EDIT
        self_inst = ws.command("scene-asset-action", {"action": "instantiate-scene", "path": "Scenes/Sandbox.scene"})
        require(not self_inst.get("ok"), f"Self-nesting Sandbox.scene must be rejected ({backend}): {self_inst}")
        rev = ws.command("asset-authoring", {"action": "reveal", "path": moved_scene_rel})
        require(bool(rev.get("ok")) and rev["value"].get("revealed") is False, f"Reveal must stay silent in agent mode: {rev}")
        # Protect open Sandbox.scene AND its parent directory Scenes from rename, move and delete
        for bad_act, bad_args in (
            ("delete-scene", {"action": "delete", "path": "Scenes/Sandbox.scene"}),
            ("rename-scene", {"action": "rename", "path": "Scenes/Sandbox.scene", "newName": "SandboxRenamed.scene"}),
            ("move-scene", {"action": "move", "path": "Scenes/Sandbox.scene", "directory": tmp_dir_name}),
            ("delete-parent", {"action": "delete", "path": "Scenes"}),
            ("rename-parent", {"action": "rename", "path": "Scenes", "newName": "ScenesRenamed"}),
            ("move-parent", {"action": "move", "path": "Scenes", "directory": tmp_dir_name}),
        ):
            prot = ws.command("asset-authoring", bad_args)
            require(not prot.get("ok"), f"Open scene guard ({bad_act}) must reject ({backend}): {prot}")
        # Clean up temporary directory through asset-authoring delete
        d_dir = ws.command("asset-authoring", {"action": "delete", "path": tmp_dir_name})
        require(bool(d_dir.get("ok")) and not temp_ed06_dir.exists(), f"Delete temp folder failed: {d_dir}")
        ls2 = ws.command("list-assets", {})
        require(bool(ls2.get("ok")) and tmp_dir_name not in ls2["value"].get("directories", []), f"Deleted dir still in list-assets: {ls2}")
        # Capture dedicated Asset Browser verification on maximized window (ensure Asset Browser tab is active!)
        sel_tab = ws.command("ui-action", {"target": "资产浏览器"})
        require(bool(sel_tab.get("ok")), f"Failed selecting Asset Browser tab ({backend}): {sel_tab}")
        drv.window_state("maximize")
        cpp_ab, _, _ = wait_scene_rt_sync(ws, timeout_s=1.0, min_client_w=init_client[0] + 100)
        time.sleep(0.35)
        ab_base_img = capture_editor_screenshot(ws, shots_dir / "10_unity_asset_browser_maximized.png")
        asset_winrect = parse_rect(str(cpp_ab.get("shell_winrect_asset", "-")))
        require(asset_winrect is not None and asset_winrect[2] > 200 and asset_winrect[3] > 120,
                f"Invalid shell_winrect_asset ({backend}): {cpp_ab.get('shell_winrect_asset')}")
        # Real SendInput right-click in Asset Browser right-pane blank area -> open Unity context menu + screenshot
        require(drv.ensure_ready("asset_browser_ctx", timeout_s=2.0), f"Lost foreground before Asset Browser context menu ({backend})")
        drv.click_client(asset_winrect[0] + asset_winrect[2] * 0.65, asset_winrect[1] + asset_winrect[3] * 0.72, "right", hold_s=0.05)
        time.sleep(0.40)
        ab_menu_img = capture_editor_screenshot(ws, shots_dir / "11_unity_asset_browser_context_menu.png")
        menu_diff = crop_mean_abs_diff(ab_base_img, ab_menu_img, asset_winrect)
        require(menu_diff > 0.3, f"Right-click inside Asset Browser did not visibly open context menu ({backend}): diff={menu_diff:.2f}")
        drv.key(0x1B, hold_s=0.04)  # VK_ESCAPE dismiss context menu
        time.sleep(0.15)
        print(f"[interactive:{backend}] 7c_unity_asset_browser_authoring_and_panel=PASS (contextMenuDiff={menu_diff:.2f})")

        # 7c2. RENDER-02 D3: embedded CEF mode switching assets.html <-> anim-graph.html (View menu real SendInput,
        #      EditorWeb return-button real SendInput click, editor.panel.mode CommandBus RPC, zero external browser).
        def wait_cef_state(mode_key: str, page_suffix: str, require_tree: bool, require_asset_dom: bool,
                           timeout_s: float = 10.0) -> tuple[dict, dict, dict]:
            dl = time.monotonic() + timeout_s
            last_cpp, last_sh, last_page = {}, {}, {}
            expected_url = f"http://localhost:{port}{page_suffix}"
            while time.monotonic() < dl:
                require(proc.poll() is None, f"Editor crashed while waiting CEF mode={mode_key} ({backend})")
                last_cpp, last_sh, last_page = query_editor_full(ws)
                if (
                    str(last_sh.get("cef_mode", "")) == mode_key
                    and str(last_sh.get("cef_url", "")) == expected_url
                    and _as_int(last_sh.get("cef_started", 0)) == 1
                    and _as_int(last_sh.get("cef_tab_visible", 0)) == 1
                    and (not require_tree or _as_int(last_sh.get("cef_tree_files", 0)) > 0)
                    and (not require_asset_dom or _as_int(last_page.get("tree_rows", 0)) > 0)
                ):
                    return last_cpp, last_sh, last_page
                time.sleep(0.12)
            raise RuntimeError(
                f"CEF mode={mode_key} url={expected_url} not reached ({backend}): shell={last_sh} page={last_page}"
            )

        def evaluate_panel_js(expression: str, timeout_s: float = 6.0) -> str:
            res = ws.command("ui-action", {"expression": expression}, timeout=timeout_s)
            require(bool(res.get("ok")), f"page-eval failed ({backend}): {res}")
            return str(res.get("value", {}).get("result", ""))

        def cef_panel_dom_summary() -> dict:
            expr = (
                "(function(){var b=document.getElementById('anim-back-assets');"
                "var svg=document.getElementById('anim-svg');"
                "return JSON.stringify({title:document.title,"
                "back:b?b.textContent.trim():'',svg:!!svg,"
                "nodes:svg?svg.querySelectorAll('.node').length:0,"
                "status:(document.getElementById('anim-status')||{}).textContent||''});})()"
            )
            raw = evaluate_panel_js(expr)
            try:
                return json.loads(raw)
            except Exception as exc:
                raise RuntimeError(f"anim-graph DOM summary not JSON ({backend}): {raw!r} ({exc})")

        def anim_back_button_page_rect() -> dict:
            expr = (
                "(function(){var b=document.getElementById('anim-back-assets');"
                "if(!b)return '';var r=b.getBoundingClientRect();"
                "return JSON.stringify({x:r.left+r.width*0.5,y:r.top+r.height*0.5,"
                "w:r.width,h:r.height,iw:window.innerWidth,ih:window.innerHeight});})()"
            )
            raw = evaluate_panel_js(expr)
            try:
                return json.loads(raw)
            except Exception as exc:
                raise RuntimeError(f"anim-back-assets rect not JSON ({backend}): {raw!r} ({exc})")

        def cmdbus_panel_mode(args_obj: dict | None = None) -> dict:
            require(bool(pipe_name), f"CommandBus pipe unavailable for editor.panel.mode ({backend})")
            return cascaded.rpc_call(pipe_name, "editor.panel.mode", args_obj or {}, 5000)

        if pipe_name is None:
            pipe_name = wait_for_command_pipe(bg_inst_dir, proc.pid, timeout_s=20.0)
        browser_pids_before = snapshot_external_browser_pids()
        cpp_cef0, sh_cef0, page_cef0 = wait_cef_state("assets", "/assets.html", True, True, timeout_s=12.0)
        require(
            _as_int(page_cef0.get("tree_rows", 0)) > 0 and str(page_cef0.get("asset_count", "")).strip() != "",
            f"Asset Browser DOM regression before CEF switch ({backend}): page={page_cef0}",
        )
        cef_assets_img = capture_editor_screenshot(ws, shots_dir / "14_cef_assets_before.png")
        # 1) Real SendInput: View menu -> 内置只读动画拓扑图 (must navigate the single CEF panel in place).
        click_ui_rect("menu_view_rect")
        view_item = None
        dl_vm = time.monotonic() + 3.0
        while time.monotonic() < dl_vm:
            _, sh_vm = query_editor(ws)
            view_item = parse_rect(str(sh_vm.get("menu_view_anim_graph_rect", "-")))
            if view_item is not None:
                break
            time.sleep(0.08)
        require(view_item is not None, f"View menu missing menu_view_anim_graph_rect ({backend})")
        require(drv.ensure_ready("click_view_anim_graph", timeout_s=2.0), f"Lost foreground before View->anim graph ({backend})")
        drv.click_client(view_item[0] + view_item[2] * 0.5, view_item[1] + view_item[3] * 0.5, "left", hold_s=0.05)
        cpp_anim, sh_anim, page_anim = wait_cef_state("anim-graph", "/anim-graph.html", False, False, timeout_s=10.0)
        require(
            _as_int(sh_anim.get("cef_tree_files", 0)) <= 0,
            f"AnimGraph mode must reset asset-tree oracle state ({backend}): {sh_anim}",
        )
        require(
            _as_int(page_anim.get("tree_rows", 0)) == 0 and str(page_anim.get("asset_count", "")).strip() == "",
            f"AnimGraph mode must not report stale Asset Browser DOM rows ({backend}): page={page_anim}",
        )
        # Wait for the generated EditorWeb anim-graph page; its dist must include the return button.
        dom = {}
        dl_dom = time.monotonic() + 8.0
        while time.monotonic() < dl_dom:
            dom = cef_panel_dom_summary()
            if "返回资产浏览器" in str(dom.get("back", "")) and bool(dom.get("svg")):
                break
            time.sleep(0.15)
        require(
            "动画拓扑" in str(dom.get("title", "")) and "返回资产浏览器" in str(dom.get("back", "")) and bool(dom.get("svg")),
            f"EditorWeb anim-graph.html DOM missing title/return button/svg ({backend}): {dom}",
        )
        time.sleep(0.2)
        cef_anim_img = capture_editor_screenshot(ws, shots_dir / "15_cef_anim_graph.png")
        cef_rect = parse_rect(str(sh_anim.get("cef_panel_rect", "-")))
        require(cef_rect is not None and cef_rect[2] > 80 and cef_rect[3] > 80,
                f"Missing cef_panel_rect for CEF panel ({backend}): {sh_anim.get('cef_panel_rect')}")
        anim_stats = analyze_crop(*cef_anim_img, cef_rect)
        require(anim_stats["white_ratio"] < 0.85 and anim_stats["black_ratio"] < 0.95,
                f"Embedded anim-graph panel looks blank ({backend}): {anim_stats}")
        cef_switch_diff = crop_mean_abs_diff(cef_assets_img, cef_anim_img, cef_rect)
        require(cef_switch_diff > 5.0,
                f"Embedded anim-graph page pixels did not replace assets.html ({backend}): diff={cef_switch_diff:.2f}")

        # CommandBus query sees the same mode (single source of truth).
        rpc_query = cmdbus_panel_mode()
        require("result" in rpc_query and str(rpc_query["result"].get("mode", "")) == "anim-graph",
                f"editor.panel.mode query expected anim-graph ({backend}): {rpc_query}")

        # 2) Real SendInput click on the EditorWeb anim-graph "返回资产浏览器" button -> set-cef-mode command -> assets.
        btn = anim_back_button_page_rect()
        require(float(btn.get("w", 0)) > 20 and float(btn.get("h", 0)) > 8,
                f"anim-back-assets button rect invalid ({backend}): {btn}")
        iw = float(btn.get("iw", 0))
        ih = float(btn.get("ih", 0))
        require(iw > 10 and ih > 10, f"anim-graph viewport size invalid ({backend}): {btn}")
        click_x = cef_rect[0] + float(btn["x"]) * (cef_rect[2] / iw)
        click_y = cef_rect[1] + float(btn["y"]) * (cef_rect[3] / ih)
        require(drv.ensure_ready("click_anim_back_assets", timeout_s=2.0),
                f"Lost foreground before anim-back-assets click ({backend})")
        drv.click_client(click_x, click_y, "left", hold_s=0.06)
        cpp_back, sh_back, page_back = wait_cef_state("assets", "/assets.html", True, True, timeout_s=12.0)
        require(
            _as_int(sh_back.get("cef_tree_files", 0)) > 0 and _as_int(page_back.get("tree_rows", 0)) > 0,
            f"Asset Browser tree did not recover after EditorWeb return button ({backend}): shell={sh_back} page={page_back}",
        )
        time.sleep(0.2)
        cef_back_img = capture_editor_screenshot(ws, shots_dir / "16_cef_back_to_assets.png")
        back_stats = analyze_crop(*cef_back_img, cef_rect)
        require(back_stats["white_ratio"] < 0.85 and back_stats["black_ratio"] < 0.95,
                f"Asset Browser panel looks blank after return ({backend}): {back_stats}")
        back_diff = crop_mean_abs_diff(cef_anim_img, cef_back_img, cef_rect)
        require(back_diff > 5.0,
                f"Asset Browser page pixels did not replace anim-graph ({backend}): diff={back_diff:.2f}")

        # 3) CommandBus round-trip: query assets -> switch anim-graph -> switch assets + invalid-mode rejection.
        rpc_assets = cmdbus_panel_mode()
        require("result" in rpc_assets and str(rpc_assets["result"].get("mode", "")) == "assets",
                f"editor.panel.mode query expected assets ({backend}): {rpc_assets}")
        rpc_switch = cmdbus_panel_mode({"mode": "anim-graph"})
        require(
            "result" in rpc_switch
            and str(rpc_switch["result"].get("mode", "")) == "anim-graph"
            and bool(rpc_switch["result"].get("switched", False)),
            f"editor.panel.mode switch to anim-graph failed ({backend}): {rpc_switch}",
        )
        wait_cef_state("anim-graph", "/anim-graph.html", False, False, timeout_s=8.0)
        rpc_back = cmdbus_panel_mode({"mode": "assets"})
        require(
            "result" in rpc_back
            and str(rpc_back["result"].get("mode", "")) == "assets"
            and bool(rpc_back["result"].get("switched", False)),
            f"editor.panel.mode switch back to assets failed ({backend}): {rpc_back}",
        )
        wait_cef_state("assets", "/assets.html", True, True, timeout_s=10.0)
        rpc_bad = cmdbus_panel_mode({"mode": "bogus-mode"})
        require("error" in rpc_bad and "result" not in rpc_bad,
                f"editor.panel.mode must reject invalid mode ({backend}): {rpc_bad}")
        _, sh_final, _ = wait_cef_state("assets", "/assets.html", True, True, timeout_s=5.0)
        require(str(sh_final.get("cef_mode", "")) == "assets",
                f"CEF mode must stay assets after rejected RPC ({backend}): {sh_final}")

        # 3b) ED-12: editor.debug_draw CommandBus RPC round-trip + invalid-arg rejection.
        dd_q0 = cascaded.rpc_call(pipe_name, "editor.debug_draw", {}, 5000)
        require("result" in dd_q0 and dd_q0["result"].get("enabled") is True and dd_q0["result"].get("showGrid") is True,
                f"editor.debug_draw default query failed ({backend}): {dd_q0}")
        dd_set = cascaded.rpc_call(pipe_name, "editor.debug_draw", {"enabled": False, "showSkeletons": True}, 5000)
        require("result" in dd_set and dd_set["result"].get("enabled") is False and dd_set["result"].get("showSkeletons") is True,
                f"editor.debug_draw update failed ({backend}): {dd_set}")
        dd_bad = cascaded.rpc_call(pipe_name, "editor.debug_draw", {"enabled": "invalid-bool"}, 5000)
        require("error" in dd_bad and "result" not in dd_bad,
                f"editor.debug_draw must reject non-bool arg ({backend}): {dd_bad}")
        dd_restore = cascaded.rpc_call(pipe_name, "editor.debug_draw", {"enabled": True, "showSkeletons": False}, 5000)
        require("result" in dd_restore and dd_restore["result"].get("enabled") is True and dd_restore["result"].get("showSkeletons") is False,
                f"editor.debug_draw restore failed ({backend}): {dd_restore}")

        # 4) Zero external browser process launched by any embedded switch path.
        browser_pids_after = snapshot_external_browser_pids()
        new_browsers = sorted(browser_pids_after - browser_pids_before)
        require(not new_browsers,
                f"Embedded CEF mode switch spawned external browser process(es) ({backend}): {new_browsers}")
        print(
            f"[interactive:{backend}] 7c2_embedded_cef_mode_switch=PASS "
            f"(animTitle='{dom.get('title')}', switchDiff={cef_switch_diff:.2f}, backDiff={back_diff:.2f}, "
            f"treeFiles={sh_final.get('cef_tree_files')}, newBrowsers=0)"
        )

        # 7d. P6 Engine Stats Monitor: open via real SendInput menu click, verify live chart + click-to-freeze + screenshots
        require(drv.ensure_ready("p6_monitor", timeout_s=2.0), f"Lost foreground before P6 monitor stage ({backend})")
        _, sh_pre_mon = query_editor(ws)
        win_menu_rect = parse_rect(str(sh_pre_mon.get("menu_window_rect", "-")))
        require(win_menu_rect is not None, f"Missing menu_window_rect before P6 monitor stage ({backend})")
        drv.click_client(win_menu_rect[0] + win_menu_rect[2] * 0.5, win_menu_rect[1] + win_menu_rect[3] * 0.5, "left", hold_s=0.05)
        mon_item_rect = None
        mon_menu_deadline = time.monotonic() + 3.0
        while time.monotonic() < mon_menu_deadline:
            _, sh_menu = query_editor(ws)
            mon_item_rect = parse_rect(str(sh_menu.get("menu_window_monitor_rect", "-")))
            if mon_item_rect is not None:
                break
            time.sleep(0.08)
        require(mon_item_rect is not None, f"Window -> 性能监视器 menu item rect not visible ({backend})")
        drv.click_client(mon_item_rect[0] + mon_item_rect[2] * 0.5, mon_item_rect[1] + mon_item_rect[3] * 0.5, "left", hold_s=0.05)

        mon_chart_rect = None
        sh_mon = {}
        mon_open_deadline = time.monotonic() + 5.0
        while time.monotonic() < mon_open_deadline:
            _, sh_mon = query_editor(ws)
            mon_chart_rect = parse_rect(str(sh_mon.get("monitor_chart_rect", "-")))
            if int(sh_mon.get("monitor_open", 0)) == 1 and int(sh_mon.get("monitor_samples", 0)) >= 5 and mon_chart_rect is not None:
                break
            time.sleep(0.10)
        require(
            int(sh_mon.get("monitor_open", 0)) == 1 and int(sh_mon.get("monitor_samples", 0)) >= 5 and mon_chart_rect is not None,
            f"P6 Engine Stats Monitor did not open/sample cleanly ({backend}): shell={sh_mon}",
        )
        require(
            str(sh_mon.get("monitor_gpu_status", "")) == "disabled",
            f"P6 monitor in clean default env must report gpuMemoryStatus=='disabled' ({backend}): shell={sh_mon}",
        )
        require(mon_chart_rect[2] >= 200 and mon_chart_rect[3] >= 100,
                f"P6 monitor chart rect too small ({backend}): {mon_chart_rect}")
        time.sleep(0.25)
        mon_live_img = capture_editor_screenshot(ws, shots_dir / "12_engine_stats_monitor_live.png")
        chart_stats = analyze_crop(*mon_live_img, mon_chart_rect)
        require(chart_stats["white_ratio"] < 0.85, f"P6 monitor chart looks blank/white ({backend}): {chart_stats}")

        # Real SendInput click inside the stacked bar chart -> must freeze/pause on clicked frame!
        drv.click_client(mon_chart_rect[0] + mon_chart_rect[2] * 0.35, mon_chart_rect[1] + mon_chart_rect[3] * 0.55, "left", hold_s=0.05)
        paused_ok = False
        pause_deadline = time.monotonic() + 3.0
        sh_paused = {}
        while time.monotonic() < pause_deadline:
            _, sh_paused = query_editor(ws)
            if int(sh_paused.get("monitor_paused", 0)) == 1:
                paused_ok = True
                break
            time.sleep(0.08)
        require(paused_ok, f"Clicking P6 stacked bar chart did not freeze/pause frame ({backend}): shell={sh_paused}")
        time.sleep(0.15)
        _ = capture_editor_screenshot(ws, shots_dir / "13_engine_stats_monitor_paused.png")
        print(
            f"[interactive:{backend}] 7d_engine_stats_monitor=PASS "
            f"(samples={sh_paused.get('monitor_samples')}, selected={sh_paused.get('monitor_selected')}, "
            f"chartRect={mon_chart_rect})"
        )

        # 8. Clean close main window -> verify exit code 0, zero scene mutation, zero lingering
        ws.close()
        ws = None
        user32.PostMessageW(ctypes.c_void_p(main_hwnd), WM_CLOSE, 0, 0)
        try:
            proc.wait(timeout=20)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)
            stdout_f.flush()
            stderr_f.flush()
            out_txt = stdout_log_path.read_text(encoding="utf-8", errors="replace")[-800:]
            err_txt = stderr_log_path.read_text(encoding="utf-8", errors="replace")[-800:]
            raise RuntimeError(f"CascadedEditor ({backend}) hung on WM_CLOSE:\n{out_txt}\n{err_txt}")
        stdout_f.flush()
        stderr_f.flush()
        full_out = stdout_log_path.read_text(encoding="utf-8", errors="replace")
        full_err = stderr_log_path.read_text(encoding="utf-8", errors="replace")
        err_txt = full_err[-1000:]
        require(proc.returncode == 0, f"CascadedEditor ({backend}) non-zero exit rc={proc.returncode}:\n{err_txt}")
        require(
            "Vulkan ordinary graph failed" not in full_out
            and "[CascadedEditor] graph failed" not in full_err
            and "GraphError::Acquire" not in full_out
            and "GraphError::Acquire" not in full_err,
            f"Interactive run ({backend}) logged GPU graph acquire/execution failure:\n{full_out[-1200:]}\n{err_txt}",
        )
        require(sandbox_scene.read_bytes() == scene_before, f"Sandbox.scene was mutated during interactive run ({backend})!")
        check_zero_lingering(exe.name)
        print(f"[interactive:{backend}] 8_clean_exit_and_scene_intact=PASS (0 graph errors, shots={shots_dir})")
        return 0
    finally:
        if ws is not None:
            ws.close()
        if proc.poll() is None:
            proc.kill()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                pass
        stdout_f.close()
        stderr_f.close()
        if input_mode == "foreground":
            set_cursor_pos(*orig_cursor)
        if readings_file.exists():
            try:
                readings_file.unlink()
            except OSError:
                pass
        if temp_ed06_dir.exists():
            shutil.rmtree(temp_ed06_dir, ignore_errors=True)


def prepare_behavior_monitor_project(exe: Path, work_dir: Path) -> Path:
    proj_dir = work_dir / "P6BehaviorMonitorProj"
    assets_dir = proj_dir / "CAAssets" / "Scenes"
    res_game = proj_dir / "CAResources" / "Game"
    out_dir = proj_dir / "out"
    assets_dir.mkdir(parents=True, exist_ok=True)
    res_game.mkdir(parents=True, exist_ok=True)
    out_dir.mkdir(parents=True, exist_ok=True)

    (proj_dir / "EditorProject.json").write_text(
        json.dumps({
            "schemaVersion": 1,
            "name": "P6BehaviorMonitorProj",
            "contentRoot": "CAAssets",
            "resourcesRoot": "CAResources",
            "defaultScene": "Scenes/Main.scene",
            "gameAssembly": "out/GameScripts.dll",
            "engineVersion": "0.1.0",
        }, indent=2),
        encoding="utf-8",
    )
    (assets_dir / "Main.scene").write_text(
        json.dumps({
            "formatVersion": 5,
            "scene": {
                "name": "Main",
                "entities": [
                    {
                        "id": "11111111-2222-4333-8444-555555555555",
                        "name": "OtherEntity",
                        "transform": {"position": [0, 0, 0], "rotation": [0, 0, 0], "scale": [1, 1, 1]},
                        "components": [],
                        "meshRenderer": None,
                    },
                    {
                        "id": "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee",
                        "name": "SpinnerEntity",
                        "transform": {"position": [2, 0, 0], "rotation": [0, 0, 0], "scale": [1, 1, 1]},
                        "components": [],
                        "meshRenderer": None,
                        "scripts": [{"id": "demo.spinner", "enabled": True, "fields": {}}],
                    },
                ],
            },
        }, indent=2),
        encoding="utf-8",
    )
    (res_game / "GameProject.cs").write_text(
        """using System.Diagnostics;
using Scripting.Managed;
using Scripting.Managed.Scene;

namespace P6BehaviorMonitorProj;

[EntityScript("demo.spinner")]
public sealed class SpinnerBehavior : EntityBehavior
{
    public override void OnUpdate(GameUpdateContext update)
    {
        long target = Stopwatch.GetTimestamp() + (long)(Stopwatch.Frequency * 0.0005);
        while (Stopwatch.GetTimestamp() < target) { }
    }
}

public sealed class GameEntry : IGameScript
{
    public void OnEngineReady() { }
    public void OnStart() { }
    public void OnUpdate(GameUpdateContext update) { }
}
""",
        encoding="utf-8",
    )
    managed_dll = exe.parent / "Scripting.Managed.dll"
    require(managed_dll.is_file(), f"Missing Scripting.Managed.dll next to editor: {managed_dll}")
    csproj = proj_dir / "GameScripts.csproj"
    csproj.write_text(
        f"""<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>net8.0</TargetFramework>
    <AssemblyName>GameScripts</AssemblyName>
    <OutDir>{out_dir.as_posix()}/</OutDir>
    <AppendTargetFrameworkToOutputPath>false</AppendTargetFrameworkToOutputPath>
    <CopyLocalLockFileAssemblies>false</CopyLocalLockFileAssemblies>
    <EnableDefaultCompileItems>false</EnableDefaultCompileItems>
  </PropertyGroup>
  <ItemGroup>
    <Compile Include="CAResources/Game/*.cs" />
    <Reference Include="Scripting.Managed">
      <HintPath>{managed_dll.as_posix()}</HintPath>
      <Private>false</Private>
    </Reference>
  </ItemGroup>
</Project>
""",
        encoding="utf-8",
    )
    res = subprocess.run(
        ["dotnet", "build", str(csproj), "-c", "Release", "--nologo", "-v", "q"],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=120,
    )
    require(res.returncode == 0, f"Failed to build P6 behavior monitor fixture:\n{res.stdout}\n{res.stderr}")
    require((out_dir / "GameScripts.dll").is_file(), "P6 behavior monitor GameScripts.dll missing after build")
    return proj_dir


def run_interactive_behavior_monitor_click(
    exe: Path,
    repo_root: Path,
    beh_proj: Path,
    backend: str,
    shots_dir: Path,
    input_mode: str = "background",
) -> int:
    port = 18620 + (0 if backend == "vulkan" else 1)
    readings_file = Path(tempfile.gettempdir()) / f"cascaded-beh-mon-{backend}-{os.getpid()}.txt"
    if readings_file.exists():
        readings_file.unlink()
    bg_inst_dir = shots_dir / "_beh_cmd_instances"
    bg_inst_dir.mkdir(parents=True, exist_ok=True)
    env = clean_env()
    env["CASCADED_EDITOR_AGENT"] = "1"
    env["CASCADED_EDITOR_PORT"] = str(port)
    env["CASCADED_EDITOR_READINGS_FILE"] = str(readings_file)
    env["CASCADED_EDITOR_NO_PREFS"] = "1"
    env["CASCADED_INSTANCE_DIR"] = str(bg_inst_dir)

    orig_cursor = get_cursor_pos()
    stdout_f = open(shots_dir / "beh_monitor_stdout.log", "w", encoding="utf-8", errors="replace")
    stderr_f = open(shots_dir / "beh_monitor_stderr.log", "w", encoding="utf-8", errors="replace")
    cmd = [str(exe), "--project", str(beh_proj), "--backend", backend, "--width", "1280", "--height", "720"]
    if input_mode == "background":
        cmd.append("--background-input")
    proc = subprocess.Popen(
        cmd,
        cwd=repo_root,
        env=env,
        stdout=stdout_f,
        stderr=stderr_f,
    )
    ws: EditorWsClient | None = None
    try:
        main_hwnd = 0
        deadline = time.monotonic() + 20.0
        while time.monotonic() < deadline:
            require(proc.poll() is None, f"Behavior monitor editor ({backend}) exited prematurely rc={proc.returncode}")
            for hwnd, title in list_visible_windows_for_pid(proc.pid):
                if "CascadedEditor" in title:
                    main_hwnd = hwnd
                    break
            if main_hwnd:
                try:
                    ws = EditorWsClient(port, timeout=5.0)
                    ws.hello()
                    break
                except OSError:
                    time.sleep(0.15)
            else:
                time.sleep(0.1)
        require(main_hwnd != 0 and ws is not None, f"Behavior monitor editor ({backend}) window/WS not ready")

        ready_deadline = time.monotonic() + 15.0
        while time.monotonic() < ready_deadline:
            try:
                _, sh = query_editor(ws)
                if parse_rect(str(sh.get("toolbar_play_rect", "-"))) is not None and parse_rect(str(sh.get("menu_window_rect", "-"))) is not None:
                    break
            except Exception:
                pass
            time.sleep(0.15)

        pipe_name = wait_for_command_pipe(bg_inst_dir, proc.pid, timeout_s=20.0) if input_mode == "background" else None
        drv = InteractiveInputDriver(input_mode, main_hwnd, proc.pid, pipe_name)
        if not drv.ensure_ready("beh_initial", timeout_s=3.0):
            return EXIT_ENVIRONMENT_BLOCKED
        drv.window_state("maximize")
        time.sleep(0.25)

        # Open 性能监视器 via real SendInput Window menu click
        _, sh0 = query_editor(ws)
        win_rect = parse_rect(str(sh0.get("menu_window_rect", "-")))
        require(win_rect is not None, f"Missing menu_window_rect in behavior monitor run ({backend})")
        drv.click_client(win_rect[0] + win_rect[2] * 0.5, win_rect[1] + win_rect[3] * 0.5, "left", hold_s=0.05)
        mon_item = None
        dl = time.monotonic() + 3.0
        while time.monotonic() < dl:
            _, shm = query_editor(ws)
            mon_item = parse_rect(str(shm.get("menu_window_monitor_rect", "-")))
            if mon_item is not None:
                break
            time.sleep(0.08)
        require(mon_item is not None, f"Missing Window->性能监视器 menu item in behavior monitor run ({backend})")
        drv.click_client(mon_item[0] + mon_item[2] * 0.5, mon_item[1] + mon_item[3] * 0.5, "left", hold_s=0.05)

        # Start Play mode via real SendInput toolbar Play click
        time.sleep(0.20)
        _, shp = query_editor(ws)
        play_rect = parse_rect(str(shp.get("toolbar_play_rect", "-")))
        require(play_rect is not None, f"Missing toolbar_play_rect in behavior monitor run ({backend})")
        drv.click_client(play_rect[0] + play_rect[2] * 0.5, play_rect[1] + play_rect[3] * 0.5, "left", hold_s=0.05)

        # Wait for live Play-mode EntityBehavior row rect to appear in 性能监视器
        beh_rect = None
        sh_live = {}
        dl_beh = time.monotonic() + 10.0
        while time.monotonic() < dl_beh:
            _, sh_live = query_editor(ws)
            beh_rect = parse_rect(str(sh_live.get("monitor_first_behavior_rect", "-")))
            if int(sh_live.get("scene_play", 0)) == 1 and int(sh_live.get("monitor_open", 0)) == 1 and beh_rect is not None and beh_rect[2] > 10 and beh_rect[3] > 6:
                break
            time.sleep(0.10)
        require(
            beh_rect is not None and beh_rect[2] > 10 and beh_rect[3] > 6,
            f"EntityBehavior attribution row did not appear in 性能监视器 ({backend}): shell={sh_live}",
        )
        require(
            str(sh_live.get("monitor_gpu_status", "")) == "disabled",
            f"Clean behavior monitor env must report gpuMemoryStatus=='disabled' ({backend}): shell={sh_live}",
        )

        # Click the real EntityBehavior row via SendInput -> must select SpinnerEntity AND focus Inspector!
        require(drv.ensure_ready("beh_row_click", timeout_s=2.0), f"Lost foreground before clicking behavior row ({backend})")
        drv.click_client(beh_rect[0] + min(beh_rect[2] * 0.35, 80.0), beh_rect[1] + beh_rect[3] * 0.5, "left", hold_s=0.05)

        target_eid = "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee"
        clicked_ok = False
        sh_after = {}
        dl_sel = time.monotonic() + 4.0
        while time.monotonic() < dl_sel:
            _, sh_after = query_editor(ws)
            if str(sh_after.get("scene_selection", "")) == target_eid and int(sh_after.get("inspector_focused", 0)) == 1:
                clicked_ok = True
                break
            time.sleep(0.08)
        require(
            clicked_ok,
            f"Clicking EntityBehavior row in 性能监视器 did not select {target_eid} & focus Inspector ({backend}): "
            f"beh_rect={beh_rect}, shell={sh_after}",
        )
        _ = capture_editor_screenshot(ws, shots_dir / "14_engine_stats_monitor_behavior_click.png")
        print(
            f"[interactive:{backend}] 7e_monitor_behavior_click_to_inspector=PASS "
            f"(selection={sh_after.get('scene_selection')}, inspector_focused={sh_after.get('inspector_focused')}, "
            f"gpu={sh_after.get('monitor_gpu_status')}, rowRect={beh_rect})"
        )

        ws.close()
        ws = None
        user32.PostMessageW(ctypes.c_void_p(main_hwnd), WM_CLOSE, 0, 0)
        proc.wait(timeout=20)
        require(proc.returncode == 0, f"Behavior monitor editor ({backend}) non-zero exit rc={proc.returncode}")
        check_zero_lingering(exe.name)
        return 0
    finally:
        if ws is not None:
            ws.close()
        if proc.poll() is None:
            proc.kill()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                pass
        stdout_f.close()
        stderr_f.close()
        if input_mode == "foreground":
            set_cursor_pos(*orig_cursor)
        if readings_file.exists():
            try:
                readings_file.unlink()
            except OSError:
                pass


def main() -> int:
    repo_root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description="Product-level acceptance harness for standalone CascadedEditor.exe.")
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
    parser.add_argument(
        "--interactive",
        action="store_true",
        help="Run real foreground SendInput + GPU ui-screenshot desktop acceptance (exit 3 if desktop locked).",
    )
    parser.add_argument(
        "--shots-root",
        default=str(repo_root / "tmp"),
        help="Directory under which interactive-shots-<backend>/ keyframe PNGs are written.",
    )
    parser.add_argument(
        "--input-mode",
        choices=["background", "foreground"],
        default="background",
        help="Interactive input channel: 'background' (default, zero focus-steal via --background-input) or 'foreground' (OS SendInput).",
    )
    parser.add_argument(
        "--simulate-blocked",
        action="store_true",
        help="Red-state self-test: simulate locked desktop to verify exit code 3 (ENVIRONMENT_BLOCKED).",
    )
    args = parser.parse_args()

    exe = Path(args.exe).resolve()
    require(exe.is_file(), f"CascadedEditor.exe not found at {exe}")

    if not args.interactive:
        return run_quiet_mode(exe, repo_root, args.backends)

    enable_dpi_awareness()
    sandbox_dll = repo_root / "out" / "samples" / "PhysicsSandbox3D" / "GameScripts.dll"
    require(sandbox_dll.is_file(), f"{sandbox_dll} missing; run 'python Samples/PhysicsSandbox3D/build.py' first.")

    shots_root = Path(args.shots_root).resolve()
    with tempfile.TemporaryDirectory(prefix="cascaded_p6_beh_mon_") as beh_tmp:
        beh_proj = prepare_behavior_monitor_project(exe, Path(beh_tmp))
        for backend in args.backends:
            shots_dir = shots_root / f"interactive-shots-{backend}"
            effective_mode = "foreground" if args.simulate_blocked else args.input_mode
            rc = run_interactive_backend(
                exe,
                repo_root,
                backend,
                shots_dir,
                simulate_blocked=args.simulate_blocked,
                input_mode=effective_mode,
            )
            if rc != 0:
                return rc
            if not args.simulate_blocked:
                rc2 = run_interactive_behavior_monitor_click(
                    exe, repo_root, beh_proj, backend, shots_dir, input_mode=effective_mode
                )
                if rc2 != 0:
                    return rc2
    print(f"PASS check_editor_launcher --interactive ({args.input_mode}): verified full editor loop on {args.backends}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
