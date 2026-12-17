"""Compare Vulkan graph submissions in alternating blocks inside the same process."""
import argparse
import csv
import gzip
import json
from pathlib import Path
import time

from benchmark_vulkan_pairs import PATHS, QUANTILES, SCHEDULE, fingerprint, paired, quantile, telemetry
from profile_graph_submission import ROOT, SURFACES, analyze, capture

BLOCKS = 80
LENGTH = 25
WARMUP_END = SCHEDULE.index('steady')


def order(trial):
    a, b = PATHS if trial % 2 == 0 else PATHS[::-1]
    return [a, b, b, a] * (BLOCKS // 4)


def plan(trial):
    ticks = [kind for name in order(trial) for kind in ['blockAudit'] + [name + 'Tick'] * LENGTH]
    return SCHEDULE[:WARMUP_END] + ticks + SCHEDULE[SCHEDULE.index('capture'):]


def check_block(surface, trial, block, path, counts, deferred=0, *, automatic_idle=True):
    if order(trial)[block] != path:
        raise ValueError(f'wrong path at {trial}/{block}')
    window = int(surface == 'window')
    expected = (4 if path == 'batch' else 2) if window else 1
    if not 0 <= deferred <= expected or counts != (expected, expected - deferred, window, int(automatic_idle) + window):
        raise ValueError(f'{surface} {trial}/{block}: {path} got {counts}')


def collect(build, folder, processes):
    folder.mkdir(parents=True, exist_ok=False)
    logs = folder / 'logs'
    logs.mkdir()
    hashes = fingerprint(build, 'Mesh3D')
    with telemetry(folder), gzip.open(folder / 'blocks.csv.gz', 'wt', newline='') as f:
        writer = csv.writer(f, lineterminator='\n')
        writer.writerow(['surface', 'trial', 'block', 'path', 'dispatch', 'batchWait', 'present', 'idle',
                         'deferredDispatch', 'pixels', 'resize', 'processStartNs', *[f'tick{i}Ns' for i in range(LENGTH)]])
        for trial in range(processes):
            for surface in (SURFACES if trial % 2 == 0 else SURFACES[::-1]):
                start = time.time_ns()
                pixels, resize, events = capture(build, logs, 'vulkan', 'Mesh3D', surface, 'off', trial,
                                                  path=order(trial)[0], interleave=True)
                frames = list(analyze(events, 'vulkan', surface, 'off', plan(trial), automatic_idle=False))
                for block, path in enumerate(order(trial)):
                    i = WARMUP_END + block * (1 + LENGTH)
                    audit = frames[i][2]
                    counts = tuple(audit[key] for key in ('dispatch', 'batchWait', 'present', 'idle'))
                    deferred = audit['deferredDispatch']
                    check_block(surface, trial, block, path, counts, deferred, automatic_idle=False)
                    durations = [frame[1]['tick'] for frame in frames[i+1:i+1+LENGTH]]
                    writer.writerow([surface, trial, block, path, *counts, deferred, pixels, resize, start, *durations])
                f.flush()
                if fingerprint(build, 'Mesh3D') != hashes:
                    raise ValueError('binaries changed')
    (folder / 'environment.json').write_text(json.dumps(dict(sha256=hashes, processes=processes,
        project='Mesh3D', block_length=LENGTH, blocks=BLOCKS, units='ns', automaticIdle=False), indent=2) + '\n')


def summarize(folder):
    env = json.loads((folder / 'environment.json').read_text())
    n = env['processes']
    if n < 10 or n % 2 or env['block_length'] != LENGTH or env['blocks'] != BLOCKS:
        raise ValueError('wrong experiment design')
    groups = {}
    pixels = {}
    seen = set()
    with gzip.open(folder / 'blocks.csv.gz', 'rt', newline='') as f:
        for row in csv.DictReader(f):
            surface, trial = row['surface'], int(row['trial'])
            block, path = int(row['block']), row['path']
            key = surface, trial, block
            if (surface not in SURFACES or trial not in range(n) or block not in range(BLOCKS) or key in seen
                    or None in row or not row['pixels'] or row['resize'] != '240x240'):
                raise ValueError(f'invalid or duplicate block {key}')
            seen.add(key)
            if pixels.setdefault(surface, row['pixels']) != row['pixels']:
                raise ValueError('pixel mismatch across starting paths')
            counts = tuple(int(row[k]) for k in ('dispatch', 'batchWait', 'present', 'idle'))
            check_block(surface, trial, block, path, counts, int(row.get('deferredDispatch', 0)),
                        automatic_idle=env.get('automaticIdle', True))
            values = [int(row[f'tick{i}Ns']) for i in range(LENGTH)]
            if min(values) <= 0:
                raise ValueError('invalid tick')
            groups.setdefault((surface, trial, path), []).extend(values)
    if len(seen) != len(SURFACES) * n * BLOCKS:
        raise ValueError('incomplete block data')
    report = {}
    for surface in SURFACES:
        outcome = report[surface] = dict(pixels=pixels[surface], processes=n)
        for q in QUANTILES:
            a, b = [[quantile(sorted(groups[surface, i, path]), q) for i in range(n)] for path in PATHS]
            outcome[f'p{q}'] = dict(paired(a, b), batch_ns=a, merged_ns=b,
                                    merged_faster=sum(x > y for x, y in zip(a, b)))
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--build', type=Path, default=ROOT / 'out/build/x64-relWithDebugInfo')
    parser.add_argument('--processes', type=int, default=10)
    parser.add_argument('--replay', action='store_true')
    args = parser.parse_args()
    folder = args.output.resolve()
    if args.processes < 10 or args.processes % 2:
        parser.error('use an even number of processes >= 10 per surface')
    if not args.replay:
        collect(args.build.resolve(), folder, args.processes)
    report = summarize(folder)
    output = folder / 'summary.json'
    if args.replay:
        if report != json.loads(output.read_text()):
            raise ValueError('summary differs from block data')
    else:
        output.write_text(json.dumps(report, indent=2) + '\n')
    for surface, outcome in report.items():
        for q in QUANTILES:
            stats = outcome[f'p{q}']
            print(surface, q, round(stats['delta_pct'], 2), [round(x, 2) for x in stats['ci95_pct']])


if __name__ == '__main__':
    main()
