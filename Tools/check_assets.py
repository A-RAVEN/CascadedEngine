#!/usr/bin/env python3
"""Read-only static asset boundary, identity, artifact-manifest & reference validator (3D-08 + ASSET-05a + ASSET-06).

Enforces the strict CAResources vs CAAssets separation:
- <project>/CAResources (pure source files, never read directly by engine runtime):
  - Allowed: .cs, .slang, .hslang, .wav/.ogg/.mp3/.flac, .png/.jpg/.jpeg/.tga/.bmp, .obj/.fbx/.gltf/.glb, optional <file>.meta
  - Forbidden: runtime assets (.scene, .cue, .mix, .mat, .rml, .rcss, .aud, .tex, .mesh, .shLib)
- <project>/CAAssets (all engine runtime assets):
  - Allowed: compiled/imported products (.shLib, .aud, .tex, .mesh) + engine-native runtime assets (.scene, .cue, .mix, .mat, .rml, .rcss, fonts)
  - Forbidden: pure source files (.cs, .slang, .hslang, .wav, .ogg, .mp3, .flac, .obj, .fbx, .gltf, .glb, .meta) and manifests
- Also validates:
  1. Duplicate GUIDs across CAResources & CAAssets
  2. Orphan .meta files (target missing) or .meta on .cs / folders
  3. Malformed .meta JSON or invalid UUIDs
  4. Broken dual-write references ({ "guid": ..., "path": ... }) whose target GUID and path are both missing
  5. <project>/AssetArtifacts.json (ASSET-06): schema/ownership/path-safety/reparse/sorting/importHash,
     .meta 1:1 logical merge vs E_ARTIFACT_GUID_MISMATCH conflict, `--verify-artifact-hashes` disk
     verification (E_ARTIFACT_HASH_MISMATCH), and sparse no-source projects resolving GUID references
     through manifest + CAAssets/
  6. EditorProject.json optional `artifactCache` section (plaintext credentials / escaping cache
     directories -> E_INSECURE_CACHE_CONFIG)
"""
from __future__ import annotations

import argparse
import json
import os
import sys
from pathlib import Path

# Never write __pycache__ when invoked from a read-only Engine SDK.
sys.dont_write_bytecode = True

_TOOLS_DIR = str(Path(__file__).resolve().parent)
if _TOOLS_DIR not in sys.path:
    sys.path.insert(0, _TOOLS_DIR)

from asset_artifact_manifest import (  # noqa: E402
    BINARY_PRODUCT_EXTS,
    DEFAULT_IDENTITY_POLICIES,
    INVALID_EXT_CHARS,
    MANIFEST_FILE_NAME,
    META_EXT,
    RESTRICTED_SEGMENTS,
    find_reparse_component,
    has_reparse_point_in_path,
    is_reparse_point,
    is_restricted,
    is_valid_uuid,
    load_artifact_manifest,
    load_effective_identity_policies,
    load_identity_policy_details,
    looks_like_json_object,
    sha256_file,
    validate_artifact_cache_config,
)

__all__ = [
    "BINARY_PRODUCT_EXTS",
    "DEFAULT_IDENTITY_POLICIES",
    "load_effective_identity_policies",
    "validate_project",
    "main",
]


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


def validate_project(project_root: Path, verify_artifact_hashes: bool = False) -> tuple[list[str], dict[str, int]]:
    errors: list[str] = []
    reparse = has_reparse_point_in_path(project_root)
    if reparse is not None:
        return [f"E_ARTIFACT_REPARSE_POINT: project root or ancestor is a symlink/reparse point: {reparse}"], {}
    project_root = project_root.resolve()
    source_root = project_root / "CAResources"
    asset_root = project_root / "CAAssets"
    if not source_root.is_dir() and not asset_root.is_dir():
        return [f"E_MISSING_ROOT: neither CAAssets nor CAResources exists under: {project_root}"], {}

    policies, custom_declared_exts, policy_errors = load_identity_policy_details(project_root)
    errors.extend(policy_errors)
    runtime_only_exts = {ext for ext, (_, root) in policies.items() if root == "assets"}
    source_only_exts = {ext for ext, (_, root) in policies.items() if root == "source"}

    # ASSET-06: EditorProject.json artifactCache security/schema validation.
    _cache_cfg, cache_errors = validate_artifact_cache_config(project_root, script_file=__file__)
    errors.extend(cache_errors)

    # ASSET-05a physical boundary: manifests must live beside EditorProject.json at the project root,
    # never inside CAResources/ or CAAssets/.
    if os.path.lexists(str(source_root / MANIFEST_FILE_NAME)):
        errors.append(
            f"E_BOUNDARY_SOURCE_HAS_MANIFEST: CAResources/{MANIFEST_FILE_NAME} "
            f"(AssetArtifacts.json must live at the project root beside EditorProject.json)"
        )
    if os.path.lexists(str(asset_root / MANIFEST_FILE_NAME)):
        errors.append(
            f"E_BOUNDARY_ASSETS_HAS_MANIFEST: CAAssets/{MANIFEST_FILE_NAME} "
            f"(AssetArtifacts.json must live at the project root beside EditorProject.json)"
        )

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

    # 2b. ASSET-06: validate <project>/AssetArtifacts.json (ownership/path/reparse/sort/importHash/GUID conflicts)
    manifest, manifest_errors = load_artifact_manifest(project_root, policies, custom_declared_exts)
    errors.extend(manifest_errors)
    manifest_entries: list[dict] = manifest["entries"] if manifest is not None else []
    verified_artifacts = 0

    for entry in manifest_entries:
        product_path = entry["productPath"]
        source_path = entry["sourcePath"]
        guid = entry["assetGuid"]
        sub_key = entry.get("subAssetKey", "")
        entry_usable = bool(entry.get("_ok", True))
        # Merge source .meta claim + manifest product claim into ONE logical 1:1 asset when GUIDs agree (for 1:1 entries);
        # for 1:N sub-asset entries, keep each sub-asset's independent GUID claim under CAAssets/<productPath>.
        target_canon = src_lower.get(source_path.lower())
        meta_label = f"CAResources/{target_canon}" if target_canon is not None else None
        meta_guid = path_claims.get(meta_label) if meta_label is not None else None
        if not entry_usable:
            pass  # structural/ownership errors already reported; do not pollute GUID claims
        elif not sub_key and meta_label is not None and meta_guid is not None:
            if meta_guid == guid:
                path_claims.pop(meta_label, None)
                path_claims[f"{meta_label} <-> CAAssets/{product_path}"] = guid
            # else: conflict already reported as E_ARTIFACT_GUID_MISMATCH by the manifest validator; keep meta claim.
        else:
            path_claims[f"CAAssets/{product_path}"] = guid

        if verify_artifact_hashes:
            product_fp = asset_root / product_path
            product_err = None
            if not os.path.lexists(str(product_fp)):
                product_err = f"CAAssets/{product_path} is missing on disk"
            elif is_reparse_point(product_fp):
                product_err = f"CAAssets/{product_path} is a symlink/reparse point"
            elif not product_fp.is_file():
                product_err = f"CAAssets/{product_path} is not a regular file"
            else:
                bad = find_reparse_component(asset_root, product_path)
                if bad is not None:
                    product_err = f"CAAssets/{product_path} crosses symlink/reparse point '{bad}'"
            if product_err is not None:
                errors.append(
                    f"E_ARTIFACT_HASH_MISMATCH: {product_err} (manifest declares productSha256="
                    f"{entry['productSha256']}, productSizeBytes={entry['productSizeBytes']})"
                )
            else:
                try:
                    actual_hash, actual_size = sha256_file(product_fp)
                except OSError as exc:
                    errors.append(f"E_ARTIFACT_HASH_MISMATCH: CAAssets/{product_path} unreadable ({exc})")
                else:
                    if actual_size != entry["productSizeBytes"] or actual_hash != entry["productSha256"]:
                        errors.append(
                            f"E_ARTIFACT_HASH_MISMATCH: CAAssets/{product_path} actual={actual_hash} "
                            f"({actual_size} bytes) != manifest {entry['productSha256']} "
                            f"({entry['productSizeBytes']} bytes)"
                        )
                    else:
                        verified_artifacts += 1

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
        "artifact_entries": len(manifest_entries),
        "verified_artifacts": verified_artifacts,
    }
    return errors, stats


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Validate CascadedEngine CAResources (pure source) / CAAssets (runtime assets) boundary & identities."
    )
    parser.add_argument("--project", required=True, help="Project directory containing CAResources/ and/or CAAssets/")
    parser.add_argument(
        "--verify-artifact-hashes",
        action="store_true",
        help="Also verify every AssetArtifacts.json entry against the on-disk CAAssets product (sha256 + size).",
    )
    args = parser.parse_args(argv)
    # Pass lexical absolute path (NOT .resolve()) so validate_project catches junction project roots.
    errors, stats = validate_project(Path(os.path.abspath(args.project)), verify_artifact_hashes=args.verify_artifact_hashes)
    if errors:
        for err in errors:
            print(err, file=sys.stderr)
        print(f"FAIL check_assets: {stats}", file=sys.stderr)
        return 1
    print(f"PASS check_assets: {stats}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
