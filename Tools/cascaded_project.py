#!/usr/bin/env python3
"""Shared CLI & UI project scaffold/build/info tool for CascadedEngine (PROJ-01 / PROJ-02).

Works identically when invoked from either:
  - an assembled read-only Engine SDK (<EngineSDK>/tools/cascaded_project.py), or
  - the engine source repository (<RepoRoot>/Tools/cascaded_project.py).

Subcommands:
  new              <targetDir> --name <ProjectName> --template empty|2d|3d [--packages ...] [--engine-sdk <dir>] [--force]
  build            <projectDir> [--engine-sdk <dir>] [--backend all|vulkan|d3d12]
  info             <projectDir>
  import-artifacts --project <dir> [--push] [--engine-sdk <dir>] [--editor <CascadedEditor.exe>]
  sync-artifacts   --project <dir> [--pull-only] [--push] [--verify] [--force] [--reconcile-guids]
                   [--read-only] [--cache-dir <dir>] [--cache-url <url>] [--timeout <seconds>]
"""
from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import urllib.error
import urllib.request
import uuid
from pathlib import Path

# Never write __pycache__ into a read-only Engine SDK tools/ directory.
sys.dont_write_bytecode = True

_TOOLS_DIR = str(Path(__file__).resolve().parent)
if _TOOLS_DIR not in sys.path:
    sys.path.insert(0, _TOOLS_DIR)

from asset_artifact_manifest import (  # noqa: E402
    CACHE_ERROR_CODE,
    DEFAULT_CACHE_TOKEN_ENV,
    MANIFEST_ENTRY_KEYS,
    MANIFEST_FILE_NAME,
    MANIFEST_SCHEMA_VERSION,
    META_EXT,
    MANIFEST_OPTIONAL_ENTRY_KEYS,
    compute_extended_import_hash,
    compute_import_hash,
    find_reparse_component,
    has_reparse_point_in_path,
    is_reparse_point,
    is_valid_uuid,
    load_artifact_manifest,
    load_identity_policy_details,
    sha256_file,
    utf8_sort_key,
    validate_artifact_cache_config,
    validate_cache_dir_choice,
    validate_cache_url_choice,
)

CANONICAL_PACKAGES = {
    "math3d": "Math3D",
    "jolt": "Jolt",
    "audio": "Audio",
    "runtimeui": "RuntimeUI",
    "animation": "Animation",
    "rendering": "Rendering",
}
TEMPLATE_DEFAULT_PACKAGES = {
    "empty": [],
    "2d": [],
    "3d": ["Math3D", "Rendering"],
}
INVALID_NAME_RE = re.compile(r'[\\/:*?"<>|\x00-\x1f]')
TEXT_SUBST_EXTS = {".json", ".csproj", ".scene", ".cs", ".slang", ".gitignore", ".md", ".txt"}


def resolve_sdk_root(explicit_sdk: str | None) -> Path:
    candidates: list[Path] = []
    if explicit_sdk:
        candidates.append(Path(explicit_sdk).resolve())
    env_sdk = os.environ.get("CASCADED_ENGINE_SDK", "").strip()
    if env_sdk:
        candidates.append(Path(env_sdk).resolve())
    script_parent = Path(__file__).resolve().parents[1]
    candidates.append(script_parent)

    for cand in candidates:
        if (cand / "sdk" / "msbuild" / "Cascaded.Game.props").is_file():
            return cand
    raise SystemExit(
        "ERROR: Could not locate CascadedEngine SDK root (missing sdk/msbuild/Cascaded.Game.props). "
        "Pass --engine-sdk <dir> or set CASCADED_ENGINE_SDK."
    )


def validate_project_name(name: str) -> str:
    trimmed = (name or "").strip()
    if not trimmed:
        raise SystemExit("ERROR: Project --name must not be empty.")
    if trimmed in {".", ".."} or trimmed.startswith(".") or trimmed.endswith(".") or INVALID_NAME_RE.search(trimmed):
        raise SystemExit(f"ERROR: Invalid project name '{name}' (contains path separators or illegal characters).")
    if len(trimmed) > 80:
        raise SystemExit(f"ERROR: Project name '{name}' exceeds 80 characters.")
    return trimmed


def parse_packages(raw_packages: list[str] | None, template: str) -> list[str]:
    if raw_packages is None:
        return list(TEMPLATE_DEFAULT_PACKAGES[template])
    tokens: list[str] = []
    for entry in raw_packages:
        for part in re.split(r"[;,\s]+", entry.strip()):
            if part:
                tokens.append(part)
    result: list[str] = []
    seen: set[str] = set()
    # Templates with mandatory dependencies (e.g. 3D template uses Cascaded.Math3D) always retain them.
    for required_pkg in TEMPLATE_DEFAULT_PACKAGES[template]:
        if required_pkg not in seen:
            seen.add(required_pkg)
            result.append(required_pkg)
    for tok in tokens:
        canon = CANONICAL_PACKAGES.get(tok.lower())
        if canon is None:
            raise SystemExit(
                f"ERROR: Unknown package '{tok}'. Supported packages: {', '.join(CANONICAL_PACKAGES.values())}."
            )
        if canon == "Jolt" and "Math3D" not in seen:
            seen.add("Math3D")
            result.append("Math3D")
        if canon not in seen:
            seen.add(canon)
            result.append(canon)
    return result


def stage_missing_package_resources(sdk_root: Path, project_root: Path, packages: list[str]) -> int:
    """Copy missing default resources (e.g. Rendering/RuntimeUI shaders) from SDK into CAResources/ without overwriting."""
    copied = 0
    for pkg in packages:
        pkg_res_candidates = (
            sdk_root / "sdk" / "packages" / pkg / "resources",
            sdk_root / "Packages" / pkg / "Resources",
        )
        pkg_res_dir = next((c for c in pkg_res_candidates if c.is_dir()), None)
        if pkg_res_dir is None:
            continue
        for src in sorted(pkg_res_dir.rglob("*")):
            if src.is_symlink() or not src.is_file():
                continue
            rel = src.relative_to(pkg_res_dir)
            dst = project_root / "CAResources" / rel
            if dst.exists():
                continue
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dst)
            copied += 1
    return copied


def read_project_packages(project_root: Path) -> list[str]:
    cfg_path = project_root / "EditorProject.json"
    if not cfg_path.is_file():
        return []
    try:
        doc = json.loads(cfg_path.read_text(encoding="utf-8-sig"))
        raw = doc.get("packages") or []
        if not isinstance(raw, list):
            return []
        result: list[str] = []
        seen: set[str] = set()
        for entry in raw:
            if not isinstance(entry, str):
                continue
            canon = CANONICAL_PACKAGES.get(entry.strip().lower())
            if canon and canon not in seen:
                seen.add(canon)
                result.append(canon)
        return result
    except Exception:
        return []


def resolve_template_dir(sdk_root: Path, template: str) -> Path:
    mapping = {"empty": ("empty", "Empty"), "2d": ("2d", "2D"), "3d": ("3d", "3D")}
    sdk_sub, repo_sub = mapping[template]
    for cand in (sdk_root / "templates" / sdk_sub, sdk_root / "Templates" / repo_sub):
        if cand.is_dir():
            return cand
    raise SystemExit(f"ERROR: Template '{template}' not found under Engine SDK '{sdk_root}'.")


def cmd_new(args: argparse.Namespace) -> int:
    sdk_root = resolve_sdk_root(args.engine_sdk)
    name = validate_project_name(args.name)
    template = args.template.lower()
    if template not in TEMPLATE_DEFAULT_PACKAGES:
        raise SystemExit(f"ERROR: Unknown template '{args.template}'. Expected empty, 2d, or 3d.")

    packages = parse_packages(args.packages, template)
    target_dir = Path(args.target_dir).resolve()

    # Refuse creating a project inside the Engine SDK or repository tree itself.
    try:
        target_dir.relative_to(sdk_root)
        raise SystemExit(
            f"ERROR: Target directory '{target_dir}' must not be inside Engine SDK / repository '{sdk_root}'."
        )
    except ValueError:
        pass

    if target_dir.exists():
        if not target_dir.is_dir():
            raise SystemExit(f"ERROR: Target path exists and is not a directory: '{target_dir}'")
        existing = list(target_dir.iterdir())
        if existing and not args.force:
            raise SystemExit(
                f"ERROR: Target directory '{target_dir}' is not empty ({len(existing)} item(s)). "
                f"Choose an empty directory or pass --force."
            )
    else:
        target_dir.mkdir(parents=True, exist_ok=True)

    template_dir = resolve_template_dir(sdk_root, template)
    replacements = {
        "{{PROJECT_NAME}}": name,
        "{{SCENE_GUID}}": str(uuid.uuid4()),
        "{{PACKAGES_JSON}}": json.dumps(packages, ensure_ascii=False),
        "{{PACKAGES_MSBUILD}}": ";".join(packages),
    }

    copied = 0
    for src in sorted(template_dir.rglob("*")):
        if src.is_symlink():
            continue
        rel = src.relative_to(template_dir)
        dst = target_dir / rel
        if src.is_dir():
            dst.mkdir(parents=True, exist_ok=True)
            continue
        dst.parent.mkdir(parents=True, exist_ok=True)
        if src.suffix.lower() in TEXT_SUBST_EXTS or src.name == ".gitignore":
            text = src.read_text(encoding="utf-8")
            for k, v in replacements.items():
                text = text.replace(k, v)
            dst.write_text(text, encoding="utf-8", newline="\n")
        else:
            shutil.copy2(src, dst)
        copied += 1

    # Stage optional package default resources (e.g. Rendering/RuntimeUI shaders) verbatim into CAResources/
    # without overwriting any existing template files or running placeholder substitution.
    copied += stage_missing_package_resources(sdk_root, target_dir, packages)

    print(
        f"PROJECT CREATED: {target_dir} | name={name} | template={template} "
        f"| packages=[{', '.join(packages)}] | files={copied}"
    )
    return 0


def find_shader_compiler(sdk_root: Path) -> Path | None:
    candidates = [
        sdk_root / "bin" / "ShaderLibraryCompiler.exe",
        sdk_root / "out" / "build" / "x64-relWithDebugInfo" / "bin" / "ShaderLibraryCompiler.exe",
        sdk_root / "out" / "build" / "x64-debug" / "bin" / "ShaderLibraryCompiler.exe",
    ]
    for cand in candidates:
        if cand.is_file():
            return cand
    return None


def import_project_audio(project_root: Path, audio_dll: Path) -> int:
    src_audio = project_root / "CAResources" / "Audio"
    if not src_audio.is_dir():
        return 0
    audio_files = [
        p for p in sorted(src_audio.rglob("*"))
        if p.is_file() and p.suffix.lower() in {".wav", ".ogg", ".mp3", ".flac"}
    ]
    if not audio_files:
        return 0
    dst_audio = project_root / "CAAssets" / "Audio"
    dst_audio.mkdir(parents=True, exist_ok=True)
    lib = ctypes.CDLL(str(audio_dll))
    fn = lib.ca_audio_import_to_caau
    fn.argtypes = [
        ctypes.c_char_p,
        ctypes.c_char_p,
        ctypes.c_int32,
        ctypes.c_int32,
        ctypes.c_uint32,
        ctypes.c_uint64,
        ctypes.c_uint64,
        ctypes.c_char_p,
        ctypes.c_int32,
    ]
    fn.restype = ctypes.c_int32
    count = 0
    for src_file in audio_files:
        rel = src_file.relative_to(src_audio)
        dst_file = (dst_audio / rel).with_suffix(".aud")
        dst_file.parent.mkdir(parents=True, exist_ok=True)
        err = ctypes.create_string_buffer(512)
        rc = fn(str(src_file).encode("utf-8"), str(dst_file).encode("utf-8"), -1, 0, 48000, 0, 0, err, len(err))
        if rc != 0:
            raise SystemExit(f"ERROR: Audio import failed for {src_file}: {err.value.decode('utf-8', 'replace')}")
        count += 1
    return count


def cmd_build(args: argparse.Namespace) -> int:
    sdk_root = resolve_sdk_root(args.engine_sdk)
    project_root = Path(args.project_dir).resolve()
    csproj = project_root / "Scripting" / "Game" / "Cascaded.Game.csproj"
    if not csproj.is_file():
        raise SystemExit(f"ERROR: Missing game script project: '{csproj}'")

    output_dir = project_root / ".cascaded" / "build"
    output_dir.mkdir(parents=True, exist_ok=True)

    dotnet_cmd = [
        "dotnet", "build", str(csproj),
        "--nologo", "-v:minimal",
        "--disable-build-servers",
        "-p:NuGetAudit=false",
        f"-p:CascadedEngineSdk={sdk_root}",
        "-o", str(output_dir),
    ]
    host_asm = sdk_root / "sdk" / "managed" / "Scripting.Managed.dll"
    if not host_asm.is_file():
        # Repo dev fallback if SDK wasn't staged yet.
        for fallback in (
            sdk_root / "out" / "build" / "x64-relWithDebugInfo" / "bin" / "Scripting.Managed.dll",
            sdk_root / "out" / "build" / "x64-debug" / "bin" / "Scripting.Managed.dll",
        ):
            if fallback.is_file():
                dotnet_cmd.append(f"-p:GameHostAssembly={fallback}")
                break

    env = os.environ.copy()
    env["CASCADED_ENGINE_SDK"] = str(sdk_root)
    res = subprocess.run(dotnet_cmd, cwd=project_root, env=env)
    if res.returncode != 0:
        return res.returncode

    game_dll = output_dir / "GameScripts.dll"
    if not game_dll.is_file():
        print(f"ERROR: Build succeeded but GameScripts.dll missing at '{game_dll}'", file=sys.stderr)
        return 1

    # Ensure any newly introduced SDK shaders/resources for enabled packages (e.g. Rendering) exist
    # without ever overwriting user-edited project shader sources.
    stage_missing_package_resources(sdk_root, project_root, read_project_packages(project_root))

    # Compile project shaders if CAResources/Shaders/*.slang exists.
    backends = ["vulkan", "d3d12"] if args.backend == "all" else [args.backend]
    src_shaders = project_root / "CAResources" / "Shaders"
    compiled_backends: list[str] = []
    if src_shaders.is_dir() and any(src_shaders.rglob("*.slang")):
        slc = find_shader_compiler(sdk_root)
        if slc is None:
            print(f"ERROR: ShaderLibraryCompiler.exe not found under SDK '{sdk_root}'", file=sys.stderr)
            return 1
        dst_assets = project_root / "CAAssets"
        dst_assets.mkdir(parents=True, exist_ok=True)
        cache_dir = project_root / ".cascaded" / "shader-cache"
        cache_dir.mkdir(parents=True, exist_ok=True)
        for b in backends:
            host_backend = "Vulkan" if b == "vulkan" else "D3D12"
            sres = subprocess.run(
                [str(slc), "--host", host_backend, str(project_root / "CAResources"), str(dst_assets), str(cache_dir)],
                cwd=slc.parent,
            )
            if sres.returncode != 0:
                print(f"ERROR: ShaderLibraryCompiler failed for {b} (rc={sres.returncode})", file=sys.stderr)
                return sres.returncode
            compiled_backends.append(b)

    # Pre-import project audio files if CAResources/Audio exists and Audio native DLL is present.
    imported_audio = 0
    audio_dll = output_dir / "CascadedAudioNative.dll"
    if not audio_dll.is_file():
        cand = sdk_root / "sdk" / "packages" / "Audio" / "CascadedAudioNative.dll"
        if cand.is_file():
            audio_dll = cand
    if audio_dll.is_file():
        imported_audio = import_project_audio(project_root, audio_dll)

    # Clear stale editor shader-reload cache so next launch uses freshly built GameScripts.dll.
    stale_reload = project_root / ".cascaded" / "shader-reload"
    if stale_reload.is_dir():
        shutil.rmtree(stale_reload, ignore_errors=True)

    print(
        f"PROJECT BUILT: {project_root} | assembly={game_dll} "
        f"| shaders=[{','.join(compiled_backends)}] | audio={imported_audio}"
    )
    return 0


def inspect_artifact_manifest(manifest_path: Path) -> tuple[bool, int]:
    """Light structural validity check used by `info` for sparse no-source projects."""
    if not manifest_path.is_file() or is_reparse_point(manifest_path):
        return False, 0
    try:
        doc = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
    except Exception:
        return False, 0
    if not isinstance(doc, dict):
        return False, 0
    version = doc.get("schemaVersion")
    if isinstance(version, bool) or version != MANIFEST_SCHEMA_VERSION:
        return False, 0
    entries = doc.get("entries")
    if not isinstance(entries, list):
        return False, 0
    if not all(isinstance(e, dict) for e in entries):
        return False, 0
    return True, len(entries)


def cmd_info(args: argparse.Namespace) -> int:
    raw_project = Path(os.path.abspath(args.project_dir))
    reparse = has_reparse_point_in_path(raw_project)
    if reparse is not None:
        info = {
            "valid": False,
            "path": str(raw_project),
            "name": raw_project.name,
            "schemaVersion": 1,
            "engineVersion": "",
            "defaultScene": "",
            "gameAssembly": "",
            "packages": [],
            "hasResources": False,
            "hasAssets": False,
            "hasAssetArtifacts": False,
            "artifactEntries": 0,
            "sparseNoSource": False,
            "error": f"Project root or ancestor is a symlink/reparse point: {reparse}",
            "errorCode": "E_ARTIFACT_REPARSE_POINT",
        }
        print(json.dumps(info, indent=2, ensure_ascii=False))
        return 1
    project_root = raw_project.resolve()
    manifest_path = project_root / "EditorProject.json"
    artifact_manifest_path = project_root / MANIFEST_FILE_NAME
    has_resources = (project_root / "CAResources").is_dir()
    has_assets = (project_root / "CAAssets").is_dir()
    has_artifact_manifest, artifact_entry_count = inspect_artifact_manifest(artifact_manifest_path)
    info: dict[str, object] = {
        "valid": False,
        "path": str(project_root),
        "name": project_root.name,
        "schemaVersion": 1,
        "engineVersion": "",
        "defaultScene": "",
        "gameAssembly": "",
        "packages": [],
        "hasResources": has_resources,
        "hasAssets": has_assets,
        "hasAssetArtifacts": has_artifact_manifest,
        "artifactEntries": artifact_entry_count,
        "sparseNoSource": False,
        "error": "",
        "errorCode": "",
    }
    if not project_root.is_dir():
        info["error"] = "Directory does not exist"
        info["errorCode"] = "E_ASSET_ROOT"
    else:
        editor_project_valid = False
        editor_project_error = ""
        if manifest_path.is_file():
            try:
                doc = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
                if not isinstance(doc, dict):
                    raise ValueError("EditorProject.json root must be a JSON object")
                editor_project_valid = True
                if isinstance(doc.get("schemaVersion"), int) and not isinstance(doc.get("schemaVersion"), bool):
                    info["schemaVersion"] = doc["schemaVersion"]
                if isinstance(doc.get("name"), str) and doc["name"].strip():
                    info["name"] = doc["name"].strip()
                if isinstance(doc.get("engineVersion"), str):
                    info["engineVersion"] = doc["engineVersion"].strip()
                if isinstance(doc.get("defaultScene"), str):
                    info["defaultScene"] = doc["defaultScene"].strip()
                if isinstance(doc.get("gameAssembly"), str):
                    info["gameAssembly"] = doc["gameAssembly"].strip()
                if isinstance(doc.get("packages"), list):
                    info["packages"] = [str(p) for p in doc["packages"] if isinstance(p, str)]
            except Exception as exc:
                editor_project_error = f"Invalid EditorProject.json: {exc}"
        if editor_project_error:
            info["valid"] = False
            info["error"] = editor_project_error
            info["errorCode"] = "E_ASSET_ROOT"
        elif has_resources:
            # Classic project layout: CAResources/ present (existing behavior, 100% unchanged).
            info["valid"] = True
        elif has_assets and (editor_project_valid or has_artifact_manifest):
            # ASSET-06 sparse no-source project: CAAssets/ + valid EditorProject.json or AssetArtifacts.json.
            info["valid"] = True
            info["sparseNoSource"] = True
        else:
            info["valid"] = False
            info["error"] = (
                "Missing CAResources/ (sparse no-source projects require CAAssets/ plus a valid "
                "EditorProject.json or AssetArtifacts.json)"
            )
            info["errorCode"] = "E_ASSET_ROOT"
    print(json.dumps(info, indent=2, ensure_ascii=False))
    return 0 if info["valid"] else 1


def find_editor_executable(explicit: str | None, engine_sdk: str | None) -> Path | None:
    if explicit:
        cand = Path(explicit)
        return cand if cand.is_file() else None
    env_exe = os.environ.get("CASCADED_EDITOR_EXE", "").strip()
    if env_exe:
        cand = Path(env_exe)
        if cand.is_file():
            return cand
    candidates: list[Path] = []
    script_parent = Path(__file__).resolve().parents[1]
    candidates.append(script_parent / "bin" / "CascadedEditor.exe")
    try:
        sdk_root = resolve_sdk_root(engine_sdk)
        candidates.append(sdk_root / "bin" / "CascadedEditor.exe")
    except SystemExit:
        pass
    repo_root = Path(__file__).resolve().parents[1]
    candidates.extend([
        repo_root / "out" / "build" / "x64-relWithDebugInfo" / "bin" / "CascadedEditor.exe",
        repo_root / "out" / "build" / "x64-debug" / "bin" / "CascadedEditor.exe",
        repo_root / "bin" / "CascadedEditor.exe",
    ])
    for cand in candidates:
        if cand.is_file():
            return cand
    return None


def cmd_import_artifacts(args: argparse.Namespace) -> int:
    raw_project = Path(os.path.abspath(args.project))
    reparse = has_reparse_point_in_path(raw_project)
    if reparse is not None:
        print(f"ERROR: E_ARTIFACT_REPARSE_POINT: project root or ancestor is a symlink/reparse point: {reparse}", file=sys.stderr)
        return 1
    project_root = raw_project.resolve()
    if not project_root.is_dir():
        print(f"ERROR: Project directory does not exist: '{project_root}'", file=sys.stderr)
        return 1
    editor = find_editor_executable(args.editor, args.engine_sdk)
    if editor is None:
        print(
            "ERROR: CascadedEditor.exe not found (pass --editor <exe>, set CASCADED_EDITOR_EXE, "
            "or use --engine-sdk)",
            file=sys.stderr,
        )
        return 1
    cmd = [str(editor), "--project", str(project_root), "--import-artifacts"]
    if args.push:
        cmd.append("--push-cache")
    env = os.environ.copy()
    env["CASCADED_ASSET_WRITE_MANIFEST"] = "1"
    if args.cache_dir:
        checked, err = validate_cache_dir_choice(project_root, args.cache_dir, "--cache-dir", script_file=__file__)
        if err is not None:
            print(f"ERROR: {err}", file=sys.stderr)
            return 1
        env["CASCADED_ARTIFACT_CACHE_DIR"] = checked
    if args.cache_url:
        checked_url, err = validate_cache_url_choice(args.cache_url, "--cache-url")
        if err is not None:
            print(f"ERROR: {err}", file=sys.stderr)
            return 1
        env["CASCADED_ARTIFACT_CACHE_URL"] = checked_url
    res = subprocess.run(cmd, cwd=project_root, env=env)
    if res.returncode != 0:
        print(f"ERROR: CascadedEditor.exe --import-artifacts failed (rc={res.returncode})", file=sys.stderr)
        return res.returncode
    manifest_path = project_root / MANIFEST_FILE_NAME
    if not manifest_path.is_file():
        print(f"ERROR: import-artifacts completed without writing {manifest_path}", file=sys.stderr)
        return 1
    valid, count = inspect_artifact_manifest(manifest_path)
    if not valid:
        print(f"ERROR: {manifest_path} is not a valid manifest after import", file=sys.stderr)
        return 1
    print(f"IMPORT ARTIFACTS OK: project={project_root} entries={count} push={bool(args.push)}")
    return 0


# ---------------------------------------------------------------------------
# ASSET-06: DDC sync (pull / push / verify / reconcile-guids)
# ---------------------------------------------------------------------------

class _IntegrityError(Exception):
    pass


class _NoRedirectHandler(urllib.request.HTTPRedirectHandler):
    """Refuse all HTTP redirects so Authorization headers can never leak to another origin."""

    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def _cache_object_path(cache_root: Path, entry: dict) -> tuple[Path | None, str | None]:
    root = Path(cache_root)
    if is_reparse_point(root):
        return None, f"cache root is a symlink/reparse point: {root}"
    rel_parts = [entry["platform"], entry["assetGuid"], entry["importHash"]]
    cur = root
    for seg in rel_parts:
        cur = cur / seg
        if os.path.lexists(str(cur)) and is_reparse_point(cur):
            return None, f"cache path crosses symlink/reparse point: {cur}"
    return cur, None


def _unlink_quiet(path: Path) -> None:
    try:
        if os.path.lexists(str(path)):
            os.unlink(str(path))
    except OSError:
        pass


def _write_target_from_stream(stream, target_path: Path, entry: dict) -> tuple[bool, str]:
    """Stream into a sibling .tmp while hashing; commit atomically only after sha256+length verify."""
    expected_sha = entry["productSha256"]
    expected_size = entry["productSizeBytes"]
    if expected_size < 0:
        return False, "invalid expected productSizeBytes"
    try:
        target_path.parent.mkdir(parents=True, exist_ok=True)
    except OSError as exc:
        return False, f"cannot create target directory: {exc}"
    if is_reparse_point(target_path.parent):
        return False, f"target directory is a symlink/reparse point: {target_path.parent}"
    tmp_path = target_path.parent / f".{target_path.name}.tmp-{os.getpid()}-{os.urandom(4).hex()}"
    digest = hashlib.sha256()
    size = 0
    try:
        with tmp_path.open("wb") as out:
            while True:
                chunk = stream.read(256 * 1024)
                if not chunk:
                    break
                size += len(chunk)
                if size > expected_size:
                    raise _IntegrityError(
                        f"length exceeds expected {expected_size} bytes"
                    )
                digest.update(chunk)
                out.write(chunk)
            out.flush()
            os.fsync(out.fileno())
        actual_sha = digest.hexdigest()
        if size != expected_size or actual_sha != expected_sha:
            raise _IntegrityError(
                f"actual {actual_sha} ({size} bytes) != expected {expected_sha} ({expected_size} bytes)"
            )
        os.replace(str(tmp_path), str(target_path))
        return True, actual_sha
    except _IntegrityError as exc:
        _unlink_quiet(tmp_path)
        return False, str(exc)
    except OSError as exc:
        _unlink_quiet(tmp_path)
        return False, f"io error: {exc}"


def _copy_cache_object_to_target(source_path: Path, target_path: Path, entry: dict) -> tuple[bool, str]:
    try:
        with source_path.open("rb") as fh:
            return _write_target_from_stream(fh, target_path, entry)
    except OSError as exc:
        return False, f"io error: {exc}"


def _commit_immutable_file(tmp_path: Path, obj: Path, expected_sha: str, expected_size: int) -> tuple[bool, str]:
    """Commit ``tmp_path`` to ``obj`` without ever overwriting an existing cache object."""
    try:
        os.link(str(tmp_path), str(obj))
    except FileExistsError:
        _unlink_quiet(tmp_path)
        if not obj.is_file() or is_reparse_point(obj):
            return False, f"unsafe existing cache object: {obj}"
        existing_sha, existing_size = sha256_file(obj)
        if existing_sha == expected_sha and existing_size == expected_size:
            return True, "unchanged"
        return False, (
            f"E_ARTIFACT_CACHE_CONFLICT: {obj} already holds different content "
            f"({existing_sha}, {existing_size} bytes)"
        )
    except OSError:
        # Filesystems without hardlink support: fail closed if target appeared in the meantime.
        if os.path.lexists(str(obj)):
            _unlink_quiet(tmp_path)
            if not obj.is_file() or is_reparse_point(obj):
                return False, f"unsafe existing cache object: {obj}"
            existing_sha, existing_size = sha256_file(obj)
            if existing_sha == expected_sha and existing_size == expected_size:
                return True, "unchanged"
            return False, (
                f"E_ARTIFACT_CACHE_CONFLICT: {obj} already holds different content "
                f"({existing_sha}, {existing_size} bytes)"
            )
        os.replace(str(tmp_path), str(obj))
        return True, "written"
    _unlink_quiet(tmp_path)
    return True, "written"


def _backfill_cache_from_file(cache_root: Path, entry: dict, verified_product: Path) -> tuple[bool, str]:
    obj, err = _cache_object_path(cache_root, entry)
    if obj is None:
        return False, err or "unsafe cache path"
    if obj.is_file():
        return True, "exists"
    try:
        obj.parent.mkdir(parents=True, exist_ok=True)
    except OSError as exc:
        return False, f"cannot create cache directory: {exc}"
    if is_reparse_point(obj.parent):
        return False, f"cache directory is a symlink/reparse point: {obj.parent}"
    tmp_path = obj.parent / f".tmp-{os.getpid()}-{os.urandom(4).hex()}"
    try:
        shutil.copyfile(str(verified_product), str(tmp_path))
        return _commit_immutable_file(tmp_path, obj, entry["productSha256"], entry["productSizeBytes"])
    except OSError as exc:
        _unlink_quiet(tmp_path)
        return False, f"io error: {exc}"


def _put_fs_cache(cache_root: Path, entry: dict, product_path: Path) -> tuple[bool, str]:
    obj, err = _cache_object_path(cache_root, entry)
    if obj is None:
        return False, err or "unsafe cache path"
    if os.path.lexists(str(obj)):
        if not obj.is_file() or is_reparse_point(obj):
            return False, f"unsafe existing cache object: {obj}"
        existing_sha, existing_size = sha256_file(obj)
        if existing_sha == entry["productSha256"] and existing_size == entry["productSizeBytes"]:
            return True, "unchanged"
        return False, (
            f"E_ARTIFACT_CACHE_CONFLICT: {obj} already holds different content "
            f"({existing_sha}, {existing_size} bytes)"
        )
    try:
        obj.parent.mkdir(parents=True, exist_ok=True)
    except OSError as exc:
        return False, f"cannot create cache directory: {exc}"
    if is_reparse_point(obj.parent):
        return False, f"cache directory is a symlink/reparse point: {obj.parent}"
    tmp_path = obj.parent / f".tmp-{os.getpid()}-{os.urandom(4).hex()}"
    digest = hashlib.sha256()
    size = 0
    try:
        with product_path.open("rb") as src, tmp_path.open("wb") as dst:
            while True:
                chunk = src.read(256 * 1024)
                if not chunk:
                    break
                digest.update(chunk)
                size += len(chunk)
                dst.write(chunk)
            dst.flush()
            os.fsync(dst.fileno())
        if size != entry["productSizeBytes"] or digest.hexdigest() != entry["productSha256"]:
            _unlink_quiet(tmp_path)
            return False, "E_ARTIFACT_HASH_MISMATCH: product changed while copying into cache"
        return _commit_immutable_file(tmp_path, obj, entry["productSha256"], entry["productSizeBytes"])
    except OSError as exc:
        _unlink_quiet(tmp_path)
        return False, f"io error: {exc}"


def _redact(text: str, token: str | None) -> str:
    if token:
        text = text.replace(token, "***")
    return text


def _cache_url_for(remote_url: str, entry: dict) -> str:
    return (
        f"{remote_url.rstrip('/')}/v1/artifacts/{entry['platform']}/"
        f"{entry['assetGuid']}/{entry['importHash']}"
    )


def _http_fetch_to_target(opener, remote_url: str, token: str | None, entry: dict,
                          target_path: Path, timeout: float) -> tuple[str, str]:
    """Returns (status, detail) with status in {hit, miss, integrity, unavailable}."""
    url = _cache_url_for(remote_url, entry)
    req = urllib.request.Request(url, method="GET")
    if token:
        req.add_header("Authorization", "Bearer " + token)
    try:
        resp = opener.open(req, timeout=timeout)
    except urllib.error.HTTPError as exc:
        code = exc.code
        try:
            exc.read()
        except Exception:
            pass
        if code == 404:
            return "miss", "http 404"
        if code in (401, 403):
            return "unavailable", f"http {code} unauthorized/forbidden"
        if 300 <= code < 400:
            return "unavailable", f"http {code} redirect refused"
        return "unavailable", f"http {code}"
    except (urllib.error.URLError, OSError) as exc:
        return "unavailable", _redact(f"http unavailable: {exc}", token)
    with resp:
        status = getattr(resp, "status", 200)
        if status != 200:
            return "unavailable", f"http {status}"
        header_sha = (resp.headers.get("X-Content-SHA256") or "").strip()
        if header_sha and header_sha != entry["productSha256"]:
            # Untrusted server header disagrees with the manifest: never accept without streaming verify.
            return "integrity", (
                f"http header X-Content-SHA256 {header_sha} != expected {entry['productSha256']}"
            )
        ok, detail = _write_target_from_stream(resp, target_path, entry)
        if ok:
            return "hit", "http"
        if detail.startswith("io error"):
            return "unavailable", _redact(detail, token)
        return "integrity", detail


def _http_put_file(opener, remote_url: str, token: str | None, entry: dict,
                   product_path: Path, timeout: float) -> tuple[bool, str]:
    url = _cache_url_for(remote_url, entry)
    headers = {
        "X-Content-SHA256": entry["productSha256"],
        "Content-Length": str(entry["productSizeBytes"]),
        "Content-Type": "application/octet-stream",
    }
    if token:
        headers["Authorization"] = "Bearer " + token
    try:
        with product_path.open("rb") as fh:
            req = urllib.request.Request(url, data=fh, method="PUT", headers=headers)
            with opener.open(req, timeout=timeout) as resp:
                resp.read()
                if resp.status in (200, 201):
                    return True, "http ok"
                return False, f"E_ARTIFACT_CACHE_UNAVAILABLE: http unexpected status {resp.status}"
    except urllib.error.HTTPError as exc:
        code = exc.code
        try:
            exc.read()
        except Exception:
            pass
        if code == 409:
            return False, "E_ARTIFACT_CACHE_CONFLICT: http 409 (existing key holds different content)"
        if code == 401:
            return False, "E_ARTIFACT_CACHE_UNAUTHORIZED: http 401 (check token environment variable)"
        if code == 403:
            return False, "E_ARTIFACT_CACHE_READONLY: http 403 (server is --read-only)"
        if code == 413:
            return False, "E_ARTIFACT_CACHE_TOO_LARGE: http 413"
        if 300 <= code < 400:
            return False, f"E_ARTIFACT_CACHE_UNAVAILABLE: http {code} redirect refused"
        return False, f"E_ARTIFACT_CACHE_UNAVAILABLE: http {code}"
    except (urllib.error.URLError, OSError) as exc:
        return False, _redact(f"E_ARTIFACT_CACHE_UNAVAILABLE: {exc}", token)


def _resolve_sync_cache_settings(project_root: Path, args: argparse.Namespace) -> tuple[dict, list[str]]:
    errors: list[str] = []
    cfg, cfg_errors = validate_artifact_cache_config(project_root, script_file=__file__)
    errors.extend(cfg_errors)
    env = os.environ
    disabled = env.get("CASCADED_ARTIFACT_CACHE_DISABLE", "").strip() == "1"
    local_dir: Path | None = Path(cfg["localDir"])
    remote_dir: Path | None = Path(cfg["remoteDir"]) if cfg["remoteDir"] else None
    remote_url: str | None = cfg["remoteUrl"]
    read_only = bool(cfg["readOnly"])
    env_read_only = env.get("CASCADED_ARTIFACT_CACHE_READONLY", "").strip()
    if env_read_only == "1":
        read_only = True
    elif env_read_only == "0":
        read_only = False
    token_env = cfg["authTokenEnvVar"] or DEFAULT_CACHE_TOKEN_ENV

    env_dir = env.get("CASCADED_ARTIFACT_CACHE_DIR", "").strip()
    if env_dir:
        checked, err = validate_cache_dir_choice(
            project_root, env_dir, "CASCADED_ARTIFACT_CACHE_DIR", script_file=__file__
        )
        if err is not None:
            errors.append(err)
        elif checked is not None:
            local_dir = Path(checked)
    env_url = env.get("CASCADED_ARTIFACT_CACHE_URL", "").strip()
    if env_url:
        checked, err = validate_cache_url_choice(env_url, "CASCADED_ARTIFACT_CACHE_URL")
        if err is not None:
            errors.append(err)
        elif checked is not None:
            remote_url = checked

    if args.cache_dir:
        checked, err = validate_cache_dir_choice(project_root, args.cache_dir, "--cache-dir", script_file=__file__)
        if err is not None:
            errors.append(err)
        elif checked is not None:
            local_dir = Path(checked)
    if args.cache_url:
        checked, err = validate_cache_url_choice(args.cache_url, "--cache-url")
        if err is not None:
            errors.append(err)
        elif checked is not None:
            remote_url = checked
    if args.read_only:
        read_only = True
    if disabled:
        remote_dir = None
        remote_url = None
    return {
        "local_dir": local_dir,
        "remote_dir": remote_dir,
        "remote_url": remote_url,
        "read_only": read_only,
        "token_env": token_env,
        "disabled": disabled,
    }, errors


def _sync_pull(project_root: Path, entries: list[dict], settings: dict, args: argparse.Namespace
               ) -> tuple[int, int, list[str], list[str]]:
    errors: list[str] = []
    warnings: list[str] = []
    pulled = 0
    skipped = 0
    asset_root = project_root / "CAAssets"
    if is_reparse_point(project_root):
        return 0, 0, ["E_ARTIFACT_REPARSE_POINT: project root is a symlink/reparse point"], warnings
    if os.path.lexists(str(asset_root)) and is_reparse_point(asset_root):
        return 0, 0, ["E_ARTIFACT_REPARSE_POINT: CAAssets is a symlink/reparse point"], warnings

    opener = urllib.request.build_opener(_NoRedirectHandler())
    token = None
    if settings["remote_url"]:
        token = os.environ.get(settings["token_env"], "") or None

    fs_backends: list[tuple[str, Path]] = []
    if settings["local_dir"] is not None:
        fs_backends.append(("l1", settings["local_dir"]))
    if settings["remote_dir"] is not None:
        rdir = settings["remote_dir"]
        if settings["local_dir"] is None or str(rdir) != str(settings["local_dir"]):
            fs_backends.append(("shared", rdir))

    for entry in entries:
        p = entry["productPath"]
        bad = find_reparse_component(asset_root, p) if os.path.lexists(str(asset_root)) else None
        if bad is not None:
            errors.append(f"E_ARTIFACT_REPARSE_POINT: CAAssets/{p} crosses symlink/reparse point '{bad}'")
            continue
        product_path = asset_root / p
        exists = os.path.lexists(str(product_path))
        if exists and not product_path.is_file():
            errors.append(
                f"E_ARTIFACT_HASH_MISMATCH: CAAssets/{p} exists but is not a regular file; refusing to overwrite"
            )
            continue
        if exists:
            try:
                actual_sha, actual_size = sha256_file(product_path)
            except OSError as exc:
                errors.append(f"E_ARTIFACT_HASH_MISMATCH: CAAssets/{p} unreadable ({exc})")
                continue
            matches = actual_sha == entry["productSha256"] and actual_size == entry["productSizeBytes"]
            if matches and not args.force:
                skipped += 1
                continue
            if not matches and not args.force:
                errors.append(
                    f"E_ARTIFACT_HASH_MISMATCH: CAAssets/{p} actual={actual_sha} ({actual_size} bytes) != "
                    f"manifest {entry['productSha256']} ({entry['productSizeBytes']} bytes); "
                    f"refusing to overwrite (use --force)"
                )
                continue

        attempts: list[str] = []
        hit_source: str | None = None
        for label, root in fs_backends:
            obj, path_err = _cache_object_path(root, entry)
            if obj is None:
                attempts.append(f"{label}: {path_err}")
                continue
            if not obj.is_file():
                attempts.append(f"{label}: miss")
                continue
            ok, detail = _copy_cache_object_to_target(obj, product_path, entry)
            if ok:
                hit_source = label
                break
            attempts.append(f"{label}: integrity mismatch ({detail})")
            if label == "l1" and not settings["read_only"]:
                _unlink_quiet(obj)  # isolate corrupt L1 object; L2 may refill it
        if hit_source is None and settings["remote_url"]:
            status, detail = _http_fetch_to_target(
                opener, settings["remote_url"], token, entry, product_path, args.timeout
            )
            if status == "hit":
                hit_source = "http"
            else:
                attempts.append(f"http: {status} ({detail})")
        if hit_source is None:
            errors.append(
                f"E_ARTIFACT_HYDRATE_FAILED: CAAssets/{p} unavailable from any cache ({'; '.join(attempts)})"
            )
            continue
        pulled += 1
        if hit_source in ("shared", "http") and settings["local_dir"] is not None and not settings["read_only"]:
            ok_bf, detail_bf = _backfill_cache_from_file(settings["local_dir"], entry, product_path)
            if not ok_bf:
                warnings.append(f"WARN_E_ARTIFACT_CACHE_BACKFILL: CAAssets/{p} ({detail_bf})")
    return pulled, skipped, errors, warnings


def _sync_verify(project_root: Path, entries: list[dict]) -> tuple[int, list[str]]:
    errors: list[str] = []
    verified = 0
    asset_root = project_root / "CAAssets"
    for entry in entries:
        p = entry["productPath"]
        bad = find_reparse_component(asset_root, p) if os.path.lexists(str(asset_root)) else None
        if bad is not None:
            errors.append(f"E_ARTIFACT_REPARSE_POINT: CAAssets/{p} crosses symlink/reparse point '{bad}'")
            continue
        product_path = asset_root / p
        if not product_path.is_file():
            errors.append(
                f"E_ARTIFACT_HASH_MISMATCH: CAAssets/{p} is missing on disk (manifest productSha256="
                f"{entry['productSha256']}, productSizeBytes={entry['productSizeBytes']})"
            )
            continue
        try:
            actual_sha, actual_size = sha256_file(product_path)
        except OSError as exc:
            errors.append(f"E_ARTIFACT_HASH_MISMATCH: CAAssets/{p} unreadable ({exc})")
            continue
        if actual_sha != entry["productSha256"] or actual_size != entry["productSizeBytes"]:
            errors.append(
                f"E_ARTIFACT_HASH_MISMATCH: CAAssets/{p} actual={actual_sha} ({actual_size} bytes) != "
                f"manifest {entry['productSha256']} ({entry['productSizeBytes']} bytes)"
            )
        else:
            verified += 1
    return verified, errors


def _sync_push(project_root: Path, entries: list[dict], settings: dict, args: argparse.Namespace
               ) -> tuple[int, list[str]]:
    errors: list[str] = []
    pushed = 0
    asset_root = project_root / "CAAssets"
    fs_targets: list[Path] = []
    if settings["local_dir"] is not None:
        fs_targets.append(settings["local_dir"])
    if settings["remote_dir"] is not None and all(
        str(settings["remote_dir"]) != str(t) for t in fs_targets
    ):
        fs_targets.append(settings["remote_dir"])
    remote_url = settings["remote_url"]
    if not fs_targets and not remote_url:
        return 0, ["E_ARTIFACT_CACHE_UNAVAILABLE: no artifact cache target configured for --push"]

    opener = urllib.request.build_opener(_NoRedirectHandler())
    token = (os.environ.get(settings["token_env"], "") or None) if remote_url else None
    for entry in entries:
        p = entry["productPath"]
        bad = find_reparse_component(asset_root, p) if os.path.lexists(str(asset_root)) else None
        if bad is not None:
            errors.append(f"E_ARTIFACT_REPARSE_POINT: CAAssets/{p} crosses symlink/reparse point '{bad}'")
            continue
        product_path = asset_root / p
        if not product_path.is_file():
            errors.append(f"E_ARTIFACT_HASH_MISMATCH: CAAssets/{p} missing; cannot push to cache")
            continue
        try:
            actual_sha, actual_size = sha256_file(product_path)
        except OSError as exc:
            errors.append(f"E_ARTIFACT_HASH_MISMATCH: CAAssets/{p} unreadable ({exc})")
            continue
        if actual_sha != entry["productSha256"] or actual_size != entry["productSizeBytes"]:
            errors.append(
                f"E_ARTIFACT_HASH_MISMATCH: CAAssets/{p} actual={actual_sha} ({actual_size} bytes) != "
                f"manifest {entry['productSha256']} ({entry['productSizeBytes']} bytes); refusing to push"
            )
            continue
        for root in fs_targets:
            ok, detail = _put_fs_cache(root, entry, product_path)
            if ok:
                pushed += 1
            else:
                errors.append(f"{detail} (CAAssets/{p} -> {root})")
        if remote_url:
            ok, detail = _http_put_file(opener, remote_url, token, entry, product_path, args.timeout)
            if ok:
                pushed += 1
            else:
                errors.append(f"{detail} (CAAssets/{p} -> {remote_url})")
    return pushed, errors


def _write_manifest_atomic(project_root: Path, entries: list[dict]) -> None:
    ordered = sorted(entries, key=lambda e: utf8_sort_key(e["productPath"]))
    serialized_entries = []
    for e in ordered:
        obj = {k: e[k] for k in MANIFEST_ENTRY_KEYS}
        for opt_key in MANIFEST_OPTIONAL_ENTRY_KEYS:
            val = e.get(opt_key)
            if val:
                obj[opt_key] = val
        serialized_entries.append(obj)
    doc = {
        "schemaVersion": MANIFEST_SCHEMA_VERSION,
        "entries": serialized_entries,
    }
    text = json.dumps(doc, indent=2, ensure_ascii=False) + "\n"
    manifest_path = project_root / MANIFEST_FILE_NAME
    tmp = project_root / f".{MANIFEST_FILE_NAME}.tmp-{os.getpid()}-{os.urandom(4).hex()}"
    try:
        tmp.write_text(text, encoding="utf-8", newline="\n")
        os.replace(str(tmp), str(manifest_path))
    except Exception:
        _unlink_quiet(tmp)
        raise


def _sync_reconcile_guids(project_root: Path, entries: list[dict]) -> tuple[int, list[str]]:
    """Repair manifest GUIDs from authoritative CAResources/*.meta (1:1 guid + 1:N subAssets) and recompute importHash."""
    errors: list[str] = []
    changed = 0
    source_root = project_root / "CAResources"
    guid_to_product_sha = {e["assetGuid"]: e["productSha256"] for e in entries if e.get("assetGuid") and e.get("productSha256")}
    for entry in entries:
        src = entry["sourcePath"]
        sub_key = entry.get("subAssetKey", "")
        meta_path = source_root / (src + META_EXT)
        if not meta_path.is_file() or is_reparse_point(meta_path):
            continue
        try:
            meta_doc = json.loads(meta_path.read_text(encoding="utf-8-sig"))
        except Exception as exc:
            errors.append(f"E_ARTIFACT_GUID_MISMATCH: CAResources/{src}{META_EXT} unreadable ({exc})")
            continue
        meta_guid = is_valid_uuid(meta_doc.get("guid")) if isinstance(meta_doc, dict) else None
        if meta_guid is None:
            errors.append(f"E_ARTIFACT_GUID_MISMATCH: CAResources/{src}{META_EXT} has invalid guid")
            continue
        target_guid = meta_guid
        if sub_key:
            sub_map = meta_doc.get("subAssets") if isinstance(meta_doc, dict) else None
            if isinstance(sub_map, dict) and sub_key in sub_map:
                sub_guid = is_valid_uuid(sub_map.get(sub_key))
                if sub_guid is None:
                    errors.append(f"E_ARTIFACT_GUID_MISMATCH: CAResources/{src}{META_EXT} subAssets['{sub_key}'] invalid")
                    continue
                target_guid = sub_guid
            else:
                target_guid = entry["assetGuid"]
        entry_changed = False
        if target_guid != entry["assetGuid"]:
            entry["assetGuid"] = target_guid
            entry_changed = True
        src_path = source_root / src
        if src_path.is_file() and not is_reparse_point(src_path):
            try:
                s_sha, _ = sha256_file(src_path)
                m_sha, _ = sha256_file(meta_path)
            except OSError as exc:
                errors.append(f"E_ARTIFACT_GUID_MISMATCH: CAResources/{src} unreadable ({exc})")
                continue
            if s_sha != entry["sourceSha256"] or m_sha != entry["metaSha256"]:
                entry["sourceSha256"] = s_sha
                entry["metaSha256"] = m_sha
                entry_changed = True
            dep_guids = entry.get("dependencyGuids") or []
            resolved_deps = {dg: guid_to_product_sha.get(dg, "") for dg in dep_guids} if dep_guids else None
            new_hash = compute_extended_import_hash(
                entry["importerId"], entry["importerVersion"], entry["platform"], s_sha, m_sha,
                sub_key, entry.get("importSettingsHash", ""),
                entry.get("externalSourceHashes") or None, resolved_deps
            )
            if new_hash != entry["importHash"]:
                entry["importHash"] = new_hash
                entry_changed = True
        if entry_changed:
            changed += 1

    by_guid: dict[str, list[str]] = {}
    for e in entries:
        by_guid.setdefault(e["assetGuid"], []).append(e["productPath"])
    for g, prods in sorted(by_guid.items()):
        if len(prods) > 1:
            errors.append(f"E_DUPLICATE_GUID: {g} declared by {', '.join(prods)}")
    if changed and not errors:
        _write_manifest_atomic(project_root, entries)
    return changed, errors


def cmd_sync_artifacts(args: argparse.Namespace) -> int:
    raw_project = Path(os.path.abspath(args.project))
    reparse = has_reparse_point_in_path(raw_project)
    if reparse is not None:
        print(f"ERROR: E_ARTIFACT_REPARSE_POINT: project root or ancestor is a symlink/reparse point: {reparse}", file=sys.stderr)
        return 1
    project_root = raw_project.resolve()
    if not project_root.is_dir():
        print(f"ERROR: E_ARTIFACT_MANIFEST_MISSING: project directory does not exist: {project_root}", file=sys.stderr)
        return 1
    pre_errors: list[str] = []
    if args.pull_only and args.push:
        pre_errors.append("E_INVALID_ARG: --pull-only and --push are mutually exclusive")
    if args.timeout <= 0:
        pre_errors.append("E_INVALID_ARG: --timeout must be positive")
    policies, custom_declared, policy_errors = load_identity_policy_details(project_root)
    pre_errors.extend(policy_errors)
    manifest_path = project_root / MANIFEST_FILE_NAME
    if not os.path.lexists(str(manifest_path)):
        print(f"ERROR: E_ARTIFACT_MANIFEST_MISSING: {manifest_path}", file=sys.stderr)
        return 1
    manifest, manifest_errors = load_artifact_manifest(project_root, policies, custom_declared)
    pre_errors.extend(manifest_errors)
    settings, setting_errors = _resolve_sync_cache_settings(project_root, args)
    pre_errors.extend(setting_errors)
    if settings["read_only"] and args.push:
        pre_errors.append(
            "E_ARTIFACT_CACHE_READONLY: --push refused in read-only cache mode "
            "(--read-only / CASCADED_ARTIFACT_CACHE_READONLY=1 / artifactCache.readOnly)"
        )
    if manifest is None:
        pre_errors.append(f"E_ARTIFACT_MANIFEST_INVALID: {manifest_path} could not be loaded")
    if args.reconcile_guids:
        # --reconcile-guids is the explicit repair command: .meta is authoritative, so a GUID
        # conflict between .meta and the manifest must not block the reconciliation itself.
        pre_errors = [err for err in pre_errors if "E_ARTIFACT_GUID_MISMATCH" not in err]
    if pre_errors:
        for err in pre_errors:
            print(err, file=sys.stderr)
        print(f"FAIL sync-artifacts: {len(pre_errors)} error(s)", file=sys.stderr)
        return 1

    entries = manifest["entries"]
    explicit_action = bool(args.pull_only or args.push or args.verify or args.reconcile_guids)
    do_reconcile = bool(args.reconcile_guids)
    do_pull = bool(args.pull_only) or not explicit_action
    do_verify = bool(args.verify) or not explicit_action
    do_push = bool(args.push)

    errors: list[str] = []
    warnings: list[str] = []
    reconciled = pulled = skipped = verified = pushed = 0
    if do_reconcile:
        reconciled, rec_errors = _sync_reconcile_guids(project_root, entries)
        errors.extend(rec_errors)
    if do_pull:
        pulled, skipped, pull_errors, pull_warnings = _sync_pull(project_root, entries, settings, args)
        errors.extend(pull_errors)
        warnings.extend(pull_warnings)
    if do_verify:
        verified, verify_errors = _sync_verify(project_root, entries)
        errors.extend(verify_errors)
    if do_push:
        pushed, push_errors = _sync_push(project_root, entries, settings, args)
        errors.extend(push_errors)

    for warning in warnings:
        print(warning, file=sys.stderr)
    if errors:
        for err in errors:
            print(err, file=sys.stderr)
        print(
            f"FAIL sync-artifacts: pulled={pulled} skipped={skipped} verified={verified} "
            f"pushed={pushed} reconciled={reconciled} errors={len(errors)}",
            file=sys.stderr,
        )
        return 1
    print(
        f"SYNC ARTIFACTS OK: project={project_root} entries={len(entries)} pulled={pulled} "
        f"skipped={skipped} verified={verified} pushed={pushed} reconciled={reconciled}"
    )
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="CascadedEngine project scaffold, build, and inspection CLI.")
    sub = parser.add_subparsers(dest="command", required=True)

    p_new = sub.add_parser("new", help="Create a new external project from template")
    p_new.add_argument("target_dir", help="Target directory for the new project")
    p_new.add_argument("--name", required=True, help="Project display name")
    p_new.add_argument("--template", choices=["empty", "2d", "3d"], default="3d", help="Template type")
    p_new.add_argument(
        "--packages",
        action="append",
        default=None,
        help="Optional package names (repeatable or comma/semicolon-separated: Math3D,Jolt,Audio,RuntimeUI,Animation,Rendering)",
    )
    p_new.add_argument("--engine-sdk", default=None, help="Explicit Engine SDK directory")
    p_new.add_argument("--force", action="store_true", help="Allow writing into a non-empty directory")
    p_new.set_defaults(func=cmd_new)

    p_build = sub.add_parser("build", help="Build game scripts, shaders, and optional audio for a project")
    p_build.add_argument("project_dir", help="Project root directory")
    p_build.add_argument("--engine-sdk", default=None, help="Explicit Engine SDK directory")
    p_build.add_argument("--backend", choices=["all", "vulkan", "d3d12"], default="all")
    p_build.set_defaults(func=cmd_build)

    p_info = sub.add_parser("info", help="Print JSON metadata for a project directory")
    p_info.add_argument("project_dir", help="Project root directory")
    p_info.set_defaults(func=cmd_info)

    p_import = sub.add_parser(
        "import-artifacts",
        help="Run the real C# importer (CascadedEditor.exe --import-artifacts) to write AssetArtifacts.json",
    )
    p_import.add_argument("--project", required=True, help="Project root directory")
    p_import.add_argument("--push", action="store_true", help="Push imported products to the configured DDC (--push-cache)")
    p_import.add_argument("--engine-sdk", default=None, help="Explicit Engine SDK directory (locates bin/CascadedEditor.exe)")
    p_import.add_argument("--editor", default=None, help="Explicit CascadedEditor.exe path")
    p_import.add_argument("--cache-dir", default=None, help="Pass through CASCADED_ARTIFACT_CACHE_DIR to the importer")
    p_import.add_argument("--cache-url", default=None, help="Pass through CASCADED_ARTIFACT_CACHE_URL to the importer")
    p_import.set_defaults(func=cmd_import_artifacts)

    p_sync = sub.add_parser(
        "sync-artifacts",
        help="Pull/push/verify AssetArtifacts.json products against local shared/HTTP artifact caches",
    )
    p_sync.add_argument("--project", required=True, help="Project root directory")
    p_sync.add_argument("--pull-only", action="store_true", help="Only hydrate missing products from caches (never push)")
    p_sync.add_argument("--push", action="store_true", help="Push local products into configured caches")
    p_sync.add_argument("--verify", action="store_true", help="Verify local CAAssets products against manifest sha256+size")
    p_sync.add_argument("--force", action="store_true", help="Re-fetch and overwrite local mismatching products")
    p_sync.add_argument(
        "--reconcile-guids",
        action="store_true",
        help="Repair manifest assetGuid/importHash from authoritative CAResources/*.meta",
    )
    p_sync.add_argument("--read-only", action="store_true", help="Never write to caches (no backfill, no push)")
    p_sync.add_argument("--cache-dir", default=None, help="Override local L1 cache root directory")
    p_sync.add_argument("--cache-url", default=None, help="Override remote HTTP cache base URL")
    p_sync.add_argument("--timeout", type=float, default=10.0, help="HTTP timeout seconds (default 10)")
    p_sync.set_defaults(func=cmd_sync_artifacts)

    args = parser.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
