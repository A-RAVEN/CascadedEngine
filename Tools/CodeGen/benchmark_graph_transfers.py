"""Compare E1 reserved recording with cumulative transfers of decoder-owned records."""
import argparse
import csv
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

ROOT = Path(__file__).resolve().parents[2]
SIZES = (1, 100, 1000, 10000)
BINDINGS = ('empty', 'shared', 'distinct')
ROUTES = ('copy', 'draw', 'draw_batch', 'draw_batch_pass', 'batch_pass')
STAGES = ('build', 'batch', 'rast', 'cleanup', 'total')
PROBES = ('nodesMoved', 'nodesCopied', 'drawScopesExited', 'refsAfterDraws',
          'drawArrayMoved', 'refsAfterBatch', 'batchArrayMoved', 'nestedArrayMoved',
          'refsAfterRast', 'refsAfterCleanup', 'refsAfterGraph', 'sizeofDraw')
WARMUP = 5


def worker(args, routes):
    with os.add_dll_directory(str(args.bin)):
        dll = ctypes.CDLL(str(args.bin / 'CSharpHost.dll'))
        run = dll.GraphBenchmarkTransfers
        run.argtypes = [ctypes.c_uint32, ctypes.c_int, ctypes.c_int, ctypes.POINTER(ctypes.c_uint64)]
        run.restype = ctypes.c_int
        values = (ctypes.c_uint64 * 12)()
        with (args.output / f'run-{args.worker}.csv').open('w', newline='') as f:
            writer = csv.writer(f, lineterminator='\n')
            writer.writerow(['draws', 'binding', 'route', *STAGES])
            for count in SIZES:
                for binding, name in enumerate(BINDINGS):
                    for step in range(WARMUP + args.samples):
                        for offset in range(len(routes)):
                            route = (args.worker + step + offset) % len(routes)
                            rc = run(count, binding, route, values)
                            if rc:
                                raise RuntimeError(f'{count=} {binding=} {route=} {rc=}')
                            if step >= WARMUP:
                                writer.writerow([count, name, routes[route], *values[:4], sum(values[:4])])
        with (args.output / f'probes-{args.worker}.csv').open('w', newline='') as f:
            writer = csv.writer(f, lineterminator='\n')
            writer.writerow(['draws', 'route', *PROBES])
            for count in SIZES:
                for route, name in enumerate(routes):
                    rc = run(count, -1, route, values)
                    move_draw = route in (1, 2, 3)
                    move_batch = route >= 2
                    move_pass = route >= 3
                    after_batch = count * (2 - move_batch)
                    expected = [count * move_draw, count * (not move_draw), count, count,
                                move_batch, after_batch, move_pass, move_pass,
                                after_batch + count * (not move_pass), count, 0]
                    if rc or values[:11] != expected:
                        raise RuntimeError(f'{count=} {route=} {rc=} observed {values[:]} expected {expected}')
                    writer.writerow([count, name, *values])


def summarize(args, routes):
    runs = []
    for i in range(args.processes):
        if (args.output / f'probes-{i}.csv').read_bytes() != (args.output / 'probes-0.csv').read_bytes():
            raise ValueError('ownership probes disagree')
        with (args.output / f'run-{i}.csv').open(newline='') as f:
            runs.append(list(csv.DictReader(f)))
    with (args.output / 'summary.csv').open('w', newline='') as f:
        writer = csv.writer(f, lineterminator='\n')
        writer.writerow(['draws', 'binding', 'route', *(f'run{i}' for i in range(len(runs))),
                         'median', 'p95', *STAGES[:-1]])
        for count in SIZES:
            for binding in BINDINGS:
                for route in routes:
                    groups = [[r for r in run if (int(r['draws']), r['binding'], r['route']) ==
                               (count, binding, route)] for run in runs]
                    if any(len(g) != args.samples for g in groups):
                        raise ValueError((count, binding, route))
                    medians = [statistics.median(int(r['total']) for r in g) for g in groups]
                    rows = sum(groups, [])
                    times = sorted(int(r['total']) for r in rows)
                    p95 = times[math.ceil(.95 * len(times))-1]
                    stages = [statistics.median(int(r[k]) for r in rows) for k in STAGES[:-1]]
                    writer.writerow([count, binding, route, *medians, statistics.median(times), p95, *stages])
                    if count == 10000:
                        print(binding, route, statistics.median(times), p95)


def benchmark(args, routes):
    args.output.mkdir(parents=True, exist_ok=True)
    config = dict(cpu=platform.processor(), os=platform.platform(), configuration=args.bin.parent.name,
                  sha256=hashlib.sha256((args.bin/'CSharpHost.dll').read_bytes()).hexdigest(),
                  unit='ns', processes=args.processes, warmup=WARMUP, samples=args.samples,
                  routes=routes, build='E1 Reserved through draw loop including local draw destruction',
                  cleanup='temporary batch and pass destruction; final graph destruction excluded',
                  probes='Separate shared external buffer run, reference counts exclude external owners')
    (args.output / 'environment.json').write_text(json.dumps(config, indent=2) + '\n', encoding='utf8')
    for i in range(args.processes):
        print(f'Process {i+1}/{args.processes}', flush=True)
        subprocess.run([sys.executable, __file__, '--worker', str(i), '--bin', args.bin,
                        '--samples', str(args.samples), '--output', args.output,
                        *(['--batch-pass'] if args.batch_pass else [])], check=True, timeout=900)
    summarize(args, routes)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bin', type=Path, default=ROOT / 'out/build/x64-relWithDebugInfo/bin')
    parser.add_argument('--processes', type=int, default=3)
    parser.add_argument('--samples', type=int, default=31)
    parser.add_argument('--batch-pass', action='store_true', help='Also transfer only batch and pass')
    parser.add_argument('--worker', type=int, help=argparse.SUPPRESS)
    parser.add_argument('--output', type=Path, required=True)
    options = parser.parse_args()
    if options.samples < 1 or options.processes < 1:
        parser.error('positive sample and process counts required')
    options.bin = options.bin.resolve()
    selected = ROUTES if options.batch_pass else ROUTES[:-1]
    if options.worker is None:
        benchmark(options, selected)
    else:
        worker(options, selected)
