"""Run both compiled backends against the same managed fixture, including process shutdown."""
import argparse
from pathlib import Path
import subprocess

here = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--bin", type=Path, default=here.parents[1] / "out/build/x64-debug/bin")
parser.add_argument("--repeat", type=int, default=12)
args = parser.parse_args()
if args.repeat < 1:
    parser.error("--repeat must be positive")
for name in ("AsyncMeshTests", "AsyncMeshStdexecTests"):
    binary = (args.bin / (name + ".exe")).resolve()
    for run in range(1, args.repeat + 1):
        print(f"{name} {run}/{args.repeat}", flush=True)
        subprocess.run([str(binary), str(here / "fixtures")], cwd=binary.parent,
                       timeout=15, check=True)
