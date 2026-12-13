"""Compare GPUGraph native construction and pre-encoded field/GPR2 submission."""
import argparse
import csv
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import shutil
import statistics
import subprocess
import tempfile

from check_binding_upgrade import copy_runtime

ROOT = Path(__file__).resolve().parents[2]
SIZES = (0, 1, 100, 1000, 10000)
BINDINGS = ('empty', 'shared', 'distinct')
STAGES = ('build', 'batch', 'rast', 'cleanup')


PAIR = ('CSharpHost.dll', 'Scripting.Managed.dll')


def run(folder, binary, mode):
    for name in PAIR:
        shutil.copyfile(binary / name, folder / 'bin' / name)
    env = {k: v for k, v in os.environ.items() if not k.startswith('CASCADED_')}
    output = folder / 'results.json'
    report = folder / 'test.json'
    for path in (output, report):
        path.unlink(missing_ok=True)
    env.update(CASCADED_GRAPH_BENCHMARK=str(output), CASCADED_GRAPH_CAPACITY=mode, CASCADED_EDITOR='0')
    proc = subprocess.run([folder / 'bin/GPUBackendTester.exe', '--test', 'TestScriptHost',
                           '--suite', 'quiet', '--backend', 'vulkan', '--headless', '2', '--report', report],
                          cwd=folder, env=env, capture_output=True, timeout=900)
    status = json.loads(report.read_text('utf8')) if report.exists() else []
    if proc.returncode or not output.exists() or [(r['name'], r['status']) for r in status] != [('TestScriptHost', 'pass')]:
        log = folder / 'test_output/TestScriptHost.log'
        details = proc.stdout + proc.stderr + (log.read_bytes() if log.exists() else b'')
        raise RuntimeError(f'{mode} exit={proc.returncode}\n' + details.decode('utf8', 'replace')[-2400:])
    return json.loads(output.read_text('utf8'))


def percentile(values):
    return sorted(values)[math.ceil(.95 * len(values)) - 1]


def compare(args):
    args.output.mkdir(parents=True, exist_ok=True)
    versions = {'baseline': args.baseline.resolve(), 'candidate': args.bin.resolve()}
    config = dict(cpu=platform.processor(), os=platform.platform(), configuration=args.bin.parent.name,
                  hashes={tag: {name: hashlib.sha256((path / name).read_bytes()).hexdigest() for name in PAIR}
                          for tag, path in versions.items()},
                  unit='ns', processes=3, warmup=5, samples=31)
    (args.output / 'environment.json').write_text(json.dumps(config, indent=2) + '\n', encoding='utf8')
    capacity = None
    with tempfile.TemporaryDirectory() as work:
        folder = Path(work)
        (folder / 'CLAUDE.md').touch()
        for sub in ('CAResources', 'CAAssets'):
            (folder / sub).mkdir()
        copy_runtime(args.bin.resolve(), folder / 'bin')
        for i in range(3):
            for mode in list(versions)[::(-1 if i % 2 else 1)]:
                print(mode, i, flush=True)
                records = run(folder, versions[mode], mode)
                probes = [row for row in records if 'hint' in row]
                if mode == 'candidate':
                    if len(probes) != 4 * len(SIZES) or (capacity and probes != capacity):
                        raise ValueError('Inconsistent growth probes')
                    capacity = probes
                    (args.output / 'growth.json').write_text(json.dumps(probes, indent=1) + '\n', encoding='utf8')
                with (args.output / f'{mode}-{i}.csv').open('w', newline='') as f:
                    writer = csv.writer(f, lineterminator='\n')
                    writer.writerow(['draws', 'binding', 'route', 'elapsed', *STAGES])
                    for r in records:
                        if 'elapsed' in r:
                            writer.writerow([r['count'], BINDINGS[r['binding']], r['route'], r['elapsed'],
                                             *(r['stages'] or [''] * 4)])


def summarize(folder):
    with (folder / 'summary.csv').open('w', newline='') as dest:
        writer = csv.writer(dest, lineterminator='\n')
        writer.writerow(['version', 'draws', 'binding', 'route', 'run0', 'run1', 'run2', 'median', 'p95', *STAGES])
        for mode in ('baseline', 'candidate'):
            runs = []
            for i in range(3):
                with (folder / f'{mode}-{i}.csv').open() as f:
                    runs.append(list(csv.DictReader(f)))
            routes = ['Field', 'Replay']
            if mode == 'candidate':
                routes += ['Native', 'Reserved', 'Estimate', 'Scan']
            for count in SIZES:
                for binding in BINDINGS:
                    for route in routes:
                        parts = [[r for r in run if (int(r['draws']), r['binding'], r['route']) ==
                                  (count, binding, route)] for run in runs]
                        if any(len(part) != 31 for part in parts):
                            raise ValueError((mode, count, binding, route))
                        medians = [statistics.median(int(r['elapsed']) for r in part) for part in parts]
                        rows = sum(parts, [])
                        times = [int(r['elapsed']) for r in rows]
                        stages = [statistics.median(int(r[k]) for r in rows) if rows[0][k] else '' for k in STAGES]
                        writer.writerow([mode, count, binding, route, *medians, statistics.median(times),
                                         percentile(times), *stages])
                        if count == 10000:
                            print(mode, binding, route, statistics.median(times), percentile(times))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bin', type=Path, default=ROOT / 'out/build/x64-relWithDebugInfo/bin')
    parser.add_argument('--baseline', type=Path, help='Earlier bin containing the matching native and managed benchmark pair')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--summarize-only', action='store_true')
    options = parser.parse_args()
    if not options.summarize_only:
        if not options.baseline:
            parser.error('--baseline is required for a comparison')
        compare(options)
    summarize(options.output)
