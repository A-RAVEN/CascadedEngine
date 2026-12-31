#!/usr/bin/env python3
"""Self-contained standalone game exporter for CascadedEngine (PKG-01).

Exports any compliant CascadedEngine project (2D, 3D, or empty) into a portable,
zero-arg double-clickable directory containing:
- CascadedPlayer.exe + minimal engine runtime DLLs (transitive PE import closure)
- PresentationShaders/ + PresentationShaders.shader-manifests/
- Game/GameScripts.dll + GameScripts.deps.json + project-selected optional package DLLs
- CAAssets/ + CAAssets.shader-manifests/ (copied verbatim, filtered to selected backend(s))
- PlayerManifest.json (declaring single assetRoot="CAAssets")

Strictly excludes: CAResources/, CascadedEditor.exe, CefWebView.dll, cef/, IMGUI*,
WebView2*, EditorShaders/, GPUBackendTester.exe, ShaderLibraryCompiler.exe, .pdb/.ilk,
and pure source files (.cs/.slang/.wav/.meta).
"""
from __future__ import annotations

import argparse
import json
import os
import shutil
import struct
import subprocess
import sys
import uuid
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]

FORBIDDEN_NAME_SUBSTRINGS = (
    "cascadededitor",
    "cefwebview",
    "libcef",
    "imgui",
    "webview2",
    "editorshaders",
    "gpubackendtester",
    "shaderlibrarycompiler",
    "shadercompilerslang",
    "slang-compiler",
    "slang-glslang",
    "libclang",
    "codegen",
)
FORBIDDEN_DIR_NAMES = {"caresources", "cef", "editorshaders", "editor-web", ".cascaded"}
# ASSET-06：导出包（CascadedPlayer）必须零 AssetArtifacts.json 清单。
FORBIDDEN_EXACT_NAMES = {"assetartifacts.json"}
# 导出副本里需要固化 GUID 引用的结构化 JSON 资产后缀。
JSON_ASSET_SUFFIXES = {".scene", ".cue", ".mat", ".mix", ".json"}
FORBIDDEN_EXTS = {
    ".pdb", ".ilk", ".exp", ".lib",
    ".cs", ".slang", ".hslang",
    ".wav", ".ogg", ".mp3", ".flac",
    ".png", ".jpg", ".jpeg", ".tga", ".bmp",
    ".obj", ".fbx", ".gltf", ".glb",
    ".meta",
}


def read_pe_imports(pe_path: Path) -> list[str]:
    """Parse PE32/PE32+ import directory DLL names using only stdlib."""
    data = pe_path.read_bytes()
    if len(data) < 64 or data[:2] != b"MZ":
        return []
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_off + 24 > len(data) or data[pe_off : pe_off + 4] != b"PE\x00\x00":
        return []
    num_sections = struct.unpack_from("<H", data, pe_off + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    opt_off = pe_off + 24
    magic = struct.unpack_from("<H", data, opt_off)[0]
    if magic == 0x20B:  # PE32+
        import_dir_rva, import_dir_size = struct.unpack_from("<II", data, opt_off + 120)
    elif magic == 0x10B:  # PE32
        import_dir_rva, import_dir_size = struct.unpack_from("<II", data, opt_off + 104)
    else:
        return []
    if import_dir_rva == 0 or import_dir_size == 0:
        return []

    sec_off = opt_off + opt_size
    sections: list[tuple[int, int, int, int]] = []
    for i in range(num_sections):
        off = sec_off + i * 40
        vsize, vaddr, rsize, roff = struct.unpack_from("<IIII", data, off + 8)
        sections.append((vaddr, max(vsize, rsize), roff, rsize))

    def rva_to_off(rva: int) -> int | None:
        for vaddr, span, roff, rsize in sections:
            if vaddr <= rva < vaddr + span:
                delta = rva - vaddr
                if delta < rsize:
                    return roff + delta
        return None

    imp_off = rva_to_off(import_dir_rva)
    if imp_off is None:
        return []
    names: list[str] = []
    while imp_off + 20 <= len(data):
        ilt_rva, ts, fwd, name_rva, iat_rva = struct.unpack_from("<IIIII", data, imp_off)
        imp_off += 20
        if ilt_rva == 0 and name_rva == 0 and iat_rva == 0:
            break
        n_off = rva_to_off(name_rva)
        if n_off is None:
            continue
        end = data.find(b"\x00", n_off)
        if end > n_off:
            names.append(data[n_off:end].decode("ascii", errors="ignore"))
    return names


def collect_local_pe_closure(bin_dir: Path, seeds: list[Path]) -> list[Path]:
    """Compute transitive closure of DLLs present in bin_dir imported by seeds."""
    available = {p.name.lower(): p for p in bin_dir.iterdir() if p.is_file()}
    queue = list(seeds)
    visited: dict[str, Path] = {}
    while queue:
        cur = queue.pop(0)
        key = cur.name.lower()
        if key in visited:
            continue
        visited[key] = cur
        for dep in read_pe_imports(cur):
            dep_low = dep.lower()
            if dep_low in available and dep_low not in visited:
                queue.append(available[dep_low])
    return sorted(visited.values(), key=lambda p: p.name.lower())


def copy_shader_library_dir(src_dir: Path, dst_dir: Path, backends: list[str]) -> int:
    """Copy selected backend .shLib files and sibling .shader-manifests."""
    wanted_prefixes = {("vulkan" if b == "vulkan" else "d3d12") for b in backends}
    lib_files = [
        ("vulkan", "VulkanShaderLibrary.shLib"),
        ("d3d12", "D3D12ShaderLibrary.shLib"),
    ]
    copied = 0
    dst_dir.mkdir(parents=True, exist_ok=True)
    src_manifests = src_dir.parent / f"{src_dir.name}.shader-manifests"
    dst_manifests = dst_dir.parent / f"{dst_dir.name}.shader-manifests"
    for key, filename in lib_files:
        if key not in wanted_prefixes:
            continue
        src_lib = src_dir / filename
        if src_lib.is_file():
            shutil.copy2(src_lib, dst_dir / filename)
            copied += 1
            mf = src_manifests / f"{filename}.manifest"
            if mf.is_file():
                dst_manifests.mkdir(parents=True, exist_ok=True)
                shutil.copy2(mf, dst_manifests / mf.name)
    return copied


def copy_runtime_assets(src_assets: Path, dst_assets: Path, backends: list[str]) -> int:
    """Copy CAAssets/ verbatim (filtering unselected backend .shLib) + sibling .shader-manifests."""
    dst_assets.mkdir(parents=True, exist_ok=True)
    wanted_libs = set()
    if "vulkan" in backends:
        wanted_libs.add("vulkanshaderlibrary.shlib")
    if "d3d12" in backends:
        wanted_libs.add("d3d12shaderlibrary.shlib")

    file_count = 0
    if src_assets.is_dir():
        for src in sorted(src_assets.rglob("*")):
            if src.is_symlink():
                continue
            rel = src.relative_to(src_assets)
            if src.is_dir():
                (dst_assets / rel).mkdir(parents=True, exist_ok=True)
                continue
            if not src.is_file():
                continue
            low = src.name.lower()
            if low.endswith(".shlib") and low not in wanted_libs:
                continue
            dst = dst_assets / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dst)
            file_count += 1

    src_manifests = src_assets.parent / "CAAssets.shader-manifests"
    dst_manifests = dst_assets.parent / "CAAssets.shader-manifests"
    if src_manifests.is_dir():
        for mf in sorted(src_manifests.iterdir()):
            if not mf.is_file() or not mf.name.lower().endswith(".manifest"):
                continue
            lib_name = mf.name[: -len(".manifest")].lower()
            if lib_name not in wanted_libs:
                continue
            dst_manifests.mkdir(parents=True, exist_ok=True)
            shutil.copy2(mf, dst_manifests / mf.name)
            file_count += 1
    return file_count


def audit_export_directory(export_dir: Path) -> list[str]:
    """Enforce zero editor/CEF/ImGui/WebView2/CAResources/source-file contamination."""
    violations: list[str] = []
    for item in sorted(export_dir.rglob("*")):
        rel = item.relative_to(export_dir).as_posix()
        low_name = item.name.lower()
        if item.is_dir():
            if low_name in FORBIDDEN_DIR_NAMES:
                violations.append(f"Forbidden directory in export: {rel}")
            continue
        if low_name in FORBIDDEN_EXACT_NAMES:
            violations.append(f"Forbidden artifact manifest in export: {rel}")
            continue
        for bad in FORBIDDEN_NAME_SUBSTRINGS:
            if bad in low_name:
                violations.append(f"Forbidden editor/compiler binary in export: {rel}")
                break
        ext = item.suffix.lower()
        if ext in FORBIDDEN_EXTS:
            violations.append(f"Forbidden source/debug file in export: {rel}")
        if low_name == "scripting.managed.deps.json":
            violations.append(f"Forbidden Scripting.Managed.deps.json in export: {rel}")
    return violations


# ---- ASSET-06: GUID reference freezing for exported runtime assets ----

def _normalize_guid(raw: object) -> str | None:
    if not isinstance(raw, str):
        return None
    text = raw.strip()
    if not text:
        return None
    try:
        return str(uuid.UUID(text))
    except (ValueError, AttributeError, TypeError):
        return None


def _safe_rel_path(raw: object) -> str | None:
    if not isinstance(raw, str):
        return None
    rel = raw.replace("\\", "/").strip()
    if not rel or rel.startswith("/") or ":" in rel:
        return None
    if any(part in ("", ".", "..") for part in rel.split("/")):
        return None
    return rel


def _read_meta_guid(meta_path: Path) -> str | None:
    try:
        doc = json.loads(meta_path.read_text(encoding="utf-8-sig"))
    except Exception:
        return None
    if not isinstance(doc, dict):
        return None
    return _normalize_guid(doc.get("guid"))


def _iter_json_assets(assets_root: Path):
    if not assets_root.is_dir():
        return
    for item in sorted(assets_root.rglob("*")):
        if not item.is_file() or item.is_symlink():
            continue
        if item.suffix.lower() not in JSON_ASSET_SUFFIXES:
            continue
        try:
            doc = json.loads(item.read_text(encoding="utf-8-sig"))
        except Exception:
            continue
        yield item, doc


def _load_manifest_entries(project_root: Path) -> tuple[list[dict], list[str]]:
    manifest_path = project_root / "AssetArtifacts.json"
    if not manifest_path.is_file():
        return [], []
    try:
        doc = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
    except Exception as exc:
        return [], [f"AssetArtifacts.json is not valid JSON: {exc}"]
    if not isinstance(doc, dict) or doc.get("schemaVersion") != 1 or not isinstance(doc.get("entries"), list):
        return [], ["AssetArtifacts.json must be {\"schemaVersion\": 1, \"entries\": [...]}"]
    return [entry for entry in doc["entries"] if isinstance(entry, dict)], []


def build_guid_runtime_index(project_root: Path, src_assets: Path) -> tuple[dict[str, str], list[str]]:
    """Build ``guid → CAAssets runtime relative path`` (read-only, zero writes to the project)."""
    errors: list[str] = []
    guid_to_runtime: dict[str, str] = {}

    # 1) Structured assets in CAAssets/ carry their own header "assetGuid" (copied verbatim).
    for item, doc in _iter_json_assets(src_assets):
        if not isinstance(doc, dict):
            continue
        guid = _normalize_guid(doc.get("assetGuid"))
        if guid is not None:
            guid_to_runtime.setdefault(guid, item.relative_to(src_assets).as_posix())

    # 2) AssetArtifacts.json: product GUID ↔ productPath (authoritative), plus sourcePath → runtime path.
    source_to_runtime: dict[str, str] = {}
    entries, manifest_errors = _load_manifest_entries(project_root)
    errors.extend(manifest_errors)
    for entry in entries:
        guid = _normalize_guid(entry.get("assetGuid"))
        product_rel = _safe_rel_path(entry.get("productPath"))
        source_rel = _safe_rel_path(entry.get("sourcePath"))
        if guid is None or product_rel is None:
            continue
        if source_rel is not None:
            source_to_runtime[source_rel.lower()] = product_rel
        guid_to_runtime[guid] = product_rel

    # 3) Source-side sidecar metas (CAResources/<source>.meta): GUID → current runtime path.
    source_root = project_root / "CAResources"
    if source_root.is_dir():
        for meta in sorted(source_root.rglob("*.meta")):
            if not meta.is_file() or meta.is_symlink():
                continue
            guid = _read_meta_guid(meta)
            if guid is None:
                continue
            rel = meta.relative_to(source_root).as_posix()[: -len(".meta")]
            runtime = source_to_runtime.get(rel.lower(), rel)
            if (src_assets / runtime).is_file():
                guid_to_runtime.setdefault(guid, runtime)
    return guid_to_runtime, errors


def _freeze_document(
    node: object,
    guid_to_runtime: dict[str, str],
    exported_assets: Path,
    counter: list[int],
) -> bool:
    """Rewrite stale GUID-backed runtime paths in place; returns True when anything changed."""
    changed = False
    if isinstance(node, dict):
        # Dual-write asset reference { "guid": ..., "path": ... } (AssetRef / cue clip objects).
        if "guid" in node and set(node.keys()) <= {"guid", "path"}:
            guid = _normalize_guid(node.get("guid"))
            runtime = guid_to_runtime.get(guid) if guid is not None else None
            if runtime is not None and (exported_assets / runtime).is_file() and node.get("path") != runtime:
                node["path"] = runtime
                counter[0] += 1
                changed = True
        # Sibling pairs such as meshGuid/meshPath, shaderGuid/shaderPath, cueGuid/cuePath.
        for key in list(node.keys()):
            if not key.endswith("Path") or not isinstance(node.get(key), str):
                continue
            guid_raw = node.get(key[:-4] + "Guid")
            guid = _normalize_guid(guid_raw) if guid_raw is not None else None
            runtime = guid_to_runtime.get(guid) if guid is not None else None
            if runtime is not None and (exported_assets / runtime).is_file() and node[key] != runtime:
                node[key] = runtime
                counter[0] += 1
                changed = True
        for value in node.values():
            if _freeze_document(value, guid_to_runtime, exported_assets, counter):
                changed = True
    elif isinstance(node, list):
        for idx, item in enumerate(node):
            if isinstance(item, str) and item.lstrip().startswith("{"):
                try:
                    inline = json.loads(item)
                except Exception:
                    inline = None
                if isinstance(inline, dict) and "guid" in inline and set(inline.keys()) <= {"guid", "path"}:
                    guid = _normalize_guid(inline.get("guid"))
                    runtime = guid_to_runtime.get(guid) if guid is not None else None
                    if runtime is not None and (exported_assets / runtime).is_file() and inline.get("path") != runtime:
                        inline["path"] = runtime
                        node[idx] = json.dumps(inline, ensure_ascii=False, separators=(",", ":"))
                        counter[0] += 1
                        changed = True
                        continue
            if _freeze_document(item, guid_to_runtime, exported_assets, counter):
                changed = True
    return changed


def freeze_exported_asset_references(
    project_root: Path,
    src_assets: Path,
    exported_assets: Path,
) -> tuple[int, list[str]]:
    """Freeze GUID-resolved runtime paths into the exported CAAssets copy (source project untouched).

    The exported CascadedPlayer package ships NO AssetArtifacts.json and NO .meta sidecars, so a
    GUID pointing at a moved import product cannot be resolved at runtime; resolving it here and
    writing the current runtime path into the exported copy keeps the player zero-manifest while
    still loading the moved asset. Only references whose resolved target actually exists in the
    exported CAAssets/ are rewritten (never invents paths, never touches missing shader sources).
    """
    guid_to_runtime, errors = build_guid_runtime_index(project_root, src_assets)
    if errors:
        return 0, errors
    counter = [0]
    for item, doc in _iter_json_assets(exported_assets):
        if not isinstance(doc, dict):
            continue
        if _freeze_document(doc, guid_to_runtime, exported_assets, counter):
            item.write_text(json.dumps(doc, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return counter[0], errors


def resolve_project_assembly(
    project_root: Path,
    manifest: dict,
    build_dir: Path,
    explicit_assembly: str | None,
) -> Path | None:
    if explicit_assembly:
        p = Path(explicit_assembly).resolve()
        return p if p.is_file() else None
    mf_asm = manifest.get("gameAssembly")
    if isinstance(mf_asm, str) and mf_asm.strip():
        cand = (project_root / mf_asm).resolve()
        if cand.is_file():
            return cand
    fixture = build_dir / "render-fixtures" / project_root.name / "GameScripts.dll"
    if fixture.is_file():
        return fixture
    return None


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Export a self-contained CascadedEngine standalone game.")
    parser.add_argument("--project", required=True, help="Project directory (e.g. Samples/PhysicsSandbox3D)")
    parser.add_argument("--output", required=True, help="Target export directory (will be created/cleaned)")
    parser.add_argument("--config", choices=["RelWithDebInfo", "Debug"], default="RelWithDebInfo")
    parser.add_argument("--engine-sdk", default=None, help="Engine SDK root directory (defaults to CASCADED_ENGINE_SDK or script parent)")
    parser.add_argument("--build-dir", default=None, help="Override engine build dir (defaults to Engine SDK or out/build/<preset>)")
    parser.add_argument("--backend", choices=["vulkan", "d3d12", "all"], default="vulkan")
    parser.add_argument("--default-backend", choices=["vulkan", "d3d12"], default=None)
    parser.add_argument("--scene", default=None, help="Override defaultScene relative to CAAssets/")
    parser.add_argument("--assembly", default=None, help="Override GameScripts.dll path")
    parser.add_argument("--name", default=None, help="Override projectName in PlayerManifest.json")
    parser.add_argument("--width", type=int, default=1280)
    parser.add_argument("--height", type=int, default=720)
    parser.add_argument("--build-project", action="store_true", help="Build project scripts/shaders before exporting")
    args = parser.parse_args(argv)

    project_root = Path(args.project).resolve()
    if not project_root.is_dir():
        print(f"ERROR: Project directory not found: {project_root}", file=sys.stderr)
        return 1

    tools_dir = Path(__file__).resolve().parent
    sdk_root: Path | None = None
    for cand_raw in (
        args.engine_sdk,
        os.environ.get("CASCADED_ENGINE_SDK"),
        str(tools_dir.parent),
    ):
        if not cand_raw:
            continue
        cand = Path(cand_raw).resolve()
        if (cand / "sdk" / "msbuild" / "Cascaded.Game.props").is_file():
            sdk_root = cand
            break

    preset = "x64-relWithDebugInfo" if args.config == "RelWithDebInfo" else "x64-debug"
    if args.build_dir:
        build_dir = Path(args.build_dir).resolve()
    elif sdk_root is not None and (sdk_root / "bin" / "CascadedPlayer.exe").is_file():
        build_dir = sdk_root
    else:
        build_dir = REPO_ROOT / "out" / "build" / preset
    bin_dir = build_dir / "bin"
    player_exe = bin_dir / "CascadedPlayer.exe"
    if not player_exe.is_file():
        print(f"ERROR: CascadedPlayer.exe not found at {player_exe}. Build engine or pass --engine-sdk / --build-dir.", file=sys.stderr)
        return 1

    if args.build_project:
        if (project_root / "build.py").is_file():
            rc = subprocess.run([sys.executable, str(project_root / "build.py"), "--build-dir", str(build_dir)], cwd=REPO_ROOT).returncode
            if rc != 0:
                print(f"ERROR: Project build.py failed with rc={rc}", file=sys.stderr)
                return rc
        elif (project_root / "Scripting" / "Game" / "Cascaded.Game.csproj").is_file():
            proj_tool = tools_dir / "cascaded_project.py"
            if not proj_tool.is_file():
                print(f"ERROR: cascaded_project.py not found beside export_standalone.py ({proj_tool})", file=sys.stderr)
                return 1
            build_cmd = [sys.executable, "-B", str(proj_tool), "build", str(project_root), "--backend", args.backend]
            if sdk_root is not None:
                build_cmd.extend(["--engine-sdk", str(sdk_root)])
            rc = subprocess.run(build_cmd, cwd=project_root).returncode
            if rc != 0:
                print(f"ERROR: cascaded_project.py build failed with rc={rc}", file=sys.stderr)
                return rc

    manifest: dict = {}
    ed_manifest = project_root / "EditorProject.json"
    if ed_manifest.is_file():
        manifest = json.loads(ed_manifest.read_text(encoding="utf-8-sig"))

    # Run static boundary check before exporting (zero source files allowed in CAAssets/).
    check_assets = tools_dir / "check_assets.py"
    if check_assets.is_file():
        chk = subprocess.run(
            [sys.executable, "-B", str(check_assets), "--project", str(project_root)],
            cwd=project_root,
            capture_output=True,
            text=True,
        )
        if chk.returncode != 0:
            print(f"ERROR: Asset boundary validation failed before export:\n{chk.stdout}\n{chk.stderr}", file=sys.stderr)
            return 1

    game_dll = resolve_project_assembly(project_root, manifest, build_dir, args.assembly)
    if game_dll is None:
        print(
            f"ERROR: Could not locate GameScripts.dll for {project_root}. "
            f"Build the project first or pass --assembly <path>.",
            file=sys.stderr,
        )
        return 1

    backends = ["vulkan", "d3d12"] if args.backend == "all" else [args.backend]
    default_backend = args.default_backend or backends[0]
    if default_backend not in backends:
        print(f"ERROR: --default-backend '{default_backend}' is not included in --backend '{args.backend}'", file=sys.stderr)
        return 1

    src_assets = project_root / "CAAssets"
    if not src_assets.is_dir():
        print(f"ERROR: Project runtime asset directory CAAssets/ not found: {src_assets}", file=sys.stderr)
        return 1

    resolved_assets = src_assets.resolve()
    default_scene = args.scene if args.scene is not None else str(manifest.get("defaultScene", "") or "")
    if default_scene:
        if Path(default_scene).is_absolute():
            print(f"ERROR: Default scene '{default_scene}' must be a relative path inside CAAssets/", file=sys.stderr)
            return 1
        scene_file = (resolved_assets / default_scene.replace("\\", "/")).resolve()
        try:
            scene_rel = scene_file.relative_to(resolved_assets)
        except ValueError:
            print(f"ERROR: Default scene '{default_scene}' escapes CAAssets/", file=sys.stderr)
            return 1
        if str(scene_rel) in ("", ".") or not scene_file.is_file():
            print(f"ERROR: Default scene '{default_scene}' not found under {src_assets}", file=sys.stderr)
            return 1

    # Validate every .cue asset's referenced .aud pre-imported products exist under CAAssets/.
    for cue_file in sorted(src_assets.rglob("*.cue")):
        if not cue_file.is_file():
            continue
        try:
            cue_doc = json.loads(cue_file.read_text(encoding="utf-8-sig"))
        except Exception as exc:
            print(f"ERROR: Malformed cue JSON '{cue_file.relative_to(src_assets)}': {exc}", file=sys.stderr)
            return 1
        data_node = cue_doc.get("data") if isinstance(cue_doc, dict) else None
        clips = data_node.get("Clips") if isinstance(data_node, dict) else None
        if not isinstance(clips, list):
            continue
        for entry in clips:
            clip_rel = None
            if isinstance(entry, str):
                clip_rel = entry.strip()
            elif isinstance(entry, dict) and isinstance(entry.get("path"), str):
                clip_rel = entry["path"].strip()
            if not clip_rel:
                continue
            cand = (resolved_assets / clip_rel.replace("\\", "/")).resolve()
            try:
                cand.relative_to(resolved_assets)
            except ValueError:
                print(
                    f"ERROR: Cue '{cue_file.relative_to(src_assets)}' clip path escapes CAAssets/: '{clip_rel}'",
                    file=sys.stderr,
                )
                return 1
            if not cand.is_file():
                print(
                    f"ERROR: Missing pre-imported audio asset '{clip_rel}' referenced by "
                    f"'{cue_file.relative_to(src_assets)}'. Run project build/import first.",
                    file=sys.stderr,
                )
                return 1

    # Ensure precompiled project shaders exist for every requested backend when project has Shaders/*.slang.
    src_shaders = project_root / "CAResources" / "Shaders"
    if src_shaders.is_dir() and any(src_shaders.rglob("*.slang")):
        slc = bin_dir / "ShaderLibraryCompiler.exe"
        for b in backends:
            lib_name = "VulkanShaderLibrary.shLib" if b == "vulkan" else "D3D12ShaderLibrary.shLib"
            lib_path = src_assets / lib_name
            mf_path = project_root / "CAAssets.shader-manifests" / f"{lib_name}.manifest"
            if not (lib_path.is_file() and mf_path.is_file()):
                if not slc.is_file():
                    print(f"ERROR: Missing precompiled {lib_name} and ShaderLibraryCompiler.exe unavailable.", file=sys.stderr)
                    return 1
                host_backend = "Vulkan" if b == "vulkan" else "D3D12"
                cache_dir = project_root / ".cascaded" / "shader-cache"
                cache_dir.mkdir(parents=True, exist_ok=True)
                rc = subprocess.run(
                    [str(slc), "--host", host_backend, str(project_root / "CAResources"), str(src_assets), str(cache_dir)],
                    cwd=bin_dir,
                ).returncode
                if rc != 0:
                    print(f"ERROR: ShaderLibraryCompiler failed for {b} (rc={rc})", file=sys.stderr)
                    return rc

    export_dir = Path(args.output).resolve()
    if export_dir.exists():
        shutil.rmtree(export_dir)
    export_dir.mkdir(parents=True, exist_ok=True)

    # 1. Copy CascadedPlayer.exe + minimal core runtime modules + PE transitive DLL closure.
    seed_names = [
        "CascadedPlayer.exe",
        "ThreadManager.dll",
        "WindowSystem.dll",
        "IOManager_FS.dll",
        "CAGeneralReourceSystem.dll",
        "CSharpHost.dll",
    ]
    if "vulkan" in backends:
        seed_names.append("VulkanRenderBackend.dll")
    if "d3d12" in backends:
        seed_names.append("D3D12RenderBackend.dll")

    seeds: list[Path] = []
    for name in seed_names:
        p = bin_dir / name
        if not p.is_file():
            print(f"ERROR: Required runtime binary missing: {p}", file=sys.stderr)
            return 1
        seeds.append(p)

    native_bins = collect_local_pe_closure(bin_dir, seeds)
    for nb in native_bins:
        shutil.copy2(nb, export_dir / nb.name)

    # Managed core host assembly (explicitly omit Scripting.Managed.deps.json which lists WebView2!).
    for mname in ("Scripting.Managed.dll", "Scripting.Managed.runtimeconfig.json"):
        mp = bin_dir / mname
        if not mp.is_file():
            print(f"ERROR: Required managed host file missing: {mp}", file=sys.stderr)
            return 1
        shutil.copy2(mp, export_dir / mname)

    # PresentationShaders + sibling PresentationShaders.shader-manifests
    present_copied = copy_shader_library_dir(bin_dir / "PresentationShaders", export_dir / "PresentationShaders", backends)
    if present_copied < len(backends):
        print(f"ERROR: PresentationShaders incomplete under {bin_dir / 'PresentationShaders'}", file=sys.stderr)
        return 1

    # 2. Copy Game/GameScripts.dll + GameScripts.deps.json + project-selected optional packages.
    game_out = export_dir / "Game"
    game_out.mkdir(parents=True, exist_ok=True)
    game_src_dir = game_dll.parent
    optional_packages: list[str] = []
    for item in sorted(game_src_dir.iterdir()):
        if not item.is_file():
            continue
        low = item.name.lower()
        ext = item.suffix.lower()
        if ext in FORBIDDEN_EXTS:
            continue
        if any(bad in low for bad in FORBIDDEN_NAME_SUBSTRINGS):
            continue
        # Skip Scripting.Managed.* and Roslyn analyzer DLLs; host loads root Scripting.Managed.dll.
        if low.startswith("scripting.managed.") or low.startswith("cascaded.assetgenerator."):
            continue
        if ext in {".dll", ".json"}:
            shutil.copy2(item, game_out / item.name)
            if low.startswith("cascaded.") and low.endswith(".dll"):
                optional_packages.append(item.name)

    # 3. Copy CAAssets/ + sibling CAAssets.shader-manifests/ verbatim (ZERO CAResources contact!).
    asset_count = copy_runtime_assets(src_assets, export_dir / "CAAssets", backends)

    # 3b. ASSET-06: freeze GUID-resolved runtime paths into the exported copy (zero manifest, zero bloat).
    frozen_refs, freeze_errors = freeze_exported_asset_references(project_root, src_assets, export_dir / "CAAssets")
    if freeze_errors:
        for message in freeze_errors:
            print(f"ERROR: {message}", file=sys.stderr)
        return 1

    # 4. Write PlayerManifest.json (single assetRoot="CAAssets").
    project_name = args.name or project_root.name
    player_manifest = {
        "schemaVersion": 1,
        "projectName": project_name,
        "defaultScene": default_scene,
        "defaultBackend": default_backend,
        "gameAssembly": "Game/GameScripts.dll",
        "assetRoot": "CAAssets",
        "windowWidth": args.width,
        "windowHeight": args.height,
    }
    (export_dir / "PlayerManifest.json").write_text(
        json.dumps(player_manifest, indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8",
    )

    # 5. Strict post-export contamination audit.
    violations = audit_export_directory(export_dir)
    if violations:
        for v in violations:
            print(f"EXPORT AUDIT VIOLATION: {v}", file=sys.stderr)
        return 1

    total_files = sum(1 for p in export_dir.rglob("*") if p.is_file())
    total_bytes = sum(p.stat().st_size for p in export_dir.rglob("*") if p.is_file())
    print(
        f"EXPORT OK: {export_dir} | project={project_name} | backends={','.join(backends)} "
        f"| files={total_files} ({total_bytes / (1024 * 1024):.2f} MB) "
        f"| assets={asset_count} | frozenRefs={frozen_refs} "
        f"| optionalPackages=[{', '.join(optional_packages)}]"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
