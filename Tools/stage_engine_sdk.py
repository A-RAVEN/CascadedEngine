#!/usr/bin/env python3
"""Assemble a self-contained, relocatable, read-only CascadedEngine SDK (PROJ-01).

Layout produced under <output>:
  sdk-manifest.json
  bin/                  (CascadedEditor.exe, CascadedPlayer.exe, ShaderLibraryCompiler.exe,
                         engine DLLs, Scripting.Managed.*, cef/, editor-web/, EditorConfigs/,
                         EditorShaders/ + .shader-manifests/, PresentationShaders/ + .shader-manifests/)
  tools/                (cascaded_project.py, export_standalone.py, build_project_shaders.py,
                         check_assets.py, asset_artifact_manifest.py, artifact_cache_server.py,
                         generate_shader_parameters.py, CodeGen/*.py)
    sdk/
      docs/             (SDK-Quickstart.md, project-rendering.md, RuntimeUI.md)
      msbuild/          (Cascaded.Game.props, Cascaded.Game.targets)
      managed/          (Scripting.Managed.dll, Cascaded.AssetGenerator.dll)
      packages/
        Math3D/         (Cascaded.Math3D.dll)
        Jolt/           (Cascaded.Jolt.dll, CascadedJoltNative.dll)
        Audio/          (Cascaded.Audio.dll, CascadedAudioNative.dll)
        RuntimeUI/      (Cascaded.RuntimeUI.dll, CascadedRuntimeUiNative.dll, resources/Shaders/RuntimeUi.slang)
  templates/
    empty/
    2d/
    3d/
"""
from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
ENGINE_VERSION = "0.1.0"
SUPPORTED_PACKAGES = ("Math3D", "Jolt", "Audio", "RuntimeUI", "Animation", "Rendering")

SKIP_BIN_PREFIXES = (
    "gamescripts.",
    "gpubackendtester",
    "coretests",
)
SKIP_BIN_EXTS = {".pdb", ".ilk", ".exp", ".lib", ".iobj", ".ipdb"}
SKIP_BIN_DIRS = {"test_output", "tmp", "logs"}


def run_cmd(cmd: list[str], cwd: Path) -> None:
    print("+", " ".join(str(c) for c in cmd), flush=True)
    res = subprocess.run(cmd, cwd=cwd)
    if res.returncode != 0:
        raise SystemExit(f"ERROR: Command failed (rc={res.returncode}): {' '.join(str(c) for c in cmd)}")


def find_dep_dir(candidates: list[Path], sentinel: str) -> Path | None:
    for path in candidates:
        if (path / sentinel).is_file():
            return path
    return None


def ensure_native_package(
    pkg_name: str,
    dll_name: str,
    out_subdir: str,
    cmake_extra: list[str],
    rebuild: bool,
) -> Path:
    build_dir = REPO_ROOT / "out" / out_subdir
    candidates = [build_dir / "Release" / dll_name, build_dir / dll_name]
    if not rebuild:
        for cand in candidates:
            if cand.is_file():
                return cand

    src_dir = REPO_ROOT / "Packages" / pkg_name
    cfg = ["cmake", "-S", str(src_dir), "-B", str(build_dir), *cmake_extra]
    run_cmd(cfg, REPO_ROOT)
    run_cmd(["cmake", "--build", str(build_dir), "--config", "Release"], REPO_ROOT)
    for cand in candidates:
        if cand.is_file():
            return cand
    raise SystemExit(f"ERROR: Expected {dll_name} under {build_dir} after CMake build")


def ensure_all_native_packages(rebuild: bool) -> dict[str, Path]:
    jolt_src = find_dep_dir(
        [
            REPO_ROOT / "out" / "jolt" / "_deps" / "joltphysics-src",
            REPO_ROOT / "out" / "build" / "x64-relWithDebugInfo" / "_deps" / "joltphysics-src",
            REPO_ROOT / "out" / "build" / "x64-debug" / "_deps" / "joltphysics-src",
        ],
        "Build/CMakeLists.txt",
    )
    jolt_extra = ["-DCA_JOLT_TESTS=OFF"]
    if jolt_src:
        jolt_extra.append(f"-DFETCHCONTENT_SOURCE_DIR_JOLTPHYSICS={jolt_src.as_posix()}")

    ma_src = find_dep_dir(
        [
            REPO_ROOT / "out" / "audio" / "_deps" / "miniaudio-src",
            REPO_ROOT / "out" / "build" / "x64-relWithDebugInfo" / "_deps" / "miniaudio-src",
            REPO_ROOT / "out" / "build" / "x64-debug" / "_deps" / "miniaudio-src",
        ],
        "miniaudio.h",
    )
    audio_extra = ["-DCA_AUDIO_TESTS=OFF"]
    if ma_src:
        audio_extra.append(f"-DFETCHCONTENT_SOURCE_DIR_MINIAUDIO={ma_src.as_posix()}")

    ui_extra = ["-DCA_RUNTIME_UI_TESTS=OFF"]
    for dep_key, dep_dir_name, sentinel in (
        ("FREETYPE", "freetype", "CMakeLists.txt"),
        ("RMLUI", "rmlui", "CMakeLists.txt"),
        ("STB", "stb", "stb_image.h"),
    ):
        found = find_dep_dir(
            [
                REPO_ROOT / "out" / "runtimeui" / "_deps" / f"{dep_dir_name}-src",
                REPO_ROOT / "out" / "build" / "x64-relWithDebugInfo" / "_deps" / f"{dep_dir_name}-src",
                REPO_ROOT / "out" / "build" / "x64-debug" / "_deps" / f"{dep_dir_name}-src",
            ],
            sentinel,
        )
        if found:
            ui_extra.append(f"-DFETCHCONTENT_SOURCE_DIR_{dep_key}={found.as_posix()}")

    return {
        "Jolt": ensure_native_package("Jolt", "CascadedJoltNative.dll", "jolt", jolt_extra, rebuild),
        "Audio": ensure_native_package("Audio", "CascadedAudioNative.dll", "audio", audio_extra, rebuild),
        "RuntimeUI": ensure_native_package("RuntimeUI", "CascadedRuntimeUiNative.dll", "runtimeui", ui_extra, rebuild),
    }


def copy_tree_filtered(src_root: Path, dst_root: Path, *, skip_bin_rules: bool = False) -> None:
    dst_root.mkdir(parents=True, exist_ok=True)
    for item in sorted(src_root.iterdir()):
        if item.is_symlink():
            continue
        low = item.name.lower()
        if item.is_dir():
            if low == "__pycache__":
                continue
            if skip_bin_rules and low in SKIP_BIN_DIRS:
                continue
            if skip_bin_rules and src_root.name.lower() == "cef" and low == "cache":
                continue
            copy_tree_filtered(item, dst_root / item.name, skip_bin_rules=skip_bin_rules)
            continue
        if not item.is_file():
            continue
        if skip_bin_rules:
            if item.suffix.lower() in SKIP_BIN_EXTS:
                continue
            if any(low.startswith(pref) for pref in SKIP_BIN_PREFIXES):
                continue
            if low.endswith("tests.exe") or low.endswith("tests.dll"):
                continue
            if src_root.name.lower() == "cef" and low == "cef.log":
                continue
        shutil.copy2(item, dst_root / item.name)


def audit_sdk(sdk_root: Path) -> list[str]:
    required_paths = [
        "sdk-manifest.json",
        "bin/CascadedEditor.exe",
        "bin/CascadedPlayer.exe",
        "bin/ShaderLibraryCompiler.exe",
        "bin/Scripting.Managed.dll",
        "bin/Scripting.Managed.runtimeconfig.json",
        "bin/Scripting.Managed.deps.json",
        "bin/Scripting.Editor.dll",
        "bin/Scripting.Editor.deps.json",
        "bin/Profiler_Builtin.dll",
        "bin/EditorConfigs",
        "bin/EditorShaders/VulkanShaderLibrary.shLib",
        "bin/EditorShaders.shader-manifests/VulkanShaderLibrary.shLib.manifest",
        "bin/EditorShaders/D3D12ShaderLibrary.shLib",
        "bin/EditorShaders.shader-manifests/D3D12ShaderLibrary.shLib.manifest",
        "bin/PresentationShaders/VulkanShaderLibrary.shLib",
        "bin/PresentationShaders.shader-manifests/VulkanShaderLibrary.shLib.manifest",
        "bin/PresentationShaders/D3D12ShaderLibrary.shLib",
        "bin/PresentationShaders.shader-manifests/D3D12ShaderLibrary.shLib.manifest",
        "tools/cascaded.py",
        "tools/cascaded.cmd",
        "tools/cli_manifest.json",
        "tools/cascaded_project.py",
        "tools/export_standalone.py",
        "tools/build_project_shaders.py",
        "tools/check_assets.py",
        "tools/asset_artifact_manifest.py",
        "tools/artifact_cache_server.py",
        "tools/generate_shader_parameters.py",
        "tools/profiler_cli.py",
        "tools/CodeGen/typed_model.py",
        "sdk/msbuild/Cascaded.Game.props",
        "sdk/msbuild/Cascaded.Game.targets",
        "sdk/managed/Scripting.Managed.dll",
        "sdk/managed/Cascaded.AssetGenerator.dll",
        "sdk/packages/Math3D/Cascaded.Math3D.dll",
        "sdk/packages/Jolt/Cascaded.Jolt.dll",
        "sdk/packages/Jolt/CascadedJoltNative.dll",
        "sdk/packages/Audio/Cascaded.Audio.dll",
        "sdk/packages/Audio/CascadedAudioNative.dll",
        "sdk/packages/RuntimeUI/Cascaded.RuntimeUI.dll",
        "sdk/packages/RuntimeUI/CascadedRuntimeUiNative.dll",
        "sdk/packages/RuntimeUI/resources/Shaders/RuntimeUi.slang",
        "sdk/packages/Animation/Cascaded.Animation.dll",
        "sdk/packages/Animation/resources/Shaders/SkinnedLit.slang",
        "sdk/packages/Rendering/Cascaded.Rendering.dll",
        "sdk/packages/Rendering/resources/Shaders/BloomFilter.slang",
        "sdk/packages/Rendering/resources/Shaders/DebugLines.slang",
        "sdk/packages/Rendering/resources/Shaders/ForwardPbr.slang",
        "sdk/packages/Rendering/resources/Shaders/ForwardPbrSkinned.slang",
        "sdk/packages/Rendering/resources/Shaders/PbrCommon.hslang",
        "sdk/packages/Rendering/resources/Shaders/PostProcessToneMap.slang",
        "sdk/packages/Rendering/resources/Shaders/ShadowDepth.slang",
        "sdk/packages/Rendering/resources/Shaders/ShadowDepthSkinned.slang",
        "sdk/packages/Rendering/resources/Shaders/SkyAtmosphere.slang",
        "sdk/docs/SDK-Quickstart.md",
        "sdk/docs/project-rendering.md",
        "sdk/docs/RuntimeUI.md",
        "templates/empty/EditorProject.json",
        "templates/2d/EditorProject.json",
        "templates/3d/EditorProject.json",
    ]
    errors: list[str] = []
    for rel in required_paths:
        if not (sdk_root / rel).exists():
            errors.append(f"Missing required SDK item: {rel}")

    if (sdk_root / "bin" / "GameScripts.dll").exists():
        errors.append("Forbidden bin/GameScripts.dll leaked into Engine SDK")
    if (sdk_root / "sdk" / "managed" / "Scripting.Editor.dll").exists():
        errors.append("Forbidden sdk/managed/Scripting.Editor.dll leaked into game-facing managed SDK")
    managed_deps = sdk_root / "bin" / "Scripting.Managed.deps.json"
    if managed_deps.is_file():
        deps_text = managed_deps.read_text(encoding="utf-8", errors="replace").lower()
        for forbidden in ("microsoft.web.webview2", "scripting.editor"):
            if forbidden in deps_text:
                errors.append(f"Pure-runtime bin/Scripting.Managed.deps.json must not reference {forbidden}")

    for item in sdk_root.rglob("*"):
        if item.is_symlink():
            errors.append(f"Forbidden symlink in Engine SDK: {item.relative_to(sdk_root)}")
    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Assemble a relocatable read-only CascadedEngine SDK.")
    parser.add_argument(
        "--build-dir",
        default=str(REPO_ROOT / "out" / "build" / "x64-relWithDebugInfo"),
        help="Engine CMake build directory containing bin/",
    )
    parser.add_argument("--output", required=True, help="Destination Engine SDK directory (cleaned if existing)")
    parser.add_argument("--config", choices=["RelWithDebInfo", "Debug"], default=None)
    parser.add_argument("--rebuild-packages", action="store_true", help="Force rebuilding native optional packages")
    args = parser.parse_args(argv)

    build_dir = Path(args.build_dir).resolve()
    bin_dir = build_dir / "bin"
    if not (bin_dir / "CascadedEditor.exe").is_file() or not (bin_dir / "CascadedPlayer.exe").is_file():
        print(f"ERROR: Missing CascadedEditor.exe / CascadedPlayer.exe under {bin_dir}. Build engine first.", file=sys.stderr)
        return 1

    config = args.config
    if config is None:
        config = "Debug" if "debug" in build_dir.name.lower() and "relwith" not in build_dir.name.lower() else "RelWithDebInfo"

    host_asm = bin_dir / "Scripting.Managed.dll"
    if not host_asm.is_file():
        print(f"ERROR: Missing {host_asm}", file=sys.stderr)
        return 1

    sdk_out = Path(args.output).resolve()
    if sdk_out == REPO_ROOT or sdk_out == build_dir:
        print(f"ERROR: Refusing to overwrite repository or build root: {sdk_out}", file=sys.stderr)
        return 1

    native_dlls = ensure_all_native_packages(args.rebuild_packages)

    if sdk_out.exists():
        shutil.rmtree(sdk_out)
    sdk_out.mkdir(parents=True, exist_ok=True)

    # 1. Stage bin/ (excluding test fixtures, PDBs, and live CEF cache).
    copy_tree_filtered(bin_dir, sdk_out / "bin", skip_bin_rules=True)
    editor_configs_src = bin_dir / "EditorConfigs"
    if not editor_configs_src.is_dir():
        editor_configs_src = REPO_ROOT / "EditorConfigs"
    if editor_configs_src.is_dir():
        copy_tree_filtered(editor_configs_src, sdk_out / "bin" / "EditorConfigs")

    # 2. Stage tools/
    tools_out = sdk_out / "tools"
    tools_out.mkdir(parents=True, exist_ok=True)
    for tool_name in (
        "cascaded.py",
        "cascaded.cmd",
        "cli_manifest.json",
        "cascaded_project.py",
        "export_standalone.py",
        "build_project_shaders.py",
        "check_assets.py",
        "asset_artifact_manifest.py",
        "artifact_cache_server.py",
        "generate_shader_parameters.py",
        "profiler_cli.py",
    ):
        src_tool = REPO_ROOT / "Tools" / tool_name
        if not src_tool.is_file():
            print(f"ERROR: Missing required tool: {src_tool}", file=sys.stderr)
            return 1
        shutil.copy2(src_tool, tools_out / tool_name)
    codegen_src = REPO_ROOT / "Tools" / "CodeGen"
    if codegen_src.is_dir():
        copy_tree_filtered(codegen_src, tools_out / "CodeGen")

    # 3. Stage sdk/msbuild/
    msbuild_out = sdk_out / "sdk" / "msbuild"
    msbuild_out.mkdir(parents=True, exist_ok=True)
    for name in ("Cascaded.Game.props", "Cascaded.Game.targets"):
        shutil.copy2(REPO_ROOT / "sdk" / "msbuild" / name, msbuild_out / name)

    # 4. Stage sdk/managed/ (Scripting.Managed + freshly built Cascaded.AssetGenerator)
    managed_out = sdk_out / "sdk" / "managed"
    managed_out.mkdir(parents=True, exist_ok=True)
    shutil.copy2(host_asm, managed_out / "Scripting.Managed.dll")

    with tempfile.TemporaryDirectory(prefix="cascaded-sdk-stage-") as tmp_str:
        tmp_dir = Path(tmp_str)

        gen_out = tmp_dir / "asset-gen"
        run_cmd(
            [
                "dotnet", "build",
                str(REPO_ROOT / "Scripting" / "AssetGenerator" / "Cascaded.AssetGenerator.csproj"),
                "-c", "Release",
                "--nologo", "-v:q",
                "--disable-build-servers",
                "-p:NuGetAudit=false",
                "-o", str(gen_out),
            ],
            REPO_ROOT,
        )
        shutil.copy2(gen_out / "Cascaded.AssetGenerator.dll", managed_out / "Cascaded.AssetGenerator.dll")

        # 5. Stage sdk/packages/{Math3D,Jolt,Audio,RuntimeUI,Animation,Rendering}/
        for pkg in SUPPORTED_PACKAGES:
            pkg_csproj = REPO_ROOT / "Packages" / pkg / f"Cascaded.{pkg}.csproj"
            pkg_stage = tmp_dir / f"pkg-{pkg}"
            cmd = [
                "dotnet", "build", str(pkg_csproj),
                "-c", "Release",
                "--nologo", "-v:q",
                "--disable-build-servers",
                "-p:NuGetAudit=false",
                f"-p:GameHostAssembly={host_asm}",
                "-o", str(pkg_stage),
            ]
            if pkg == "Jolt":
                cmd.append(f"-p:JoltNativeDir={native_dlls['Jolt'].parent}")
            elif pkg == "Audio":
                cmd.append(f"-p:AudioNativeDir={native_dlls['Audio'].parent}")
            elif pkg == "RuntimeUI":
                cmd.append(f"-p:RuntimeUiNativeDir={native_dlls['RuntimeUI'].parent}")
            run_cmd(cmd, REPO_ROOT)

            pkg_dst = sdk_out / "sdk" / "packages" / pkg
            pkg_dst.mkdir(parents=True, exist_ok=True)
            managed_dll = pkg_stage / f"Cascaded.{pkg}.dll"
            if not managed_dll.is_file():
                print(f"ERROR: Missing built managed DLL for {pkg}: {managed_dll}", file=sys.stderr)
                return 1
            shutil.copy2(managed_dll, pkg_dst / managed_dll.name)
            deps_file = pkg_stage / f"Cascaded.{pkg}.deps.json"
            if deps_file.is_file():
                shutil.copy2(deps_file, pkg_dst / deps_file.name)
            if pkg in native_dlls:
                shutil.copy2(native_dlls[pkg], pkg_dst / native_dlls[pkg].name)
            pkg_res_src = REPO_ROOT / "Packages" / pkg / "Resources"
            if pkg_res_src.is_dir():
                copy_tree_filtered(pkg_res_src, pkg_dst / "resources")

    # 6. Stage templates/{empty,2d,3d}/
    for src_name, dst_name in (("Empty", "empty"), ("2D", "2d"), ("3D", "3d")):
        copy_tree_filtered(REPO_ROOT / "Templates" / src_name, sdk_out / "templates" / dst_name)

    # 6b. Stage self-contained developer documentation under sdk/docs/
    docs_out = sdk_out / "sdk" / "docs"
    docs_out.mkdir(parents=True, exist_ok=True)
    for src_doc, dst_name in (
        (REPO_ROOT / "docs" / "sdk-quickstart.md", "SDK-Quickstart.md"),
        (REPO_ROOT / "docs" / "project-rendering.md", "project-rendering.md"),
        (REPO_ROOT / "Packages" / "RuntimeUI" / "README.md", "RuntimeUI.md"),
    ):
        if src_doc.is_file():
            shutil.copy2(src_doc, docs_out / dst_name)

    # 7. Write sdk-manifest.json
    manifest = {
        "schemaVersion": 1,
        "engineVersion": ENGINE_VERSION,
        "config": config,
        "packages": list(SUPPORTED_PACKAGES),
    }
    (sdk_out / "sdk-manifest.json").write_text(
        json.dumps(manifest, indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8",
    )

    # 8. Self-audit
    errors = audit_sdk(sdk_out)
    if errors:
        for err in errors:
            print(f"SDK AUDIT ERROR: {err}", file=sys.stderr)
        return 1

    total_files = sum(1 for p in sdk_out.rglob("*") if p.is_file())
    total_mb = sum(p.stat().st_size for p in sdk_out.rglob("*") if p.is_file()) / (1024 * 1024)
    print(f"SDK READY: {sdk_out} | config={config} | files={total_files} ({total_mb:.2f} MB) | packages={','.join(SUPPORTED_PACKAGES)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
