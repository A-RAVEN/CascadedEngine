#!/usr/bin/env python3
"""Isolated unit tests for Tools/check_assets.py (3D-08 + ASSET-05a + ASSET-05).

Uses explicit require() checks so it is safe under `python -O`.
"""
from __future__ import annotations

import hashlib
import json
import os
import shutil
import subprocess
import tempfile
import uuid
from pathlib import Path

from asset_artifact_manifest import compute_import_hash
from check_assets import DEFAULT_IDENTITY_POLICIES, validate_project


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise RuntimeError(f"FAIL: {msg}")


def write_json(path: Path, data: object) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2), encoding="utf-8")


def file_sha(path: Path) -> tuple[str, int]:
    digest = hashlib.sha256()
    size = 0
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            digest.update(chunk)
            size += len(chunk)
    return digest.hexdigest(), size


def build_entry(
    product_path: str,
    source_path: str,
    asset_guid: str,
    *,
    importer_id: str = "builtin.obj-to-mesh",
    importer_version: int = 1,
    platform: str = "any",
    source_sha: str = "1" * 64,
    meta_sha: str = "",
    product_sha: str = "2" * 64,
    product_size: int = 8,
) -> dict:
    return {
        "assetGuid": asset_guid,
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


def write_manifest(project_root: Path, entries: list[dict], schema_version: int = 1) -> None:
    write_json(project_root / "AssetArtifacts.json", {"schemaVersion": schema_version, "entries": entries})


def make_artifact_project(root: Path, name: str) -> tuple[Path, dict]:
    """Valid project: CAResources/Models/Crate.obj + .meta + CAAssets/Models/Crate.mesh + manifest entry."""
    proj = root / name
    src = proj / "CAResources" / "Models" / "Crate.obj"
    src.parent.mkdir(parents=True, exist_ok=True)
    src.write_bytes(b"o Crate\n")
    guid = str(uuid.uuid4())
    meta = src.with_name(src.name + ".meta")
    write_json(meta, {"formatVersion": 1, "guid": guid})
    prod = proj / "CAAssets" / "Models" / "Crate.mesh"
    prod.parent.mkdir(parents=True, exist_ok=True)
    prod.write_bytes(b"MESHDATA")
    source_sha, _ = file_sha(src)
    meta_sha, _ = file_sha(meta)
    product_sha, product_size = file_sha(prod)
    entry = build_entry(
        "Models/Crate.mesh",
        "Models/Crate.obj",
        guid,
        source_sha=source_sha,
        meta_sha=meta_sha,
        product_sha=product_sha,
        product_size=product_size,
    )
    write_manifest(proj, [entry])
    return proj, entry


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

        # ---- ASSET-06: AssetArtifacts.json validation ----

        # 12. Valid manifest + 1:1 .meta logical merge (same GUID must NOT be E_DUPLICATE_GUID)
        art, art_entry = make_artifact_project(root, "ArtifactClean")
        errs, stats = validate_project(art)
        require(not errs, f"Valid artifact manifest project failed: {errs}")
        require(stats["artifact_entries"] == 1, f"Expected 1 artifact entry: {stats}")
        require(stats["indexed_guids"] == 1, f"1:1 meta/manifest merge must count as one GUID: {stats}")
        errs, vstats = validate_project(art, verify_artifact_hashes=True)
        require(not errs and vstats["verified_artifacts"] == 1, f"verify_artifact_hashes should verify one product: {errs} {vstats}")

        # 13. Forbidden type ownership (.scene/.mat/.shlib), traversal, absolute paths, canonical UUID, hex, importHash
        def manifest_variant(name: str, mutate) -> list[str]:
            proj, base_entry = make_artifact_project(root, name)
            entries = mutate([dict(base_entry)], proj)
            write_manifest(proj, entries)
            errs_local, _ = validate_project(proj)
            return errs_local

        def mut_forbidden_scene(entries, proj):
            proj.joinpath("CAAssets", "Scenes").mkdir(parents=True, exist_ok=True)
            proj.joinpath("CAAssets", "Scenes", "Boom.scene").write_text("{}", encoding="utf-8")
            entries[0]["productPath"] = "Scenes/Boom.scene"
            entries[0]["sourcePath"] = "Scenes/Boom.png"
            return entries

        e = manifest_variant("ManifestForbiddenScene", mut_forbidden_scene)
        require(any("E_ARTIFACT_OWNERSHIP" in x and ".scene" in x for x in e), f"Forbidden .scene product not rejected: {e}")

        def mut_forbidden_mat(entries, proj):
            entries[0]["productPath"] = "Materials/Wood.mat"
            return entries

        e = manifest_variant("ManifestForbiddenMat", mut_forbidden_mat)
        require(any("E_ARTIFACT_OWNERSHIP" in x for x in e), f"Forbidden .mat product not rejected: {e}")

        def mut_traversal(entries, proj):
            entries[0]["productPath"] = "../Escape.mesh"
            return entries

        e = manifest_variant("ManifestTraversal", mut_traversal)
        require(any("E_ARTIFACT_PATH_UNSAFE" in x for x in e), f"'../' productPath not rejected: {e}")

        def mut_absolute(entries, proj):
            entries[0]["productPath"] = "/abs/Crate.mesh"
            return entries

        e = manifest_variant("ManifestAbsolute", mut_absolute)
        require(any("E_ARTIFACT_PATH_UNSAFE" in x for x in e), f"Absolute productPath not rejected: {e}")

        def mut_backslash(entries, proj):
            entries[0]["productPath"] = "Models\\Crate.mesh"
            return entries

        e = manifest_variant("ManifestBackslash", mut_backslash)
        require(any("E_ARTIFACT_PATH_UNSAFE" in x for x in e), f"Backslash productPath not rejected: {e}")

        def mut_restricted(entries, proj):
            entries[0]["productPath"] = "obj/Crate.mesh"
            return entries

        e = manifest_variant("ManifestRestricted", mut_restricted)
        require(any("E_ARTIFACT_PATH_UNSAFE" in x and "obj" in x for x in e), f"Restricted obj/ segment not rejected: {e}")

        def mut_uppercase_guid(entries, proj):
            entries[0]["assetGuid"] = entries[0]["assetGuid"].upper()
            return entries

        e = manifest_variant("ManifestUpperGuid", mut_uppercase_guid)
        require(any("E_ARTIFACT_MANIFEST_INVALID" in x and "canonical" in x for x in e), f"Uppercase UUID not rejected: {e}")

        def mut_bad_uuid(entries, proj):
            entries[0]["assetGuid"] = "not-a-uuid"
            return entries

        e = manifest_variant("ManifestBadUuid", mut_bad_uuid)
        require(any("E_ARTIFACT_MANIFEST_INVALID" in x for x in e), f"Invalid UUID not rejected: {e}")

        def mut_truncated_hex(entries, proj):
            entries[0]["sourceSha256"] = "abc123"
            return entries

        e = manifest_variant("ManifestTruncatedHash", mut_truncated_hex)
        require(any("E_ARTIFACT_MANIFEST_INVALID" in x and "sourceSha256" in x for x in e), f"Truncated hash not rejected: {e}")

        def mut_bad_import_hash(entries, proj):
            entries[0]["importHash"] = "0" * 64
            return entries

        e = manifest_variant("ManifestBadImportHash", mut_bad_import_hash)
        require(any("E_ARTIFACT_HASH_MISMATCH" in x and "importHash" in x for x in e), f"Wrong importHash not rejected: {e}")

        def mut_unknown_field(entries, proj):
            entries[0]["extraField"] = 1
            return entries

        e = manifest_variant("ManifestUnknownField", mut_unknown_field)
        require(any("E_ARTIFACT_MANIFEST_INVALID" in x and "extraField" in x for x in e), f"Unknown field not rejected: {e}")

        def mut_case_dup_product(entries, proj):
            dup = dict(entries[0])
            dup["assetGuid"] = str(uuid.uuid4())
            dup["productPath"] = "Models/crate.mesh"
            dup["sourcePath"] = "Models/Other.obj"
            entries.append(dup)
            return entries

        e = manifest_variant("ManifestCaseDup", mut_case_dup_product)
        require(any("E_ARTIFACT_DUPLICATE_PATH" in x and "case-insensitive" in x for x in e), f"Case-insensitive duplicate not rejected: {e}")

        # 14. schemaVersion mismatch, unsorted (UTF-8 vs UTF-16 non-BMP), misplaced manifest in CAAssets
        sv_proj, sv_entry = make_artifact_project(root, "ManifestSchema2")
        write_manifest(sv_proj, [sv_entry], schema_version=2)
        errs, _ = validate_project(sv_proj)
        require(any("E_ARTIFACT_MANIFEST_INVALID" in x and "schemaVersion" in x for x in errs), f"schemaVersion=2 not rejected: {errs}")

        # U+FF01 (UTF-8 EF BC 81) < U+1F600 (UTF-8 F0 9F 98 80), whereas UTF-16 orders the emoji first.
        sort_proj = root / "ManifestUtf8Sort"
        (sort_proj / "CAAssets").mkdir(parents=True, exist_ok=True)
        (sort_proj / "CAResources").mkdir(parents=True, exist_ok=True)
        e1 = build_entry("Models/A\uff01.mesh", "Models/A1.obj", str(uuid.uuid4()))
        e2 = build_entry("Models/A\U0001F600.mesh", "Models/A2.obj", str(uuid.uuid4()))
        write_manifest(sort_proj, [e1, e2])
        errs, _ = validate_project(sort_proj)
        require(not errs, f"UTF-8 code-point sorted non-BMP entries should pass: {errs}")
        write_manifest(sort_proj, [e2, e1])
        errs, _ = validate_project(sort_proj)
        require(any("E_ARTIFACT_MANIFEST_UNSORTED" in x for x in errs), f"UTF-16-ordered non-BMP manifest must be flagged unsorted: {errs}")

        misplaced = root / "ManifestInsideAssets"
        shutil.copytree(art, misplaced)
        shutil.copy2(misplaced / "AssetArtifacts.json", misplaced / "CAAssets" / "AssetArtifacts.json")
        errs, _ = validate_project(misplaced)
        require(any("E_BOUNDARY_ASSETS_HAS_MANIFEST" in x for x in errs), f"Manifest in CAAssets not rejected: {errs}")

        # 15. .meta GUID conflict => E_ARTIFACT_GUID_MISMATCH; unrelated GUID collision => E_DUPLICATE_GUID
        conflict, c_entry = make_artifact_project(root, "ManifestGuidConflict")
        write_json(conflict / "CAResources" / "Models" / "Crate.obj.meta", {"formatVersion": 1, "guid": str(uuid.uuid4())})
        errs, _ = validate_project(conflict)
        require(any("E_ARTIFACT_GUID_MISMATCH" in x for x in errs), f"GUID mismatch not rejected: {errs}")

        collide, col_entry = make_artifact_project(root, "ManifestGuidCollision")
        write_json(collide / "CAAssets" / "Scenes" / "Main.scene", {"formatVersion": 5, "assetGuid": col_entry["assetGuid"], "scene": {"entities": []}})
        errs, _ = validate_project(collide)
        require(any("E_DUPLICATE_GUID" in x for x in errs), f"Unrelated GUID collision not rejected: {errs}")

        # 16. --verify-artifact-hashes: clean pass, tampered product, missing product
        verify_proj, _ = make_artifact_project(root, "ManifestVerify")
        errs, stats = validate_project(verify_proj, verify_artifact_hashes=True)
        require(not errs and stats["verified_artifacts"] == 1, f"Clean verify failed: {errs} {stats}")
        (verify_proj / "CAAssets" / "Models" / "Crate.mesh").write_bytes(b"TAMPERED")
        errs, _ = validate_project(verify_proj, verify_artifact_hashes=True)
        require(any("E_ARTIFACT_HASH_MISMATCH" in x for x in errs), f"Tampered product hash not detected: {errs}")
        # Without --verify-artifact-hashes the same project is only checked structurally.
        errs, _ = validate_project(verify_proj)
        require(not errs, f"Structural validation must not hash products without the flag: {errs}")
        verify_missing, _ = make_artifact_project(root, "ManifestVerifyMissing")
        (verify_missing / "CAAssets" / "Models" / "Crate.mesh").unlink()
        errs, _ = validate_project(verify_missing, verify_artifact_hashes=True)
        require(any("E_ARTIFACT_HASH_MISMATCH" in x and "missing" in x for x in errs), f"Missing product not detected by verify mode: {errs}")
        errs, _ = validate_project(verify_missing)
        require(not errs, f"product-missing must stay legal without --verify-artifact-hashes: {errs}")

        # 17. Sparse no-source project: manifest GUID resolves refs to moved/missing products
        sparse = root / "SparseNoSource"
        sparse_ca = sparse / "CAAssets"
        sparse_ca.mkdir(parents=True, exist_ok=True)
        g_move = str(uuid.uuid4())
        moved_prod = sparse_ca / "Models" / "New.mesh"
        moved_prod.parent.mkdir(parents=True, exist_ok=True)
        moved_prod.write_bytes(b"MOVEDMESH")
        moved_sha, moved_size = file_sha(moved_prod)
        sparse_entry = build_entry(
            "Models/New.mesh",
            "Models/Crate.obj",
            g_move,
            source_sha="3" * 64,
            meta_sha="",
            product_sha=moved_sha,
            product_size=moved_size,
        )
        write_manifest(sparse, [sparse_entry])
        write_json(sparse_ca / "Scenes" / "Main.scene", {
            "formatVersion": 5,
            "assetGuid": str(uuid.uuid4()),
            "entities": [{"meshGuid": g_move, "meshPath": "Models/Old.mesh"}],
        })
        require(not (sparse / "CAResources").exists(), "Sparse fixture must not have CAResources/")
        errs, stats = validate_project(sparse)
        require(not errs, f"Sparse no-source project with moved product must pass: {errs}")
        require(stats["indexed_guids"] == 2, f"Expected scene GUID + manifest GUID: {stats}")
        # product-missing is a legal sparse state without --verify-artifact-hashes
        moved_prod.unlink()
        errs, _ = validate_project(sparse)
        require(not errs, f"product-missing sparse state must stay legal: {errs}")
        errs, _ = validate_project(sparse, verify_artifact_hashes=True)
        require(any("E_ARTIFACT_HASH_MISMATCH" in x for x in errs), f"Verify must flag product-missing: {errs}")

        # 18. Broken reference to an unknown GUID still fails even in sparse mode
        write_json(sparse_ca / "Scenes" / "Main.scene", {
            "formatVersion": 5,
            "assetGuid": str(uuid.uuid4()),
            "entities": [{"meshGuid": str(uuid.uuid4()), "meshPath": "Models/Ghost.mesh"}],
        })
        errs, _ = validate_project(sparse)
        require(any("E_BROKEN_REF" in x for x in errs), f"Unknown GUID reference must still fail: {errs}")

        # 19. Invalid empty directory still fails (existing E_MISSING_ROOT behavior)
        empty_dir = root / "EmptyDir"
        empty_dir.mkdir(parents=True, exist_ok=True)
        errs, _ = validate_project(empty_dir)
        require(any("E_MISSING_ROOT" in x for x in errs), f"Empty directory must fail E_MISSING_ROOT: {errs}")

        # 20. EditorProject.json artifactCache security/schema validation (E_INSECURE_CACHE_CONFIG)
        def cache_config_errors(name: str, artifact_cache: object, *, raw_text: str | None = None) -> list[str]:
            proj = root / name
            shutil.copytree(clean, proj)
            if raw_text is not None:
                (proj / "EditorProject.json").write_text(raw_text, encoding="utf-8")
            else:
                write_json(proj / "EditorProject.json", {
                    "schemaVersion": 2,
                    "name": name,
                    "artifactCache": artifact_cache,
                })
            errs_local, _ = validate_project(proj)
            return errs_local

        external_cache_dir = root / "ExternalSharedDdc"
        external_cache_dir.mkdir(parents=True, exist_ok=True)

        e = cache_config_errors("CachePlaintextToken", {"token": "super-secret"})
        require(any("E_INSECURE_CACHE_CONFIG" in x and "token" in x for x in e), f"Plaintext token key not rejected: {e}")

        e = cache_config_errors("CacheNestedCred", {"nested": {"apiKey": "abc"}})
        require(any("E_INSECURE_CACHE_CONFIG" in x and "apiKey" in x for x in e), f"Nested plaintext credential not rejected: {e}")

        e = cache_config_errors("CacheAuthHeader", {"Authorization": "Bearer xyz"})
        require(any("E_INSECURE_CACHE_CONFIG" in x for x in e), f"Authorization key not rejected: {e}")

        e = cache_config_errors("CacheTokenValue", {"authTokenEnvVar": "Bearer eyJhbGciOi"})
        require(any("E_INSECURE_CACHE_CONFIG" in x and "authTokenEnvVar" in x for x in e), f"Token value in authTokenEnvVar not rejected: {e}")

        e = cache_config_errors("CacheLocalInAssets", {"localDir": "CAAssets/ddc"})
        require(any("E_INSECURE_CACHE_CONFIG" in x and "CAAssets" in x for x in e), f"localDir inside CAAssets not rejected: {e}")

        e = cache_config_errors("CacheLocalInSources", {"localDir": "CAResources/ddc"})
        require(any("E_INSECURE_CACHE_CONFIG" in x and "CAResources" in x for x in e), f"localDir inside CAResources not rejected: {e}")

        e = cache_config_errors("CacheLocalEscape", {"localDir": "../ddc-outside"})
        require(any("E_INSECURE_CACHE_CONFIG" in x and "escape" in x.lower() for x in e), f"localDir escape not rejected: {e}")

        e = cache_config_errors("CacheLocalAbsoluteOutside", {"localDir": str(external_cache_dir)})
        require(any("E_INSECURE_CACHE_CONFIG" in x and "escape" in x.lower() for x in e), f"Config localDir outside project not rejected: {e}")

        # C# parity: localDir must be relative strictly inside .cascaded/, and restricted dirs/project root rejected for both localDir & remoteDir.
        for bad_name, bad_cfg in [
            ("CacheLocalDot", {"localDir": "."}),
            ("CacheLocalObj", {"localDir": "obj"}),
            ("CacheLocalMyCache", {"localDir": "MyCache"}),
            ("CacheLocalCascadedRoot", {"localDir": ".cascaded"}),
            ("CacheLocalShlib", {"localDir": ".cascaded/Foo.shLib/sub"}),
            ("CacheRemoteDot", {"remoteDir": "."}),
            ("CacheRemoteParent", {"remoteDir": ".."}),
            ("CacheRemoteObj", {"remoteDir": "obj"}),
            ("CacheRemoteBin", {"remoteDir": "bin"}),
            ("CacheRemoteShaderManifests", {"remoteDir": "CAAssets.shader-manifests"}),
            ("CacheRemoteShlib", {"remoteDir": "Foo.shLib/sub"}),
        ]:
            e = cache_config_errors(bad_name, bad_cfg)
            require(any("E_INSECURE_CACHE_CONFIG" in x for x in e), f"{bad_name} ({bad_cfg}) not rejected: {e}")

        # Absolute localDir even pointing inside <project>/.cascaded/ddc must be rejected (matches C# ValidateProjectLocalCacheDirectory).
        abs_local_proj = root / "CacheLocalAbsInside"
        (abs_local_proj / "CAAssets").mkdir(parents=True, exist_ok=True)
        write_json(abs_local_proj / "EditorProject.json", {
            "schemaVersion": 2,
            "name": "CacheLocalAbsInside",
            "artifactCache": {"localDir": str((abs_local_proj / ".cascaded" / "ddc").resolve())},
        })
        e_abs_inside, _ = validate_project(abs_local_proj)
        require(any("E_INSECURE_CACHE_CONFIG" in x for x in e_abs_inside), f"Absolute localDir inside project not rejected: {e_abs_inside}")

        # Windows junction passed as --project or cache dir must be caught BEFORE .resolve().
        if os.name == "nt":
            junc_proj = root / "JunctionCheckProject"
            mk = subprocess.run(
                ["cmd", "/d", "/c", "mklink", "/J", str(junc_proj), str(art)],
                capture_output=True, text=True, check=False,
            )
            if mk.returncode == 0:
                try:
                    e_junc, _ = validate_project(junc_proj)
                    require(any("E_ARTIFACT_REPARSE_POINT" in x for x in e_junc),
                            f"validate_project must reject junction project root: {e_junc}")
                    junc_local_proj = root / "JunctionLocalDirProj"
                    (junc_local_proj / "CAAssets").mkdir(parents=True, exist_ok=True)
                    (junc_local_proj / ".cascaded").mkdir(parents=True, exist_ok=True)
                    junc_ddc = junc_local_proj / ".cascaded" / "ddc_link"
                    mk2 = subprocess.run(
                        ["cmd", "/d", "/c", "mklink", "/J", str(junc_ddc), str(external_cache_dir)],
                        capture_output=True, text=True, check=False,
                    )
                    if mk2.returncode == 0:
                        try:
                            write_json(junc_local_proj / "EditorProject.json", {
                                "schemaVersion": 2,
                                "name": "JunctionLocalDirProj",
                                "artifactCache": {"localDir": ".cascaded/ddc_link"},
                            })
                            e_junc_cfg, _ = validate_project(junc_local_proj)
                            require(any("E_INSECURE_CACHE_CONFIG" in x and "reparse" in x.lower() for x in e_junc_cfg),
                                    f"junction localDir must be rejected before .resolve(): {e_junc_cfg}")
                        finally:
                            subprocess.run(["cmd", "/d", "/c", "rmdir", str(junc_ddc)],
                                           capture_output=True, check=False)
                finally:
                    subprocess.run(["cmd", "/d", "/c", "rmdir", str(junc_proj)],
                                   capture_output=True, check=False)

        e = cache_config_errors("CacheRemoteDirInAssets", {"remoteDir": "CAAssets/shared"})
        require(any("E_INSECURE_CACHE_CONFIG" in x for x in e), f"remoteDir inside CAAssets not rejected: {e}")

        e = cache_config_errors("CacheUrlScheme", {"remoteUrl": "ftp://127.0.0.1/ddc"})
        require(any("E_INSECURE_CACHE_CONFIG" in x for x in e), f"Non-http remoteUrl not rejected: {e}")

        e = cache_config_errors("CacheUrlUserInfo", {"remoteUrl": "http://user:pass@127.0.0.1:8787"})
        require(any("E_INSECURE_CACHE_CONFIG" in x for x in e), f"Credential-bearing remoteUrl not rejected: {e}")

        e = cache_config_errors("CacheUrlQuery", {"remoteUrl": "http://127.0.0.1:8787?token=abc"})
        require(any("E_INSECURE_CACHE_CONFIG" in x for x in e), f"remoteUrl with query token not rejected: {e}")

        e = cache_config_errors("CacheReadOnlyType", {"readOnly": "yes"})
        require(any("E_ARTIFACT_CACHE_CONFIG" in x for x in e), f"Non-boolean readOnly not rejected: {e}")

        e = cache_config_errors(
            "CacheDuplicateKey",
            None,
            raw_text='{"schemaVersion": 2, "artifactCache": {"readOnly": false}, "artifactCache": {"readOnly": true}}',
        )
        require(any("E_ARTIFACT_CACHE_CONFIG" in x and "duplicate" in x for x in e), f"Duplicate artifactCache key not rejected: {e}")

        e = cache_config_errors("CacheValidConfig", {
            "localDir": ".cascaded/ddc",
            "remoteDir": str(external_cache_dir),
            "remoteUrl": "http://127.0.0.1:8787",
            "readOnly": False,
            "push": False,
            "authTokenEnvVar": "CASCADED_DDC_TOKEN",
            "futureUnknownKey": 1,
        })
        require(not any("CACHE" in x for x in e), f"Valid artifactCache config rejected: {e}")

        print(
            "PASS: test_check_assets (dual-root, duplicate/orphan/malformed/disallowed .meta, boundary, "
            "custom assetIdentityPolicies, AssetArtifacts.json ownership/path/sort/importHash/GUID, "
            "--verify-artifact-hashes, sparse no-source, E_INSECURE_CACHE_CONFIG)"
        )
        return 0
    finally:
        shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
