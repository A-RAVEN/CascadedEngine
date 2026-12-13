"""Nsight CLI for Vulkan TestViewportGraphs. Run outside benchmark measurements."""
import argparse
import csv
import gzip
import json
import math
import os
from pathlib import Path
import re
import sqlite3
import statistics
import subprocess

from benchmark_vulkan_pairs import PATHS, fingerprint
from profile_graph_submission import PROJECTS, ROOT, SURFACES


def tool_path(kind):
    base = Path(os.environ.get('ProgramFiles', 'C:/Program Files')) / 'NVIDIA Corporation'
    package, child = (('Nsight Systems', 'target-windows-x64/nsys.exe') if kind == 'systems' else
                      ('Nsight Graphics', 'host/windows-desktop-nomad-x64/ngfx.exe'))
    candidates = [s for s in base.glob(package + ' */' + child) if s.is_file()]
    if not candidates:
        raise FileNotFoundError(f'pass --tool for {package}')
    return max(candidates, key=lambda p: tuple(map(int, re.findall(r'\d+', str(p.relative_to(base).parts[0])))))


def capture(args):
    folder = args.output
    folder.mkdir(parents=True, exist_ok=False)
    build = args.build.resolve()
    exe = build / 'bin/GPUBackendTester.exe'
    tool = args.tool.resolve() if args.tool else tool_path(args.kind)
    env = {k: v for k, v in os.environ.items() if not k.startswith('CASCADED_')}
    env.update(CASCADED_GAME_ASSEMBLY=str(build / 'render-fixtures' / args.project / 'GameScripts.dll'),
               CASCADED_EDITOR='0', CASCADED_PIPELINE_PROBE='1', CASCADED_NSIGHT='1',
               CASCADED_TEST_VIEWPORT_PROJECT=args.project, CASCADED_TEST_VIEWPORT_PURPOSE='game',
               CASCADED_SUBMISSION_PROBE='off', CASCADED_SUBMISSION_PATH=args.path)
    env['CASCADED_SUBMISSION_WINDOW' if args.surface == 'window' else 'CASCADED_TEST_OFFSCREEN'] = '1'
    target = ['--backend', 'vulkan', '--test', 'TestViewportGraphs', '--headless', '1',
              '--report', str(folder / 'case.json')]
    if args.kind == 'systems':
        cmd = [tool, 'profile', '--trace=vulkan,vulkan-annotations,nvtx', '--sample=none',
               '--cpuctxsw=none', '--vulkan-gpu-workload=individual', '--export=sqlite',
               '--output=engine', '--show-output=true', exe, *target]
    else:
        # Use submits, including offscreen graphs with no present. Trigger after the warmup.
        per_tick = submissions(args.project, args.surface, args.path)
        cmd = [tool, '--activity', 'GPU Trace Profiler', '--exe', exe, '--dir', folder,
               '--args', subprocess.list2cmdline(target), '--start-after-submits', str(350 * per_tick),
               '--limit-to-submits', str(12 * per_tick), '--auto-export', '--output-dir', folder]
    # ngfx 2026.4.1 returns 1 after printing a successful --version banner.
    probe = subprocess.run([tool, '--version'], text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    version = probe.stdout.strip()
    if not (args.kind == 'graphics' and probe.returncode == 1 and 'Nsight Graphics CLI' in version
            and re.search(r'Version \d+\.', version)):
        probe.check_returncode()
    meta = dict(kind=args.kind, project=args.project, surface=args.surface, path=args.path, version=version,
                command=list(map(str, cmd)), sha256=fingerprint(build, args.project))
    (folder / 'capture.json').write_text(json.dumps(meta, indent=2) + '\n')
    with (folder / 'capture.log').open('wb') as stream:
        subprocess.run(cmd, cwd=folder, env=env, stdout=stream, stderr=subprocess.STDOUT, check=True, timeout=240)
    return meta


def submissions(project, surface, path):
    window = int(surface == 'window')
    return 1 + window + (2 * window + 2 * (project == 'TwoPass2D') if path == 'batch' else 0)


def graphics(folder):
    traces = list(folder.rglob('*.ngfx-gputrace'))
    if len(traces) != 1 or not traces[0].stat().st_size:
        raise ValueError('missing GPU trace')
    log = (folder / 'capture.log').read_text(errors='replace')
    if 'Succeeded to export data' not in log or 'TARGET ERROR:' in log:
        raise ValueError('Graphics capture failed, check GPU counter access and capture.log')
    metrics = {}
    for line in (folder / 'BASE/GPUTRACE_FRAME.xls').read_text().splitlines():
        name, *values = line.split('\t')
        series = []
        for value in values:
            try:
                number = float(value)
            except ValueError:
                number = math.nan
            series.append(number if math.isfinite(number) else None)
        if any(value is not None for value in series):
            metrics[name] = series
    if not any('sm__' in k and any(v and v > 0 for v in series) for k, series in metrics.items()):
        raise ValueError('no active SM metrics')
    return dict(metrics=metrics, trace=traces[0].name, clock_warning='clock locking failed' in log)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kind', choices=('systems', 'graphics'), default='systems')
    parser.add_argument('--tool', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--path', choices=PATHS, default='merged')
    parser.add_argument('--build', type=Path, default=ROOT / 'out/build/x64-relWithDebugInfo')
    parser.add_argument('--project', choices=PROJECTS, default='Mesh3D')
    parser.add_argument('--surface', choices=SURFACES, default='window')
    parser.add_argument('--analyze-only', action='store_true')
    args = parser.parse_args()
    folder = args.output = args.output.resolve()
    meta = json.loads((folder / 'capture.json').read_text()) if args.analyze_only else capture(args)
    results = systems(folder, meta) if meta['kind'] == 'systems' else graphics(folder)
    results.update({k: v for k, v in meta.items() if k != 'command'})
    (folder / 'summary.json').write_text(json.dumps(results, indent=2) + '\n')
    print('PASS', meta['kind'], meta['path'], folder / 'summary.json')


def systems(folder, meta):
    from contextlib import closing
    report = json.loads((folder / 'case.json').read_text())
    if len(report) != 1 or report[0]['name'] != 'TestViewportGraphs' or report[0]['status'] != 'pass':
        raise ValueError('tester failed')
    log = (folder / 'capture.log').read_text(errors='replace')
    # nsys may redirect the test's stdout to its own report. The tester
    # also mirrors it into test_output. Require the same hash in both if present.
    for path in (folder / 'test_output').glob('TestViewportGraphs*.log'):
        log += '\n' + path.read_text(errors='replace')
    hashes = set(re.findall(r'\[cpu-pixels\] (\d+)', log))
    if len(hashes) != 1 or re.search('VUID-|SYNC-HAZARD|Validation Error:', log):
        raise ValueError('missing capture or validation error')
    uri = (folder / 'engine.sqlite').resolve().as_uri() + '?mode=ro'
    with closing(sqlite3.connect(uri, uri=True)) as db:
        if db.execute('PRAGMA quick_check').fetchone() != ('ok',):
            raise ValueError('corrupt trace')
        result = timeline(db, folder, meta)
    return dict(result, pixels=hashes.pop())


def timeline(db, folder, meta):
    from collections import Counter, defaultdict
    from bisect import bisect_right
    strings = dict(db.execute('SELECT id,value FROM StringIds'))
    ranges = [(a, b, tid, name or strings.get(key)) for a, b, tid, name, key in db.execute(
        'SELECT start,end,globalTid,text,textId FROM NVTX_EVENTS WHERE end>start ORDER BY start')]
    ticks = [(a, b, tid) for a, b, tid, name in ranges if name == 'steady']
    if len(ticks) != 1000 or any(b > c for (_, b, _), (c, _, _) in zip(ticks, ticks[1:])):
        raise ValueError(f'expected 1000 disjoint NVTX ticks, got {len(ticks)}')
    starts = [a for a, _, _ in ticks]
    rows = [Counter(tick=b-a) for a, b, _ in ticks]

    def locate(a, b, tid):
        i = bisect_right(starts, a) - 1
        if i >= 0 and b <= ticks[i][1] and tid == ticks[i][2]:
            return rows[i]
        return None

    stages = {'main', 'presentGraph', 'idle', 'resources', 'retire', 'record', 'compile',
              'batchWait', 'dispatch', 'present', 'acquireImage'}
    # Nested spans of the same name occur across graph and backend layers.
    # Use wall-clock union within a thread, not sum-of-children.
    previous_end = {}
    for a, b, tid, name in ranges:
        row = locate(a, b, tid)
        if row is not None and name in stages:
            end = previous_end.get((tid, name), a)
            row[name] += max(0, b - max(a, end))
            previous_end[tid, name] = max(b, end)
    workloads = defaultdict(list)
    for start, end, correlation in db.execute(
            'SELECT start,end,correlationId FROM VULKAN_WORKLOAD WHERE end>=start AND textId IS NULL'):
        workloads[correlation].append((start, end))
    api = {'vkWaitForFences', 'vkQueueSubmit', 'vkQueuePresentKHR', 'vkDeviceWaitIdle', 'vkAcquireNextImageKHR'}
    for a, b, tid, key, first, last in db.execute(
            'SELECT start,end,globalTid,nameId,correlationId,endCorrelationId FROM VULKAN_API'):
        name = strings[key]
        if name not in api:
            continue
        row = locate(a, b, tid)
        if row is None:
            continue
        row[name] += b - a
        if name == 'vkWaitForFences':
            row['waits'] += 1
        if name == 'vkQueueSubmit':
            row['submits'] += 1
            # Individual command-buffer records correlate to an inclusive submit ID range.
            spans = sorted(w for k in range(first, last+1) for w in workloads[k])
            if not spans:
                raise ValueError(f'no GPU work for correlations {first}..{last}')
            row['gpuSpan'] += spans[-1][1] - spans[0][0]
            row['submitToStart'] += spans[0][0] - a
            row['gpuCommands'] += sum(y - x for x, y in spans)
            row['buffers'] += len(spans)
    expected = submissions(meta['project'], meta['surface'], meta['path'])
    for row in rows:
        if row['submits'] != expected or row['waits'] != expected or not row['main'] or not row['dispatch']:
            raise ValueError(f'incomplete Vulkan or NVTX data {row}')
        if row['buffers'] != submissions(meta['project'], meta['surface'], 'batch'):
            raise ValueError('incomplete GPU command-buffer correlation')
        if bool(row['presentGraph']) != (meta['surface'] == 'window'):
            raise ValueError('incorrect present graph count')
    labels = gpu_labels(db)
    if not any(k.startswith('main/') for k in labels):
        raise ValueError('missing main GPU pass labels')
    if meta['surface'] == 'window' and not any(k.startswith('presentGraph/') for k in labels):
        raise ValueError('missing presentation GPU pass labels')
    keys = sorted(set().union(*rows))
    with gzip.open(folder / 'timeline.csv.gz', 'wt', newline='') as f:
        out = csv.writer(f, lineterminator='\n')
        out.writerow(['frame', *keys])
        for i, row in enumerate(rows):
            out.writerow([i, *(row[key] for key in keys)])
    return dict(ticks=len(rows), gpu_labels=labels,
                median={key: statistics.median(r[key] for r in rows) for key in keys})


def gpu_labels(db):
    return dict(db.execute("SELECT s.value,count(*) FROM VULKAN_WORKLOAD m JOIN StringIds s ON s.id=m.textId GROUP BY s.value"))


if __name__ == '__main__':
    main()
