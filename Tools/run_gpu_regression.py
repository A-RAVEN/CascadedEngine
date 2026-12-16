"""Run both Windows GPU backends with bounded logs and per-process deadlines."""
import argparse
from contextlib import ExitStack
import ctypes
from ctypes import wintypes
import json
import math
import msvcrt
import os
from pathlib import Path
import re
import secrets
import subprocess
import sys
import tempfile
import threading
import time
import _winapi

from gpu_window_watch import WindowWatch

ROOT = Path(__file__).resolve().parents[1]
KERNEL = ctypes.WinDLL("kernel32", use_last_error=True)


def win_function(name, result, *args):
    fn = getattr(KERNEL, name)
    fn.restype, fn.argtypes = result, args
    return fn


HANDLE = wintypes.HANDLE
create_job = win_function("CreateJobObjectW", HANDLE, HANDLE, wintypes.LPCWSTR)
assign_job = win_function("AssignProcessToJobObject", wintypes.BOOL, HANDLE, HANDLE)
end_job = win_function("TerminateJobObject", wintypes.BOOL, HANDLE, wintypes.UINT)
resume = win_function("ResumeThread", wintypes.DWORD, HANDLE)


class BasicJobLimits(ctypes.Structure):
    _fields_ = [
        ("per_process_time", ctypes.c_int64), ("per_job_time", ctypes.c_int64),
        ("flags", wintypes.DWORD), ("min_working_set", ctypes.c_size_t),
        ("max_working_set", ctypes.c_size_t), ("process_limit", wintypes.DWORD),
        ("affinity", ctypes.c_size_t), ("priority", wintypes.DWORD), ("scheduling", wintypes.DWORD),
    ]


class ExtendedJobLimits(ctypes.Structure):
    _fields_ = [("basic", BasicJobLimits), ("io_counters", ctypes.c_uint64 * 6),
                ("memory_limits_and_peaks", ctypes.c_size_t * 4)]


set_job_limits = win_function("SetInformationJobObject", wintypes.BOOL, HANDLE, ctypes.c_int,
                              ctypes.POINTER(ExtendedJobLimits), wintypes.DWORD)


class LogBudget:
    def __init__(self, maximum):
        self.remaining = maximum
        self.lock = threading.Lock()
        self.failure = ""
        self.failed = threading.Event()

    def fail(self, detail):
        with self.lock:
            if not self.failure:
                self.failure = detail
            self.failed.set()

    def write(self, output, data):
        with self.lock:
            count = min(len(data), self.remaining)
            if count:
                output.write(data[:count])
                self.remaining -= count
            if count < len(data) and not self.failure:
                self.failure = f"log-limit ({output.name})"
                self.failed.set()


def collect(source, destination, channel, marker, ack, budget, state):
    """Route case boundaries and flush acknowledgements without buffering arbitrary log lines."""
    output = None
    try:
        def open_log(path):
            nonlocal output
            if output:
                output.close()
            output = path.open("ab", buffering=0)

        open_log(destination / (channel + ".log"))
        prefix = b""
        at_start = True
        while chunk := os.read(source.fileno(), 32768):
            pieces = chunk.split(b"\n")
            for index, part in enumerate(pieces):
                complete = index < len(pieces) - 1
                if not part and not complete:
                    continue
                data = prefix + part
                prefix = b""
                if at_start and channel != "stderr" and (marker.startswith(data) or data.startswith(marker)):
                    if not complete and len(data) <= 256:
                        prefix = data
                        continue
                    if data.startswith(marker) and len(data) <= 256:
                        command = data[len(marker):].rstrip(b"\r").decode("ascii")
                        if command == "sync" and channel == "stdout":
                            ack.write(b"Y")
                        elif command == "end":
                            open_log(destination / (channel + ".log"))
                        elif re.fullmatch(r"Test[A-Za-z0-9_]+", command):
                            suffix = "_validation.log" if channel == "validation" else ".log"
                            open_log(destination / "test_output" / (command + suffix))
                            if channel == "stdout":
                                state["case"] = command
                        else:
                            raise ValueError(f"bad {channel} log control {command!r}")
                        at_start = True
                        continue
                budget.write(output, data + (b"\n" if complete else b""))
                at_start = complete
            if budget.failed.is_set():
                return
        if prefix:
            budget.write(output, prefix)
    except Exception as exc:
        budget.fail(f"log-error ({channel}): {exc}")
    finally:
        if output:
            output.close()


def execute(command, folder, timeout, limit, *, quiet=False, budget=None):
    """Assign the suspended child before it can spawn descendants; inherit only four pipe handles."""
    if budget is None:
        budget = LogBudget(limit)
    state = {}
    token = secrets.token_hex(16)
    folder.mkdir()
    (folder / "test_output").mkdir()
    with ExitStack() as stack:
        def pipe():
            r, w = os.pipe()
            return (stack.enter_context(os.fdopen(r, "rb", 0)),
                    stack.enter_context(os.fdopen(w, "wb", 0)))

        stdin, ack = pipe()
        stdout, out_write = pipe()
        stderr, err_write = pipe()
        validation, val_write = pipe()
        child_ends = [stdin, out_write, err_write, val_write]
        handles = [msvcrt.get_osfhandle(f.fileno()) for f in child_ends]
        startup = subprocess.STARTUPINFO()
        startup.dwFlags = subprocess.STARTF_USESTDHANDLES
        startup.hStdInput, startup.hStdOutput, startup.hStdError = handles[:3]
        startup.lpAttributeList = {"handle_list": handles}
        env = dict(os.environ, CASCADED_REGRESSION_TOKEN=token,
                   CASCADED_VALIDATION_HANDLE=str(handles[3]))
        job = create_job(None, None)
        if not job:
            raise ctypes.WinError(ctypes.get_last_error())
        stack.callback(_winapi.CloseHandle, job)
        limits = ExtendedJobLimits()
        limits.basic.flags = 0x2000  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
        if not set_job_limits(job, 9, ctypes.byref(limits), ctypes.sizeof(limits)):
            raise ctypes.WinError(ctypes.get_last_error())
        try:
            for handle in handles:
                os.set_handle_inheritable(handle, True)
            flags = 0x4 | (subprocess.CREATE_NO_WINDOW if quiet else 0)
            process, thread, pid, tid = _winapi.CreateProcess(
                None, subprocess.list2cmdline(command), None, None, True, flags, env, str(folder), startup)
        finally:
            for handle in handles:
                os.set_handle_inheritable(handle, False)
        stack.callback(_winapi.CloseHandle, process)
        stack.callback(_winapi.CloseHandle, thread)
        if not assign_job(job, process):
            err = ctypes.WinError(ctypes.get_last_error())
            _winapi.TerminateProcess(process, 1)
            raise err
        stack.callback(end_job, job, 1)
        watch = stack.enter_context(ExitStack())
        if quiet:
            watch.enter_context(WindowWatch(job, pid, tid, budget.fail))
        for f in child_ends:
            f.close()
        workers = []
        for stream, name in ((stdout, "stdout"), (stderr, "stderr"), (validation, "validation")):
            worker = threading.Thread(target=collect, args=(stream, folder, name,
                b"\x1e" + token.encode() + b" ", ack, budget, state))
            worker.start()
            workers.append(worker)
        deadline = time.monotonic() + timeout
        try:
            if resume(thread) == 0xffffffff:
                raise ctypes.WinError(ctypes.get_last_error())
            while _winapi.WaitForSingleObject(process, 20) == _winapi.WAIT_TIMEOUT:
                if budget.failed.is_set():
                    break
                if time.monotonic() >= deadline:
                    budget.fail("timeout")
                    break
        finally:
            end_job(job, 1)
            _winapi.WaitForSingleObject(process, _winapi.INFINITE)
            for worker in workers:
                worker.join()
            watch.close()
        if budget.failure:
            raise RuntimeError(f"{budget.failure}; case={state.get('case', 'startup')}")
        rc = _winapi.GetExitCodeProcess(process)
        if rc:
            raise RuntimeError(f"process exit {rc}; last case={state.get('case', 'startup')}")


def read_report(path):
    try:
        records = json.loads(path.read_text(encoding="utf-8-sig"))
    except (OSError, ValueError) as exc:
        raise ValueError(f"invalid report: {exc}") from exc
    if not isinstance(records, list) or not records:
        raise ValueError("empty or invalid report")
    return records


def check_records(records, expected):
    names = set()
    for row in records:
        if (not isinstance(row, dict) or not isinstance(row.get("name"), str)
                or not row["name"].strip() or row["name"] in names or row.get("status") != "pass"
                or type(row.get("duration_ms")) is not int or row["duration_ms"] < 0
                or type(row.get("exit_code")) is not int or row["exit_code"] != 0):
            raise ValueError(f"unsuccessful or malformed report entry: {str(row)[:256]}")
        names.add(row["name"])
    if expected is not None and names != set(expected):
        raise ValueError(f"case mismatch: missing={sorted(set(expected)-names)}, unexpected={sorted(names-set(expected))}")
    return len(records)


def check_report(path, expected=None):
    return check_records(read_report(path), expected)


def suite_members(suite):
    manifest = ROOT / "Test/GPUBackendTester/TestSuites.inc"
    names = []
    for line in manifest.read_text(encoding="utf8").splitlines():
        if not line or line.startswith("//"):
            continue
        match = re.fullmatch(r"CASE\((Test\w+), (true|false), (true|false), (true|false)\)", line)
        if not match:
            raise ValueError(f"invalid suite entry: {line}")
        if match[3 if suite == "quiet" else 4] == "true":
            names.append(match[1])
    if not names or len(names) != len(set(names)):
        raise ValueError(f"empty suite or duplicate case: {suite}")
    return names


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--timeout", type=float, default=240, help="seconds per backend")
    parser.add_argument("--log-bytes", type=int, default=64 << 20, help="combined log budget per backend")
    parser.add_argument("--suite", choices=("quiet", "desktop"), default="quiet")
    parser.add_argument("--exe", type=Path, default=ROOT / "out/build/x64-debug/bin/GPUBackendTester.exe",
                        help="tester executable for the build to verify (default: x64-debug)")
    args = parser.parse_args()
    if not math.isfinite(args.timeout) or args.timeout <= 0 or args.log_bytes <= 0:
        parser.error("limits must be positive and finite")
    root = ROOT / "tmp"
    root.mkdir(exist_ok=True)
    run = Path(tempfile.mkdtemp(prefix="gpu-regression-", dir=root))
    print(f"Results: {run}", flush=True)
    exe = args.exe.resolve()
    failed = False
    for backend in ("vulkan", "d3d12"):
        folder = run / backend
        folder.mkdir()
        combined = []
        aggregate = folder / "results.json"
        try:
            expected = suite_members(args.suite)
            base_command = [str(exe), "--suite", args.suite, "--backend", backend, "--headless", "10"]
            budget = LogBudget(args.log_bytes)
            deadline = time.monotonic() + args.timeout
            # Quiet cases have independent resource registries and managed host state.
            # Desktop uses the original window/callback lifetime and ordering.
            batches = [[name] for name in expected] if args.suite == "quiet" else [expected]
            for names in batches:
                isolated = len(names) == 1
                part = folder / (names[0] if isolated else "desktop")
                report = part / "results.json"
                command = base_command + (["--test", names[0]] if isolated else [])
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    raise RuntimeError("timeout")
                process_error = None
                try:
                    execute(command + ["--report", str(report)], part, remaining, args.log_bytes,
                            quiet=args.suite == "quiet", budget=budget)
                except RuntimeError as exc:
                    if not report.exists():
                        raise
                    process_error = exc
                try:
                    records = read_report(report)
                    combined.extend(records)
                    check_records(records, names)
                except ValueError as exc:
                    if process_error:
                        raise RuntimeError(f"{process_error}; {exc}") from exc
                    raise
                if process_error:
                    raise process_error
            count = check_records(combined, expected)
            summary = f"pass ({count} tests)"
            if args.suite == "quiet":
                summary += ", 0 visible windows / 0 foreground activations"
        except (ValueError, OSError, RuntimeError) as exc:
            failed = True
            summary = f"fail: {exc}"
        aggregate.write_text(json.dumps(combined, ensure_ascii=False, indent=2), encoding="utf-8")
        line = f"{args.suite}/{backend}: {summary}"
        (folder / "summary.txt").write_text(line + "\n", encoding="utf-8")
        print(line, flush=True)
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
