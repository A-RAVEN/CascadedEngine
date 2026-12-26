"""Reconcile graph virtual blocks with actual bindings, content, and rollback."""
import argparse
from collections import Counter
from itertools import combinations
from pathlib import Path
import re

import gpu_sync as gs
from check_graph_allocations import execute, require

TEST = 'TestGraphBlocks'
MIB = 1 << 20
BIG = 513 * MIB + 16
KEY = 'epoch', 'block', 'memory', 'base', 'bytes'


def cases(api, probes):
    for size, n in [(2048, n) for n in (1, 4, 5, 8, 9)] + [(6144, 1)]:
        for sampled in (0, 1):
            yield f'{size}-{n}-{sampled}', (size, size, n, sampled, 0, 0)
    for sampled in (0, 1):
        yield f'odd-{sampled}', (3073, 3071, 3, sampled, 1, 0)
    yield 'rename', (2048, 2048, 5, 1, 1, 0)
    yield 'mixed', (317, 193, 1, 1, 0, 4)
    if probes:
        for mode in ((1, 2, 3) if api == 'vulkan' else (1, 2)):
            yield f'mode-{mode}', (2048, 2048, 9, 1, 0, mode)


def events(text, prefix):
    rows = []
    for line in text.splitlines():
        if prefix not in line:
            continue
        fields = line.split(prefix, 1)[1].split()
        tag = fields.pop(0) if '=' not in fields[0] else fields[0].split('=')[0]
        record = {'tag': tag}
        for token in fields:
            k, v = token.split('=', 1)
            require(k not in record, f'duplicate {k}')
            record[k] = int(v) if v.isdecimal() else v
        rows.append(record)
    return rows


def rows(data, tag):
    return [e for e in data if e['tag'] == tag]


def one(data, tag):
    matches = rows(data, tag)
    require(len(matches) == 1, f'expected one {tag}')
    return matches[0]


def key(row, fields=KEY):
    return tuple(row[k] for k in fields)


def check_content(data, count, sampled, mixed):
    pixels = rows(data, 'pixel')
    require(len(pixels) == 3 * count * sampled, 'pixel count')
    for i in range(count * sampled):
        for p, x, rgb in zip(pixels[3*i:3*i+3], (16, 48, 32),
                             ((255, 0, 0), (255, 0, 0), (32 + 37*i % 192, 0, 26))):
            rgba = [int(value) for value in p['rgba'].split(',')]
            require((p['x'], p['y']) == (x, 32) and len(rgba) == 4 and rgba[3] == 255 and
                    all(abs(a-b) <= 1 for a, b in zip(rgba, rgb)), f'pixel mismatch image {i}')
    if mixed:
        require(key(one(data, 'bufferBytes'), ('bufferBytes', 'bufferWords')) == (BIG, 24), 'wide buffer')
        points = rows(data, 'index')
        indices = [0, 16*MIB-1, 16*MIB, 32*MIB-1, 32*MIB, BIG//16-1]
        require([p['index'] for p in points] == indices, 'buffer boundary indices')
        for i, (p, index) in enumerate(zip(points, indices)):
            require(key(p, 'xyzw') == (index, 0xffffffff ^ index, index ^ 0x93c5f701, 0x51200001 + i),
                    'wrong word at buffer boundary')


def check_pools(data, api, cfg, failed):
    w, h, count, sampled, _, mode = cfg
    pools = rows(data, 'pool')
    binds = rows(data, 'bind')
    dedicated = rows(data, 'dedicated')
    require(not rows(data, 'standalone'), 'unexpected standalone allocation')
    growth = rows(data, 'grow')
    require(pools and len({p['epoch'] for p in pools}) == 1 and
            len({p['block'] for p in pools}) == len(pools), 'block identity')
    require(len({r['obj'] for r in binds + dedicated if r['obj']}) == len(binds) + len(dedicated), 'object identity')
    initial = (512 if api == 'd3d12' else 256) * MIB
    for pool in pools:
        require(pool['memory'] and pool['align'] and pool['base'] % pool['align'] == 0 and
                0 < pool['peak'] <= pool['capacity'] and pool['capacity'] >= initial, 'invalid allocation')
        size = pool['peak']
        if api == 'd3d12':
            size = (size + pool['align']-1) // pool['align'] * pool['align']
        require(pool['bytes'] == size, 'allocation differs from used peak')
    for a, b in combinations(pools, 2):
        require(a['memory'] != b['memory'] or max(a['base'], b['base']) >=
                min(a['base'] + a['bytes'], b['base'] + b['bytes']), 'overlapping backing allocations')
    for g in growth:
        require(g['need'] > g['largest'] and g['free'] >= g['largest'] and
                g['capacity'] >= max(initial, g['need']), 'unjustified growth')
    for r in binds:
        pool = one([p for p in pools if p['block'] == r['block']], 'pool')
        identity = ('epoch', 'group', 'memory', 'base')
        require(key(r, identity) == key(pool, identity), 'binding owner')
        require(r['size'] > 0 and r['first'] <= r['last'] and
                r['offset'] + r['size'] <= pool['peak'] and r['align'] and r['offset'] % r['align'] == 0 and
                (r['base'] + r['offset']) % r['align'] == 0, 'placement range')
    for a, b in combinations(binds, 2):
        if a['memory'] != b['memory'] or max(a['first'], b['first']) > min(a['last'], b['last']):
            continue
        x, y = a['base'] + a['offset'], b['base'] + b['offset']
        require(max(x, y) >= min(x + a['size'], y + b['size']), 'live overlap')
    totals = one(data, 'physical')
    expected = (0, 0, 0, 0) if failed else (sum(p['bytes'] for p in pools),
                                              sum(p['capacity'] for p in pools), len(pools), len(binds))
    require(key(totals, ('physical', 'virtual', 'allocations', 'bindings')) == expected, 'effective totals')
    if failed:
        fault = one(data, 'fault')
        require(fault['mode'] == mode and data.index(fault) < data.index(one(data, 'status')), 'injection')
        require(data.index(pools[0]) < data.index(fault) and len({p['group'] for p in pools}) == 1, 'first block')
        if mode == 1:
            require(len(pools) == 1 and len({g['block'] for g in growth if g['group'] == pools[0]['group']}) >= 2,
                    'second allocation not reached')
        else:
            require(len(binds) == 1 and data.index(binds[0]) < data.index(fault), 'first binding not reached')
        require(Counter(map(key, pools)) == Counter(map(key, rows(data, 'release'))) and
                all(data.index(fault) < data.index(r) for r in rows(data, 'release')), 'failed allocation cleanup')
        return pools[0]['epoch'], None

    require(not rows(data, 'fault'), 'unexpected fault')
    require(len(growth) == len(pools) and
            {key(g, ('group', 'block', 'capacity')) for g in growth} ==
            {key(p, ('group', 'block', 'capacity')) for p in pools}, 'growth or capacity mismatch')
    for pool in pools:
        members = [r for r in binds if r['block'] == pool['block']]
        require(members and max(r['offset'] + r['size'] for r in members) == pool['peak'], 'peak mismatch')
    images = [r for r in binds if not r['buffer']]
    require(len(dedicated) == int(mode == 3) and all(not r['buffer'] and r['bytes'] >= w*h*16 for r in dedicated),
            'dedicated classification')
    require(len(images) + len(dedicated) == count and len({r['group'] for r in images}) == 1 and
            all(r['sampled'] == sampled and r['size'] >= w*h*16 for r in images), 'color attachments')
    require(max(r['first'] for r in images) <= min(r['last'] for r in images), 'attachments serialized')
    require(len(rows(data, 'draw')) == count * (2 + sampled), 'draw count')
    image_bytes = sum(r['size'] for r in images)
    if image_bytes > initial and max(r['size'] for r in images) <= initial:
        require(len({r['block'] for r in images}) > 1, 'missing expansion')
    if mode == 4:
        large = [b for b in binds if b['buffer'] and b['size'] >= BIG]
        require(len(large) == 1 and large[0]['first'] < large[0]['last'], 'large contiguous buffer')
        require(max(r['first'] for r in images + large) <= min(r['last'] for r in images + large),
                'mixed resources did not coexist')
    return pools[0]['epoch'], dict(blocks=len(pools), used=sum(p['peak'] for p in pools),
                                    allocated=totals['physical'], virtual=totals['virtual'],
                                    dedicated=sum(r['bytes'] for r in dedicated), images=len(images))


def validate(log, api, cfg, probes):
    w, h, count, sampled, rename, mode = cfg
    header = one(events(log, '[block-test] '), 'width')
    require(key(header, ('width', 'height', 'count', 'sampled', 'rename', 'mode')) == cfg, 'fixture input')
    attempts = [mode, 0] if mode in (1, 2) else [0 if mode == 4 else mode]
    ordered = re.findall(r'\[block-test\] (begin|end)=(\d+)', log)
    require(ordered == [(part, str(m)) for m in attempts for part in ('begin', 'end')], 'missing attempt')
    require(('[block] ' in log) == probes, 'build or probe marker')
    epochs = set()
    summary = {}
    for m in attempts:
        section = log.split(f'[block-test] begin={m}\n')[1].split(f'[block-test] end={m}\n')[0]
        data = []
        for line in section.splitlines():
            for prefix in ('[block-test] ', '[alloc-test] ', '[block] '):
                if prefix in line:
                    data.extend(events(line, prefix))
        failed = m in (1, 2)
        result = one(data, 'status')
        require(not result['present'], 'presented offscreen')
        if failed:
            require((result['status'], result['error']) == (5, 7 if api == 'd3d12' else 10) and
                    not any(result[k] for k in ('submits', 'mask', 'signaled', 'completed', 'points')) and
                    not rows(data, 'complete') and not rows(data, 'draw'), 'unexpected submission')
            require(key(one(data, 'graphBefore'), ('graphBefore', 'graphAfter')) == (0, 0) and
                    key(one(data, 'objectsBefore'), ('objectsBefore', 'objectsAfter',
                        'allocationsBefore', 'allocationsAfter')) == (0, 0, 0, 0), 'failed graph inventory')
        else:
            require((result['status'], result['error']) == (3, 0) and result['submits'] and
                    result['mask'] == result['signaled'] > 0 and result['points'] and
                    one(data, 'complete')['complete'] == 1, 'completion')
            check_content(data, count, sampled, mode == 4)
            summary['submits'] = result['submits']
        if probes:
            require(one(data, 'slot')['sequence'] > 0, 'cycle sequence')
            epoch, info = check_pools(data, api, cfg, failed)
            require(epoch not in epochs, 'old plan reused')
            epochs.add(epoch)
            if info:
                summary.update(info)
    if probes:
        trace = events(log, '[block] ')
        require(rows(trace, 'values') and all(v['ok'] == 1 for v in rows(trace, 'values')), 'value controls')
        require(Counter(map(key, rows(trace, 'pool'))) == Counter(map(key, rows(trace, 'release'))),
                'unbalanced physical releases')
    return summary


def mutations(log, api, cfg):
    mode = cfg[-1]
    def change(tag, field, value, index=0):
        line = [s for s in log.splitlines() if tag in s][index]
        old = int(re.search(rf'\b{field}=(\d+)', line)[1])
        new = re.sub(rf'\b{field}=\d+', f'{field}={value(old)}', line)
        require(new != line, 'invalid negative control')
        try:
            validate(log.replace(line, new, 1), api, cfg, True)
        except ValueError as exc:
            return str(exc)
        raise ValueError(f'accepted invalid {field}')
    if mode in (1, 2):
        return {'stale': change('[block-test] physical=', 'physical', lambda _: 1),
                'cleanup': change('[block] release ', 'bytes', lambda n: n + 1)}
    trace = rows(events(log, '[block] '), 'bind')
    idx = next(i for i, r in enumerate(trace) if i and r['block'] == trace[0]['block'])
    return {'block': change('[block] bind ', 'block', lambda n: n + 100),
            'generation': change('[block] bind ', 'epoch', lambda n: n + 1),
            'base': change('[block] bind ', 'base', lambda n: n + 1),
            'overlap': change('[block] bind ', 'offset', lambda _: trace[0]['offset'], idx),
            'charge': change('[block-test] physical=', 'physical', lambda n: n + 1)}


def run(root, probes, offline, only):
    if not offline:
        gs.manifest(root)
    build = gs.read(root / 'build.json')
    require('CA_SHADER_LIFETIME_PROBES:BOOL=' + ('ON' if probes else 'OFF') in build['config'], 'build mismatch')
    results, errors = {}, {}
    for api in ('d3d12', 'vulkan'):
        for name, cfg in cases(api, probes):
            label = f'{api}-{name}'
            if only and label not in only:
                continue
            folder = root / label
            args = ','.join(map(str, cfg))
            try:
                if not offline:
                    execute(folder, TEST, api, CASCADED_BLOCK_CASE=args)
                meta = gs.read(folder / 'config.json')
                require(meta['env']['CASCADED_BLOCK_CASE'] == args and meta['env']['CASCADED_GPU_MEMORY_STATS'] == '1'
                        and meta['args'][1:] == ['--backend', api, '--test', TEST, '--headless', '1', '--report', 'report.json']
                        and meta['sha256'] == build['binaries'], 'configuration mismatch')
                gs.regression.check_report(folder / 'report.json', [TEST])
                log = (folder / f'test_output/{TEST}.log').read_text(encoding='utf8', errors='replace')
                # The backend can outlive the test's log redirection at shutdown.
                log += '\n' + (folder / 'stdout.log').read_text(encoding='utf8', errors='replace')
                for file in folder.rglob('*.log'):
                    text = file.read_text(encoding='utf8', errors='replace')
                    require(not re.search(r'D3D12 (?:ERROR|CORRUPTION)|DEVICE_(?:HUNG|REMOVED|LOST)|'
                                          r'AccessViolationException|Validation Error|VUID-', text, re.I),
                            f'API or process error in {file}')
                result = validate(log, api, cfg, probes)
                if probes and name in ('2048-9-1', 'mode-1', 'mode-2'):
                    result['rejected'] = mutations(log, api, cfg)
                results[label] = result
                print(label, result, flush=True)
            except (OSError, ValueError, TypeError, KeyError, IndexError, RuntimeError) as exc:
                errors[label] = str(exc)
                print(label, 'failed', exc, flush=True)
    if not offline:
        gs.write(root / 'summary.json', dict(results=results, errors=errors))
    require(not errors and results and (not only or sorted(only) == sorted(results)), f'incomplete runs {errors}')
    if not only:
        for api in ('d3d12', 'vulkan'):
            require(results[f'{api}-rename'] == results[f'{api}-2048-5-1'], 'renaming changed work or layout totals')
    print(len(results), 'verified')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--results', type=Path, required=True)
    parser.add_argument('--probes', action='store_true')
    parser.add_argument('--offline', action='store_true')
    parser.add_argument('--only', nargs='+', help='select cases for targeted diagnosis')
    args = parser.parse_args()
    run(args.results.resolve(), args.probes, args.offline, args.only)
