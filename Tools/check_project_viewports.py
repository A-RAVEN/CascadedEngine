"""Verify real editor composition with an isolated shader-free or procedural 2D game."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--backend", choices=["vulkan", "d3d12"], required=True)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "out/build/x64-debug")
    args = parser.parse_args()
    build = args.build_dir.resolve()
    scratch = ROOT / "tmp"
    scratch.mkdir(exist_ok=True)
    for case, assembly in [("empty", "Empty"), ("2d", "ViewportLifecycle")]:
        with tempfile.TemporaryDirectory(prefix=f"viewport-{case}-", dir=scratch) as temporary:
            project = Path(temporary)
            content = project / "CAResources"
            content.mkdir()
            if case == "2d":
                shutil.copytree(ROOT / "Samples/TwoPass2D/CAResources/Shaders", content / "Shaders")
            game = project / "Scripting/Game"
            game.mkdir(parents=True)
            sample = ROOT / "Samples" / ("TwoPass2D" if case == "2d" else "Empty")
            shutil.copyfile(sample / "Scripting/Game/Cascaded.Game.csproj", game / "Cascaded.Game.csproj")
            if case == "2d":
                shutil.copyfile(ROOT / "Test/Fixtures/ViewportLifecycle/TwoPass.cs", content / "TwoPass.cs")
                shutil.copyfile(ROOT / "Test/Fixtures/ViewportLifecycle/Lifecycle.cs", content / "Game.cs")
            else:
                shutil.copyfile(sample / "CAResources/Game.cs", content / "Game.cs")
            (content / "Level.scene").write_text(json.dumps({"formatVersion": 1,
                "scene": {"name": "Viewport", "entities": []}}), encoding="utf-8")
            env = dict(os.environ, CASCADED_EDITOR_PROJECT_ROOT=str(project),
                       CASCADED_GAME_ASSEMBLY=str(build / "render-fixtures" / assembly / "GameScripts.dll"),
                       CASCADED_SHADER_EDITOR_CASE="viewport-" + case)
            log = scratch / f"project-viewport-{args.backend}-{case}.log"
            report = log.with_suffix(".json")
            with log.open("wb") as stream:
                result = subprocess.run([build / "bin/GPUBackendTester.exe", "--backend", args.backend,
                    "--test", "TestEditorAgentControl", "--headless", "3", "--report", report],
                    cwd=project, env=env, stdout=stream, stderr=subprocess.STDOUT, timeout=300)
            if result.returncode or json.loads(report.read_text())[0]["status"] != "pass":
                raise SystemExit(f"{case}: {report.read_text() if report.exists() else log}")
            print(f"{args.backend} {case}: pass", flush=True)
            if case == "empty":
                env["CASCADED_WEBVIEW_EMPTY"] = "1"
                env.pop("CASCADED_SHADER_EDITOR_CASE")
                web_log = scratch / f"project-viewport-{args.backend}-webview-empty.log"
                web_report = web_log.with_suffix(".json")
                with web_log.open("wb") as stream:
                    result = subprocess.run([build / "bin/GPUBackendTester.exe", "--backend", args.backend,
                        "--test", "TestEditorWindowPanel", "--headless", "3", "--report", web_report],
                        cwd=project, env=env, stdout=stream, stderr=subprocess.STDOUT, timeout=90)
                if result.returncode or json.loads(web_report.read_text())[0]["status"] != "pass":
                    raise SystemExit(f"empty WebView failed: {web_log}")
                print(f"{args.backend} empty WebView: pass", flush=True)


if __name__ == "__main__":
    main()
