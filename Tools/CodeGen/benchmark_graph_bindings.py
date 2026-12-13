"""Time GPUGraph binding containers in independent processes without creating a GPU device."""
import argparse
import ctypes
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import statistics
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
TABLES = ('buffer', 'parameter', 'layout')
ROUTES = ('map', 'assign', 'vector', 'inline1')
SIZES = (0, 1, 2, 4, 32)
STAGES = ('construct', 'write', 'copy', 'lookup', 'destroy', 'total')
PREHEAT = 5


def worker(args):
    with os.add_dll_directory(str(args.bin)):
        dll = ctypes.CDLL(str(args.bin / 'CSharpHost.dll'))
        measure = dll.GraphBenchmarkBindings
        measure.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_uint32, ctypes.c_uint32,
                            ctypes.c_int, ctypes.POINTER(ctypes.c_uint64)]
        measure.restype = ctypes.c_int
        data = (ctypes.c_uint64 * 10)()
        rows = []
        for table, name in enumerate(TABLES):
            for size in SIZES:
                n = 1024 // max(1, size)
                samples = [[] for _ in ROUTES]
                for step in range(PREHEAT + args.samples + 1):
                    count = step == PREHEAT + args.samples
                    for offset in range(len(ROUTES)):
                        route = (offset + step + args.worker) % len(ROUTES)
                        rc = measure(table, route, size, n, count, data)
                        if rc or (size and not data[9]):
                            raise RuntimeError(f'{name=} {size=} {route=} {rc=}')
                        if count:
                            rows.append(dict(table=name, entries=size, route=ROUTES[route], tables=n,
                                             objectBytes=data[0], allocations=data[6]/n,
                                             bytes=data[7]/n, peakBytes=data[8]/n, samples=samples[route]))
                        elif step >= PREHEAT:
                            stages = [t / n for t in data[1:6]]
                            samples[route].append(stages + [sum(stages)])
        args.output.write_text(json.dumps(rows), encoding='utf8')


def summarize(runs):
    for group in zip(*runs, strict=True):
        # Route order rotates between processes. The caller sorts each run first.
        info = {k: v for k, v in group[0].items() if k != 'samples'}
        if not all(all(row[k] == v for k, v in info.items()) for row in group):
            raise ValueError(f'inconsistent allocation counts or shape for {info}')
        for i, stage in enumerate(STAGES):
            batches = [[s[i] for s in row['samples']] for row in group]
            values = sorted(x for batch in batches for x in batch)
            info[stage] = dict(processMedians=list(map(statistics.median, batches)),
                               median=statistics.median(values), p95=values[math.ceil(.95*len(values))-1])
        yield info


def benchmark(args):
    runs = []
    with tempfile.TemporaryDirectory() as tmp:
        for i in range(args.processes):
            dest = Path(tmp) / f'process-{i}.json'
            subprocess.run([sys.executable, __file__, '--worker', str(i), '--bin', args.bin,
                            '--samples', str(args.samples), '--output', dest], check=True, timeout=600)
            rows = json.loads(dest.read_text(encoding='utf8'))
            runs.append(sorted(rows, key=lambda row: (row['table'], row['entries'], ROUTES.index(row['route']))))
    result = dict(cpu=platform.processor(), configuration=args.bin.parent.name,
                  sha256=hashlib.sha256((args.bin/'CSharpHost.dll').read_bytes()).hexdigest(),
                  allocationScope='Table allocator only, includes copy. Excludes nested payloads and outer storage.',
                  peakScope='Maximum live requested bytes for the batch divided by table count',
                  unit='ns per table', stages=STAGES, preheat=PREHEAT, processes=args.processes,
                  samplesPerProcess=args.samples, summary=list(summarize(runs)), runs=runs)
    args.output.write_text(json.dumps(result, separators=(',', ':')) + '\n', encoding='utf8')
    print('table entries route | median/p95 ns | object bytes | allocations / bytes / peak bytes')
    for r in result['summary']:
        print(f"{r['table']:9} {r['entries']:2} {r['route']:7} | "
              f"{r['total']['median']:.1f}/{r['total']['p95']:.1f} | {r['objectBytes']} | "
              f"{r['allocations']:g} / {r['bytes']:g} / {r['peakBytes']:g}")
    print(f"Saved {args.output}")


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bin', type=Path, default=ROOT / 'out/build/x64-relWithDebugInfo/bin')
    parser.add_argument('--processes', type=int, default=3)
    parser.add_argument('--samples', type=int, default=31)
    parser.add_argument('--worker', type=int, help=argparse.SUPPRESS)
    parser.add_argument('--output', type=Path, default=ROOT / 'tmp/graph-bindings.json')
    options = parser.parse_args()
    if options.samples < 1 or options.processes < 1:
        parser.error('positive sample and process counts required')
    options.bin = options.bin.resolve()
    options.output.parent.mkdir(parents=True, exist_ok=True)
    if options.worker is None:
        benchmark(options)
    else:
        worker(options)
