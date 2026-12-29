#!/usr/bin/env python3
"""Build opt-in RuntimeUiGpuFixture assembly for dual-backend GPU readback verification."""
import argparse
import shutil
import subprocess
from pathlib import Path


def run(cmd, cwd=None):
    print("+", " ".join(str(c) for c in cmd), flush=True)
    r = subprocess.run(cmd, cwd=cwd)
    if r.returncode != 0:
        raise SystemExit(r.returncode)


def main() -> int:
    repo = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", default=str(repo / "out" / "build" / "x64-relWithDebugInfo"))
    parser.add_argument("--output", default=str(repo / "out" / "runtimeui-gpu-fixture"))
    args = parser.parse_args()

    host_asm = Path(args.build_dir).resolve() / "bin" / "Scripting.Managed.dll"
    if not host_asm.is_file():
        raise SystemExit(f"Missing {host_asm}")

    ui_dll = repo / "out" / "runtimeui" / "Release" / "CascadedRuntimeUiNative.dll"
    if not ui_dll.is_file():
        raise SystemExit(f"Missing {ui_dll}; build Packages/RuntimeUI first.")

    out_dir = Path(args.output).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    csproj = repo / "Test" / "RuntimeUI" / "RuntimeUiGpuFixture" / "RuntimeUiGpuFixture.csproj"
    run([
        "dotnet", "build", str(csproj),
        "-p:NuGetAudit=false",
        f"-p:GameHostAssembly={host_asm}",
        "-o", str(out_dir),
        "-v", "minimal",
    ], cwd=repo)
    shutil.copy2(ui_dll, out_dir / "CascadedRuntimeUiNative.dll")
    print(f"RuntimeUiGpuFixture ready: {out_dir / 'GameScripts.dll'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
