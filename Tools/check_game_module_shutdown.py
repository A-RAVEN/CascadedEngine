"""Run the package fixture through the native host and verify ordinary shutdown."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--backend", choices=["vulkan", "d3d12"], required=True)
    args = parser.parse_args()
    binary = ROOT / "out/build/x64-debug/bin"
    game = ROOT / "Test/GameModules/Fixture/Scripting/Game/Cascaded.Game.csproj"
    scratch = ROOT / "tmp"
    scratch.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="module-shutdown-", dir=scratch) as work:
        work = Path(work)
        output = work / "output"
        subprocess.run(["dotnet", "build", game, "--artifacts-path", work / "cache",
                        "-o", output, "-v:q", f"-p:GameHostAssembly={binary / 'Scripting.Managed.dll'}"],
                       check=True, timeout=120)
        readings = work / "events.txt"
        env = dict(os.environ, CASCADED_EDITOR="0", CASCADED_GAME_ASSEMBLY=str(output / "GameScripts.dll"),
                   CASCADED_GAME_MODULE_READINGS=str(readings), CASCADED_GAME_MODULE_THROW_DISPOSE="1")
        log = scratch / f"module-shutdown-{args.backend}.log"
        report = work / "report.json"
        with log.open("wb") as stream:
            result = subprocess.run([binary / "GPUBackendTester.exe", "--backend", args.backend,
                                     "--test", "TestCSharpWindow", "--headless", "3", "--report", report],
                                    cwd=ROOT, env=env, stdout=stream, stderr=subprocess.STDOUT, timeout=120)
        if result.returncode or json.loads(report.read_text())[0]["status"] != "pass":
            raise RuntimeError(f"Host failed, see {log}")
        if b"Fixture.Sampler.ISampler' disposal failed: fixture sampler disposal failed" not in log.read_bytes():
            raise RuntimeError(f"Missing disposal diagnostic, see {log}")
        events = readings.read_text(encoding="utf-8-sig").splitlines()
        lifecycle = [line for line in events if line.startswith(("create ", "dispose "))]
        expected = ["create A counter=1", "create A sampler=1 counter=1",
                    "dispose A sampler=1", "dispose A counter=1"]
        updates = [line for line in events if line.startswith("update ")]
        if lifecycle != expected or len(updates) < 2 or events[-2:] != expected[-2:]:
            raise RuntimeError(f"Unexpected game session events: {events}")
        print(f"{args.backend}: {len(updates)} updates, one pair of instances, reverse cleanup passed")


if __name__ == "__main__":
    main()
