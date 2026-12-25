"""Exercise the real allocator and both emitters with reordered declarations."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile

from binding_fingerprint import binding_contract
from binding_slots import collect, read_lock, update, validate
from check_binding_model import verify
from check_bindings import check_alignment

ROOT = Path(__file__).resolve().parents[2]


def exercise(work, tool):
    header = work / 'probe.h'
    products = work / 'bindings'
    products.mkdir()
    lock = work / 'methods.lock'
    owner = 'test::Device'
    cpp = products / 'test__Device.Bindings.cpp'
    cs = cpp.with_suffix('.cs')
    manifest = products / 'test__Device.binding-model.json'

    def emit(types, locked=True, error=''):
        methods = '\n'.join(f'    void Set({t} arg);' for t in types)
        header.write_text('#define CA_BIND(...)\nnamespace test {\nCA_BIND()\nclass Device {\npublic:\n'
                          + methods + '\n};\n}\n', encoding='utf8')
        cmd = [tool, header, '--emit-binding', '--out-dir', products,
               '--audit-script', ROOT/'Tools/CodeGen/check_bindable_audit.py']
        if locked:
            cmd += ['--method-lock', lock]
            before = lock.read_bytes()
        proc = subprocess.run(cmd + ['-xc++', '-std=c++20'], capture_output=True, encoding='utf8',
                              errors='replace')
        if locked:
            if lock.read_bytes() != before:
                raise AssertionError('lock changed during generation')
        if error:
            if not (proc.returncode != 0 and error in proc.stderr):
                raise AssertionError(proc.stderr)
            print('Expected rejection:', error)
            return
        if proc.returncode:
            raise ValueError(proc.stderr)
        native, managed = cpp.read_text('utf8'), cs.read_text('utf8')
        verify(json.loads(manifest.read_text('utf8')), native, managed)
        return re.search(r'typedef struct test__DeviceApi_v2 \{([^}]+)', native)[1]

    original = emit(['int', 'float'], False)
    update(lock, products, True)
    initial = read_lock(lock)[owner]
    if original == emit(['float', 'int'], False):
        raise AssertionError('unlocked order did not drift')
    if original != emit(['float', 'int']):
        raise AssertionError('locked overload order drifted')
    native = cpp.read_text('utf8')
    if native.index('__Set(') >= native.index('__Set_2('):
        raise AssertionError('extern declaration order changed')
    if collect(products)[owner] != initial:
        raise AssertionError('collected slots differ from lock')
    # Reordering prototypes is harmless. Swapping the physical slots is not.
    declarations = re.findall(r'^extern "C" .*?__Set(?:_2)?\(.*?;$', native, re.M)
    if len(declarations) != 2:
        raise AssertionError('missing overload prototypes')
    def swap(text, first, second):
        return text.replace(first, '@FIRST@').replace(second, first).replace('@FIRST@', second)
    cpp.write_text(swap(native, *declarations), encoding='utf8')
    problems = check_alignment(products)
    if problems:
        raise AssertionError(problems)
    cpp.write_text(swap(native, '(*Set)', '(*Set_2)'), encoding='utf8')
    if not any('顺序不同' in p for p in check_alignment(products)):
        raise AssertionError('missed physical slot mismatch')
    cpp.write_text(native, encoding='utf8')
    print('Checked prototype reorder and physical slot mismatch')
    emit(['double', 'int', 'float'], error='Device::Set(double)')
    emit(['double', 'int', 'float'], False)
    update(lock, products, False)
    expanded = read_lock(lock)[owner]
    if not (expanded[:-1] == initial and expanded[-1].name == 'Set_3'):
        raise AssertionError('appended overload corrupted prior slots')
    if not emit(['double', 'float', 'int']).rstrip().endswith('(*Set_3)(void*, double);'):
        raise AssertionError('missing appended declaration')
    emit(['float', 'double'], error='Device::Set(int)')
    emit(['float', 'double'], False)
    update(lock, products, False)
    retired = read_lock(lock)[owner]
    if not (retired[4].state == 'retired' and retired[5:] == expanded[5:]):
        raise AssertionError('retirement shifted following slots')
    if '(*Reserved_4)(void)' not in emit(['double', 'float']):
        raise AssertionError('missing reserved declaration')
    problems = check_alignment(products)
    if problems:
        raise AssertionError(problems)
    if not ('    nullptr,' in cpp.read_text('utf8') and ' Reserved_4' not in cs.read_text('utf8')):
        raise AssertionError('retired slot still exposed')
    emit(['int', 'double', 'float'], error='Device::Set(int)')
    emit(['int', 'double', 'float'], False)
    before = lock.read_bytes()
    try:
        update(lock, products, False)
    except ValueError as exc:
        if 'retired' not in str(exc):
            raise AssertionError('unexpected retirement diagnostic')
    else:
        raise AssertionError('reused retired slot')
    if before != lock.read_bytes():
        raise AssertionError('rejected update modified lock')
    text = lock.read_text('utf8').replace('Device::Set(double)', 'Device::Set(float)')
    lock.write_text(text, encoding='utf8')
    try:
        validate(read_lock(lock))
    except ValueError as exc:
        if 'duplicate signature' not in str(exc):
            raise AssertionError('unexpected duplicate diagnostic')
    else:
        raise AssertionError('accepted duplicate signature')
    emit(['float', 'double'], error='method lock mismatch')
    print('Checked order, symbols, append, retirement, duplicate, read-only lock')


def reverse_change(work, tool):
    header = work / 'callback.h'
    products = work / 'callbacks'
    products.mkdir()
    lock = work / 'callbacks.lock'

    def emit(t, locked=False):
        header.write_text(f"""#define CA_BIND_REVERSE(...)
namespace test {{
CA_BIND_REVERSE()
class IEvents {{
public:
    virtual void Notify({t} code) = 0;
    virtual void Reserved_Active() = 0;
}};
}}
""", encoding='utf8')
        cmd = [tool, header, '--emit-binding', '--out-dir', products,
               '--audit-script', ROOT/'Tools/CodeGen/check_bindable_audit.py']
        if locked:
            cmd += ['--method-lock', lock]
        p = subprocess.run(cmd + ['-xc++', '-std=c++20'], capture_output=True, encoding='utf8',
                           errors='replace')
        if p.returncode:
            raise ValueError(p.stderr)

    emit('int')
    update(lock, products, True)
    emit('float')
    update(lock, products, False)
    emit('float', True)
    verify_callbacks(products)


def verify_callbacks(products):
    cpp = (products/'test__IEvents.Bindings.cpp').read_text('utf8')
    cs = (products/'test__IEvents.Bindings.cs').read_text('utf8')
    model = json.loads((products/'test__IEvents.binding-model.json').read_text('utf8'))
    verify(model, cpp, cs)
    if not ('m_slots.Notify_2(m_user' in cpp and 'target.Notify(' in cs):
        raise AssertionError('reverse Notify call changed')
    # Both creation paths must use the locked callback sequence. A correct
    # borrowed path must not hide a broken strong path (or vice versa).
    expected = ["(void*)GCHandle.ToIntPtr(keepAlive)", "null", "&OnReserved_Active",
                "&OnTakeLastError", "&OnNotify_2", "&OnReleaseUser"]
    for entry, tail in (("CreateImplSlot", []), ("CreateProxySlot", ["&borrowHandle"])):
        calls = re.findall(r"\b" + entry + r"\(([^;]+)\)\s*;", cs)
        if len(calls) != 1 or [arg.strip() for arg in calls[0].split(",")] != expected + tail:
            raise AssertionError(f"incorrect reverse callback slots in {entry}")
    print('Checked reverse signature change, callback retirement and active reserved prefix')


def compare(before, after, lock_path):
    # Compare method slots and their binary layouts, not the outer EngineApi
    # envelope, whose version and size must change during this migration.
    old = binding_contract(before)
    new = binding_contract(after)
    for section in ('interfaces', 'wire'):
        if old[section] != new[section]:
            changed = [key for key in old[section].keys() | new[section].keys()
                       if old[section].get(key) != new[section].get(key)]
            raise ValueError(f'{section} changed: {changed}')
    for scope, registry in old['registries'].items():
        if registry['ids'] != new['registries'][scope]['ids']:
            raise ValueError(f'interface IDs changed in {scope}')
        print(scope, len(registry['ids']), 'interface IDs unchanged')
    old_slots = collect(before)
    if old_slots != collect(after) or old_slots != read_lock(lock_path):
        raise ValueError('slot offset, export symbol or canonical signature changed')
    print(len(old_slots), 'interfaces,', sum(map(len, old_slots.values())), 'physical slots unchanged')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tool', type=Path, default=ROOT/'out/build/x64-debug/bin/CodeGen.exe')
    parser.add_argument('--baseline', type=Path, help='A2 product directory for initial migration only')
    parser.add_argument('--product-dir', type=Path, default=ROOT/'out/build/x64-debug/codegen/bindings')
    args = parser.parse_args()
    if args.baseline:
        compare(args.baseline, args.product_dir, Path(__file__).with_name('binding-methods.lock'))
    with tempfile.TemporaryDirectory() as temp:
        reverse_change(Path(temp), args.tool.resolve())
        exercise(Path(temp), args.tool.resolve())


if __name__ == '__main__':
    main()
