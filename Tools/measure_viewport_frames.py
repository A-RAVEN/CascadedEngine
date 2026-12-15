"""Replay archived viewport frame comparisons (H3)."""
import argparse
from collections import defaultdict
from contextlib import nullcontext
import csv
import gzip
import itertools
import json
from pathlib import Path
import random
import statistics

from measure_main_idle import distribution, percentile
from profile_graph_submission import BACKENDS, PROJECTS, ROOT, SURFACES, exclusive


PROTOCOL = 1
SEED = 943
PHASES = ['first'] + ['warmup'] * 5 + ['steady'] * 31
PHASES += ['capture', 'resize', 'settle', 'recovery'] + ['verify'] * 6
FIELDS_WITH_NA = {'intervalNs', 'inputPresentNs', 'inputSubmitNs', 'vramBytes', 'slot', 'depth',
                  'pending', 'hostWaitNs', 'backWidth', 'backHeight'}
WAIT_STAGES = {'slotAcquire', 'slotWait', 'batchWait', 'queueWait', 'idle', 'idleWait',
               'acquireImage', 'present', 'presentRequest', 'presentFenceWait', 'resizeWait', 'allocatorReset'}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def validate(sample):
    frames, events = sample['frames'], sample['events']
    backend, _, surface = sample['scenario']
    mode = sample['mode']
    require([row['phase'] for row in frames] == PHASES, 'missing, extra or out-of-order phase')
    require([row['frame'] for row in frames] == list(range(len(PHASES))), 'nonconsecutive frame IDs')
    verify_hashes = []
    for row in frames:
        phase = row['phase']
        label = f'{phase} frame {row["frame"]}'
        require(all(value >= (-1 if key in FIELDS_WITH_NA else 0)
                    for key, value in row.items() if key != 'phase'), f'{label}: invalid numeric reading')
        require(row['tickNs'] > 0 and row['width'] > 0 and row['height'] > 0,
                f'{label}: invalid Tick duration or target dimensions')
        require(row['submissions'] > 0 and row['present'] == row['presentSuccess'] == int(surface == 'window'),
                f'{label}: absent submission or incorrect presentation count')
        require(-1 <= row['depth'] <= mode and row['pending'] in (-1, 0, 1)
                and -1 <= row['slot'] < mode, f'{label}: in-flight limit exceeded')
        require(row['serial'] == row['frame'] + 1, f'{label}: logical frame sequence skipped or repeated')
        if phase == 'verify':
            verify_hashes.append(row['hash'])
        extent = (240 if phase in ('resize', 'settle') else 320, 240)
        require((row['width'], row['height']) == extent, f'{label}: wrong viewport target size')
        if surface == 'window':
            require((row['backWidth'], row['backHeight']) == extent, f'{label}: wrong backbuffer size')
    stable = [r for r in frames if r['phase'] == 'steady']
    require(all(r['slot'] == i % mode for i, r in enumerate(stable)), 'incorrect viewport slot rotation')
    require(all(r['pending'] >= 0 and r['depth'] >= 0 and r['hostWaitNs'] >= 0 for r in stable),
            'missing completion observations')
    require(all(verify_hashes) and len(set(verify_hashes)) == PHASES.count('verify'),
            'missing or repeated verification pixels')
    require(all(0 <= frame < len(frames) for frame, _ in sample['contexts']), 'invalid backend context frame')
    require(events and all(0 <= frame < len(frames) and end >= start for frame, _, _, start, end in events),
            f'{backend}: missing or malformed CPU event stream')
    for _ in frame_metrics(sample):
        pass


def write_json(path, value):
    partial = path.with_suffix(path.suffix + '.tmp')
    partial.write_text(json.dumps(value, indent=2) + '\n', encoding='utf8')
    partial.replace(path)


def read_json(path):
    return json.loads(path.read_text(encoding='utf8'))


def tag(key):
    return '-'.join(map(str, key))


def sample_path(folder, key):
    return folder / 'samples' / (tag(key) + '.json')


def plan(scenarios, runs):
    for trial in range(runs):
        for scenario in scenarios:
            order = (1, 2) if trial % 2 == 0 else (2, 1)
            for mode in order:
                yield (*scenario, trial, mode), order


def fetch(folder, key, order, archive=None):
    sample = read_json(sample_path(folder, key)) if archive is None else archive[key]
    require((*sample['scenario'], sample['trial'], sample['mode']) == key
            and tuple(sample['order']) == order, f'{tag(key)}: sample does not match the collection plan')
    validate(sample)
    return sample


def frame_metrics(sample):
    spans = defaultdict(list)
    for frame, thread, name, start, end in sample['events']:
        spans[frame].append((thread, name, start, end))
    for row in sample['frames']:
        metrics = {key: value for key, value in row.items() if value != -1 and
                   (key.endswith(('Ns', 'Bytes')) or key in ('submissions', 'present', 'depth', 'pending'))}
        frame_spans = spans[row['frame']]
        roots = [span for span in frame_spans if span[1] == row['phase']]
        require(len(roots) == 1, f'frame {row["frame"]}: missing or duplicate Tick span')
        thread, _, start, end = roots[0]
        require(end - start == row['tickNs'], f'frame {row["frame"]}: trace and Tick duration disagree')
        values = exclusive(start, end, thread, [span for span in frame_spans if span != roots[0]])
        for name in sorted(WAIT_STAGES):
            metrics[name + 'ExclusiveNs'] = values[name]
        yield row, metrics


def paired_ci(deltas):
    rng = random.Random(SEED)
    estimates = [statistics.median(rng.choices(deltas, k=len(deltas))) for _ in range(10000)]
    return [percentile(estimates, .025), percentile(estimates, .975)]


def summarize_group(scenario, samples, runs):
    by_mode = {mode: defaultdict(list) for mode in (1, 2)}
    reports = {mode: {} for mode in (1, 2)}
    signature = None
    for sample in samples:
        trial, mode = sample['trial'], sample['mode']
        current = [[row[key] for key in ('hash', 'width', 'height', 'present', 'presentSuccess')]
                   for row in sample['frames']]
        if signature is None:
            signature = current
        require(current == signature, f'{tag(scenario)}: per-frame pixel, target size or presentation mismatch')
        per_process = defaultdict(list)
        for row, metrics in frame_metrics(sample):
            for metric, value in metrics.items():
                pair = (row['phase'], metric)
                by_mode[mode][pair].append(value)
                per_process[pair].append(value)
        stable = [row for row in sample['frames'] if row['phase'] == 'steady']
        reports[mode][trial] = dict(steady={metric: distribution(values)
            for (phase, metric), values in per_process.items() if phase == 'steady'},
            submissions=sum(row['submissions'] for row in stable),
            presents=sum(row['present'] for row in stable),
            maxDepth=max(row['depth'] for row in stable),
            overlapFrames=sum(row['pending'] == 1 for row in stable),
            peakVramBytes=max(row['vramBytes'] for row in sample['frames']),
            slots=sorted({row['slot'] for row in stable if row['slot'] >= 0}),
            contexts=sorted({index for frame, index in sample['contexts'] if PHASES[frame] == 'steady'}))

    baseline, candidate = reports[1], reports[2]
    deltas = [candidate[trial]['steady']['tickNs']['p50'] - baseline[trial]['steady']['tickNs']['p50']
              for trial in range(runs)]
    interval = paired_ci(deltas)
    reasons = []
    if interval[1] >= 0 or any(delta >= 0 for delta in deltas):
        reasons.append('tick_speedup_not_consistent')
    if percentile(by_mode[2]['steady', 'tickNs'], .95) > percentile(by_mode[1]['steady', 'tickNs'], .95):
        reasons.append('tick_p95_increased')
    if any(item['overlapFrames'] == 0 or item['slots'] != [0, 1] for item in candidate.values()):
        reasons.append('overlap_not_observed_in_every_candidate_process')
    if any(item['overlapFrames'] for item in baseline.values()):
        reasons.append('overlap_reported_in_synchronous_control')
    if any(candidate[i]['submissions'] != baseline[i]['submissions'] for i in range(runs)):
        reasons.append('submission_count_changed')
    if any(item['peakVramBytes'] < 0 for mode in reports.values() for item in mode.values()):
        reasons.append('vram_measurement_unavailable')
    if scenario[2] == 'window':
        latency = [by_mode[mode]['steady', 'inputPresentNs'] for mode in (1, 2)]
        if not all(len(values) == runs * PHASES.count('steady') for values in latency):
            reasons.append('input_to_present_measurement_incomplete')
        elif percentile(latency[1], .95) > percentile(latency[0], .95):
            reasons.append('input_to_present_p95_increased')
    return dict(scenario=scenario, samples=len(samples), processes=reports, pairedTickDeltasNs=deltas,
                pairedTickCI95Ns=interval, decision='keep_synchronous' if reasons else 'passed_measured_gates',
                steadyTick={mode: distribution(metrics['steady', 'tickNs']) for mode, metrics in by_mode.items()},
                peaks={mode: dict(vramBytes=max(item['peakVramBytes'] for item in processes.values()),
                                  depth=max(item['maxDepth'] for item in processes.values()),
                                  overlapFrames=sum(item['overlapFrames'] for item in processes.values()))
                       for mode, processes in reports.items()},
                reasons=reasons, phases={mode: [dict(phase=phase, metric=metric, **distribution(values))
                    for (phase, metric), values in sorted(metrics.items()) if values] for mode, metrics in by_mode.items()})


def summarize(folder, scenarios, runs):
    metadata = read_json(folder / 'environment.json')
    require(not metadata.get('buildChanged') and metadata['provenance']['protocol'] == PROTOCOL
            and metadata['provenance']['phases'] == PHASES,
            'incompatible measurement protocol')
    groups = defaultdict(list)
    failures = {}
    packed = folder / 'raw.jsonl.gz'
    archive = None
    if not (folder / 'samples').exists() and packed.exists():
        archive = {}
        with gzip.open(packed, 'rt', encoding='utf8') as stream:
            for line in stream:
                sample = json.loads(line)
                key = (*sample['scenario'], sample['trial'], sample['mode'])
                require(key not in archive, 'duplicate process in archived samples')
                archive[key] = sample
    output = gzip.open(packed, 'wt', encoding='utf8') if archive is None else nullcontext()
    with output as raw:
        for key, order in plan(scenarios, runs):
            try:
                sample = fetch(folder, key, order, archive)
            except (OSError, ValueError, KeyError, TypeError) as error:
                failure_path = folder / 'logs' / f'{tag(key)}.failure.json'
                failures[tag(key)] = read_json(failure_path)['error'] if failure_path.exists() else str(error)
                continue
            if raw is not None:
                raw.write(json.dumps(sample) + '\n')
            groups[key[:3]].append(sample)
    reports = []
    for scenario in scenarios:
        if len(groups[scenario]) != runs * 2:
            continue
        try:
            reports.append(summarize_group(scenario, groups[scenario], runs))
        except ValueError as error:
            failures[tag(scenario)] = str(error)
    decision = ('keep_synchronous' if failures or len(scenarios) != 12
                or any(report['reasons'] for report in reports) else 'passed_measured_gates')
    write_json(folder / 'summary.json', dict(decision=decision, matrixComplete=len(reports) == 12,
                                           scenarios=reports, failures=failures))
    with (folder / 'overview.csv').open('w', newline='', encoding='utf8') as stream:
        writer = csv.writer(stream, lineterminator='\n')
        writer.writerow(('backend', 'project', 'surface', 'sync_p50_ns', 'candidate_p50_ns',
                         'sync_p95_ns', 'candidate_p95_ns', 'paired_ci_low_ns', 'paired_ci_high_ns',
                         'candidate_overlap_frames', 'sync_peak_vram_bytes', 'candidate_peak_vram_bytes',
                         'decision', 'reasons'))
        for report in reports:
            baseline, candidate = report['steadyTick'][1], report['steadyTick'][2]
            writer.writerow((*report['scenario'], baseline['p50'], candidate['p50'], baseline['p95'], candidate['p95'],
                             *report['pairedTickCI95Ns'], report['peaks'][2]['overlapFrames'],
                             report['peaks'][1]['vramBytes'], report['peaks'][2]['vramBytes'],
                             report['decision'], '/'.join(report['reasons'])))
    print(f'{len(reports)}/{len(scenarios)} scenarios valid, {len(failures)} failures, {decision}', flush=True)
    if failures:
        raise SystemExit(1)


def main():
    retired = ('H3 online capture is retired; use historical commit be92e6b for collection '
               'or --summarize-only --output DIR to replay archived samples.')
    parser = argparse.ArgumentParser(description=__doc__, epilog=retired)
    parser.add_argument('--output', type=Path, default=ROOT / 'tmp/h3-viewport-frames')
    parser.add_argument('--backend', choices=BACKENDS)
    parser.add_argument('--project', choices=PROJECTS)
    parser.add_argument('--surface', choices=SURFACES)
    parser.add_argument('--runs', type=int, default=3, help='independent processes per mode and scenario')
    parser.add_argument('--summarize-only', action='store_true')
    args, unsupported = parser.parse_known_args()
    if unsupported or not args.summarize_only:
        parser.error(retired)
    if args.runs < 3:
        parser.error('--runs must be at least 3')
    args.output = args.output.resolve()
    scenarios = list(itertools.product([args.backend] if args.backend else BACKENDS,
                                       [args.project] if args.project else PROJECTS,
                                       [args.surface] if args.surface else SURFACES))
    summarize(args.output, scenarios, args.runs)


if __name__ == '__main__':
    main()
