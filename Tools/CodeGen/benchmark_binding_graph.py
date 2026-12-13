"""Alternate baseline and candidate CSharpHost builds in fresh processes."""
import argparse
import ctypes
import json
import math
import os
from pathlib import Path
from statistics import median
import subprocess
import sys


def sample(dll, dependencies):
    with os.add_dll_directory(str(dependencies.resolve())):
        fn = ctypes.CDLL(str(dll.resolve())).GraphBindingBuild
        fn.argtypes = (ctypes.c_uint32, ctypes.c_uint32, ctypes.c_int)
        fn.restype = ctypes.c_int64
        rows = {}
        for width in (0, 1, 2, 16):
            for split in (0, 1):
                times = [fn(256, width, split) for _ in range(36)]
                if min(times) <= 0:
                    raise RuntimeError((dll, width, split, min(times)))
                rows[f'{width}-{"many" if split else "single"}'] = times[5:]
        print(json.dumps(rows))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--bin', type=Path, required=True)
    p.add_argument('--sample', type=Path)
    p.add_argument('--baseline', type=Path)
    p.add_argument('--output', type=Path)
    args = p.parse_args()
    if args.sample:
        return sample(args.sample, args.bin)
    if not args.baseline or not args.output:
        p.error('--baseline DLL and --output JSON are required')
    libs = {'before': args.baseline, 'after': args.bin / 'CSharpHost.dll'}
    rows = {tag: [] for tag in libs}
    for i in range(3):
        for tag in list(libs)[::(-1 if i % 2 else 1)]:
            result = subprocess.check_output([sys.executable, __file__, '--sample', libs[tag], '--bin', args.bin])
            rows[tag].append(json.loads(next(line for line in result.splitlines() if line.startswith(b'{'))))
    args.output.write_text(json.dumps(rows), encoding='utf8')
    for case in rows['before'][0]:
        for tag, runs in rows.items():
            samples = sorted(t for run in runs for t in run[case])
            print(case, tag, [median(run[case]) for run in runs],
                  median(samples), samples[math.ceil(.95 * len(samples)) - 1])


if __name__ == '__main__':
    main()
