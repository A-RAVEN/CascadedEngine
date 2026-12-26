"""Verify native graph placement, submission and content. Run from any directory."""
import argparse
import hashlib
import json
import re
from pathlib import Path

import gpu_sync as gs


def require(ok, message):
    if not ok:
        raise ValueError(message)


def execute(folder, name, backend, **options):
    folder = folder.resolve()
    args = [str(gs.EXE), '--backend', backend, '--test', name, '--headless', '1', '--report', 'report.json']
    env = dict(CASCADED_EDITOR='0', CASCADED_TEST_OFFSCREEN='1', CASCADED_GPU_MEMORY_STATS='1',
               CASCADED_GPU_MEMORY_BACKEND=backend, CASCADED_GPU_MEMORY_RUN=folder.name)
    env.update(options)
    config = dict(args=args, env=env, sha256={p.name: hashlib.sha256(p.read_bytes()).hexdigest()
                  for p in [gs.EXE, *gs.EXE.parent.glob('*RenderBackend.dll')]})
    require(not folder.exists(), 'results already exist')
    try:
        with gs.memory.child_config(env):
            gs.regression.execute(args, folder, 180, 32 << 20, quiet=True)
        gs.regression.check_report(folder / 'report.json', [name])
        logs = '\n'.join(p.read_text(encoding='utf8', errors='replace') for p in folder.rglob('*.log'))
        for token in ('D3D12 ERROR', 'D3D12 CORRUPTION', 'DEVICE_REMOVED', 'DEVICE_HUNG',
                      'AccessViolationException', 'Validation Error', 'VUID-'):
            require(token.lower() not in logs.lower(), token)
        return (folder / f'test_output/{name}.log').read_text(encoding='utf8', errors='replace')
    finally:
        if folder.exists():
            (folder / 'config.json').write_text(json.dumps(config, indent=2), encoding='utf8')


def verify_release(section):
    head = re.search(r'graphBefore=(\d+) graphAfter=(\d+) slots=(\d+) objectsBefore=(\d+) objectsAfter=(\d+) '
                     r'allocationsBefore=(\d+) allocationsAfter=(\d+)', section)
    require(head, 'missing graph balance snapshot')
    before, after, count, objects_before, objects_after, allocations_before, allocations_after = map(int, head.groups())
    slots = [{k: int(v) for k, v in re.findall(r'(\w+)=(\d+)', line)}
             for line in re.findall(r'\[alloc-slot\] ([^\n]+)', section)]
    require(count > 0 and len(slots) == len({s["id"] for s in slots}) == count, 'slot inventory')
    retired = []
    for slot in slots:
        replaced = slot["next"] != slot["old"]
        require(slot["oldRetired"] in (0, 1) and slot["nextRetired"] in (0, 1), 'invalid retirement flag')
        if not slot["oldRetired"] and (replaced or slot["nextRetired"]):
            retired.append(slot)
        metrics = ("Bytes", "Bindings", "Allocations", "Virtual")
        if replaced:
            require(slot["next"] > slot["old"] and all(slot["next" + k] == 0 for k in metrics),
                    'failed cycle retained a graph allocation')
        else:
            require(slot["oldRetired"] <= slot["nextRetired"] and
                    all(slot["old" + k] == slot["next" + k] for k in metrics), 'existing cycle changed')
    for field, initial, final in (("oldBytes", before, after), ("oldBindings", objects_before, objects_after),
                                  ("oldAllocations", allocations_before, allocations_after)):
        require(initial - sum(s[field] for s in retired) == final, 'unbalanced graph allocation totals: ' + field)
    return slots


def challenge_release_snapshots(data):
    checked = set()
    for section in data.split('[alloc-test] begin=')[1:]:
        if '[alloc-slot]' not in section:
            continue
        for line in section.splitlines():
            if not line.startswith('[alloc-slot] '):
                continue
            slot = {k: int(v) for k, v in re.findall(r'(\w+)=(\d+)', line)}
            replaced = slot['next'] != slot['old']
            changes = []
            if slot['oldBytes'] and not slot['oldRetired'] and (replaced or slot['nextRetired']):
                changes.append(('previously-retired', 'oldRetired=0', 'oldRetired=1', 'unbalanced graph allocation totals'))
            if replaced and not slot['nextBindings']:
                changes.append(('retained-binding', 'nextBindings=0', 'nextBindings=1', 'failed cycle retained'))
            for name, original, corrupted, reason in changes:
                if name in checked:
                    continue
                bad = section.replace(line, line.replace(original, corrupted), 1)
                try:
                    verify_release(bad)
                except ValueError as exc:
                    require(reason in str(exc), f'{name}: unrelated rejection {exc}')
                    print('rejected', name, exc)
                    checked.add(name)
                else:
                    raise ValueError(f'accepted corrupt release ledger: {name}')
    return checked


def verify(data, probes, *, release_snapshots=True):
    stages = ('requirements', 'virtual', 'physical', 'placement')
    cases = [f'{prefix}{i+1}' for i in range(len(stages)) for prefix in ('fault', 'retry')] if probes else []
    cases += ['color32', 'sample32', 'color8', 'sample8', 'depth', 'sampleDepth', 'upload', 'sampleUpload',
              'invalidUav', 'finalizeUav', 'bufferUav', 'initial', 'externalUav', 'afterUav', 'externalDepth',
              'afterDepth', 'update', 'afterUpdate', 'missing', 'feedback', 'imageUav']
    require(('[alloc-values] checked=1' in data) == probes, 'wrong probe configuration')
    require(re.findall(r'\[alloc-test\] begin=(\w+)', data) == cases and
            re.findall(r'\[alloc-test\] end=(\w+)', data) == cases, 'incomplete graph cases')
    for name in cases:
        section = data.split('[alloc-test] begin=' + name + '\n')[1].split('[alloc-test] end=' + name + '\n')[0]

        def check(ok, what):
            require(ok, f'{name}: {what}')

        def records(kind):
            return [dict(re.findall(r'(\w+)=(\S+)', row)) for row in section.splitlines() if f'[alloc-{kind}]' in row]

        results = [event for event in records('test') if 'status' in event]
        check(len(results) == 1, 'one result')
        r = {k: int(v) for k, v in results[0].items()}
        placements = records('place')
        textures = [p for p in placements if int(p['format'])]
        complete = section.count('[alloc-test] complete=1')
        check(not r['present'], 'unexpected present')
        if name.startswith('fault') or name in ('invalidUav', 'externalUav', 'externalDepth', 'missing', 'feedback'):
            invalid = not name.startswith('fault') or name == 'fault1'
            check((r['status'], r['error']) == ((2, 8) if invalid else (5, 7)), 'error classification')
            check(not any(r[k] for k in ('submits', 'mask', 'signaled', 'completed', 'points')) and not complete,
                  'failed graph submitted')
            if probes:
                check(re.search(r'graphBefore=\d+ graphAfter=\d+', section), 'cleanup')
                if release_snapshots:
                    verify_release(section)
            if name in ('externalUav', 'externalDepth', 'missing', 'feedback'):
                reason = {'externalUav': 'requested=8 declared=33 flags=0',
                          'externalDepth': 'requested=64 declared=33 flags=0',
                          'missing': 'Unregistered graph image',
                          'feedback': 'Conflicting image usages in one pass'}[name]
                check(reason in section and 'stage=description' in section and not placements, 'description failure')
            elif name == 'invalidUav':
                check('Incompatible D3D12 depth and color usages' in section and 'stage=description' in section,
                      'missing conflict reason')
            else:
                stage = stages[int(name[-1])-1]
                check(re.findall(r'graph stage=(\w+)', section) == [stage], 'first failure stage')
                check(re.search(r'id=\d+ cycle=\d+ batch=\d+ usage=\d+ dimension=3 format=28 flags=1 '
                                r'width=321 height=197 .* size=\d+ alignment=\d+ .*hr=\d+', section), 'diagnostic')
                diagnostic = next(line for line in section.splitlines() if f'graph stage={stage} ' in line)
                numbers = {k: int(v) for k, v in re.findall(r'(\w+)=(\d+)\b', diagnostic)}
                check(numbers['id'] and numbers['cycle'] and numbers['alignment'] and
                      numbers['hr'] == (0 if stage == 'requirements' else 0x8007000E), 'native result')
                check(numbers['size'] == (1 << 64) - 1 if stage == 'requirements'
                      else 0 < numbers['size'] < (1 << 64) - 1, 'requirement')
                if stage in ('physical', 'placement'):
                    check(numbers['bytes'] >= numbers['size'] * 2, 'physical extent')
                check(len(textures) == int(stage == 'placement'), 'partial placement')
            continue
        check((r['status'], r['error']) == (3, 0) and r['submits'] > 0 and r['mask'] == r['signaled'] > 0
              and r['points'] and complete == 1, 'submission or completion')
        if name == 'bufferUav':
            check('[alloc-test] bufferWords=257\n' in section, 'word comparison')
            if probes:
                check(sorted(int(p['flags']) for p in placements if p['width'] == '1028' and p['format'] == '0')
                      == [0, 4], 'buffer flags')
            continue
        if name in ('initial', 'update'):
            check(not textures, 'external image reallocated')
            continue
        sequence = {'afterUav': 1, 'afterDepth': 1, 'afterUpdate': 4, 'imageUav': 0}
        if name in sequence:
            check(f'[alloc-test] pattern={sequence[name]} bytes=13588\n' in section, 'pattern')
            if name != 'imageUav':
                check(not textures, 'external image reallocated')
                continue
        sampled = name.startswith('sample') or name == 'imageUav'
        if name == 'imageUav':
            desc, size, views, draws = (28, 4), (79, 43), {'srv': 28, 'uav': 28}, 0
        elif 'depth' in name.lower():
            desc = (39, 2) if sampled else (40, 10)
            size, views, draws = (64, 64), {'dsv': 40}, 2
            if sampled:
                views['srv'] = 41
        elif name in ('upload', 'sampleUpload', 'finalizeUav'):
            desc = (28, 4 if name == 'finalizeUav' else 0)
            size, views, draws = (79, 43), {'srv': 28} if sampled else {}, 0
            if sampled:
                check('[alloc-test] uploadBytes=13588\n' in section, 'full upload comparison')
        else:
            desc = (2 if name.endswith('32') else 28, 1)
            size, views, draws = (2048, 2048) if desc[0] == 2 else (321, 197), {'rtv': desc[0]}, 2
            if sampled:
                views['srv'] = desc[0]
        if draws and (sampled or name == 'depth'):
            check(section.count('[alloc-test] pixel x=') == 3, 'draw and clear readback')
        if not probes:
            continue
        count = 2 if name.startswith('retry') else 1
        check(len(textures) == count and len({p['resource'] for p in textures}) == count, 'live textures')
        for p in textures:
            check(tuple(int(p[k]) for k in ('format', 'flags', 'width', 'height')) == desc + size, 'native desc')
            actual = {(v['type'], int(v['format'])) for v in records('view') if v['resource'] == p['resource']}
            check(actual == set(views.items()), f'views {actual}')
        check(len(records('draw')) == draws * count + sampled, 'actual draws')
    return cases


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--results', type=Path, required=True)
    parser.add_argument('--probes', action='store_true')
    args = parser.parse_args()
    data = execute(args.results, 'TestGraphAllocation', 'd3d12')
    cases = verify(data, args.probes, release_snapshots=args.probes)
    mutations = [('complete=1', 'complete=0')]
    if args.probes:
        mutations.extend([('format=2 flags=1 width=2048', 'format=2 flags=9 width=2048'), ('stage=physical', 'stage=placement')])
    for before, after in mutations:
        try:
            verify(data.replace(before, after), args.probes)
        except ValueError as exc:
            print('rejected', before, exc)
        else:
            raise ValueError(f'accepted mutation of {before}')
    if args.probes:
        print('release controls exercised:', sorted(challenge_release_snapshots(data)))
    print('verified', *cases)
