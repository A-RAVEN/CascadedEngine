"""Measure the Vulkan main-graph device wait with same-binary ABBA/BAAB trials."""
import argparse
from collections import defaultdict
import gzip
import hashlib
import itertools
import json
import math
import os
from pathlib import Path
import platform
import random
import re
import statistics
import sys

from profile_graph_submission import BACKENDS, FRAMES, PROJECTS, ROOT, SURFACES, analyze, run


ORDERS = ('ABBA', 'BAAB')
BLOCK_FRAMES = 16
SCHEDULE = ['first'] + ['warmup'] * 5 + (['blockAudit'] + ['steady'] * BLOCK_FRAMES) * 8
SCHEDULE += FRAMES[FRAMES.index('capture'):]
SEED = 381
FIXED_COUNTS = ('main', 'presentGraph', 'upload', 'initialization', 'dispatch', 'batchWait', 'present')


def exact_match(log, pattern, tag):
    values = re.findall(pattern, log)
    if len(values) != 1:
        raise ValueError(f'{tag}: expected one match for {pattern}')
    return values[0]


def capture(build, logs, scenario, trial):
    backend, project, surface = scenario
    order = ORDERS[trial % len(ORDERS)]
    tag = '-'.join((*scenario, str(trial), order))
    env = {key: value for key, value in os.environ.items() if not key.startswith('CASCADED_')}
    env.update(CASCADED_GAME_ASSEMBLY=str(build / 'render-fixtures' / project / 'GameScripts.dll'),
               CASCADED_EDITOR='0', CASCADED_PIPELINE_PROBE='1', CASCADED_TEST_VIEWPORT_PROJECT=project,
               CASCADED_TEST_VIEWPORT_PURPOSE='game', CASCADED_SUBMISSION_PROBE='off',
               CASCADED_MAIN_IDLE_TRIAL=order)
    env['CASCADED_SUBMISSION_WINDOW' if surface == 'window' else 'CASCADED_TEST_OFFSCREEN'] = '1'
    log = run(build / 'bin/GPUBackendTester.exe', logs, tag, backend, 'TestViewportGraphs', env)
    sample = dict(scenario=scenario, trial=trial, order=order,
                  pixels=exact_match(log, r'\[cpu-pixels\] (\d+)', tag),
                  resize=exact_match(log, r'\[cpu-resize\] (\d+x\d+) 240x240', tag),
                  events=re.findall(r'\[cpu-event\] (\d+),(\d+),(\w+),(\d+),(\d+)', log),
                  hits=re.findall(r'\[idle-trial\] (\d+),([01]),([\w-]+)', log))
    print(tag, sample['pixels'], len(sample['events']), flush=True)
    return sample


def trials(folder):
    with gzip.open(folder / 'raw.jsonl.gz', 'rt', encoding='utf8') as stream:
        yield from map(json.loads, stream)


def observations(sample):
    backend, _, surface = sample['scenario']
    tag = (*sample['scenario'], sample['trial'])
    order = sample['order']
    if order != ORDERS[sample['trial'] % len(ORDERS)] or sample['resize'] not in ('320x240', '240x240'):
        raise ValueError(f'{tag}: unexpected trial order or resize')
    hits = {int(frame): (int(mode), reason) for frame, mode, reason in sample['hits']}
    expected = {frame for frame, kind in enumerate(SCHEDULE) if kind in ('blockAudit', 'steady')}
    if len(hits) != len(sample['hits']) or set(hits) != expected:
        raise ValueError(f'{tag}: missing, extra or duplicate eligibility record')
    block = -1
    for frame, (kind, values, counts, calls) in enumerate(analyze(sample['events'], backend, surface, 'off', SCHEDULE)):
        mode, reason = hits.get(frame, (None, 'outside_trial'))
        if kind == 'blockAudit':
            block += 1
        if frame in expected:
            candidate = order[block % len(order)] == 'B'
            eligible_surface = backend == 'vulkan' and surface == 'window'
            if eligible_surface:
                reasons = {'skipped'} if candidate else {'baseline'}
            else:
                reasons = {'offscreen' if surface == 'offscreen' else 'backend'}
                if not candidate:
                    reasons.add('baseline')
            if mode != int(candidate) or reason not in reasons:
                raise ValueError(f'{tag}, frame {frame}: mode={mode}, reason={reason}, expected {sorted(reasons)}')
        if backend == 'vulkan' and surface == 'window' and kind in ('blockAudit', 'audit', 'pairedOn'):
            roles = [call[1] for call in calls]
            expected_roles = ['main', 'presentGraph', 'idle']
            if reason != 'skipped':
                expected_roles.insert(1, 'idle')
            if roles != expected_roles:
                raise ValueError(f'{tag}, frame {frame}: roles {roles}, expected {expected_roles}')
            if reason != 'skipped':
                values['mainIdle'] = calls[1][4] - calls[1][3]
            values['postPresentIdle'] = calls[-1][4] - calls[-1][3]
        yield frame, block if frame in expected else None, mode, reason, kind, values, counts


def percentile(samples, q):
    return sorted(samples)[max(0, math.ceil(q * len(samples)) - 1)]


def distribution(samples):
    return dict(n=len(samples), p50=statistics.median(samples), p95=percentile(samples, .95))


def paired_interval(process_deltas):
    # Resample independent processes first. After drawing each process, resample
    # its block-pair differences. Individual frames never enter the bootstrap.
    rng = random.Random(SEED)
    estimates = []
    for _ in range(10000):
        selected = rng.choices(process_deltas, k=len(process_deltas))
        estimates.append(statistics.median(
            statistics.median(rng.choices(deltas, k=len(deltas))) for deltas in selected))
    return [percentile(estimates, .025), percentile(estimates, .975)]


def summarize(folder):
    metadata = json.loads((folder / 'environment.json').read_text(encoding='utf8'))
    if metadata['schedule'] != SCHEDULE or metadata['seed'] != SEED or metadata['runs'] < 3:
        raise ValueError('incompatible recording metadata')
    expected = {(tuple(scenario), trial) for scenario in metadata['scenarios'] for trial in range(metadata['runs'])}
    groups = defaultdict(list)
    correctness = {}
    for sample in trials(folder):
        scenario = tuple(sample['scenario'])
        key = (scenario, sample['trial'])
        if key not in expected:
            raise ValueError(f'unexpected or duplicate process {key}')
        expected.remove(key)
        rows = list(observations(sample))
        audit = next(counts for _, _, _, _, kind, _, counts in rows if kind == 'audit')
        fixed = (sample['pixels'], sample['resize'], tuple(audit[name] for name in (*FIXED_COUNTS, 'idle')))
        if correctness.setdefault(scenario, fixed) != fixed:
            raise ValueError(f'{key}: pixel, resize or baseline count mismatch')
        for frame, _, _, reason, kind, _, counts in rows:
            if kind not in ('audit', 'blockAudit', 'pairedOn'):
                continue
            if any(counts[name] != audit[name] for name in FIXED_COUNTS):
                raise ValueError(f'{key} frame {frame}: changed graph, dispatch, fence or present counts')
            if counts['idle'] != audit['idle'] - int(reason == 'skipped'):
                raise ValueError(f'{key} frame {frame}: expected exactly one fewer idle call on a hit')
        groups[scenario].append((sample, rows))
    if expected or not groups:
        raise ValueError(f'incomplete recording, missing {sorted(expected)}')

    report = []
    with gzip.open(folder / 'frames.jsonl.gz', 'wt', encoding='utf8') as stream:
        for scenario, processes in sorted(groups.items()):
            metrics = defaultdict(list)
            migration = defaultdict(list)
            modes = defaultdict(list)
            process_deltas = []
            process_reports = []
            orders = defaultdict(list)
            for sample, rows in sorted(processes, key=lambda item: item[0]['trial']):
                blocks = defaultdict(list)
                process_modes = defaultdict(list)
                prior_mode = None
                for frame, block, mode, reason, kind, values, counts in rows:
                    stream.write(json.dumps(dict(scenario=scenario, trial=sample['trial'], order=sample['order'],
                                                 frame=frame, block=block, mode=mode, reason=reason, kind=kind,
                                                 values=values, counts=counts)) + '\n')
                    for metric, value in values.items():
                        metrics[kind, mode, reason, metric].append(value)
                    if kind == 'blockAudit' and prior_mode is not None:
                        for metric, value in values.items():
                            migration[prior_mode, mode, metric].append(value)
                    prior_mode = mode
                    if kind == 'steady':
                        blocks[block].append(values['tick'])
                        modes[mode].append(values['tick'])
                        process_modes[mode].append(values['tick'])
                if any(len(values) != BLOCK_FRAMES for values in blocks.values()) or len(blocks) != 8:
                    raise ValueError(f'{scenario}: incomplete stable blocks')
                medians = [statistics.median(blocks[block]) for block in range(8)]
                order = sample['order'] * 2
                deltas = [medians[index + 1] - medians[index] if order[index] == 'A'
                          else medians[index] - medians[index + 1] for index in range(0, 8, 2)]
                process_deltas.append(deltas)
                orders[sample['order']].append(statistics.median(deltas))
                process_reports.append(dict(trial=sample['trial'], order=sample['order'], block_p50=medians,
                                            pair_deltas=deltas, baseline=distribution(process_modes[0]),
                                            candidate=distribution(process_modes[1])))
            baseline, candidate = distribution(modes[0]), distribution(modes[1])
            interval = paired_interval(process_deltas)
            direction = {order: statistics.median(deltas) for order, deltas in orders.items()}
            reasons = []
            if scenario[0] != 'vulkan' or scenario[2] != 'window':
                reasons.append('negative_control')
            if interval[1] >= 0:
                reasons.append('interval_does_not_show_speedup')
            if any(delta >= 0 for delta in direction.values()):
                reasons.append('speedup_not_observed_in_both_orders')
            if candidate['p95'] > baseline['p95']:
                reasons.append('candidate_p95_increased')
            report.append(dict(scenario=scenario, baseline=baseline, candidate=candidate,
                               paired_delta=statistics.median(map(statistics.median, process_deltas)),
                               paired_ci95=interval, order_delta=direction, processes=process_reports,
                               reason=reasons, decision='keep_baseline' if reasons else 'measured_speedup',
                               phases=[dict(kind=kind, mode=mode, reason=reason, metric=metric, **distribution(values))
                                       for (kind, mode, reason, metric), values in metrics.items()],
                               next_block=[dict(previous_mode=previous, mode=mode, metric=metric, **distribution(values))
                                           for (previous, mode, metric), values in migration.items()]))
    (folder / 'summary.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf8')


def collect(args):
    if args.runs < 3:
        raise ValueError('at least three independent processes are required')
    scenarios = list(itertools.product([args.backend] if args.backend else BACKENDS,
                                       [args.project] if args.project else PROJECTS,
                                       [args.surface] if args.surface else SURFACES))
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / 'logs').mkdir(exist_ok=True)
    paths = [args.build / 'bin' / name for name in
             ('GPUBackendTester.exe', 'VulkanRenderBackend.dll', 'D3D12RenderBackend.dll', 'Scripting.Managed.dll')]
    paths.extend(args.build / 'render-fixtures' / project / 'GameScripts.dll' for project in {s[1] for s in scenarios})
    def fingerprints():
        return {str(path.relative_to(args.build)): hashlib.sha256(path.read_bytes()).hexdigest()
                for path in sorted(paths)}

    metadata = dict(scenarios=scenarios, runs=args.runs, schedule=SCHEDULE, seed=SEED, units='ns',
                    sha256=fingerprints(), build=str(args.build), processor=platform.processor(),
                    os=platform.platform(), command=[sys.executable, *sys.argv])
    (args.output / 'environment.json').write_text(json.dumps(metadata, indent=2) + '\n', encoding='utf8')
    with gzip.open(args.output / 'raw.jsonl.gz', 'wt', encoding='utf8') as stream:
        for trial in range(args.runs):
            for scenario in scenarios:
                sample = capture(args.build, args.output / 'logs', scenario, trial)
                stream.write(json.dumps(sample) + '\n')
                stream.flush()
                list(observations(sample))
    if fingerprints() != metadata['sha256']:
        raise ValueError('build artifacts changed during capture')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, default=ROOT / 'out/build/x64-relWithDebugInfo')
    parser.add_argument('--output', type=Path, default=ROOT / 'tmp/main-idle')
    parser.add_argument('--backend', choices=BACKENDS)
    parser.add_argument('--project', choices=PROJECTS)
    parser.add_argument('--surface', choices=SURFACES)
    parser.add_argument('--runs', type=int, default=4)
    parser.add_argument('--summarize-only', action='store_true')
    args = parser.parse_args()
    args.build = args.build.resolve()
    args.output = args.output.resolve()
    if not args.summarize_only:
        collect(args)
    summarize(args.output)


if __name__ == '__main__':
    main()
