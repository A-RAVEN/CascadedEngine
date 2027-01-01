#!/usr/bin/env python3
"""CascadedEngine unified introspectable thin CLI (`cascaded`).

Online commands (`ps`, `list`, `describe`, `call`) contain ZERO hardcoded engine
business commands: they discover running instances via `%LOCALAPPDATA%\\CascadedEngine\\instances`
(or `CASCADED_INSTANCE_DIR`), query `meta.list` / `meta.describe` over the local
Windows Named Pipe JSON-RPC 2.0 channel, validate arguments dynamically against
the returned schema, and enforce explicit timeouts.

Offline groups (`project`, `export`, `profiler`, `assets`, `shaders`, and
source-repo-only `sdk`) are mounted dynamically from `cli_manifest.json` without
modifying the CLI core.

Exit codes:
  0 = success
  2 = usage / argument / schema validation error
  3 = target instance not found or unreachable
  4 = remote command returned an error
  5 = timeout (`E_CMD_TIMEOUT` or pipe timeout)
"""

from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wintypes
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import time
from typing import Any

for _stream in (sys.stdout, sys.stderr):
    if hasattr(_stream, "reconfigure"):
        _stream.reconfigure(encoding="utf-8", errors="replace")

TOOLS_DIR = Path(__file__).resolve().parent
MANIFEST_PATH = TOOLS_DIR / "cli_manifest.json"
MAX_MESSAGE_BYTES = 1024 * 1024

EXIT_OK = 0
EXIT_USAGE = 2
EXIT_TARGET = 3
EXIT_COMMAND_ERROR = 4
EXIT_TIMEOUT = 5


def is_source_repo() -> bool:
    repo_root = TOOLS_DIR.parent
    return (repo_root / "CMakeLists.txt").is_file() and (repo_root / "CACore").is_dir()


def load_offline_manifest() -> dict[str, dict[str, Any]]:
    if not MANIFEST_PATH.is_file():
        return {}
    try:
        data = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
    except Exception:
        return {}
    groups = data.get("offlineGroups", {})
    if not isinstance(groups, dict):
        return {}
    in_source = is_source_repo()
    available: dict[str, dict[str, Any]] = {}
    for name, entry in groups.items():
        if not isinstance(entry, dict):
            continue
        if entry.get("sourceRepoOnly") and not in_source:
            continue
        script_name = entry.get("script")
        if not isinstance(script_name, str) or not script_name:
            continue
        script_path = TOOLS_DIR / script_name
        if not script_path.is_file():
            continue
        available[name] = {
            "script": script_path,
            "description": str(entry.get("description", "")),
        }
    return available


def resolve_instance_dir() -> Path:
    override = os.environ.get("CASCADED_INSTANCE_DIR", "").strip()
    if override:
        return Path(override)
    local_app = os.environ.get("LOCALAPPDATA", "").strip()
    if local_app:
        return Path(local_app) / "CascadedEngine" / "instances"
    return Path(os.environ.get("TEMP", ".")) / "CascadedEngine" / "instances"


def is_pid_alive_windows(pid: int) -> bool:
    if pid <= 0 or os.name != "nt":
        return False
    PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
    STILL_ACTIVE = 259
    kernel32 = ctypes.windll.kernel32
    handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
    if not handle:
        return False
    try:
        exit_code = wintypes.DWORD(0)
        if not kernel32.GetExitCodeProcess(handle, ctypes.byref(exit_code)):
            return False
        return exit_code.value == STILL_ACTIVE
    finally:
        kernel32.CloseHandle(handle)


class PipeRpcError(RuntimeError):
    def __init__(self, message: str, *, is_timeout: bool = False, is_target: bool = False) -> None:
        super().__init__(message)
        self.is_timeout = is_timeout
        self.is_target = is_target


class _OVERLAPPED(ctypes.Structure):
    _fields_ = [
        ("Internal", ctypes.c_void_p),
        ("InternalHigh", ctypes.c_void_p),
        ("Offset", wintypes.DWORD),
        ("OffsetHigh", wintypes.DWORD),
        ("hEvent", wintypes.HANDLE),
    ]


def _win_pipe_rpc(pipe_name: str, payload: bytes, timeout_ms: int) -> bytes:
    if os.name != "nt":
        raise PipeRpcError("Named Pipe RPC is only supported on Windows", is_target=True)
    if len(payload) == 0 or len(payload) > MAX_MESSAGE_BYTES:
        raise PipeRpcError("Payload length out of bounds")

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    GENERIC_READ = 0x80000000
    GENERIC_WRITE = 0x40000000
    OPEN_EXISTING = 3
    FILE_FLAG_OVERLAPPED = 0x40000000
    INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
    ERROR_PIPE_BUSY = 231
    ERROR_IO_PENDING = 997
    WAIT_OBJECT_0 = 0

    kernel32.CreateFileW.argtypes = [
        wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
        ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE,
    ]
    kernel32.CreateFileW.restype = wintypes.HANDLE
    kernel32.WaitNamedPipeW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD]
    kernel32.WaitNamedPipeW.restype = wintypes.BOOL
    kernel32.CreateEventW.argtypes = [ctypes.c_void_p, wintypes.BOOL, wintypes.BOOL, wintypes.LPCWSTR]
    kernel32.CreateEventW.restype = wintypes.HANDLE
    kernel32.ResetEvent.argtypes = [wintypes.HANDLE]
    kernel32.ResetEvent.restype = wintypes.BOOL
    kernel32.ReadFile.argtypes = [
        wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD,
        ctypes.POINTER(wintypes.DWORD), ctypes.POINTER(_OVERLAPPED),
    ]
    kernel32.ReadFile.restype = wintypes.BOOL
    kernel32.WriteFile.argtypes = [
        wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD,
        ctypes.POINTER(wintypes.DWORD), ctypes.POINTER(_OVERLAPPED),
    ]
    kernel32.WriteFile.restype = wintypes.BOOL
    kernel32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel32.WaitForSingleObject.restype = wintypes.DWORD
    kernel32.GetOverlappedResult.argtypes = [
        wintypes.HANDLE, ctypes.POINTER(_OVERLAPPED), ctypes.POINTER(wintypes.DWORD), wintypes.BOOL,
    ]
    kernel32.GetOverlappedResult.restype = wintypes.BOOL
    kernel32.CancelIoEx.argtypes = [wintypes.HANDLE, ctypes.POINTER(_OVERLAPPED)]
    kernel32.CancelIoEx.restype = wintypes.BOOL
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel32.CloseHandle.restype = wintypes.BOOL

    deadline = time.monotonic() + max(timeout_ms, 100) / 1000.0
    h_pipe = INVALID_HANDLE_VALUE
    while True:
        h_pipe = kernel32.CreateFileW(
            pipe_name, GENERIC_READ | GENERIC_WRITE, 0, None,
            OPEN_EXISTING, FILE_FLAG_OVERLAPPED, None,
        )
        if h_pipe != INVALID_HANDLE_VALUE:
            break
        err = ctypes.get_last_error()
        remain = int((deadline - time.monotonic()) * 1000)
        if err != ERROR_PIPE_BUSY or remain <= 0:
            raise PipeRpcError(f"Failed to connect to pipe '{pipe_name}' (winerr={err})", is_target=True)
        kernel32.WaitNamedPipeW(pipe_name, min(remain, 100))

    h_event = kernel32.CreateEventW(None, True, False, None)
    if not h_event:
        kernel32.CloseHandle(h_pipe)
        raise PipeRpcError("CreateEventW failed")

    def remain_ms() -> int:
        ms = int((deadline - time.monotonic()) * 1000)
        if ms <= 0:
            raise PipeRpcError(f"Pipe RPC timed out after {timeout_ms}ms", is_timeout=True)
        return ms

    def write_exact(data: bytes) -> None:
        buf = (ctypes.c_char * len(data)).from_buffer_copy(data)
        offset = 0
        total = len(data)
        while offset < total:
            kernel32.ResetEvent(h_event)
            ov = _OVERLAPPED()
            ov.hEvent = h_event
            written = wintypes.DWORD(0)
            ptr = ctypes.byref(buf, offset)
            ok = kernel32.WriteFile(h_pipe, ptr, total - offset, ctypes.byref(written), ctypes.byref(ov))
            if not ok:
                err = ctypes.get_last_error()
                if err != ERROR_IO_PENDING:
                    raise PipeRpcError(f"WriteFile failed (winerr={err})")
                wr = kernel32.WaitForSingleObject(h_event, remain_ms())
                if wr != WAIT_OBJECT_0:
                    kernel32.CancelIoEx(h_pipe, ctypes.byref(ov))
                    kernel32.GetOverlappedResult(h_pipe, ctypes.byref(ov), ctypes.byref(written), True)
                    raise PipeRpcError(f"Pipe write timed out after {timeout_ms}ms", is_timeout=True)
                if not kernel32.GetOverlappedResult(h_pipe, ctypes.byref(ov), ctypes.byref(written), False):
                    raise PipeRpcError("GetOverlappedResult failed on write")
            if written.value == 0:
                raise PipeRpcError("Pipe closed during write")
            offset += written.value

    def read_exact(length: int) -> bytes:
        buf = ctypes.create_string_buffer(length)
        offset = 0
        while offset < length:
            kernel32.ResetEvent(h_event)
            ov = _OVERLAPPED()
            ov.hEvent = h_event
            nread = wintypes.DWORD(0)
            ptr = ctypes.byref(buf, offset)
            ok = kernel32.ReadFile(h_pipe, ptr, length - offset, ctypes.byref(nread), ctypes.byref(ov))
            if not ok:
                err = ctypes.get_last_error()
                if err != ERROR_IO_PENDING:
                    raise PipeRpcError(f"ReadFile failed (winerr={err})")
                wr = kernel32.WaitForSingleObject(h_event, remain_ms())
                if wr != WAIT_OBJECT_0:
                    kernel32.CancelIoEx(h_pipe, ctypes.byref(ov))
                    kernel32.GetOverlappedResult(h_pipe, ctypes.byref(ov), ctypes.byref(nread), True)
                    raise PipeRpcError(f"Pipe read timed out after {timeout_ms}ms", is_timeout=True)
                if not kernel32.GetOverlappedResult(h_pipe, ctypes.byref(ov), ctypes.byref(nread), False):
                    raise PipeRpcError("GetOverlappedResult failed on read")
            if nread.value == 0:
                raise PipeRpcError("Pipe closed before response completed")
            offset += nread.value
        return buf.raw

    try:
        frame = struct.pack("<I", len(payload)) + payload
        write_exact(frame)
        header = read_exact(4)
        (resp_len,) = struct.unpack("<I", header)
        if resp_len == 0 or resp_len > MAX_MESSAGE_BYTES:
            raise PipeRpcError(f"Invalid response length: {resp_len}")
        return read_exact(resp_len)
    finally:
        kernel32.CloseHandle(h_event)
        kernel32.CloseHandle(h_pipe)


def rpc_call(pipe_name: str, method: str, params: dict[str, Any], timeout_ms: int) -> dict[str, Any]:
    req = {
        "jsonrpc": "2.0",
        "id": 1,
        "method": method,
        "params": params,
        "timeoutMs": timeout_ms,
    }
    try:
        raw_req = json.dumps(req, ensure_ascii=False).encode("utf-8")
    except UnicodeEncodeError as exc:
        raise ValueError(f"Invalid UTF-8 / unpaired surrogate in JSON arguments: {exc}") from exc
    # Client socket/pipe timeout slightly exceeds server execution timeout so server returns structured E_CMD_TIMEOUT.
    raw_resp = _win_pipe_rpc(pipe_name, raw_req, timeout_ms + 1000)
    resp = json.loads(raw_resp.decode("utf-8"))
    if not isinstance(resp, dict):
        raise PipeRpcError("Malformed JSON-RPC response")
    return resp


def discover_instances(prune_stale: bool = True) -> list[dict[str, Any]]:
    inst_dir = resolve_instance_dir()
    if not inst_dir.is_dir():
        return []
    live: list[dict[str, Any]] = []
    for path in sorted(inst_dir.glob("inst-*.json")):
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except Exception:
            if prune_stale:
                path.unlink(missing_ok=True)
            continue
        pid = int(data.get("pid", 0))
        pipe_name = str(data.get("pipeName", ""))
        if not pid or not pipe_name or not is_pid_alive_windows(pid):
            if prune_stale:
                path.unlink(missing_ok=True)
            continue
        try:
            resp = rpc_call(pipe_name, "meta.info", {}, 1500)
            if "result" in resp and isinstance(resp["result"], dict):
                merged = dict(data)
                merged.update(resp["result"])
                merged["instanceFile"] = str(path)
                live.append(merged)
                continue
        except Exception:
            pass
        if prune_stale and not is_pid_alive_windows(pid):
            path.unlink(missing_ok=True)
    return live


def select_target(pid: int | None, role: str | None, project: str | None, pipe: str | None) -> dict[str, Any]:
    if pipe:
        return {"pid": pid or 0, "pipeName": pipe, "role": role or "", "projectRoot": project or ""}
    instances = discover_instances(prune_stale=True)
    filtered = instances
    if pid is not None:
        filtered = [i for i in filtered if int(i.get("pid", 0)) == pid]
    if role:
        filtered = [i for i in filtered if str(i.get("role", "")).lower() == role.lower()]
    if project:
        norm = os.path.normcase(os.path.normpath(os.path.abspath(project)))
        proj_leaf = os.path.normcase(os.path.basename(os.path.normpath(project)))
        filtered = [
            i for i in filtered
            if (
                str(i.get("projectRoot", ""))
                and (
                    os.path.normcase(os.path.normpath(os.path.abspath(str(i.get("projectRoot", ""))))) == norm
                    or (
                        os.sep not in project
                        and "/" not in project
                        and os.path.normcase(os.path.basename(os.path.normpath(str(i.get("projectRoot", ""))))) == proj_leaf
                    )
                )
            )
        ]
    if not filtered:
        raise PipeRpcError("No matching running CascadedEngine instance found", is_target=True)
    if len(filtered) > 1:
        summary = ", ".join(f"pid={i.get('pid')} role={i.get('role')} project={i.get('projectRoot')}" for i in filtered)
        raise PipeRpcError(
            f"Multiple running instances match ({summary}); specify --pid, --role, or --project",
            is_target=True,
        )
    return filtered[0]


def coerce_arg_value(raw: str, param_type: str) -> Any:
    if param_type == "string":
        return raw
    if param_type == "bool":
        low = raw.lower()
        if low in ("true", "1", "yes", "on"):
            return True
        if low in ("false", "0", "no", "off"):
            return False
        raise ValueError(f"Expected boolean value, got '{raw}'")
    if param_type == "int64":
        return int(raw, 10)
    if param_type == "double":
        return float(raw)
    if param_type == "json":
        try:
            return json.loads(raw)
        except json.JSONDecodeError:
            return raw
    return raw


def parse_and_validate_call_args(
    describe_result: dict[str, Any],
    kv_args: list[str],
    json_args: str | None,
    json_file: str | None,
) -> dict[str, Any]:
    params_meta = {
        str(p["name"]): p
        for p in describe_result.get("params", [])
        if isinstance(p, dict) and "name" in p
    }
    merged: dict[str, Any] = {}
    if json_file:
        text = Path(json_file).read_text(encoding="utf-8")
        obj = json.loads(text)
        if not isinstance(obj, dict):
            raise ValueError("--json-file must contain a JSON object")
        merged.update(obj)
    if json_args:
        obj = json.loads(json_args)
        if not isinstance(obj, dict):
            raise ValueError("--json-args must be a JSON object")
        merged.update(obj)
    for item in kv_args:
        if "=" not in item:
            raise ValueError(f"Invalid --arg '{item}' (expected key=value)")
        k, v = item.split("=", 1)
        if not k:
            raise ValueError(f"Empty key in --arg '{item}'")
        meta = params_meta.get(k)
        if meta is not None:
            merged[k] = coerce_arg_value(v, str(meta.get("type", "string")))
        else:
            try:
                merged[k] = json.loads(v)
            except json.JSONDecodeError:
                merged[k] = v

    # Validate required parameters and types dynamically against meta.describe
    for pname, meta in params_meta.items():
        if meta.get("required") and pname not in merged:
            raise ValueError(f"Missing required parameter '{pname}' ({meta.get('type', 'string')})")
        if pname in merged:
            ptype = str(meta.get("type", "string"))
            val = merged[pname]
            if ptype == "bool" and not isinstance(val, bool):
                raise ValueError(f"Parameter '{pname}' must be bool")
            if ptype == "int64" and (isinstance(val, bool) or not isinstance(val, int)):
                raise ValueError(f"Parameter '{pname}' must be int64")
            if ptype == "double" and (isinstance(val, bool) or not isinstance(val, (int, float))):
                raise ValueError(f"Parameter '{pname}' must be double")
            if ptype == "string" and not isinstance(val, str):
                raise ValueError(f"Parameter '{pname}' must be string")
    return merged


def emit_error(as_json: bool, code: str, message: str, exit_code: int) -> int:
    if as_json:
        print(json.dumps({"ok": False, "errorCode": code, "errorMessage": message}, ensure_ascii=False))
    else:
        print(f"ERROR [{code}]: {message}", file=sys.stderr)
    return exit_code


def handle_rpc_error(resp: dict[str, Any], as_json: bool) -> int:
    err = resp.get("error", {})
    msg = str(err.get("message", "Command failed"))
    data = err.get("data", {}) if isinstance(err, dict) else {}
    code = str(data.get("errorCode", "E_CMD_FAILED")) if isinstance(data, dict) else "E_CMD_FAILED"
    rc = EXIT_TIMEOUT if code == "E_CMD_TIMEOUT" else EXIT_COMMAND_ERROR
    if code == "E_CMD_INVALID_ARGS":
        rc = EXIT_USAGE
    return emit_error(as_json, code, msg, rc)


def add_target_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--pid", type=int, default=None, help="Target running instance PID")
    parser.add_argument("--role", default=None, help="Target instance role (editor or player)")
    parser.add_argument("--project", default=None, help="Target project root path or folder name")
    parser.add_argument("--pipe", default=None, help="Explicit Windows Named Pipe path")
    parser.add_argument("--timeout-ms", type=int, default=5000, help="RPC timeout in milliseconds (default: 5000)")
    parser.add_argument("--json", action="store_true", help="Emit machine-readable JSON output")


def cmd_ps(args: argparse.Namespace) -> int:
    instances = discover_instances(prune_stale=True)
    if args.json:
        print(json.dumps({"ok": True, "instances": instances}, ensure_ascii=False, indent=2))
        return EXIT_OK
    if not instances:
        print("No running CascadedEngine instances found.")
        return EXIT_OK
    print(f"{'PID':<8} {'ROLE':<8} {'BACKEND':<8} {'PROJECT'}")
    for inst in instances:
        print(f"{inst.get('pid', ''):<8} {inst.get('role', ''):<8} {inst.get('backend', ''):<8} {inst.get('projectRoot', '')}")
    return EXIT_OK


def validate_timeout_ms(args: argparse.Namespace) -> str | None:
    if hasattr(args, "timeout_ms") and args.timeout_ms is not None and args.timeout_ms <= 0:
        return "Parameter '--timeout-ms' must be > 0"
    return None


def cmd_list(args: argparse.Namespace) -> int:
    err = validate_timeout_ms(args)
    if err:
        return emit_error(args.json, "E_CMD_INVALID_ARGS", err, EXIT_USAGE)
    try:
        target = select_target(args.pid, args.role, args.project, args.pipe)
        resp = rpc_call(target["pipeName"], "meta.list", {"prefix": args.prefix or ""}, args.timeout_ms)
    except ValueError as exc:
        return emit_error(args.json, "E_CMD_INVALID_ARGS", str(exc), EXIT_USAGE)
    except PipeRpcError as exc:
        rc = EXIT_TIMEOUT if exc.is_timeout else (EXIT_TARGET if exc.is_target else EXIT_COMMAND_ERROR)
        return emit_error(args.json, "E_TIMEOUT" if exc.is_timeout else "E_TARGET", str(exc), rc)
    if "error" in resp:
        return handle_rpc_error(resp, args.json)
    result = resp.get("result", {})
    if args.json:
        print(json.dumps({"ok": True, "target": {"pid": target.get("pid"), "role": target.get("role")}, **result}, ensure_ascii=False, indent=2))
        return EXIT_OK
    for item in result.get("commands", []):
        print(f"{item.get('name', ''):<28} [{item.get('source', '')}/{item.get('thread', '')}]  {item.get('description', '')}")
    return EXIT_OK


def cmd_describe(args: argparse.Namespace) -> int:
    err = validate_timeout_ms(args)
    if err:
        return emit_error(args.json, "E_CMD_INVALID_ARGS", err, EXIT_USAGE)
    try:
        target = select_target(args.pid, args.role, args.project, args.pipe)
        resp = rpc_call(target["pipeName"], "meta.describe", {"name": args.name}, args.timeout_ms)
    except ValueError as exc:
        return emit_error(args.json, "E_CMD_INVALID_ARGS", str(exc), EXIT_USAGE)
    except PipeRpcError as exc:
        rc = EXIT_TIMEOUT if exc.is_timeout else (EXIT_TARGET if exc.is_target else EXIT_COMMAND_ERROR)
        return emit_error(args.json, "E_TIMEOUT" if exc.is_timeout else "E_TARGET", str(exc), rc)
    if "error" in resp:
        return handle_rpc_error(resp, args.json)
    result = resp.get("result", {})
    if args.json:
        print(json.dumps({"ok": True, **result}, ensure_ascii=False, indent=2))
        return EXIT_OK
    print(f"Command : {result.get('name')}")
    print(f"Desc    : {result.get('description')}")
    print(f"Thread  : {result.get('thread')} | Source: {result.get('source')} | Flags: {', '.join(result.get('flags', []))}")
    params = result.get("params", [])
    if params:
        print("Params  :")
        for p in params:
            req = "required" if p.get("required") else "optional"
            print(f"  - {p.get('name')} ({p.get('type')}, {req}): {p.get('description', '')}")
    else:
        print("Params  : (none)")
    return EXIT_OK


def cmd_call(args: argparse.Namespace) -> int:
    err = validate_timeout_ms(args)
    if err:
        return emit_error(args.json, "E_CMD_INVALID_ARGS", err, EXIT_USAGE)
    try:
        target = select_target(args.pid, args.role, args.project, args.pipe)
        desc_resp = rpc_call(target["pipeName"], "meta.describe", {"name": args.name}, min(args.timeout_ms, 5000))
    except ValueError as exc:
        return emit_error(args.json, "E_CMD_INVALID_ARGS", str(exc), EXIT_USAGE)
    except PipeRpcError as exc:
        rc = EXIT_TIMEOUT if exc.is_timeout else (EXIT_TARGET if exc.is_target else EXIT_COMMAND_ERROR)
        return emit_error(args.json, "E_TIMEOUT" if exc.is_timeout else "E_TARGET", str(exc), rc)
    if "error" in desc_resp:
        return handle_rpc_error(desc_resp, args.json)

    try:
        validated_params = parse_and_validate_call_args(
            desc_resp.get("result", {}), args.arg, args.json_args, args.json_file
        )
    except Exception as exc:
        return emit_error(args.json, "E_CMD_INVALID_ARGS", str(exc), EXIT_USAGE)

    try:
        resp = rpc_call(target["pipeName"], args.name, validated_params, args.timeout_ms)
    except ValueError as exc:
        return emit_error(args.json, "E_CMD_INVALID_ARGS", str(exc), EXIT_USAGE)
    except PipeRpcError as exc:
        rc = EXIT_TIMEOUT if exc.is_timeout else (EXIT_TARGET if exc.is_target else EXIT_COMMAND_ERROR)
        return emit_error(args.json, "E_CMD_TIMEOUT" if exc.is_timeout else "E_TARGET", str(exc), rc)
    if "error" in resp:
        return handle_rpc_error(resp, args.json)

    result = resp.get("result", {})
    if args.json:
        print(json.dumps({"ok": True, "command": args.name, "result": result}, ensure_ascii=False, indent=2))
    else:
        print(json.dumps(result, ensure_ascii=False, indent=2))
    return EXIT_OK


def print_top_help(offline_groups: dict[str, dict[str, Any]]) -> None:
    print("CascadedEngine Unified CLI (cascaded)")
    print("\nOnline commands (dynamic introspection via Named Pipe JSON-RPC 2.0):")
    print("  ps                          List live CascadedEditor / CascadedPlayer instances")
    print("  list [--prefix P]           List all commands dynamically registered in target instance")
    print("  describe <name>             Inspect parameter schema, flags, and thread affinity")
    print("  call <name> [options]       Validate args against schema and invoke command")
    print("\nOffline tool groups (mounted from cli_manifest.json):")
    for group_name, meta in sorted(offline_groups.items()):
        print(f"  {group_name:<27} {meta['description']}")
    print("\nRun `cascaded <command> --help` for detailed usage.")


def main(argv: list[str] | None = None) -> int:
    raw_argv = list(sys.argv[1:] if argv is None else argv)
    offline_groups = load_offline_manifest()

    if not raw_argv or raw_argv[0] in ("-h", "--help"):
        print_top_help(offline_groups)
        return EXIT_OK

    first = raw_argv[0]
    if first in offline_groups:
        script_path = offline_groups[first]["script"]
        proc = subprocess.run([sys.executable, "-B", str(script_path), *raw_argv[1:]])
        return proc.returncode

    parser = argparse.ArgumentParser(prog="cascaded", add_help=True)
    sub = parser.add_subparsers(dest="subcmd")

    p_ps = sub.add_parser("ps", help="List running CascadedEngine instances")
    p_ps.add_argument("--json", action="store_true", help="Emit JSON output")
    p_ps.set_defaults(func=cmd_ps)

    p_list = sub.add_parser("list", help="List dynamically registered commands")
    add_target_args(p_list)
    p_list.add_argument("--prefix", default="", help="Optional command prefix filter")
    p_list.set_defaults(func=cmd_list)

    p_desc = sub.add_parser("describe", help="Describe command schema")
    p_desc.add_argument("name", help="Exact command name")
    add_target_args(p_desc)
    p_desc.set_defaults(func=cmd_describe)

    p_call = sub.add_parser("call", help="Invoke a command on a running instance")
    p_call.add_argument("name", help="Exact command name")
    p_call.add_argument("--arg", action="append", default=[], help="Typed key=value parameter (repeatable)")
    p_call.add_argument("--json-args", default=None, help="JSON object string of command arguments")
    p_call.add_argument("--json-file", default=None, help="Path to UTF-8 JSON file of command arguments")
    add_target_args(p_call)
    p_call.set_defaults(func=cmd_call)

    args = parser.parse_args(raw_argv)
    if not hasattr(args, "func"):
        print_top_help(offline_groups)
        return EXIT_USAGE
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
