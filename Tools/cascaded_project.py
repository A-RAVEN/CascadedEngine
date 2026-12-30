#!/usr/bin/env python3
"""Shared CLI & UI project scaffold/build/info tool for CascadedEngine (PROJ-01 / PROJ-02).

Works identically when invoked from either:
  - an assembled read-only Engine SDK (<EngineSDK>/tools/cascaded_project.py), or
  - the engine source repository (<RepoRoot>/Tools/cascaded_project.py).

Subcommands:
  new   <targetDir> --name <ProjectName> --template empty|2d|3d [--packages ...] [--engine-sdk <dir>] [--force]
  build <projectDir> [--engine-sdk <dir>] [--backend all|vulkan|d3d12]
  info  <projectDir>
"""
from __future__ import annotations

import argparse
import ctypes
import json
import os
import re
import shutil
import subprocess
import sys
import uuid
from pathlib import Path

CANONICAL_PACKAGES = {
    "math3d": "Math3D",
    "jolt": "Jolt",
    "audio": "Audio",
    "runtimeui": "RuntimeUI",
}
TEMPLATE_DEFAULT_PACKAGES = {
    "empty": [],
    "2d": [],
    "3d": ["Math3D"],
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

    # Stage optional package default resources (e.g. RuntimeUI Shaders/RuntimeUi.slang) verbatim into CAResources/
    # without overwriting any existing template files or running placeholder substitution.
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
            dst = target_dir / "CAResources" / rel
            if dst.exists():
                continue
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dst)
            copied += 1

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


def cmd_info(args: argparse.Namespace) -> int:
    project_root = Path(args.project_dir).resolve()
    manifest_path = project_root / "EditorProject.json"
    has_resources = (project_root / "CAResources").is_dir()
    has_assets = (project_root / "CAAssets").is_dir()
    info: dict[str, object] = {
        "valid": project_root.is_dir() and has_resources,
        "path": str(project_root),
        "name": project_root.name,
        "schemaVersion": 1,
        "engineVersion": "",
        "defaultScene": "",
        "gameAssembly": "",
        "packages": [],
        "hasResources": has_resources,
        "hasAssets": has_assets,
        "error": "",
    }
    if not project_root.is_dir():
        info["error"] = "Directory does not exist"
    elif not has_resources:
        info["error"] = "Missing CAResources/"
    elif manifest_path.is_file():
        try:
            doc = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
            if not isinstance(doc, dict):
                raise ValueError("EditorProject.json root must be a JSON object")
            if isinstance(doc.get("schemaVersion"), int):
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
            info["valid"] = False
            info["error"] = f"Invalid EditorProject.json: {exc}"
    print(json.dumps(info, indent=2, ensure_ascii=False))
    return 0 if info["valid"] else 1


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
        help="Optional package names (repeatable or comma/semicolon-separated: Math3D,Jolt,Audio,RuntimeUI)",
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

    args = parser.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
