#!/usr/bin/env python3
"""Reference content-addressed artifact cache (DDC) HTTP server for CascadedEngine (ASSET-06).

Pure Python stdlib (ThreadingHTTPServer), zero third-party dependencies, staged into the
read-only Engine SDK under ``sdk/tools/artifact_cache_server.py``.

Routes
------
- ``GET  /healthz``                         -> 200 JSON {"status":"ok","readOnly":...,"maxBytes":...}
- ``GET  /v1/artifacts/<platform>/<guid>/<importHash>``   -> 200 bytes + X-Content-SHA256 / Content-Length
- ``HEAD /v1/artifacts/<platform>/<guid>/<importHash>``   -> 200/404 + Content-Length / X-Content-SHA256
- ``PUT  /v1/artifacts/<platform>/<guid>/<importHash>``   -> 200 (created or idempotent same-content)
                                                              409 Conflict when the key already holds
                                                              different content (anti-poisoning)
                                                              400 on X-Content-SHA256 mismatch / bad key
                                                              401 unauthorized (when --token-env is set)
                                                              403 read-only (--read-only)
                                                              413 payload too large (--max-bytes)

Storage layout (identical to FileSystemArtifactCache and ``cascaded_project.py --cache-dir``, so a
shared folder cache can be served directly):
  <storage-dir>/<platform>/<guid>/<importHash>

Authentication: ``--token-env <VAR>`` reads the bearer token from environment variable <VAR>
(constant-time ``hmac.compare_digest``); the token is never logged.
"""
from __future__ import annotations

import argparse
import hashlib
import hmac
import json
import os
import re
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ARTIFACT_ROUTE = re.compile(
    r"^/v1/artifacts/([a-z0-9_-]{1,32})/"
    r"([0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12})/"
    r"([0-9a-f]{64})$"
)
HEX64_LOWER = re.compile(r"^[0-9a-f]{64}$")
CHUNK_SIZE = 1024 * 1024
DRAIN_CAP = 8 * 1024 * 1024
DEFAULT_MAX_BYTES = 512 * 1024 * 1024
FILE_ATTRIBUTE_REPARSE_POINT = 0x400


class ServerConfig:
    storage_dir: Path
    read_only: bool
    max_bytes: int
    token: str | None
    quiet: bool


CONFIG = ServerConfig()


def _is_reparse(path: Path) -> bool:
    try:
        st = os.lstat(str(path))
    except OSError:
        return False
    if os.path.islink(str(path)):
        return True
    attrs = getattr(st, "st_file_attributes", 0)
    return bool(attrs & FILE_ATTRIBUTE_REPARSE_POINT)


def _relative_to_storage(path: Path) -> Path | None:
    """Return the storage-relative path when every existing component is a plain dir/file."""
    try:
        rel = path.relative_to(CONFIG.storage_dir)
    except ValueError:
        return None
    cur = CONFIG.storage_dir
    if _is_reparse(cur):
        return None
    for seg in rel.parts:
        cur = cur / seg
        if os.path.lexists(str(cur)) and _is_reparse(cur):
            return None
    return rel


def _object_path(platform: str, guid: str, import_hash: str) -> Path:
    return CONFIG.storage_dir / platform / guid / import_hash


def _sha256_file(path: Path) -> tuple[str, int]:
    digest = hashlib.sha256()
    size = 0
    with path.open("rb") as fh:
        while True:
            chunk = fh.read(CHUNK_SIZE)
            if not chunk:
                break
            digest.update(chunk)
            size += len(chunk)
    return digest.hexdigest(), size


class ArtifactCacheHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "CascadedArtifactCache/1"
    sys_version = ""

    # -- helpers -----------------------------------------------------------
    def log_message(self, fmt: str, *args) -> None:  # noqa: D401
        if CONFIG.quiet:
            return
        sys.stderr.write("[artifact-cache] %s - %s\n" % (self.address_string(), fmt % args))

    def _drain_body(self, limit: int) -> None:
        """Discard up to ``limit`` unread request-body bytes so clients can read an error response cleanly."""
        remaining = max(0, min(limit, DRAIN_CAP))
        while remaining > 0:
            try:
                chunk = self.rfile.read(min(65536, remaining))
            except OSError:
                return
            if not chunk:
                return
            remaining -= len(chunk)

    def _drain_declared_body(self) -> None:
        raw_len = self.headers.get("Content-Length")
        if raw_len is None:
            return
        try:
            declared = int(raw_len)
        except ValueError:
            return
        if declared > 0:
            self._drain_body(declared)

    def _send_json(self, status: int, payload: dict, extra_headers: dict[str, str] | None = None,
                   close: bool = False) -> None:
        body = (json.dumps(payload, ensure_ascii=False) + "\n").encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        if extra_headers:
            for key, value in extra_headers.items():
                self.send_header(key, value)
        if close:
            self.send_header("Connection", "close")
            self.close_connection = True
        self.end_headers()
        if self.command != "HEAD":
            try:
                self.wfile.write(body)
            except (BrokenPipeError, ConnectionResetError):
                pass

    def _check_auth(self) -> bool:
        if CONFIG.token is None:
            return True
        provided = self.headers.get("Authorization", "")
        expected = "Bearer " + CONFIG.token
        if not hmac.compare_digest(provided.encode("utf-8"), expected.encode("utf-8")):
            self._drain_declared_body()
            self._send_json(401, {"error": "unauthorized", "code": "E_ARTIFACT_CACHE_UNAUTHORIZED"},
                            extra_headers={"WWW-Authenticate": 'Bearer realm="artifact-cache"'})
            return False
        return True

    def _resolve_route(self) -> tuple[str, str, str] | None:
        raw_path = self.path.split("?", 1)[0]
        m = ARTIFACT_ROUTE.match(raw_path)
        if not m:
            return None
        return m.group(1), m.group(2), m.group(3)

    def _healthz(self) -> None:
        self._send_json(200, {
            "status": "ok",
            "readOnly": CONFIG.read_only,
            "maxBytes": CONFIG.max_bytes,
        })

    # -- HTTP verbs --------------------------------------------------------
    def do_GET(self) -> None:
        self._handle_read(send_body=True)

    def do_HEAD(self) -> None:
        self._handle_read(send_body=False)

    def _handle_read(self, send_body: bool) -> None:
        raw_path = self.path.split("?", 1)[0]
        if raw_path == "/healthz":
            self._healthz()
            return
        parts = self._resolve_route()
        if parts is None:
            if raw_path.startswith("/v1/artifacts/"):
                self._send_json(400, {"error": "bad artifact key", "code": "E_ARTIFACT_CACHE_BAD_KEY"})
            else:
                self._send_json(404, {"error": "not found"})
            return
        if not self._check_auth():
            return
        target = _object_path(*parts)
        if _relative_to_storage(target) is None:
            self._send_json(500, {"error": "unsafe storage path"})
            return
        if not target.is_file():
            self._send_json(404, {"error": "not found", "code": "E_ARTIFACT_CACHE_MISS"})
            return
        try:
            digest, size = _sha256_file(target)
        except OSError:
            self._send_json(500, {"error": "storage read failure"})
            return
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(size))
        self.send_header("X-Content-SHA256", digest)
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        if not send_body:
            return
        try:
            with target.open("rb") as fh:
                while True:
                    chunk = fh.read(CHUNK_SIZE)
                    if not chunk:
                        break
                    self.wfile.write(chunk)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def do_PUT(self) -> None:
        raw_path = self.path.split("?", 1)[0]
        if raw_path == "/healthz":
            self._send_json(405, {"error": "method not allowed"}, extra_headers={"Allow": "GET, HEAD"})
            return
        parts = self._resolve_route()
        if parts is None:
            if self.command == "PUT":
                self._drain_declared_body()
            if raw_path.startswith("/v1/artifacts/"):
                self._send_json(400, {"error": "bad artifact key", "code": "E_ARTIFACT_CACHE_BAD_KEY"})
            else:
                self._send_json(404, {"error": "not found"})
            return
        if not self._check_auth():
            return
        if CONFIG.read_only:
            self._drain_declared_body()
            self._send_json(403, {"error": "read-only cache", "code": "E_ARTIFACT_CACHE_READONLY"}, close=True)
            return
        declared_sha = (self.headers.get("X-Content-SHA256") or "").strip()
        if not HEX64_LOWER.match(declared_sha):
            self._drain_declared_body()
            self._send_json(400, {"error": "missing or invalid X-Content-SHA256 header",
                                  "code": "E_ARTIFACT_CACHE_BAD_DIGEST"}, close=True)
            return
        raw_len = self.headers.get("Content-Length")
        if raw_len is None:
            self._send_json(411, {"error": "Content-Length required"}, close=True)
            return
        try:
            content_length = int(raw_len)
        except ValueError:
            self._send_json(400, {"error": "invalid Content-Length"}, close=True)
            return
        if content_length < 0:
            self._send_json(400, {"error": "negative Content-Length"}, close=True)
            return
        if content_length > CONFIG.max_bytes:
            # Drain a bounded prefix so well-behaved clients (HttpClient/urllib) can read the 413 cleanly.
            self._drain_body(content_length)
            self._send_json(413, {"error": "payload too large", "code": "E_ARTIFACT_CACHE_TOO_LARGE",
                                  "maxBytes": CONFIG.max_bytes}, close=True)
            return

        target = _object_path(*parts)
        if _relative_to_storage(target) is None:
            self._send_json(500, {"error": "unsafe storage path"}, close=True)
            return

        try:
            target.parent.mkdir(parents=True, exist_ok=True)
        except OSError:
            self._send_json(500, {"error": "cannot create storage directory"}, close=True)
            return
        if _is_reparse(target.parent):
            self._send_json(500, {"error": "unsafe storage path"}, close=True)
            return

        tmp_name = f".tmp-{os.getpid()}-{threading.get_ident()}-{os.urandom(6).hex()}"
        tmp_path = target.parent / tmp_name
        digest = hashlib.sha256()
        received = 0
        too_large = False
        try:
            with tmp_path.open("wb") as fh:
                remaining = content_length
                while remaining > 0:
                    chunk = self.rfile.read(min(CHUNK_SIZE, remaining))
                    if not chunk:
                        break
                    remaining -= len(chunk)
                    received += len(chunk)
                    if received > CONFIG.max_bytes:
                        too_large = True
                        break
                    digest.update(chunk)
                    fh.write(chunk)
                if not too_large:
                    fh.flush()
                    os.fsync(fh.fileno())
            if too_large:
                self._discard(tmp_path)
                self._drain_body(content_length - received)
                self._send_json(413, {"error": "payload too large", "code": "E_ARTIFACT_CACHE_TOO_LARGE",
                                      "maxBytes": CONFIG.max_bytes}, close=True)
                return
            if received != content_length:
                self._discard(tmp_path)
                self._send_json(400, {"error": "incomplete request body"}, close=True)
                return
            actual_sha = digest.hexdigest()
            if not hmac.compare_digest(actual_sha, declared_sha):
                self._discard(tmp_path)
                self._send_json(400, {
                    "error": "X-Content-SHA256 mismatch",
                    "code": "E_ARTIFACT_CACHE_DIGEST_MISMATCH",
                    "actualSha256": actual_sha,
                }, close=True)
                return

            commit_lock = getattr(self.server, "write_lock", _DEFAULT_WRITE_LOCK)
            response_code = 200
            response_payload: dict[str, object] = {}
            response_close = False
            with commit_lock:
                if _is_reparse(target.parent) or (os.path.lexists(str(target)) and _is_reparse(target)):
                    self._discard(tmp_path)
                    response_code = 500
                    response_payload = {"error": "unsafe storage path"}
                    response_close = True
                elif os.path.lexists(str(target)):
                    if not target.is_file():
                        self._discard(tmp_path)
                        response_code = 500
                        response_payload = {"error": "unsafe storage path"}
                        response_close = True
                    else:
                        try:
                            existing_sha, existing_size = _sha256_file(target)
                        except OSError:
                            self._discard(tmp_path)
                            response_code = 500
                            response_payload = {"error": "storage read failure"}
                            response_close = True
                        else:
                            self._discard(tmp_path)
                            if existing_sha == actual_sha and existing_size == received:
                                response_code = 200
                                response_payload = {
                                    "status": "unchanged",
                                    "sha256": actual_sha,
                                    "sizeBytes": received,
                                }
                            else:
                                # Same key, different content: refuse to overwrite (anti cache poisoning).
                                response_code = 409
                                response_payload = {
                                    "error": "conflicting content for existing key",
                                    "code": "E_ARTIFACT_CACHE_CONFLICT",
                                    "existingSha256": existing_sha,
                                }
                                response_close = True
                else:
                    os.replace(str(tmp_path), str(target))
                    response_code = 200
                    response_payload = {
                        "status": "stored",
                        "sha256": actual_sha,
                        "sizeBytes": received,
                    }
            self._send_json(response_code, response_payload, close=response_close)
        except (BrokenPipeError, ConnectionResetError):
            self._discard(tmp_path)
            self.close_connection = True
        except OSError as exc:
            self._discard(tmp_path)
            self._send_json(500, {"error": f"storage write failure: {exc}"}, close=True)

    @staticmethod
    def _discard(path: Path) -> None:
        try:
            if os.path.lexists(str(path)):
                os.unlink(str(path))
        except OSError:
            pass

    def do_POST(self) -> None:
        self._send_json(405, {"error": "method not allowed"}, extra_headers={"Allow": "GET, HEAD, PUT"})

    def do_DELETE(self) -> None:
        self._send_json(405, {"error": "method not allowed"}, extra_headers={"Allow": "GET, HEAD, PUT"})

    def do_PATCH(self) -> None:
        self._send_json(405, {"error": "method not allowed"}, extra_headers={"Allow": "GET, HEAD, PUT"})


_DEFAULT_WRITE_LOCK = threading.Lock()


class ArtifactCacheHttpServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, *args, **kwargs):
        super().__init__(*args, **kwargs)
        self.write_lock = threading.Lock()


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Reference CascadedEngine artifact cache (DDC) HTTP server (stdlib only)."
    )
    parser.add_argument("--storage-dir", required=True, help="Cache storage root directory (created if missing)")
    parser.add_argument("--host", default="127.0.0.1", help="Bind address (default 127.0.0.1)")
    parser.add_argument("--port", type=int, default=8787, help="Bind port (0 = ephemeral, printed when ready)")
    parser.add_argument(
        "--token-env",
        default=None,
        help="Environment variable NAME holding the bearer token; unset/empty value is a startup error",
    )
    parser.add_argument("--read-only", action="store_true", help="Reject PUT with 403")
    parser.add_argument("--max-bytes", type=int, default=DEFAULT_MAX_BYTES, help="Maximum object size in bytes (413)")
    parser.add_argument("--quiet", action="store_true", help="Suppress per-request stderr logging")
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.max_bytes <= 0:
        print("ERROR: --max-bytes must be positive", file=sys.stderr)
        return 2
    if args.port < 0 or args.port > 65535:
        print("ERROR: --port must be within 0..65535", file=sys.stderr)
        return 2

    token = None
    if args.token_env:
        value = os.environ.get(args.token_env, "")
        if not value:
            print(
                f"ERROR: --token-env '{args.token_env}' is set but environment variable is missing or empty",
                file=sys.stderr,
            )
            return 2
        token = value

    storage_dir = Path(args.storage_dir).resolve()
    if _is_reparse(storage_dir):
        print(f"ERROR: --storage-dir must not be a symlink/reparse point: {storage_dir}", file=sys.stderr)
        return 2
    try:
        storage_dir.mkdir(parents=True, exist_ok=True)
    except OSError as exc:
        print(f"ERROR: cannot create --storage-dir '{storage_dir}': {exc}", file=sys.stderr)
        return 2
    if not storage_dir.is_dir():
        print(f"ERROR: --storage-dir is not a directory: {storage_dir}", file=sys.stderr)
        return 2

    CONFIG.storage_dir = storage_dir
    CONFIG.read_only = bool(args.read_only)
    CONFIG.max_bytes = int(args.max_bytes)
    CONFIG.token = token
    CONFIG.quiet = bool(args.quiet)

    try:
        server = ArtifactCacheHttpServer((args.host, args.port), ArtifactCacheHandler)
    except OSError as exc:
        print(f"ERROR: cannot bind {args.host}:{args.port} ({exc})", file=sys.stderr)
        return 2

    host, port = server.server_address[0], server.server_address[1]
    print(f"ARTIFACT_CACHE_SERVER_READY http://{host}:{port}", flush=True)
    print(
        f"ARTIFACT_CACHE_SERVER_CONFIG storage={storage_dir} readOnly={CONFIG.read_only} "
        f"maxBytes={CONFIG.max_bytes} auth={'bearer' if token else 'none'}",
        flush=True,
    )
    try:
        server.serve_forever(poll_interval=0.2)
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
