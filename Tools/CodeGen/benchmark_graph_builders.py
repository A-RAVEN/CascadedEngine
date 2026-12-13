"""Compare four GPUGraph CPU recording paths in isolated TestScriptHost processes."""
import argparse
import collections
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import statistics
import subprocess
import tempfile

from check_binding_upgrade import copy_runtime


ROOT = Path(__file__).resolve().parents[2]
ROUTES = ('Native', 'Direct', 'Record', 'Replay')
SIZES = (1, 100, 1000, 10000)


def run(folder, backend, size, rotation, serial):
    env = {k: v for k, v in os.environ.items() if not k.startswith('CASCADED_')}
    output = folder / f'samples-{serial}.json'
    report = folder / f'report-{serial}.json'
    env.update(CASCADED_GRAPH_BENCHMARK=str(output), CASCADED_GRAPH_COLD_SIZE=str(size),
               CASCADED_GRAPH_ROTATION=str(rotation), CASCADED_EDITOR='0')
    cmd = [folder / 'bin/GPUBackendTester.exe', '--test', 'TestScriptHost', '--suite', 'quiet',
           '--backend', backend, '--headless', '2', '--report', report]
    proc = subprocess.run(cmd, cwd=folder, env=env, capture_output=True, timeout=600)
    status = json.loads(report.read_text('utf-8-sig')) if report.exists() else []
    if (proc.returncode or not output.exists() or
            [(r['name'], r['status']) for r in status] != [('TestScriptHost', 'pass')]):
        log = folder / 'test_output/TestScriptHost.log'
        details = (proc.stdout + proc.stderr + (log.read_bytes() if log.exists() else b''))
        raise RuntimeError(f'{size=} {rotation=} exit={proc.returncode}\n' +
                           details.decode('utf8', 'replace')[-4000:])
    data = json.loads(output.read_text('utf-8-sig'))
    rows = data.pop('samples')
    if size:
        if [(r['draws'], r['route'], r['phase']) for r in rows] != [
                (size, ROUTES[(rotation+i) % 4], 'cold') for i in range(4)]:
            raise ValueError('cold sample missing or out of order')
    elif data['preheat'] != 5:
        raise ValueError('unexpected preheat count')
    return data, rows


def percentiles(values):
    ordered = sorted(values)
    return statistics.median(ordered), ordered[math.ceil(0.95 * len(ordered)) - 1]


def summarize(rows, cold_processes):
    grouped = collections.defaultdict(list)
    for row in rows:
        key = row['draws'], row['route'], row['phase']
        grouped[key].append(row)
    result = []
    for n in SIZES:
        for route in ROUTES:
            crossings = {'Native': 0, 'Direct': 8 + 5 * n, 'Record': 2, 'Replay': 2}[route]
            cell = dict(draws=n, route=route, crossings=crossings)
            for phase, expected in [('cold', cold_processes), ('warm', 31), ('allocation', 3)]:
                group = grouped.pop((n, route, phase))
                if len(group) != expected or any(r['crossings'] != crossings for r in group):
                    raise ValueError(f'{n} {route} {phase}: unexpected count or transitions')
                if phase == 'allocation':
                    for key in ('managedBytes', 'nativeBytes'):
                        samples = [r[key] for r in group]
                        cell[key] = None if all(x is None for x in samples) else statistics.median(samples)
                    if cell['nativeBytes'] == 0 or cell['managedBytes'] is None:
                        raise ValueError(f'{n} {route}: allocation measurement missing')
                else:
                    samples = [r['nanoseconds'] for r in group]
                    if min(samples) <= 0:
                        raise ValueError(f'{n} {route}: timer resolution exhausted')
                    cell[phase + 'MedianNs'], cell[phase + 'P95Ns'] = percentiles(samples)
            result.append(cell)
    if grouped:
        raise ValueError(f'unexpected measurements {list(grouped)}')
    return result


def benchmark(args, folder):
    (folder / 'CLAUDE.md').touch()
    (folder / 'CAResources').mkdir()
    (folder / 'CAAssets').mkdir()
    copy_runtime(args.bin.resolve(), folder / 'bin')
    hashes = {name: hashlib.sha256((folder / 'bin' / name).read_bytes()).hexdigest()
              for name in ('CSharpHost.dll', 'Scripting.Managed.dll', 'GPUBackendTester.exe')}
    # A new process for every (size, cold repeat), with the four routes run
    # once each. Rotate order to distribute shared JIT and allocator startup.
    samples = []
    for i in range(args.cold_processes):
        for j in range(4):
            size = SIZES[(i+j) % 4]
            _, rows = run(folder, args.backend, size, i % 4, 4*i+j)
            samples.extend(rows)
        print(f'cold: {i+1}/{args.cold_processes} per size', flush=True)
    print('warm and allocation repeats', flush=True)
    info, rows = run(folder, args.backend, 0, 0, 'warm')
    samples.extend(rows)
    summary = summarize(samples, args.cold_processes)
    info.update(cpu=platform.processor(), configuration=args.bin.resolve().parent.name,
                backend=args.backend, coldProcessesPerSize=args.cold_processes, sha256=hashes,
                gpuSubmitted=False, clockUnit='ns', p95='nearest rank',
                nativeAllocationScope='Recording thread, Debug CRT normal allocation and reallocation requests',
                managedAllocationScope='GC.GetAllocatedBytesForCurrentThread')
    result = dict(environment=info, summary=summary, samples=samples)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, ensure_ascii=False, indent=2) + '\n', encoding='utf8')
    print('draws route cold median/P95 us | warm median/P95 us | managed/native bytes | calls')
    for row in summary:
        print(f"{row['draws']:5} {row['route']:6} "
              f"{row['coldMedianNs']/1000:.2f}/{row['coldP95Ns']/1000:.2f} | "
              f"{row['warmMedianNs']/1000:.2f}/{row['warmP95Ns']/1000:.2f} | "
              f"{row['managedBytes']}/{row['nativeBytes']} | {row['crossings']}")
    print(f'PASS. No GPU submission or wait measurement. Saved {args.output}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bin', type=Path, default=ROOT/'out/build/x64-debug/bin')
    parser.add_argument('--backend', choices=['vulkan', 'd3d12'], default='vulkan')
    parser.add_argument('--cold-processes', type=int, default=20, help='Per size, rotate route order every run')
    parser.add_argument('--output', type=Path, default=ROOT/'tmp/graph-benchmark.json')
    opts = parser.parse_args()
    if opts.cold_processes < 1:
        parser.error('--cold-processes must be positive')
    (ROOT / 'tmp').mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=ROOT/'tmp', prefix='graph-bench-') as tmp:
        benchmark(opts, Path(tmp))
