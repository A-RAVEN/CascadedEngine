"""Check managed/native EngineApi upgrades using isolated GPUBackendTester copies."""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = next(p for p in Path(__file__).resolve().parents if (p/'build.py').is_file())
TEST = 'TestScriptHost'
NATIVE = 'CSharpHost.dll'
MANAGED = 'Scripting.Managed.dll'


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def copy_runtime(source, dest):
    dest.mkdir(parents=True, exist_ok=False)
    for path in source.iterdir():
        if path.name in ('libclang.dll', 'Jolt.dll', 'WorkerTestHost.dll'):
            continue
        if path.is_file() and (path.suffix in ('.dll', '.json') or path.name == 'GPUBackendTester.exe'):
            shutil.copyfile(path, dest / path.name)
    for name in (NATIVE, MANAGED, 'GPUBackendTester.exe', 'Scripting.Managed.runtimeconfig.json', 'GameScripts.dll'):
        if not (dest/name).is_file():
            raise RuntimeError(f'Missing {source/name}')


def run(folder, native, managed, backend, selftest=None):
    # Both project-root discovery and test_output must stay inside this case.
    folder.mkdir()
    (folder/'CLAUDE.md').touch()
    (folder/'CAResources').mkdir()
    (folder/'CAAssets').mkdir()
    binary = folder/'bin'
    copy_runtime(native[0], binary)
    shutil.copyfile(managed[0]/MANAGED, binary/MANAGED)
    for filename, src in ((NATIVE, native), (MANAGED, managed)):
        if digest(binary/filename) != digest(src[0]/filename):
            raise RuntimeError(f'Wrong {filename} in {folder}')
    env = {k: v for k, v in os.environ.items() if not k.startswith('CASCADED_')}
    env['CASCADED_EDITOR'] = '0'
    if selftest:
        env['CASCADED_CSHARP_SELFTEST'] = selftest
    report = folder/'report.json'
    with (folder/'console.log').open('wb') as out:
        p = subprocess.run([binary/'GPUBackendTester.exe', '--backend', backend, '--test', TEST,
                            '--suite', 'quiet', '--headless', '2', '--report', report],
                           env=env, cwd=folder, stdout=out, stderr=subprocess.STDOUT, timeout=120)
    engine = native[1] + int(selftest == 'abi-mismatch')
    expected = managed[1]
    txt = '\n'.join(f.read_text('utf-8-sig', errors='replace') for f in
                    [folder/'console.log', folder/'test_output'/f'{TEST}.log'] if f.exists())
    ready = f'托管侧已启动：ABI 版本 {engine}、'
    mismatch = f'ABI 版本不符：引擎 {engine}，托管侧期望 {expected}'
    if selftest in ('size-mismatch', 'fingerprint-mismatch', 'fingerprint-missing'):
        if p.returncode != 3 or '托管侧已启动' in txt or '回调引擎 Echo' in txt:
            raise RuntimeError(f'{folder}: bad handshake accepted or unexpected exit {p.returncode}')
        if selftest == 'size-mismatch':
            message = '函数表大小不符：引擎 56 字节，托管侧 80 字节'
            if message not in txt or 'Boot 返回错误码 2' not in txt:
                raise RuntimeError(f'{folder}: expected size rejection before fingerprint access')
        else:
            hit = re.search(r'EngineApi 绑定指纹不符：引擎 0x([0-9A-F]{16})，托管侧期望 0x([0-9A-F]{16})', txt)
            if not hit or 'Boot 返回错误码 7' not in txt or '函数表 80 字节' not in txt:
                raise RuntimeError(f'{folder}: missing fingerprint rejection or changed size')
            actual, wanted = (int(x, 16) for x in hit.groups())
            if wanted == 0 or wanted == actual or (actual == 0) != (selftest == 'fingerprint-missing'):
                raise RuntimeError(f'{folder}: incorrect fingerprints {hit.group()}')
            if selftest == 'fingerprint-mismatch':
                detail = re.search(r'接口 (\w+(?:::\w+)+) 引擎 0x([0-9A-F]{16})，托管侧期望 0x([0-9A-F]{16})', txt)
                if not detail or detail[2] == detail[3]:
                    raise RuntimeError(f'{folder}: missing first mismatched binding')
                message = hit.group() + ' ' + detail.group()
            else:
                message = hit.group()
    elif engine == expected:
        if p.returncode or ready not in txt or not report.exists():
            raise RuntimeError(f'{folder}: expected ABI {engine} success, got {p.returncode}')
        rows = json.loads(report.read_text('utf-8-sig'))
        if [(row['name'], row['status']) for row in rows] != [(TEST, 'pass')]:
            raise RuntimeError(f'Bad report {rows}')
        message = f'ABI {engine} {TEST} pass'
    else:
        if p.returncode != 3 or 'Boot 返回错误码 1' not in txt or mismatch not in txt or '托管侧已启动' in txt:
            raise RuntimeError(f'{folder}: expected {mismatch}, got {p.returncode}')
        message = mismatch
    print(f'PASS {folder.name} exit={p.returncode} {message}', flush=True)
    shutil.rmtree(binary)  # Only the runtime copy in this fresh scratch case.


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--bin', type=Path, default=ROOT/'out/build/x64-debug/bin')
    parser.add_argument('--backend', choices=('vulkan', 'd3d12'), default='vulkan')
    parser.add_argument('--old-version', type=int, default=12)
    parser.add_argument('--new-version', type=int, default=13)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--snapshot', type=Path, help='New directory to save the old runtime')
    mode.add_argument('--baseline', type=Path, help='Previously saved runtime to pair with --bin')
    mode.add_argument('--handshake', action='store_true', help='Check v13 Debug rejection paths')
    mode.add_argument('--probe', action='store_true', help='Check current Debug runtime and ABI self-test')
    args = parser.parse_args()
    scratch = ROOT/'tmp'
    scratch.mkdir(exist_ok=True)
    work = Path(tempfile.mkdtemp(dir=scratch, prefix='api-upgrade-'))
    print(f'Case logs: {work}', flush=True)
    if args.handshake:
        new = (args.bin.resolve(), args.new_version)
        run(work/'current', new, new, args.backend)
        for mode in ('abi-mismatch', 'size-mismatch', 'fingerprint-missing', 'fingerprint-mismatch'):
            run(work/mode, new, new, args.backend, selftest=mode)
        return
    if args.snapshot:
        copy_runtime(args.bin.resolve(), args.snapshot)
        old = (args.snapshot.resolve(), args.old_version)
    else:
        old = ((args.baseline or args.bin).resolve(), args.old_version)
    print('Old pair:', digest(old[0]/NATIVE), digest(old[0]/MANAGED))
    run(work/'old', old, old, args.backend)
    if args.probe:
        run(work/'selftest', old, old, args.backend, selftest='abi-mismatch')
    if args.baseline:
        new = (args.bin.resolve(), args.new_version)
        if new[1] == old[1]:
            raise ValueError('Choose distinct ABI versions')
        print('New pair:', digest(new[0]/NATIVE), digest(new[0]/MANAGED))
        run(work/'upgrade', new, new, args.backend)
        run(work/'new-native-old-managed', new, old, args.backend)
        run(work/'old-native-new-managed', old, new, args.backend)
        run(work/'rollback', old, old, args.backend)


if __name__ == '__main__':
    main()
