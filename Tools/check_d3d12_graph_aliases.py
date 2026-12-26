"""Run each graph alias case in isolation. Retain successful and failed native reports."""
import argparse
import json
from pathlib import Path

import check_gpu_memory as memory
import run_gpu_regression as regression

CASES = ('forward', 'reverse', 'same', 'texture', 'invalid', 'discard',
         'depthLoad', 'depthDiscard', 'independent', 'fallback', 'allocation', 'commitFailure', 'cycle', 'record', 'signal', 'tail')


def run(exe, folder, name, stats):
    mode = name.removesuffix('-off')
    args = [str(exe), '--backend', 'd3d12', '--test', 'TestGraphAlias', '--headless', '1', '--report', 'report.json']
    env = dict(CASCADED_EDITOR='0', CASCADED_TEST_OFFSCREEN='1',
               CASCADED_GPU_MEMORY_STATS=str(int(stats)), CASCADED_ALIAS_CASE=mode)
    config = dict(args=args, env=env)
    try:
        with memory.child_config(env):
            regression.execute(args, folder, 180, 32 << 20, quiet=True)
        config['exit'] = 0
        regression.check_report(folder / 'report.json', ['TestGraphAlias'])
        logs = '\n'.join(p.read_text(encoding='utf8', errors='replace') for p in folder.rglob('*.log'))
        for token in ('D3D12 ERROR', 'D3D12 CORRUPTION', 'DEVICE_REMOVED', 'DEVICE_HUNG', 'AccessViolationException'):
            if token.lower() in logs.lower():
                raise ValueError(token)
        data = (folder / 'test_output/TestGraphAlias.log').read_text(encoding='utf8', errors='replace')
        rows = [line[line.index('[alias] '):] for line in data.splitlines() if '[alias] ' in line]
        (folder / 'events.txt').write_text('\n'.join(rows) + '\n', encoding='utf8')
        if not rows or rows[-1] != f'[alias] PASS mode={mode}':
            raise ValueError('missing completion marker')
        return rows
    except Exception as exc:
        config['error'] = str(exc)
        raise
    finally:
        if folder.exists():
            (folder / 'config.json').write_text(json.dumps(config, indent=2), encoding='utf8')


def verify(rows, mode, stats, *, pre_constants=False):
    events = []
    for line in rows:
        _, tag, *payload = line.split()
        fields = dict(pair.split('=', 1) for pair in payload)
        events.append(dict(tag=tag, **{k: int(v) if v.isdecimal() else v for k, v in fields.items()}))

    def require(ok, reason):
        if not ok:
            raise ValueError(f'{mode}: {reason}')

    def select(tag, **fields):
        return [e for e in events if e['tag'] == tag and all(e.get(k) == v for k, v in fields.items())]

    def one(tag, **fields):
        matched = select(tag, **fields)
        require(len(matched) == 1, f'expected one {tag} {fields}')
        return matched[0]

    one('controls', intervals=1, queues=1, split=1, depthStencil=1, history=1, discardDraw=1)
    one('stats', enabled=int(stats))
    result = one('result', mode=mode)
    queue = select('queue')
    require(len({(e['queue'], e['range']) for e in queue if e['action'] == 'execute'}) ==
            result['submits'], 'wrong submission count')
    failed = mode in ('allocation', 'commitFailure', 'record', 'signal', 'tail', 'invalid', 'discard', 'depthLoad', 'depthDiscard')
    require(bool(select('publish')) == (not failed), 'external state publication')
    if failed:
        if mode in ('signal', 'tail'):
            retry = one('retry', rejected=1)
            require(retry['bytes'] > 0, 'missing retained allocation')
            if mode == 'tail':
                require(retry['held'] == 'unknown' and result['signaled'] != result['mask'], 'tail quarantine')
            else:
                fault = one('queue', action='signalFailed', queue='D')
                require(queue[-1] == fault and not select('queue', action='wait'), 'consumed failed local signal')
                executed = {e['list'] for e in queue if e['action'] == 'execute'}
                require(one('op', action='upload')['list'] in executed and
                        all(e['list'] not in executed for e in select('op', batch=2)), 'incorrect partial prefix')
        else:
            require(not queue and not result['submits'], 'expected zero submission')
            if mode in ('allocation', 'commitFailure'):
                plan = one('plan', reuse=1, safe=0)
                fault = one('allocation', attempt=2, bad_alloc=1)
                require(fault.get('virtualComplete', 0) == int(mode == 'commitFailure'), 'wrong failure point')
                old = one('binding', first=1, kind=0)
                new = one('binding', first=2, kind=0)
                lo, hi = max(old['begin'], new['begin']), min(old['end'], new['end'])
                edge = one('edge', old=old['id'], new=new['id'], begin=lo, end=hi)
                require(lo < hi and old['cycle'] == new['cycle'] and old['heap'] == new['heap'] and
                        events.index(plan) < events.index(edge) < events.index(fault) < events.index(result)
                        and len(select('plan')) == 1 and not select('op'), 'failed second allocation sequence')
            if mode == 'record':
                require(select('op', action='ccopy'), 'injection did not reach recording')
        return dict(submissions=result['submits'], outcome=mode)

    if mode == 'cycle':
        for index in range(3):
            cycle = one('cycle', step=index, allocations=2-index, bindings=2-index)
            require(cycle['bytes'] == cycle['expected'], 'physical allocation inherited an old peak')
    plans = select('plan')
    if mode == 'fallback':
        require(len(plans) == 2 and plans[0]['reuse'] and not plans[0]['safe'] and plans[0]['edges'] and
                not plans[1]['reuse'] and plans[1]['safe'], 'fallback must reject real overlap and replan')
    else:
        require(len(plans) == 1 and plans[0]['safe'], 'unexpected fallback')
    events = events[events.index(plans[-1]):]
    bindings = select('binding')
    blocks = {(b['heap'], b['base'], b['bytes']) for b in bindings}
    peak = sum(b[2] for b in blocks)
    require(peak > 0 and len({b['cycle'] for b in bindings}) == 1, 'placement evidence')
    for b in bindings:
        require(b['base'] <= b['begin'] < b['end'] <= b['base'] + b['bytes'], 'outside allocation')
    if stats:
        one('memory', bytes=peak, bindings=len(bindings), reused=plans[-1]['edges'])
    old = one('binding', first=1, kind=0)
    outputs = select('binding', first=2)
    independent = mode in ('independent', 'fallback')
    expected = [0, 1, 1] if pre_constants else [0, 1]
    require(sorted(b['kind'] for b in outputs) == ([2, 2] if mode == 'texture' else expected),
            'missing target or constants')
    for i, a in enumerate(bindings):
        for b in bindings[i+1:]:
            lo, hi = max(a['begin'], b['begin']), min(a['end'], b['end'])
            overlap = a['heap'] == b['heap'] and lo < hi
            require(overlap == (not independent and a == old and b in outputs), 'unexpected live overlap or missing reuse')
            if overlap:
                one('edge', old=a['id'], new=b['id'], begin=lo, end=hi)
    require(len(select('edge')) == (0 if independent else len(outputs)), 'wrong predecessor set')

    # Expand actual submissions in list order, then order operations inside each list.
    timeline = []
    for e in queue:
        if e['action'] == 'execute':
            for op in select('op', list=e['list']):
                timeline.append(dict(op, queue=e['queue'], range=e['range']))
        else:
            timeline.append(e)
    require(sum(e['tag'] == 'op' for e in timeline) == len(select('op')), 'unsubmitted operations')
    for q in queue:
        if q['action'] == 'wait':
            require(any(s['action'] == 'signal' and s['queue'] != q['queue'] and
                        s['value'] == q['value'] and s['range'] < q['range'] for s in queue), 'wait without producer')
    def positions(action, **fields):
        return [i for i, e in enumerate(timeline) if e['action'] == action and
                all(e.get(k) == v for k, v in fields.items())]

    source = 'K' if mode == 'reverse' else 'D'
    dest = 'D' if mode in ('reverse', 'texture', 'same') else 'K'
    producer = (positions('dispatch', batch=1, queue=source) if source == 'K' else
                positions('upload', batch=1, queue=source, id=old['id']))
    require(producer and old['queue'] == source, 'old resource queue')
    first = min(i for i, e in enumerate(timeline) if e.get('batch') == 2)
    require(all(b['queue'] == dest for b in outputs) and timeline[first]['queue'] == dest, 'first consumer')
    waits = positions('wait')
    if mode in ('forward', 'reverse', 'cycle'):
        prefix = positions('dispatch' if dest == 'K' else 'upload', queue=dest, batch=1)
        signal = positions('signal', queue=source)
        wait = positions('wait', queue=dest)
        require(prefix and signal and wait and max(prefix) < wait[0] < first and max(producer) < signal[0] < wait[0]
                and timeline[signal[0]]['value'] == timeline[wait[0]]['value'], 'invalid handoff or stalled prefix')
    elif mode == 'same':
        require(result['submits'] == 1 and not waits and positions('global') == [first] and
                max(producer) < first, 'missing merged-list handoff')
    elif mode == 'texture':
        require(not waits and timeline[max(producer)]['range'] < timeline[first]['range'], 'missing texture boundary')
        for b in outputs:
            require(positions('activate', batch=2, id=b['id'])[0] < positions('draw', batch=2)[0], 'late activation')
    else:
        require(not positions('wait', queue='K') and not positions('global'), 'unneeded alias wait')
    for b in outputs:
        if b['kind'] == 1:
            ops = [e['action'] for e in timeline if e.get('id') == b['id']]
            count = 1 if pre_constants else 2
            if pre_constants:
                require(not any('snap' in e for e in select('op')), 'new trace in historical mode')
            else:
                copies = select('op', action='ccopy', id=b['id'])
                require(sorted(c['offset'] for c in copies) == [0, 256] and
                        all(c['size'] == 4 and c['snap'] for c in copies), 'constant slices')
                reads = positions('cbread', batch=2)
                dispatches = positions('dispatch', batch=2)
                require(len(reads) == len(dispatches) == 2 and
                        all(i+1 == j for i, j in zip(reads, dispatches)) and
                        len({c['snap'] for c in copies}) == 2 and
                        {timeline[i]['snap'] for i in reads} == {c['snap'] for c in copies} and
                        positions('cend', id=b['id'])[0] < reads[0], 'constant consumers')
            require(ops == ['cbegin'] + ['ccopy']*count + ['cend'] and
                    positions('cend', id=b['id'])[0] < positions('dispatch', batch=2)[0], 'constant upload order')
    return dict(peak=peak, submissions=result['submits'], waits=len(waits), overlaps=len(select('edge')),
                pixels=[p['rgba'] for p in select('pixel')])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe', type=Path, default=Path('out/build/x64-relWithDebugInfo/bin/GPUBackendTester.exe'))
    parser.add_argument('--results', required=True, type=Path)
    parser.add_argument('--case', choices=CASES)
    args = parser.parse_args()
    dest = args.results.resolve()
    dest.mkdir(parents=True, exist_ok=False)
    results = {}
    for mode in ([args.case] if args.case else CASES):
        rows = run(args.exe.resolve(), dest / mode, mode, True)
        results[mode] = verify(rows, mode, True)
        print(mode, results[mode], flush=True)
        if mode in ('forward', 'reverse', 'texture', 'same'):
            rows = run(args.exe.resolve(), dest / (mode + '-off'), mode, False)
            if verify(rows, mode, False) != results[mode]:
                raise ValueError(mode + ': diagnostics changed behavior')
    (dest / 'summary.json').write_text(json.dumps(results, indent=2) + '\n', encoding='utf8')


if __name__ == '__main__':
    main()
