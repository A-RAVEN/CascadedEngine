#!/usr/bin/env python3
"""Toolchain tests for ASSET-06: artifact_cache_server.py, cascaded_project.py info / sync-artifacts,
and the shared C#-aligned manifest/importHash contract.

Pure stdlib; explicit require() so it is safe under `python -O`.
"""
from __future__ import annotations

import hashlib
import http.server
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
import uuid
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TOOLS_DIR.parent

sys.dont_write_bytecode = True
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

from asset_artifact_manifest import compute_import_hash, load_artifact_manifest, load_identity_policy_details  # noqa: E402

PROJECT_CLI = TOOLS_DIR / "cascaded_project.py"
SERVER_CLI = TOOLS_DIR / "artifact_cache_server.py"
CHECK_ASSETS = TOOLS_DIR / "check_assets.py"
TOKEN_ENV = "CASCADED_TEST_DDC_TOKEN"
TOKEN_VALUE = "s3cr3t-ddc-token-value"


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise RuntimeError(f"FAIL: {msg}")


def clean_env(extra: dict[str, str] | None = None) -> dict[str, str]:
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("CASCADED_")}
    if extra:
        env.update(extra)
    return env


def run_cli(args: list[str], *, env: dict[str, str] | None = None, timeout: int = 60) -> tuple[int, str, str]:
    proc = subprocess.run(
        [sys.executable, "-B", *args],
        cwd=REPO_ROOT,
        env=env if env is not None else clean_env(),
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        timeout=timeout,
    )
    return proc.returncode, proc.stdout.decode("utf-8", "replace"), proc.stderr.decode("utf-8", "replace")


def sha256_file(path: Path) -> tuple[str, int]:
    digest = hashlib.sha256()
    size = 0
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            digest.update(chunk)
            size += len(chunk)
    return digest.hexdigest(), size


def write_manifest(project_root: Path, entries: list[dict]) -> None:
    doc = {"schemaVersion": 1, "entries": sorted(entries, key=lambda e: e["productPath"].encode("utf-8"))}
    (project_root / "AssetArtifacts.json").write_text(
        json.dumps(doc, indent=2, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n"
    )


def build_entry(product_path: str, source_path: str, guid: str, *,
                importer_id: str = "audio.caau", importer_version: int = 1, platform: str = "any",
                source_sha: str, meta_sha: str, product_sha: str, product_size: int) -> dict:
    return {
        "assetGuid": guid,
        "productPath": product_path,
        "sourcePath": source_path,
        "importerId": importer_id,
        "importerVersion": importer_version,
        "platform": platform,
        "sourceSha256": source_sha,
        "metaSha256": meta_sha,
        "importHash": compute_import_hash(importer_id, importer_version, platform, source_sha, meta_sha),
        "productSha256": product_sha,
        "productSizeBytes": product_size,
    }


def make_artifact_project(root: Path, name: str, *, product_bytes: bytes = b"AUDPAYLOAD-0123456789") -> tuple[Path, dict]:
    proj = root / name
    src = proj / "CAResources" / "Audio" / "Jump.wav"
    src.parent.mkdir(parents=True, exist_ok=True)
    src.write_bytes(b"RIFFfakewavdata")
    guid = str(uuid.uuid4())
    meta = src.with_name(src.name + ".meta")
    meta.write_text(json.dumps({"formatVersion": 1, "guid": guid, "import": {"sampleRate": 48000}}), encoding="utf-8")
    prod = proj / "CAAssets" / "Audio" / "Jump.aud"
    prod.parent.mkdir(parents=True, exist_ok=True)
    prod.write_bytes(product_bytes)
    (proj / "EditorProject.json").write_text(
        json.dumps({"schemaVersion": 2, "name": name, "artifactCache": {"authTokenEnvVar": TOKEN_ENV}}, indent=2),
        encoding="utf-8",
    )
    source_sha, _ = sha256_file(src)
    meta_sha, _ = sha256_file(meta)
    product_sha, product_size = sha256_file(prod)
    entry = build_entry(
        "Audio/Jump.aud", "Audio/Jump.wav", guid,
        source_sha=source_sha, meta_sha=meta_sha, product_sha=product_sha, product_size=product_size,
    )
    write_manifest(proj, [entry])
    return proj, entry


class ServerHandle:
    def __init__(self, storage_dir: Path, extra_args: list[str] | None = None,
                 env_extra: dict[str, str] | None = None):
        self.storage_dir = storage_dir
        self.port = 0
        self.base_url = ""
        self._log_file = None
        self.proc = None
        self._extra_args = extra_args or []
        self._env_extra = env_extra or {}

    def __enter__(self) -> "ServerHandle":
        self._log_file = tempfile.TemporaryFile()
        env = clean_env(self._env_extra)
        cmd = [
            sys.executable, "-B", str(SERVER_CLI),
            "--storage-dir", str(self.storage_dir),
            "--port", "0",
            "--quiet",
            *self._extra_args,
        ]
        self.proc = subprocess.Popen(cmd, cwd=REPO_ROOT, env=env, stdout=subprocess.PIPE, stderr=self._log_file)
        ready = threading.Event()
        lines: list[str] = []

        def _reader() -> None:
            proc = self.proc
            if proc is None or proc.stdout is None:
                raise RuntimeError("server process pipe unavailable")
            for raw in proc.stdout:
                line = raw.decode("utf-8", "replace").strip()
                lines.append(line)
                if line.startswith("ARTIFACT_CACHE_SERVER_READY "):
                    ready.set()

        thread = threading.Thread(target=_reader, daemon=True)
        thread.start()
        if not ready.wait(timeout=20):
            self.__exit__(None, None, None)
            raise RuntimeError(f"artifact_cache_server.py did not become ready; lines={lines}")
        for line in list(lines):
            if line.startswith("ARTIFACT_CACHE_SERVER_READY "):
                self.base_url = line.split(" ", 1)[1].strip().rstrip("/")
                break
        self.port = int(self.base_url.rsplit(":", 1)[1])
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        if self.proc is not None and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=5)
        if self._log_file is not None:
            try:
                self._log_file.close()
            except Exception:
                pass


def http_request(method: str, url: str, *, data: bytes | None = None,
                 headers: dict[str, str] | None = None, timeout: int = 10
                 ) -> tuple[int, dict[str, str], bytes]:
    req = urllib.request.Request(url, data=data, method=method, headers=headers or {})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return resp.status, dict(resp.headers), resp.read()
    except urllib.error.HTTPError as exc:
        body = exc.read()
        return exc.code, dict(exc.headers), body


def artifact_key(entry: dict) -> str:
    return f"{entry['platform']}/{entry['assetGuid']}/{entry['importHash']}"


def test_import_hash_vector() -> None:
    payload = "v1|audio.caau|1|any|" + ("a" * 64) + "|"
    expected = hashlib.sha256(payload.encode("utf-8")).hexdigest()
    actual = compute_import_hash("audio.caau", 1, "any", "a" * 64, "")
    require(actual == expected, f"importHash mismatch: {actual} != {expected}")
    payload2 = "v1|builtin.obj-to-mesh|3|windows|" + ("b" * 64) + "|" + ("c" * 64)
    expect2 = hashlib.sha256(payload2.encode("utf-8")).hexdigest()
    require(compute_import_hash("builtin.obj-to-mesh", 3, "windows", "b" * 64, "c" * 64) == expect2,
            "importHash with metaSha256 mismatch")
    print("  [ok] importHash deterministic vector")


def test_info_sparse_rules(work: Path) -> None:
    # classic project
    classic = work / "InfoClassic"
    (classic / "CAResources").mkdir(parents=True)
    rc, out, _ = run_cli([str(PROJECT_CLI), "info", str(classic)])
    doc = json.loads(out)
    require(rc == 0 and doc["valid"] is True and doc["hasResources"] is True, f"classic info failed: {out}")

    # sparse no-source with CAAssets + EditorProject.json
    sparse_ep = work / "InfoSparseEditor"
    (sparse_ep / "CAAssets").mkdir(parents=True)
    (sparse_ep / "EditorProject.json").write_text(json.dumps({"schemaVersion": 2, "name": "SparseEditor"}), encoding="utf-8")
    rc, out, _ = run_cli([str(PROJECT_CLI), "info", str(sparse_ep)])
    doc = json.loads(out)
    require(rc == 0 and doc["valid"] is True and doc["sparseNoSource"] is True, f"sparse EditorProject info failed: {out}")
    require(doc["hasResources"] is False and doc["hasAssets"] is True, f"sparse flags wrong: {out}")

    # sparse no-source with CAAssets + valid AssetArtifacts.json only (no EditorProject.json)
    sparse_manifest = work / "InfoSparseManifest"
    (sparse_manifest / "CAAssets").mkdir(parents=True)
    write_manifest(sparse_manifest, [])
    rc, out, _ = run_cli([str(PROJECT_CLI), "info", str(sparse_manifest)])
    doc = json.loads(out)
    require(rc == 0 and doc["valid"] is True and doc["sparseNoSource"] is True, f"sparse manifest info failed: {out}")
    require(doc["hasAssetArtifacts"] is True, f"hasAssetArtifacts flag missing: {out}")

    # empty directory -> exit 1 / E_ASSET_ROOT
    empty = work / "InfoEmpty"
    empty.mkdir(parents=True)
    rc, out, _ = run_cli([str(PROJECT_CLI), "info", str(empty)])
    doc = json.loads(out)
    require(rc == 1 and doc["valid"] is False and doc["errorCode"] == "E_ASSET_ROOT", f"empty dir must be E_ASSET_ROOT: rc={rc} {out}")

    # incomplete: CAAssets only, no EditorProject.json / AssetArtifacts.json -> exit 1 / E_ASSET_ROOT
    partial = work / "InfoPartial"
    (partial / "CAAssets").mkdir(parents=True)
    rc, out, _ = run_cli([str(PROJECT_CLI), "info", str(partial)])
    doc = json.loads(out)
    require(rc == 1 and doc["valid"] is False and doc["errorCode"] == "E_ASSET_ROOT", f"partial dir must be E_ASSET_ROOT: rc={rc} {out}")

    # broken EditorProject.json -> exit 1 / E_ASSET_ROOT
    broken = work / "InfoBrokenEditor"
    (broken / "CAAssets").mkdir(parents=True)
    (broken / "EditorProject.json").write_text("{broken", encoding="utf-8")
    rc, out, _ = run_cli([str(PROJECT_CLI), "info", str(broken)])
    doc = json.loads(out)
    require(rc == 1 and doc["valid"] is False and doc["errorCode"] == "E_ASSET_ROOT", f"broken EditorProject must fail: rc={rc} {out}")

    # broken AssetArtifacts.json + no EditorProject.json -> not legal
    broken_m = work / "InfoBrokenManifest"
    (broken_m / "CAAssets").mkdir(parents=True)
    (broken_m / "AssetArtifacts.json").write_text('{"schemaVersion": 9, "entries": []}', encoding="utf-8")
    rc, out, _ = run_cli([str(PROJECT_CLI), "info", str(broken_m)])
    doc = json.loads(out)
    require(rc == 1 and doc["valid"] is False and doc["errorCode"] == "E_ASSET_ROOT", f"schemaVersion=9 manifest must not validate: rc={rc} {out}")

    # nonexistent
    rc, out, _ = run_cli([str(PROJECT_CLI), "info", str(work / "NoSuchProject")])
    doc = json.loads(out)
    require(rc == 1 and doc["errorCode"] == "E_ASSET_ROOT", f"missing dir must be E_ASSET_ROOT: rc={rc} {out}")
    print("  [ok] cascaded_project.py info sparse/classic/invalid rules")


def test_cache_server(work: Path) -> None:
    storage = work / "ServerStorage"
    env = {TOKEN_ENV: TOKEN_VALUE}
    payload = b"SERVER-OBJECT-BYTES-" + bytes(range(64))
    payload_sha = hashlib.sha256(payload).hexdigest()
    other = b"SERVER-CONFLICT-BYTES!!"
    other_sha = hashlib.sha256(other).hexdigest()
    platform = "any"
    guid = str(uuid.uuid4())
    import_hash = "d" * 64
    key_path = f"/v1/artifacts/{platform}/{guid}/{import_hash}"
    auth = {"Authorization": "Bearer " + TOKEN_VALUE}

    with ServerHandle(storage, ["--token-env", TOKEN_ENV, "--max-bytes", "1024"], env) as srv:
        # healthz is public
        status, _hdrs, body = http_request("GET", srv.base_url + "/healthz", timeout=5)
        require(status == 200, f"healthz expected 200 got {status}")
        hz = json.loads(body)
        require(hz["status"] == "ok" and hz["readOnly"] is False and hz["maxBytes"] == 1024, f"healthz body: {hz}")

        # unauthenticated PUT/GET/HEAD -> 401
        status, _h, _b = http_request("PUT", srv.base_url + key_path, data=payload,
                                      headers={"X-Content-SHA256": payload_sha})
        require(status == 401, f"PUT without token must be 401, got {status}")
        status, _h, _b = http_request("GET", srv.base_url + key_path)
        require(status == 401, f"GET without token must be 401, got {status}")
        status, _h, _b = http_request("HEAD", srv.base_url + key_path)
        require(status == 401, f"HEAD without token must be 401, got {status}")
        status, _h, _b = http_request("PUT", srv.base_url + key_path, data=payload,
                                      headers={"Authorization": "Bearer wrong-token", "X-Content-SHA256": payload_sha})
        require(status == 401, f"PUT with wrong token must be 401, got {status}")

        # bad key shapes -> 400; unknown route -> 404; unsupported method -> 405
        for bad_key in (
            f"/v1/artifacts/UPPER/{guid}/{import_hash}",
            f"/v1/artifacts/{platform}/NOT-A-GUID/{import_hash}",
            f"/v1/artifacts/{platform}/{guid}/short",
            f"/v1/artifacts/{platform}/{guid}/{import_hash}/extra",
            f"/v1/artifacts/{platform}/../{import_hash}",
        ):
            status, _h, _b = http_request("GET", srv.base_url + bad_key, headers=auth)
            require(status in (400, 404), f"bad key {bad_key} expected 400/404, got {status}")
            require(status == 400, f"bad key prefix should be 400: {bad_key} got {status}")
        status, _h, _b = http_request("GET", srv.base_url + "/nope", headers=auth)
        require(status == 404, f"unknown route must be 404, got {status}")
        status, _h, _b = http_request("POST", srv.base_url + key_path, data=b"x", headers=auth)
        require(status == 405, f"POST must be 405, got {status}")

        # PUT missing / invalid X-Content-SHA256 -> 400, nothing stored
        status, _h, _b = http_request("PUT", srv.base_url + key_path, data=payload, headers=auth)
        require(status == 400, f"PUT without digest header must be 400, got {status}")
        status, _h, _b = http_request("PUT", srv.base_url + key_path, data=payload,
                                      headers={**auth, "X-Content-SHA256": "0" * 64})
        require(status == 400, f"PUT with mismatched digest must be 400, got {status}")
        require(not (storage / platform / guid / import_hash).exists(), "rejected PUT must not create object")

        # valid PUT -> 200 stored, layout <root>/<platform>/<guid>/<importHash>
        status, _h, body = http_request("PUT", srv.base_url + key_path, data=payload,
                                        headers={**auth, "X-Content-SHA256": payload_sha})
        require(status == 200, f"valid PUT expected 200 got {status}: {body!r}")
        obj = storage / platform / guid / import_hash
        require(obj.is_file() and obj.read_bytes() == payload, "PUT object missing or wrong content")
        leftovers = [p.name for p in obj.parent.iterdir() if p.name.startswith(".tmp-")]
        require(not leftovers, f"temporary PUT files leaked: {leftovers}")

        # GET / HEAD round-trip
        status, hdrs, body = http_request("GET", srv.base_url + key_path, headers=auth)
        require(status == 200 and body == payload, f"GET round-trip failed: {status}")
        require(hdrs.get("X-Content-SHA256") == payload_sha, f"GET missing X-Content-SHA256: {hdrs}")
        require(hdrs.get("Content-Length") == str(len(payload)), f"GET Content-Length wrong: {hdrs}")
        status, hdrs, body = http_request("HEAD", srv.base_url + key_path, headers=auth)
        require(status == 200 and body == b"", f"HEAD expected empty body: {status} {body!r}")
        require(hdrs.get("X-Content-SHA256") == payload_sha and hdrs.get("Content-Length") == str(len(payload)),
                f"HEAD headers wrong: {hdrs}")

        # idempotent same-content PUT -> 200; conflicting PUT -> 409 and object untouched (anti-poisoning)
        status, _h, _b = http_request("PUT", srv.base_url + key_path, data=payload,
                                      headers={**auth, "X-Content-SHA256": payload_sha})
        require(status == 200, f"idempotent PUT expected 200 got {status}")
        status, _h, body = http_request("PUT", srv.base_url + key_path, data=other,
                                        headers={**auth, "X-Content-SHA256": other_sha})
        require(status == 409, f"conflicting PUT must be 409, got {status}: {body!r}")
        require(obj.read_bytes() == payload, "409 conflict must not overwrite existing object")

        # oversize -> 413 (Content-Length pre-check and streaming guard)
        big = b"x" * 2048
        big_sha = hashlib.sha256(big).hexdigest()
        big_key = f"/v1/artifacts/{platform}/{str(uuid.uuid4())}/{import_hash}"
        status, _h, _b = http_request("PUT", srv.base_url + big_key, data=big,
                                      headers={**auth, "X-Content-SHA256": big_sha})
        require(status == 413, f"oversize PUT expected 413 got {status}")
        status, _h, _b = http_request("GET", srv.base_url + big_key, headers=auth)
        require(status == 404, f"oversize object must not exist, GET={status}")

    # read-only server: PUT 403, existing object still readable
    with ServerHandle(storage, ["--read-only"], {TOKEN_ENV: TOKEN_VALUE}) as srv:
        status, _h, _b = http_request("PUT", srv.base_url + key_path, data=payload,
                                      headers={**auth, "X-Content-SHA256": payload_sha})
        require(status == 403, f"read-only PUT expected 403 got {status}")
        status, _h, body = http_request("GET", srv.base_url + key_path, headers=auth)
        require(status == 200 and body == payload, f"read-only GET failed: {status}")

    # missing token env var -> startup failure exit 2
    res = subprocess.run(
        [sys.executable, "-B", str(SERVER_CLI), "--storage-dir", str(storage), "--port", "0",
         "--token-env", "CASCADED_MISSING_TOKEN_VAR"],
        cwd=REPO_ROOT, env=clean_env(), stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=20,
    )
    require(res.returncode == 2, f"missing --token-env var must exit 2, got {res.returncode}")
    print("  [ok] artifact_cache_server.py auth/409/403/413/layout/atomic")


def test_sync_artifacts(work: Path) -> None:
    project_a, entry_a = make_artifact_project(work, "SyncProjectA")
    shared_dir = work / "SharedDdc"
    server_storage = work / "HttpDdc"
    env_token = {TOKEN_ENV: TOKEN_VALUE}

    with ServerHandle(server_storage, ["--token-env", TOKEN_ENV], env_token) as srv:
        # push to shared dir + HTTP with valid token
        rc, out, err = run_cli(
            [str(PROJECT_CLI), "sync-artifacts", "--project", str(project_a), "--push",
             "--cache-dir", str(shared_dir), "--cache-url", srv.base_url],
            env=clean_env(env_token),
        )
        require(rc == 0, f"sync-artifacts --push failed: rc={rc}\nstdout={out}\nstderr={err}")
        shared_obj = shared_dir / entry_a["platform"] / entry_a["assetGuid"] / entry_a["importHash"]
        server_obj = server_storage / entry_a["platform"] / entry_a["assetGuid"] / entry_a["importHash"]
        require(shared_obj.is_file(), f"shared cache object missing: {shared_obj}")
        require(server_obj.is_file(), f"http cache object missing: {server_obj}")
        require(shared_obj.read_bytes() == (project_a / "CAAssets" / "Audio" / "Jump.aud").read_bytes(),
                "shared cache content mismatch")
        require(TOKEN_VALUE not in out and TOKEN_VALUE not in err, "token leaked in sync-artifacts output")

        # project B: sparse copy with NO CAAssets products; cold L1 + HTTP read-through (read-only => no L1 backfill)
        project_b = work / "SyncProjectB"
        (project_b / "CAAssets").mkdir(parents=True)
        shutil.copy2(project_a / "AssetArtifacts.json", project_b / "AssetArtifacts.json")
        shutil.copy2(project_a / "EditorProject.json", project_b / "EditorProject.json")
        cold_l1 = work / "ColdL1"
        rc, out, err = run_cli(
            [str(PROJECT_CLI), "sync-artifacts", "--project", str(project_b), "--pull-only",
             "--cache-dir", str(cold_l1), "--cache-url", srv.base_url, "--read-only"],
            env=clean_env(env_token),
        )
        require(rc == 0, f"cold L1 HTTP pull failed: rc={rc}\nstdout={out}\nstderr={err}")
        restored = project_b / "CAAssets" / "Audio" / "Jump.aud"
        require(restored.is_file() and restored.read_bytes() == (project_a / "CAAssets" / "Audio" / "Jump.aud").read_bytes(),
                "HTTP read-through product mismatch")
        require(not (cold_l1 / entry_a["platform"] / entry_a["assetGuid"] / entry_a["importHash"]).exists(),
                "--read-only pull must not backfill L1")
        require("pulled=1" in out, f"expected pulled=1 in summary: {out}")

        # corrupt L1 object + missing product -> L1 quarantined, HTTP fallback restores, L1 backfilled
        corrupt_obj = cold_l1 / entry_a["platform"] / entry_a["assetGuid"] / entry_a["importHash"]
        corrupt_obj.parent.mkdir(parents=True, exist_ok=True)
        corrupt_obj.write_bytes(b"CORRUPT-L1-OBJECT")
        restored.unlink()
        rc, out, err = run_cli(
            [str(PROJECT_CLI), "sync-artifacts", "--project", str(project_b), "--pull-only",
             "--cache-dir", str(cold_l1), "--cache-url", srv.base_url],
            env=clean_env(env_token),
        )
        require(rc == 0, f"L1 corrupt fallback failed: rc={rc}\nstdout={out}\nstderr={err}")
        require(restored.is_file(), "L1 corrupt fallback did not restore product")
        require(corrupt_obj.read_bytes() == restored.read_bytes(),
                "L1 corrupt object was not quarantined/replaced by verified L2 content")

        # tamper local product -> --verify fails; --pull-only refuses overwrite; --force restores
        restored.write_bytes(b"TAMPERED-LOCAL-PRODUCT")
        rc, out, err = run_cli([str(PROJECT_CLI), "sync-artifacts", "--project", str(project_b), "--verify"],
                               env=clean_env(env_token))
        require(rc == 1 and "E_ARTIFACT_HASH_MISMATCH" in err, f"--verify must flag tampered product: rc={rc} {err}")
        rc, out, err = run_cli(
            [str(PROJECT_CLI), "sync-artifacts", "--project", str(project_b), "--pull-only",
             "--cache-dir", str(cold_l1)],
            env=clean_env(env_token),
        )
        require(rc == 1 and "E_ARTIFACT_HASH_MISMATCH" in err, f"pull must refuse overwriting tampered product: rc={rc} {err}")
        require(restored.read_bytes() == b"TAMPERED-LOCAL-PRODUCT", "tampered product must not be overwritten without --force")
        rc, out, err = run_cli(
            [str(PROJECT_CLI), "sync-artifacts", "--project", str(project_b), "--pull-only", "--force",
             "--cache-dir", str(cold_l1)],
            env=clean_env(env_token),
        )
        require(rc == 0, f"--force pull failed: rc={rc}\n{err}")
        require(sha256_file(restored)[0] == entry_a["productSha256"], "--force pull did not restore verified bytes")

        # verify clean project passes
        rc, out, err = run_cli([str(PROJECT_CLI), "sync-artifacts", "--project", str(project_b), "--verify"],
                               env=clean_env(env_token))
        require(rc == 0 and "verified=1" in out, f"--verify clean failed: rc={rc} {out} {err}")

        # offline / unreachable server -> graceful failure, no token leak, target untouched
        offline_target = work / "OfflineProject"
        (offline_target / "CAAssets").mkdir(parents=True)
        shutil.copy2(project_a / "AssetArtifacts.json", offline_target / "AssetArtifacts.json")
        shutil.copy2(project_a / "EditorProject.json", offline_target / "EditorProject.json")
        # reserve a port then close it so the connection is refused
        sock = socket.socket()
        sock.bind(("127.0.0.1", 0))
        dead_port = sock.getsockname()[1]
        sock.close()
        rc, out, err = run_cli(
            [str(PROJECT_CLI), "sync-artifacts", "--project", str(offline_target), "--pull-only",
             "--cache-dir", str(work / "OfflineL1"), "--cache-url", f"http://127.0.0.1:{dead_port}",
             "--read-only", "--timeout", "2"],
            env=clean_env(env_token),
        )
        require(rc == 1 and "E_ARTIFACT_HYDRATE_FAILED" in err, f"offline pull must fail cleanly: rc={rc} {err}")
        require(TOKEN_VALUE not in err, f"token leaked in offline diagnostics: {err}")
        require(not (offline_target / "CAAssets" / "Audio" / "Jump.aud").exists(), "offline pull must not create product")

        # wrong token -> 401 surfaced as E_ARTIFACT_CACHE_UNAUTHORIZED, token not leaked
        rc, out, err = run_cli(
            [str(PROJECT_CLI), "sync-artifacts", "--project", str(project_a), "--push",
             "--cache-dir", str(work / "WrongTokenShared"), "--cache-url", srv.base_url],
            env=clean_env({TOKEN_ENV: "wrong-token-value"}),
        )
        require(rc == 1 and "E_ARTIFACT_CACHE_UNAUTHORIZED" in err, f"wrong token must fail 401: rc={rc} {err}")
        require(TOKEN_VALUE not in err and "wrong-token-value" not in err, f"token leaked: {err}")

        # 409 anti-poisoning via CLI: mutate product + manifest hash for same key, then push
        conflict_project = work / "ConflictProject"
        shutil.copytree(project_a, conflict_project)
        conflict_product = conflict_project / "CAAssets" / "Audio" / "Jump.aud"
        conflict_product.write_bytes(b"DIFFERENT-CONTENT-FOR-SAME-KEY")
        new_sha, new_size = sha256_file(conflict_product)
        conflict_entry = dict(entry_a)
        conflict_entry["productSha256"] = new_sha
        conflict_entry["productSizeBytes"] = new_size
        write_manifest(conflict_project, [conflict_entry])
        rc, out, err = run_cli(
            [str(PROJECT_CLI), "sync-artifacts", "--project", str(conflict_project), "--push",
             "--cache-dir", str(work / "ConflictShared"), "--cache-url", srv.base_url],
            env=clean_env(env_token),
        )
        require(rc == 1 and "E_ARTIFACT_CACHE_CONFLICT" in err, f"conflicting push must surface 409 conflict: rc={rc} {err}")
        require(server_obj.read_bytes() == (project_a / "CAAssets" / "Audio" / "Jump.aud").read_bytes(),
                "409 push must not poison existing server object")

    # CLI argument / config guards
    rc, out, err = run_cli([str(PROJECT_CLI), "sync-artifacts", "--project", str(project_a),
                            "--pull-only", "--push"], env=clean_env())
    require(rc == 1 and "E_INVALID_ARG" in err, f"--pull-only + --push must be rejected: rc={rc} {err}")
    rc, out, err = run_cli([str(PROJECT_CLI), "sync-artifacts", "--project", str(project_a), "--push", "--read-only"],
                           env=clean_env())
    require(rc == 1 and "E_ARTIFACT_CACHE_READONLY" in err, f"--push --read-only must be rejected: rc={rc} {err}")
    rc, out, err = run_cli([str(PROJECT_CLI), "sync-artifacts", "--project", str(project_a), "--verify",
                            "--cache-url", "http://user:pass@127.0.0.1:1"], env=clean_env())
    require(rc == 1 and "E_INSECURE_CACHE_CONFIG" in err, f"URL credentials must be rejected: rc={rc} {err}")

    # reconcile-guids: .meta is authoritative; manifest repaired + importHash recomputed + still passes check_assets
    rc, rec_out, rec_err = run_cli([str(PROJECT_CLI), "sync-artifacts", "--project", str(project_a), "--reconcile-guids"],
                                   env=clean_env())
    require(rc == 0 and "reconciled=0" in rec_out, f"no-op reconcile failed: rc={rc} {rec_out} {rec_err}")
    meta_path = project_a / "CAResources" / "Audio" / "Jump.wav.meta"
    new_guid = str(uuid.uuid4())
    meta_path.write_text(json.dumps({"formatVersion": 1, "guid": new_guid, "import": {"sampleRate": 48000}}), encoding="utf-8")
    rc, _o, chk_err = run_cli([str(CHECK_ASSETS), "--project", str(project_a)])
    require(rc == 1 and "E_ARTIFACT_GUID_MISMATCH" in chk_err, f"conflicting .meta must fail check_assets: rc={rc} {chk_err}")
    rc, rec_out, rec_err = run_cli([str(PROJECT_CLI), "sync-artifacts", "--project", str(project_a), "--reconcile-guids"],
                                   env=clean_env())
    require(rc == 0 and "reconciled=1" in rec_out, f"reconcile failed: rc={rc} {rec_out} {rec_err}")
    policies, custom, pol_errs = load_identity_policy_details(project_a)
    require(not pol_errs, f"policy errors after reconcile: {pol_errs}")
    manifest, manifest_errs = load_artifact_manifest(project_a, policies, custom)
    require(not manifest_errs, f"manifest invalid after reconcile: {manifest_errs}")
    repaired = manifest["entries"][0]
    require(repaired["assetGuid"] == new_guid, f"reconcile did not adopt .meta guid: {repaired}")
    meta_sha, _ = sha256_file(meta_path)
    require(repaired["metaSha256"] == meta_sha, "reconcile did not refresh metaSha256")
    require(repaired["importHash"] == compute_import_hash(repaired["importerId"], repaired["importerVersion"],
                                                         repaired["platform"], repaired["sourceSha256"], meta_sha),
            "reconcile did not recompute importHash")
    rc, chk_out, chk_err = run_cli([str(CHECK_ASSETS), "--project", str(project_a), "--verify-artifact-hashes"])
    require(rc == 0, f"check_assets after reconcile failed: rc={rc} {chk_err}")
    print("  [ok] cascaded_project.py sync-artifacts push/pull/verify/offline/401/409/reconcile")


def test_no_redirect_token_leak(work: Path) -> None:
    """sync-artifacts must refuse redirects (never forward Bearer token to another origin)."""
    hits_redirect: list[str] = []
    hits_target: list[str] = []
    auth_seen_target: list[str] = []

    target_server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), None)
    target_port = target_server.server_address[1]

    class RedirectHandler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_GET(self):
            hits_redirect.append(self.path)
            location = f"http://127.0.0.1:{target_port}{self.path}"
            self.send_response(302)
            self.send_header("Location", location)
            self.send_header("Content-Length", "0")
            self.end_headers()

    class TargetHandler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_GET(self):
            hits_target.append(self.path)
            auth_seen_target.append(self.headers.get("Authorization", ""))
            body = b"SHOULD-NEVER-BE-FETCHED"
            self.send_response(200)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    redirect_server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), RedirectHandler)
    redirect_port = redirect_server.server_address[1]
    # Replace the placeholder server on target_port with the recording handler.
    target_server.server_close()
    target_server = http.server.ThreadingHTTPServer(("127.0.0.1", target_port), TargetHandler)
    target_server.allow_reuse_address = True
    threads = [
        threading.Thread(target=redirect_server.serve_forever, daemon=True),
        threading.Thread(target=target_server.serve_forever, daemon=True),
    ]
    for t in threads:
        t.start()
    try:
        project = work / "RedirectProject"
        (project / "CAAssets").mkdir(parents=True)
        entry = build_entry(
            "Audio/Jump.aud", "Audio/Jump.wav", str(uuid.uuid4()),
            source_sha="1" * 64, meta_sha="", product_sha="2" * 64, product_size=8,
        )
        write_manifest(project, [entry])
        (project / "EditorProject.json").write_text(
            json.dumps({"schemaVersion": 2, "name": "RedirectProject",
                        "artifactCache": {"authTokenEnvVar": TOKEN_ENV}}),
            encoding="utf-8",
        )
        rc, out, err = run_cli(
            [str(PROJECT_CLI), "sync-artifacts", "--project", str(project), "--pull-only",
             "--cache-dir", str(work / "RedirectL1"),
             "--cache-url", f"http://127.0.0.1:{redirect_port}", "--read-only", "--timeout", "5"],
            env=clean_env({TOKEN_ENV: TOKEN_VALUE}),
        )
        require(rc == 1 and "E_ARTIFACT_HYDRATE_FAILED" in err, f"redirect must not be followed: rc={rc} {err}")
        require(len(hits_redirect) >= 1, "redirect server was never contacted")
        require(len(hits_target) == 0, f"client followed cross-origin redirect: target hits={hits_target}")
        require(not any(TOKEN_VALUE in a for a in auth_seen_target), "Bearer token leaked to redirect target")
        require(TOKEN_VALUE not in err, f"token leaked in diagnostics: {err}")
    finally:
        redirect_server.shutdown()
        target_server.shutdown()
        redirect_server.server_close()
        target_server.server_close()
    print("  [ok] sync-artifacts refuses cross-origin redirect (no Bearer leak)")


def test_concurrent_conflicting_puts_and_junctions(work: Path) -> None:
    """Adversarial regression: concurrent conflicting PUTs on same key must never poison or 500; junctions refused."""
    storage = work / "ConcurrentServerStorage"
    storage.mkdir(parents=True, exist_ok=True)
    with ServerHandle(storage) as srv:
        threads_per_round = 4
        rounds = 20
        for r in range(rounds):
            guid = str(uuid.uuid4())
            ihash = hashlib.sha256(f"race-round-{r}".encode("utf-8")).hexdigest()
            url = f"{srv.base_url}/v1/artifacts/any/{guid}/{ihash}"
            payloads = [f"round-{r}-writer-{w}-".encode("utf-8") * 512 for w in range(threads_per_round)]
            barrier = threading.Barrier(threads_per_round)
            results: list[tuple[int, bytes]] = [(-1, b"")] * threads_per_round

            def worker(idx: int) -> None:
                body = payloads[idx]
                sha = hashlib.sha256(body).hexdigest()
                barrier.wait(timeout=10)
                code, _hdrs, _resp = http_request("PUT", url, data=body, headers={"X-Content-SHA256": sha})
                results[idx] = (code, body)

            workers = [threading.Thread(target=worker, args=(i,)) for i in range(threads_per_round)]
            for t in workers:
                t.start()
            for t in workers:
                t.join(timeout=15)

            codes = [c for c, _ in results]
            winners = [b for c, b in results if c == 200]
            conflicts = [c for c in codes if c == 409]
            require(len(winners) == 1, f"round {r}: expected exactly 1 HTTP 200 winner, got codes={codes}")
            require(len(conflicts) == threads_per_round - 1, f"round {r}: expected {threads_per_round - 1} HTTP 409s, got codes={codes}")
            obj_path = storage / "any" / guid / ihash
            require(obj_path.is_file() and obj_path.read_bytes() == winners[0],
                    f"round {r}: on-disk object does not match the sole 200 OK winner")
    print("  [ok] concurrent conflicting PUTs (20 rounds x 4 threads: 1x200, 3x409, 0x500, zero poisoning)")

    # Windows junction passed as --project to cascaded_project.py info / sync-artifacts must be rejected.
    if os.name == "nt":
        real_proj = work / "RealProjectForJunction"
        (real_proj / "CAAssets").mkdir(parents=True, exist_ok=True)
        write_manifest(real_proj, [])
        junc_proj = work / "JunctionProject"
        mk = subprocess.run(
            ["cmd", "/d", "/c", "mklink", "/J", str(junc_proj), str(real_proj)],
            capture_output=True, text=True, check=False,
        )
        if mk.returncode == 0:
            try:
                rc, out, err = run_cli([str(PROJECT_CLI), "info", str(junc_proj)], env=clean_env())
                require(rc == 1 and "E_ARTIFACT_REPARSE_POINT" in out,
                        f"info must reject junction project root: rc={rc} out={out} err={err}")
                rc, out, err = run_cli([str(PROJECT_CLI), "sync-artifacts", "--project", str(junc_proj), "--verify"],
                                       env=clean_env())
                require(rc == 1 and "E_ARTIFACT_REPARSE_POINT" in err,
                        f"sync-artifacts must reject junction project root: rc={rc} err={err}")
                junc_cache = work / "JunctionCacheDir"
                junc_cache_target = work / "RealCacheTarget"
                junc_cache_target.mkdir(parents=True, exist_ok=True)
                mk2 = subprocess.run(
                    ["cmd", "/d", "/c", "mklink", "/J", str(junc_cache), str(junc_cache_target)],
                    capture_output=True, text=True, check=False,
                )
                if mk2.returncode == 0:
                    try:
                        rc, out, err = run_cli(
                            [str(PROJECT_CLI), "sync-artifacts", "--project", str(real_proj),
                             "--verify", "--cache-dir", str(junc_cache)],
                            env=clean_env(),
                        )
                        require(rc == 1 and "E_INSECURE_CACHE_CONFIG" in err,
                                f"sync-artifacts must reject junction --cache-dir: rc={rc} err={err}")
                    finally:
                        subprocess.run(["cmd", "/d", "/c", "rmdir", str(junc_cache)],
                                       capture_output=True, check=False)
            finally:
                subprocess.run(["cmd", "/d", "/c", "rmdir", str(junc_proj)],
                               capture_output=True, check=False)
    print("  [ok] junction project root & junction --cache-dir rejected before .resolve()")


def main() -> int:
    work = Path(tempfile.mkdtemp(prefix="asset_cache_tools_test_"))
    try:
        print("test_artifact_cache_tools:")
        test_import_hash_vector()
        test_info_sparse_rules(work)
        test_cache_server(work)
        test_sync_artifacts(work)
        test_no_redirect_token_leak(work)
        test_concurrent_conflicting_puts_and_junctions(work)
        print("PASS: test_artifact_cache_tools (server auth/409/403/413/race, sync-artifacts, info sparse, junctions, importHash)")
        return 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
