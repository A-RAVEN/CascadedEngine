#!/usr/bin/env python3
"""Isolated unit tests for Tools/check_assets.py (3D-08)."""
from __future__ import annotations

import json
import shutil
import tempfile
import uuid
from pathlib import Path

from check_assets import validate_content_root


def write_json(path: Path, data: object) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2), encoding="utf-8")


def main() -> int:
    root = Path(tempfile.mkdtemp(prefix="check_assets_test_"))
    try:
        # 1. Clean hybrid project (header GUID on .scene/.mat, sidecar .meta on .png, no folder/.cs .meta)
        cr = root / "Clean" / "CAResources"
        g_scene = str(uuid.uuid4())
        g_mat = str(uuid.uuid4())
        g_png = str(uuid.uuid4())
        write_json(cr / "Scenes" / "Main.scene", {"formatVersion": 5, "assetGuid": g_scene, "scene": {"name": "Main", "entities": []}})
        write_json(cr / "Materials" / "Wood.mat", {"type": "demo.mat", "version": 1, "assetGuid": g_mat, "data": {"Tex": {"guid": g_png, "path": "Textures/Wood.png"}}})
        (cr / "Textures").mkdir(parents=True, exist_ok=True)
        (cr / "Textures" / "Wood.png").write_bytes(b"\x89PNG")
        write_json(cr / "Textures" / "Wood.png.meta", {"formatVersion": 1, "guid": g_png})
        (cr / "Game").mkdir(parents=True, exist_ok=True)
        (cr / "Game" / "Logic.cs").write_text("class Logic {}", encoding="utf-8")

        errs, stats = validate_content_root(cr)
        assert not errs, errs
        assert stats["indexed_guids"] == 3, stats

        # 2. Duplicate GUID detection
        dup = root / "Dup" / "CAResources"
        shutil.copytree(cr, dup)
        (dup / "Textures" / "WoodCopy.png").write_bytes(b"\x89PNG")
        write_json(dup / "Textures" / "WoodCopy.png.meta", {"formatVersion": 1, "guid": g_png})
        errs, _ = validate_content_root(dup)
        assert any("E_DUPLICATE_GUID" in e and "Wood.png" in e and "WoodCopy.png" in e for e in errs), errs

        # 3. Orphan .meta detection
        orphan = root / "Orphan" / "CAResources"
        shutil.copytree(cr, orphan)
        write_json(orphan / "Textures" / "Ghost.png.meta", {"formatVersion": 1, "guid": str(uuid.uuid4())})
        errs, _ = validate_content_root(orphan)
        assert any("E_ORPHAN_META" in e and "Ghost.png.meta" in e for e in errs), errs

        # 4. Malformed .meta detection
        bad = root / "Malformed" / "CAResources"
        shutil.copytree(cr, bad)
        (bad / "Textures" / "Wood.png.meta").write_text("{not-json", encoding="utf-8")
        errs, _ = validate_content_root(bad)
        assert any("E_MALFORMED_META" in e for e in errs), errs

        # 4b. Boolean formatVersion: true must be rejected as E_MALFORMED_META
        bad_bool = root / "MalformedBool" / "CAResources"
        shutil.copytree(cr, bad_bool)
        (bad_bool / "Textures" / "Wood.png.meta").write_text(
            json.dumps({"formatVersion": True, "guid": "11111111-1111-4111-8111-111111111111"}),
            encoding="utf-8",
        )
        errs, _ = validate_content_root(bad_bool)
        assert any("E_MALFORMED_META" in e for e in errs), errs

        # 5. Broken dual-write reference detection (both GUID and path missing)
        broken = root / "BrokenRef" / "CAResources"
        shutil.copytree(cr, broken)
        (broken / "Textures" / "Wood.png").unlink()
        (broken / "Textures" / "Wood.png.meta").unlink()
        errs, _ = validate_content_root(broken)
        assert any("E_BROKEN_REF" in e and "Wood.mat" in e for e in errs), errs

        print("PASS: test_check_assets (clean, duplicate GUID, orphan .meta, malformed .meta, broken ref)")
        return 0
    finally:
        shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
