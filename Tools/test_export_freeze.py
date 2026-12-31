#!/usr/bin/env python3
"""Unit tests for ASSET-06 export-time GUID reference freezing in Tools/export_standalone.py.

Covers the Tools-side half of Task 4.3 (stable-asset-references): the exported CascadedPlayer
package carries no AssetArtifacts.json and no .meta sidecars, so stale GUID-backed runtime paths
in exported .scene/.cue/structured assets must be frozen to the current CAAssets runtime path,
while the source project stays untouched and the export stays zero-manifest / zero-bloat.

Pure stdlib, no bare `assert` (Python -O safe). Run: python -O -B Tools/test_export_freeze.py
"""
from __future__ import annotations

import json
import shutil
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import export_standalone as ex  # noqa: E402


def require(condition: object, message: str) -> None:
    if not condition:
        raise RuntimeError(f"FAIL: {message}")


def manifest_entry(
    guid: str,
    product_path: str,
    source_path: str,
    importer_id: str = "builtin.obj-to-mesh",
    product_ext: str = ".mesh",
) -> dict:
    require(product_path.lower().endswith(product_ext), f"test fixture product suffix mismatch: {product_path}")
    return {
        "assetGuid": guid,
        "productPath": product_path,
        "sourcePath": source_path,
        "importerId": importer_id,
        "importerVersion": 1,
        "platform": "any",
        "sourceSha256": "a" * 64,
        "metaSha256": "",
        "importHash": "b" * 64,
        "productSha256": "c" * 64,
        "productSizeBytes": 16,
    }


def write_json(path: Path, doc: object) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(doc, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def build_fixture(project: Path) -> None:
    guid_mesh = "11111111-2222-4333-8444-555555555555"
    guid_aud = "22222222-3333-4444-8555-666666666666"
    guid_meta = "33333333-4444-4555-8666-777777777777"
    guid_scene = "44444444-5555-4666-8777-888888888888"

    # Moved mesh product: source is Models/Rig/Old.obj, runtime product is Models/New.mesh.
    write_json(
        project / "AssetArtifacts.json",
        {
            "schemaVersion": 1,
            "entries": [
                manifest_entry(guid_mesh, "Models/New.mesh", "Models/Rig/Old.obj"),
                manifest_entry(guid_aud, "Audio/Sub/New.aud", "Audio/Sub/New.wav", "audio.caau", ".aud"),
            ],
        },
    )
    write_json(project / "CAResources" / "Models" / "Rig" / "Old.obj.meta", {"formatVersion": 1, "guid": guid_mesh})
    write_json(project / "CAResources" / "Audio" / "Sub" / "New.wav.meta", {"formatVersion": 1, "guid": guid_aud})
    # Sidecar-only identity (no manifest entry): GUID must still resolve to the same-named runtime file.
    write_json(project / "CAResources" / "Audio" / "Legacy.wav.meta", {"formatVersion": 1, "guid": guid_meta})

    assets = project / "CAAssets"
    (assets / "Models").mkdir(parents=True, exist_ok=True)
    (assets / "Models" / "New.mesh").write_bytes(b"CATM" + b"\x00" * 12)
    (assets / "Audio" / "Sub").mkdir(parents=True, exist_ok=True)
    (assets / "Audio" / "Sub" / "New.aud").write_bytes(b"CATA" + b"\x00" * 12)
    (assets / "Audio" / "Legacy.aud").write_bytes(b"CATA" + b"\x00" * 12)

    # Scene with stale paths: sibling meshGuid/meshPath, object-form AssetRef, and a cue AudioRef.
    write_json(
        assets / "Scenes" / "Main.scene",
        {
            "formatVersion": 5,
            "assetGuid": guid_scene,
            "scene": {
                "name": "Fixture",
                "entities": [
                    {
                        "id": "10000000-0000-4000-8000-000000000001",
                        "name": "Hero",
                        "components": [
                            {
                                "type": "render.mesh",
                                "version": 1,
                                "data": {
                                    "shaderPath": "Shaders/Stale",
                                    "shaderGuid": "99999999-9999-4999-8999-999999999999",
                                    "meshPath": "Models/Old.mesh",
                                    "meshGuid": guid_mesh,
                                },
                            },
                            {
                                "type": "audio.source",
                                "version": 1,
                                "data": {"Cue": {"guid": guid_aud, "path": "Audio/Old.cue"}},
                            },
                            {
                                "type": "render.sprite",
                                "version": 1,
                                "data": {"Texture": {"guid": guid_meta, "path": "Audio/Stale.aud"}},
                            },
                            {
                                "type": "render.sprite",
                                "version": 1,
                                "data": {"Texture": {"guid": "88888888-8888-4888-8888-888888888888", "path": "Models/Keep.mesh"}},
                            },
                        ],
                    }
                ],
            },
        },
    )
    # Cue whose clip is a dual-write object pointing at the moved audio product.
    write_json(
        assets / "Audio" / "Event.cue",
        {
            "assetGuid": "55555555-6666-4777-8888-999999999999",
            "type": "audio.sound-cue",
            "version": 1,
            "data": {"Clips": [{"guid": guid_aud, "path": "Audio/Old.aud"}], "Bus": 2},
        },
    )
    # Unrelated structured asset without any GUID references must stay byte-identical.
    write_json(assets / "Misc" / "Plain.json", {"assetGuid": "66666666-7777-4888-8999-aaaaaaaaaaaa", "note": "keep"})


def test_freeze(work: Path) -> None:
    project = work / "Proj"
    build_fixture(project)
    src_assets = project / "CAAssets"
    export_assets = work / "Export" / "CAAssets"
    shutil.copytree(src_assets, export_assets)

    scene_src_before = (src_assets / "Scenes" / "Main.scene").read_text(encoding="utf-8")
    cue_src_before = (src_assets / "Audio" / "Event.cue").read_text(encoding="utf-8")
    plain_before = (export_assets / "Misc" / "Plain.json").read_bytes()

    # GUID normalization accepts non-canonical input forms.
    require(
        ex._normalize_guid("{11111111-2222-4333-8444-555555555555}") == "11111111-2222-4333-8444-555555555555",
        "brace/uppercase GUID must normalize to canonical lowercase",
    )
    require(ex._normalize_guid("not-a-guid") is None, "garbage GUID must be rejected")
    require(ex._safe_rel_path("../escape.mesh") is None, "escaping relative path must be rejected")

    frozen, errors = ex.freeze_exported_asset_references(project, src_assets, export_assets)
    require(errors == [], f"unexpected freeze errors: {errors}")
    require(frozen == 3, f"expected 3 frozen references, got {frozen}")

    scene = json.loads((export_assets / "Scenes" / "Main.scene").read_text(encoding="utf-8"))
    comps = {c["type"] + ":" + str(i): c["data"] for i, c in enumerate(scene["scene"]["entities"][0]["components"])}
    mesh = comps["render.mesh:0"]
    require(mesh["meshPath"] == "Models/New.mesh", f"meshPath not frozen: {mesh['meshPath']}")
    require(mesh["meshGuid"] == "11111111-2222-4333-8444-555555555555", "meshGuid must be preserved")
    require(
        mesh["shaderPath"] == "Shaders/Stale",
        f"shaderPath must stay untouched when the shader source is not in CAAssets: {mesh['shaderPath']}",
    )
    require(comps["audio.source:1"]["Cue"]["path"] == "Audio/Sub/New.aud", "object AssetRef not frozen")
    require(
        comps["audio.source:1"]["Cue"]["guid"] == "22222222-3333-4444-8555-666666666666",
        "object AssetRef guid must be preserved",
    )
    require(
        comps["render.sprite:2"]["Texture"]["path"] == "Audio/Stale.aud",
        "sidecar-.meta-only GUID with no same-named CAAssets runtime file must not be rewritten",
    )
    require(
        comps["render.sprite:3"]["Texture"]["path"] == "Models/Keep.mesh",
        "unresolvable GUID reference must be left untouched",
    )

    cue = json.loads((export_assets / "Audio" / "Event.cue").read_text(encoding="utf-8"))
    require(cue["data"]["Clips"][0]["path"] == "Audio/Sub/New.aud", f"cue clip path not frozen: {cue['data']['Clips'][0]}")

    # Source project is never modified; unrelated exported asset is untouched byte-for-byte.
    require((src_assets / "Scenes" / "Main.scene").read_text(encoding="utf-8") == scene_src_before, "source project scene modified")
    require((src_assets / "Audio" / "Event.cue").read_text(encoding="utf-8") == cue_src_before, "source project cue modified")
    require((export_assets / "Misc" / "Plain.json").read_bytes() == plain_before, "unrelated asset rewritten")

    # Second run is idempotent (zero rewrites).
    again, errors2 = ex.freeze_exported_asset_references(project, src_assets, export_assets)
    require(errors2 == [] and again == 0, f"freeze must be idempotent, got frozen={again} errors={errors2}")

    # Missing product target: manifest points at a product absent from the exported copy -> no rewrite.
    project2 = work / "Proj2"
    build_fixture(project2)
    (project2 / "CAAssets" / "Models" / "New.mesh").unlink()
    exp2 = work / "Export2" / "CAAssets"
    shutil.copytree(project2 / "CAAssets", exp2)
    frozen2, errors3 = ex.freeze_exported_asset_references(project2, project2 / "CAAssets", exp2)
    require(errors3 == [], f"unexpected errors: {errors3}")
    scene2 = json.loads((exp2 / "Scenes" / "Main.scene").read_text(encoding="utf-8"))
    require(
        scene2["scene"]["entities"][0]["components"][0]["data"]["meshPath"] == "Models/Old.mesh",
        "missing exported product must not be rewritten into a dangling path",
    )
    require(frozen2 == 2, f"expected 2 frozen references with the mesh product missing, got {frozen2}")


def test_manifest_audit(work: Path) -> None:
    export_dir = work / "AuditExport"
    (export_dir / "CAAssets").mkdir(parents=True, exist_ok=True)
    write_json(export_dir / "CAAssets" / "Scenes" / "Main.scene", {"formatVersion": 5})
    require(ex.audit_export_directory(export_dir) == [], "clean export must have zero violations")
    write_json(export_dir / "AssetArtifacts.json", {"schemaVersion": 1, "entries": []})
    violations = ex.audit_export_directory(export_dir)
    require(
        any("assetartifacts.json" in v.lower() for v in violations),
        f"AssetArtifacts.json in export must be flagged, got: {violations}",
    )
    (export_dir / "AssetArtifacts.json").unlink()
    (export_dir / ".cascaded" / "ddc").mkdir(parents=True, exist_ok=True)
    violations2 = ex.audit_export_directory(export_dir)
    require(any(".cascaded" in v.lower() for v in violations2), f".cascaded/ in export must be flagged, got: {violations2}")

    # Malformed manifest must fail the freeze step instead of silently exporting stale paths.
    bad_project = work / "BadProj"
    (bad_project / "CAAssets").mkdir(parents=True, exist_ok=True)
    (bad_project / "AssetArtifacts.json").write_text("{ not json", encoding="utf-8")
    frozen, errors = ex.freeze_exported_asset_references(bad_project, bad_project / "CAAssets", bad_project / "CAAssets")
    require(frozen == 0 and any("AssetArtifacts.json" in e for e in errors), f"malformed manifest must error: {errors}")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="cascaded-export-freeze-") as tmp:
        work = Path(tmp)
        print("test_export_freeze:")
        test_freeze(work)
        print("  [ok] export GUID reference freezing (scene pairs, AssetRef objects, cue clips, unresolvable GUID untouched, missing targets)")
        test_manifest_audit(work)
        print("  [ok] export audit rejects AssetArtifacts.json / .cascaded, malformed manifest errors")
    print("PASS: test_export_freeze (ASSET-06 export runtime-path freezing, zero manifest, zero source mutation)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
