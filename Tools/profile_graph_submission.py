"""CPU-only game viewport probe. Run from repo root after building --render-fixtures."""
import argparse
from collections import Counter, defaultdict
import csv
import gzip
import hashlib
import itertools
import json
import math
import os
from pathlib import Path
import platform
import re
import statistics

from check_viewport_graphs import BACKENDS, ROOT, run

PROJECTS = ('Clear', 'TwoPass2D', 'Mesh3D')
SURFACES = ('offscreen', 'window')
ROLES = ('main', 'initialization', 'upload', 'presentGraph', 'idle')
PAIRS = ['pairedOn', 'pairedOff', 'pairedOff', 'pairedOn'] * 16
FRAMES = ['first'] + ['warmup'] * 5 + ['steady'] * 31 + ['capture', 'audit'] + PAIRS + ['resize', 'settle']
REQUIRED = {'validate', 'slot', 'slotAcquire', 'setup', 'executor', 'compile',
            'resources', 'record', 'submit', 'dispatch', 'retire', 'release'}
OPTIONAL = {'backendContext', 'deferredSubmit', 'contextWait', 'drainWait', 'presentFenceWait', 'aliasBoundary', 'allocatorReset', 'fenceRebuild', 'resizeWait', 'slotWait', 'batchWait', 'acquireImage', 'present', 'queueWait', 'idleWait'}


def capture(build, results, backend, project, surface, mode, trial, *, path=None, interleave=False):
    tag = f'{backend}-{project}-{surface}-{trial}-{mode}'
    env = {k: v for k, v in os.environ.items() if not k.startswith('CASCADED_')}
    env.update(CASCADED_GAME_ASSEMBLY=str(build / 'render-fixtures' / project / 'GameScripts.dll'),
               CASCADED_EDITOR='0', CASCADED_PIPELINE_PROBE='1',
               CASCADED_TEST_VIEWPORT_PROJECT=project, CASCADED_TEST_VIEWPORT_PURPOSE='game',
               CASCADED_SUBMISSION_PROBE=mode)
    if path:
        tag += '-' + path
        env['CASCADED_SUBMISSION_PATH'] = path
    if interleave:
        env['CASCADED_SUBMISSION_INTERLEAVE'] = '1'
    if surface == 'window':
        env['CASCADED_SUBMISSION_WINDOW'] = '1'
    else:
        env['CASCADED_TEST_OFFSCREEN'] = '1'
    log = run(build / 'bin/GPUBackendTester.exe', results, tag, backend, 'TestViewportGraphs', env)
    pixels = re.findall(r'\[cpu-pixels\] (\d+)', log)
    if len(pixels) != 1:
        raise ValueError(f'{tag}: missing or duplicate pixel hash')
    events = re.findall(r'\[cpu-event\] (\d+),(\d+),(\w+),(\d+),(\d+)', log)
    if not events:
        raise ValueError(f'{tag}: no CPU trace')
    print(tag, pixels[0], len(events), flush=True)
    resize = re.findall(r'\[cpu-resize\] (\d+x\d+) 240x240', log)
    if len(resize) != 1 or resize[0] not in ('320x240', '240x240'):
        raise ValueError(f'{tag}: missing resize data')
    return pixels[0], resize[0], events


def exclusive(start, end, thread, spans):
    """Partition at all edges. Innermost interval wins on the owner thread.
    Worker work is a separate union per thread and never added to wall time.
    """
    edges = {start, end}
    for _, _, a, b in spans:
        if not start <= a <= b <= end:
            raise ValueError('span outside submission')
        edges.update((a, b))
    totals = Counter()
    edges = sorted(edges)
    for a, b in zip(edges, edges[1:]):
        active = [(y - x, name) for tid, name, x, y in spans if tid == thread and x <= a and y >= b]
        workers = {tid for tid, _, x, y in spans if tid != thread and x <= a and y >= b}
        totals[min(active)[1] if active else 'unclassified'] += b - a
        if workers:
            totals['workerWork'] += len(workers) * (b - a)
            totals['workerWall'] += b - a
    return totals


def check_stages(role, backend, names):
    required = set(REQUIRED) if role != 'idle' else set()
    if role == 'presentGraph':
        required.add('present')
        if backend == 'vulkan':
            required.add('acquireImage')
    if backend == 'vulkan' and role != 'idle':
        if 'deferredSubmit' in names:
            required.add('backendContext')
            if 'batchWait' in names:
                raise ValueError(f'{role}: deferred graph waited on a batch')
        else:
            required.add('batchWait')
    if backend == 'd3d12' and role != 'idle':
        required.add('allocatorReset')
    missing = required - names
    if missing or names - REQUIRED - OPTIONAL:
        raise ValueError(f'{role}: missing {sorted(missing)}, unknown {sorted(names - REQUIRED - OPTIONAL)}')


def check_merged(role, counts):
    # Old traces have only batchWait. New traces prove retention in the backend
    # after submission and explicit sync remains valid on fallback devices.
    if counts['dispatch'] != 1 or counts['batchWait'] + counts['deferredSubmit'] != 1:
        raise ValueError(f'{role}: expected one dispatch and one completion mode, got {counts}')


def self_test():
    for mode in ('batchWait', 'deferredSubmit'):
        check_merged('main', Counter(dispatch=1, **{mode: 1}))
        check_stages('main', 'vulkan', REQUIRED | {mode, 'backendContext'})
    for bad in (Counter(dispatch=1), Counter(dispatch=1, batchWait=1, deferredSubmit=1),
                Counter(dispatch=2, deferredSubmit=1)):
        try:
            check_merged('main', bad)
        except ValueError:
            continue
        raise AssertionError(f'invalid merged graph accepted: {bad}')
    mixed = [(1, 'record', 0, 8), (1, 'slotWait', 2, 5), (2, 'upload', 1, 9), (3, 'record', 3, 7)]
    values = exclusive(0, 10, 1, mixed)
    if values != dict(record=5, slotWait=3, unclassified=2, workerWork=12, workerWall=8):
        raise AssertionError(values)
    try:
        check_stages('main', 'd3d12', REQUIRED - {'record'})
    except ValueError as exc:
        if 'record' not in str(exc):
            raise
    else:
        raise AssertionError('missing recording accepted')
    # Exercise the end-to-end parser with a deliberately dropped root event.
    events = [(i, 1, kind, i * 10, i * 10 + 8) for i, kind in enumerate(FRAMES)]
    events.insert(0, (0, 1, 'validate', 0, 1))
    try:
        list(analyze(events, 'vulkan', 'offscreen', 'on'))
    except ValueError as exc:
        if 'unfinished submission' not in str(exc):
            raise
    else:
        raise AssertionError('orphaned stage accepted')
    reused = [(1, name, i, i+1) for i, name in enumerate(['main', 'idle', 'upload', 'idle', 'main'])]
    startup_roles(reused)
    if [r[1] for r in reused] != ['initialization', 'idle', 'upload', 'idle', 'main']:
        raise AssertionError('startup address reuse')
    print('PASS overlapping intervals, missing event rejection, startup address reuse')


def startup_roles(spans):
    # Mesh3D uploads its geometry before submitting the Game graph. A retired
    # initialization graph can reuse the exact same NativeSelf address. Keep
    # the last match after upload, and never coalesce two steady submissions.
    roles = [(i, name) for i, (_, name, _, _) in enumerate(spans) if name in ROLES and name != 'idle']
    if [name for _, name in roles] in (['main', 'upload', 'main'],
                                       ['main', 'upload', 'main', 'presentGraph']):
        index = roles[0][0]
        tid, _, a, b = spans[index]
        spans[index] = (tid, 'initialization', a, b)


def analyze(events, backend, surface, mode, schedule=FRAMES, verify_merged=False, *, automatic_idle=True):
    frames = defaultdict(list)
    for frame, thread, name, a, b in events:
        frames[int(frame)].append((int(thread), name, int(a), int(b)))
    if sorted(frames) != list(range(len(schedule))):
        raise ValueError('missing or extra frame')
    for frame, kind in enumerate(schedule):
        spans = frames[frame]
        thread, label, start, end = spans.pop()
        if label != kind or end <= start:
            raise ValueError(f'invalid {kind} frame {frame}')
        if kind == 'first':
            startup_roles(spans)
        values = Counter(tick=end - start)
        counts = Counter()
        calls = []
        pending = []
        cursor = start
        for tid, role, a, b in spans:
            if role not in ROLES:
                pending.append((tid, role, a, b))
                continue
            if tid != thread or not cursor <= a <= b <= end:
                raise ValueError('out-of-order root')
            cursor = b
            names = Counter(event[1] for event in pending)
            check_stages(role, backend, set(names))
            if verify_merged and backend == 'vulkan' and role != 'idle':
                check_merged(role, names)
            parts = exclusive(a, b, tid, pending)
            if role == 'idle':
                parts['idleOther'] = parts.pop('unclassified', 0)
            counts[role] += 1
            counts.update(names)
            if names['deferredSubmit']:
                if names['deferredSubmit'] != 1 or not names['dispatch'] or names['batchWait']:
                    raise ValueError(f'{role}: inconsistent deferred completion {names}')
                counts['deferredDispatch'] += names['dispatch']
            values[role] += b - a
            values['backendWall'] += b - a
            for key, duration in parts.items():
                values[role + '.' + key] += duration
                values['all.' + key] += duration
            calls.append((len(calls), role, tid, a, b, parts))
            pending = []
        if pending:
            raise ValueError(f'frame {frame}: unfinished submission')
        if kind in ('pairedOn', 'audit', 'blockAudit') or (mode == 'on' and kind != 'pairedOff'):
            # Historical captures waited after each automatic graph. New captures
            # wait only for setup, resizing and the explicit presentation path.
            window = surface == 'window'
            expected_idle = int(window)
            if kind == 'first':
                # Only the 2D window paths allocate a separate staging target.
                expected_idle += 1 + counts['upload'] + int(window and not counts['initialization'])
            elif kind == 'resize':
                expected_idle += 1 + int(window)
            valid_idle = counts['idle'] > 0 if automatic_idle else counts['idle'] == expected_idle
            if counts['main'] != 1 or counts['presentGraph'] != int(window) or not valid_idle:
                raise ValueError(f'frame {frame}: unexpected graph counts {counts}')
            values['outsideBackend'] = values['tick'] - values['backendWall']
        elif calls:
            raise ValueError('probe active on control')
        yield kind, values, counts, calls


def profile(args):
    args.output.mkdir(parents=True, exist_ok=True)
    results = args.output / 'logs'
    results.mkdir(exist_ok=True)
    binary = args.build / 'bin'
    hashes = {name: hashlib.sha256((binary / name).read_bytes()).hexdigest() for name in
              ('GPUBackendTester.exe', 'VulkanRenderBackend.dll', 'D3D12RenderBackend.dll', 'Scripting.Managed.dll')}
    metadata = dict(cpu=platform.processor(), os=platform.platform(), configuration=args.build.name,
                    sha256=hashes, viewport='Game', units='ns', gpuTiming=None, frames=FRAMES, automaticIdle=False)
    (args.output / 'environment.json').write_text(json.dumps(metadata, indent=2) + '\n', encoding='utf8')
    with gzip.open(args.output / 'raw.csv.gz', 'wt', newline='') as dest:
        writer = csv.writer(dest, lineterminator='\n')
        writer.writerow('backend project surface trial mode pixels resize frame thread name start end'.split())
        scenarios = list(itertools.product([args.backend] if args.backend else BACKENDS,
                                           [args.project] if args.project else PROJECTS,
                                           [args.surface] if args.surface else SURFACES))
        for i in range(args.runs):
            for scenario in scenarios:
                for mode in (('on', 'off') if i % 2 else ('off', 'on')):
                    pixels, resize, events = capture(args.build, results, *scenario, mode, i)
                    writer.writerows([*scenario, i, mode, pixels, resize, *event] for event in events)
                    list(analyze(events, scenario[0], scenario[2], mode, verify_merged=args.verify_merged,
                                 automatic_idle=False))


def summarize(folder, runs):
    metadata = json.loads((folder / 'environment.json').read_text(encoding='utf8'))
    groups = defaultdict(list)
    with gzip.open(folder / 'raw.csv.gz', 'rt', newline='') as src:
        reader = csv.reader(src)
        next(reader)
        for row in reader:
            groups[tuple(row[:7])].append(row[7:])
    if not groups:
        raise ValueError('no samples')
    for scenario in {key[:3] for key in groups}:
        trials = [key[3:5] for key in groups if key[:3] == scenario]
        expected = list(itertools.product(map(str, range(runs)), ('on', 'off')))
        if sorted(trials) != sorted(expected):
            raise ValueError(f'{scenario}: unpaired runs')
    stats = defaultdict(lambda: defaultdict(list))
    audits = {}
    paired = defaultdict(list)
    with (folder / 'checks.csv').open('w', newline='') as dest, gzip.open(
            folder / 'calls.csv.gz', 'wt', newline='') as stream:
        call_writer = csv.writer(stream, lineterminator='\n')
        stages = sorted(REQUIRED | OPTIONAL | {'idleOther', 'unclassified', 'workerWork', 'workerWall'})
        call_writer.writerow(['backend', 'project', 'surface', 'trial', 'mode', 'frame', 'kind', 'thread',
                              'call', 'role', 'start', 'end', *stages])
        out = csv.writer(dest, lineterminator='\n')
        columns = sorted(REQUIRED | OPTIONAL | set(ROLES) | {'gpuQuery'})
        fixed_columns = [col for col in columns if col not in ('idleWait', 'slotWait', 'contextWait', 'drainWait', 'aliasBoundary', 'presentFenceWait')]
        out.writerow(['backend', 'project', 'surface', 'trial', 'mode', 'pixels', 'resize', *columns])
        for (backend, project, surface, trial, mode, pixels, resize), events in groups.items():
            scenario = (backend, project, surface)
            frames = list(analyze(events, backend, surface, mode, automatic_idle=metadata.get('automaticIdle', True)))
            controls = [(kind, values['tick']) for kind, values, _, _ in frames if kind in PAIRS]
            for i in range(0, len(controls), 2):
                pair = dict(controls[i:i+2])
                paired[scenario].append((trial, mode, pair['pairedOff'], pair['pairedOn']))
            for frame, (kind, values, counts, calls) in enumerate(frames):
                for index, role, tid, start, end, parts in calls:
                    call_writer.writerow([*scenario, trial, mode, frame, kind, tid, index, role, start, end,
                                          *(parts.get(stage, '') for stage in stages)])
            for kind, values, counts, calls in sorted(frames, key=lambda row: row[0] != 'audit'):
                if kind == 'audit':
                    signature = (pixels, tuple(counts[col] for col in columns))
                    fixed = ((pixels, resize), tuple(counts[col] for col in fixed_columns))
                    if audits.setdefault(scenario, fixed) != fixed:
                        raise ValueError(f'{scenario} pixel or call count mismatch {signature} vs {audits[scenario]}')
                    out.writerow([*scenario, trial, mode, pixels, resize, *signature[1]])
                if kind == 'pairedOn' or (kind == 'steady' and mode == 'on'):
                    for col, expected in zip(fixed_columns, audits[scenario][1]):
                        if counts[col] != expected:
                            raise ValueError(f'{scenario}: inconsistent {col} calls')
                if kind not in ('first', 'resize', 'settle', 'steady'):
                    continue
                for metric, value in values.items():
                    stats[(*scenario, mode, kind, metric)][int(trial)].append(value)
    with (folder / 'paired.csv').open('w', newline='') as dest:
        writer = csv.writer(dest, lineterminator='\n')
        writer.writerow(['backend', 'project', 'surface', 'pairs', 'off', 'on', 'delta', 'deltaP95', 'medianPercent'])
        for scenario, pairs in sorted(paired.items()):
            if len(pairs) != 64 * runs:
                raise ValueError(f'{scenario}: missing control pairs')
            delta = sorted(on - off for _, _, off, on in pairs)
            writer.writerow([*scenario, len(pairs), statistics.median(p[2] for p in pairs),
                             statistics.median(p[3] for p in pairs), statistics.median(delta),
                             delta[math.ceil(.95 * len(delta)) - 1],
                             round(statistics.median((on - off) * 100 / off for _, _, off, on in pairs), 3)])
    with (folder / 'summary.csv').open('w', newline='') as dest:
        writer = csv.writer(dest, lineterminator='\n')
        writer.writerow(['backend', 'project', 'surface', 'mode', 'kind', 'metric', 'n',
                         *(f'run{i}' for i in range(runs)), 'median', 'p95'])
        for key, trials in sorted(stats.items()):
            samples = sorted(itertools.chain.from_iterable(trials.values()))
            medians = [statistics.median(trials[i]) if trials[i] else '' for i in range(runs)]
            if key[-1] == 'tick' and len(samples) != (31 if key[-2] == 'steady' else 1) * runs:
                raise ValueError(f'{key}: incomplete trial set')
            writer.writerow([*key, len(samples), *medians, statistics.median(samples),
                             samples[math.ceil(.95 * len(samples)) - 1]])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, default=ROOT / 'out/build/x64-relWithDebugInfo')
    parser.add_argument('--output', type=Path, default=ROOT / 'tmp/submission')
    parser.add_argument('--backend', choices=BACKENDS)
    parser.add_argument('--surface', choices=SURFACES)
    parser.add_argument('--project', choices=PROJECTS)
    parser.add_argument('--runs', type=int, default=3)
    parser.add_argument('--summarize-only', action='store_true')
    parser.add_argument('--verify-merged', action='store_true',
                        help='Require one Vulkan dispatch with deferred completion or one synchronous wait per graph')
    parser.add_argument('--self-test', action='store_true')
    options = parser.parse_args()
    self_test()
    if not options.self_test:
        options.build = options.build.resolve()
        options.output = options.output.resolve()
        if not options.summarize_only:
            profile(options)
        summarize(options.output, options.runs)
