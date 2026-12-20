"""Reopen a completed Mesh3D run with a broken source and the original bootstrap DLL."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("workspace", type=Path, help="Evidence directory printed by check_shader_reload.py")
    parser.add_argument("--bin", type=Path, default=ROOT / "out/build/x64-relWithDebugInfo/bin")
    parser.add_argument("--backend", choices=["vulkan", "d3d12"], required=True)
    args = parser.parse_args()
    work = args.workspace.resolve()
    project = work / "project"
    output = project / "test_output"
    final = output / "shader-final.txt"
    require(json.loads((work / "editor.json").read_bytes())[0]["status"] == "pass", "Incomplete live session")
    previous = final.read_text(encoding="utf8").split()
    marker = project / ".cascaded/shader-reload" / args.backend / "current"
    record = marker.read_bytes()
    version, game, library, manifest = record.decode().split()
    folder = marker.parent / version
    file = ("Vulkan" if args.backend == "vulkan" else "D3D12") + "ShaderLibrary.shLib"
    hashes = [hashlib.sha256((folder / path).read_bytes()).hexdigest() for path in (
        "game/GameScripts.dll", "CAAssets/" + file, "CAAssets.shader-manifests/" + file + ".manifest")]
    require(hashes == [game, library, manifest] and previous[1] == library, "Incorrect committed release")
    shutil.copytree(output, work / "live-output")
    shader = project / "CAResources/Shaders/SceneColor.slang"
    original = shader.read_bytes()
    (work / "last.slang").write_bytes(original)
    broken = b"invalid source for startup recovery {"
    shader.write_bytes(broken)
    report = work / "restart.json"
    env = dict(os.environ, CASCADED_EDITOR_PROJECT_ROOT=str(project), CASCADED_TMP_DIR=str(project / "tmp"),
               CASCADED_EDITOR_ASSET_ROOT=str(project / "CAAssets"),
               CASCADED_GAME_ASSEMBLY=str(work / "bootstrap/GameScripts.dll"),
               CASCADED_SHADER_EDITOR_CASE="restart", CASCADED_REQUIRE_PROJECT_SHADERS="1",
               CASCADED_EDITOR_FRAME_DIAGNOSTICS="1")
    for name in ("CASCADED_RELOAD_ACCEPTANCE", "CASCADED_GAME_MODULE_EDITOR", "CASCADED_TEST_OFFSCREEN"):
        env.pop(name, None)
    with (work / "restart.log").open("wb") as log:
        run = subprocess.run([args.bin.resolve() / "GPUBackendTester.exe", "--backend", args.backend,
            "--test", "TestEditorAgentControl", "--headless", "3", "--report", report],
            cwd=project, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=180)
    require(run.returncode == 0 and [r["status"] for r in json.loads(report.read_bytes())] == ["pass"], work)
    active = final.read_text(encoding="utf8").split()
    require(previous[:2] == active[:2] and previous[3] != active[3], "Wrong paired assembly or project library")
    require(marker.read_bytes() == record and shader.read_bytes() == broken, "Failed build changed user or release files")
    print("PASS", args.backend, "new editor process, retained assembly and shader", *active[:2])


if __name__ == "__main__":
    main()
