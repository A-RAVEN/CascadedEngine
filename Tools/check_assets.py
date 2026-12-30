#!/usr/bin/env python3
"""Read-only static asset boundary, identity & reference validator for CascadedEngine projects (3D-08 + ASSET-05a).

Enforces the strict CAResources vs CAAssets separation:
- <project>/CAResources (pure source files, never read directly by engine runtime):
  - Allowed: .cs, .slang, .hslang, .wav/.ogg/.mp3/.flac, .png/.jpg/.jpeg/.tga/.bmp, .obj/.fbx/.gltf/.glb, optional <file>.meta
  - Forbidden: runtime assets (.scene, .cue, .mix, .mat, .rml, .rcss, .aud, .tex, .mesh, .shLib)
- <project>/CAAssets (all engine runtime assets):
  - Allowed: compiled/imported products (.shLib, .aud, .tex, .mesh) + engine-native runtime assets (.scene, .cue, .mix, .mat, .rml, .rcss, fonts)
  - Forbidden: pure source files (.cs, .slang, .hslang, .wav, .ogg, .mp3, .flac, .obj, .fbx, .gltf, .glb, .meta)
- Also validates:
  1. Duplicate GUIDs across CAResources & CAAssets
  2. Orphan .meta files (target missing) or .meta on .cs / folders
  3. Malformed .meta JSON or invalid UUIDs
  4. Broken dual-write references ({ "guid": ..., "path": ... }) whose target GUID and path are both missing
"""
from __future__ import annotations

import argparse
import json
import os
import sys
import uuid
from pathlib import Path

RESTRICTED_SEGMENTS = {"obj", "bin"}
META_EXT = ".meta"
INVALID_EXT_CHARS = set('/\\ :*?"<>|')

# 1:1 aligned with Scripting.Managed.Assets.AssetTypeCapabilities.BuiltinPolicies
DEFAULT_IDENTITY_POLICIES: dict[str, tuple[str, str]] = {
    # EmbeddedHeader + RuntimeAssets (CAAssets)
    ".scene": ("embeddedHeader", "assets"),
    ".mat": ("embeddedHeader", "assets"),
    ".cue": ("embeddedHeader", "assets"),
    ".mix": ("embeddedHeader", "assets"),
    # SidecarMeta + SourceFiles (CAResources)
    ".png": ("sidecarMeta", "source"),
    ".jpg": ("sidecarMeta", "source"),
    ".jpeg": ("sidecarMeta", "source"),
    ".tga": ("sidecarMeta", "source"),
    ".bmp": ("sidecarMeta", "source"),
    ".obj": ("sidecarMeta", "source"),
    ".fbx": ("sidecarMeta", "source"),
    ".gltf": ("sidecarMeta", "source"),
    ".glb": ("sidecarMeta", "source"),
    ".slang": ("sidecarMeta", "source"),
    ".hslang": ("sidecarMeta", "source"),
    ".wav": ("sidecarMeta", "source"),
    ".ogg": ("sidecarMeta", "source"),
    ".mp3": ("sidecarMeta", "source"),
    ".flac": ("sidecarMeta", "source"),
    # None + SourceFiles (CAResources)
    ".cs": ("none", "source"),
    # None + RuntimeAssets (CAAssets)
    ".rml": ("none", "assets"),
    ".rcss": ("none", "assets"),
    ".shlib": ("none", "assets"),
    ".aud": ("none", "assets"),
    ".tex": ("none", "assets"),
    ".mesh": ("none", "assets"),
    ".res": ("none", "assets"),
    ".ttf": ("none", "assets"),
    ".ttc": ("none", "assets"),
    ".otf": ("none", "assets"),
}
BINARY_PRODUCT_EXTS = {".shlib", ".aud", ".tex", ".mesh", ".res"}


def load_effective_identity_policies(project_root: Path) -> tuple[dict[str, tuple[str, str]], list[str]]:
    policies = dict(DEFAULT_IDENTITY_POLICIES)
    errors: list[str] = []
    manifest_path = project_root / "EditorProject.json"
    if not manifest_path.is_file():
        return policies, errors
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
    except Exception as exc:
        errors.append(f"E_INVALID_IDENTITY_POLICY: EditorProject.json is not valid JSON ({exc})")
        return policies, errors
    if not isinstance(manifest, dict):
        errors.append("E_INVALID_IDENTITY_POLICY: EditorProject.json root must be a JSON object")
        return policies, errors
    if "assetIdentityPolicies" not in manifest:
        return policies, errors

    raw_list = manifest["assetIdentityPolicies"]
    if not isinstance(raw_list, list):
        errors.append("E_INVALID_IDENTITY_POLICY: EditorProject.json 'assetIdentityPolicies' must be a JSON array")
        return policies, errors

    seen_custom: dict[str, tuple[str, str]] = {}
    for idx, entry in enumerate(raw_list):
        if not isinstance(entry, dict):
            errors.append(f"E_INVALID_IDENTITY_POLICY: assetIdentityPolicies[{idx}] must be an object")
            continue
        raw_ext = entry.get("extension")
        storage = entry.get("storage")
        target_root = entry.get("targetRoot")
        if not isinstance(raw_ext, str) or not raw_ext.strip():
            errors.append(f"E_INVALID_IDENTITY_POLICY: assetIdentityPolicies[{idx}] missing valid 'extension'")
            continue
        ext = raw_ext.strip().lower()
        if not ext.startswith(".") or len(ext) < 2 or any(ch in INVALID_EXT_CHARS for ch in ext) or ext == META_EXT:
            errors.append(f"E_INVALID_IDENTITY_POLICY: illegal extension '{raw_ext}'")
            continue
        if storage not in ("none", "embeddedHeader", "sidecarMeta"):
            errors.append(f"E_INVALID_IDENTITY_POLICY: extension '{ext}' has invalid storage={storage!r}")
            continue
        if target_root not in ("assets", "source"):
            errors.append(f"E_INVALID_IDENTITY_POLICY: extension '{ext}' has invalid targetRoot={target_root!r}")
            continue
        if storage == "sidecarMeta" and target_root != "source":
            errors.append(f"E_INVALID_IDENTITY_POLICY: extension '{ext}' cannot use sidecarMeta with targetRoot='assets'")
            continue
        if storage == "embeddedHeader" and target_root != "assets":
            errors.append(f"E_INVALID_IDENTITY_POLICY: extension '{ext}' cannot use embeddedHeader with targetRoot='source'")
            continue

        pair = (storage, target_root)
        if ext in DEFAULT_IDENTITY_POLICIES and DEFAULT_IDENTITY_POLICIES[ext] != pair:
            errors.append(
                f"E_INVALID_IDENTITY_POLICY: extension '{ext}' conflicts with built-in policy "
                f"{DEFAULT_IDENTITY_POLICIES[ext]} vs {pair}"
            )
            continue
        if ext in seen_custom and seen_custom[ext] != pair:
            errors.append(f"E_INVALID_IDENTITY_POLICY: duplicate conflicting custom policy for '{ext}'")
            continue
        seen_custom[ext] = pair
        policies[ext] = pair

    return policies, errors


def is_valid_uuid(raw: object) -> str | None:
    if not isinstance(raw, str) or not raw.strip():
        return None
    try:
        parsed = uuid.UUID(raw.strip())
    except ValueError:
        return None
    if parsed.int == 0:
        return None
    return str(parsed)


def is_restricted(rel: str) -> bool:
    for seg in rel.replace("\\", "/").split("/"):
        low = seg.lower()
        if low in RESTRICTED_SEGMENTS:
            return True
    return False


def looks_like_json_object(path: Path) -> bool:
    try:
        if path.stat().st_size > 16 * 1024 * 1024 or path.stat().st_size < 2:
            return False
        with path.open("rb") as f:
            head = f.read(16)
        if head.startswith(b"\xef\xbb\xbf"):
            head = head[3:]
        head = head.lstrip()
        return head.startswith(b"{")
    except OSError:
        return False


def collect_dual_write_refs(obj: object, out: list[tuple[str, str | None]]) -> None:
    if isinstance(obj, dict):
        if "guid" in obj and set(obj.keys()).issubset({"guid", "path"}) and isinstance(obj.get("guid"), str):
            out.append((obj["guid"], obj.get("path") if isinstance(obj.get("path"), str) else None))
            return
        for k, v in obj.items():
            if k in ("meshGuid", "shaderGuid", "sourceSceneGuid") and isinstance(v, str):
                hint_key = {"meshGuid": "meshPath", "shaderGuid": "shaderPath", "sourceSceneGuid": "sourceScenePath"}[k]
                hint = obj.get(hint_key) if isinstance(obj.get(hint_key), str) else None
                out.append((v, hint))
            else:
                collect_dual_write_refs(v, out)
    elif isinstance(obj, list):
        for item in obj:
            collect_dual_write_refs(item, out)


def _walk_root(root: Path) -> tuple[dict[str, Path], list[tuple[str, Path]]]:
    regular_files: dict[str, Path] = {}
    meta_files: list[tuple[str, Path]] = []
    if not root.is_dir():
        return regular_files, meta_files

    for dirpath, dirnames, filenames in os.walk(root, followlinks=False):
        dp = Path(dirpath)
        rel_dir = "" if dp == root else dp.relative_to(root).as_posix()
        kept = []
        for d in dirnames:
            sub = dp / d
            if sub.is_symlink():
                continue
            sub_rel = f"{rel_dir}/{d}" if rel_dir else d
            if is_restricted(sub_rel):
                continue
            kept.append(d)
        dirnames[:] = kept

        for fn in filenames:
            fp = dp / fn
            if fp.is_symlink():
                continue
            rel = f"{rel_dir}/{fn}" if rel_dir else fn
            if is_restricted(rel):
                continue
            if rel.lower().endswith(META_EXT):
                meta_files.append((rel, fp))
            else:
                regular_files[rel] = fp
    return regular_files, meta_files


def validate_project(project_root: Path) -> tuple[list[str], dict[str, int]]:
    errors: list[str] = []
    source_root = project_root / "CAResources"
    asset_root = project_root / "CAAssets"
    if not source_root.is_dir() and not asset_root.is_dir():
        return [f"E_MISSING_ROOT: neither CAAssets nor CAResources exists under: {project_root}"], {}

    policies, policy_errors = load_effective_identity_policies(project_root)
    errors.extend(policy_errors)
    runtime_only_exts = {ext for ext, (_, root) in policies.items() if root == "assets"}
    source_only_exts = {ext for ext, (_, root) in policies.items() if root == "source"}

    src_files, src_metas = _walk_root(source_root)
    asset_files, asset_metas = _walk_root(asset_root)

    # 1. Strict separation boundary checks (including custom assetIdentityPolicies targetRoot)
    for rel in sorted(src_files):
        ext = Path(rel).suffix.lower()
        if ext in runtime_only_exts:
            errors.append(
                f"E_BOUNDARY_SOURCE_HAS_RUNTIME_ASSET: CAResources/{rel} "
                f"(runtime asset '{ext}' must live under CAAssets/, not CAResources/)"
            )

    for rel in sorted(asset_files):
        ext = Path(rel).suffix.lower()
        if ext in source_only_exts:
            errors.append(
                f"E_BOUNDARY_ASSETS_HAS_SOURCE_FILE: CAAssets/{rel} "
                f"(pure source file '{ext}' must live under CAResources/, not CAAssets/)"
            )

    for rel_meta, _ in sorted(asset_metas):
        errors.append(
            f"E_BOUNDARY_ASSETS_HAS_META: CAAssets/{rel_meta} "
            f"(sidecar .meta files belong only beside source files in CAResources/)"
        )

    # 2. Validate .meta files under CAResources
    src_lower = {k.lower(): k for k in src_files}
    asset_lower = {k.lower(): k for k in asset_files}
    combined_lower = {**src_lower, **asset_lower}
    path_claims: dict[str, str] = {}
    parsed_json_docs: list[tuple[str, object]] = []

    for rel_meta, full_meta in sorted(src_metas):
        target_rel_raw = rel_meta[: -len(META_EXT)]
        target_canon = src_lower.get(target_rel_raw.lower())
        if target_canon is None:
            errors.append(f"E_ORPHAN_META: CAResources/{rel_meta} (target '{target_rel_raw}' missing)")
            continue
        target_ext = Path(target_canon).suffix.lower()
        pol = policies.get(target_ext)
        if pol is not None and pol[0] != "sidecarMeta":
            errors.append(
                f"E_DISALLOWED_META: CAResources/{rel_meta} "
                f"(type '{target_ext}' declares storage='{pol[0]}' and must not have sidecar .meta)"
            )
            continue
        if pol is None:
            target_fp = src_files.get(target_canon)
            if target_fp is not None and looks_like_json_object(target_fp):
                try:
                    target_doc = json.loads(target_fp.read_text(encoding="utf-8-sig"))
                except Exception:
                    target_doc = None
                if (
                    isinstance(target_doc, dict)
                    and isinstance(target_doc.get("type"), str)
                    and isinstance(target_doc.get("version"), int)
                    and not isinstance(target_doc.get("version"), bool)
                    and "data" in target_doc
                ):
                    errors.append(
                        f"E_DISALLOWED_META: CAResources/{rel_meta} "
                        f"(structured [GameAsset] JSON envelope uses EmbeddedHeader and must not have sidecar .meta)"
                    )
                    continue
        try:
            data = json.loads(full_meta.read_text(encoding="utf-8-sig"))
        except Exception as exc:
            errors.append(f"E_MALFORMED_META: CAResources/{rel_meta} ({exc})")
            continue
        if not isinstance(data, dict):
            errors.append(f"E_MALFORMED_META: CAResources/{rel_meta} (root is not a JSON object)")
            continue
        ver = data.get("formatVersion")
        if isinstance(ver, bool) or not isinstance(ver, int) or ver < 1 or ver > 1:
            errors.append(f"E_MALFORMED_META: CAResources/{rel_meta} (unsupported formatVersion={ver!r})")
            continue
        norm_guid = is_valid_uuid(data.get("guid"))
        if norm_guid is None:
            errors.append(f"E_MALFORMED_META: CAResources/{rel_meta} (invalid guid={data.get('guid')!r})")
            continue
        path_claims[f"CAResources/{target_canon}"] = norm_guid

    # 3. Parse structured JSON runtime assets under CAAssets
    for rel, fp in sorted(asset_files.items()):
        ext = Path(rel).suffix.lower()
        pol = policies.get(ext)
        if ext in BINARY_PRODUCT_EXTS or (pol is not None and pol[0] == "none") or not looks_like_json_object(fp):
            continue
        try:
            doc = json.loads(fp.read_text(encoding="utf-8-sig"))
        except Exception:
            continue
        if not isinstance(doc, dict):
            continue
        parsed_json_docs.append((f"CAAssets/{rel}", doc))
        if "assetGuid" in doc and doc["assetGuid"] is not None:
            norm = is_valid_uuid(doc["assetGuid"])
            if norm is None:
                errors.append(f"E_MALFORMED_HEADER_GUID: CAAssets/{rel} (invalid assetGuid={doc['assetGuid']!r})")
            else:
                path_claims[f"CAAssets/{rel}"] = norm

    # 4. Duplicate GUID detection
    by_guid: dict[str, list[str]] = {}
    for labeled_path, g in path_claims.items():
        by_guid.setdefault(g, []).append(labeled_path)

    valid_guids: dict[str, str] = {}
    for g, paths in sorted(by_guid.items()):
        paths.sort()
        if len(paths) > 1:
            errors.append(f"E_DUPLICATE_GUID: {g} declared by {', '.join(paths)}")
        else:
            valid_guids[g] = paths[0]

    # 5. Dual-write reference validation
    broken_refs = 0
    for labeled_rel, doc in parsed_json_docs:
        refs: list[tuple[str, str | None]] = []
        collect_dual_write_refs(doc, refs)
        for raw_guid, hint_path in refs:
            norm = is_valid_uuid(raw_guid)
            if norm is not None and norm in valid_guids:
                continue
            if norm is not None and norm in by_guid and len(by_guid[norm]) > 1:
                errors.append(f"E_CONFLICT_REF: {labeled_rel} references conflicting guid={norm}")
                broken_refs += 1
                continue
            if hint_path:
                candidates = [hint_path]
                if not hint_path.lower().endswith(".slang"):
                    candidates.append(hint_path + ".slang")
                if hint_path.lower().endswith(".mesh"):
                    candidates.append(hint_path[:-5] + ".obj")
                if hint_path.lower().endswith(".aud"):
                    base = hint_path[:-4]
                    for ext in (".wav", ".ogg", ".mp3", ".flac"):
                        candidates.append(base + ext)
                if any(c.lower() in combined_lower for c in candidates):
                    continue
            errors.append(f"E_BROKEN_REF: {labeled_rel} references missing target guid={raw_guid} path={hint_path or '-'}")
            broken_refs += 1

    stats = {
        "source_files": len(src_files),
        "asset_files": len(asset_files),
        "files": len(src_files) + len(asset_files),
        "metas": len(src_metas) + len(asset_metas),
        "indexed_guids": len(valid_guids),
        "errors": len(errors),
        "broken_refs": broken_refs,
    }
    return errors, stats


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Validate CascadedEngine CAResources (pure source) / CAAssets (runtime assets) boundary & identities."
    )
    parser.add_argument("--project", required=True, help="Project directory containing CAResources/ and/or CAAssets/")
    args = parser.parse_args(argv)
    errors, stats = validate_project(Path(args.project).resolve())
    if errors:
        for err in errors:
            print(err, file=sys.stderr)
        print(f"FAIL check_assets: {stats}", file=sys.stderr)
        return 1
    print(f"PASS check_assets: {stats}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
