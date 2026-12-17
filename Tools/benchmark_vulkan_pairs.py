"""Interleaved single-binary Vulkan benchmark. See Tools/SubmissionProfiling.md."""
import argparse
from contextlib import contextmanager
import csv
import gzip
import hashlib
import json
import math
from pathlib import Path
import platform
import random
import shutil
import statistics
import subprocess
import threading
import time

from profile_graph_submission import FRAMES, PROJECTS, SURFACES, ROOT, analyze, capture

SCHEDULE = ['first'] + ['warmup'] * 300 + ['steady'] * 1000 + FRAMES[FRAMES.index('capture'):]
PATHS = ('batch', 'merged')
QUANTILES = (50, 95, 99)
GPU = 'timestamp,name,driver_version,pstate,clocks.gr,clocks.mem,temperature.gpu,power.draw,utilization.gpu'


def fingerprint(build, project):
    files = [build / 'bin' / f for f in ('GPUBackendTester.exe', 'VulkanRenderBackend.dll', 'Scripting.Managed.dll')]
    files.append(build / 'render-fixtures' / project / 'GameScripts.dll')
    return {f.name: hashlib.sha256(f.read_bytes()).hexdigest() for f in files}


@contextmanager
def telemetry(folder):
    """Keep sampling outside the render thread. Missing hardware counters stay missing."""
    try:
        import psutil
    except ImportError:
        psutil = None
    stop = threading.Event()

    def monitor():
        with (folder / 'cpu.csv').open('w', newline='') as f:
            writer = csv.writer(f, lineterminator='\n')
            writer.writerow(['unix_ns', 'system_cpu_percent', 'os_cpu_mhz', 'ac'])
            while not stop.wait(1):
                freq = psutil.cpu_freq()
                battery = psutil.sensors_battery()
                writer.writerow([time.time_ns(), psutil.cpu_percent(), freq.current if freq else '',
                                 battery.power_plugged if battery else ''])

    thread = threading.Thread(target=monitor) if psutil else None
    with (folder / 'gpu.csv').open('w') as f:
        proc = subprocess.Popen(['nvidia-smi', '--query-gpu=' + GPU, '--format=csv', '-lms', '1000'],
                                stdout=f) if shutil.which('nvidia-smi') else None
        if thread:
            thread.start()
        try:
            yield
        finally:
            stop.set()
            if thread:
                thread.join()
            if proc:
                proc.terminate()
                proc.wait()


def quantile(ordered, q):
    return ordered[math.ceil(q * len(ordered) / 100) - 1]


def paired(a, b):
    """Resample independent process pairs, preserving all A/B associations."""
    deltas = [100 * (y / x - 1) for x, y in zip(a, b, strict=True)]
    rng = random.Random(314159)
    boot = sorted(statistics.median(rng.choices(deltas, k=len(deltas))) for _ in range(10000))
    return dict(batch_ms=statistics.median(a) / 1e6, merged_ms=statistics.median(b) / 1e6,
                delta_pct=statistics.median(deltas), ci95_pct=[quantile(boot, q) for q in (2.5, 97.5)])


def measure(build, logs, project, surface, trial, path):
    start = time.time_ns()
    pixels, resize, events = capture(build, logs, 'vulkan', project, surface, 'off', trial, path=path)
    samples, checks = [], set()
    for kind, times, counts, calls in analyze(events, 'vulkan', surface, 'off', SCHEDULE, automatic_idle=False):
        if kind == 'steady':
            samples.append(times['tick'])
        if calls:
            checks.add((counts['dispatch'], counts['batchWait'], counts['present'], counts['idle'],
                        counts['deferredDispatch']))
    if len(samples) != 1000 or len(checks) != 1:
        raise ValueError(f'inconsistent samples or audits {checks}')
    submits, waits, presents, idle, deferred = checks.pop()
    if submits != waits + deferred or presents != int(surface == 'window') or idle != presents:
        raise ValueError('invalid wait or presentation count')
    ordered = sorted(samples)
    return dict(trial=trial, path=path, start_ns=start, end_ns=time.time_ns(), pixels=pixels,
                resize=resize, submits=submits, waits=waits, deferredDispatch=deferred, presents=presents, idle=idle,
                **{f'p{q}': quantile(ordered, q) for q in QUANTILES}), samples


def verify(rows, project, surface):
    if len({(r['pixels'], r['resize'], r['idle']) for r in rows}) != 1:
        raise ValueError('pixels, resize or idle mismatch')
    # Stable audit counts measured before G2. A single-batch scene is a negative control.
    for r in rows:
        expected = 1 + int(surface == 'window')
        if r['path'] == 'batch':
            expected += (2 if project == 'TwoPass2D' else 0) + 2 * int(surface == 'window')
        if r['submits'] != expected:
            raise ValueError(f'wrong submission path: {r}')


def replay(folder):
    """Recompute quantiles and intervals from saved ticks without a GPU."""
    result = json.loads((folder / 'summary.json').read_text())
    with (folder / 'pairs.csv').open(newline='') as f:
        rows = list(csv.DictReader(f))
    pairs = result['pairs']
    if pairs < 10 or pairs % 2 or len(rows) != 2 * pairs:
        raise ValueError('invalid trial count')
    with gzip.open(folder / 'ticks.csv.gz', 'rt', newline='') as f:
        data = csv.DictReader(f)
        for index, row in enumerate(rows):
            trial = index // 2
            path = PATHS[(trial + index) % 2]
            if (row['trial'], row['path']) != (str(trial), path):
                raise ValueError('unbalanced order')
            for key in ('submits', 'waits', 'presents', 'idle'):
                row[key] = int(row[key])
            deferred = int(row.get('deferredDispatch', 0))  # pre-H6 samples are synchronous
            if (min(row['waits'], deferred) < 0 or row['submits'] != row['waits'] + deferred
                    or row['presents'] != int(result['surface'] == 'window')
                    or (not row['idle'] if result.get('automaticIdle', True) else row['idle'] != row['presents'])):
                raise ValueError('incorrect audit')
            ticks = []
            for frame in range(1000):
                sample = next(data, None)
                if not sample or (sample['trial'], sample['path'], sample['frame']) != (str(trial), path, str(frame)):
                    raise ValueError('missing or reordered ticks')
                ticks.append(int(sample['tick_ns']))
            ticks.sort()
            if ticks[0] <= 0 or any(quantile(ticks, q) != int(row[f'p{q}']) for q in QUANTILES):
                raise ValueError('quantile mismatch')
        if next(data, None) is not None:
            raise ValueError('unexpected extra ticks')
    verify(rows, result['project'], result['surface'])
    for q in QUANTILES:
        key = f'p{q}'
        actual = paired(*[[int(r[key]) for r in rows if r['path'] == path] for path in PATHS])
        if result[key] != actual:
            raise ValueError(f'{key} interval mismatch')
    print('PASS', result['project'], result['surface'], len(rows) * 1000, 'ticks')


def benchmark(args):
    folder = args.output.resolve()
    folder.mkdir(parents=True, exist_ok=False)
    logs = folder / 'logs'
    logs.mkdir()
    build = args.build.resolve()
    rows = []
    hashes = fingerprint(build, args.project)
    with telemetry(folder), gzip.open(folder / 'ticks.csv.gz', 'wt', newline='') as f:
        writer = csv.writer(f, lineterminator='\n')
        writer.writerow(['trial', 'path', 'frame', 'tick_ns'])
        for trial in range(args.pairs):
            for path in (PATHS[::-1] if trial % 2 else PATHS):
                row, samples = measure(build, logs, args.project, args.surface, trial, path)
                rows.append(row)
                writer.writerows((trial, path, i, t) for i, t in enumerate(samples))
            verify(rows, args.project, args.surface)
            if hashes != fingerprint(build, args.project):
                raise ValueError('binary changed during benchmark')
    with (folder / 'pairs.csv').open('w', newline='') as f:
        audit = csv.DictWriter(f, list(rows[0]), lineterminator='\n')
        audit.writeheader()
        audit.writerows(rows)
    result = dict(project=args.project, surface=args.surface, pairs=args.pairs, warmup=300, frames=1000, automaticIdle=False,
                  os=platform.platform(), cpu=platform.processor(), sha256=hashes,
                  cpu_samples=(folder / 'cpu.csv').is_file(), gpu_samples=(folder / 'gpu.csv').stat().st_size > 0)
    for q in QUANTILES:
        key = f'p{q}'
        result[key] = paired(*[[r[key] for r in rows if r['path'] == path] for path in PATHS])
        print(key, result[key])
    (folder / 'summary.json').write_text(json.dumps(result, indent=2) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, default=ROOT / 'out/build/x64-relWithDebugInfo')
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--replay', action='store_true', help='verify existing --output without launching the engine')
    parser.add_argument('--project', choices=PROJECTS, default='Mesh3D')
    parser.add_argument('--surface', choices=SURFACES, default='window')
    parser.add_argument('--pairs', type=int, default=10)
    args = parser.parse_args()
    if args.pairs < 10 or args.pairs % 2:
        parser.error('use an even number of pairs >= 10')
    if args.replay:
        replay(args.output)
    else:
        benchmark(args)
