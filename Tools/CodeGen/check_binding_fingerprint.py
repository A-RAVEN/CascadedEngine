"""Exercise the fingerprint against generated files, changing only a scratch copy."""
import argparse
from contextlib import contextmanager
import json
from pathlib import Path
import re
import shutil
import tempfile

from binding_fingerprint import binding_contract, fingerprint, interface_fingerprints, write_fingerprints


@contextmanager
def edited(path, transform):
    original = path.read_bytes()
    text = path.read_text('utf8')
    changed = transform(text)
    if text == changed:
        raise ValueError('Mutation no longer exercises ' + str(path))
    try:
        path.write_bytes(changed.encode('utf8'))
        yield
    finally:
        path.write_bytes(original)


def check(d):
    graph = d/'graphics_backend__GPUGraph.Bindings.cpp'
    managed = graph.with_suffix('.cs')
    model = d/'graphics_backend__GPUGraph.binding-model.json'
    registry = d/'BindingRegistry.Bindings.h'
    part = d/'native-graph.registry.part'
    cpp = d/'BindingFingerprints.h'
    cs = d/'BindingFingerprints.Bindings.cs'
    contract = binding_contract(d)
    expected = fingerprint(contract)
    write_fingerprints(d)
    before = cpp.read_bytes(), cs.read_bytes()
    write_fingerprints(d)
    if before != (cpp.read_bytes(), cs.read_bytes()):
        raise AssertionError('generated fingerprints changed on repeat')
    if not (f'0x{expected:016X}'.encode() in before[0] and f'0x{expected:016X}'.encode() in before[1]):
        raise AssertionError('native and managed fingerprint mismatch')
    normal, debug = cpp.read_text('utf8').split('#if defined(_DEBUG)')
    if f'0x{expected:016X}' in debug:
        raise AssertionError('debug fingerprint did not change')
    pairs = lambda text: dict(re.findall(r'"([^"]+)", 0x(\w{16})ULL', text))
    changed = [k for k, value in pairs(normal).items() if pairs(debug)[k] != value]
    if not (len(changed) == 1 and changed[0] in contract['interfaces']):
        raise AssertionError('expected exactly one modified interface')
    print(f'Checked deterministic 0x{expected:016X}, debug difference in {changed[0]}')

    def verify(label, differs=True):
        updated = binding_contract(d)
        if (fingerprint(updated) != expected) != differs:
            raise AssertionError(label)
        if (interface_fingerprints(updated) != interface_fingerprints(contract)) != differs:
            raise AssertionError(label)
        print('Checked', label)

    m = json.loads(model.read_text('utf8'))
    m['methods'].reverse()
    method = next(item for item in m['methods'] if item['slot'] == 'Rast')
    method['location'] = 'Unrelated/File.h:90:14'
    method['parameters'][0].update(name='otherName', default='otherValue')
    with edited(model, lambda _: json.dumps(m)):
        verify('path, parameter names, defaults and declaration order ignored', False)
    for obj, key in [(method, 'signature'), (method['parameters'][0], 'passing'), (m, 'direction')]:
        saved = obj[key]
        obj[key] = 'changed'
        with edited(model, lambda _: json.dumps(m)):
            verify(key)
        obj[key] = saved

    for file, old, new, differs in [
        (registry, 'int32_t (*echo)(int32_t value)', 'int32_t (*echo)(int32_t renamed)', False),
        (d/'ca_bind_fixture__IBindReverseShape.Bindings.cpp', 'int32_t left', 'int32_t changed', False),
        (managed, 'public ulong count;\n            public ulong stride;',
         'public ulong stride;\n            public ulong count;', True),
        (graph, '2u, (uint32_t)sizeof(graphics_backend__GPUGraphApi_v2)',
         '3u, (uint32_t)sizeof(graphics_backend__GPUGraphApi_v2)', True),
        (d/'ca_bind_fixture__IBindReverseShape.Bindings.cpp', 'table.abi_version = 2u;',
         'table.abi_version = 3u;', True),
        (managed, '(table + 40);', '(table + 41);', True),
        (managed, 'delegate* unmanaged<', 'delegate* unmanaged[Cdecl]<', True),
        (graph, 'void (*Rast)(void*, uint8_t const*, uint64_t)', 'void (*Rast)(void*, uint8_t const*, double)', True),
        (graph, 'offsetof(GPUBufferDescriptorC, stride) == 8', 'offsetof(GPUBufferDescriptorC, stride) == 9', True),
        (d/'graphics_backend__RenderPass.BindingCodec.h', 'obj.loadOp', 'obj.other', True),
        (d/'graphics_backend__DrawCall.Bindings.cs', 'm_BoundVertexBuffers', 'm_NewBuffers', True),
    ]:
        with edited(file, lambda s: s.replace(old, new)):
            verify(file.name + ' ' + old, differs)

    with edited(part, lambda s: s.replace('4\tGPUGraph\t', '104\tGPUGraph\t')):
        try:
            write_fingerprints(d)
        except ValueError as exc:
            if 'Registration fragments' not in str(exc):
                raise AssertionError('unexpected registration diagnostic')
        else:
            raise AssertionError('Accepted inconsistent registration')
        if before != (cpp.read_bytes(), cs.read_bytes()):
            raise AssertionError('failed generation changed the published fingerprints')
        with edited(registry, lambda s: s.replace('GPUGraph = 4u;', 'GPUGraph = 104u;')):
            verify('registration number')

    with edited(graph, lambda s: s.replace('&graphics_backend__GPUGraph_thunk_Rast,', 'nullptr,')):
        verify('retirement retains declaration and nulls target')
        m['methods'].remove(method)
        with edited(model, lambda _: json.dumps(m)):
            verify('retirement after method removal')

    def append(text):
        end = '} graphics_backend__GPUGraphApi_v2;'
        text = text.replace(end, '    void (*Extra)(void*);\n' + end)
        pos = text.index('};', text.index('const graphics_backend__GPUGraph_api = {'))
        return text[:pos] + '    &extra,\n' + text[pos:]
    with edited(graph, append):
        verify('append slot')


if __name__ == '__main__':
    root = next(p for p in Path(__file__).resolve().parents if (p/'build.py').exists())
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--product-dir', type=Path, default=root/'out/build/x64-debug/codegen/bindings')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        check(shutil.copytree(args.product_dir, Path(tmp)/'bindings'))
