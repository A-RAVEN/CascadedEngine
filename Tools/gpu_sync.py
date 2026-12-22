"""Shared process isolation and offline evidence for the GPU synchronization suites."""
import collections
import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path

import check_gpu_memory as memory
import run_gpu_regression as regression

ROOT = Path(__file__).resolve().parents[1]
EXE = ROOT / "out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe"
APIS = ("d3d12", "vulkan")
LIMIT = 32 << 20


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def write(path, data):
    path.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf8")


def read(path):
    return json.loads(path.read_text(encoding="utf8"))


def sha(path):
    with path.open("rb") as f:
        digest = hashlib.sha256()
        for chunk in iter(lambda: f.read(1 << 20), b""):
            digest.update(chunk)
        return digest.hexdigest()


def manifest(root, exe=EXE):
    root.mkdir(parents=True)
    cache = exe.parents[1] / "CMakeCache.txt"
    build = [x for x in cache.read_text(encoding="utf8").splitlines()
             if x.startswith(("CA_SHADER_LIFETIME_PROBES:", "CMAKE_BUILD_TYPE:", "CMAKE_CXX_COMPILER:"))]
    binaries = [exe, exe.with_name("VulkanRenderBackend.dll"), exe.with_name("D3D12RenderBackend.dll")]
    write(root / "build.json", dict(version=1, config=build, binaries={p.name: sha(p) for p in binaries},
                                    baseline=subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()))


def run(folder, api, test, *, trace=True, extra=None, exe=EXE, timeout=180):
    """One clean job, with evidence written outside the child directory even on startup failure."""
    folder = folder.resolve()
    args = [str(exe.resolve()), "--backend", api, "--test", test, "--headless", "1",
            "--report", str(folder / "report.json")]
    env = dict(CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1",
               CASCADED_GPU_MEMORY_STATS="1", CASCADED_GS_TRACE=str(int(trace)))
    env.update(extra or {})
    config = dict(version=1, args=args, env=env, timeout=timeout, limit=LIMIT, api=api, test=test, exit=None)
    meta = folder.with_suffix(".json")
    require(not folder.exists() and not meta.exists(), "output already exists")
    write(meta, config)
    try:
        with memory.child_config(env):
            regression.execute(args, folder, timeout, LIMIT, quiet=True)
        config["exit"] = 0
        return inspect(folder, config)
    except Exception as exc:
        if match := re.search(r"process exit (\d+)", str(exc)):
            config["exit"] = int(match[1])
        config["error"] = str(exc)
        raise
    finally:
        write(meta, config)


def inspect(folder, config=None):
    cfg = config or read(folder.with_suffix(".json"))
    test = cfg["test"]
    require(cfg["exit"] == 0 and not cfg.get("error"), f"{folder.name}: child failed")
    regression.check_report(folder / "report.json", [test])
    for path in folder.rglob("*.log"):
        lines = path.read_text(encoding="utf8", errors="replace")
        bad = re.search(r"D3D12 (?:ERROR|CORRUPTION)|DEVICE_(?:LOST|HUNG|REMOVED)|AccessViolationException|"
                        r"Validation Error:|VUID-[A-Za-z0-9_-]+", lines, re.I)
        require(not bad, f"{path}: {bad and bad.group()}")
    data = (folder / "test_output" / (test + ".log")).read_text(encoding="utf8", errors="replace")
    path = folder / "sync.trace"
    if cfg["env"]["CASCADED_GS_TRACE"] == "1":
        events = decode(path.read_text(encoding="ascii"))
        check_native_queues(events, cfg["api"])
        return data, events
    require(not path.exists(), "trace in uninstrumented run")
    return data, []


def decode(text):
    events = []
    for line in text.splitlines():
        tag, *fields = line.split()
        row = dict(tag=tag)
        for pair in fields:
            key, val = pair.split("=", 1)
            require(key not in row, f"duplicate field {key} in {line}")
            row[key] = int(val) if val.lstrip("-").isdigit() else val
        events.append(row)
    require(events and events.pop() == dict(tag="close", v=1, count=len(events), lost=0),
            "trace incomplete or lost events")
    require(events and all("g" in e for e in events), "empty trace or absent execution")
    return events


def select(rows, tag, **fields):
    return [e for e in rows if e["tag"] == tag and all(e.get(k) == v for k, v in fields.items())]


def reject(check, reason):
    try:
        check()
    except (RuntimeError, ValueError) as e:
        require(reason in str(e), f"unexpected rejection {e}, wanted {reason}")
    else:
        raise ValueError(f"negative control accepted: {reason}")


def runner_controls(root):
    """No GPU calls. Exercise the same parser and Windows job timeout in isolation."""
    folder = root / "runner-controls"
    folder.mkdir()
    row = dict(name="case", status="pass", duration_ms=1, exit_code=0)
    reject(lambda: regression.check_report(folder / "missing", ["case"]), "invalid report")
    for records in ([row, row], [dict(row, exit_code=1)], [dict(row, status="fail")]):
        reject(lambda: regression.check_records(records, ["case"]), "unsuccessful")
    reject(lambda: regression.check_records([row], ["other"]), "case mismatch")
    reject(lambda: regression.execute([sys.executable, "-I", "-c", "raise SystemExit(17)"],
                                     folder / "exit", 10, LIMIT, quiet=True), "process exit 17")
    reject(lambda: regression.execute([sys.executable, "-I", "-c", "import time; time.sleep(30)"],
                                     folder / "timeout", 1, LIMIT, quiet=True), "timeout")
    write(folder / "checks.json", ["missing", "duplicate", "exit_code", "status", "unexpected", "exit17", "timeout"])

def one(rows, description):
    require(len(rows) == 1, f"{description}: got {len(rows)}")
    return rows[0]


def check_native_queues(events, api):
    """A wait belongs to the queue issuing it, not the queue that signalled its fence."""
    queues, owners, families = {}, {}, {}
    if api == "vulkan":
        submits = {}
        for s in select(events, "submit"):
            require(s["submit"] not in submits, "duplicate Vulkan submission")
            submits[s["submit"]] = s
        for e in events:
            if e["tag"] not in ("list", "wait", "signal") or e.get("cpu"):
                continue
            s = submits.get(e["submit"])
            require(s and all(e[k] == s[k] for k in ("g", "q", "ok")), "Vulkan submit identity")
            if e["tag"] == "list":
                require(e["queue"] == s["queue"] and e["family"] == s["family"], "Vulkan list routing")
        records = submits.values()
    else:
        records = (e for e in events if e["tag"] in ("list", "wait", "signal"))
    for e in records:
        if not e.get("ok", 1):
            continue
        q, native = e["q"], e["queue"]
        require(native and queues.setdefault(q, native) == native and owners.setdefault(native, q) == q,
                "native queue identity")
        if api == "vulkan":
            require(families.setdefault(q, e["family"]) == e["family"], "native queue family")


class Timeline:
    """Derive order from issued lists and successful GPU waits, not recording order."""

    def __init__(self, events, api):
        self.events = events
        self.api = api
        self.commands = {}
        self.clocks = {}
        self.signals = collections.defaultdict(list)
        self.order = {}
        self.submits = {}
        # Derived trace copies must pass the same checks as raw captures.
        check_native_queues(events, api)
        self.queues = {}  # Only queues with successfully issued lists contribute to coverage.
        self.timelines = {}
        self.covers = {}
        self.position = {id(e): index for index, e in enumerate(events)}
        begins = select(events, "begin")
        require(begins and [b["g"] for b in begins] == [b["g"] for b in select(events, "end")],
                "graph extent")
        require(len({(b["device"], b["gen"]) for b in begins}) == 1, "device generation")
        self.generation = begins[0]["gen"]
        for e in self.queue_events():
            self.record(e)

    def queue_events(self):
        # vkQueueSubmit carries waits and signals together. Emit waits before
        # its command buffers, regardless of how the trace serializes them.
        if self.api == "d3d12":
            yield from (e for e in self.events if e["tag"] in ("wait", "list", "signal") and e.get("ok", 1))
            return
        by_submit = collections.defaultdict(list)
        for e in self.events:
            if e["tag"] in ("list", "signal", "wait") and not e.get("cpu"):
                by_submit[e["submit"]].append(e)
        for s in select(self.events, "submit"):
            parts = by_submit.pop(s["submit"], [])
            if not s["ok"]:
                continue
            for tag in ("wait", "list", "signal"):
                yield from (e for e in parts if e["tag"] == tag and e.get("kind") != 2)
        require(not by_submit, "orphan submission")

    def record(self, e):
        q = e["q"]
        clock = self.clocks.setdefault(q, set())
        if e["tag"] == "list":
            self.queues[q] = e["queue"]
            key = (e["g"], e["cmd"])
            submit = self.submits.setdefault(e["submit"], [])
            require(key not in self.commands and e["order"] == len(submit)
                    and (not submit or submit[0]["q"] == q), "list order")
            submit.append(e)
            self.commands[key] = e
            self.order[key] = frozenset(clock)
            clock.add(key)
            return
        required = e["value"]
        require(e["gen"] == self.generation, "mismatched signal generation")
        identity = (e["fence"], e["gen"])
        history = self.signals[identity]
        if e["tag"] == "signal":
            if e.get("timeline", e.get("kind")) == 1:
                require(self.timelines.setdefault(q, identity) == identity, "changed queue timeline")
                require(required > 0 and (not history or history[-1][0] < required),
                        "timeline not monotonic")
            history.append((required, frozenset(clock), q))
            return
        if self.api == "vulkan":
            require(e["stage"] != 0, "empty wait scope")
        # The first sufficient signal establishes the guaranteed prefix. A later
        # signal with a larger value cannot retroactively strengthen that wait.
        signal = next((s for s in history if s[0] >= required), None)
        require(signal is not None, "wait has no matching signal generation")
        require(signal[2] != q, "queue waited for itself")
        clock.update(signal[1])
        self.covers[id(e)] = signal[1]
        if e.get("kind") == 0:
            history.clear()  # binary semaphore consumed by this submission

    @staticmethod
    def key(event):
        return event["g"], event["cmd"]

    def command(self, event):
        key = self.key(event)
        require(key in self.commands, f"operation not submitted: {key}")
        return self.commands[key]

    def before(self, a, b):
        self.command(a)
        self.command(b)
        if self.key(a) == self.key(b):
            return self.position[id(a)] < self.position[id(b)]
        return self.key(a) in self.order[self.key(b)]

    def published(self, op, obj):
        q = self.command(op)["q"]
        pubs = select(self.events, "publish", g=op["g"], obj=obj, q=q)
        pub = one(pubs, "resource publication")
        require(pub["gen"] == self.generation, "publication generation")
        points = [s for s in select(self.events, "signal", g=op["g"], q=q, value=pub["value"], ok=1)
                  if s.get("timeline", s.get("kind")) == 1 and self.position[id(s)] < self.position[id(pub)]]
        point = one(points, "successful publication point")
        require(self.timelines[q] == (point["fence"], point["gen"]), "publication timeline")
        require(self.key(op) in next(x[1] for x in self.signals[point["fence"], point["gen"]]
                                     if x[0] == pub["value"]), "signal before resource use")

def evidence(root, key, api, name, offline, **extra):
    """Run or recheck the identical headless case with its recorded inputs."""
    folder = root / key
    if not offline:
        return run(folder, api, name, extra=extra)
    meta = read(folder.with_suffix(".json"))
    require((meta["api"], meta["test"]) == (api, name) and
            meta["args"][1:7] == ["--backend", api, "--test", name, "--headless", "1"] and
            meta["env"] == dict(CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1",
                                CASCADED_GPU_MEMORY_STATS="1", CASCADED_GS_TRACE="1", **extra),
            f"{key}: unexpected case metadata")
    return inspect(folder, meta)
