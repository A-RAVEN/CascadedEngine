#!/usr/bin/env python3
"""GAME-01 ActionVerticalSlice3D four-stage end-to-end acceptance gate.

openspec/changes/add-third-person-action-vertical-slice task 4.2:
  Stage 1  Samples/ActionVerticalSlice3D/build.py + Tools/check_assets.py --verify-artifact-hashes.
  Stage 2  CascadedEditor.exe opens the sample in a background session (zero focus steal):
           SceneView PBR + shadow screenshot, `scene.play` drives the EntityBehavior and registers the
           AnimDebugRegistry provider, verify `anim.inspect` (JSON + Mermaid), switch the embedded CEF panel
           to anim-graph.html (zero external browser, live topology DOM), then `scene.stop`.
  Stage 3  Tools/export_standalone.py --backend all --config <cfg> --prune-assets --profile release outside
           the repo: verify unreferenced Unused* (incl. UnusedSfx.aud) pruned, full reference closure + dual
           backend libraries kept, zero editor / WebView2 / manifest leakage.
  Stage 4  Exported CascadedPlayer.exe (outside the repo, clean env) on BOTH Vulkan and D3D12:
           --headless steady-state metrics + GPU pixel oracle, then --no-activate --background-input live
           injection (move up the 20deg ramp with Shift+W, attack J, dodge interrupt K, pause Escape):
           assert state transitions, displacement, skinned + shadow pixel change, HUD/pause overlay,
           zero focus theft, Debug validation layer 0 errors and cross-backend consistency.

Exit codes: 0 = all pass, 1 = acceptance failure, 3 = ENVIRONMENT_BLOCKED (no interactive desktop for stage 2).
"""

from __future__ import annotations

import argparse
import base64
import ctypes
import json
import os
import pathlib
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
SAMPLE_REL = "Samples/ActionVerticalSlice3D"
SAMPLE_DIR = REPO_ROOT / SAMPLE_REL
EXIT_ENVIRONMENT_BLOCKED = 3

sys.path.insert(0, str(REPO_ROOT / "Tools"))
import cascaded as cascaded_cli  # noqa: E402

# Keyboard control codes (GLFW key codes routed by Player/Main.cpp `input.key`).
KEY_W = 87
KEY_S = 83
KEY_J = 74
KEY_K = 75
KEY_ESCAPE = 256
KEY_LEFT_SHIFT = 340

# Expected pruned asset set (the deliberately unreferenced Unused* test assets).
EXPECTED_PRUNED = [
    "Audio/UnusedSfx.aud",
    "Materials/UnusedProp.mat",
    "Models/.imported/UnusedProp/UnusedProp.mesh",
]

# Full runtime reference closure (kept by scene / montage / cue / material / UI / publish.alwaysInclude + shLibs).
EXPECTED_KEPT = [
    "Animations/AttackLight.montage",
    "Animations/Dodge.montage",
    "Audio/AttackSwing.aud",
    "Audio/AttackSwing.cue",
    "Audio/Dodge.aud",
    "Audio/Dodge.cue",
    "Audio/Footstep.aud",
    "Audio/Footstep.cue",
    "D3D12ShaderLibrary.shLib",
    "Materials/ArenaFloor.mat",
    "Materials/Hero.mat",
    "Materials/Pillar.mat",
    "Materials/Ramp.mat",
    "Models/.imported/ArenaFloor/ArenaFloor.mesh",
    "Models/.imported/Hero/AttackLight.anim",
    "Models/.imported/Hero/Dodge.anim",
    "Models/.imported/Hero/Hero.mesh",
    "Models/.imported/Hero/Idle.anim",
    "Models/.imported/Hero/Jump.anim",
    "Models/.imported/Hero/Run.anim",
    "Models/.imported/Hero/Skeleton.skel",
    "Models/.imported/Hero/Walk.anim",
    "Models/.imported/Pillar/Pillar.mesh",
    "Models/.imported/Ramp/Ramp.mesh",
    "Scenes/Arena.scene",
    "Textures/ArenaFloorBase.tex",
    "Textures/ArenaFloorMR.tex",
    "Textures/ArenaFloorNormal.tex",
    "Textures/HeroBase.tex",
    "Textures/HeroMR.tex",
    "Textures/HeroNormal.tex",
    "Textures/PillarBase.tex",
    "Textures/PillarMR.tex",
    "Textures/PillarNormal.tex",
    "Textures/RampBase.tex",
    "Textures/RampMR.tex",
    "Textures/RampNormal.tex",
    "UI/Hud.rcss",
    "UI/Hud.rml",
    "VulkanShaderLibrary.shLib",
]

FSM_STATES = ["Idle", "Locomotion", "Airborne", "Land"]
FSM_EDGES = {
    ("Any", "Airborne"),
    ("Idle", "Locomotion"),
    ("Locomotion", "Idle"),
    ("Airborne", "Land"),
    ("Land", "Locomotion"),
    ("Land", "Idle"),
}

VALIDATION_MARKERS = ["vuid-", "validation error", "d3d12 error", "d3d12_message_id", "device removed", "device lost"]
BROWSER_EXES = {
    "chrome.exe", "msedge.exe", "firefox.exe", "brave.exe", "opera.exe", "iexplore.exe",
    "msedgewebview2.exe", "chromium.exe", "safari.exe", "vivaldi.exe",
}

FORBIDDEN_EXPORT_SUBSTRINGS = [
    "scripting.editor", "webview2", "cef", "imgui", "assetartifacts", ".cascaded",
    ".glb", ".png", ".wav", ".pdb", "carresources",
]


def require(condition: bool, message: str) -> None:
    """Explicit acceptance check that cannot be stripped under python -O."""
    if not condition:
        raise RuntimeError(message)


def log(message: str) -> None:
    print(message, flush=True)


def clean_env() -> dict[str, str]:
    return {k: v for k, v in os.environ.items() if not k.upper().startswith("CASCADED_")}


def run(cmd: list[str], cwd: pathlib.Path, timeout: int = 900, env: dict[str, str] | None = None) -> subprocess.CompletedProcess:
    full_env = dict(os.environ if env is None else env)
    full_env.setdefault("PYTHONUTF8", "1")
    full_env.setdefault("PYTHONIOENCODING", "utf-8")
    log("  $ " + " ".join(str(c) for c in cmd))
    res = subprocess.run([str(c) for c in cmd], cwd=str(cwd), env=full_env, capture_output=True, text=True,
                         encoding="utf-8", errors="replace", timeout=timeout)
    tail = "\n".join((res.stdout + "\n" + res.stderr).splitlines()[-40:])
    if res.returncode != 0:
        raise RuntimeError(f"command failed rc={res.returncode}: {' '.join(str(c) for c in cmd)}\n{tail}")
    for line in res.stdout.splitlines()[-12:]:
        if line.strip():
            log("    " + line.strip()[:220])
    return res


# --------------------------------------------------------------------------------------
# Image helpers (stdlib-only PNG decode, pixel classification and diffs)
# --------------------------------------------------------------------------------------

def read_png_rgba(path: pathlib.Path) -> tuple[int, int, bytes]:
    raw = pathlib.Path(path).read_bytes()
    require(raw[:8] == b"\x89PNG\r\n\x1a\n", f"Not a PNG: {path}")
    pos = 8
    w = h = 0
    color_type = 6
    idat = bytearray()
    while pos < len(raw):
        length = struct.unpack_from(">I", raw, pos)[0]
        ctype = raw[pos + 4:pos + 8]
        data = raw[pos + 8:pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            w, h, bit_depth, color_type = struct.unpack_from(">IIBB", data, 0)
            require(bit_depth == 8 and color_type in (2, 6), f"Unsupported PNG mode {bit_depth}/{color_type}: {path}")
        elif ctype == b"IDAT":
            idat.extend(data)
        elif ctype == b"IEND":
            break
    bpp = 4 if color_type == 6 else 3
    stride = w * bpp
    decomp = zlib.decompress(bytes(idat))
    out = bytearray(w * h * 4)
    prev = bytearray(stride)
    off = 0
    plain_rows = True
    for y in range(h):
        ftype = decomp[off]
        off += 1
        row = bytearray(decomp[off:off + stride])
        off += stride
        if ftype == 0:
            pass
        elif ftype == 1:
            plain_rows = False
            for x in range(bpp, stride):
                row[x] = (row[x] + row[x - bpp]) & 0xFF
        elif ftype == 2:
            plain_rows = False
            for x in range(stride):
                row[x] = (row[x] + prev[x]) & 0xFF
        elif ftype == 3:
            plain_rows = False
            for x in range(stride):
                a = row[x - bpp] if x >= bpp else 0
                row[x] = (row[x] + ((a + prev[x]) >> 1)) & 0xFF
        elif ftype == 4:
            plain_rows = False
            for x in range(stride):
                a = row[x - bpp] if x >= bpp else 0
                b = prev[x]
                c = prev[x - bpp] if x >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                row[x] = (row[x] + (a if (pa <= pb and pa <= pc) else (b if pb <= pc else c))) & 0xFF
        prev = row
        d0 = y * w * 4
        if bpp == 4:
            out[d0:d0 + w * 4] = row
        else:
            for x in range(w):
                out[d0 + x * 4:d0 + x * 4 + 3] = row[x * 3:x * 3 + 3]
                out[d0 + x * 4 + 3] = 255
    _ = plain_rows
    return w, h, bytes(out)


def image_diff(a: tuple[int, int, bytes], b: tuple[int, int, bytes], step: int = 2,
               region: tuple[int, int, int, int] | None = None) -> tuple[float, float]:
    w, h, pa = a
    w2, h2, pb = b
    require((w, h) == (w2, h2), f"image size mismatch {w}x{h} vs {w2}x{h2}")
    x0, y0, x1, y1 = region or (0, 0, w, h)
    x0 = max(0, min(w, x0)); x1 = max(0, min(w, x1))
    y0 = max(0, min(h, y0)); y1 = max(0, min(h, y1))
    total = 0
    n = 0
    big = 0
    for y in range(y0, y1, step):
        base = y * w * 4
        for x in range(x0, x1, step):
            i = base + x * 4
            s = abs(pa[i] - pb[i]) + abs(pa[i + 1] - pb[i + 1]) + abs(pa[i + 2] - pb[i + 2])
            total += s
            n += 1
            if s > 60:
                big += 1
    if n == 0:
        return 0.0, 0.0
    return round(total / (3.0 * n), 3), round(100.0 * big / n, 2)


def _is_sky_pixel(r: int, g: int, b: int) -> bool:
    """Matches either legacy clear sky ~(84,122,173) or RENDER-03 procedural gradient sky (horizon->zenith blue)."""
    if abs(r - 84) < 14 and abs(g - 122) < 14 and abs(b - 173) < 16:
        return True
    # Procedural gradient sky (SkyZenith [0.16,0.34,0.68] -> SkyHorizon [0.58,0.73,0.90] after ACES+sRGB):
    # distinct soft sky blue-cyan where B > G >= R, moderate-to-high green (g >= 145) separating it cleanly
    # from the saturated royal-blue hero armor (g < 155, b > r + 45, b > g + 30) and grey floor/ramp.
    return b >= 175 and g >= 145 and b >= g + 8 and g >= r + 8 and (b - r) >= 22


def classify_sceneview(img: tuple[int, int, bytes], rect: tuple[int, int, int, int]) -> dict:
    """Classifies the editor SceneView region: sky/floor + hero coloures + pillar + shadow/dark + shading variety."""
    w, h, p = img
    x0, y0, rw, rh = rect
    x0 = max(0, min(w, x0)); y0 = max(0, min(h, y0))
    x1 = max(x0, min(w, x0 + rw)); y1 = max(y0, min(h, y0 + rh))
    c = {"n": 0, "sky": 0, "hero": 0, "red": 0, "dark": 0}
    colors: set[tuple[int, int, int]] = set()
    for y in range(y0, y1):
        base = y * w * 4
        for x in range(x0, x1):
            i = base + x * 4
            r, g, b = p[i], p[i + 1], p[i + 2]
            s = r + g + b
            c["n"] += 1
            if _is_sky_pixel(r, g, b):
                c["sky"] += 1
                continue
            colors.add((r >> 4, g >> 4, b >> 4))
            if (b > 140 and b > r + 40 and g < 160 and b > g + 25) or (r > 165 and g > 125 and b < 115) or \
               (b > 150 and b > r + 60 and g < 160):
                c["hero"] += 1
            elif r > 105 and g < 90 and b < 95 and r > g + 30:
                c["red"] += 1
            if s < 270:
                c["dark"] += 1
    c["colors"] = len(colors)
    c["non_sky_ratio"] = round((c["n"] - c["sky"]) / max(1, c["n"]), 3)
    return c


def classify_game(img: tuple[int, int, bytes]) -> dict:
    """Classifies a full Game-view frame (1280x720): hero PBR colours, pillar, shadow/dark, sky, HUD text."""
    w, h, p = img
    c = {"n": 0, "sky": 0, "hero_blue": 0, "hero_yellow": 0, "red": 0, "dark": 0, "hud_bright": 0}
    for y in range(0, h, 2):
        base = y * w * 4
        for x in range(0, w, 2):
            i = base + x * 4
            r, g, b = p[i], p[i + 1], p[i + 2]
            s = r + g + b
            c["n"] += 1
            if _is_sky_pixel(r, g, b):
                c["sky"] += 1
            elif b > 140 and b > r + 45 and g < 155 and b > g + 30:
                c["hero_blue"] += 1
            elif r > 165 and g > 125 and b < 115:
                c["hero_yellow"] += 1
            elif r > 105 and g < 90 and b < 95 and r > g + 30:
                c["red"] += 1
            elif s < 210:
                c["dark"] += 1
            if s > 600:
                c["hud_bright"] += 1
    c["dark_ratio"] = round(c["dark"] / max(1, c["n"]), 3)
    c["sky_ratio"] = round(c["sky"] / max(1, c["n"]), 3)
    return c


def shell_int(shell: dict, key: str, default: int = 0) -> int:
    """Editor shell telemetry fields may be ints or '-'/'NxN' placeholders."""
    raw = shell.get(key, default)
    if isinstance(raw, bool):
        return int(raw)
    if isinstance(raw, (int, float)):
        return int(raw)
    try:
        return int(str(raw).strip())
    except (TypeError, ValueError):
        return default


def parse_rect(value: str) -> tuple[int, int, int, int] | None:
    if not value or value == "-":
        return None
    parts = [p.strip() for p in str(value).split(",")]
    if len(parts) != 4:
        return None
    try:
        x, y, w, h = (int(round(float(v))) for v in parts)
    except ValueError:
        return None
    return x, y, w, h


def assert_no_validation_errors(text: str, backend: str, label: str) -> None:
    low = text.lower()
    hits = [m for m in VALIDATION_MARKERS if m in low]
    require(not hits, f"[{backend}:{label}] validation/error markers detected {hits}:\n{tail_text(text)}")


def tail_text(text: str, lines: int = 30) -> str:
    return "\n".join(text.splitlines()[-lines:])


# --------------------------------------------------------------------------------------
# Telemetry parsing (ACTION_SLICE_TELEMETRY JSON lines, tolerating engine ANSI prefixes)
# --------------------------------------------------------------------------------------

def parse_telemetry(text: str) -> list[dict]:
    recs: list[dict] = []
    for m in re.finditer(r"ACTION_SLICE_TELEMETRY (\{)", text):
        s = m.start(1)
        depth = 0
        in_str = False
        esc = False
        for i in range(s, len(text)):
            ch = text[i]
            if in_str:
                if esc:
                    esc = False
                elif ch == "\\":
                    esc = True
                elif ch == '"':
                    in_str = False
                continue
            if ch == '"':
                in_str = True
            elif ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    try:
                        recs.append(json.loads(text[s:i + 1]))
                    except Exception:
                        pass
                    break
    return recs


# --------------------------------------------------------------------------------------
# Windows desktop / process helpers
# --------------------------------------------------------------------------------------

def _user32():
    return ctypes.windll.user32


def get_foreground_pid() -> int:
    if os.name != "nt":
        return 0
    user32 = _user32()
    fg = user32.GetForegroundWindow()
    if not fg:
        return 0
    pid = ctypes.c_ulong(0)
    user32.GetWindowThreadProcessId(ctypes.c_void_p(fg), ctypes.byref(pid))
    return int(pid.value)


def desktop_available() -> bool:
    """True when an interactive desktop session (input desktop + visible foreground window) exists."""
    if os.name != "nt":
        return False
    try:
        user32 = _user32()
        if not user32.GetDesktopWindow():
            return False
        hdesk = user32.OpenInputDesktop(0, False, 0x0100)
        if not hdesk:
            return False
        user32.CloseDesktop(hdesk)
        return bool(user32.GetForegroundWindow())
    except Exception:
        return False


def snapshot_browser_pids() -> set[int]:
    """PIDs of external web browsers currently running (to prove the CEF panel never spawns one)."""
    if os.name != "nt":
        return set()
    try:
        res = subprocess.run(["tasklist", "/FO", "CSV", "/NH"], capture_output=True, text=True,
                             encoding="utf-8", errors="replace", timeout=20)
    except Exception:
        return set()
    pids: set[int] = set()
    for line in res.stdout.splitlines():
        parts = [p.strip().strip('"') for p in line.split(",")]
        if len(parts) >= 2 and parts[0].lower() in BROWSER_EXES:
            try:
                pids.add(int(parts[1]))
            except ValueError:
                pass
    return pids


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


class WsClient:
    """Minimal RFC6455 client for the editor /ws control channel."""

    def __init__(self, port: int, timeout: float = 10.0):
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=timeout)
        self.sock.settimeout(timeout)
        self.buf = bytearray()
        self.next_id = 100
        key = base64.b64encode(os.urandom(16)).decode()
        req = (f"GET /ws HTTP/1.1\r\nHost: localhost:{port}\r\nUpgrade: websocket\r\n"
               f"Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n")
        self.sock.sendall(req.encode())
        header = b""
        while b"\r\n\r\n" not in header:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise RuntimeError("ws closed during handshake")
            header += chunk
        head, rest = header.split(b"\r\n\r\n", 1)
        require(b" 101 " in head.split(b"\r\n", 1)[0], f"ws upgrade rejected: {head[:120]!r}")
        self.buf.extend(rest)

    def close(self) -> None:
        try:
            self.sock.close()
        except Exception:
            pass

    def _exact(self, n: int) -> bytes:
        while len(self.buf) < n:
            chunk = self.sock.recv(max(4096, n - len(self.buf)))
            if not chunk:
                raise RuntimeError("ws eof")
            self.buf.extend(chunk)
        out = bytes(self.buf[:n])
        del self.buf[:n]
        return out

    def send(self, text: str) -> None:
        payload = text.encode("utf-8")
        mask = os.urandom(4)
        head = bytearray([0x81])
        if len(payload) < 126:
            head.append(0x80 | len(payload))
        elif len(payload) < 65536:
            head.append(0x80 | 126)
            head.extend(struct.pack("!H", len(payload)))
        else:
            head.append(0x80 | 127)
            head.extend(struct.pack("!Q", len(payload)))
        head.extend(mask)
        masked = bytes(b ^ mask[i & 3] for i, b in enumerate(payload))
        self.sock.sendall(bytes(head) + masked)

    def recv(self) -> str:
        while True:
            b0, b1 = self._exact(2)
            op = b0 & 0x0F
            ln = b1 & 0x7F
            if ln == 126:
                ln = struct.unpack("!H", self._exact(2))[0]
            elif ln == 127:
                ln = struct.unpack("!Q", self._exact(8))[0]
            data = self._exact(ln)
            if op == 8:
                raise RuntimeError("ws closed")
            if op == 9:
                self.sock.sendall(bytes([0x8A, 0x80, 0, 0, 0, 0]))
                continue
            if op == 1:
                return data.decode("utf-8", "replace")

    def hello(self) -> dict:
        self.send(json.dumps({"type": "hello", "protocolVersion": 1}))
        while True:
            msg = json.loads(self.recv())
            if msg.get("type") == "welcome":
                return msg

    def command(self, name: str, args: dict, timeout: float = 15.0) -> dict:
        self.next_id += 1
        rid = self.next_id
        self.send(json.dumps({"type": "command", "requestId": rid, "command": name, "args": args}))
        deadline = time.monotonic() + timeout
        old_timeout = self.sock.gettimeout()
        self.sock.settimeout(max(0.5, timeout))
        try:
            while time.monotonic() < deadline:
                msg = json.loads(self.recv())
                if msg.get("type") == "result" and msg.get("requestId") == rid:
                    return msg
        finally:
            try:
                self.sock.settimeout(old_timeout)
            except Exception:
                pass
        raise RuntimeError(f"ws command timeout: {name}")


def wait_for_pipe(inst_dir: pathlib.Path, pid: int, timeout_s: float = 30.0, proc: subprocess.Popen | None = None) -> str:
    deadline = time.monotonic() + timeout_s
    last_err = ""
    while time.monotonic() < deadline:
        if proc is not None and proc.poll() is not None:
            raise RuntimeError(f"process exited early rc={proc.returncode} while waiting for CommandBus pipe")
        for inst_file in inst_dir.glob("inst-*.json"):
            try:
                meta = json.loads(inst_file.read_text(encoding="utf-8"))
                if int(meta.get("pid", 0)) == pid and meta.get("pipeName"):
                    return str(meta["pipeName"])
            except Exception as exc:  # noqa: BLE001
                last_err = str(exc)
        time.sleep(0.05)
    raise RuntimeError(f"CommandBus pipe for pid {pid} did not appear in {inst_dir} ({last_err})")


def rpc(pipe: str, method: str, params: dict | None = None, timeout_ms: int = 10000) -> object:
    resp = cascaded_cli.rpc_call(pipe, method, params or {}, timeout_ms)
    require(isinstance(resp, dict) and "error" not in resp, f"RPC {method} failed: {resp}")
    return resp.get("result")


# --------------------------------------------------------------------------------------
# Stage 1: deterministic build + asset hash verification
# --------------------------------------------------------------------------------------

def stage1_build(args, build_dir: pathlib.Path) -> dict:
    log(f"[GAME-01] Stage 1/4: deterministic sample build + asset hashes (config={args.config}, build_dir={build_dir})")
    require((build_dir / "bin" / "CascadedEditor.exe").is_file(), f"Missing engine editor binary under {build_dir}/bin")
    require((build_dir / "bin" / "CascadedPlayer.exe").is_file(), f"Missing engine player binary under {build_dir}/bin")
    if args.skip_build:
        log("  (skip-build) reusing existing CAAssets / out/samples/ActionVerticalSlice3D")
    else:
        run([sys.executable, "-B", str(SAMPLE_DIR / "build.py"), "--build-dir", str(build_dir)], cwd=REPO_ROOT, timeout=1200)
    assets = run([sys.executable, "-B", "Tools/check_assets.py", "--project", SAMPLE_REL, "--verify-artifact-hashes"],
                 cwd=REPO_ROOT, timeout=300)
    out = assets.stdout + "\n" + assets.stderr
    m = re.search(r"artifact_entries['\"]?\s*[:=]\s*(\d+).*?verified_artifacts['\"]?\s*[:=]\s*(\d+)", out)
    entries = int(m.group(1)) if m else 0
    verified = int(m.group(2)) if m else 0
    require(entries > 0 and entries == verified, f"check_assets --verify-artifact-hashes mismatch: {tail_text(out)}")
    require((SAMPLE_DIR / "CAAssets" / "Scenes" / "Arena.scene").is_file(), "Arena.scene missing after build")
    require((REPO_ROOT / "out" / "samples" / "ActionVerticalSlice3D" / "GameScripts.dll").is_file(),
            "out/samples/ActionVerticalSlice3D/GameScripts.dll missing after build")
    log(f"[GAME-01] 1/5 Stage 1 PASS: build + check_assets (artifact_entries={entries}, verified={verified})")
    return {"artifactEntries": entries, "verifiedArtifacts": verified}


# --------------------------------------------------------------------------------------
# Stage 2: editor session (background, zero focus steal)
# --------------------------------------------------------------------------------------

CEF_ANIM_DOM_EXPR = (
    "(function(){"
    "var svg=document.getElementById('anim-svg');"
    "var nodes=svg?Array.prototype.slice.call(svg.querySelectorAll('g.node')).map(function(g){"
    "var t=g.querySelector('text.label');return t?t.textContent:'';}):[];"
    "var back=document.getElementById('anim-back-assets');"
    "return JSON.stringify({title:document.title,url:location.href,"
    "back:back?back.textContent.trim():'',"
    "status:(document.getElementById('anim-status')||{}).textContent||'',"
    "svg:!!svg,nodes:nodes});})()"
)
CEF_ASSETS_DOM_EXPR = (
    "(function(){return JSON.stringify({title:document.title,url:location.href,"
    "textLen:(document.body&&document.body.innerText)?document.body.innerText.length:0});})()"
)


def stage2_editor(args, build_dir: pathlib.Path, tmp: pathlib.Path, evidence_dir: pathlib.Path | None) -> dict:
    backend = args.editor_backend
    log(f"[GAME-01] Stage 2/4: editor session ({backend}, background, zero focus steal)")
    bin_dir = build_dir / "bin"
    editor_exe = bin_dir / "CascadedEditor.exe"
    port = free_port()
    cdp_port = free_port()
    inst_dir = tmp / f"editor-inst-{backend}"
    inst_dir.mkdir(parents=True, exist_ok=True)
    log_path = tmp / f"editor-{backend}.log"
    err_path = tmp / f"editor-{backend}.err.log"
    env = clean_env()
    env.update({
        "CASCADED_EDITOR_AGENT": "1",
        "CASCADED_EDITOR_PORT": str(port),
        "CASCADED_EDITOR_NO_PREFS": "1",
        "CASCADED_INSTANCE_DIR": str(inst_dir),
        "CASCADED_CEF_CDP_PORT": str(cdp_port),
        "CASCADED_EDITOR_READINGS_FILE": str(tmp / f"editor-readings-{backend}.txt"),
    })
    out_f = log_path.open("w", encoding="utf-8", errors="replace")
    err_f = err_path.open("w", encoding="utf-8", errors="replace")
    proc = subprocess.Popen(
        [str(editor_exe), "--project", SAMPLE_REL, "--backend", backend,
         "--width", "1280", "--height", "720", "--background-input"],
        cwd=str(REPO_ROOT), env=env, stdout=out_f, stderr=err_f,
    )
    ws = None
    result: dict = {"backend": backend}
    try:
        ws = None
        deadline = time.monotonic() + 35.0
        connect_failed = False
        while time.monotonic() < deadline:
            if proc.poll() is not None:
                connect_failed = True
                break
            try:
                ws = WsClient(port, timeout=5.0)
                ws.hello()
                break
            except OSError:
                time.sleep(0.15)
        if ws is None:
            out_f.flush(); err_f.flush()
            text = log_path.read_text(encoding="utf-8", errors="replace") + "\n" + err_path.read_text(encoding="utf-8", errors="replace")
            blocked = connect_failed and not desktop_available()
            if blocked:
                log("[GAME-01] ENVIRONMENT_BLOCKED: no interactive desktop session available for the editor stage")
                result["environmentBlocked"] = True
                return result
            raise RuntimeError(f"editor WS did not come up (rc={proc.poll()}):\n{tail_text(text, 40)}")

        def ui_query() -> dict:
            r = ws.command("ui-query", {})
            require(bool(r.get("ok")), f"ui-query failed: {r}")
            v = r.get("value", {})
            return {"cpp": v.get("cpp", {}), "shell": v.get("shell", {}), "page": v.get("page", {})}

        def wait_shell(pred, timeout_s: float, desc: str) -> dict:
            last = {}
            dl = time.monotonic() + timeout_s
            while time.monotonic() < dl:
                require(proc.poll() is None, f"editor exited rc={proc.returncode} while waiting for {desc}")
                r = ui_query()
                last = r["shell"]
                if pred(last, r["page"]):
                    return r
                time.sleep(0.1)
            if not desktop_available():
                raise RuntimeError(f"ENVIRONMENT_BLOCKED waiting for {desc}: {last}")
            raise RuntimeError(f"timed out waiting for {desc}; shell sample={ {k: last.get(k) for k in ('cef_mode','cef_url','scene_has_document','scene_entity_count','shell_scene_rt','shell_rect_sceneview')} }")

        def screenshot(name: str) -> pathlib.Path:
            r = ws.command("ui-screenshot", {"target": "window"}, 25.0)
            require(bool(r.get("ok")), f"ui-screenshot failed: {r}")
            info = r.get("value", {})
            src = pathlib.Path(str(info.get("path", "")))
            require(src.is_file(), f"ui-screenshot file missing: {src}")
            require(int(info.get("width", 0)) == 1280 and int(info.get("height", 0)) == 720, f"unexpected screenshot size: {info}")
            dst = tmp / f"editor-{backend}-{name}.png"
            shutil.copy2(src, dst)
            if evidence_dir is not None:
                evidence_dir.mkdir(parents=True, exist_ok=True)
                shutil.copy2(src, evidence_dir / f"editor-{backend}-{name}.png")
            try:
                src.unlink()
            except OSError:
                pass
            return dst

        def evaluate_js(expr: str) -> dict:
            r = ws.command("ui-action", {"expression": expr}, 8.0)
            require(bool(r.get("ok")), f"ui-action JS eval failed: {r}")
            raw = str(r.get("value", {}).get("result", ""))
            try:
                return json.loads(raw)
            except Exception as exc:  # noqa: BLE001
                raise RuntimeError(f"page JS result not JSON: {raw!r} ({exc})")

        # 2a. Wait for the sample scene to auto-open with the embedded assets panel.
        state = wait_shell(
            lambda sh, page: (str(sh.get("shell_scene_rt", "")) not in ("", "0x0")
                              and parse_rect(str(sh.get("shell_rect_sceneview", ""))) is not None
                              and shell_int(sh, "scene_has_document") == 1
                              and shell_int(sh, "scene_entity_count") == 11
                              and shell_int(sh, "cef_started") == 1
                              and shell_int(sh, "cef_tab_visible") == 1),
            30.0, "Arena.scene + CEF assets panel ready")
        shell0 = state["shell"]
        require(str(shell0.get("cef_mode", "")) == "assets", f"expected cef_mode=assets: {shell0.get('cef_mode')}")
        require(str(shell0.get("cef_url", "")).endswith("/assets.html"), f"unexpected cef_url: {shell0.get('cef_url')}")
        rect_scene = parse_rect(str(shell0.get("shell_rect_sceneview", "")))
        require(rect_scene is not None and rect_scene[2] > 200 and rect_scene[3] > 120,
                f"invalid SceneView rect: {shell0.get('shell_rect_sceneview')}")
        time.sleep(1.5)
        edit_shot = screenshot("sceneview-edit")
        img_edit = read_png_rgba(edit_shot)
        require(img_edit[0] == 1280 and img_edit[1] == 720, f"editor screenshot unexpected size {img_edit[0]}x{img_edit[1]}")
        sv = classify_sceneview(img_edit, rect_scene)
        require(sv["n"] > 5000, f"SceneView rect too small: {rect_scene}")
        require(sv["non_sky_ratio"] >= 0.30, f"SceneView is mostly empty (PBR geometry missing?): {sv}")
        require(sv["hero"] >= 1000, f"SceneView missing skinned hero preview pixels: {sv}")
        require(sv["red"] >= 300, f"SceneView missing pillar (PBR material) pixels: {sv}")
        require(sv["dark"] >= 500, f"SceneView missing shadow/dark pixels (shadow pass?): {sv}")
        require(sv["colors"] >= 24, f"SceneView lacks PBR shading variety: {sv}")
        result["sceneView"] = sv
        log(f"  SceneView PBR+shadow PASS: nonSky={sv['non_sky_ratio']} hero={sv['hero']} pillar={sv['red']} "
            f"dark/shadow={sv['dark']} colours={sv['colors']} rect={rect_scene}")

        # 2b. CommandBus RPC: editor.debug_draw SceneView wireframe pixel verification (ED-12),
        #     then scene.info -> scene.play -> anim.inspect (JSON + Mermaid).
        pipe = wait_for_pipe(inst_dir, proc.pid, 20.0, proc)
        dd_default = rpc(pipe, "editor.debug_draw")
        require(
            isinstance(dd_default, dict)
            and dd_default.get("enabled") is True
            and dd_default.get("showGrid") is True
            and dd_default.get("showLights") is True
            and int(dd_default.get("lastVertexCount", 0)) > 0,
            f"editor.debug_draw default query unexpected: {dd_default}",
        )
        dd_off = rpc(pipe, "editor.debug_draw", {"enabled": False})
        require(isinstance(dd_off, dict) and dd_off.get("enabled") is False, f"editor.debug_draw off failed: {dd_off}")
        time.sleep(0.35)
        dd_off_q = rpc(pipe, "editor.debug_draw")
        require(int(dd_off_q.get("lastVertexCount", -1)) == 0, f"editor.debug_draw off still rendered vertices: {dd_off_q}")
        shot_dd_off = screenshot("sceneview-debugdraw-off")
        img_dd_off = read_png_rgba(shot_dd_off)
        scene_box = (rect_scene[0], rect_scene[1], rect_scene[0] + rect_scene[2], rect_scene[1] + rect_scene[3])
        dd_off_diff, _ = image_diff(img_edit, img_dd_off, 2, scene_box)
        require(dd_off_diff >= 0.4, f"Disabling DebugDraw3D did not change SceneView pixels (diff={dd_off_diff:.3f})")

        dd_all = rpc(pipe, "editor.debug_draw", {
            "enabled": True, "showGrid": True, "showLights": True, "showSkeletons": True, "showColliders": True,
        })
        require(isinstance(dd_all, dict) and dd_all.get("enabled") is True and dd_all.get("showSkeletons") is True,
                f"editor.debug_draw all-on failed: {dd_all}")
        time.sleep(0.35)
        dd_all_q = rpc(pipe, "editor.debug_draw")
        require(int(dd_all_q.get("lastVertexCount", 0)) > int(dd_default.get("lastVertexCount", 0)),
                f"Enabling Skeletons+Colliders did not add debug vertices: default={dd_default} all={dd_all_q}")
        shot_dd_all = screenshot("sceneview-debugdraw-all")
        img_dd_all = read_png_rgba(shot_dd_all)
        dd_all_diff, _ = image_diff(img_dd_off, img_dd_all, 2, scene_box)
        require(dd_all_diff >= 0.6, f"Re-enabling DebugDraw3D+Skeletons+Colliders did not change SceneView pixels (diff={dd_all_diff:.3f})")
        rpc(pipe, "editor.debug_draw", {"enabled": True, "showGrid": True, "showLights": True, "showSkeletons": False, "showColliders": False})
        log(f"  editor.debug_draw SceneView PASS: defaultVerts={dd_default.get('lastVertexCount')} "
            f"allVerts={dd_all_q.get('lastVertexCount')} offDiff={dd_off_diff:.2f} allDiff={dd_all_diff:.2f}")

        info0 = rpc(pipe, "scene.info")
        require(isinstance(info0, dict) and info0.get("hasScene") is True and int(info0.get("entityCount", 0)) == 11
                and info0.get("playing") is False and str(info0.get("key", "")).endswith("Scenes/Arena.scene"),
                f"scene.info before play unexpected: {info0}")
        play = rpc(pipe, "scene.play")
        require(isinstance(play, dict) and play.get("playing") is True, f"scene.play failed: {play}")

        snap = None
        dl = time.monotonic() + 10.0
        last_inspect = None
        # Play start may settle through Any->Airborne->Land for a few frames; wait for the stable Idle pose.
        while time.monotonic() < dl:
            last_inspect = rpc(pipe, "anim.inspect", {"format": "json"})
            if (isinstance(last_inspect, dict) and isinstance(last_inspect.get("nodes"), list) and last_inspect.get("nodes")
                    and str(last_inspect.get("currentStateName", "")) == "Idle"):
                snap = last_inspect
                break
            time.sleep(0.15)
        require(snap is not None, f"anim.inspect json did not settle on Idle with a registered provider: {last_inspect}")
        require(str(snap.get("initialState", "")) == "Idle", f"unexpected initial state: {snap.get('initialState')}")
        node_names = [str(n.get("name", "")) for n in snap.get("nodes", [])]
        require(sorted(node_names) == sorted(FSM_STATES), f"anim.inspect nodes mismatch: {node_names}")
        active_nodes = [str(n.get("name", "")) for n in snap.get("nodes", []) if n.get("active")]
        require(active_nodes == ["Idle"], f"expected exactly Idle active, got {active_nodes}")
        edges = snap.get("edges", [])
        edge_pairs = set()
        for e in edges:
            f_name = "Any" if (str(e.get("kind", "")) == "any" or str(e.get("from", "")) == "*") else str(e.get("fromName", ""))
            edge_pairs.add((f_name, str(e.get("toName", ""))))
        require(FSM_EDGES.issubset(edge_pairs), f"anim.inspect edges incomplete: missing={sorted(FSM_EDGES - edge_pairs)} have={sorted(edge_pairs)}")
        require(not snap.get("warnings"), f"anim.inspect reported FSM warnings: {snap.get('warnings')}")
        result["animInspect"] = {"entityId": snap.get("entityId"), "states": node_names, "edges": len(edges),
                                 "current": snap.get("currentStateName")}

        mermaid = rpc(pipe, "anim.inspect", {"format": "mermaid"})
        require(isinstance(mermaid, str) and mermaid.startswith("stateDiagram-v2"),
                f"anim.inspect mermaid unexpected: {str(mermaid)[:160]!r}")
        for state in FSM_STATES:
            require(f'state "{state}" as {state}' in mermaid, f"mermaid missing state {state}:\n{mermaid}")
        require("[*] --> Idle" in mermaid, f"mermaid missing initial state arrow:\n{mermaid}")
        require("AnyState --> Airborne" in mermaid, f"mermaid missing any-state edge:\n{mermaid}")
        require(mermaid.count(" --> ") >= len(FSM_EDGES), f"mermaid missing transition edges:\n{mermaid}")
        result["mermaidLength"] = len(mermaid)

        # 2c. Embedded CEF panel switch assets.html -> anim-graph.html, zero external browser.
        browser_before = snapshot_browser_pids()
        mode = rpc(pipe, "editor.panel.mode", {"mode": "anim-graph"})
        require(isinstance(mode, dict) and mode.get("mode") == "anim-graph" and mode.get("cefMode") == "anim-graph"
                and mode.get("switched") is True, f"editor.panel.mode anim-graph failed: {mode}")
        expected_url = f"http://localhost:{port}/anim-graph.html"
        state2 = wait_shell(
            lambda sh, page: (str(sh.get("cef_mode", "")) == "anim-graph"
                              and str(sh.get("cef_url", "")) == expected_url
                              and shell_int(sh, "cef_started") == 1
                              and shell_int(sh, "cef_tab_visible") == 1
                              and shell_int(sh, "cef_tree_files", 0) <= 0),
            12.0, "CEF anim-graph.html")
        shell_anim = state2["shell"]
        dom = None
        dl = time.monotonic() + 12.0
        last_dom: dict = {}
        while time.monotonic() < dl:
            dom = evaluate_js(CEF_ANIM_DOM_EXPR)
            last_dom = dom
            labels = {str(n) for n in dom.get("nodes", []) if str(n)}
            if bool(dom.get("svg")) and set(FSM_STATES).issubset(labels) and "1 个实体" in str(dom.get("status", "")):
                break
            time.sleep(0.25)
        require(isinstance(dom, dict) and bool(dom.get("svg")), f"anim-graph page missing #anim-svg: {last_dom}")
        labels = {str(n) for n in dom.get("nodes", []) if str(n)}
        require(set(FSM_STATES).issubset(labels), f"anim-graph DOM missing live FSM states: labels={sorted(labels)} dom={last_dom}")
        require("1 个实体" in str(dom.get("status", "")), f"anim-graph status did not report the live provider: {dom.get('status')}")
        require("返回资产浏览器" in str(dom.get("back", "")), f"anim-graph DOM missing return button: {dom.get('back')}")
        require(str(dom.get("url", "")).startswith(expected_url), f"anim-graph page url mismatch: {dom.get('url')}")
        anim_shot = screenshot("cef-anim-graph")
        browser_after = snapshot_browser_pids()
        new_browsers = sorted(browser_after - browser_before)
        require(not new_browsers, f"CEF anim-graph switch spawned external browser process(es): {new_browsers}")
        img_anim = read_png_rgba(anim_shot)
        cef_rect = parse_rect(str(shell_anim.get("cef_panel_rect", "")))
        if cef_rect is not None and cef_rect[2] > 100 and cef_rect[3] > 100:
            panel_diff, _ = image_diff(img_edit, img_anim, 2, (cef_rect[0], cef_rect[1], cef_rect[0] + cef_rect[2], cef_rect[1] + cef_rect[3]))
            require(panel_diff >= 1.0, f"CEF panel did not visually change on anim-graph switch (diff={panel_diff})")
        else:
            panel_diff = None
        result["cef"] = {"url": dom.get("url"), "nodes": sorted(labels), "status": dom.get("status"),
                         "externalBrowsers": new_browsers, "panelDiff": panel_diff, "cefRect": cef_rect}
        log(f"  editor.panel.mode anim-graph PASS: url={dom.get('url')} nodes={sorted(labels)} status={dom.get('status')!r} "
            f"externalBrowsers=0 panelDiff={panel_diff}")

        # 2d. Switch back to assets.html, then scene.stop must unregister the AnimDebugRegistry provider.
        back = rpc(pipe, "editor.panel.mode", {"mode": "assets"})
        require(isinstance(back, dict) and back.get("cefMode") == "assets" and back.get("switched") is True,
                f"editor.panel.mode assets failed: {back}")
        wait_shell(lambda sh, page: str(sh.get("cef_mode", "")) == "assets"
                   and str(sh.get("cef_url", "")).endswith("/assets.html"),
                   10.0, "CEF assets.html restore")
        assets_dom = evaluate_js(CEF_ASSETS_DOM_EXPR)
        require(int(assets_dom.get("textLen", 0)) > 20, f"assets panel DOM empty after restore: {assets_dom}")
        stop = rpc(pipe, "scene.stop")
        require(isinstance(stop, dict) and stop.get("playing") is False, f"scene.stop failed: {stop}")
        after_stop = None
        dl = time.monotonic() + 8.0
        while time.monotonic() < dl:
            after_stop = rpc(pipe, "anim.inspect", {"format": "json"})
            if isinstance(after_stop, dict) and int(after_stop.get("count", -1)) == 0 and after_stop.get("entities") == []:
                break
            time.sleep(0.15)
        require(isinstance(after_stop, dict) and int(after_stop.get("count", -1)) == 0 and after_stop.get("entities") == [],
                f"anim.inspect provider not unregistered after scene.stop: {after_stop}")
        mermaid_after = rpc(pipe, "anim.inspect", {"format": "mermaid"})
        require(mermaid_after == "stateDiagram-v2", f"mermaid after stop should be header-only: {mermaid_after!r}")
        info1 = rpc(pipe, "scene.info")
        require(isinstance(info1, dict) and info1.get("playing") is False and int(info1.get("entityCount", 0)) == 11
                and info1.get("hasScene") is True, f"scene.info after stop unexpected: {info1}")
        require(proc.poll() is None, "editor exited during stage 2")
        result["afterStop"] = {"playing": info1.get("playing"), "entityCount": info1.get("entityCount")}
        log(f"  scene.stop PASS: provider unregistered (anim.inspect count=0), scene intact (entities={info1.get('entityCount')})")
        log(f"[GAME-01] 2/5 Stage 2 PASS: editor SceneView PBR+shadow, scene.play, anim.inspect json+mermaid, "
            f"anim-graph.html DOM, zero external browser, scene.stop")
        return result
    finally:
        if ws is not None:
            ws.close()
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=6)
            except Exception:
                proc.kill()
        out_f.close()
        err_f.close()
        if not result.get("environmentBlocked") and log_path.is_file():
            text = log_path.read_text(encoding="utf-8", errors="replace")
            fatal = [m for m in ("打开初始场景失败", "Unhandled exception", "Fatal error", "terminate called") if m in text]
            if fatal:
                raise RuntimeError(f"editor log contains fatal markers {fatal}:\n{tail_text(text, 40)}")
            if evidence_dir is not None:
                evidence_dir.mkdir(parents=True, exist_ok=True)
                shutil.copy2(log_path, evidence_dir / f"editor-{backend}.log")


# --------------------------------------------------------------------------------------
# Stage 3: pruned standalone export outside the repo
# --------------------------------------------------------------------------------------

def stage3_export(args, tmp: pathlib.Path, evidence_dir: pathlib.Path | None) -> tuple[pathlib.Path, dict]:
    log(f"[GAME-01] Stage 3/4: standalone export outside repo (config={args.config}, backend=all, prune-assets, profile=release)")
    export_dir = tmp / f"export-{args.config.lower()}"
    report_json = tmp / f"export-report-{args.config.lower()}.json"
    res = run([
        sys.executable, "-B", "Tools/export_standalone.py",
        "--project", SAMPLE_REL, "--output", str(export_dir),
        "--config", args.config, "--backend", "all",
        "--prune-assets", "--profile", "release",
        "--report-json", str(report_json),
    ], cwd=REPO_ROOT, timeout=900)
    out = res.stdout + "\n" + res.stderr
    require("EXPORT OK:" in out, f"export did not report EXPORT OK:\n{tail_text(out)}")
    require(report_json.is_file(), f"export report json missing: {report_json}")
    report = json.loads(report_json.read_text(encoding="utf-8"))
    pruned = sorted(report.get("prunedAssets", []))
    kept = set(report.get("keptAssets", []))
    require(pruned == sorted(EXPECTED_PRUNED), f"unexpected pruned asset list: got={pruned} expected={sorted(EXPECTED_PRUNED)}")
    missing_kept = [a for a in EXPECTED_KEPT if a not in kept]
    require(not missing_kept, f"reference closure dropped assets: {missing_kept}")
    require(report.get("profile") == "release", f"unexpected export profile: {report.get('profile')}")

    assets_dir = export_dir / "CAAssets"
    for rel in EXPECTED_KEPT:
        require((assets_dir / rel).is_file(), f"closure asset missing in export: {rel}")
    for rel in EXPECTED_PRUNED:
        require(not (assets_dir / rel).exists(), f"Unused asset was NOT pruned: {rel}")
    require(not list(export_dir.rglob("*Unused*")), f"Unused* files leaked into export: {[p.name for p in export_dir.rglob('*Unused*')]}")

    # Game/ assemblies: engine optional packages + game assembly + native packages; zero editor/CEF/ImGui/WebView2.
    game_dir = export_dir / "Game"
    for dll in ("GameScripts.dll", "Cascaded.Animation.dll", "Cascaded.Audio.dll", "Cascaded.Jolt.dll",
                "Cascaded.Math3D.dll", "Cascaded.Rendering.dll", "Cascaded.RuntimeUI.dll"):
        require((game_dir / dll).is_file(), f"export missing Game/{dll}")
    for dll in ("CascadedJoltNative.dll", "CascadedAudioNative.dll", "CascadedRuntimeUiNative.dll"):
        require((game_dir / dll).is_file(), f"export missing native Game/{dll}")
    require((export_dir / "Scripting.Managed.dll").is_file(), "export missing root Scripting.Managed.dll")
    require((export_dir / "CascadedPlayer.exe").is_file(), "export missing CascadedPlayer.exe")
    for dll in ("VulkanRenderBackend.dll", "D3D12RenderBackend.dll"):
        require((export_dir / dll).is_file(), f"export missing {dll}")
    for shlib in ("CAAssets/VulkanShaderLibrary.shLib", "CAAssets/D3D12ShaderLibrary.shLib",
                  "PresentationShaders/VulkanShaderLibrary.shLib", "PresentationShaders/D3D12ShaderLibrary.shLib"):
        require((export_dir / shlib).is_file(), f"export missing dual-backend library {shlib}")
    require(not list(export_dir.rglob("*Scripting.Editor*")), "Scripting.Editor.dll leaked into export")

    all_names = [p.relative_to(export_dir).as_posix() for p in export_dir.rglob("*") if p.is_file()]
    for bad in FORBIDDEN_EXPORT_SUBSTRINGS:
        hits = [n for n in all_names if bad in n.lower()]
        require(not hits, f"forbidden export artifact ({bad}) leaked: {hits[:6]}")
    for n in all_names:
        low = n.lower()
        require(not low.endswith(".exe") or low in ("cascadedplayer.exe",), f"unexpected executable in export: {n}")

    manifest = json.loads((export_dir / "PlayerManifest.json").read_text(encoding="utf-8"))
    require(manifest.get("projectName") == "ActionVerticalSlice3D", f"PlayerManifest projectName: {manifest}")
    require(manifest.get("defaultScene") == "Scenes/Arena.scene", f"PlayerManifest defaultScene: {manifest}")
    require(manifest.get("gameAssembly") == "Game/GameScripts.dll", f"PlayerManifest gameAssembly: {manifest}")
    require(manifest.get("assetRoot") == "CAAssets", f"PlayerManifest assetRoot: {manifest}")
    require(manifest.get("profile") == "release", f"PlayerManifest profile: {manifest}")
    require(manifest.get("windowTitle") == "Cascaded Action Vertical Slice", f"PlayerManifest windowTitle: {manifest}")

    src_game = REPO_ROOT / "out" / "samples" / "ActionVerticalSlice3D" / "GameScripts.dll"
    require((game_dir / "GameScripts.dll").read_bytes() == src_game.read_bytes(),
            "exported Game/GameScripts.dll differs from out/samples/ActionVerticalSlice3D/GameScripts.dll")

    summary = {
        "keptCount": report.get("keptCount"), "prunedCount": report.get("prunedCount"),
        "prunedAssets": pruned, "keptBytes": report.get("keptBytes"),
        "retainedAssemblies": report.get("retainedAssemblies"), "prunedAssemblies": report.get("prunedAssemblies"),
        "fileCount": len(all_names), "manifest": manifest,
    }
    if evidence_dir is not None:
        evidence_dir.mkdir(parents=True, exist_ok=True)
        shutil.copy2(report_json, evidence_dir / f"export-report-{args.config.lower()}.json")
    log(f"[GAME-01] 3/5 Stage 3 PASS: pruned={pruned} kept={report.get('keptCount')} files={len(all_names)} "
        f"dual-backend libs kept, zero editor/WebView2/manifest leakage")
    return export_dir, summary


# --------------------------------------------------------------------------------------
# Stage 4: exported player on Vulkan & D3D12 (headless + background input)
# --------------------------------------------------------------------------------------

def assert_telemetry_record_fields(rec: dict, backend: str, label: str) -> None:
    require(rec.get("error") == "", f"[{backend}:{label}] controller reported error: {rec.get('error')!r} frame={rec.get('frame')}")
    require(rec.get("extraSubmits") == 0, f"[{backend}:{label}] extraSubmits != 0: {rec}")
    require(rec.get("uiExtraSubmits") == 0, f"[{backend}:{label}] uiExtraSubmits != 0: {rec}")
    require(rec.get("structAllocs") == 0, f"[{backend}:{label}] structAllocs != 0: {rec}")
    require(int(rec.get("draws", 0)) == 3, f"[{backend}:{label}] expected 3 static draws, got {rec.get('draws')}")
    require(int(rec.get("skinnedDraws", 0)) == 1, f"[{backend}:{label}] expected 1 skinned draw, got {rec.get('skinnedDraws')}")
    require(rec.get("shadow") is True, f"[{backend}:{label}] shadow pass disabled: {rec}")
    require(rec.get("hud") is True, f"[{backend}:{label}] HUD overlay not rendered: {rec}")
    require(int(rec.get("uiDraws", 0)) > 0, f"[{backend}:{label}] RuntimeUI drew nothing: {rec}")


def stage4_headless(backend: str, export_dir: pathlib.Path, tmp: pathlib.Path,
                    evidence_dir: pathlib.Path | None) -> tuple[pathlib.Path, dict]:
    exe = export_dir / "CascadedPlayer.exe"
    shot = tmp / f"s4-{backend}-headless.png"
    res = subprocess.run([str(exe), "--backend", backend, "--headless", "24", "--screenshot", str(shot)],
                         cwd=str(export_dir), env=clean_env(), capture_output=True, text=True,
                         encoding="utf-8", errors="replace", timeout=180)
    text = res.stdout + "\n" + res.stderr
    require(res.returncode == 0, f"[{backend}:headless] player exited rc={res.returncode}:\n{tail_text(text)}")
    assert_no_validation_errors(text, backend, "headless")
    recs = parse_telemetry(text)
    require(len(recs) >= 20, f"[{backend}:headless] expected >=20 telemetry frames, got {len(recs)}")
    steady = [r for r in recs if int(r.get("frame", 0)) >= 2]
    require(len(steady) >= 15, f"[{backend}:headless] missing steady-state frames: {len(steady)}")
    for r in steady:
        assert_telemetry_record_fields(r, backend, "headless")
    for r in recs:
        require(r.get("active") is True, f"[{backend}:headless] controller inactive: {r}")
        require(str(r.get("state", "")) == "Idle", f"[{backend}:headless] unexpected idle state: {r.get('state')}")
        pos = r.get("pos", [0, 0, 0])
        require(abs(pos[1] - 0.85) < 0.01 and abs(pos[2] - 5.6) < 0.01, f"[{backend}:headless] hero drifted: {pos}")
    require(shot.is_file(), f"[{backend}:headless] screenshot missing: {shot}")
    img = read_png_rgba(shot)
    require(img[0] == 1280 and img[1] == 720, f"[{backend}:headless] unexpected screenshot size {img[0]}x{img[1]}")
    cls = classify_game(img)
    hero_px = cls["hero_blue"] + cls["hero_yellow"]
    require(hero_px >= 1200, f"[{backend}:headless] skinned hero PBR pixels missing: {cls}")
    require(cls["red"] >= 1000, f"[{backend}:headless] pillar PBR pixels missing: {cls}")
    require(cls["dark"] >= 1500 and cls["dark_ratio"] < 0.40, f"[{backend}:headless] shadow/dark pixels out of range: {cls}")
    require(0.08 <= cls["sky_ratio"] <= 0.60, f"[{backend}:headless] sky coverage out of range: {cls}")
    require(cls["hud_bright"] >= 30, f"[{backend}:headless] HUD text pixels missing: {cls}")
    summary = {"frames": len(recs), "draws": steady[0]["draws"], "skinnedDraws": steady[0]["skinnedDraws"],
               "shadow": steady[0]["shadow"], "hud": steady[0]["hud"], "uiDraws": steady[0]["uiDraws"],
               "classify": cls, "shot": shot}
    if evidence_dir is not None:
        evidence_dir.mkdir(parents=True, exist_ok=True)
        shutil.copy2(shot, evidence_dir / f"player-{backend}-headless.png")
    log(f"  [{backend}] headless PASS: frames={len(recs)} steady draws=3 skinned=1 shadow=1 hud=1 uiDraws={steady[0]['uiDraws']} "
        f"heroPx={hero_px} pillarPx={cls['red']} darkPx={cls['dark']} hudText={cls['hud_bright']} extraSubmits=0 structAllocs=0")
    return shot, summary


def stage4_background(backend: str, export_dir: pathlib.Path, tmp: pathlib.Path,
                      evidence_dir: pathlib.Path | None) -> dict:
    exe = export_dir / "CascadedPlayer.exe"
    inst_dir = tmp / f"s4-{backend}-inst"
    if inst_dir.exists():
        shutil.rmtree(inst_dir, ignore_errors=True)
    inst_dir.mkdir(parents=True, exist_ok=True)
    env = clean_env()
    env["CASCADED_INSTANCE_DIR"] = str(inst_dir)
    out_log = tmp / f"s4-{backend}-bg.out.log"
    err_log = tmp / f"s4-{backend}-bg.err.log"
    out_f = out_log.open("w", encoding="utf-8", errors="replace")
    err_f = err_log.open("w", encoding="utf-8", errors="replace")
    proc = subprocess.Popen([str(exe), "--backend", backend, "--background-input"],
                            cwd=str(export_dir), env=env, stdout=out_f, stderr=err_f)
    shots: dict[str, pathlib.Path] = {}
    focus = {"checks": 0, "stolen": 0}
    try:
        pipe = wait_for_pipe(inst_dir, proc.pid, 30.0, proc)

        def tele() -> list[dict]:
            out_f.flush()
            err_f.flush()
            return parse_telemetry(out_log.read_text(encoding="utf-8", errors="replace"))

        def wait_rec(pred, timeout_s: float, desc: str) -> dict:
            last: dict = {}
            dl = time.monotonic() + timeout_s
            while time.monotonic() < dl:
                require(proc.poll() is None, f"[{backend}:bg] player exited rc={proc.returncode} while waiting for {desc}\n"
                                             f"{tail_text(err_log.read_text(encoding='utf-8', errors='replace'))}")
                recs = tele()
                if recs:
                    last = recs[-1]
                    if pred(recs):
                        return last
                time.sleep(0.012)
            raise RuntimeError(f"[{backend}:bg] timed out waiting for {desc}; last={last}")

        def check_focus(tag: str) -> None:
            focus["checks"] += 1
            if get_foreground_pid() == proc.pid:
                focus["stolen"] += 1
                log(f"  [{backend}] WARNING: player foreground focus at {tag}")

        def key(code: int, action: str) -> None:
            rpc(pipe, "input.key", {"key": code, "action": action}, 5000)

        def tap(code: int, hold: float = 0.04) -> None:
            key(code, "down")
            time.sleep(hold)
            key(code, "up")

        def screenshot(name: str) -> pathlib.Path:
            path = tmp / f"s4-{backend}-{name}.png"
            if path.exists():
                path.unlink()
            rpc(pipe, "player.screenshot", {"path": path.as_posix()}, 15000)
            dl = time.monotonic() + 10.0
            while not path.is_file() and time.monotonic() < dl:
                time.sleep(0.02)
            require(path.is_file() and path.stat().st_size > 10000, f"[{backend}:bg] screenshot {name} failed: {path}")
            shots[name] = path
            return path

        wait_rec(lambda rs: len(rs) >= 3, 15.0, "steady idle telemetry")
        check_focus("startup")
        idle_recs = tele()
        idle_ui_draws = int(idle_recs[1]["uiDraws"])
        require(idle_ui_draws > 0, f"[{backend}:bg] HUD idle uiDraws=0")
        screenshot("idle")
        check_focus("idle-shot")

        # ---- Move: hold Shift+W for at least 0.34s so the hero genuinely climbs onto the 20deg ramp
        #      (y well above the spawn floor plane), wait for a ramp-telemetry frame with foot IK active,
        #      then release; the hard cap (0.80s) keeps the hero far below the ramp top.
        key(KEY_W, "down")
        key(KEY_LEFT_SHIFT, "down")
        t_start = time.monotonic()
        while time.monotonic() < t_start + 0.34:
            time.sleep(0.01)
        move_rec: dict = {}
        while time.monotonic() < t_start + 0.80:
            require(proc.poll() is None, f"[{backend}:bg] player exited rc={proc.returncode} while moving on the ramp")
            recs = tele()
            if recs:
                cur = recs[-1]
                if (cur.get("state") == "Locomotion" and float(cur.get("slopeDegrees", 0.0)) >= 15.0
                        and cur.get("ik") is True and cur.get("grounded") is True
                        and float(cur.get("pos", [0, 0, 0])[1]) >= 1.02):
                    move_rec = cur
                    break
            time.sleep(0.01)
        key(KEY_W, "up")
        key(KEY_LEFT_SHIFT, "up")
        if not move_rec:
            tail_recs = tele()
            raise RuntimeError(f"[{backend}:bg] timed out waiting for running on the 20deg ramp with foot IK; "
                               f"last={tail_recs[-1] if tail_recs else 'none'}")
        require(float(move_rec.get("slopeDegrees", 0.0)) >= 15.0, f"[{backend}:bg] slope not detected: {move_rec}")
        screenshot("move")
        check_focus("move-shot")
        wait_rec(lambda rs: rs[-1].get("state") == "Idle" or not rs[-1].get("dodging"), 0.8, "post-move settle")

        # ---- Attack #1 (J): montage drives HitboxActive Begin; screenshot while the hitbox is active and let
        #      the clip finish naturally (natural HitboxActive.End keeps Begin/End balanced).
        tap(KEY_J)
        atk_rec = wait_rec(
            lambda rs: rs[-1].get("montage") == "AttackLight" and int(rs[-1].get("hitboxes", 0)) >= 1
            and int(rs[-1].get("hitboxBegins", 0)) >= 1,
            1.5, "AttackLight HitboxActive")
        require(int(atk_rec.get("notifyStates", 0)) >= 1, f"[{backend}:bg] HitboxActive notify state not active: {atk_rec}")
        require(int(atk_rec.get("attackSfx", 0)) >= 1, f"[{backend}:bg] attack swing SFX not triggered: {atk_rec}")
        screenshot("attack")
        check_focus("attack-shot")
        natural_end = wait_rec(
            lambda rs: (rs[-1].get("montage") == "" and int(rs[-1].get("hitboxes", 0)) == 0
                        and int(rs[-1].get("hitboxBegins", 0)) == 1 and int(rs[-1].get("hitboxEnds", 0)) == 1),
            2.0, "AttackLight natural completion")
        require(natural_end.get("grounded") is True, f"[{backend}:bg] hero left the ground during attack: {natural_end}")

        # ---- Attack #2 (J) immediately interrupted by Dodge (K) while holding S (dash back down the ramp onto
        #      the floor). The K press is timed against the hitbox-active window [0.12s, 0.35s] of the montage
        #      without any screenshot round-trip in between; the interrupt must synchronously flush
        #      HitboxActive.End so activeHitboxes returns to 0 on the interrupt frame.
        tap(KEY_J)
        time.sleep(0.15)
        key(KEY_S, "down")
        time.sleep(0.02)
        tap(KEY_K)
        time.sleep(0.03)
        key(KEY_S, "up")
        intr_rec = wait_rec(lambda rs: int(rs[-1].get("interrupts", 0)) >= 1, 1.5, "dodge interrupting the attack")
        require(intr_rec.get("montage") == "Dodge", f"[{backend}:bg] interrupt montage is not Dodge: {intr_rec}")
        require(int(intr_rec.get("hitboxes", -1)) == 0, f"[{backend}:bg] activeHitboxes not 0 after interrupt: {intr_rec}")
        require(int(intr_rec.get("hitboxBegins", 0)) == 2 and int(intr_rec.get("hitboxEnds", 0)) == 2,
                f"[{backend}:bg] HitboxActive.End not flushed on interrupt: {intr_rec}")
        require(any(int(r.get("hitboxes", 0)) >= 1 and int(r.get("interrupts", 0)) == 0 for r in tele()),
                f"[{backend}:bg] no pre-interrupt frame with active hitbox found")
        screenshot("dodge")
        check_focus("dodge-shot")

        dodge_done = wait_rec(
            lambda rs: (rs[-1].get("dodging") is False and rs[-1].get("montage") == ""
                        and int(rs[-1].get("dodgeEnds", 0)) >= 1 and int(rs[-1].get("dodgeBegins", 0)) >= 1
                        and int(rs[-1].get("dodgeSfx", 0)) >= 1),
            3.0, "dodge completion")
        require(dodge_done.get("grounded") is True, f"[{backend}:bg] hero not grounded after dodge: {dodge_done}")
        pos_after_dodge = dodge_done.get("pos", [0, 0, 0])
        require(abs(pos_after_dodge[1] - 0.85) < 0.30 and 4.0 < pos_after_dodge[2] < 11.5,
                f"[{backend}:bg] dodge did not land safely on the arena floor: pos={pos_after_dodge}")

        # ---- Pause (Escape): telemetry frozen, HUD switches to pause overlay (extra ui draws), then resume.
        tap(KEY_ESCAPE)
        paused_rec = wait_rec(lambda rs: rs[-1].get("paused") is True and int(rs[-1].get("pauseToggles", 0)) >= 1,
                              1.5, "pause toggle")
        time.sleep(0.15)
        screenshot("pause")
        check_focus("pause-shot")
        rec_p1 = tele()[-1]
        require(rec_p1.get("paused") is True, f"[{backend}:bg] not paused at pause screenshot: {rec_p1}")
        require(int(rec_p1.get("uiDraws", 0)) > idle_ui_draws,
                f"[{backend}:bg] pause overlay did not add RuntimeUI draws: pause={rec_p1.get('uiDraws')} idle={idle_ui_draws}")
        time.sleep(0.30)
        rec_p2 = tele()[-1]
        require(rec_p2.get("paused") is True and int(rec_p2.get("frame", 0)) > int(rec_p1.get("frame", 0)),
                f"[{backend}:bg] frames did not advance while paused: {rec_p1.get('frame')} -> {rec_p2.get('frame')}")
        require(all(abs(rec_p2["pos"][i] - rec_p1["pos"][i]) < 1e-4 for i in range(3)),
                f"[{backend}:bg] simulation moved while paused: {rec_p1['pos']} -> {rec_p2['pos']}")
        require(int(rec_p2.get("uiDraws", 0)) == int(rec_p1.get("uiDraws", 0)),
                f"[{backend}:bg] pause overlay draws unstable: {rec_p1.get('uiDraws')} vs {rec_p2.get('uiDraws')}")
        tap(KEY_ESCAPE)
        resumed_rec = wait_rec(lambda rs: rs[-1].get("paused") is False and int(rs[-1].get("pauseToggles", 0)) >= 2,
                               1.5, "resume toggle")
        require(int(resumed_rec.get("uiDraws", 0)) == idle_ui_draws,
                f"[{backend}:bg] HUD did not return to idle draws after resume: {resumed_rec.get('uiDraws')} vs {idle_ui_draws}")
        require(proc.poll() is None, f"[{backend}:bg] player exited during background input run")
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=6)
            except Exception:
                proc.kill()
        out_f.close()
        err_f.close()

    text = out_log.read_text(encoding="utf-8", errors="replace") + "\n" + err_log.read_text(encoding="utf-8", errors="replace")
    assert_no_validation_errors(text, backend, "background-input")
    fatal = [m for m in ("Unhandled exception", "HUD init failed", "init failed", "Fatal error", "terminate called", "Animation asset fallback in use") if m in text]
    require(not fatal, f"[{backend}:bg] log fatal markers {fatal}:\n{tail_text(text)}")
    recs = parse_telemetry(text)
    require(len(recs) >= 20, f"[{backend}:bg] too few telemetry frames: {len(recs)}")
    steady = [r for r in recs if int(r.get("frame", 0)) >= 2]
    for r in steady:
        assert_telemetry_record_fields(r, backend, "bg")
    require(focus["stolen"] == 0, f"[{backend}:bg] player stole OS foreground focus {focus['stolen']} time(s)")
    require(focus["checks"] >= 5, f"[{backend}:bg] focus checks too few: {focus['checks']}")

    # ---- Telemetry state-transition / animation / audio oracles over the whole run.
    any_loco = [r for r in recs if r.get("state") == "Locomotion"]
    require(any_loco, f"[{backend}:bg] never entered Locomotion state")
    ramp = [r for r in recs if r.get("state") == "Locomotion" and float(r.get("slopeDegrees", 0.0)) >= 15.0
            and r.get("ik") is True and r.get("grounded") is True]
    require(ramp, f"[{backend}:bg] no ramp-traversal frame (Locomotion + slope>=15 + IK + grounded)")
    max_slope = max(float(r.get("slopeDegrees", 0.0)) for r in ramp)
    require(18.0 <= max_slope <= 22.0, f"[{backend}:bg] expected 20deg ramp slope, got {max_slope}")
    ik_errs = [float(r.get("ikError", 0.0)) for r in recs if r.get("ik") is True]
    require(ik_errs and max(ik_errs) < 1e-3, f"[{backend}:bg] TwoBoneIK foot error too high: max={max(ik_errs) if ik_errs else None}")
    max_footsteps = max(int(r.get("footsteps", 0)) for r in recs)
    require(max_footsteps >= 1, f"[{backend}:bg] no footstep events fired while running")
    min_stamina = min(float(r.get("stamina", 100.0)) for r in recs)
    require(min_stamina < 100.0, f"[{backend}:bg] sprint did not drain stamina (min={min_stamina})")
    attack_frames = [r for r in recs if r.get("montage") == "AttackLight" and int(r.get("hitboxes", 0)) == 1]
    require(attack_frames, f"[{backend}:bg] no AttackLight frame with active hitbox")
    require(max(int(r.get("attackSfx", 0)) for r in recs) >= 1, f"[{backend}:bg] attack SFX never fired")
    require(max(int(r.get("combo", 0)) for r in recs) >= 1, f"[{backend}:bg] combo counter never incremented")
    require(any(r.get("attackStarted") is True for r in recs), f"[{backend}:bg] attackStarted never observed")
    intr_frames = [r for r in recs if int(r.get("interrupts", 0)) >= 1]
    require(intr_frames, f"[{backend}:bg] no interrupt recorded")
    # The interrupting Dodge montage runs its own Invulnerable notify (notifyStates >= 1 is legal);
    # what must hold from the interrupt frame onward is that the ATTACK hitbox is cleared (hitboxes == 0).
    require(all(int(r.get("hitboxes", -1)) == 0 for r in intr_frames),
            f"[{backend}:bg] interrupted frames still report an active attack hitbox: {intr_frames[:2]}")
    # Only one HitboxActive may ever be open: begins - ends is 0 (idle/closed) or 1 (active) on every frame,
    # and the pair must be balanced once the interrupting Dodge flushed End.
    require(all(0 <= int(r.get("hitboxBegins", 0)) - int(r.get("hitboxEnds", 0)) <= 1 for r in recs),
            f"[{backend}:bg] unbalanced HitboxActive Begin/End: begins={max(int(r.get('hitboxBegins', 0)) for r in recs)} "
            f"ends={max(int(r.get('hitboxEnds', 0)) for r in recs)}")
    require(any(int(r.get("hitboxBegins", 0)) - int(r.get("hitboxEnds", 0)) == 1 for r in recs),
            f"[{backend}:bg] HitboxActive was never open before the interrupt")
    last = recs[-1]
    require(int(last.get("hitboxBegins", 0)) >= 1 and int(last.get("hitboxEnds", 0)) == int(last.get("hitboxBegins", 0)),
            f"[{backend}:bg] final hitbox counters unbalanced: {last}")
    require(max(int(r.get("dodgeBegins", 0)) for r in recs) >= 1 and max(int(r.get("dodgeEnds", 0)) for r in recs) >= 1,
            f"[{backend}:bg] dodge montage Begin/End missing")
    require(max(int(r.get("dodgeBegins", 0)) for r in recs) == max(int(r.get("dodgeEnds", 0)) for r in recs),
            f"[{backend}:bg] dodge Begin/End unbalanced")
    require(max(int(r.get("dodgeSfx", 0)) for r in recs) >= 1, f"[{backend}:bg] dodge SFX never fired")
    require(any(r.get("dodgeStarted") is True for r in recs), f"[{backend}:bg] dodgeStarted never observed")
    require(any(r.get("lastFrom") == "Idle" and r.get("lastTo") == "Locomotion" for r in recs),
            f"[{backend}:bg] missing Idle->Locomotion transition record")
    require(any(r.get("lastFrom") == "Locomotion" and r.get("lastTo") == "Idle" for r in recs),
            f"[{backend}:bg] missing Locomotion->Idle transition record")
    require(max(int(r.get("stateTransitions", 0)) for r in recs) >= 3,
            f"[{backend}:bg] too few FSM transitions: {max(int(r.get('stateTransitions', 0)) for r in recs)}")
    start_pos = recs[0]["pos"]
    move_peak_y = max(r["pos"][1] for r in recs)
    # Keys are released as soon as the first ramp frame (Locomotion + slope>=15 + IK) is observed, so the
    # hero only needs to have genuinely climbed above the spawn floor plane (y=0.85, capsule centre).
    require(move_peak_y >= 1.02, f"[{backend}:bg] hero did not climb the ramp (max y={move_peak_y})")
    require(min(r["pos"][2] for r in recs) <= start_pos[2] - 1.0,
            f"[{backend}:bg] no forward displacement on the ramp (min z={min(r['pos'][2] for r in recs)} start={start_pos[2]})")
    require(last.get("paused") is False and int(last.get("pauseToggles", 0)) >= 2,
            f"[{backend}:bg] pause toggles not completed: {last.get('pauseToggles')}")

    # ---- Pixel oracle: idle vs move/attack/dodge (skinned pose + camera + shadow change) and pause overlay.
    img_idle = read_png_rgba(shots["idle"])
    img_move = read_png_rgba(shots["move"])
    img_attack = read_png_rgba(shots["attack"])
    img_dodge = read_png_rgba(shots["dodge"])
    img_pause = read_png_rgba(shots["pause"])
    hero_band = (480, 140, 800, 560)
    cls_idle = classify_game(img_idle)
    require(cls_idle["hero_blue"] + cls_idle["hero_yellow"] >= 1200, f"[{backend}:bg] idle shot hero pixels missing: {cls_idle}")
    require(cls_idle["dark"] >= 1500 and cls_idle["dark_ratio"] < 0.40, f"[{backend}:bg] idle shot shadow pixels missing: {cls_idle}")
    require(cls_idle["hud_bright"] >= 30, f"[{backend}:bg] idle shot HUD text missing: {cls_idle}")
    diff_move_full, _ = image_diff(img_idle, img_move, 2)
    diff_move_band, _ = image_diff(img_idle, img_move, 2, hero_band)
    diff_atk_band, _ = image_diff(img_idle, img_attack, 2, hero_band)
    diff_dodge_band, _ = image_diff(img_idle, img_dodge, 2, hero_band)
    diff_pause_full, _ = image_diff(img_idle, img_pause, 2)
    diff_pause_center, _ = image_diff(img_idle, img_pause, 2, (480, 260, 800, 460))
    diff_pause_hud, _ = image_diff(img_idle, img_pause, 1, (0, 0, 360, 130))
    cls_pause = classify_game(img_pause)
    require(diff_move_full >= 2.0 and diff_move_band >= 8.0,
            f"[{backend}:bg] move frame barely differs from idle (full={diff_move_full}, heroBand={diff_move_band})")
    require(diff_atk_band >= 10.0, f"[{backend}:bg] attack pose barely differs from idle (heroBand={diff_atk_band})")
    require(diff_dodge_band >= 10.0, f"[{backend}:bg] dodge pose barely differs from idle (heroBand={diff_dodge_band})")
    require(cls_pause["dark_ratio"] >= 0.80 and diff_pause_center >= 20.0 and diff_pause_full >= 15.0,
            f"[{backend}:bg] pause backdrop overlay missing (dark={cls_pause['dark_ratio']} center={diff_pause_center} full={diff_pause_full})")
    require(diff_pause_hud >= 8.0, f"[{backend}:bg] HUD did not update in pause state (hudDiff={diff_pause_hud})")

    if evidence_dir is not None:
        evidence_dir.mkdir(parents=True, exist_ok=True)
        for name, path in shots.items():
            shutil.copy2(path, evidence_dir / f"player-{backend}-{name}.png")
        shutil.copy2(out_log, evidence_dir / f"player-{backend}-bg.log")

    summary = {
        "frames": len(recs), "focusChecks": focus["checks"], "focusStolen": focus["stolen"],
        "idleUiDraws": idle_ui_draws, "pauseUiDraws": int(rec_p1.get("uiDraws", 0)),
        "maxSlopeDegrees": round(max_slope, 2), "maxIkError": max(ik_errs),
        "footsteps": max_footsteps, "staminaMin": round(min_stamina, 1),
        "hitboxBegins": max(int(r.get("hitboxBegins", 0)) for r in recs),
        "hitboxEnds": max(int(r.get("hitboxEnds", 0)) for r in recs),
        "interrupts": max(int(r.get("interrupts", 0)) for r in recs),
        "dodgeBegins": max(int(r.get("dodgeBegins", 0)) for r in recs),
        "dodgeEnds": max(int(r.get("dodgeEnds", 0)) for r in recs),
        "attackSfx": max(int(r.get("attackSfx", 0)) for r in recs),
        "dodgeSfx": max(int(r.get("dodgeSfx", 0)) for r in recs),
        "stateTransitions": max(int(r.get("stateTransitions", 0)) for r in recs),
        "pauseToggles": int(last.get("pauseToggles", 0)),
        "finalPos": last.get("pos"), "movePeakY": round(move_peak_y, 3),
        "pixel": {"moveFull": diff_move_full, "moveBand": diff_move_band, "attackBand": diff_atk_band,
                  "dodgeBand": diff_dodge_band, "pauseFull": diff_pause_full, "pauseCenter": diff_pause_center,
                  "pauseHud": diff_pause_hud, "pauseDarkRatio": cls_pause["dark_ratio"]},
        "shotPaths": {k: str(v) for k, v in shots.items()},
    }
    log(f"  [{backend}] background-input PASS: focus_stolen=0 checks={focus['checks']} slope={summary['maxSlopeDegrees']}deg "
        f"ikErr={summary['maxIkError']:.5f} footsteps={max_footsteps} staminaMin={summary['staminaMin']} "
        f"hitbox {summary['hitboxBegins']}/{summary['hitboxEnds']} interrupts={summary['interrupts']} "
        f"dodge {summary['dodgeBegins']}/{summary['dodgeEnds']} sfx attack={summary['attackSfx']} dodge={summary['dodgeSfx']} "
        f"pauseToggles={summary['pauseToggles']} uiDraws {idle_ui_draws}->{summary['pauseUiDraws']} "
        f"pixel moveBand={diff_move_band} attackBand={diff_atk_band} dodgeBand={diff_dodge_band} pauseCenter={diff_pause_center}")
    return summary


# --------------------------------------------------------------------------------------
# Main driver
# --------------------------------------------------------------------------------------

def main() -> int:
    parser = argparse.ArgumentParser(description="GAME-01 ActionVerticalSlice3D four-stage acceptance gate")
    parser.add_argument("--config", default="RelWithDebInfo", choices=["RelWithDebInfo", "Debug"])
    parser.add_argument("--backends", default="vulkan,d3d12", help="Comma separated stage-4 player backends (default vulkan,d3d12)")
    parser.add_argument("--editor-backend", default=None, help="Editor backend for stage 2 (default: first stage-4 backend)")
    parser.add_argument("--skip-build", action="store_true", help="Skip Samples/ActionVerticalSlice3D/build.py in stage 1")
    parser.add_argument("--evidence-dir", default=None, help="Copy key screenshots/logs/report into this directory")
    parser.add_argument("--report-json", default=None, help="Write the summary JSON report to this path")
    parser.add_argument("--keep-temp", action="store_true", help="Keep the temporary work directory and print its path")
    args = parser.parse_args()

    backends = [b.strip().lower() for b in args.backends.split(",") if b.strip()]
    require(backends and all(b in ("vulkan", "d3d12") for b in backends), f"invalid --backends: {args.backends}")
    args.editor_backend = (args.editor_backend or backends[0]).lower()
    require(args.editor_backend in ("vulkan", "d3d12"), f"invalid --editor-backend: {args.editor_backend}")

    preset = "x64-relWithDebugInfo" if args.config == "RelWithDebInfo" else "x64-debug"
    build_dir = REPO_ROOT / "out" / "build" / preset
    evidence_dir = pathlib.Path(args.evidence_dir).resolve() if args.evidence_dir else None
    tmp_root = pathlib.Path(tempfile.mkdtemp(prefix=f"cascaded-g01-avs-{args.config.lower()}-"))
    log(f"[GAME-01] ActionVerticalSlice3D acceptance (config={args.config}, backends={backends}, tmp={tmp_root})")
    report: dict = {"config": args.config, "backends": backends, "stages": {}}
    try:
        report["stages"]["stage1"] = stage1_build(args, build_dir)

        stage2 = stage2_editor(args, build_dir, tmp_root, evidence_dir)
        report["stages"]["stage2"] = stage2
        if stage2.get("environmentBlocked"):
            log("[GAME-01] ENVIRONMENT_BLOCKED: editor stage requires an interactive desktop session (exit 3)")
            return EXIT_ENVIRONMENT_BLOCKED

        export_dir, export_summary = stage3_export(args, tmp_root, evidence_dir)
        report["stages"]["stage3"] = export_summary

        headless_shots: dict[str, pathlib.Path] = {}
        headless_imgs: dict[str, tuple[int, int, bytes]] = {}
        bg_summaries: dict[str, dict] = {}
        for backend in backends:
            log(f"[GAME-01] Stage 4/4: exported player [{backend}] headless + --background-input")
            shot, hsummary = stage4_headless(backend, export_dir, tmp_root, evidence_dir)
            headless_shots[backend] = shot
            headless_imgs[backend] = read_png_rgba(shot)
            bg_summary = stage4_background(backend, export_dir, tmp_root, evidence_dir)
            bg_summaries[backend] = bg_summary
            report["stages"][f"stage4_{backend}"] = {"headless": {k: v for k, v in hsummary.items() if k != "shot"},
                                                    "backgroundInput": bg_summary}
        if len(backends) >= 2:
            a, b = backends[0], backends[1]
            headless_diff, _ = image_diff(headless_imgs[a], headless_imgs[b], 2)
            require(headless_diff <= 0.5, f"headless screenshot diverges across backends {a}/{b}: meanDiff={headless_diff}")
            idle_a = read_png_rgba(pathlib.Path(bg_summaries[a]["shotPaths"]["idle"]))
            idle_b = read_png_rgba(pathlib.Path(bg_summaries[b]["shotPaths"]["idle"]))
            idle_diff, _ = image_diff(idle_a, idle_b, 2)
            require(idle_diff <= 2.0, f"idle screenshot diverges across backends {a}/{b}: meanDiff={idle_diff}")
            pause_a = read_png_rgba(pathlib.Path(bg_summaries[a]["shotPaths"]["pause"]))
            pause_b = read_png_rgba(pathlib.Path(bg_summaries[b]["shotPaths"]["pause"]))
            pause_diff, _ = image_diff(pause_a, pause_b, 2)
            require(pause_diff <= 4.0, f"pause screenshot diverges across backends {a}/{b}: meanDiff={pause_diff}")
            pos_a = bg_summaries[a]["finalPos"]
            pos_b = bg_summaries[b]["finalPos"]
            require(abs(pos_a[2] - pos_b[2]) <= 2.0 and abs(pos_a[1] - pos_b[1]) <= 0.4,
                    f"final hero position diverges across backends {a}/{b}: {pos_a} vs {pos_b}")
            for key in ("hitboxBegins", "hitboxEnds", "interrupts", "dodgeBegins", "dodgeEnds", "pauseToggles"):
                require(bg_summaries[a][key] == bg_summaries[b][key],
                        f"counter {key} diverges across backends: {bg_summaries[a][key]} vs {bg_summaries[b][key]}")
            report["crossBackend"] = {"headlessDiff": headless_diff, "idleDiff": idle_diff, "pauseDiff": pause_diff,
                                      "finalPos": {a: pos_a, b: pos_b}}
            log(f"[GAME-01] 5/5 cross-backend consistency PASS: headlessDiff={headless_diff} idleDiff={idle_diff} "
                f"pauseDiff={pause_diff} finalPos {a}={pos_a} {b}={pos_b}")
        else:
            report["crossBackend"] = {"skipped": f"only backend {backends[0]}"}
            log(f"[GAME-01] 5/5 cross-backend consistency SKIPPED (single backend {backends[0]})")
            log("[GAME-01] 5/5 Stage 4 single-backend PASS")

        if args.report_json:
            rp = pathlib.Path(args.report_json).resolve()
            rp.parent.mkdir(parents=True, exist_ok=True)
            rp.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        log(f"[GAME-01] ALL STAGES PASS (config={args.config}, backends={backends})")
        return 0
    except Exception as exc:  # noqa: BLE001
        print(f"[GAME-01] FAIL: {exc}", file=sys.stderr, flush=True)
        if args.report_json:
            try:
                rp = pathlib.Path(args.report_json).resolve()
                rp.parent.mkdir(parents=True, exist_ok=True)
                report["failure"] = str(exc)
                rp.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
            except Exception:
                pass
        return 1
    finally:
        if args.keep_temp:
            log(f"[GAME-01] temp dir kept: {tmp_root}")
        else:
            shutil.rmtree(tmp_root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
