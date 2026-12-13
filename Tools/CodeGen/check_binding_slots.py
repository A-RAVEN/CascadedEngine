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
            assert lock.read_bytes() == before
        if error:
            assert proc.returncode != 0 and error in proc.stderr, proc.stderr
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
    assert original != emit(['float', 'int'], False), 'unlocked order did not drift'
    assert original == emit(['float', 'int'])
    native = cpp.read_text('utf8')
    assert native.index('__Set(') < native.index('__Set_2('), 'extern declaration order changed'
    assert collect(products)[owner] == initial
    # Reordering prototypes is harmless. Swapping the physical slots is not.
    declarations = re.findall(r'^extern "C" .*?__Set(?:_2)?\(.*?;$', native, re.M)
    assert len(declarations) == 2
    def swap(text, first, second):
        return text.replace(first, '@FIRST@').replace(second, first).replace('@FIRST@', second)
    cpp.write_text(swap(native, *declarations), encoding='utf8')
    assert not check_alignment(products), check_alignment(products)
    cpp.write_text(swap(native, '(*Set)', '(*Set_2)'), encoding='utf8')
    assert any('顺序不同' in p for p in check_alignment(products))
    cpp.write_text(native, encoding='utf8')
    print('PASS prototype reorder and physical slot mismatch')
    emit(['double', 'int', 'float'], error='Device::Set(double)')
    emit(['double', 'int', 'float'], False)
    update(lock, products, False)
    expanded = read_lock(lock)[owner]
    assert expanded[:-1] == initial and expanded[-1].name == 'Set_3'
    assert emit(['double', 'float', 'int']).rstrip().endswith('(*Set_3)(void*, double);')
    emit(['float', 'double'], error='Device::Set(int)')
    emit(['float', 'double'], False)
    update(lock, products, False)
    retired = read_lock(lock)[owner]
    assert retired[4].state == 'retired' and retired[5:] == expanded[5:]
    assert '(*Reserved_4)(void)' in emit(['double', 'float'])
    assert not check_alignment(products), check_alignment(products)
    assert '    nullptr,' in cpp.read_text('utf8') and ' Reserved_4' not in cs.read_text('utf8')
    emit(['int', 'double', 'float'], error='Device::Set(int)')
    emit(['int', 'double', 'float'], False)
    before = lock.read_bytes()
    try:
        update(lock, products, False)
    except ValueError as exc:
        assert 'retired' in str(exc)
    else:
        raise AssertionError('reused retired slot')
    assert before == lock.read_bytes()
    text = lock.read_text('utf8').replace('Device::Set(double)', 'Device::Set(float)')
    lock.write_text(text, encoding='utf8')
    try:
        validate(read_lock(lock))
    except ValueError as exc:
        assert 'duplicate signature' in str(exc)
    else:
        raise AssertionError('accepted duplicate signature')
    emit(['float', 'double'], error='method lock mismatch')
    print('PASS order, symbols, append, retirement, duplicate, read-only lock')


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
    cpp = (products/'test__IEvents.Bindings.cpp').read_text('utf8')
    cs = (products/'test__IEvents.Bindings.cs').read_text('utf8')
    model = json.loads((products/'test__IEvents.binding-model.json').read_text('utf8'))
    verify(model, cpp, cs)
    assert 'm_slots.Notify_2(m_user' in cpp and 'target.Notify(' in cs
    assert 'null, &OnReserved_Active, &OnTakeLastError, &OnNotify_2' in cs
    print('PASS reverse signature change, callback retirement and active reserved prefix')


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
