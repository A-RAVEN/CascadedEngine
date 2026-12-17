"""Bounded recording of one real editor session. Only the live path needs Windows."""
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import socket
import tempfile
import time

from .analysis import frames
from .events import digest, export, exporter_path

READY = b"[editor-session] ready"
CLOSED = b"[editor-session] closed"
WINDOW = re.compile(rb"\[editor-session\] ready hwnd=([\da-fA-F]+)\r?\n")
ADAPTER = re.compile("后端适配器 (vendor=0x[0-9a-f]+ device=0x[0-9a-f]+)".encode(), re.I)
FAULT = re.compile(rb"Pointer Pool Is Not Released|viewport pool still in use|assert(?:ion)? failed|"
                   rb"VUID-|SYNC-HAZARD|Validation Error:|D3D12 ERROR|"
                   rb"\n\[\S[^\n]*\]\r?\n\d+\)\r?\n\[[^\n]+\]\r?\n[^\r\n]+", re.I)
LOG_LIMIT = 512 * 1024 * 1024
START_TIMEOUT = 60
STOP_TIMEOUT = 40


def reserve_folder(path):
    if path is None:
        parent = Path(__file__).resolve().parents[2] / "tmp/profile"
        parent.mkdir(parents=True, exist_ok=True)
        return Path(tempfile.mkdtemp(prefix="session-", dir=parent))
    path = path.resolve()
    path.mkdir(parents=True, exist_ok=True)
    if any(path.iterdir()):
        raise ValueError(f"Refusing nonempty output directory {path}")
    return path


def environment(port):
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith(("CASCADED_", "TRACY_"))}
    env.update(CASCADED_PROFILER="Tracy", CASCADED_TRACY_WAIT="1", TRACY_PORT=str(port),
               CASCADED_EDITOR_FRAME_DIAGNOSTICS="0")
    return env


class Log:
    def __init__(self):
        self.tail = b""
        self.hwnd = None
        self.ready = self.closed = False
        self.fault = None
        self.adapter = None

    def feed(self, chunk):
        data = self.tail + chunk
        self.tail = data[-4096:]
        self.ready |= READY in data
        self.closed |= CLOSED in data
        if not self.hwnd and (m := WINDOW.search(data)):
            self.hwnd = int(m[1], 16)
        if not self.adapter and (m := ADAPTER.search(data)):
            self.adapter = m[1].decode()
        if not self.fault and (m := FAULT.search(data)):
            self.fault = m[0][:400].decode("utf8", "replace").strip()


def supervise(win, host, collector, folder, meta, log, clock=time.monotonic, pause=time.sleep):
    start = clock()
    ready = closing = None
    with (folder/"host.log").open("rb") as stream:
        while True:
            now = clock()
            host_exit, capture_exit = host.poll(), collector.poll()
            if os.fstat(stream.fileno()).st_size + (folder/"capture.log").stat().st_size > LOG_LIMIT:
                raise RuntimeError("Recording log limit exceeded")
            while block := stream.read(1024 * 1024):
                log.feed(block)
                if stream.tell() > LOG_LIMIT:
                    raise RuntimeError("Host log limit exceeded")
            if closing is not None:
                if host_exit is not None and capture_exit is not None:
                    meta.update(hostExit=host_exit, captureExit=capture_exit)
                    if host_exit or capture_exit or not log.closed:
                        raise RuntimeError(f"Shutdown incomplete: host={host_exit}, capture={capture_exit}")
                    return
                if now-closing > STOP_TIMEOUT:
                    raise RuntimeError("Shutdown timed out")
            elif host_exit is not None or capture_exit is not None:
                raise RuntimeError(f"Early exit: host={host_exit}, capture={capture_exit}")
            elif ready is None:
                if now-start > START_TIMEOUT:
                    raise RuntimeError("Editor readiness timed out")
                if log.ready and log.hwnd:
                    ready = now
                    meta["readySeconds"] = ready-start
            elif now-ready >= meta["duration"]:
                if win.owner(log.hwnd) != host.pid or host.poll() is not None:
                    raise RuntimeError("Refusing to close a window not owned by this editor")
                win.close_window(log.hwnd)
                closing = now
                meta["observedSeconds"] = now-ready
            pause(.05)


def wait_listener(win, host, port):
    deadline = time.monotonic() + 12
    while time.monotonic() < deadline:
        if host.poll() is not None:
            raise RuntimeError("Host exited before Tracy connected; check --with-tracy and host.log")
        owners = set(win.listeners(port))
        if owners:
            if owners != {host.pid}:
                raise RuntimeError(f"Tracy port {port} belongs to another process")
            return
        time.sleep(.05)
    raise RuntimeError("Tracy listener timeout; check --with-tracy")


def record(win, exe, tool, folder, meta, log):
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    env = environment(port)
    with win.Job() as job:
        host = job.start([exe, "--backend", meta["backend"], "--test", "TestEditorImGuiShell"],
                         env, folder, folder/"host.log")
        wait_listener(win, host, port)
        collector = job.start([tool, "-a", "127.0.0.1", "-p", str(port), "-o", folder/"capture.tracy"],
                              env, folder, folder/"capture.log")
        supervise(win, host, collector, folder, meta, log)


def verify(folder, tools, meta, log):
    cap = (folder/"capture.log").read_bytes()
    if b"done!" not in cap or b"Trace size" not in cap or b"Instrumentation failure:" in cap:
        raise RuntimeError("Tracy did not finalize the capture")
    trace = folder/"capture.tracy"
    if not trace.stat().st_size:
        raise RuntimeError("Empty trace")
    runs, pairs, problems = frames(*export(trace, tools))
    if not pairs or problems:
        raise RuntimeError(f"Frame validation failed: {problems[:3]}")
    elapsed = (runs[-1][1]-runs[0][0])/1e9
    if elapsed < meta["duration"]:
        raise RuntimeError(f"Short trace: {elapsed:.3f} s")
    meta.update(readable=True, frames=len(runs), traceSeconds=elapsed, adapter=log.adapter)
    if log.fault:
        raise RuntimeError(f"host.log diagnostic: {log.fault}")
    readings = (folder/"test_output/TestEditorImGuiShell_editor.txt").read_text("utf-8-sig")
    sizes = set(re.findall(r"^shell_client=(\d+x\d+)$", readings, re.M))
    scenes = set(re.findall(r"^scene_entities=(.+)$", readings, re.M))
    shutdown = {"shell_shutdown=1", "cef_closed=1", "cef_browser_closed=1"}
    if len(sizes) != 1 or scenes != {"0"} or not shutdown.issubset(readings.splitlines()):
        raise RuntimeError(f"Invalid workload: window={sizes}, entities={scenes}")
    meta["window"] = sizes.pop()
    if re.search(r"^shell_(?:hung=1|(?:scene_|panel_)?error=(?!-$).+)", readings, re.M):
        raise RuntimeError("Editor readings contain failures")
    meta["healthy"] = True


def capture(args):
    if os.name != "nt":
        raise RuntimeError("Live editor capture requires a Windows desktop")
    from . import windows
    build = args.build.resolve()
    binary = build/"bin"
    exe = binary/"GPUBackendTester.exe"
    tool = args.tools/"tracy-capture.exe"
    backend = "Vulkan" if args.backend == "vulkan" else "D3D12"
    modules = [exe, binary/"Scripting.Managed.dll", binary/"CefWebView.dll", binary/(backend+"RenderBackend.dll")]
    meta = dict(schemaVersion=1, healthy=False, readable=False, backend=args.backend,
                configuration=build.name, executable=str(exe), duration=args.duration, diagnostics=False,
                workload="TestEditorImGuiShell.empty.v1", platform=platform.platform(),
                machine=hashlib.sha256(platform.node().encode()).hexdigest() if platform.node() else None,
                captureTool=digest(tool), exportTool=digest(exporter_path(args.tools)),
                modules={p.name: digest(p) for p in modules})
    folder = reserve_folder(args.output)
    trace = folder/"capture.tracy"
    manifest = folder/"manifest.json"
    log = Log()
    # Reserve the directory atomically before starting either child.
    with manifest.open("x", encoding="utf8") as output:
        try:
            record(windows, exe, tool, folder, meta, log)
            verify(folder, args.tools, meta, log)
            if meta["modules"] != {p.name: digest(p) for p in modules}:
                raise RuntimeError("Build changed during capture")
        except (KeyboardInterrupt, OSError, RuntimeError, ValueError) as exc:
            meta.update(healthy=False, error=str(exc) or type(exc).__name__)
        finally:
            if trace.is_file():
                meta["sha256"] = digest(trace)
            json.dump(meta, output, ensure_ascii=False, indent=2, allow_nan=False)
    result = dict(trace=str(trace), manifest=meta)
    if not meta["healthy"]:
        result["error"] = meta["error"]
    return (0 if meta["healthy"] else 1), result
