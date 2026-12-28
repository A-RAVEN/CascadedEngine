#!/usr/bin/env python3
"""Read-only static asset identity & reference validator for CascadedEngine projects (3D-08).

Validates the Godot 4 hybrid asset identity model under <project>/CAResources:
- Engine-owned structured JSON assets (.scene, [GameAsset]): top-level "assetGuid" (no .meta)
- External native source files: optional sidecar <file>.meta ({ "formatVersion": 1, "guid": "<uuid>" })
- Folders & .cs files: zero .meta allowed
- Detects:
  1. Duplicate GUIDs across files
  2. Orphan .meta files (target missing)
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
        if low in RESTRICTED_SEGMENTS or low.endswith(".shlib"):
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


def validate_content_root(content_root: Path) -> tuple[list[str], dict[str, int]]:
    errors: list[str] = []
    if not content_root.is_dir():
        return [f"E_MISSING_ROOT: content root does not exist: {content_root}"], {}

    regular_files: dict[str, Path] = {}
    meta_files: list[tuple[str, Path]] = []

    for dirpath, dirnames, filenames in os.walk(content_root, followlinks=False):
        dp = Path(dirpath)
        rel_dir = "" if dp == content_root else dp.relative_to(content_root).as_posix()
        # Prune restricted dirs and symlinks/junctions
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

    lower_to_canonical = {k.lower(): k for k in regular_files}
    path_claims: dict[str, str] = {}
    parsed_json_docs: list[tuple[str, object]] = []

    for rel_meta, full_meta in sorted(meta_files):
        target_rel_raw = rel_meta[: -len(META_EXT)]
        target_canon = lower_to_canonical.get(target_rel_raw.lower())
        if target_canon is None:
            errors.append(f"E_ORPHAN_META: {rel_meta} (target '{target_rel_raw}' missing)")
            continue
        if target_canon.lower().endswith(".cs"):
            errors.append(f"E_DISALLOWED_META: {rel_meta} (.cs scripts must not have sidecar .meta)")
            continue
        try:
            data = json.loads(full_meta.read_text(encoding="utf-8-sig"))
        except Exception as exc:
            errors.append(f"E_MALFORMED_META: {rel_meta} ({exc})")
            continue
        if not isinstance(data, dict):
            errors.append(f"E_MALFORMED_META: {rel_meta} (root is not a JSON object)")
            continue
        ver = data.get("formatVersion")
        if isinstance(ver, bool) or not isinstance(ver, int) or ver < 1 or ver > 1:
            errors.append(f"E_MALFORMED_META: {rel_meta} (unsupported formatVersion={ver!r})")
            continue
        norm_guid = is_valid_uuid(data.get("guid"))
        if norm_guid is None:
            errors.append(f"E_MALFORMED_META: {rel_meta} (invalid guid={data.get('guid')!r})")
            continue
        path_claims[target_canon] = norm_guid

    for rel, fp in sorted(regular_files.items()):
        if rel.lower().endswith(".cs") or not looks_like_json_object(fp):
            continue
        try:
            doc = json.loads(fp.read_text(encoding="utf-8-sig"))
        except Exception:
            continue
        if not isinstance(doc, dict):
            continue
        parsed_json_docs.append((rel, doc))
        if "assetGuid" in doc and doc["assetGuid"] is not None:
            norm = is_valid_uuid(doc["assetGuid"])
            if norm is None:
                errors.append(f"E_MALFORMED_HEADER_GUID: {rel} (invalid assetGuid={doc['assetGuid']!r})")
            else:
                if (rel + META_EXT).lower() in {m[0].lower() for m in meta_files}:
                    errors.append(f"E_REDUNDANT_META: {rel}{META_EXT} (structured asset already embeds assetGuid)")
                path_claims[rel] = norm

    by_guid: dict[str, list[str]] = {}
    for rel, g in path_claims.items():
        by_guid.setdefault(g, []).append(rel)

    valid_guids: dict[str, str] = {}
    for g, paths in sorted(by_guid.items()):
        paths.sort()
        if len(paths) > 1:
            errors.append(f"E_DUPLICATE_GUID: {g} declared by {', '.join(paths)}")
        else:
            valid_guids[g] = paths[0]

    broken_refs = 0
    for rel, doc in parsed_json_docs:
        refs: list[tuple[str, str | None]] = []
        collect_dual_write_refs(doc, refs)
        for raw_guid, hint_path in refs:
            norm = is_valid_uuid(raw_guid)
            if norm is not None and norm in valid_guids:
                continue
            if norm is not None and norm in by_guid and len(by_guid[norm]) > 1:
                errors.append(f"E_CONFLICT_REF: {rel} references conflicting guid={norm}")
                broken_refs += 1
                continue
            if hint_path:
                candidates = [hint_path]
                if not hint_path.lower().endswith(".slang"):
                    candidates.append(hint_path + ".slang")
                if hint_path.lower().endswith(".mesh"):
                    candidates.append(hint_path[:-5] + ".obj")
                if any(c.lower() in lower_to_canonical for c in candidates):
                    continue
            errors.append(f"E_BROKEN_REF: {rel} references missing target guid={raw_guid} path={hint_path or '-'}")
            broken_refs += 1

    stats = {
        "files": len(regular_files),
        "metas": len(meta_files),
        "indexed_guids": len(valid_guids),
        "errors": len(errors),
        "broken_refs": broken_refs,
    }
    return errors, stats


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Validate CascadedEngine CAResources asset identities & references.")
    parser.add_argument("--project", required=True, help="Project directory containing CAResources/")
    args = parser.parse_args(argv)
    content_root = Path(args.project).resolve() / "CAResources"
    errors, stats = validate_content_root(content_root)
    if errors:
        for err in errors:
            print(err, file=sys.stderr)
        print(f"FAIL check_assets: {stats}", file=sys.stderr)
        return 1
    print(f"PASS check_assets: {stats}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
