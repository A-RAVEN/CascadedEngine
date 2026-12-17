"""Read Tracy 0.12 CPU zones, retaining integer nanoseconds and interned source IDs."""
from collections import defaultdict
import hashlib
import json
import math
from pathlib import Path
import subprocess
import tempfile
import time

HEADER = "name|src_file|src_line|ns_since_start|exec_time_ns|thread|value"
MAX_EVENTS = 5_000_000
MAX_BYTES = 1024 ** 3
MAX_SECONDS = 180


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def exporter_path(tools):
    for name in ("tracy-csvexport.exe", "tracy-csvexport"):
        if (tools / name).is_file():
            return tools / name
    raise ValueError(f"Missing tracy-csvexport under {tools}")


def read_events(lines):
    if next(lines, "").rstrip("\r\n") != HEADER:
        raise ValueError("Unexpected Tracy CPU CSV header (expected 0.12.2 -u -s |)")
    sources = {}
    threads = defaultdict(list)
    for i, line in enumerate(lines, 1):
        if i > MAX_EVENTS or len(line) > 65536:
            raise ValueError("CPU event limit exceeded")
        try:
            name, file, loc, start, duration, thread, value = line.rstrip("\r\n").split("|")
            t, dt, loc, thread = int(start), int(duration), int(loc), int(thread)
            if not line.endswith("\n") or not name or min(t, dt, loc, thread) < 0 or t + dt >= 2**63:
                raise ValueError()
        except ValueError as exc:
            raise ValueError(f"Malformed or incomplete Tracy CSV row {i+1}") from exc
        source = sources.setdefault((name, file, loc), len(sources))
        # Sorting by (start, -end) places outer zones before their children.
        threads[thread].append((t, -t-dt, source))
    if not threads:
        raise ValueError("No CPU events in Tracy export")
    for events in threads.values():
        events.sort()
    return list(sources), threads


def export(trace, tools):
    # Spool instead of holding the whole CSV and its decoded copy in memory.
    exe = exporter_path(tools)
    with tempfile.TemporaryDirectory(prefix="tracy-export-") as tmp:
        output, error = Path(tmp) / "zones", Path(tmp) / "errors"
        with output.open("wb") as out, error.open("wb") as err:
            proc = subprocess.Popen([exe, "-u", "-s", "|", trace], stdin=subprocess.DEVNULL,
                                    stdout=out, stderr=err, cwd=tmp, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            try:
                deadline = time.monotonic() + MAX_SECONDS
                while proc.poll() is None:
                    if time.monotonic() >= deadline or output.stat().st_size + error.stat().st_size > MAX_BYTES:
                        raise ValueError("Tracy CSV export timed out or exceeded size limit")
                    time.sleep(.05)
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait(timeout=10)
        if proc.returncode or error.stat().st_size:
            with error.open("rb") as src:
                raise ValueError(f"Tracy CSV export exit {proc.returncode}: {src.read(512).decode('utf8', 'replace')}")
        if not 0 < output.stat().st_size <= MAX_BYTES:
            raise ValueError("Empty or oversized Tracy CSV")
        with output.open(encoding="utf-8-sig") as stream:
            return read_events(stream)


def finite(text):
    value = float(text)
    if not math.isfinite(value):
        raise ValueError("non-finite manifest number")
    return value


def load(path, tools):
    path = path.resolve(strict=True)
    if not 0 < path.stat().st_size <= MAX_BYTES:
        raise ValueError(f"{path}: empty or oversized trace")
    sha = digest(path)
    sidecar = path.with_suffix(".manifest.json")
    if path.name == "capture.tracy":
        sidecar = path.with_name("manifest.json")
    meta = None
    if sidecar.exists():
        try:
            meta = json.loads(sidecar.read_bytes(), parse_float=finite, parse_constant=finite)
        except (ValueError, RecursionError) as exc:
            raise ValueError(f"{sidecar}: invalid manifest") from exc
        if not isinstance(meta, dict) or meta.get("schemaVersion") != 1 or meta.get("sha256") != sha:
            raise ValueError(f"{sidecar}: invalid version or trace SHA-256 mismatch")
    try:
        sources, threads = export(path, tools)
    except (ValueError, OSError) as exc:
        raise ValueError(f"{path}: {exc}") from exc
    return dict(trace=str(path), sha256=sha, manifest=meta, exporter=digest(exporter_path(tools))), sources, threads
