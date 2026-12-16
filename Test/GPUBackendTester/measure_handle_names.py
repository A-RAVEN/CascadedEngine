"""Run from the repository root with two isolated builds of the same graph probe."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Tools"))
import check_generated_graph as graph

stage = ROOT / "tmp/thread-review/handle-comparison"
build = ROOT / "out/build/x64-relWithDebugInfo"
game = Path("render-fixtures/GraphBuilders/GameScripts.dll")
managed = Path("bin/Scripting.Managed.dll")


def prepare(variant, baseline):
    dest = stage / variant
    src = build
    assembly = build / managed
    if variant == "array":
        # The previous release lacks the timing probe. Rebuild the same host
        # sources against the previous generated wrappers, in a private output.
        output = stage / "old-managed"
        subprocess.run(["dotnet", "build", "Scripting/Managed/Scripting.Managed.csproj",
                        "-c", "Release", "--no-incremental", "-o", output, "-v:q",
                        "-p:NuGetAudit=false", f"-p:CascadedBindingDir={baseline.resolve(strict=True)}"],
                       cwd=ROOT, check=True)
        assembly = output / managed.name
    (dest / "bin").mkdir(parents=True, exist_ok=True)
    (dest / game.parent).mkdir(parents=True, exist_ok=True)
    for p in (src / "bin").iterdir():
        if p.name == managed.name:
            continue
        if p.suffix.lower() in (".dll", ".json") or p.name == "GPUBackendTester.exe":
            shutil.copyfile(p, dest / "bin" / p.name)
    for directory in ("PresentationShaders", "PresentationShaders.shader-manifests"):
        shutil.copytree(src / "bin" / directory, dest / "bin" / directory, dirs_exist_ok=True)
    shutil.copyfile(src / game, dest / game)
    shutil.copyfile(assembly, dest / managed)
    print(variant, hashlib.sha256((dest / managed).read_bytes()).hexdigest())


def collect(variant, api, order):
    dest = stage / variant
    os.environ.update(CASCADED_MEASURE_HANDLE_NAMES=order, DOTNET_TieredCompilation="0")
    graph.run(api, dest, dest, False, bounded=variant == "bounded")
    text = (dest / f"combined-{api}.log").read_text(encoding="utf8")
    hashes = re.findall(r"origin=generated.*?rgba_hash=(\d+)", text)
    if len(hashes) != 8:
        raise ValueError(hashes)
    records = re.findall(r"\[graph-name-time\] kind=(\w+) case=(\w+) count=(\d+) ns=([\d,]+)", text)
    if len(records) != (2 if order == "n257" else 12):
        raise ValueError("missing timings")
    for kind, name, count, times in records:
        samples = list(map(int, times.split(",")))
        if len(samples) != 32 or not all(samples):
            raise ValueError(times)
        print("EXEC_RESULT " + json.dumps(dict(
            case=kind + "-" + name, n=int(count), variant=variant, workers=0, participants=1,
            checks=dict(verified=True), checksum="/".join(hashes), metrics=dict(total_ns=samples))))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("variant", choices=("array", "bounded"))
    parser.add_argument("action", choices=("prepare", *graph.BACKENDS))
    parser.add_argument("--baseline", type=Path, default=stage / "models",
                        help="original generated bindings directory for array prepare")
    parser.add_argument("--order", choices=("1", "reverse", "n257"), default="1")
    args = parser.parse_args()
    if args.action == "prepare":
        prepare(args.variant, args.baseline)
    else:
        collect(args.variant, args.action, args.order)
