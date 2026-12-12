"""Build an isolated empty game and run it without any ECS dependency."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--backend", choices=("vulkan", "d3d12"), default="vulkan")
    parser.add_argument("--build-dir", type=Path, default=ROOT / "out/build/x64-debug")
    args = parser.parse_args()
    host = args.build_dir.resolve() / "bin"
    scratch = ROOT / "tmp"
    scratch.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=scratch, prefix="ecs-empty-") as temp:
        work = Path(temp)
        game = work / "game"
        subprocess.run(["dotnet", "build", ROOT / "Samples/Empty/Scripting/Game/Cascaded.Game.csproj",
                        "--artifacts-path", work / "artifacts", "-o", game, "-v:q",
                        f"-p:GameHostAssembly={host / 'Scripting.Managed.dll'}", "-p:NuGetAudit=false"],
                       timeout=120, check=True)
        for folder, assembly in ((host, "Scripting.Managed"), (game, "GameScripts")):
            libraries = json.loads((folder / f"{assembly}.deps.json").read_text("utf-8-sig"))["libraries"]
            if any(name.split("/")[0].lower() == "cascaded.ecs" for name in libraries):
                raise RuntimeError(f"{assembly} has a transitive ECS dependency")
        if list(game.rglob("Cascaded.Ecs.dll")):
            raise RuntimeError("Empty game includes ECS")
        hooks = work / "hooks.txt"
        report = work / "report.json"
        env = dict(os.environ, CASCADED_GAME_ASSEMBLY=str(game / "GameScripts.dll"),
                   CASCADED_EDITOR="0", CASCADED_GAME_HOOKS_READINGS=str(hooks))
        log = scratch / f"ecs-empty-{args.backend}.log"
        with log.open("wb") as stream:
            subprocess.run([host / "GPUBackendTester.exe", "--backend", args.backend, "--test",
                            "TestScriptHost", "--suite", "quiet", "--headless", "2", "--report", report],
                           env=env, cwd=ROOT, stdout=stream, stderr=subprocess.STDOUT, timeout=120, check=True)
        if [item["status"] for item in json.loads(report.read_text())] != ["pass"]:
            raise RuntimeError(f"TestScriptHost failed, see {log}")
        readings = dict(line.split("=", 1) for line in hooks.read_text("utf-8").splitlines() if "=" in line)
        counts = [int(readings[name + "_calls"]) for name in ("ready", "start", "update")]
        if Path(readings["game_assembly_path"]) != game / "GameScripts.dll" or counts != [1, 1, 2]:
            raise RuntimeError(readings)
        print(f"PASS: empty game, no ECS dependency, ready/start/update = {counts}")


if __name__ == "__main__":
    main()
