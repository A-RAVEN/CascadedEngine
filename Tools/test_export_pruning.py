#!/usr/bin/env python3
"""Unit + end-to-end tests for PKG-02 publish settings and reference-closure asset pruning.

Covers:
- Deterministic read-only BFS closure (sub-scenes, moved GUID .mesh/.aud, custom embeddedHeader
  [GameAsset] .dlg -> .tex, .cue/.aud plain/dual-write/inline JSON, .rml/.rcss/url() fonts/images,
  alwaysInclude directory + file prefixes, orphan pruning, cycle termination).
- Fail-closed missing seeds (defaultScene / includedScenes / alwaysInclude) with no partial export.
- EditorProject.json "publish" priority (explicit CLI overrides config) and validation red lines.
- Refusal to clean non-export non-empty dirs, protected directories (Scripting/, CAAssets/, project
  root) and Windows junctions; existing export marker dir is cleanable.
- Zero source mutation, zero export contamination, frozen exported GUID paths and --report-json stats.

Pure stdlib, no bare `assert` (Python -O -B safe). Run: python -O -B Tools/test_export_pruning.py
"""
from __future__ import annotations

import contextlib
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import export_standalone as ex  # noqa: E402
from asset_artifact_manifest import compute_import_hash  # noqa: E402


def require(condition: object, message: str) -> None:
    if not condition:
        raise RuntimeError(f"FAIL: {message}")


def write_json(path: Path, doc: object) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(doc, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def write_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def write_bytes(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def snapshot_tree(root: Path) -> dict[str, str]:
    snap: dict[str, str] = {}
    for item in sorted(root.rglob("*")):
        if item.is_file() and not item.is_symlink():
            snap[item.relative_to(root).as_posix()] = hashlib.sha256(item.read_bytes()).hexdigest()
    return snap


def run_main(argv: list[str]) -> tuple[int, str, str]:
    out = io.StringIO()
    err = io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        rc = ex.main(argv)
    return rc, out.getvalue(), err.getvalue()


def make_fake_build_dir(root: Path) -> Path:
    bin_dir = root / "bin"
    bin_dir.mkdir(parents=True, exist_ok=True)
    for name in (
        "CascadedPlayer.exe",
        "ThreadManager.dll",
        "WindowSystem.dll",
        "IOManager_FS.dll",
        "CAGeneralReourceSystem.dll",
        "CSharpHost.dll",
        "VulkanRenderBackend.dll",
        "D3D12RenderBackend.dll",
        "Scripting.Managed.dll",
        "Scripting.Managed.runtimeconfig.json",
    ):
        write_bytes(bin_dir / name, b"MZ" + b"\x00" * 62)
    present = bin_dir / "PresentationShaders"
    write_bytes(present / "VulkanShaderLibrary.shLib", b"PRES-VK")
    write_bytes(present / "D3D12ShaderLibrary.shLib", b"PRES-DX")
    manifests = bin_dir / "PresentationShaders.shader-manifests"
    write_bytes(manifests / "VulkanShaderLibrary.shLib.manifest", b"{}")
    write_bytes(manifests / "D3D12ShaderLibrary.shLib.manifest", b"{}")
    return root


GUID_MAIN = "51000000-0000-4000-8000-000000000001"
GUID_SUB = "51000000-0000-4000-8000-000000000002"
GUID_CYCLE_A = "51000000-0000-4000-8000-000000000003"
GUID_CYCLE_B = "51000000-0000-4000-8000-000000000004"
GUID_INCLUDE_EXTRA = "51000000-0000-4000-8000-000000000005"
GUID_DLG = "52000000-0000-4000-8000-000000000001"
GUID_CUE_EVENT = "53000000-0000-4000-8000-000000000001"
GUID_MESH = "54000000-0000-4000-8000-000000000001"
GUID_AUD = "54000000-0000-4000-8000-000000000002"
GUID_AUD2 = "54000000-0000-4000-8000-000000000003"
GUID_TEX = "54000000-0000-4000-8000-000000000004"
GUID_ORPHAN_SCENE = "55000000-0000-4000-8000-000000000001"
GUID_ORPHAN_CUE = "55000000-0000-4000-8000-000000000002"
GUID_ORPHAN_DLG = "55000000-0000-4000-8000-000000000003"

EXPECTED_KEPT = {
    "Scenes/Main.scene",
    "Scenes/Sub.scene",
    "Scenes/CycleA.scene",
    "Scenes/CycleB.scene",
    "Scenes/IncludeExtra.scene",
    "Dialogs/Intro.dlg",
    "Models/New.mesh",
    "Textures/DialogBg.tex",
    "Textures/PlainBg.tex",
    "Audio/Event.cue",
    "Audio/Moved/New.aud",
    "Audio/Moved/New2.aud",
    "Audio/Plain.aud",
    "Audio/ExtraClip.aud",
    "UI/Hud.rml",
    "UI/styles/Style.rcss",
    "UI/UnusedInUi.tex",
    "Images/Icon.tex",
    "Images/Panel.tex",
    "Fonts/Ui.ttf",
    "Unique/IncludeOnly.tex",
    "VulkanShaderLibrary.shLib",
    "D3D12ShaderLibrary.shLib",
}
EXPECTED_PRUNED = {
    "Unused/Orphan.scene",
    "Unused/Orphan.mesh",
    "Unused/Orphan.tex",
    "Unused/Orphan.aud",
    "Unused/Orphan.cue",
    "Unused/Orphan.dlg",
    "Unused/Orphan.rml",
    "Unused/Orphan.ttf",
    "Fonts/Orphan.ttf",
}


def manifest_entry(guid: str, product_path: str, source_path: str, importer_id: str) -> dict:
    source_sha = "a" * 64
    meta_sha = ""
    return {
        "assetGuid": guid,
        "productPath": product_path,
        "sourcePath": source_path,
        "importerId": importer_id,
        "importerVersion": 1,
        "platform": "any",
        "sourceSha256": source_sha,
        "metaSha256": meta_sha,
        "importHash": compute_import_hash(importer_id, 1, "any", source_sha, meta_sha),
        "productSha256": "c" * 64,
        "productSizeBytes": 16,
    }


def build_fixture(project: Path) -> None:
    """Create a check_assets-clean project covering every pruning dependency edge."""
    assets = project / "CAAssets"
    entries = [
        manifest_entry(GUID_MESH, "Models/New.mesh", "Models/Rig/Old.obj", "builtin.obj-to-mesh"),
        manifest_entry(GUID_AUD, "Audio/Moved/New.aud", "Audio/Old.wav", "audio.caau"),
        manifest_entry(GUID_AUD2, "Audio/Moved/New2.aud", "Audio/Old2.wav", "audio.caau"),
        manifest_entry(GUID_TEX, "Textures/DialogBg.tex", "Textures/DialogBg.png", "builtin.png-to-texture"),
    ]
    entries.sort(key=lambda e: e["productPath"].encode("utf-8"))
    write_json(project / "AssetArtifacts.json", {"schemaVersion": 1, "entries": entries})

    write_text(project / "CAResources" / "Models" / "Rig" / "Old.obj", "v 0 0 0\n")
    write_text(project / "CAResources" / "Audio" / "Old.wav", "RIFF-DUMMY")
    write_text(project / "CAResources" / "Audio" / "Old2.wav", "RIFF-DUMMY")
    write_text(project / "CAResources" / "Textures" / "DialogBg.png", "PNG-DUMMY")
    write_bytes(project / "Game" / "GameScripts.dll", b"MZ-DUMMY")

    write_json(
        project / "EditorProject.json",
        {
            "schemaVersion": 2,
            "name": "PruneDemo",
            "defaultScene": "Scenes/Main.scene",
            "gameAssembly": "Game/GameScripts.dll",
            "assetIdentityPolicies": [
                {"extension": ".dlg", "storage": "embeddedHeader", "targetRoot": "assets"},
            ],
            "publish": {
                "title": "Prune Demo Window",
                "defaultScene": "Scenes/Main.scene",
                "includedScenes": ["Scenes/IncludeExtra.scene"],
                "alwaysInclude": ["UI/", "Audio/ExtraClip.aud"],
                "backends": "all",
                "defaultBackend": "vulkan",
                "windowWidth": 1600,
                "windowHeight": 900,
                "fullscreen": True,
                "outputDir": "Export/PruneOut",
                "pruneAssets": True,
            },
        },
    )

    inline_tex_ref = json.dumps({"guid": GUID_TEX, "path": "Textures/Old.tex"}, separators=(",", ":"))
    write_json(
        assets / "Scenes" / "Main.scene",
        {
            "formatVersion": 5,
            "assetGuid": GUID_MAIN,
            "scene": {
                "name": "Main",
                "entities": [
                    {
                        "id": "10000000-0000-4000-8000-000000000001",
                        "name": "Hero",
                        "components": [
                            {
                                "type": "render.mesh",
                                "version": 1,
                                "data": {
                                    "shaderPath": "Shaders/BasicLit",
                                    "meshPath": "Models/Old.mesh",
                                    "meshGuid": GUID_MESH,
                                },
                            },
                            {
                                "type": "audio.source",
                                "version": 1,
                                "data": {"Cue": {"guid": GUID_CUE_EVENT, "path": "Audio/Event.cue"}},
                            },
                            {
                                "type": "custom.dialog",
                                "version": 1,
                                "data": {"Dialog": {"guid": GUID_DLG, "path": "Dialogs/Old.dlg"}},
                            },
                            {
                                "type": "scene.instance",
                                "version": 1,
                                "data": {"sourceScenePath": "Scenes/Sub.scene"},
                            },
                        ],
                    }
                ],
            },
        },
    )
    write_json(
        assets / "Scenes" / "Sub.scene",
        {
            "formatVersion": 5,
            "assetGuid": GUID_SUB,
            "scene": {
                "name": "Sub",
                "entities": [
                    {
                        "id": "10000000-0000-4000-8000-000000000002",
                        "name": "SubEntity",
                        "components": [
                            {"type": "render.sprite", "version": 1, "data": {"Ref": inline_tex_ref}},
                            {"type": "scene.instance", "version": 1, "data": {"sourceScenePath": "Scenes/CycleA.scene"}},
                        ],
                    }
                ],
            },
        },
    )
    write_json(
        assets / "Scenes" / "CycleA.scene",
        {
            "formatVersion": 5,
            "assetGuid": GUID_CYCLE_A,
            "scene": {
                "name": "CycleA",
                "entities": [
                    {"id": "10000000-0000-4000-8000-000000000003", "name": "A",
                     "components": [{"type": "scene.instance", "version": 1,
                                     "data": {"sourceScenePath": "Scenes/CycleB.scene"}}]},
                ],
            },
        },
    )
    write_json(
        assets / "Scenes" / "CycleB.scene",
        {
            "formatVersion": 5,
            "assetGuid": GUID_CYCLE_B,
            "scene": {
                "name": "CycleB",
                "entities": [
                    {"id": "10000000-0000-4000-8000-000000000004", "name": "B",
                     "components": [{"type": "scene.instance", "version": 1,
                                     "data": {"sourceScenePath": "Scenes/CycleA.scene"}}]},
                ],
            },
        },
    )
    write_json(
        assets / "Scenes" / "IncludeExtra.scene",
        {
            "formatVersion": 5,
            "assetGuid": GUID_INCLUDE_EXTRA,
            "scene": {
                "name": "IncludeExtra",
                "entities": [
                    {"id": "10000000-0000-4000-8000-000000000005", "name": "Extra",
                     "components": [{"type": "custom.tex", "version": 1,
                                     "data": {"TexturePath": "Unique/IncludeOnly.tex"}}]},
                ],
            },
        },
    )

    write_json(
        assets / "Dialogs" / "Intro.dlg",
        {
            "assetGuid": GUID_DLG,
            "type": "dialog.test",
            "version": 1,
            "data": {
                "Portrait": {"guid": GUID_TEX, "path": "Textures/Old.tex"},
                "BackgroundPath": "Textures/PlainBg.tex",
            },
        },
    )
    write_bytes(assets / "Textures" / "DialogBg.tex", b"CATX-DIALOG")
    write_bytes(assets / "Textures" / "PlainBg.tex", b"CATX-PLAIN")
    write_bytes(assets / "Models" / "New.mesh", b"CATM-NEW")
    write_json(
        assets / "Audio" / "Event.cue",
        {
            "assetGuid": GUID_CUE_EVENT,
            "type": "audio.sound-cue",
            "version": 1,
            "data": {
                "Clips": [
                    {"guid": GUID_AUD, "path": "Audio/Old/Stale.aud"},
                    json.dumps({"guid": GUID_AUD2, "path": "Audio/Old2/Stale2.aud"}, separators=(",", ":")),
                    "Audio/Plain.aud",
                ]
            },
        },
    )
    write_bytes(assets / "Audio" / "Moved" / "New.aud", b"CATA-NEW")
    write_bytes(assets / "Audio" / "Moved" / "New2.aud", b"CATA-NEW2")
    write_bytes(assets / "Audio" / "Plain.aud", b"CATA-PLAIN")
    write_bytes(assets / "Audio" / "ExtraClip.aud", b"CATA-EXTRA")

    write_text(
        assets / "UI" / "Hud.rml",
        '<rml><head><link type="text/rcss" href="styles/Style.rcss" /></head>'
        '<body><img src="Images/Icon.tex" /><img src="https://example.com/x.png" />'
        '<img src="data:image/png;base64,AAAA" /><img src="#anchor" /></body></rml>\n',
    )
    write_text(
        assets / "UI" / "styles" / "Style.rcss",
        '@font-face { font-family: "Ui"; src: url("../../Fonts/Ui.ttf"); }\n'
        '.panel { decorator: image(url("Images/Panel.tex")); }\n'
        ".bg { background: url(https://cdn.example.com/bg.png); }\n",
    )
    write_bytes(assets / "UI" / "UnusedInUi.tex", b"CATX-UI")
    write_bytes(assets / "Images" / "Icon.tex", b"CATX-ICON")
    write_bytes(assets / "Images" / "Panel.tex", b"CATX-PANEL")
    write_bytes(assets / "Fonts" / "Ui.ttf", b"TTF-UI")
    write_bytes(assets / "Fonts" / "Orphan.ttf", b"TTF-ORPHAN")
    write_bytes(assets / "Unique" / "IncludeOnly.tex", b"CATX-INCLUDE")
    write_bytes(assets / "VulkanShaderLibrary.shLib", b"SHLIB-VK")
    write_bytes(assets / "D3D12ShaderLibrary.shLib", b"SHLIB-DX")
    write_bytes(project / "CAAssets.shader-manifests" / "VulkanShaderLibrary.shLib.manifest", b"{}")
    write_bytes(project / "CAAssets.shader-manifests" / "D3D12ShaderLibrary.shLib.manifest", b"{}")

    # Unreachable distractor/orphan assets that must be pruned.
    write_json(
        assets / "Unused" / "Orphan.scene",
        {"formatVersion": 5, "assetGuid": GUID_ORPHAN_SCENE, "scene": {"name": "Orphan", "entities": []}},
    )
    write_bytes(assets / "Unused" / "Orphan.mesh", b"CATM-ORPHAN")
    write_bytes(assets / "Unused" / "Orphan.tex", b"CATX-ORPHAN")
    write_bytes(assets / "Unused" / "Orphan.aud", b"CATA-ORPHAN")
    write_json(
        assets / "Unused" / "Orphan.cue",
        {
            "assetGuid": GUID_ORPHAN_CUE,
            "type": "audio.sound-cue",
            "version": 1,
            "data": {"Clips": ["Audio/ExtraClip.aud"]},
        },
    )
    write_json(
        assets / "Unused" / "Orphan.dlg",
        {"assetGuid": GUID_ORPHAN_DLG, "type": "dialog.test", "version": 1, "data": {}},
    )
    write_text(assets / "Unused" / "Orphan.rml", '<rml><img src="Images/Icon.tex" /></rml>\n')
    write_bytes(assets / "Unused" / "Orphan.ttf", b"TTF-UNUSED")


def test_closure_unit(work: Path) -> None:
    project = work / "UnitProj"
    build_fixture(project)
    assets = project / "CAAssets"
    reachable, seeds, errors = ex.compute_reachable_assets(
        project,
        assets,
        "Scenes/Main.scene",
        ["Scenes/IncludeExtra.scene"],
        ["UI/", "Audio/ExtraClip.aud"],
        ["vulkan", "d3d12"],
    )
    require(errors == [], f"closure reported unexpected errors: {errors}")
    require(reachable == EXPECTED_KEPT,
            f"reachable set mismatch: extra={sorted(reachable - EXPECTED_KEPT)} missing={sorted(EXPECTED_KEPT - reachable)}")
    for token in ("Scenes/Main.scene", "Scenes/IncludeExtra.scene", "UI/", "Audio/ExtraClip.aud",
                  "VulkanShaderLibrary.shLib", "D3D12ShaderLibrary.shLib"):
        require(token in seeds, f"seeds missing '{token}': {seeds}")
    require("Unused/Orphan.scene" not in reachable and "Fonts/Orphan.ttf" not in reachable,
            "orphan assets leaked into closure")

    # Cycles terminate: closure with a cycle-only root must still complete deterministically.
    cycle_reachable, _seeds, cycle_errors = ex.compute_reachable_assets(
        project, assets, "Scenes/CycleA.scene", [], ["VulkanShaderLibrary.shLib"], ["vulkan"]
    )
    require(cycle_errors == [], f"cycle closure errors: {cycle_errors}")
    require({"Scenes/CycleA.scene", "Scenes/CycleB.scene"} <= cycle_reachable,
            f"cycle scenes missing: {cycle_reachable}")

    # Missing explicit seeds fail closed.
    for args in (
        ("", [], [], "defaultScene"),
        ("Scenes/Missing.scene", [], [], "Missing.scene"),
        ("Scenes/Main.scene", ["Scenes/Missing2.scene"], [], "Missing2.scene"),
        ("Scenes/Main.scene", [], ["MissingDir/"], "MissingDir/"),
        ("Scenes/Main.scene", [], ["../escape/"], "../escape/"),
    ):
        _r, _s, errs = ex.compute_reachable_assets(project, assets, args[0], args[1], args[2], ["vulkan"])
        require(errs and any(args[3] in e for e in errs),
                f"missing seed {args!r} must fail closed, got {errs}")

    # Adversarial markup cases: CSS comment with ../ ref & in-root missing ../ ref must NOT trigger escape;
    # bare CSS @import "Theme.rcss" MUST trace Theme.rcss and its transitive textures.
    markup_proj = work / "MarkupAdvProj"
    build_fixture(markup_proj)
    m_assets = markup_proj / "CAAssets"
    write_text(
        m_assets / "UI" / "styles" / "Style.rcss",
        '/* legacy: background: url("../removed.tex"); */\n'
        '@import "Theme.rcss";\n'
        '@font-face { font-family: "Ui"; src: url("../../Fonts/Ui.ttf"); }\n'
        '.ghost { background: url("../not-existing.tex"); }\n'
        '.panel { decorator: image(url("Images/Panel.tex?v=2#top")); }\n',
    )
    write_text(
        m_assets / "UI" / "styles" / "Theme.rcss",
        '.accent { background: url("../../Images/ThemeAccent.tex"); }\n',
    )
    write_bytes(m_assets / "Images" / "ThemeAccent.tex", b"CATX-ACCENT")
    m_reach, _m_seeds, m_errs = ex.compute_reachable_assets(
        markup_proj, m_assets, "Scenes/Main.scene", [], ["UI/"], ["vulkan"]
    )
    require(m_errs == [], f"in-root ../ comment/missing ref must not trigger escape: {m_errs}")
    require("UI/styles/Theme.rcss" in m_reach and "Images/ThemeAccent.tex" in m_reach,
            f"CSS @import transitive assets missing from closure: {sorted(m_reach)}")
    # True escape beyond CAAssets/ root must still fail closed.
    write_text(
        m_assets / "UI" / "styles" / "Theme.rcss",
        '.bad { background: url("../../../secret.tex"); }\n',
    )
    _mr2, _ms2, m_errs2 = ex.compute_reachable_assets(
        markup_proj, m_assets, "Scenes/Main.scene", [], ["UI/"], ["vulkan"]
    )
    require(any("E_MARKUP_REF_ESCAPE" in e for e in m_errs2),
            f"true ../ escape beyond CAAssets must fail with E_MARKUP_REF_ESCAPE, got {m_errs2}")


def test_publish_priority_report_and_export(work: Path) -> None:
    project = work / "ExportProj"
    build_fixture(project)
    before = snapshot_tree(project)
    build_dir = make_fake_build_dir(work / "Build")
    report_path = work / "Reports" / "prune-report.json"
    out_dir = work / "OutPrune"

    rc, stdout, stderr = run_main([
        "--project", str(project),
        "--output", str(out_dir),
        "--build-dir", str(build_dir),
        "--report-json", str(report_path),
    ])
    require(rc == 0, f"default publish export failed rc={rc}:\n{stdout}\n{stderr}")
    require(ex.audit_export_directory(out_dir) == [], f"export contamination: {ex.audit_export_directory(out_dir)}")
    require(not (out_dir / "CAResources").exists(), "CAResources leaked into export")
    require(not list(out_dir.rglob("AssetArtifacts.json")), "AssetArtifacts.json leaked into export")

    # Streamed progress protocol: exactly 8 deterministic stages.
    progress_lines = [line for line in stdout.splitlines() if line.startswith("EXPORT_PROGRESS ")]
    require(len(progress_lines) == ex.PROGRESS_TOTAL,
            f"expected {ex.PROGRESS_TOTAL} progress lines, got {len(progress_lines)}: {progress_lines}")
    for index, line in enumerate(progress_lines, start=1):
        m = re.match(r"^EXPORT_PROGRESS (\d+)/(\d+) (.+)$", line)
        require(m is not None, f"malformed progress line: {line}")
        require(int(m.group(1)) == index and int(m.group(2)) == ex.PROGRESS_TOTAL,
                f"progress step order mismatch: {line}")
    require(any(line.startswith("EXPORT_REPORT:") for line in stdout.splitlines()), "EXPORT_REPORT line missing")
    require(any(line.startswith("EXPORT OK:") for line in stdout.splitlines()), "EXPORT OK line missing")

    exported_assets = out_dir / "CAAssets"
    for rel in EXPECTED_KEPT:
        require((exported_assets / rel).is_file(), f"expected kept asset missing in export: {rel}")
    for rel in EXPECTED_PRUNED:
        require(not (exported_assets / rel).exists(), f"orphan asset leaked into export: {rel}")
    actual_asset_files = {
        p.relative_to(exported_assets).as_posix()
        for p in exported_assets.rglob("*")
        if p.is_file()
    }
    require(actual_asset_files == EXPECTED_KEPT,
            f"exported CAAssets mismatch: extra={sorted(actual_asset_files - EXPECTED_KEPT)} "
            f"missing={sorted(EXPECTED_KEPT - actual_asset_files)}")

    manifest = json.loads((out_dir / "PlayerManifest.json").read_text(encoding="utf-8"))
    require(manifest["projectName"] == "PruneDemo", f"projectName mismatch: {manifest}")
    require(manifest["windowTitle"] == "Prune Demo Window", f"windowTitle mismatch: {manifest}")
    require(manifest["fullscreen"] is True, f"fullscreen mismatch: {manifest}")
    require(manifest["windowWidth"] == 1600 and manifest["windowHeight"] == 900, f"window size mismatch: {manifest}")
    require(manifest["defaultBackend"] == "vulkan" and manifest["defaultScene"] == "Scenes/Main.scene",
            f"manifest scene/backend mismatch: {manifest}")
    require(manifest["assetRoot"] == "CAAssets", f"assetRoot mismatch: {manifest}")

    # Frozen exported GUID paths (source stays untouched; export copy rewritten).
    main_scene = json.loads((exported_assets / "Scenes" / "Main.scene").read_text(encoding="utf-8"))
    comps = {c["type"]: c["data"] for c in main_scene["scene"]["entities"][0]["components"]}
    require(comps["render.mesh"]["meshPath"] == "Models/New.mesh",
            f"moved mesh path not frozen: {comps['render.mesh']}")
    require(comps["custom.dialog"]["Dialog"]["path"] == "Dialogs/Intro.dlg",
            f"moved .dlg path not frozen: {comps['custom.dialog']}")
    require(comps["audio.source"]["Cue"]["path"] == "Audio/Event.cue",
            f"cue path not frozen: {comps['audio.source']}")
    event_cue = json.loads((exported_assets / "Audio" / "Event.cue").read_text(encoding="utf-8"))
    clips = event_cue["data"]["Clips"]
    require(clips[0]["path"] == "Audio/Moved/New.aud", f"dual-write moved .aud not frozen: {clips[0]}")
    inline_clip = json.loads(clips[1])
    require(inline_clip["path"] == "Audio/Moved/New2.aud", f"inline moved .aud not frozen: {clips[1]}")
    require(clips[2] == "Audio/Plain.aud", f"plain clip string must remain untouched: {clips[2]}")
    intro_dlg = json.loads((exported_assets / "Dialogs" / "Intro.dlg").read_text(encoding="utf-8"))
    require(intro_dlg["data"]["Portrait"]["path"] == "Textures/DialogBg.tex",
            f"custom .dlg moved texture not frozen: {intro_dlg}")

    report = json.loads(report_path.read_text(encoding="utf-8"))
    require(report["pruned"] is True, f"report pruned flag wrong: {report}")
    require(report["totalSourceAssets"] == report["keptCount"] + report["prunedCount"],
            f"report totals inconsistent: {report}")
    require(set(report["keptAssets"]) == EXPECTED_KEPT,
            f"report keptAssets mismatch: {sorted(set(report['keptAssets']) ^ EXPECTED_KEPT)}")
    require(set(report["prunedAssets"]) == EXPECTED_PRUNED,
            f"report prunedAssets mismatch: {sorted(set(report['prunedAssets']) ^ EXPECTED_PRUNED)}")
    require(report["keptCount"] == len(EXPECTED_KEPT) and report["prunedCount"] == len(EXPECTED_PRUNED),
            f"report counts mismatch: {report}")
    require(report["keptBytes"] > 0 and report["savedBytes"] > 0, f"report byte stats invalid: {report}")
    for token in ("Scenes/Main.scene", "Scenes/IncludeExtra.scene", "UI/", "Audio/ExtraClip.aud",
                  "VulkanShaderLibrary.shLib", "D3D12ShaderLibrary.shLib"):
        require(token in report["seeds"], f"report seeds missing '{token}': {report['seeds']}")

    require(snapshot_tree(project) == before, "source project was modified during pruning export")

    # CLI --no-prune-assets / --title / --width / --height override publish section.
    out_full = work / "OutFull"
    report_full = work / "Reports" / "full-report.json"
    rc2, stdout2, stderr2 = run_main([
        "--project", str(project),
        "--output", str(out_full),
        "--build-dir", str(build_dir),
        "--no-prune-assets",
        "--title", "CLI Title",
        "--width", "800",
        "--height", "600",
        "--report-json", str(report_full),
    ])
    require(rc2 == 0, f"--no-prune-assets export failed rc={rc2}:\n{stdout2}\n{stderr2}")
    manifest2 = json.loads((out_full / "PlayerManifest.json").read_text(encoding="utf-8"))
    require(manifest2["windowTitle"] == "CLI Title", f"--title override failed: {manifest2}")
    require(manifest2["windowWidth"] == 800 and manifest2["windowHeight"] == 600, f"--width/--height override failed: {manifest2}")
    require(manifest2["fullscreen"] is True, "publish.fullscreen should remain true without override")
    for rel in EXPECTED_PRUNED:
        require((out_full / "CAAssets" / rel).is_file(), f"--no-prune-assets should keep {rel}")
    report2 = json.loads(report_full.read_text(encoding="utf-8"))
    require(report2["pruned"] is False and report2["prunedCount"] == 0,
            f"--no-prune-assets report should not prune: {report2}")
    require(set(report2["keptAssets"]) == EXPECTED_KEPT | EXPECTED_PRUNED, "full export keptAssets mismatch")

    # CLI --backend vulkan + --scene override narrows closure and backend libraries.
    out_vk = work / "OutVulkan"
    report_vk = work / "Reports" / "vk-report.json"
    rc3, stdout3, stderr3 = run_main([
        "--project", str(project),
        "--output", str(out_vk),
        "--build-dir", str(build_dir),
        "--backend", "vulkan",
        "--scene", "Scenes/CycleA.scene",
        "--report-json", str(report_vk),
    ])
    require(rc3 == 0, f"--backend vulkan export failed rc={rc3}:\n{stdout3}\n{stderr3}")
    manifest3 = json.loads((out_vk / "PlayerManifest.json").read_text(encoding="utf-8"))
    require(manifest3["defaultScene"] == "Scenes/CycleA.scene", f"--scene override failed: {manifest3}")
    require(manifest3["defaultBackend"] == "vulkan", f"single backend manifest mismatch: {manifest3}")
    require((out_vk / "CAAssets" / "VulkanShaderLibrary.shLib").is_file(), "vulkan shader lib missing")
    require(not (out_vk / "CAAssets" / "D3D12ShaderLibrary.shLib").exists(), "d3d12 shader lib leaked into vulkan export")
    require(not (out_vk / "CAAssets" / "Scenes" / "Main.scene").exists(), "non-seed Main.scene leaked into narrowed closure")
    require((out_vk / "CAAssets" / "Scenes" / "CycleB.scene").is_file(), "cycle dependency missing")
    require((out_vk / "CAAssets" / "Unique" / "IncludeOnly.tex").is_file(), "includedScenes dependency missing")
    require((out_vk / "CAAssets" / "UI" / "Hud.rml").is_file(), "alwaysInclude UI/ missing")
    report3 = json.loads(report_vk.read_text(encoding="utf-8"))
    require("D3D12ShaderLibrary.shLib" in report3["prunedAssets"], f"unselected shader lib not reported as pruned: {report3}")
    require("Scenes/Main.scene" in report3["prunedAssets"], f"non-seed scene not reported as pruned: {report3}")
    require(snapshot_tree(project) == before, "source project was modified by override exports")


def test_missing_seeds_and_dangling_cue(work: Path) -> None:
    project = work / "SeedProj"
    build_fixture(project)
    build_dir = make_fake_build_dir(work / "Build2")
    before = snapshot_tree(project)

    missing_out = work / "MissingOut"
    rc, stdout, stderr = run_main([
        "--project", str(project),
        "--output", str(missing_out),
        "--build-dir", str(build_dir),
        "--include-scene", "Scenes/Nope.scene",
        "--prune-assets",
    ])
    require(rc != 0 and "Nope.scene" in (stderr + stdout), f"missing included scene must fail: rc={rc} {stderr}")
    require(not missing_out.exists(), "missing seed must not create partial export dir")

    rc2, stdout2, stderr2 = run_main([
        "--project", str(project),
        "--output", str(missing_out),
        "--build-dir", str(build_dir),
        "--always-include", "MissingDir/",
        "--prune-assets",
    ])
    require(rc2 != 0 and "MissingDir/" in (stderr2 + stdout2), f"missing alwaysInclude must fail: rc={rc2} {stderr2}")
    require(not missing_out.exists(), "missing alwaysInclude must not create partial export dir")

    rc3, stdout3, stderr3 = run_main([
        "--project", str(project),
        "--output", str(missing_out),
        "--build-dir", str(build_dir),
        "--scene", "Scenes/Ghost.scene",
        "--prune-assets",
    ])
    require(rc3 != 0 and "Ghost.scene" in (stderr3 + stdout3), f"missing CLI scene seed must fail: rc={rc3} {stderr3}")
    require(not missing_out.exists(), "missing CLI scene must not create partial export dir")
    require(snapshot_tree(project) == before, "failed seed export modified source project")

    # Dangling .cue in an unreachable location: prune mode ignores it, non-prune mode fails preflight.
    dangling_project = work / "DanglingProj"
    shutil.copytree(project, dangling_project)
    write_json(
        dangling_project / "CAAssets" / "Unused" / "Dangling.cue",
        {
            "assetGuid": "56000000-0000-4000-8000-000000000001",
            "type": "audio.sound-cue",
            "version": 1,
            "data": {"Clips": ["Audio/DoesNotExist.aud"]},
        },
    )
    dangling_before = snapshot_tree(dangling_project)
    prune_out = work / "DanglingPrunedOut"
    rc4, stdout4, stderr4 = run_main([
        "--project", str(dangling_project),
        "--output", str(prune_out),
        "--build-dir", str(build_dir),
        "--prune-assets",
    ])
    require(rc4 == 0, f"unreachable dangling cue must not fail prune export rc={rc4}:\n{stdout4}\n{stderr4}")
    require(not (prune_out / "CAAssets" / "Unused" / "Dangling.cue").exists(), "dangling cue should be pruned")
    require(snapshot_tree(dangling_project) == dangling_before, "prune export modified dangling project")

    full_out = work / "DanglingFullOut"
    rc5, stdout5, stderr5 = run_main([
        "--project", str(dangling_project),
        "--output", str(full_out),
        "--build-dir", str(build_dir),
        "--no-prune-assets",
    ])
    require(rc5 != 0 and "DoesNotExist.aud" in (stderr5 + stdout5),
            f"non-prune export must reject unreachable dangling cue: rc={rc5} {stderr5}")
    require(not full_out.exists(), "cue preflight failure must not create export dir")


def make_junction(link_path: Path, target: Path) -> bool:
    if link_path.exists():
        return True
    proc = subprocess.run(
        ["cmd", "/c", "mklink", "/J", str(link_path), str(target)],
        capture_output=True,
        text=True,
    )
    return proc.returncode == 0 and link_path.exists()


def remove_junction(link_path: Path) -> None:
    if link_path.exists():
        subprocess.run(["cmd", "/c", "rmdir", str(link_path)], capture_output=True, text=True)


def test_output_guards(work: Path) -> None:
    project = work / "GuardProj"
    build_fixture(project)
    build_dir = make_fake_build_dir(work / "Build3")
    scripting_dir = project / "Scripting" / "Game"
    write_text(scripting_dir / "keep.txt", "script source\n")
    before = snapshot_tree(project)

    # 1) Ordinary non-empty non-export directory must be refused and left untouched.
    user_dir = work / "UserDir"
    write_text(user_dir / "keep.txt", "important user data\n")
    rc, stdout, stderr = run_main([
        "--project", str(project), "--output", str(user_dir), "--build-dir", str(build_dir), "--prune-assets",
    ])
    require(rc != 0 and ("not an existing CascadedEngine export" in stderr or "E_EXPORT_OUTPUT_NOT_EXPORT" in stderr),
            f"non-export non-empty dir must be refused: rc={rc} {stderr}")
    require((user_dir / "keep.txt").read_text(encoding="utf-8") == "important user data\n", "user dir file was deleted")
    require(sorted(p.name for p in user_dir.iterdir()) == ["keep.txt"], f"user dir modified: {list(user_dir.iterdir())}")

    # 2) Protected project directories must be rejected before any deletion.
    rc2, stdout2, stderr2 = run_main([
        "--project", str(project), "--output", str(scripting_dir), "--build-dir", str(build_dir), "--prune-assets",
    ])
    require(rc2 != 0 and ("Scripting/" in stderr2 or "E_EXPORT_OUTPUT_PROTECTED" in stderr2),
            f"Scripting/ output must be refused: rc={rc2} {stderr2}")
    require((scripting_dir / "keep.txt").is_file(), "Scripting/Game content was deleted")

    rc3, stdout3, stderr3 = run_main([
        "--project", str(project), "--output", str(project / "CAAssets" / "out"),
        "--build-dir", str(build_dir), "--prune-assets",
    ])
    require(rc3 != 0 and ("CAAssets/" in stderr3 or "E_EXPORT_OUTPUT_PROTECTED" in stderr3),
            f"CAAssets/ output must be refused: rc={rc3} {stderr3}")

    rc4, stdout4, stderr4 = run_main([
        "--project", str(project), "--output", str(project), "--build-dir", str(build_dir), "--prune-assets",
    ])
    require(rc4 != 0 and ("project root or an ancestor" in stderr4 or "E_EXPORT_OUTPUT_PROTECTED" in stderr4),
            f"project root output must be refused: rc={rc4} {stderr4}")
    # Snapshot must be identical to before the guard tests (no source file touched).
    after_guard = snapshot_tree(project)
    require(after_guard == before, "guard exports modified source project files")
    require((scripting_dir / "keep.txt").read_text(encoding="utf-8") == "script source\n",
            "Scripting/Game/keep.txt content changed")

    # 3) Junction output path must be refused without touching the junction target.
    if os.name == "nt":
        target_dir = work / "JunctionTarget"
        write_text(target_dir / "keep.txt", "junction target data\n")
        junction = project / "JunctionOut"
        created = make_junction(junction, target_dir)
        try:
            require(created, "failed to create junction for export guard test")
            rc5, stdout5, stderr5 = run_main([
                "--project", str(project), "--output", str(junction), "--build-dir", str(build_dir), "--prune-assets",
            ])
            require(rc5 != 0 and ("reparse" in stderr5.lower() or "symlink" in stderr5.lower()),
                    f"junction output must be refused: rc={rc5} {stderr5}")
            require((target_dir / "keep.txt").read_text(encoding="utf-8") == "junction target data\n",
                    "junction target was modified")
            require(not (target_dir / "PlayerManifest.json").exists(), "junction target received export output")
        finally:
            remove_junction(junction)

    # 4) Existing export marker directory is cleanable and rebuilt.
    existing = work / "ExistingExport"
    write_text(existing / "PlayerManifest.json", "{\"stale\": true}\n")
    write_bytes(existing / "CascadedPlayer.exe", b"MZ-STALE")
    write_text(existing / "stale.txt", "old export file\n")
    rc6, stdout6, stderr6 = run_main([
        "--project", str(project), "--output", str(existing), "--build-dir", str(build_dir), "--prune-assets",
    ])
    require(rc6 == 0, f"existing export marker dir should be cleanable rc={rc6}:\n{stdout6}\n{stderr6}")
    require(not (existing / "stale.txt").exists(), "stale export file was not cleaned")
    require((existing / "CascadedPlayer.exe").is_file(), "rebuilt export missing CascadedPlayer.exe")
    require((existing / "PlayerManifest.json").is_file(), "rebuilt export missing PlayerManifest.json")

    # 5) --report-json inside the export directory must be rejected up front.
    report_in_export = work / "ReportInExport"
    rc7, stdout7, stderr7 = run_main([
        "--project", str(project), "--output", str(report_in_export),
        "--build-dir", str(build_dir), "--prune-assets",
        "--report-json", str(report_in_export / "report.json"),
    ])
    require(rc7 != 0 and "report-json" in stderr7, f"report inside export dir must be rejected: rc={rc7} {stderr7}")
    require(not report_in_export.exists(), "rejected report path must not create export directory")

    # 6) Direct publish section validation errors (Python side parity with C#).
    manifest = json.loads((project / "EditorProject.json").read_text(encoding="utf-8"))
    assets = project / "CAAssets"
    cases = [
        ({"backends": "vulkan", "defaultBackend": "d3d12"}, "defaultBackend"),
        ({"defaultBackend": "metal"}, "defaultBackend"),
        ({"backends": "metal"}, "backends"),
        ({"windowWidth": 100}, "windowWidth"),
        ({"windowHeight": 99999}, "windowHeight"),
        ({"fullscreen": "yes"}, "fullscreen"),
        ({"pruneAssets": 1}, "pruneAssets"),
        ({"defaultScene": ""}, "defaultScene"),
        ({"outputDir": "Scripting/Game"}, "Scripting"),
        ({"outputDir": "CAAssets/out"}, "CAAssets"),
        ({"outputDir": "../escape"}, "outputDir"),
        ({"outputDir": "/abs/out"}, "outputDir"),
        ({"alwaysInclude": ["../secret"]}, "alwaysInclude"),
        ({"includedScenes": ["Scenes/Missing.scene"]}, "includedScenes"),
        ({"title": "Line1\nLine2"}, "control"),
    ]
    for patch, expected in cases:
        doc = json.loads(json.dumps(manifest))
        doc["publish"].update(patch)
        _settings, errs = ex.load_publish_settings(project, doc, assets, None)
        require(errs and any(expected in e for e in errs),
                f"publish validation for {patch!r} should mention '{expected}', got {errs}")

    # 7) CLI compatibility: --backend d3d12 without --default-backend must derive defaultBackend='d3d12'
    #    (both with no 'publish' section and when 'publish' defaults to vulkan/all), and --no-fullscreen overrides publish.fullscreen=true.
    d3d_out = work / "D3D12CompatOut"
    rc8, stdout8, stderr8 = run_main([
        "--project", str(project), "--output", str(d3d_out), "--build-dir", str(build_dir),
        "--backend", "d3d12", "--no-fullscreen",
    ])
    require(rc8 == 0, f"--backend d3d12 without --default-backend failed rc={rc8}:\n{stdout8}\n{stderr8}")
    d3d_mf = json.loads((d3d_out / "PlayerManifest.json").read_text(encoding="utf-8"))
    require(d3d_mf.get("defaultBackend") == "d3d12", f"d3d12 manifest backend mismatch: {d3d_mf}")
    require((d3d_out / "D3D12RenderBackend.DLL").is_file() and not (d3d_out / "VulkanRenderBackendNew.DLL").is_file(),
            "d3d12 single-backend export DLL set mismatch")
    require(d3d_mf.get("fullscreen") is False, f"--no-fullscreen must override publish.fullscreen=true: {d3d_mf}")

    no_pub_proj = work / "NoPublishD3D12"
    build_fixture(no_pub_proj)
    no_pub_mf = json.loads((no_pub_proj / "EditorProject.json").read_text(encoding="utf-8"))
    no_pub_mf.pop("publish", None)
    write_json(no_pub_proj / "EditorProject.json", no_pub_mf)
    no_pub_out = work / "NoPubD3D12Out"
    rc9, stdout9, stderr9 = run_main([
        "--project", str(no_pub_proj), "--output", str(no_pub_out), "--build-dir", str(build_dir),
        "--backend", "d3d12",
    ])
    require(rc9 == 0, f"no-publish --backend d3d12 failed rc={rc9}:\n{stdout9}\n{stderr9}")
    no_pub_out_mf = json.loads((no_pub_out / "PlayerManifest.json").read_text(encoding="utf-8"))
    require(no_pub_out_mf.get("defaultBackend") == "d3d12", f"no-publish d3d12 defaultBackend mismatch: {no_pub_out_mf}")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="cascaded-export-pruning-") as tmp:
        work = Path(tmp)
        print("test_export_pruning:")
        test_closure_unit(work)
        print("  [ok] closure unit (cycles, moved GUID mesh/aud, custom .dlg -> .tex, cue/aud, rml/rcss/fonts, alwaysInclude, fail-closed seeds)")
        test_publish_priority_report_and_export(work)
        print("  [ok] publish priority export (progress protocol, orphan pruning, report stats, frozen refs, zero source mutation, CLI overrides)")
        test_missing_seeds_and_dangling_cue(work)
        print("  [ok] missing seeds fail-closed without partial output; unreachable dangling cue ignored under prune, rejected without prune")
        test_output_guards(work)
        print("  [ok] output guards (non-export non-empty, Scripting/CAAssets/root, junction, export marker reuse, report-json location, publish validation)")
    print("PASS: test_export_pruning (PKG-02 reference-closure pruning, publish settings priority, safe output guards, report stats)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
