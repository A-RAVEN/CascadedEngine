"""Compare E2 and candidate managed recorders in alternating fresh TestScriptHost processes."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import platform
import statistics
import tempfile

from benchmark_graph_capacity import BINDINGS, PAIR, ROOT, percentile, run
from check_binding_upgrade import copy_runtime


SIZES = (1, 100, 1000, 10000)
ROUTES = ('Field', 'Replay', 'Batch')
STAGES = ('build', 'encode', 'submit', 'total')
GC = ('g0', 'g1', 'g2')
REPEATS = {'time': 31, 'allocation': 3}


def compare(args):
    args.output.mkdir(parents=True, exist_ok=True)
    versions = {'baseline': args.baseline.resolve(), 'candidate': args.bin.resolve()}
    config = dict(cpu=platform.processor(), os=platform.platform(), configuration=args.bin.parent.name,
                  hashes={tag: {name: hashlib.sha256((path / name).read_bytes()).hexdigest() for name in PAIR}
                          for tag, path in versions.items()},
                  processes=3, warmup=5, repeats=REPEATS,
                  units={'time': 'ns', 'allocation': 'managed bytes on recording thread'},
                  gc='process-wide collection counts during allocation samples only',
                  payload='SHA256 checked per retained sample against first sample of same group',
                  routes={'Field': 'E2 field path', 'Replay': 'viewport/scissor on batch and each draw',
                          'Batch': 'viewport/scissor on batch only'})
    (args.output / 'environment.json').write_text(json.dumps(config, indent=2) + '\n', encoding='utf8')
    payloads = {}
    with tempfile.TemporaryDirectory() as work:
        folder = Path(work)
        (folder / 'CLAUDE.md').touch()
        for sub in ('CAResources', 'CAAssets'):
            (folder / sub).mkdir()
        copy_runtime(args.bin.resolve(), folder / 'bin')
        for i in range(3):
            for version in list(versions)[::(-1 if i % 2 else 1)]:
                print(version, i, flush=True)
                rows = run(folder, versions[version], 'recorder')
                if len(rows) != len(SIZES) * len(BINDINGS) * len(ROUTES) * sum(REPEATS.values()):
                    raise ValueError(f'unexpected sample count {len(rows)}')
                with (args.output / f'{version}-{i}.csv').open('w', newline='') as f:
                    writer = csv.writer(f, lineterminator='\n')
                    writer.writerow(['draws', 'binding', 'route', 'phase', *STAGES, *GC])
                    for row in rows:
                        key = (row['count'], BINDINGS[row['binding']], row['route'])
                        digest = (row['length'], row['sha256'])
                        if digest[0] < 1 or len(digest[1]) != 64 or payloads.setdefault(key, digest) != digest:
                            raise ValueError(f'{version} process {i} payload mismatch for {key}')
                        writer.writerow([*key, row['phase'], *(row[k] for k in (*STAGES, *GC))])
    with (args.output / 'payloads.csv').open('w', newline='') as f:
        writer = csv.writer(f, lineterminator='\n')
        writer.writerow(['draws', 'binding', 'route', 'length', 'sha256'])
        for key, digest in sorted(payloads.items()):
            writer.writerow([*key, *digest])


def summarize(folder):
    with (folder / 'payloads.csv').open(newline='') as f:
        sizes = {(int(r['draws']), r['binding'], r['route']): int(r['length']) for r in csv.DictReader(f)}
    with (folder / 'summary.csv').open('w', newline='') as dest:
        writer = csv.writer(dest, lineterminator='\n')
        writer.writerow(['version', 'draws', 'binding', 'route', 'length', 'phase',
                         'run0', 'run1', 'run2', 'median', 'p95',
                         *(col for k in STAGES[:-1] for col in (k, k + 'P95')), *GC])
        for version in ('baseline', 'candidate'):
            runs = []
            for i in range(3):
                groups = {}
                with (folder / f'{version}-{i}.csv').open(newline='') as f:
                    for row in csv.DictReader(f):
                        key = (int(row['draws']), row['binding'], row['route'], row['phase'])
                        groups.setdefault(key, []).append(row)
                runs.append(groups)
            for count in SIZES:
                for binding in BINDINGS:
                    for route in ROUTES:
                        for phase, repeats in REPEATS.items():
                            key = (count, binding, route, phase)
                            parts = [groups[key] for groups in runs]
                            if any(len(part) != repeats for part in parts):
                                raise ValueError(f'wrong number of samples for {key}')
                            medians = [statistics.median(int(r['total']) for r in part) for part in parts]
                            rows = sum(parts, [])
                            stats = []
                            for stage in ('total', *STAGES[:-1]):
                                values = [int(r[stage]) for r in rows]
                                stats.extend([statistics.median(values), percentile(values)])
                            gc = [sum(int(r[k]) for r in rows) for k in GC] if phase == 'allocation' else [''] * 3
                            writer.writerow([version, count, binding, route, sizes[key[:3]], phase,
                                             *medians, *stats, *gc])
                            if count == 10000:
                                print(version, binding, route, phase, *stats[:2])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bin', type=Path, default=ROOT / 'out/build/x64-relWithDebugInfo/bin')
    parser.add_argument('--baseline', type=Path, help='E2 bin with matching benchmark and both DLLs')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--summarize-only', action='store_true')
    options = parser.parse_args()
    if not options.summarize_only:
        if not options.baseline:
            parser.error('--baseline is required for a comparison')
        compare(options)
    summarize(options.output)
