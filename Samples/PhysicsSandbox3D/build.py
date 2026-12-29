#!/usr/bin/env python3
"""Project-side standalone build script for Samples/PhysicsSandbox3D.

Builds optional Packages/Jolt (offline-friendly) and Samples/PhysicsSandbox3D
into out/samples/PhysicsSandbox3D/ without coupling engine default builds or
2D/Empty samples to Jolt or 3D physics.
"""
import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path


def run(cmd, cwd=None):
    print("+", " ".join(str(c) for c in cmd), flush=True)
    result = subprocess.run(cmd, cwd=cwd)
    if result.returncode != 0:
        raise SystemExit(result.returncode)


def find_jolt_source(repo_root: Path) -> Path | None:
    candidates = [
        repo_root / "out" / "build" / "x64-debug" / "_deps" / "joltphysics-src",
        repo_root / "out" / "build" / "x64-relWithDebugInfo" / "_deps" / "joltphysics-src",
        repo_root / "out" / "jolt" / "_deps" / "joltphysics-src",
    ]
    for path in candidates:
        if (path / "Build" / "CMakeLists.txt").is_file():
            return path
    return None


def ensure_jolt_native(repo_root: Path, jolt_build_dir: Path, rebuild: bool) -> Path:
    native_dll = jolt_build_dir / "CascadedJoltNative.dll"
    release_dll = jolt_build_dir / "Release" / "CascadedJoltNative.dll"
    if not rebuild:
        if native_dll.is_file():
            return native_dll
        if release_dll.is_file():
            return release_dll

    build_bat = jolt_build_dir / "build.bat"
    if build_bat.is_file():
        run(["cmd", "/c", str(build_bat)], cwd=repo_root)
    else:
        jolt_src = find_jolt_source(repo_root)
        cfg = [
            "cmake",
            "-S", str(repo_root / "Packages" / "Jolt"),
            "-B", str(jolt_build_dir),
            "-DCA_JOLT_TESTS=ON",
        ]
        if jolt_src is not None:
            cfg.append(f"-DFETCHCONTENT_SOURCE_DIR_JOLTPHYSICS={jolt_src.as_posix()}")
        run(cfg, cwd=repo_root)
        run(["cmake", "--build", str(jolt_build_dir), "--config", "Release"], cwd=repo_root)

    if native_dll.is_file():
        return native_dll
    if release_dll.is_file():
        return release_dll
    raise SystemExit(f"ERROR: CascadedJoltNative.dll not found under {jolt_build_dir}")


def find_miniaudio_source(repo_root: Path) -> Path | None:
    candidates = [
        repo_root / "out" / "audio" / "_deps" / "miniaudio-src",
        repo_root / "out" / "build" / "x64-relWithDebugInfo" / "_deps" / "miniaudio-src",
        repo_root / "out" / "build" / "x64-debug" / "_deps" / "miniaudio-src",
    ]
    for path in candidates:
        if (path / "miniaudio.h").is_file():
            return path
    return None


def ensure_audio_native(repo_root: Path, audio_build_dir: Path, rebuild: bool) -> Path:
    native_dll = audio_build_dir / "CascadedAudioNative.dll"
    release_dll = audio_build_dir / "Release" / "CascadedAudioNative.dll"
    if not rebuild:
        if release_dll.is_file():
            return release_dll
        if native_dll.is_file():
            return native_dll

    ma_src = find_miniaudio_source(repo_root)
    cfg = [
        "cmake",
        "-S", str(repo_root / "Packages" / "Audio"),
        "-B", str(audio_build_dir),
        "-DCA_AUDIO_TESTS=ON",
    ]
    if ma_src is not None:
        cfg.append(f"-DFETCHCONTENT_SOURCE_DIR_MINIAUDIO={ma_src.as_posix()}")
    run(cfg, cwd=repo_root)
    run(["cmake", "--build", str(audio_build_dir), "--config", "Release"], cwd=repo_root)

    if release_dll.is_file():
        return release_dll
    if native_dll.is_file():
        return native_dll
    raise SystemExit(f"ERROR: CascadedAudioNative.dll not found under {audio_build_dir}")


def main() -> int:
    repo_root = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description="Build Samples/PhysicsSandbox3D (project-side, opt-in).")
    parser.add_argument(
        "--build-dir",
        default=str(repo_root / "out" / "build" / "x64-relWithDebugInfo"),
        help="Engine build directory containing bin/Scripting.Managed.dll",
    )
    parser.add_argument(
        "--output",
        default=str(repo_root / "out" / "samples" / "PhysicsSandbox3D"),
        help="Output directory for GameScripts.dll and CascadedJoltNative.dll",
    )
    parser.add_argument(
        "--rebuild-jolt",
        action="store_true",
        help="Force rebuilding Packages/Jolt native DLL even if already present",
    )
    parser.add_argument(
        "--rebuild-audio",
        action="store_true",
        help="Force rebuilding Packages/Audio native DLL even if already present",
    )
    args = parser.parse_args()

    engine_build = Path(args.build_dir).resolve()
    host_asm = engine_build / "bin" / "Scripting.Managed.dll"
    if not host_asm.is_file():
        raise SystemExit(f"ERROR: Missing engine host assembly {host_asm}. Build engine first via build.bat.")

    jolt_dll = ensure_jolt_native(repo_root, repo_root / "out" / "jolt", args.rebuild_jolt)
    audio_dll = ensure_audio_native(repo_root, repo_root / "out" / "audio", args.rebuild_audio)
    output_dir = Path(args.output).resolve()
    output_dir.mkdir(parents=True, exist_ok=True)

    csproj = repo_root / "Samples" / "PhysicsSandbox3D" / "Scripting" / "Game" / "Cascaded.Game.csproj"
    run(
        [
            "dotnet", "build", str(csproj),
            "-p:NuGetAudit=false",
            f"-p:GameHostAssembly={host_asm}",
            "-o", str(output_dir),
            "-v", "minimal",
        ],
        cwd=repo_root,
    )
    shutil.copy2(jolt_dll, output_dir / "CascadedJoltNative.dll")
    shutil.copy2(audio_dll, output_dir / "CascadedAudioNative.dll")
    print(f"PhysicsSandbox3D ready: {output_dir / 'GameScripts.dll'} (+ CascadedJoltNative.dll, CascadedAudioNative.dll)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
