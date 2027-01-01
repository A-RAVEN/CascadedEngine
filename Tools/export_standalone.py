#!/usr/bin/env python3
"""Self-contained standalone game exporter for CascadedEngine (PKG-01 + PKG-02).

Exports any compliant CascadedEngine project (2D, 3D, or empty) into a portable,
zero-arg double-clickable directory containing:
- CascadedPlayer.exe + minimal engine runtime DLLs (transitive PE import closure)
- PresentationShaders/ + PresentationShaders.shader-manifests/
- Game/GameScripts.dll + GameScripts.deps.json + project-selected optional package DLLs
- CAAssets/ + CAAssets.shader-manifests/ (copied verbatim or pruned to the reference closure)
- PlayerManifest.json (declaring single assetRoot="CAAssets")

PKG-02 additions:
- Reads optional EditorProject.json "publish" section as defaults (explicit CLI flags win).
- Optional deterministic, read-only reference-closure asset pruning (--prune-assets) with
  ASSET-06 GUID resolution (including moved products), custom structured [GameAsset] support
  and .rml/.rcss/.cue dependency tracing.
- Emits line-flushed `EXPORT_PROGRESS <step>/<total> <message>` lines for the editor UI and
  optional `--report-json <path>` statistics (never written inside the export directory).
- Refuses to clean protected directories, symlink/junction paths, or non-empty directories
  that are not recognizable CascadedEngine export packages.

Strictly excludes: CAResources/, CascadedEditor.exe, CefWebView.dll, cef/, IMGUI*,
WebView2*, EditorShaders/, GPUBackendTester.exe, ShaderLibraryCompiler.exe, .pdb/.ilk,
and pure source files (.cs/.slang/.wav/.meta).
"""
from __future__ import annotations

import argparse
import fnmatch
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import uuid
from collections import deque
from pathlib import Path

# Never write __pycache__ when invoked from a read-only Engine SDK.
sys.dont_write_bytecode = True

_TOOLS_DIR = str(Path(__file__).resolve().parent)
if _TOOLS_DIR not in sys.path:
    sys.path.insert(0, _TOOLS_DIR)

from asset_artifact_manifest import (  # noqa: E402
    BINARY_PRODUCT_EXTS,
    INVALID_PATH_CHARS,
    find_reparse_component,
    has_reparse_point_in_path,
    is_reparse_point,
    load_identity_policy_details,
    looks_like_json_object,
)

REPO_ROOT = Path(__file__).resolve().parents[1]

PROGRESS_TOTAL = 8
PUBLISH_BACKENDS = ("vulkan", "d3d12", "all")
PUBLISH_PROFILES = ("release", "development")
PROTECTED_OUTPUT_DIR_NAMES = (
    "CAResources",
    "CAAssets",
    "CAAssets.shader-manifests",
    "Scripting",
    "obj",
    "bin",
    ".cascaded",
)
PROTECTED_OUTPUT_SEGMENTS_LOWER = {name.lower() for name in PROTECTED_OUTPUT_DIR_NAMES}
EXPORT_MARKER_FILES = ("PlayerManifest.json", "CascadedPlayer.exe")

FORBIDDEN_NAME_SUBSTRINGS = (
    "cascadededitor",
    "scripting.editor",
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
CORE_PROTECTED_ASSEMBLIES = {
    "scripting.managed",
}
CORE_PROTECTED_NATIVE_MODULES = {
    "cascadedplayer",
    "threadmanager",
    "windowsystem",
    "iomanager_fs",
    "cageneralreourcesystem",
    "csharphost",
    "vulkanrenderbackend",
    "d3d12renderbackend",
    "profilerruntime",
}
DIAGNOSTIC_ONLY_MODULES = {
    "profiler_builtin",
}
FORBIDDEN_DIR_NAMES = {"caresources", "cef", "editorshaders", "editor-web", ".cascaded"}
# ASSET-06：导出包（CascadedPlayer）必须零 AssetArtifacts.json 清单。
FORBIDDEN_EXACT_NAMES = {"assetartifacts.json"}
# 导出副本里需要固化 GUID 引用的结构化 JSON 资产后缀。
JSON_ASSET_SUFFIXES = {".scene", ".cue", ".mat", ".mix", ".montage", ".json"}
FORBIDDEN_EXTS = {
    ".pdb", ".ilk", ".exp", ".lib",
    ".cs", ".slang", ".hslang",
    ".wav", ".ogg", ".mp3", ".flac",
    ".png", ".jpg", ".jpeg", ".tga", ".bmp",
    ".obj", ".fbx", ".gltf", ".glb",
    ".meta",
}


def _progress(step: int, message: str) -> None:
    """Line-flushed progress protocol consumed by ImGuiEditorShell streaming runner."""
    print(f"EXPORT_PROGRESS {step}/{PROGRESS_TOTAL} {message}", flush=True)


# ---- Publish settings / path validation helpers (PKG-02) ----

def _normcase_abs(path: Path | str) -> str:
    return os.path.normcase(os.path.abspath(str(path)))


def _same_or_inside(child: Path | str, parent: Path | str) -> bool:
    c = _normcase_abs(child)
    p = _normcase_abs(parent)
    try:
        return os.path.commonpath([c, p]) == p
    except ValueError:
        return False


def _normalize_relative_path(raw: object) -> tuple[str | None, bool]:
    """Return (posix relative path without trailing slash, is_dir_prefix) or (None, is_dir)."""
    if not isinstance(raw, str):
        return None, False
    text = raw.strip().replace("\\", "/")
    if not text:
        return None, False
    if text.startswith("/") or ":" in text or re.match(r"^[A-Za-z]:", text):
        return None, False
    is_dir = text.endswith("/")
    trimmed = text.rstrip("/")
    if not trimmed:
        return None, is_dir
    segments = trimmed.split("/")
    for seg in segments:
        if seg in ("", ".", ".."):
            return None, is_dir
        if seg.endswith(".") or seg.endswith(" "):
            return None, is_dir
        if any(ch in INVALID_PATH_CHARS for ch in seg):
            return None, is_dir
    return "/".join(segments), is_dir


def _list_runtime_files(src_assets: Path) -> dict[str, str]:
    """Deterministically list regular, non-link runtime files under CAAssets/ as {lower rel: actual rel}."""
    files: dict[str, str] = {}
    if not src_assets.is_dir():
        return files
    src_abs = Path(os.path.abspath(str(src_assets)))
    for dirpath, dirnames, filenames in os.walk(str(src_abs), followlinks=False):
        dp = Path(dirpath)
        kept_dirs: list[str] = []
        for d in sorted(dirnames):
            sub = dp / d
            if sub.is_symlink() or is_reparse_point(sub):
                continue
            rel_dir = "" if dp == src_abs else dp.relative_to(src_abs).as_posix()
            sub_rel = f"{rel_dir}/{d}" if rel_dir else d
            if any(part.lower() in ("obj", "bin") for part in sub_rel.split("/")):
                continue
            kept_dirs.append(d)
        dirnames[:] = kept_dirs
        for fn in sorted(filenames):
            fp = dp / fn
            if fp.is_symlink() or is_reparse_point(fp):
                continue
            rel = fp.relative_to(src_abs).as_posix()
            if any(part.lower() in ("obj", "bin") for part in rel.split("/")):
                continue
            files[rel.lower()] = rel
    return dict(sorted(files.items()))


def _validate_asset_seed(
    src_assets: Path,
    files_by_lower: dict[str, str],
    raw: object,
    label: str,
    *,
    require_scene: bool = False,
    allow_dir_prefix: bool = False,
) -> tuple[str | None, bool, str | None]:
    """Validate an asset-relative seed entry; returns (canonical rel or dir prefix, is_dir, error)."""
    normalized, is_dir = _normalize_relative_path(raw)
    if normalized is None:
        return None, False, f"{label} '{raw}' is not a safe relative path inside CAAssets/"
    if is_dir and not allow_dir_prefix:
        return None, True, f"{label} '{raw}' must reference a file, not a directory"
    rep = find_reparse_component(src_assets, normalized)
    if rep is not None:
        return None, is_dir, f"{label} '{raw}' crosses a symlink/reparse point '{rep}'"
    full = src_assets / normalized
    if require_scene:
        if is_dir or not normalized.lower().endswith(".scene"):
            return None, is_dir, f"{label} '{raw}' must be a .scene path inside CAAssets/"
        canon = files_by_lower.get(normalized.lower())
        if canon is None:
            return None, False, f"{label} '{raw}' not found under {src_assets}"
        return canon, False, None
    if is_dir:
        if not full.is_dir():
            return None, True, f"{label} '{raw}' directory not found under {src_assets}"
        prefix = files_by_lower.get(normalized.lower())
        return prefix or normalized, True, None
    canon = files_by_lower.get(normalized.lower())
    if canon is not None:
        return canon, False, None
    if allow_dir_prefix and full.is_dir():
        return normalized, True, None
    return None, False, f"{label} '{raw}' not found under {src_assets}"


def _validate_publish_output_dir(project_root: Path, raw_output: object, sdk_root: Path | None) -> str | None:
    if not isinstance(raw_output, str):
        return "E_PUBLISH_OUTPUT: publish.outputDir must be a string"
    text = raw_output.strip()
    if not text:
        return None
    if text.startswith(("/", "\\")) or ":" in text or re.match(r"^[A-Za-z]:", text):
        return "E_PUBLISH_OUTPUT: publish.outputDir must be a project-relative path (absolute paths rejected)"
    normalized = text.replace("\\", "/").rstrip("/")
    segments = normalized.split("/")
    for seg in segments:
        if seg in ("", ".", ".."):
            return "E_PUBLISH_OUTPUT: publish.outputDir must not contain empty/'.'/'..' segments"
        if seg.endswith(".") or seg.endswith(" "):
            return "E_PUBLISH_OUTPUT: publish.outputDir segments must not end with dot/space"
        if any(ch in INVALID_PATH_CHARS for ch in seg):
            return "E_PUBLISH_OUTPUT: publish.outputDir contains illegal characters"
    if segments[0].lower() in PROTECTED_OUTPUT_SEGMENTS_LOWER:
        return f"E_PUBLISH_OUTPUT: publish.outputDir must not target protected directory '{segments[0]}/'"
    candidate = Path(os.path.abspath(str(project_root / normalized)))
    return validate_export_output_dir(candidate, project_root, sdk_root)


def validate_export_output_dir(export_dir: Path, project_root: Path, sdk_root: Path | None) -> str | None:
    """Refuse protected dirs, reparse points, project root/ancestors, SDK and non-export non-empty dirs."""
    lexical = Path(os.path.abspath(str(export_dir)))
    rep = has_reparse_point_in_path(lexical)
    if rep is not None:
        return f"E_EXPORT_OUTPUT_REPARSE: output directory path crosses a symlink/reparse point: {rep}"
    if os.path.lexists(str(lexical)) and is_reparse_point(lexical):
        return f"E_EXPORT_OUTPUT_REPARSE: output directory is a symlink/reparse point: {lexical}"
    if _same_or_inside(project_root, lexical):
        return f"E_EXPORT_OUTPUT_PROTECTED: output directory must not be the project root or an ancestor: {lexical}"
    for name in PROTECTED_OUTPUT_DIR_NAMES:
        protected = project_root / name
        if _same_or_inside(lexical, protected):
            return f"E_EXPORT_OUTPUT_PROTECTED: output directory must not live inside {name}/: {lexical}"
    if sdk_root is not None:
        sdk_abs = Path(os.path.abspath(str(sdk_root)))
        if _same_or_inside(lexical, sdk_abs) and not _same_or_inside(lexical, project_root):
            return f"E_EXPORT_OUTPUT_PROTECTED: output directory must not live inside read-only Engine SDK: {lexical}"
    if os.path.lexists(str(lexical)):
        if not os.path.isdir(str(lexical)):
            return f"E_EXPORT_OUTPUT_NOT_DIR: output path exists and is not a directory: {lexical}"
        entries = os.listdir(str(lexical))
        if entries:
            if not any(os.path.isfile(os.path.join(str(lexical), marker)) for marker in EXPORT_MARKER_FILES):
                return (
                    "E_EXPORT_OUTPUT_NOT_EXPORT: refusing to clean non-empty output directory that is not an "
                    f"existing CascadedEngine export (missing PlayerManifest.json / CascadedPlayer.exe): {lexical}"
                )
    return None


def load_publish_settings(
    project_root: Path,
    manifest: dict,
    src_assets: Path,
    sdk_root: Path | None = None,
) -> tuple[dict, list[str]]:
    """Read & validate optional EditorProject.json 'publish' section with CLI-compatible defaults."""
    root_name = manifest.get("name") if isinstance(manifest.get("name"), str) and manifest.get("name").strip() else project_root.name
    root_scene = manifest.get("defaultScene") if isinstance(manifest.get("defaultScene"), str) else ""
    settings: dict = {
        "present": False,
        "title": root_name.strip(),
        "defaultScene": root_scene.strip(),
        "includedScenes": [],
        "alwaysInclude": [],
        "backends": "vulkan",
        "defaultBackend": "vulkan",
        "windowWidth": 1280,
        "windowHeight": 720,
        "fullscreen": False,
        "outputDir": "",
        "pruneAssets": False,
        "profile": "release",
        "excludeAssemblies": [],
        "includeModules": [],
        "excludeModules": [],
    }
    errors: list[str] = []
    if "publish" not in manifest:
        return settings, errors
    raw = manifest.get("publish")
    if not isinstance(raw, dict):
        return settings, ["E_PUBLISH_CONFIG: EditorProject.json 'publish' must be a JSON object"]
    settings["present"] = True

    if "title" in raw:
        if isinstance(raw["title"], str):
            if any(ord(ch) < 0x20 or ord(ch) == 0x7F for ch in raw["title"]):
                errors.append("E_PUBLISH_CONFIG: publish.title must not contain control characters")
            else:
                trimmed = raw["title"].strip()
                if trimmed:
                    settings["title"] = trimmed
        else:
            errors.append("E_PUBLISH_CONFIG: publish.title must be a string")

    if "defaultScene" in raw:
        if isinstance(raw["defaultScene"], str):
            settings["defaultScene"] = raw["defaultScene"].strip()
        else:
            errors.append("E_PUBLISH_CONFIG: publish.defaultScene must be a string")

    if "includedScenes" in raw:
        if isinstance(raw["includedScenes"], list) and all(isinstance(v, str) for v in raw["includedScenes"]):
            settings["includedScenes"] = [v.strip() for v in raw["includedScenes"]]
        else:
            errors.append("E_PUBLISH_CONFIG: publish.includedScenes must be an array of strings")

    if "alwaysInclude" in raw:
        if isinstance(raw["alwaysInclude"], list) and all(isinstance(v, str) for v in raw["alwaysInclude"]):
            settings["alwaysInclude"] = [v.strip() for v in raw["alwaysInclude"]]
        else:
            errors.append("E_PUBLISH_CONFIG: publish.alwaysInclude must be an array of strings")

    if "backends" in raw:
        if isinstance(raw["backends"], str) and raw["backends"] in PUBLISH_BACKENDS:
            settings["backends"] = raw["backends"]
        else:
            errors.append(f"E_PUBLISH_CONFIG: publish.backends must be one of {PUBLISH_BACKENDS}")

    if "defaultBackend" in raw:
        if isinstance(raw["defaultBackend"], str) and raw["defaultBackend"] in ("vulkan", "d3d12"):
            settings["defaultBackend"] = raw["defaultBackend"]
        else:
            errors.append("E_PUBLISH_CONFIG: publish.defaultBackend must be 'vulkan' or 'd3d12'")
    elif settings["backends"] in ("vulkan", "d3d12"):
        settings["defaultBackend"] = settings["backends"]

    if settings["backends"] != "all" and settings["defaultBackend"] != settings["backends"]:
        errors.append(
            f"E_PUBLISH_CONFIG: publish.defaultBackend '{settings['defaultBackend']}' "
            f"is not included in publish.backends '{settings['backends']}'"
        )

    if "windowWidth" in raw:
        val = raw["windowWidth"]
        if isinstance(val, bool) or not isinstance(val, int) or val < 320 or val > 7680:
            errors.append("E_PUBLISH_CONFIG: publish.windowWidth must be an integer in [320, 7680]")
        else:
            settings["windowWidth"] = val

    if "windowHeight" in raw:
        val = raw["windowHeight"]
        if isinstance(val, bool) or not isinstance(val, int) or val < 240 or val > 4320:
            errors.append("E_PUBLISH_CONFIG: publish.windowHeight must be an integer in [240, 4320]")
        else:
            settings["windowHeight"] = val

    if "fullscreen" in raw:
        if isinstance(raw["fullscreen"], bool):
            settings["fullscreen"] = raw["fullscreen"]
        else:
            errors.append("E_PUBLISH_CONFIG: publish.fullscreen must be a JSON boolean")

    if "pruneAssets" in raw:
        if isinstance(raw["pruneAssets"], bool):
            settings["pruneAssets"] = raw["pruneAssets"]
        else:
            errors.append("E_PUBLISH_CONFIG: publish.pruneAssets must be a JSON boolean")

    if "outputDir" in raw:
        raw_out = raw["outputDir"]
        if isinstance(raw_out, str):
            settings["outputDir"] = raw_out.strip()
            out_err = _validate_publish_output_dir(project_root, raw_out, sdk_root)
            if out_err is not None:
                errors.append(out_err)
        else:
            errors.append("E_PUBLISH_CONFIG: publish.outputDir must be a string")

    if "profile" in raw:
        raw_profile = raw["profile"]
        if isinstance(raw_profile, str) and raw_profile.strip() in PUBLISH_PROFILES:
            settings["profile"] = raw_profile.strip()
        else:
            errors.append(f"E_PUBLISH_CONFIG: publish.profile must be one of {PUBLISH_PROFILES}")

    for field_name in ("excludeAssemblies", "includeModules", "excludeModules"):
        if field_name in raw:
            val = raw[field_name]
            if isinstance(val, list) and all(isinstance(v, str) for v in val):
                settings[field_name] = [v.strip() for v in val]
            else:
                errors.append(f"E_PUBLISH_CONFIG: publish.{field_name} must be an array of strings")

    rule_errors = validate_assembly_and_module_rules(
        settings["profile"],
        settings["excludeAssemblies"],
        settings["includeModules"],
        settings["excludeModules"],
        main_game_assembly_stem=_extract_manifest_game_stem(manifest),
    )
    errors.extend(rule_errors)

    files_by_lower = _list_runtime_files(src_assets)
    if settings["defaultScene"]:
        _canon, _is_dir, err = _validate_asset_seed(
            src_assets, files_by_lower, settings["defaultScene"], "publish.defaultScene", require_scene=True
        )
        if err is not None:
            errors.append(f"E_PUBLISH_SCENE: {err}")
    elif settings["pruneAssets"]:
        errors.append("E_PUBLISH_SCENE: publish.defaultScene must be non-empty when publish.pruneAssets is true")
    for idx, entry in enumerate(settings["includedScenes"]):
        _canon, _is_dir, err = _validate_asset_seed(
            src_assets, files_by_lower, entry, f"publish.includedScenes[{idx}]", require_scene=True
        )
        if err is not None:
            errors.append(f"E_PUBLISH_SCENE: {err}")
    for idx, entry in enumerate(settings["alwaysInclude"]):
        _canon, _is_dir, err = _validate_asset_seed(
            src_assets, files_by_lower, entry, f"publish.alwaysInclude[{idx}]", allow_dir_prefix=True
        )
        if err is not None:
            errors.append(f"E_PUBLISH_SEED: {err}")

    return settings, errors


# ---- Reference-closure asset pruning (PKG-02 D2) ----

_MARKUP_ATTR_RE = re.compile(r"""\b(?:href|src)\s*=\s*(?:"([^"]*)"|'([^']*)')""", re.IGNORECASE)
_CSS_URL_RE = re.compile(r"""url\(\s*(?:"([^"]*)"|'([^']*)'|([^)\s"']+))\s*\)""", re.IGNORECASE)
_CSS_IMPORT_RE = re.compile(r"""@import\s+(?:"([^"]*)"|'([^']*)')""", re.IGNORECASE)
_CSS_COMMENT_RE = re.compile(r"/\*.*?\*/", re.DOTALL)
_HTML_COMMENT_RE = re.compile(r"<!--.*?-->", re.DOTALL)


def _normalize_ref_against(base_dir_rel: str, raw: str) -> tuple[str | None, bool]:
    """Resolve a relative ref against a directory inside CAAssets/. Returns (rel or None, escaped)."""
    text = raw.strip().replace("\\", "/")
    if not text:
        return None, False
    if text.startswith("/") or ":" in text:
        return None, True
    parts = [p for p in base_dir_rel.split("/") if p] if base_dir_rel else []
    for seg in text.split("/"):
        if seg in ("", "."):
            continue
        if seg == "..":
            if not parts:
                return None, True
            parts.pop()
            continue
        parts.append(seg)
    if not parts:
        return None, False
    return "/".join(parts), False


def _try_parse_inline_json(text: str) -> object | None:
    stripped = text.strip()
    if not stripped.startswith("{"):
        return None
    try:
        return json.loads(stripped)
    except Exception:
        return None


def _resolve_asset_ref(
    guid_raw: object,
    path_raw: object,
    guid_to_runtime: dict[str, str],
    files_by_lower: dict[str, str],
    base_dir_rel: str = "",
) -> str | None:
    """GUID-first reference resolution; falls back to a relative runtime path."""
    guid = _normalize_guid(guid_raw) if isinstance(guid_raw, str) else None
    if guid is not None:
        runtime = guid_to_runtime.get(guid)
        if runtime:
            canon = files_by_lower.get(runtime.lower())
            if canon is not None:
                return canon
    if isinstance(path_raw, str) and path_raw.strip():
        rel, escaped = _normalize_ref_against(base_dir_rel, path_raw)
        if rel is not None and not escaped:
            canon = files_by_lower.get(rel.lower())
            if canon is not None:
                return canon
    return None


def _collect_json_targets(
    node: object,
    guid_to_runtime: dict[str, str],
    files_by_lower: dict[str, str],
    base_dir_rel: str,
    out_targets: set[str],
) -> None:
    if isinstance(node, dict):
        if "guid" in node and set(node.keys()) <= {"guid", "path"}:
            target = _resolve_asset_ref(node.get("guid"), node.get("path"), guid_to_runtime, files_by_lower, base_dir_rel)
            if target is not None:
                out_targets.add(target)
            return
        lower_keys = {k.lower(): k for k in node.keys()}
        for key, value in node.items():
            low_key = key.lower()
            if low_key.endswith("guid") and isinstance(value, str):
                base = low_key[:-4]
                hint_key = lower_keys.get(base + "path")
                hint = node.get(hint_key) if hint_key is not None else None
                target = _resolve_asset_ref(value, hint if isinstance(hint, str) else None,
                                           guid_to_runtime, files_by_lower, base_dir_rel)
                if target is not None:
                    out_targets.add(target)
        for value in node.values():
            _collect_json_targets(value, guid_to_runtime, files_by_lower, base_dir_rel, out_targets)
    elif isinstance(node, list):
        for item in node:
            if isinstance(item, str) and item.lstrip().startswith("{"):
                parsed = _try_parse_inline_json(item)
                if isinstance(parsed, (dict, list)):
                    _collect_json_targets(parsed, guid_to_runtime, files_by_lower, base_dir_rel, out_targets)
                    continue
            _collect_json_targets(item, guid_to_runtime, files_by_lower, base_dir_rel, out_targets)
    elif isinstance(node, str):
        stripped = node.strip()
        if not stripped:
            return
        if stripped.startswith("{"):
            parsed = _try_parse_inline_json(stripped)
            if isinstance(parsed, (dict, list)):
                _collect_json_targets(parsed, guid_to_runtime, files_by_lower, base_dir_rel, out_targets)
                return
        rel, escaped = _normalize_ref_against("", stripped)
        if rel is not None and not escaped:
            canon = files_by_lower.get(rel.lower())
            if canon is not None:
                out_targets.add(canon)


def _resolve_cue_clips(
    doc: object,
    guid_to_runtime: dict[str, str],
    files_by_lower: dict[str, str],
    cue_rel: str,
) -> tuple[list[str], list[str]]:
    """Unified GUID-first .cue/.mix clip resolution (plain strings, dual-write objects, inline JSON)."""
    targets: list[str] = []
    errors: list[str] = []
    data_node = doc.get("data") if isinstance(doc, dict) else None
    clips = data_node.get("Clips") if isinstance(data_node, dict) else None
    if not isinstance(clips, list):
        return targets, errors
    for idx, entry in enumerate(clips):
        guid_raw: object = None
        path_raw: object = None
        if isinstance(entry, str):
            text = entry.strip()
            if not text:
                continue
            if text.startswith("{"):
                parsed = _try_parse_inline_json(text)
                if isinstance(parsed, dict):
                    guid_raw = parsed.get("guid")
                    path_raw = parsed.get("path")
                else:
                    path_raw = text
            else:
                path_raw = text
        elif isinstance(entry, dict):
            guid_raw = entry.get("guid")
            path_raw = entry.get("path")
        else:
            continue
        if guid_raw is None and (not isinstance(path_raw, str) or not path_raw.strip()):
            continue
        target = _resolve_asset_ref(guid_raw, path_raw, guid_to_runtime, files_by_lower)
        if target is not None:
            targets.append(target)
            continue
        if isinstance(path_raw, str) and path_raw.strip():
            rel, escaped = _normalize_ref_against("", path_raw)
            if escaped or rel is None:
                errors.append(f"E_CUE_CLIP_ESCAPE: Cue '{cue_rel}' clip path escapes CAAssets/: '{path_raw}'")
            else:
                errors.append(
                    f"E_CUE_CLIP_MISSING: Missing pre-imported audio asset '{path_raw}' referenced by "
                    f"'{cue_rel}'. Run project build/import first."
                )
        else:
            errors.append(
                f"E_CUE_CLIP_MISSING: Cue '{cue_rel}' clip[{idx}] guid={guid_raw!r} cannot be resolved under CAAssets/"
            )
    return targets, errors


def _scan_markup_refs(text: str, base_dir_rel: str, files_by_lower: dict[str, str]) -> tuple[set[str], list[str]]:
    refs: set[str] = set()
    errors: list[str] = []
    stripped = _HTML_COMMENT_RE.sub("", _CSS_COMMENT_RE.sub("", text))
    raw_candidates: list[str] = []
    for match in _MARKUP_ATTR_RE.finditer(stripped):
        raw_candidates.append(match.group(1) if match.group(1) is not None else (match.group(2) or ""))
    for match in _CSS_URL_RE.finditer(stripped):
        value = next((g for g in match.groups() if g is not None), "")
        raw_candidates.append(value)
    for match in _CSS_IMPORT_RE.finditer(stripped):
        raw_candidates.append(match.group(1) if match.group(1) is not None else (match.group(2) or ""))
    for raw in raw_candidates:
        ref = raw.strip()
        if not ref:
            continue
        low = ref.lower()
        if low.startswith(("http://", "https://", "data:", "#", "//", "mailto:", "javascript:")):
            continue
        ref = ref.split("#", 1)[0].split("?", 1)[0].strip()
        if not ref:
            continue
        resolved: str | None = None
        cur_rel, cur_escaped = _normalize_ref_against(base_dir_rel, ref)
        if cur_escaped:
            errors.append(f"E_MARKUP_REF_ESCAPE: reference '{raw}' escapes CAAssets/")
            continue
        if cur_rel is not None:
            resolved = files_by_lower.get(cur_rel.lower())
        if resolved is None and base_dir_rel:
            root_rel, root_escaped = _normalize_ref_against("", ref)
            if not root_escaped and root_rel is not None:
                resolved = files_by_lower.get(root_rel.lower())
        if resolved is not None:
            refs.add(resolved)
    return refs, errors


def compute_reachable_assets(
    project_root: Path,
    src_assets: Path,
    default_scene: str,
    included_scenes: list[str],
    always_include: list[str],
    backends: list[str],
) -> tuple[set[str], list[str], list[str]]:
    """Read-only deterministic BFS reference closure over CAAssets/.

    Returns (reachable_actual_rel_paths, seed_descriptors, errors). Missing explicit seeds fail closed.
    """
    errors: list[str] = []
    seeds: list[str] = []
    if not src_assets.is_dir():
        return set(), [], [f"E_PRUNE_ROOT: CAAssets directory not found: {src_assets}"]
    files_by_lower = _list_runtime_files(src_assets)
    guid_to_runtime, manifest_errors = build_guid_runtime_index(project_root, src_assets)
    errors.extend(manifest_errors)
    policies, _custom, policy_errors = load_identity_policy_details(project_root)
    errors.extend(policy_errors)

    seed_files: set[str] = set()

    default_text = (default_scene or "").strip() if isinstance(default_scene, str) else ""
    if not default_text:
        errors.append("E_PRUNE_SEED: defaultScene is required and must be non-empty when asset pruning is enabled")
    else:
        canon, _is_dir, err = _validate_asset_seed(
            src_assets, files_by_lower, default_text, "defaultScene", require_scene=True
        )
        if err is not None:
            errors.append(f"E_PRUNE_SEED: {err}")
        elif canon is not None:
            seed_files.add(canon)
            seeds.append(canon)

    for idx, entry in enumerate(included_scenes or []):
        canon, _is_dir, err = _validate_asset_seed(
            src_assets, files_by_lower, entry, f"includedScenes[{idx}]", require_scene=True
        )
        if err is not None:
            errors.append(f"E_PRUNE_SEED: {err}")
        elif canon is not None:
            seed_files.add(canon)
            seeds.append(canon)

    for idx, entry in enumerate(always_include or []):
        normalized, is_dir = _normalize_relative_path(entry)
        if normalized is None:
            errors.append(f"E_PRUNE_SEED: alwaysInclude[{idx}] '{entry}' is not a safe relative path inside CAAssets/")
            continue
        canon, dir_prefix, err = _validate_asset_seed(
            src_assets, files_by_lower, entry, f"alwaysInclude[{idx}]", allow_dir_prefix=True
        )
        if err is not None:
            errors.append(f"E_PRUNE_SEED: {err}")
            continue
        seeds.append(str(entry).strip())
        full = src_assets / normalized
        if is_dir or dir_prefix or full.is_dir():
            prefix = normalized.rstrip("/").lower()
            matched = [rel for key, rel in files_by_lower.items()
                       if key == prefix or key.startswith(prefix + "/")]
            seed_files.update(matched)
        elif canon is not None:
            seed_files.add(canon)

    has_shader_sources = False
    src_shaders = project_root / "CAResources" / "Shaders"
    if src_shaders.is_dir() and any(src_shaders.rglob("*.slang")):
        has_shader_sources = True
    any_shlib_present = any(key.endswith(".shlib") for key in files_by_lower)
    for backend in backends:
        lib_name = "VulkanShaderLibrary.shLib" if backend == "vulkan" else "D3D12ShaderLibrary.shLib"
        canon = files_by_lower.get(lib_name.lower())
        if canon is not None:
            seed_files.add(canon)
            seeds.append(canon)
        elif has_shader_sources or any_shlib_present:
            errors.append(f"E_PRUNE_SEED: selected backend shader library missing: {lib_name}")

    if errors:
        return set(), sorted(set(seeds)), errors

    reachable: set[str] = set(seed_files)
    queue: deque[str] = deque(sorted(seed_files))
    scanned: set[str] = set()
    skip_json_exts = set(BINARY_PRODUCT_EXTS) | {".shlib", ".rml", ".rcss", ".ttf", ".ttc", ".otf"}

    while queue:
        rel = queue.popleft()
        key = rel.lower()
        if key in scanned:
            continue
        scanned.add(key)
        path = src_assets / rel
        if not path.is_file():
            continue
        ext = path.suffix.lower()
        base_dir = rel.rsplit("/", 1)[0] if "/" in rel else ""
        targets: set[str] = set()
        if ext in (".rml", ".rcss"):
            try:
                text = path.read_text(encoding="utf-8-sig", errors="replace")
            except OSError:
                continue
            refs, ref_errors = _scan_markup_refs(text, base_dir, files_by_lower)
            targets.update(refs)
            errors.extend(ref_errors)
        elif ext == ".anim":
            # CAAN v1 header: magic(4) + version(4) + duration(4) + defaultLoop(1) + targetSkeletonGuidLen(4) + utf8
            try:
                raw_anim = path.read_bytes()
                if len(raw_anim) >= 17 and raw_anim[:4] == b"CAAN":
                    guid_len = struct.unpack_from("<i", raw_anim, 13)[0]
                    if 0 < guid_len <= len(raw_anim) - 17:
                        skel_guid = raw_anim[17 : 17 + guid_len].decode("utf-8", errors="ignore")
                        resolved_skel = _resolve_asset_ref(skel_guid, None, guid_to_runtime, files_by_lower)
                        if resolved_skel is not None:
                            targets.add(resolved_skel)
            except OSError:
                pass
        elif ext not in skip_json_exts and looks_like_json_object(path):
            try:
                doc = json.loads(path.read_text(encoding="utf-8-sig"))
            except Exception as exc:
                if ext in (".cue", ".mix"):
                    errors.append(f"E_MALFORMED_CUE: Malformed cue JSON '{rel}': {exc}")
                continue
            if ext in (".cue", ".mix"):
                clip_targets, clip_errors = _resolve_cue_clips(doc, guid_to_runtime, files_by_lower, rel)
                targets.update(clip_targets)
                errors.extend(clip_errors)
            _collect_json_targets(doc, guid_to_runtime, files_by_lower, base_dir, targets)
        for target in sorted(targets):
            if target not in reachable:
                reachable.add(target)
                queue.append(target)

    return reachable, sorted(set(seeds)), errors


def _preflight_cues(
    src_assets: Path,
    guid_to_runtime: dict[str, str],
    files_by_lower: dict[str, str],
    cue_rels: list[str],
) -> list[str]:
    errors: list[str] = []
    for rel in sorted(set(cue_rels)):
        path = src_assets / rel
        if not path.is_file():
            continue
        try:
            doc = json.loads(path.read_text(encoding="utf-8-sig"))
        except Exception as exc:
            errors.append(f"Malformed cue JSON '{rel}': {exc}")
            continue
        _targets, clip_errors = _resolve_cue_clips(doc, guid_to_runtime, files_by_lower, rel)
        errors.extend(clip_errors)
    return errors


def _normalize_module_stem(name: str) -> str:
    text = name.strip()
    if text.lower().endswith(".dll"):
        text = text[:-4]
    return text


def _extract_manifest_game_stem(manifest: dict) -> str:
    mf_asm = manifest.get("gameAssembly")
    if isinstance(mf_asm, str) and mf_asm.strip():
        return Path(mf_asm.strip().replace("\\", "/")).stem
    return "GameScripts"


def _is_forbidden_editor_name(name: str) -> bool:
    low = name.strip().lower()
    return any(bad in low for bad in FORBIDDEN_NAME_SUBSTRINGS)


def _wildcard_star_match(text: str, pattern: str) -> bool:
    """Strict '*'-only wildcard match (matches C# EditorPublishSettings.WildcardMatch semantics)."""
    regex = "^" + re.escape(pattern).replace(r"\*", ".*") + "$"
    return re.match(regex, text) is not None


def _matches_assembly_pattern(candidate_name: str, pattern: str) -> bool:
    """Case-insensitive match against both assembly stem and filename.dll (exact or '*' wildcard)."""
    pat = pattern.strip().lower()
    if not pat:
        return False
    cand = candidate_name.strip().lower()
    stem = cand[:-4] if cand.endswith(".dll") else cand
    pat_stem = pat[:-4] if pat.endswith(".dll") else pat
    return _wildcard_star_match(stem, pat_stem) or _wildcard_star_match(cand, pat)


def _validate_rule_entry(raw: object, label: str, *, allow_wildcard: bool) -> str | None:
    if not isinstance(raw, str):
        return f"E_PUBLISH_RULE: {label} entry must be a string"
    text = raw.strip()
    if not text:
        return f"E_PUBLISH_RULE: {label} entry must not be empty"
    if any(ord(ch) < 0x20 or ord(ch) == 0x7F for ch in text):
        return f"E_PUBLISH_RULE: {label} '{text}' must not contain control characters"
    if "/" in text or "\\" in text or ":" in text or ".." in text:
        return f"E_PUBLISH_RULE: {label} '{text}' must not contain path separators or '..'"
    if any(ch in '<>"|?[]' for ch in text):
        return f"E_PUBLISH_RULE: {label} '{text}' contains illegal filename or glob-class characters"
    if not allow_wildcard and "*" in text:
        return f"E_PUBLISH_RULE: {label} '{text}' does not support wildcards"
    if allow_wildcard and text.replace("*", "").replace(".", "").strip() == "":
        return f"E_PUBLISH_RULE: {label} '{text}' wildcard pattern is too broad"
    return None


def validate_assembly_and_module_rules(
    profile: str,
    exclude_assemblies: list[str],
    include_modules: list[str],
    exclude_modules: list[str],
    *,
    main_game_assembly_stem: str = "GameScripts",
) -> list[str]:
    """Validate PKG-03 profile / excludeAssemblies / includeModules / excludeModules rules."""
    errors: list[str] = []
    if profile not in PUBLISH_PROFILES:
        errors.append(f"E_PUBLISH_CONFIG: profile must be one of {PUBLISH_PROFILES} (got {profile!r})")

    protected_assemblies = set(CORE_PROTECTED_ASSEMBLIES)
    if main_game_assembly_stem:
        protected_assemblies.add(main_game_assembly_stem.strip().lower())
    protected_assemblies.add("gamescripts")

    for idx, pat in enumerate(exclude_assemblies or []):
        err = _validate_rule_entry(pat, f"excludeAssemblies[{idx}]", allow_wildcard=True)
        if err is not None:
            errors.append(err)
            continue
        for core in sorted(protected_assemblies):
            if _matches_assembly_pattern(core, pat):
                errors.append(
                    f"E_PUBLISH_PROTECTED_ASSEMBLY: excludeAssemblies pattern '{pat}' "
                    f"cannot exclude required runtime assembly '{core}'"
                )

    inc_stems: set[str] = set()
    for idx, mod in enumerate(include_modules or []):
        err = _validate_rule_entry(mod, f"includeModules[{idx}]", allow_wildcard=False)
        if err is not None:
            errors.append(err)
            continue
        stem = _normalize_module_stem(mod)
        low = stem.lower()
        if _is_forbidden_editor_name(stem) or _is_forbidden_editor_name(mod):
            errors.append(
                f"E_PUBLISH_FORBIDDEN_MODULE: editor/compiler module '{mod}' "
                f"is strictly forbidden in standalone exports under any profile"
            )
            continue
        if profile == "release" and low in DIAGNOSTIC_ONLY_MODULES:
            errors.append(
                f"E_PUBLISH_MODULE_PROFILE: diagnostic module '{mod}' cannot be included in profile 'release' "
                f"(use profile 'development')"
            )
            continue
        inc_stems.add(low)

    exc_stems: set[str] = set()
    for idx, mod in enumerate(exclude_modules or []):
        err = _validate_rule_entry(mod, f"excludeModules[{idx}]", allow_wildcard=False)
        if err is not None:
            errors.append(err)
            continue
        stem = _normalize_module_stem(mod)
        low = stem.lower()
        if low in CORE_PROTECTED_NATIVE_MODULES or low in protected_assemblies:
            errors.append(
                f"E_PUBLISH_PROTECTED_MODULE: excludeModules cannot exclude required runtime module '{mod}'"
            )
            continue
        exc_stems.add(low)

    conflicts = sorted(inc_stems & exc_stems)
    for item in conflicts:
        errors.append(
            f"E_PUBLISH_MODULE_CONFLICT: module '{item}' appears in both includeModules and excludeModules"
        )
    return errors


class ClrMetadataError(ValueError):
    """Raised when a managed PE carries malformed or truncated ECMA-335 CLI metadata."""


def _parse_pe_layout(data: bytes) -> dict | None:
    """Parse PE32/PE32+ header, data directories, and section table (stdlib-only)."""
    if len(data) < 64 or data[:2] != b"MZ":
        return None
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_off + 24 > len(data) or data[pe_off : pe_off + 4] != b"PE\x00\x00":
        return None
    num_sections = struct.unpack_from("<H", data, pe_off + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    opt_off = pe_off + 24
    if opt_off + opt_size > len(data) or opt_size < 2:
        return None
    magic = struct.unpack_from("<H", data, opt_off)[0]
    if magic == 0x20B:  # PE32+
        if opt_size < 112:
            return None
        num_dirs = struct.unpack_from("<I", data, opt_off + 108)[0]
        dirs_off = opt_off + 112
    elif magic == 0x10B:  # PE32
        if opt_size < 96:
            return None
        num_dirs = struct.unpack_from("<I", data, opt_off + 92)[0]
        dirs_off = opt_off + 96
    else:
        return None

    max_dirs = (opt_off + opt_size - dirs_off) // 8
    actual_dirs = min(num_dirs, max_dirs)
    data_dirs: list[tuple[int, int]] = []
    for i in range(actual_dirs):
        rva, size = struct.unpack_from("<II", data, dirs_off + i * 8)
        data_dirs.append((rva, size))

    sec_off = opt_off + opt_size
    if sec_off + num_sections * 40 > len(data):
        return None
    sections: list[tuple[int, int, int, int]] = []
    for i in range(num_sections):
        off = sec_off + i * 40
        vsize, vaddr, rsize, roff = struct.unpack_from("<IIII", data, off + 8)
        sections.append((vaddr, max(vsize, rsize), roff, rsize))

    def rva_to_off(rva: int) -> int | None:
        for vaddr, span, roff, rsize in sections:
            if vaddr <= rva < vaddr + span:
                delta = rva - vaddr
                if delta < rsize and roff + delta < len(data):
                    return roff + delta
        return None

    return {
        "data_dirs": data_dirs,
        "sections": sections,
        "rva_to_off": rva_to_off,
    }


def read_clr_metadata_refs(pe_path: Path) -> dict:
    """Parse ECMA-335 CLI metadata (Assembly, AssemblyRef, ModuleRef) using only Python stdlib.

    Non-managed native PEs return ``{"is_managed": False, ...}``.
    Managed PEs with truncated/corrupt CLR headers or metadata tables raise ``ClrMetadataError``.
    """
    data = pe_path.read_bytes()
    layout = _parse_pe_layout(data)
    if layout is None:
        return {"is_managed": False, "assembly": None, "assembly_refs": [], "module_refs": []}
    data_dirs = layout["data_dirs"]
    if len(data_dirs) <= 14:
        return {"is_managed": False, "assembly": None, "assembly_refs": [], "module_refs": []}
    clr_rva, clr_size = data_dirs[14]
    if clr_rva == 0 or clr_size == 0:
        return {"is_managed": False, "assembly": None, "assembly_refs": [], "module_refs": []}

    rva_to_off = layout["rva_to_off"]
    clr_off = rva_to_off(clr_rva)
    if clr_off is None or clr_size < 72 or clr_off + 72 > len(data):
        raise ClrMetadataError(f"Truncated or unmappable IMAGE_COR20_HEADER in {pe_path.name}")
    cb = struct.unpack_from("<I", data, clr_off)[0]
    md_rva, md_size = struct.unpack_from("<II", data, clr_off + 8)
    if cb < 72 or md_rva == 0 or md_size < 16:
        raise ClrMetadataError(f"Invalid CLR header (cb={cb}, md_rva={md_rva}, md_size={md_size}) in {pe_path.name}")

    md_off = rva_to_off(md_rva)
    if md_off is None or md_off + md_size > len(data):
        raise ClrMetadataError(f"Truncated or unmappable CLR metadata root in {pe_path.name}")
    md_end = md_off + md_size
    if data[md_off : md_off + 4] != b"BSJB":
        raise ClrMetadataError(f"Invalid CLR metadata signature (expected BSJB) in {pe_path.name}")

    version_len = struct.unpack_from("<I", data, md_off + 12)[0]
    pos = md_off + 16 + version_len
    if pos + 4 > md_end:
        raise ClrMetadataError(f"Truncated CLR version string in {pe_path.name}")
    _flags, stream_count = struct.unpack_from("<HH", data, pos)
    pos += 4

    streams: dict[str, tuple[int, int]] = {}
    for _ in range(stream_count):
        if pos + 8 > md_end:
            raise ClrMetadataError(f"Truncated CLR stream header in {pe_path.name}")
        s_rel, s_size = struct.unpack_from("<II", data, pos)
        pos += 8
        nul = data.find(b"\x00", pos, min(md_end, pos + 64))
        if nul < 0:
            raise ClrMetadataError(f"Unterminated CLR stream name in {pe_path.name}")
        s_name = data[pos:nul].decode("ascii", errors="strict")
        padded = ((nul - pos) + 1 + 3) & ~3
        pos += padded
        if s_rel + s_size > md_size:
            raise ClrMetadataError(f"CLR stream '{s_name}' exceeds metadata bounds in {pe_path.name}")
        streams[s_name] = (md_off + s_rel, s_size)

    tables_stream = streams.get("#~") or streams.get("#-")
    strings_stream = streams.get("#Strings")
    if tables_stream is None or strings_stream is None:
        raise ClrMetadataError(f"Missing #~/#- or #Strings metadata stream in {pe_path.name}")

    str_off, str_size = strings_stream
    str_end = str_off + str_size

    def read_heap_string(idx: int) -> str:
        if idx < 0 or idx >= str_size:
            raise ClrMetadataError(f"#Strings index {idx} out of range ({str_size}) in {pe_path.name}")
        start = str_off + idx
        nul = data.find(b"\x00", start, str_end)
        if nul < 0:
            raise ClrMetadataError(f"Unterminated #Strings entry at {idx} in {pe_path.name}")
        return data[start:nul].decode("utf-8", errors="replace")

    ts_off, ts_size = tables_stream
    ts_end = ts_off + ts_size
    if ts_size < 24:
        raise ClrMetadataError(f"Truncated CLR tables stream header in {pe_path.name}")
    heap_sizes = data[ts_off + 6]
    valid_mask, _sorted_mask = struct.unpack_from("<QQ", data, ts_off + 8)
    tpos = ts_off + 24

    row_counts: dict[int, int] = {}
    for tid in range(64):
        if (valid_mask >> tid) & 1:
            if tpos + 4 > ts_end:
                raise ClrMetadataError(f"Truncated CLR row count for table 0x{tid:02X} in {pe_path.name}")
            row_counts[tid] = struct.unpack_from("<I", data, tpos)[0]
            tpos += 4
    if heap_sizes & 0x40:
        if tpos + 4 > ts_end:
            raise ClrMetadataError(f"Truncated CLR extra data in {pe_path.name}")
        tpos += 4

    str_idx = 4 if (heap_sizes & 0x01) else 2
    guid_idx = 4 if (heap_sizes & 0x02) else 2
    blob_idx = 4 if (heap_sizes & 0x04) else 2

    def simple(tid: int) -> int:
        return 4 if row_counts.get(tid, 0) >= 65536 else 2

    def coded(tag_bits: int, tids: tuple[int, ...]) -> int:
        limit = 1 << (16 - tag_bits)
        mx = max((row_counts.get(t, 0) for t in tids), default=0)
        return 4 if mx >= limit else 2

    c_typedef_or_ref = coded(2, (0x02, 0x01, 0x1B))
    c_has_constant = coded(2, (0x04, 0x08, 0x17))
    c_has_custom_attr = coded(
        5,
        (0x06, 0x04, 0x01, 0x02, 0x08, 0x09, 0x0A, 0x00, 0x0E, 0x17, 0x14, 0x11,
         0x1A, 0x1B, 0x20, 0x23, 0x26, 0x27, 0x28, 0x2A, 0x2C, 0x2B),
    )
    c_has_field_marshal = coded(1, (0x04, 0x08))
    c_has_decl_security = coded(2, (0x02, 0x06, 0x20))
    c_member_ref_parent = coded(3, (0x02, 0x01, 0x1A, 0x06, 0x1B))
    c_has_semantics = coded(1, (0x14, 0x17))
    c_method_def_or_ref = coded(1, (0x06, 0x0A))
    c_member_forwarded = coded(1, (0x04, 0x06))
    c_custom_attr_type = coded(3, (0x06, 0x0A))
    c_resolution_scope = coded(2, (0x00, 0x1A, 0x23, 0x01))

    row_widths: dict[int, int] = {
        0x00: 2 + str_idx + guid_idx * 3,                                    # Module
        0x01: c_resolution_scope + str_idx * 2,                              # TypeRef
        0x02: 4 + str_idx * 2 + c_typedef_or_ref + simple(0x04) + simple(0x06),  # TypeDef
        0x03: simple(0x04),                                                  # FieldPtr
        0x04: 2 + str_idx + blob_idx,                                        # Field
        0x05: simple(0x06),                                                  # MethodPtr
        0x06: 4 + 2 + 2 + str_idx + blob_idx + simple(0x08),                 # MethodDef
        0x07: simple(0x08),                                                  # ParamPtr
        0x08: 2 + 2 + str_idx,                                               # Param
        0x09: simple(0x02) + c_typedef_or_ref,                               # InterfaceImpl
        0x0A: c_member_ref_parent + str_idx + blob_idx,                      # MemberRef
        0x0B: 2 + c_has_constant + blob_idx,                                 # Constant
        0x0C: c_has_custom_attr + c_custom_attr_type + blob_idx,             # CustomAttribute
        0x0D: c_has_field_marshal + blob_idx,                                # FieldMarshal
        0x0E: 2 + c_has_decl_security + blob_idx,                            # DeclSecurity
        0x0F: 2 + 4 + simple(0x02),                                          # ClassLayout
        0x10: 4 + simple(0x04),                                              # FieldLayout
        0x11: blob_idx,                                                      # StandAloneSig
        0x12: simple(0x02) + simple(0x14),                                   # EventMap
        0x13: simple(0x14),                                                  # EventPtr
        0x14: 2 + str_idx + c_typedef_or_ref,                                # Event
        0x15: simple(0x02) + simple(0x17),                                   # PropertyMap
        0x16: simple(0x17),                                                  # PropertyPtr
        0x17: 2 + str_idx + blob_idx,                                        # Property
        0x18: 2 + simple(0x06) + c_has_semantics,                            # MethodSemantics
        0x19: simple(0x02) + c_method_def_or_ref * 2,                        # MethodImpl
        0x1A: str_idx,                                                       # ModuleRef
        0x1B: blob_idx,                                                      # TypeSpec
        0x1C: 2 + c_member_forwarded + str_idx + simple(0x1A),               # ImplMap
        0x1D: 4 + simple(0x04),                                              # FieldRVA
        0x1E: 4 + 4,                                                         # ENCLog
        0x1F: 4,                                                             # ENCMap
        0x20: 4 + 8 + 4 + blob_idx + str_idx + str_idx,                      # Assembly
        0x21: 4,                                                             # AssemblyProcessor
        0x22: 4 + 4 + 4,                                                     # AssemblyOS
        0x23: 8 + 4 + blob_idx + str_idx + str_idx + blob_idx,               # AssemblyRef
    }

    def read_str_idx(offset: int) -> int:
        return struct.unpack_from("<I" if str_idx == 4 else "<H", data, offset)[0]

    assembly_name: str | None = None
    assembly_refs: list[str] = []
    module_refs: list[str] = []

    for tid in range(0x24):
        rows = row_counts.get(tid, 0)
        if rows == 0:
            continue
        width = row_widths[tid]
        table_bytes = rows * width
        if tpos + table_bytes > ts_end:
            raise ClrMetadataError(f"Truncated CLR table 0x{tid:02X} ({rows} rows x {width}B) in {pe_path.name}")
        if tid == 0x1A:  # ModuleRef
            for i in range(rows):
                name = read_heap_string(read_str_idx(tpos + i * width))
                if name:
                    module_refs.append(name)
        elif tid == 0x20:  # Assembly
            name = read_heap_string(read_str_idx(tpos + 16 + blob_idx))
            if not name:
                raise ClrMetadataError(f"Empty Assembly name in {pe_path.name}")
            assembly_name = name
        elif tid == 0x23:  # AssemblyRef
            for i in range(rows):
                name = read_heap_string(read_str_idx(tpos + i * width + 12 + blob_idx))
                if name:
                    assembly_refs.append(name)
        tpos += table_bytes

    return {
        "is_managed": True,
        "assembly": assembly_name,
        "assembly_refs": sorted(set(assembly_refs)),
        "module_refs": sorted(set(module_refs)),
    }


def _collect_deps_json_references(deps_path: Path) -> list[str]:
    """Extract declared library/assembly/native asset names from a .deps.json file."""
    doc = json.loads(deps_path.read_text(encoding="utf-8-sig"))
    if not isinstance(doc, dict):
        raise ValueError("root must be a JSON object")
    names: set[str] = set()
    libraries = doc.get("libraries")
    if isinstance(libraries, dict):
        for lib_key in libraries.keys():
            if isinstance(lib_key, str) and lib_key.strip():
                names.add(lib_key.split("/", 1)[0].strip())
    targets = doc.get("targets")
    if isinstance(targets, dict):
        for _tfm, pkgs in targets.items():
            if not isinstance(pkgs, dict):
                continue
            for pkg_key, pkg_info in pkgs.items():
                if isinstance(pkg_key, str) and pkg_key.strip():
                    names.add(pkg_key.split("/", 1)[0].strip())
                if not isinstance(pkg_info, dict):
                    continue
                deps = pkg_info.get("dependencies")
                if isinstance(deps, dict):
                    for dep_name in deps.keys():
                        if isinstance(dep_name, str) and dep_name.strip():
                            names.add(dep_name.strip())
                for section in ("runtime", "native", "runtimeTargets", "resources", "compile"):
                    assets = pkg_info.get(section)
                    if isinstance(assets, dict):
                        for asset_path in assets.keys():
                            if isinstance(asset_path, str) and asset_path.strip():
                                names.add(Path(asset_path.replace("\\", "/")).name)
    return sorted(names)


def audit_export_dependencies(
    export_dir: Path,
    excluded_assemblies: list[str] | None = None,
    excluded_modules: list[str] | None = None,
    *,
    pruned_assemblies: list[str] | None = None,
    pruned_modules: list[str] | None = None,
) -> tuple[list[str], dict]:
    """3-channel fail-closed static dependency audit over an exported standalone directory.

    Channel 1: PE Import Table across all retained .exe/.dll binaries.
    Channel 2: ECMA-335 CLI metadata (Assembly/AssemblyRef/ModuleRef) across all retained managed .dlls.
    Channel 3: Retained *.deps.json transitive declarations.
    """
    violations: list[str] = []
    exc_asm_patterns = [p.strip() for p in (excluded_assemblies or []) if isinstance(p, str) and p.strip()]
    exc_asm_patterns.extend(_normalize_module_stem(a) for a in (pruned_assemblies or []) if a)
    exc_mod_stems = {_normalize_module_stem(m).lower() for m in (excluded_modules or []) if isinstance(m, str) and m.strip()}
    exc_mod_stems.update(_normalize_module_stem(m).lower() for m in (pruned_modules or []) if m)

    pe_checked = 0
    clr_checked = 0
    deps_checked = 0

    def check_target_assembly(src_rel: str, target_name: str, channel: str) -> None:
        if _is_forbidden_editor_name(target_name):
            violations.append(
                f"E_EXPORT_DEP_VIOLATION [{channel}]: '{src_rel}' references forbidden editor assembly '{target_name}'"
            )
            return
        for pat in exc_asm_patterns:
            if _matches_assembly_pattern(target_name, pat):
                violations.append(
                    f"E_EXPORT_DEP_VIOLATION [{channel}]: '{src_rel}' references excluded assembly '{target_name}' (rule '{pat}')"
                )
                return
        stem = _normalize_module_stem(target_name).lower()
        if stem in exc_mod_stems:
            violations.append(
                f"E_EXPORT_DEP_VIOLATION [{channel}]: '{src_rel}' references excluded module '{target_name}'"
            )

    def check_target_native(src_rel: str, target_dll: str, channel: str) -> None:
        if _is_forbidden_editor_name(target_dll):
            violations.append(
                f"E_EXPORT_DEP_VIOLATION [{channel}]: '{src_rel}' references forbidden native binary '{target_dll}'"
            )
            return
        stem = _normalize_module_stem(target_dll).lower()
        if stem in exc_mod_stems:
            violations.append(
                f"E_EXPORT_DEP_VIOLATION [{channel}]: '{src_rel}' references excluded native module '{target_dll}'"
            )
            return
        for pat in exc_asm_patterns:
            if _matches_assembly_pattern(target_dll, pat):
                violations.append(
                    f"E_EXPORT_DEP_VIOLATION [{channel}]: '{src_rel}' references excluded binary '{target_dll}' (rule '{pat}')"
                )
                return

    for item in sorted(export_dir.rglob("*")):
        if not item.is_file() or item.is_symlink():
            continue
        rel = item.relative_to(export_dir).as_posix()
        low_name = item.name.lower()
        ext = item.suffix.lower()

        if ext in (".exe", ".dll"):
            pe_checked += 1
            for imp in read_pe_imports(item):
                check_target_native(rel, imp, "PE-Import")
            try:
                clr = read_clr_metadata_refs(item)
            except ClrMetadataError as exc:
                violations.append(f"E_EXPORT_BAD_CLR_METADATA: '{rel}': {exc}")
                continue
            if clr["is_managed"]:
                clr_checked += 1
                for asm_ref in clr["assembly_refs"]:
                    check_target_assembly(rel, asm_ref, "ECMA-335-AssemblyRef")
                for mod_ref in clr["module_refs"]:
                    check_target_native(rel, mod_ref, "ECMA-335-ModuleRef")
        elif low_name.endswith(".deps.json"):
            deps_checked += 1
            try:
                refs = _collect_deps_json_references(item)
            except Exception as exc:
                violations.append(f"E_EXPORT_DEP_VIOLATION [deps.json]: malformed '{rel}': {exc}")
                continue
            for ref in refs:
                if _is_forbidden_editor_name(ref):
                    violations.append(
                        f"E_EXPORT_DEP_VIOLATION [deps.json]: '{rel}' declares forbidden dependency '{ref}'"
                    )
                    continue
                stem = _normalize_module_stem(ref).lower()
                if stem in exc_mod_stems:
                    violations.append(
                        f"E_EXPORT_DEP_VIOLATION [deps.json]: '{rel}' declares excluded module '{ref}'"
                    )
                    continue
                for pat in exc_asm_patterns:
                    if _matches_assembly_pattern(ref, pat):
                        violations.append(
                            f"E_EXPORT_DEP_VIOLATION [deps.json]: '{rel}' declares excluded assembly '{ref}' (rule '{pat}')"
                        )
                        break

    summary = {
        "peChecked": pe_checked,
        "clrChecked": clr_checked,
        "depsChecked": deps_checked,
        "violationCount": len(violations),
        "status": "ok" if not violations else "failed",
    }
    return violations, summary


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


def copy_runtime_assets(
    src_assets: Path,
    dst_assets: Path,
    backends: list[str],
    allowed_rel_paths: set[str] | None = None,
) -> int:
    """Copy CAAssets/ verbatim (filtering unselected backend .shLib) + sibling .shader-manifests.

    When ``allowed_rel_paths`` is not None only those runtime files are copied (reference closure).
    """
    dst_assets.mkdir(parents=True, exist_ok=True)
    wanted_libs = set()
    if "vulkan" in backends:
        wanted_libs.add("vulkanshaderlibrary.shlib")
    if "d3d12" in backends:
        wanted_libs.add("d3d12shaderlibrary.shlib")

    file_count = 0
    if src_assets.is_dir():
        if allowed_rel_paths is None:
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
        else:
            for rel_posix in sorted(allowed_rel_paths):
                rel = Path(rel_posix.replace("\\", "/"))
                src = src_assets / rel
                if src.is_symlink() or not src.is_file():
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


def _iter_json_assets(assets_root: Path, policies: dict[str, tuple[str, str]] | None = None):
    if not assets_root.is_dir():
        return
    structured_exts = set(JSON_ASSET_SUFFIXES)
    if policies:
        for ext, (storage, target_root) in policies.items():
            if target_root == "assets" and storage == "embeddedHeader":
                structured_exts.add(ext)
    skip_exts = set(BINARY_PRODUCT_EXTS) | {".shlib", ".rml", ".rcss", ".ttf", ".ttc", ".otf"}
    for item in sorted(assets_root.rglob("*")):
        if not item.is_file() or item.is_symlink():
            continue
        ext = item.suffix.lower()
        if ext in skip_exts:
            continue
        if ext in structured_exts or looks_like_json_object(item):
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
    policies, _custom, policy_errors = load_identity_policy_details(project_root)
    errors.extend(policy_errors)

    # 1) Structured assets in CAAssets/ carry their own header "assetGuid" (copied verbatim).
    for item, doc in _iter_json_assets(src_assets, policies):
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
        if source_rel is not None and (not entry.get("subAssetKey") or entry.get("role") == "primary"):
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
    policies, _custom, _policy_errors = load_identity_policy_details(project_root)
    counter = [0]
    for item, doc in _iter_json_assets(exported_assets, policies):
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
    parser.add_argument("--output", default=None, help="Target export directory (defaults to publish.outputDir or <project>/Export/<name>)")
    parser.add_argument("--config", choices=["RelWithDebInfo", "Debug"], default="RelWithDebInfo")
    parser.add_argument("--engine-sdk", default=None, help="Engine SDK root directory (defaults to CASCADED_ENGINE_SDK or script parent)")
    parser.add_argument("--build-dir", default=None, help="Override engine build dir (defaults to Engine SDK or out/build/<preset>)")
    parser.add_argument("--backend", choices=["vulkan", "d3d12", "all"], default=None)
    parser.add_argument("--default-backend", choices=["vulkan", "d3d12"], default=None)
    parser.add_argument("--scene", default=None, help="Override defaultScene relative to CAAssets/")
    parser.add_argument("--assembly", default=None, help="Override GameScripts.dll path")
    parser.add_argument("--name", default=None, help="Override projectName in PlayerManifest.json")
    parser.add_argument("--title", default=None, help="Override windowTitle in PlayerManifest.json")
    parser.add_argument("--width", type=int, default=None)
    parser.add_argument("--height", type=int, default=None)
    parser.add_argument("--fullscreen", action="store_true", help="Request borderless fullscreen (publish.fullscreen override)")
    parser.add_argument("--no-fullscreen", action="store_true", help="Disable borderless fullscreen (publish.fullscreen override)")
    parser.add_argument("--prune-assets", action="store_true", help="Prune unreachable runtime assets via reference closure")
    parser.add_argument("--no-prune-assets", action="store_true", help="Disable publish.pruneAssets and copy all runtime assets")
    parser.add_argument("--include-scene", action="append", default=[], help="Additional root .scene (relative to CAAssets/)")
    parser.add_argument("--always-include", action="append", default=[], help="Asset file or directory prefix to always keep")
    parser.add_argument("--profile", choices=list(PUBLISH_PROFILES), default=None, help="Publish profile ('release' or 'development')")
    parser.add_argument("--exclude-assembly", action="append", default=[], help="Managed assembly name or '*' pattern to exclude from Game/")
    parser.add_argument("--include-module", action="append", default=[], help="Optional non-editor module name to include (development profile for diagnostic modules)")
    parser.add_argument("--exclude-module", action="append", default=[], help="Optional native/managed module name to exclude")
    parser.add_argument("--report-json", default=None, help="Write pruning statistics JSON outside the export directory")
    parser.add_argument("--build-project", action="store_true", help="Build project scripts/shaders before exporting")
    args = parser.parse_args(argv)

    if args.prune_assets and args.no_prune_assets:
        print("ERROR: --prune-assets and --no-prune-assets are mutually exclusive", file=sys.stderr)
        return 1
    if args.fullscreen and args.no_fullscreen:
        print("ERROR: --fullscreen and --no-fullscreen are mutually exclusive", file=sys.stderr)
        return 1

    _progress(1, "校验工程配置与发布设置")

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
            build_cmd = [sys.executable, "-B", str(proj_tool), "build", str(project_root), "--backend", args.backend or "vulkan"]
            if sdk_root is not None:
                build_cmd.extend(["--engine-sdk", str(sdk_root)])
            rc = subprocess.run(build_cmd, cwd=project_root).returncode
            if rc != 0:
                print(f"ERROR: cascaded_project.py build failed with rc={rc}", file=sys.stderr)
                return rc

    manifest: dict = {}
    ed_manifest = project_root / "EditorProject.json"
    if ed_manifest.is_file():
        try:
            loaded = json.loads(ed_manifest.read_text(encoding="utf-8-sig"))
        except Exception as exc:
            print(f"ERROR: EditorProject.json is not valid JSON: {exc}", file=sys.stderr)
            return 1
        if not isinstance(loaded, dict):
            print("ERROR: EditorProject.json root must be a JSON object", file=sys.stderr)
            return 1
        manifest = loaded

    src_assets = project_root / "CAAssets"
    if not src_assets.is_dir():
        print(f"ERROR: Project runtime asset directory CAAssets/ not found: {src_assets}", file=sys.stderr)
        return 1

    publish, publish_errors = load_publish_settings(project_root, manifest, src_assets, sdk_root)
    if publish_errors:
        for message in publish_errors:
            print(f"ERROR: {message}", file=sys.stderr)
        return 1

    backends_arg = args.backend if args.backend is not None else publish["backends"]
    if backends_arg not in PUBLISH_BACKENDS:
        print(f"ERROR: Unsupported backend '{backends_arg}'", file=sys.stderr)
        return 1
    backends = ["vulkan", "d3d12"] if backends_arg == "all" else [backends_arg]
    if args.default_backend is not None:
        default_backend = args.default_backend
    elif publish["defaultBackend"] in backends:
        default_backend = publish["defaultBackend"]
    else:
        default_backend = backends[0]
    if default_backend not in backends:
        print(f"ERROR: --default-backend '{default_backend}' is not included in backend set '{backends_arg}'", file=sys.stderr)
        return 1

    width = args.width if args.width is not None else publish["windowWidth"]
    height = args.height if args.height is not None else publish["windowHeight"]
    if isinstance(width, bool) or width < 320 or width > 7680:
        print(f"ERROR: Window width out of range [320, 7680]: {width}", file=sys.stderr)
        return 1
    if isinstance(height, bool) or height < 240 or height > 4320:
        print(f"ERROR: Window height out of range [240, 4320]: {height}", file=sys.stderr)
        return 1

    prune_enabled = True if args.prune_assets else (False if args.no_prune_assets else bool(publish["pruneAssets"]))
    fullscreen_enabled = True if args.fullscreen else (False if args.no_fullscreen else bool(publish["fullscreen"]))
    default_scene = args.scene if args.scene is not None else publish["defaultScene"]
    included_scenes = list(publish["includedScenes"]) + list(args.include_scene or [])
    always_include = list(publish["alwaysInclude"]) + list(args.always_include or [])
    profile = args.profile if args.profile is not None else publish["profile"]
    exclude_assemblies = list(publish["excludeAssemblies"]) + [v.strip() for v in (args.exclude_assembly or [])]
    include_modules = list(publish["includeModules"]) + [v.strip() for v in (args.include_module or [])]
    exclude_modules = list(publish["excludeModules"]) + [v.strip() for v in (args.exclude_module or [])]

    manifest_name = manifest.get("name") if isinstance(manifest.get("name"), str) and manifest.get("name").strip() else project_root.name
    project_name = args.name or manifest_name
    if args.title is not None:
        if any(ord(ch) < 0x20 or ord(ch) == 0x7F for ch in args.title):
            print("ERROR: --title must not contain control characters", file=sys.stderr)
            return 1
        window_title = args.title.strip()
    elif publish["present"]:
        window_title = publish["title"]
    else:
        window_title = ""

    if args.output:
        output_raw = args.output
    elif publish["outputDir"]:
        output_raw = str(project_root / publish["outputDir"].replace("\\", "/"))
    else:
        output_raw = str(project_root / "Export" / project_name)
    export_dir = Path(os.path.abspath(output_raw))

    report_path: Path | None = None
    if args.report_json:
        report_path = Path(os.path.abspath(args.report_json))
        if _same_or_inside(report_path, export_dir):
            print("ERROR: --report-json must not be written inside the export directory", file=sys.stderr)
            return 1

    # Run static boundary check before exporting (zero source files allowed in CAAssets/).
    _progress(2, "校验资源边界")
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

    rule_errors = validate_assembly_and_module_rules(
        profile,
        exclude_assemblies,
        include_modules,
        exclude_modules,
        main_game_assembly_stem=game_dll.stem,
    )
    if rule_errors:
        for message in rule_errors:
            print(f"ERROR: {message}", file=sys.stderr)
        return 1

    # Resolve any explicitly requested optional modules before touching export_dir (fail-closed).
    available_bin_files = {p.name.lower(): p for p in bin_dir.iterdir() if p.is_file()}
    extra_module_paths: list[Path] = []
    include_module_stems: set[str] = set()
    for mod in include_modules:
        stem = _normalize_module_stem(mod)
        low_dll = f"{stem.lower()}.dll"
        found = available_bin_files.get(low_dll) or available_bin_files.get(mod.strip().lower())
        if found is None:
            print(
                f"ERROR: E_EXPORT_MISSING_MODULE: requested module '{mod}' not found in {bin_dir}",
                file=sys.stderr,
            )
            return 1
        include_module_stems.add(stem.lower())
        extra_module_paths.append(found)
    exclude_module_stems = {_normalize_module_stem(m).lower() for m in exclude_modules}

    # Ensure precompiled project shaders exist for every requested backend when project has Shaders/*.slang.
    _progress(3, "校验预编译着色器库")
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

    files_by_lower = _list_runtime_files(src_assets)
    guid_to_runtime, index_errors = build_guid_runtime_index(project_root, src_assets)
    if index_errors:
        for message in index_errors:
            print(f"ERROR: {message}", file=sys.stderr)
        return 1

    _progress(4, "解析引用闭包并预检可达音频")
    reachable: set[str] | None = None
    seed_list: list[str] = []
    if prune_enabled:
        reachable, seed_list, closure_errors = compute_reachable_assets(
            project_root, src_assets, default_scene, included_scenes, always_include, backends
        )
        if closure_errors:
            for message in closure_errors:
                print(f"ERROR: {message}", file=sys.stderr)
            return 1
    else:
        default_text = (default_scene or "").strip()
        if default_text:
            canon, _is_dir, err = _validate_asset_seed(
                src_assets, files_by_lower, default_text, "Default scene", require_scene=False
            )
            if err is not None:
                print(f"ERROR: {err}", file=sys.stderr)
                return 1
        for idx, entry in enumerate(included_scenes):
            _canon, _is_dir, err = _validate_asset_seed(
                src_assets, files_by_lower, entry, f"includedScenes[{idx}]", require_scene=True
            )
            if err is not None:
                print(f"ERROR: {err}", file=sys.stderr)
                return 1
        for idx, entry in enumerate(always_include):
            _canon, _is_dir, err = _validate_asset_seed(
                src_assets, files_by_lower, entry, f"alwaysInclude[{idx}]", allow_dir_prefix=True
            )
            if err is not None:
                print(f"ERROR: {err}", file=sys.stderr)
                return 1

    if prune_enabled and reachable is not None:
        cue_rels = sorted(rel for rel in reachable if rel.lower().endswith(".cue"))
    else:
        cue_rels = sorted(rel for key, rel in files_by_lower.items() if key.endswith(".cue"))
    cue_errors = _preflight_cues(src_assets, guid_to_runtime, files_by_lower, cue_rels)
    if cue_errors:
        for message in cue_errors:
            print(f"ERROR: {message}", file=sys.stderr)
        return 1

    _progress(5, "准备输出目录")
    output_error = validate_export_output_dir(export_dir, project_root, sdk_root)
    if output_error is not None:
        print(f"ERROR: {output_error}", file=sys.stderr)
        return 1
    if os.path.lexists(str(export_dir)):
        shutil.rmtree(export_dir)
    export_dir.mkdir(parents=True, exist_ok=True)

    # 1. Copy CascadedPlayer.exe + minimal core runtime modules + PE transitive DLL closure.
    _progress(6, "拷贝运行时与游戏程序集")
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
    for extra_mod in extra_module_paths:
        if extra_mod not in seeds:
            seeds.append(extra_mod)

    native_bins = collect_local_pe_closure(bin_dir, seeds)
    retained_modules: list[str] = []
    pruned_modules: list[str] = []
    for nb in native_bins:
        shutil.copy2(nb, export_dir / nb.name)
        if nb.suffix.lower() == ".dll":
            retained_modules.append(nb.name)
    for diag_stem in sorted(DIAGNOSTIC_ONLY_MODULES):
        diag_dll = available_bin_files.get(f"{diag_stem}.dll")
        if diag_dll is not None and diag_stem not in include_module_stems:
            pruned_modules.append(diag_dll.name)

    # Managed core host assembly (explicitly omit Scripting.Managed.deps.json).
    for mname in ("Scripting.Managed.dll", "Scripting.Managed.runtimeconfig.json"):
        mp = bin_dir / mname
        if not mp.is_file():
            print(f"ERROR: Required managed host file missing: {mp}", file=sys.stderr)
            return 1
        shutil.copy2(mp, export_dir / mname)

    # PresentationShaders + sibling PresentationShaders.shader-manifests
    present_copied = copy_shader_library_dir(bin_dir / "PresentationShaders", export_dir / "PresentationShaders", backends)
    if present_copied < len(backends):
        shutil.rmtree(export_dir, ignore_errors=True)
        print(f"ERROR: PresentationShaders incomplete under {bin_dir / 'PresentationShaders'}", file=sys.stderr)
        return 1

    # 2. Copy Game/GameScripts.dll + GameScripts.deps.json + project-selected optional packages,
    #    applying excludeAssemblies / excludeModules rules.
    game_out = export_dir / "Game"
    game_out.mkdir(parents=True, exist_ok=True)
    game_src_dir = game_dll.parent
    optional_packages: list[str] = []
    retained_assemblies: list[str] = ["Scripting.Managed.dll"]
    pruned_assemblies: list[str] = []
    excluded_game_stems: set[str] = set()
    main_game_lower = game_dll.name.lower()

    # First pass over DLLs so companion .deps.json/.runtimeconfig.json of excluded DLLs are skipped too.
    game_candidates = [p for p in sorted(game_src_dir.iterdir()) if p.is_file()]
    for item in game_candidates:
        if item.suffix.lower() != ".dll":
            continue
        low = item.name.lower()
        if any(bad in low for bad in FORBIDDEN_NAME_SUBSTRINGS):
            pruned_assemblies.append(item.name)
            excluded_game_stems.add(item.stem.lower())
            continue
        if low.startswith("scripting.managed.") or low.startswith("cascaded.assetgenerator."):
            continue
        if low != main_game_lower:
            matched_asm = any(_matches_assembly_pattern(item.name, pat) for pat in exclude_assemblies)
            matched_mod = item.stem.lower() in exclude_module_stems
            if matched_asm or matched_mod:
                is_managed_dll = False
                try:
                    is_managed_dll = bool(read_clr_metadata_refs(item)["is_managed"])
                except ClrMetadataError:
                    is_managed_dll = True
                if is_managed_dll:
                    pruned_assemblies.append(item.name)
                else:
                    pruned_modules.append(item.name)
                excluded_game_stems.add(item.stem.lower())
                continue

    for item in game_candidates:
        low = item.name.lower()
        ext = item.suffix.lower()
        if ext in FORBIDDEN_EXTS:
            continue
        if any(bad in low for bad in FORBIDDEN_NAME_SUBSTRINGS):
            continue
        # Skip Scripting.Managed.* and Roslyn analyzer DLLs; host loads root Scripting.Managed.dll.
        if low.startswith("scripting.managed.") or low.startswith("cascaded.assetgenerator."):
            continue
        if ext == ".dll" and item.stem.lower() in excluded_game_stems:
            continue
        if ext == ".json":
            # Skip companion .deps.json / .runtimeconfig.json belonging to an excluded assembly.
            json_stem = low
            for suffix in (".deps.json", ".runtimeconfig.json"):
                if json_stem.endswith(suffix):
                    json_stem = json_stem[: -len(suffix)]
                    break
            if json_stem in excluded_game_stems:
                continue
        if ext in {".dll", ".json"}:
            shutil.copy2(item, game_out / item.name)
            if ext == ".dll":
                is_managed_dll = False
                try:
                    is_managed_dll = bool(read_clr_metadata_refs(item)["is_managed"])
                except ClrMetadataError:
                    # Leave bad CLR metadata to fail-closed in the post-export 3-channel audit.
                    is_managed_dll = True
                if is_managed_dll:
                    retained_assemblies.append(f"Game/{item.name}")
                else:
                    retained_modules.append(f"Game/{item.name}")
                if low.startswith("cascaded."):
                    optional_packages.append(item.name)

    # 3. Copy CAAssets/ + sibling CAAssets.shader-manifests/ (ZERO CAResources contact!).
    _progress(7, "拷贝运行时资产")
    if prune_enabled and reachable is not None:
        asset_count = copy_runtime_assets(src_assets, export_dir / "CAAssets", backends, allowed_rel_paths=reachable)
    else:
        asset_count = copy_runtime_assets(src_assets, export_dir / "CAAssets", backends)

    # 3a. Pruning statistics (deterministic, read-only against the source project).
    wanted_libs_lower = set()
    if "vulkan" in backends:
        wanted_libs_lower.add("vulkanshaderlibrary.shlib")
    if "d3d12" in backends:
        wanted_libs_lower.add("d3d12shaderlibrary.shlib")
    universe_lower = _list_runtime_files(src_assets)
    universe = list(universe_lower.values())

    def _copyable(rel: str) -> bool:
        low = rel.lower()
        return not (low.endswith(".shlib") and Path(rel).name.lower() not in wanted_libs_lower)

    if prune_enabled and reachable is not None:
        kept_set = {rel for rel in universe if rel in reachable and _copyable(rel)}
    else:
        kept_set = {rel for rel in universe if _copyable(rel)}
    kept_assets = sorted(kept_set)
    pruned_assets = sorted(rel for rel in universe if rel not in kept_set)
    kept_bytes = sum((src_assets / rel).stat().st_size for rel in kept_assets if (src_assets / rel).is_file())
    saved_bytes = sum((src_assets / rel).stat().st_size for rel in pruned_assets if (src_assets / rel).is_file())
    report = {
        "pruned": bool(prune_enabled),
        "totalSourceAssets": len(universe),
        "keptCount": len(kept_assets),
        "prunedCount": len(pruned_assets),
        "keptBytes": kept_bytes,
        "savedBytes": saved_bytes,
        "seeds": seed_list if prune_enabled else [],
        "keptAssets": kept_assets,
        "prunedAssets": pruned_assets,
    }
    print(
        f"EXPORT_REPORT: keptCount={report['keptCount']} prunedCount={report['prunedCount']} "
        f"keptBytes={report['keptBytes']} savedBytes={report['savedBytes']}",
        flush=True,
    )

    # 3b. ASSET-06: freeze GUID-resolved runtime paths into the exported copy (zero manifest, zero bloat).
    _progress(8, "固化引用、写入清单与三通道依赖审计")
    frozen_refs, freeze_errors = freeze_exported_asset_references(project_root, src_assets, export_dir / "CAAssets")
    if freeze_errors:
        shutil.rmtree(export_dir, ignore_errors=True)
        for message in freeze_errors:
            print(f"ERROR: {message}", file=sys.stderr)
        return 1

    # 4. Write PlayerManifest.json (single assetRoot="CAAssets").
    player_manifest = {
        "schemaVersion": 1,
        "profile": profile,
        "projectName": project_name,
        "defaultScene": default_scene,
        "defaultBackend": default_backend,
        "gameAssembly": "Game/GameScripts.dll",
        "assetRoot": "CAAssets",
        "windowWidth": width,
        "windowHeight": height,
        "fullscreen": fullscreen_enabled,
    }
    if window_title:
        player_manifest["windowTitle"] = window_title
    (export_dir / "PlayerManifest.json").write_text(
        json.dumps(player_manifest, indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8",
    )

    # 5. Strict post-export contamination + 3-channel static dependency audit (PE + ECMA-335 + deps.json).
    violations = audit_export_directory(export_dir)
    dep_violations, dep_summary = audit_export_dependencies(
        export_dir,
        exclude_assemblies,
        exclude_modules,
        pruned_assemblies=pruned_assemblies,
        pruned_modules=pruned_modules,
    )
    violations.extend(dep_violations)
    if violations:
        shutil.rmtree(export_dir, ignore_errors=True)
        for v in violations:
            print(f"EXPORT AUDIT VIOLATION: {v}", file=sys.stderr)
        return 1

    report["profile"] = profile
    report["retainedAssemblies"] = sorted(set(retained_assemblies))
    report["prunedAssemblies"] = sorted(set(pruned_assemblies))
    report["retainedModules"] = sorted(set(retained_modules))
    report["prunedModules"] = sorted(set(pruned_modules))
    report["dependencyAudit"] = dep_summary

    if report_path is not None:
        try:
            report_path.parent.mkdir(parents=True, exist_ok=True)
            report_path.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        except OSError as exc:
            print(f"ERROR: Failed to write --report-json '{report_path}': {exc}", file=sys.stderr)
            return 1

    total_files = sum(1 for p in export_dir.rglob("*") if p.is_file())
    total_bytes = sum(p.stat().st_size for p in export_dir.rglob("*") if p.is_file())
    print(
        f"EXPORT OK: {export_dir} | project={project_name} | backends={','.join(backends)} "
        f"| files={total_files} ({total_bytes / (1024 * 1024):.2f} MB) "
        f"| assets={asset_count} | frozenRefs={frozen_refs} "
        f"| optionalPackages=[{', '.join(optional_packages)}] "
        f"| pruned={report['pruned']} kept={report['keptCount']} prunedAssets={report['prunedCount']} savedBytes={report['savedBytes']}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
