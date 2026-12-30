#!/usr/bin/env python3
"""Isolated unit tests for Tools/check_assets.py (3D-08 + ASSET-05a + ASSET-05).

Uses explicit require() checks so it is safe under `python -O`.
"""
from __future__ import annotations

import json
import shutil
import tempfile
import uuid
from pathlib import Path

from check_assets import DEFAULT_IDENTITY_POLICIES, validate_project


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise RuntimeError(f"FAIL: {msg}")


def write_json(path: Path, data: object) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2), encoding="utf-8")


def main() -> int:
    root = Path(tempfile.mkdtemp(prefix="check_assets_test_"))
    try:
        # 1. Clean dual-root hybrid project (CAAssets header GUID on .scene/.mat, CAResources sidecar .meta on .png, no .cs/.rml .meta)
        clean = root / "Clean"
        cr = clean / "CAResources"
        ca = clean / "CAAssets"
        g_scene = str(uuid.uuid4())
        g_mat = str(uuid.uuid4())
        g_png = str(uuid.uuid4())
        write_json(ca / "Scenes" / "Main.scene", {"formatVersion": 5, "assetGuid": g_scene, "scene": {"name": "Main", "entities": []}})
        write_json(ca / "Materials" / "Wood.mat", {"type": "demo.mat", "version": 1, "assetGuid": g_mat, "data": {"Tex": {"guid": g_png, "path": "Textures/Wood.png"}}})
        (ca / "UI").mkdir(parents=True, exist_ok=True)
        (ca / "UI" / "Hud.rml").write_text("<rml/>", encoding="utf-8")
        (cr / "Textures").mkdir(parents=True, exist_ok=True)
        (cr / "Textures" / "Wood.png").write_bytes(b"\x89PNG")
        write_json(cr / "Textures" / "Wood.png.meta", {"formatVersion": 1, "guid": g_png})
        (cr / "Game").mkdir(parents=True, exist_ok=True)
        (cr / "Game" / "Logic.cs").write_text("class Logic {}", encoding="utf-8")

        errs, stats = validate_project(clean)
        require(not errs, f"Clean project should have 0 errors: {errs}")
        require(stats["indexed_guids"] == 3, f"Expected 3 indexed GUIDs, got {stats}")

        # 2. Duplicate GUID detection
        dup = root / "Dup"
        shutil.copytree(clean, dup)
        (dup / "CAResources" / "Textures" / "WoodCopy.png").write_bytes(b"\x89PNG")
        write_json(dup / "CAResources" / "Textures" / "WoodCopy.png.meta", {"formatVersion": 1, "guid": g_png})
        errs, _ = validate_project(dup)
        require(any("E_DUPLICATE_GUID" in e and "Wood.png" in e and "WoodCopy.png" in e for e in errs), f"Missing E_DUPLICATE_GUID: {errs}")

        # 3. Orphan .meta detection
        orphan = root / "Orphan"
        shutil.copytree(clean, orphan)
        write_json(orphan / "CAResources" / "Textures" / "Ghost.png.meta", {"formatVersion": 1, "guid": str(uuid.uuid4())})
        errs, _ = validate_project(orphan)
        require(any("E_ORPHAN_META" in e and "Ghost.png.meta" in e for e in errs), f"Missing E_ORPHAN_META: {errs}")

        # 4. Malformed .meta detection (syntax + boolean formatVersion)
        bad = root / "Malformed"
        shutil.copytree(clean, bad)
        (bad / "CAResources" / "Textures" / "Wood.png.meta").write_text("{not-json", encoding="utf-8")
        errs, _ = validate_project(bad)
        require(any("E_MALFORMED_META" in e for e in errs), f"Missing E_MALFORMED_META: {errs}")

        bad_bool = root / "MalformedBool"
        shutil.copytree(clean, bad_bool)
        write_json(bad_bool / "CAResources" / "Textures" / "Wood.png.meta", {"formatVersion": True, "guid": str(uuid.uuid4())})
        errs, _ = validate_project(bad_bool)
        require(any("E_MALFORMED_META" in e for e in errs), f"Missing boolean E_MALFORMED_META: {errs}")

        # 5. Broken dual-write reference detection
        broken = root / "BrokenRef"
        shutil.copytree(clean, broken)
        (broken / "CAResources" / "Textures" / "Wood.png").unlink()
        (broken / "CAResources" / "Textures" / "Wood.png.meta").unlink()
        errs, _ = validate_project(broken)
        require(any("E_BROKEN_REF" in e and "Wood.mat" in e for e in errs), f"Missing E_BROKEN_REF: {errs}")

        # 6. Disallowed .meta on non-SidecarMeta types (.cs and custom storage='none' source file)
        disallowed_cs = root / "DisallowedCsMeta"
        shutil.copytree(clean, disallowed_cs)
        write_json(disallowed_cs / "CAResources" / "Game" / "Logic.cs.meta", {"formatVersion": 1, "guid": str(uuid.uuid4())})
        errs, _ = validate_project(disallowed_cs)
        require(any("E_DISALLOWED_META" in e and "Logic.cs.meta" in e for e in errs), f"Missing E_DISALLOWED_META on .cs: {errs}")

        # 7. Cross-root boundary violations (runtime asset in CAResources, source file or .meta in CAAssets)
        bad_bound = root / "BadBoundary"
        shutil.copytree(clean, bad_bound)
        (bad_bound / "CAResources" / "Bad.scene").write_text("{}", encoding="utf-8")
        (bad_bound / "CAAssets" / "Bad.cs").write_text("", encoding="utf-8")
        write_json(bad_bound / "CAAssets" / "UI" / "Hud.rml.meta", {"formatVersion": 1, "guid": str(uuid.uuid4())})
        errs, _ = validate_project(bad_bound)
        require(any("E_BOUNDARY_SOURCE_HAS_RUNTIME_ASSET" in e for e in errs), f"Missing source boundary error: {errs}")
        require(any("E_BOUNDARY_ASSETS_HAS_SOURCE_FILE" in e for e in errs), f"Missing assets boundary error: {errs}")
        require(any("E_BOUNDARY_ASSETS_HAS_META" in e for e in errs), f"Missing assets meta error: {errs}")

        # 8. Custom EditorProject.json assetIdentityPolicies (valid + boundary enforcement + disallowed .meta)
        custom = root / "CustomPolicy"
        shutil.copytree(clean, custom)
        g_dlg = str(uuid.uuid4())
        write_json(custom / "EditorProject.json", {
            "schemaVersion": 2,
            "name": "CustomPolicy",
            "assetIdentityPolicies": [
                {"extension": ".dlg", "storage": "embeddedHeader", "targetRoot": "assets"},
                {"extension": ".notes", "storage": "none", "targetRoot": "source"},
            ],
        })
        write_json(custom / "CAAssets" / "Story" / "Intro.dlg", {"type": "demo.dlg", "version": 1, "assetGuid": g_dlg, "data": {}})
        (custom / "CAResources" / "Docs").mkdir(parents=True, exist_ok=True)
        (custom / "CAResources" / "Docs" / "Design.notes").write_text("hello", encoding="utf-8")
        errs, stats = validate_project(custom)
        require(not errs, f"Valid custom policy project failed: {errs}")
        require(stats["indexed_guids"] == 4, f"Expected 4 indexed GUIDs including custom .dlg, got {stats}")

        # Custom .dlg wrongly placed in CAResources + disallowed .meta on custom .notes (storage='none')
        (custom / "CAResources" / "Wrong.dlg").write_text("{}", encoding="utf-8")
        write_json(custom / "CAResources" / "Docs" / "Design.notes.meta", {"formatVersion": 1, "guid": str(uuid.uuid4())})
        errs, _ = validate_project(custom)
        require(any("E_BOUNDARY_SOURCE_HAS_RUNTIME_ASSET" in e and "Wrong.dlg" in e for e in errs), f"Custom targetRoot boundary not enforced: {errs}")
        require(any("E_DISALLOWED_META" in e and "Design.notes.meta" in e for e in errs), f"Custom storage='none' .meta not rejected: {errs}")

        # 9. Invalid custom assetIdentityPolicies (sidecarMeta+assets, embeddedHeader+source, overriding builtin)
        bad_pol = root / "InvalidPolicy"
        shutil.copytree(clean, bad_pol)
        write_json(bad_pol / "EditorProject.json", {
            "schemaVersion": 2,
            "name": "InvalidPolicy",
            "assetIdentityPolicies": [
                {"extension": ".foo", "storage": "sidecarMeta", "targetRoot": "assets"},
                {"extension": ".bar", "storage": "embeddedHeader", "targetRoot": "source"},
                {"extension": ".scene", "storage": "sidecarMeta", "targetRoot": "source"},
            ],
        })
        errs, _ = validate_project(bad_pol)
        pol_errs = [e for e in errs if "E_INVALID_IDENTITY_POLICY" in e]
        require(len(pol_errs) == 3, f"Expected 3 E_INVALID_IDENTITY_POLICY errors, got {errs}")

        # 10. Malformed EditorProject.json (broken JSON & non-object root) must fail non-zero with E_INVALID_IDENTITY_POLICY
        bad_json_proj = root / "BadManifestJson"
        shutil.copytree(clean, bad_json_proj)
        (bad_json_proj / "EditorProject.json").write_text("{broken json", encoding="utf-8")
        errs, _ = validate_project(bad_json_proj)
        require(any("E_INVALID_IDENTITY_POLICY" in e for e in errs), f"Broken EditorProject.json must fail: {errs}")

        bad_root_proj = root / "BadManifestRoot"
        shutil.copytree(clean, bad_root_proj)
        (bad_root_proj / "EditorProject.json").write_text("[]", encoding="utf-8")
        errs, _ = validate_project(bad_root_proj)
        require(any("E_INVALID_IDENTITY_POLICY" in e for e in errs), f"Non-object EditorProject.json must fail: {errs}")

        # 11. Unknown extension structured [GameAsset] JSON envelope ({type, version, data}) + .meta in CAResources must fail E_DISALLOWED_META
        env_proj = root / "EnvelopeMeta"
        shutil.copytree(clean, env_proj)
        write_json(env_proj / "CAResources" / "Custom.weird", {"type": "demo.weird", "version": 1, "data": {"x": 1}})
        write_json(env_proj / "CAResources" / "Custom.weird.meta", {"formatVersion": 1, "guid": str(uuid.uuid4())})
        errs, _ = validate_project(env_proj)
        require(any("E_DISALLOWED_META" in e and "Custom.weird.meta" in e for e in errs), f"Structured envelope .meta must fail E_DISALLOWED_META: {errs}")

        require(DEFAULT_IDENTITY_POLICIES[".scene"] == ("embeddedHeader", "assets"), "Built-in .scene policy mismatch")
        require(DEFAULT_IDENTITY_POLICIES[".rml"] == ("none", "assets"), "Built-in .rml policy mismatch")
        require(DEFAULT_IDENTITY_POLICIES[".cs"] == ("none", "source"), "Built-in .cs policy mismatch")
        require(DEFAULT_IDENTITY_POLICIES[".png"] == ("sidecarMeta", "source"), "Built-in .png policy mismatch")

        print("PASS: test_check_assets (dual-root, duplicate/orphan/malformed/disallowed .meta, boundary, custom assetIdentityPolicies)")
        return 0
    finally:
        shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
