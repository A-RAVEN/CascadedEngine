"""Render the managed gallery into an isolated output folder, or opt into a live game window."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "out/build/x64-relWithDebugInfo"
EXAMPLES = ("triangle", "texture", "material")
ECS_STATES = ("base", "small", "restored", "swap", "mark", "unmark", "reset", "shared", "tint", "clear", "stale")
BACKENDS = ("vulkan", "d3d12")
SIZES = ("640x400", "400x400")


def invocation(build, backend, example, purpose, window):
    if example not in (*EXAMPLES, "ecs") or backend not in BACKENDS or purpose not in ("game", "preview"):
        raise ValueError("Unknown gallery selection")
    if example == "ecs" and window:
        raise ValueError("The ECS sequence uses the offscreen fixture")
    binary = build.resolve() / "bin/GPUBackendTester.exe"
    project = "EcsMaterialGallery" if example == "ecs" else "RenderGallery"
    assembly = build.resolve() / "render-fixtures" / project / "GameScripts.dll"
    for path in (binary, assembly):
        if not path.is_file():
            raise FileNotFoundError(f"{path} is missing. Run build.bat --render-fixtures first.")
    env = {key: value for key, value in os.environ.items() if not key.startswith("CASCADED_")}
    env.update(CASCADED_GAME_ASSEMBLY=str(assembly), CASCADED_EDITOR="0",
               CASCADED_TEST_VIEWPORT_PROJECT="RenderGallery", CASCADED_GALLERY_EXAMPLE=example)
    args = [binary, "--backend", backend, "--test", "TestViewportGraphs"]
    if window:
        if purpose != "game":
            raise ValueError("The live window uses the game viewport.")
        env["CASCADED_GALLERY_WINDOW"] = "1"
    else:
        env.update(CASCADED_PIPELINE_PROBE="1", CASCADED_TEST_OFFSCREEN="1",
                   CASCADED_TEST_VIEWPORT_PURPOSE=purpose)
        args.extend(["--headless", "1", "--report", "result.json"])
    return args, env


def run(build, backend, example, purpose, window, results, order="forward"):
    command, env = invocation(build, backend, example, purpose, window)
    if example == "ecs":
        env["CASCADED_GALLERY_ORDER"] = order
    folder = results / f"{backend}-{example}-{purpose}"
    folder.mkdir()
    log = folder / "host.log"
    with log.open("wb") as stream:
        child = subprocess.run(command, env=env, cwd=folder, stdout=stream, stderr=subprocess.STDOUT,
                               timeout=None if window else 120)
    if child.returncode:
        raise RuntimeError(f"Gallery exited with {child.returncode}. See {folder}")
    if window:
        return
    report = json.loads((folder / "result.json").read_bytes())
    if len(report) != 1 or report[0]["name"] != "TestViewportGraphs" or report[0]["status"] != "pass":
        raise RuntimeError(f"Gallery did not pass: {folder}")
    output = folder / "test_output"
    for file in (log, *output.glob("*.log")):
        if re.search(rb"VUID-|SYNC-HAZARD|D3D12 ERROR|Validation Error:", file.read_bytes()):
            raise RuntimeError(f"GPU diagnostic in {file}")
    for size in (ECS_STATES if example == "ecs" else SIZES):
        image = output / f"{example}-{size}.png"
        if not image.is_file() or not image.stat().st_size:
            raise RuntimeError(f"Missing capture: {image}")
        print(image, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=BUILD)
    parser.add_argument("--backend", choices=BACKENDS, default="vulkan")
    parser.add_argument("--example", choices=(*EXAMPLES, "ecs", "all"), default="all")
    parser.add_argument("--purpose", choices=("game", "preview"), default="game")
    parser.add_argument("--window", action="store_true", help="Show one example until you close its game window")
    args = parser.parse_args()
    if args.window and (args.purpose != "game" or args.example in ("all", "ecs")):
        parser.error("--window requires one --example and the game viewport")
    try:
        results = new_folder()
        print(f"Gallery output: {results}", flush=True)
        for example in EXAMPLES if args.example == "all" else [args.example]:
            run(args.build, args.backend, example, args.purpose, args.window, results)
    except (ValueError, OSError, RuntimeError, subprocess.SubprocessError) as exc:
        parser.error(str(exc))


def new_folder():
    parent = ROOT / "tmp/render-gallery"
    parent.mkdir(exist_ok=True, parents=True)
    return Path(tempfile.mkdtemp(dir=parent, prefix="run-"))


if __name__ == "__main__":
    main()
