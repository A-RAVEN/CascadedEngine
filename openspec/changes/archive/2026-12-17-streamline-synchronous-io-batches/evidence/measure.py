"""Compare two local builds of IOManager_FS.dll in an otherwise identical CPU host.
Run from the project root. First build SyncIOTests and keep the previous DLL separately.
"""
import argparse
import csv
import hashlib
from pathlib import Path
import os
import shutil
from statistics import median
import subprocess
from tempfile import TemporaryDirectory


def run(folder, workers):
    env = dict(os.environ, CASCADED_WORKERS=str(workers))
    proc = subprocess.run([folder / "SyncIOTests.exe", "bench"], cwd=folder, env=env,
                          capture_output=True, timeout=60)
    log = proc.stdout.decode("utf8", errors="replace").replace("\x1b[0m", "").splitlines()
    if proc.returncode or f"WORKERS {workers}" not in log:
        raise RuntimeError((proc.returncode, log[-10:], proc.stderr[-500:]))
    rows = {}
    for line in log:
        if not line.startswith("TIME "):
            continue
        _, mode, size, count, p50, p95 = line.split()
        key = (mode, int(size))
        if key in rows or not 0 < int(p50) <= int(p95) or int(count) != (256 if size == "4096" else 64):
            raise ValueError(line)
        rows[key] = int(count), int(p50), int(p95)
    if rows.keys() != {(mode, size) for size in (4096, 1048576) for mode in ("read", "four", "equal", "replace")}:
        raise ValueError(rows)
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--bin", type=Path, default=Path("out/build/x64-relWithDebugInfo/bin"))
    parser.add_argument("--pairs", type=int, default=10)
    args = parser.parse_args()
    if args.pairs < 2 or args.pairs % 2:
        parser.error("--pairs must be positive and even")
    dll = "IOManager_FS.dll"
    candidates = {"base": args.baseline, "direct": args.bin / dll}
    hashes = {key: hashlib.sha256(path.read_bytes()).hexdigest() for key, path in candidates.items()}
    if hashes["base"] == hashes["direct"]:
        parser.error("identical modules")
    print(hashes, flush=True)
    temp = Path("tmp").resolve()
    temp.mkdir(exist_ok=True)
    with TemporaryDirectory(dir=temp, prefix="paired_io_") as private, args.out.open("x", newline="", encoding="utf8") as stream:
        folder = Path(private)
        for name in ("SyncIOTests.exe", "ThreadManager.dll", "fmt.dll", "mimalloc.dll", "mimalloc-redirect.dll"):
            if (args.bin / name).is_file():
                shutil.copy2(args.bin / name, folder / name)
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(("workers", "pair", "first", "op", "bytes", "n", "base50_ns", "base95_ns", "direct50_ns", "direct95_ns"))
        for workers in (0, 4):
            results = {}
            for pair in range(args.pairs):
                order = ("base", "direct") if pair % 2 == 0 else ("direct", "base")
                both = {}
                for key in order:
                    shutil.copyfile(candidates[key], folder / dll)
                    if hashlib.sha256((folder / dll).read_bytes()).hexdigest() != hashes[key]:
                        raise RuntimeError("module changed during run")
                    both[key] = run(folder, workers)
                for key, (n, old50, old95) in both["base"].items():
                    _, new50, new95 = both["direct"][key]
                    writer.writerow((workers, pair, order[0], *key, n, old50, old95, new50, new95))
                    results.setdefault(key, []).append((new50 / old50 - 1, new95 / old95 - 1))
                stream.flush()
            for key, values in results.items():
                p50, p95 = zip(*values)
                print(workers, *key, "paired", f"{median(p50):+.2%}", f"{median(p95):+.2%}",
                      "wins", sum(x < 0 for x in p50), sum(x < 0 for x in p95), flush=True)


if __name__ == "__main__":
    main()
