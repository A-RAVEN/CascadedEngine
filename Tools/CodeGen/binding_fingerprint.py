"""Hash generated binding contracts after slot allocation, before publication."""
import hashlib
import json
from pathlib import Path
import re


def _hash(value):
    data = json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(',', ':')).encode('utf8')
    return hashlib.sha256(data).digest()


def _compact(text):
    return ' '.join(text.split())


def _prototype(text):
    """The emitter uses C scalar/mirror names and postfix pointers. Preserve
    callback member names and order, discard argument names (also nested)."""
    return re.sub(r'(?<=[(,])\s*(\w+(?: const)?\**)\s+(?!const\b)\w+(?=[,)])',
                  r'\1', _compact(text)).replace(', ', ',').rstrip(';')


def _methods(model):
    result = {}
    for method in model['methods']:
        if method['kind'] not in ('direct', 'reverse'):
            continue
        signature = method['signature']
        if signature in result:
            raise ValueError('Duplicate method key ' + signature)
        result[signature] = {
            'kind': method['kind'], 'self': method['self'], 'slot': method['slot'],
            'passing': [p['passing'] for p in method['parameters']],
            'return': method['abiReturn'], 'params': [_prototype(x) for x in method['abiParams']],
            'slots': sorted((s['name'], _prototype(s['native']), _compact(s['managed']))
                            for s in method.get('slots', [])),
        }
    return result


def _table(model, cpp, cs):
    # Parse only the generated ABI grammar. The native declaration order IS
    # layout, in contrast to the order of methods in the input C++ header.
    table = re.search(r'typedef struct (\w+Api_v\d+) \{(.*?)\}\s*\1;', cpp, re.S)
    if not table:
        raise ValueError('Missing native table for ' + model['interface'])
    fields = [_prototype(f) for f in table[2].split(';') if f.strip()]
    if fields[:2] != ['uint32_t abi_version', 'uint32_t size']:
        raise ValueError('Unexpected header for ' + table[1])
    slots = []
    for index, field in enumerate(fields[2:]):
        name = re.search(r'\(\*(\w+)\)', field)
        if not name:
            raise ValueError('Unknown table member ' + field)
        slots.append((8 + index * 8, name[1], field))
    # The allocator may retire a slot without changing its declaration.
    init = re.search(r'static ' + table[1] + r' const \w+_api = \{(.*?)\};', cpp, re.S)
    inactive = []
    if init:
        entries = [v.strip() for v in init[1].strip().rstrip(',').split(',')]
        if len(entries) != len(fields):
            raise ValueError('Wrong initializer size for ' + table[1])
        version = entries[0]
        inactive = [index for index, v in enumerate(entries[2:]) if v == 'nullptr']
    else:
        version = re.search(r'table\.abi_version\s*=\s*(\w+);', cpp)[1]
    # Capture actual managed calling conventions and bind offsets as well.
    bindings = re.findall(r'^\s*(\w+) = (.*delegate\* unmanaged.*\(table \+ \d+\);)', cs, re.M)
    if not bindings:
        raise ValueError('Missing managed slot offsets for ' + table[1])
    return {
        'records': sorted(re.findall(r'"(\w+)\.BindingCodec\.h"', cpp)), 'direction': model['direction'], 'signature': _methods(model), 'table': table[1],
        'version': version,
        'managed_mirrors': sorted(_compact(m) for m in re.findall(
            r'\[StructLayout\([^\]]+\)\]\s*internal (?:unsafe )?struct \w+C\s*\{[^{}]*\}', cs)),
        'native': slots, 'inactive': inactive, 'managed': sorted(bindings),
        'layout': sorted(re.findall(r'static_assert\(((?:sizeof|offsetof)\([^)]+\) == \d+)', cpp)),
        'mirrors': sorted(_compact(m) for m in re.findall(r'typedef struct \w+C \{[^{}]*\}', cpp)),
        'handles': sorted(re.findall(r'HANDLE_(\w+_BITS) = (\d+)u;', cpp)),
    }


def _registry(folder, interfaces):
    header = (folder / 'BindingRegistry.Bindings.h').read_text('utf8')
    records = []
    for part in folder.glob('*.registry.part'):
        for line in part.read_text('utf8').splitlines():
            if line and not line.startswith('#'):
                number, _, name, _ = line.split('\t', 3)
                if name not in interfaces:
                    raise ValueError('Unmodeled registry entry ' + name)
                records.append((int(number), name))
    generated = sorted((int(number), name) for number, name in re.findall(
        r'kBindingInterfaceId\w+ = (\d+)u;\s*//\s*(\S+)', header))
    if not records or sorted(records) != generated:
        raise ValueError('Registration fragments differ from ' + str(folder))
    api = re.search(r'struct EngineApi\s*\{(.*?)\};', header, re.S)
    if not api:
        raise ValueError('Missing EngineApi')
    return {
        'ids': generated,
        'versions': sorted(re.findall(r'(kBindingInterfaceTableVersion|kEngineApiVersion|kEngineApiSize) = (\d+)u;', header)),
        'fields': [_prototype(f) for f in api[1].split(';') if f.strip()],
    }


def binding_contract(product_dir):
    interfaces = {}
    for path in product_dir.glob('*.binding-model.json'):
        model = json.loads(path.read_text('utf8'))
        stem = path.name.removesuffix('.binding-model.json')
        name = model['interface']
        if name in interfaces:
            raise ValueError('Duplicate interface ' + name)
        cpp = (product_dir / (stem + '.Bindings.cpp')).read_text('utf8')
        cs = (product_dir / (stem + '.Bindings.cs')).read_text('utf8')
        interfaces[name] = _table(model, cpp, cs)
    # Nested element types have no individual layout hash. Include field order,
    # wire widths, enum values and both generated codec bodies without source
    # comments or header paths. No method source locations reach this object.
    wire = {}
    for pattern in ('*.BindingCodec.h', '*.Bindings.cs'):
        for path in product_dir.glob(pattern):
            if path.name in ('BindingFingerprints.Bindings.cs', 'EngineApi.Bindings.cs',
                             'EngineApi.Editor.Bindings.cs', 'GraphRecord.Bindings.cs'):
                continue
            if path.with_suffix('.cpp').exists():
                continue
            text = re.sub(r'//[^\n]*|^\s*#.*$', '', path.read_text('utf8'), flags=re.M)
            wire[path.name.split('.')[0] + path.suffix] = _hash(_compact(text)).hex()
    registries = {'host': _registry(product_dir, interfaces)}
    if (product_dir / 'fixture').is_dir():
        registries['fixture'] = _registry(product_dir / 'fixture', interfaces)
    return {'schema': 1, 'target': 'win64', 'interfaces': interfaces, 'wire': wire, 'registries': registries}


def fingerprint(contract):
    value = int.from_bytes(_hash(contract)[:8], 'big')
    if not value:
        raise ValueError('A zero fingerprint is reserved for missing data')
    return value


def interface_fingerprints(contract):
    result = {}
    for name, table in contract['interfaces'].items():
        registrations = [(key, number, registry['versions'])
                         for key, registry in sorted(contract['registries'].items())
                         for number, interface in registry['ids'] if name == interface]
        codecs = {key: digest for key, digest in contract['wire'].items()
                  if key.split('.')[0] in table['records']}
        result[name] = fingerprint([table, registrations, codecs])
    for key, value in contract['wire'].items():
        result['record ' + key.split('.')[0].replace('__', '::') + key[key.index('.'):]] = fingerprint(value)
    return dict(sorted(result.items()))


def _diagnostics(symbol, values):
    entries = ''.join(f'    {{"{name}", 0x{value:016X}ULL}},\n' for name, value in values.items())
    return f'inline constexpr BindingFingerprintEntry {symbol}[] = {{\n{entries}}};\n'


def write_fingerprints(product_dir: Path) -> None:
    contract = binding_contract(product_dir)
    expected = fingerprint(contract)
    values = interface_fingerprints(contract)
    if not 0 < len(values) <= 4096:
        raise ValueError('Expected 1..4096 binding diagnostics')
    # Debug-only witness: change the register class of one integer argument,
    # preserving table size, member offsets and the managed side of the pair.
    for _, name in contract['registries']['host']['ids']:
        table = contract['interfaces'][name]
        methods = {method['slot'] for method in table['signature'].values()}
        for i, (offset, slot, field) in enumerate(table['native']):
            if slot not in methods:
                continue
            changed = re.sub(r'([,(])u?int(32|64)_t(?=[,)])',
                             lambda m: m[1] + ('double' if m[2] == '64' else 'float'), field, count=1)
            if changed != field:
                table['native'][i] = (offset, slot, changed)
                break
        else:
            continue
        break
    else:
        raise ValueError('No integer argument for the incompatible ABI test')
    incompatible = fingerprint(contract)
    different = interface_fingerprints(contract)
    native = ('#pragma once\n#include <stdint.h>\n'
              'struct BindingFingerprintEntry { char const* name; uint64_t value; };\n'
              'static_assert(sizeof(BindingFingerprintEntry) == 16);\n'
              f'inline constexpr uint64_t kBindingFingerprint = 0x{expected:016X}ULL;\n'
              f'inline constexpr uint64_t kBindingFingerprintCount = {len(values)}ULL;\n'
              + _diagnostics('kBindingFingerprints', values) +
              '#if defined(_DEBUG)\n'
              f'inline constexpr uint64_t kIncompatibleFingerprint = 0x{incompatible:016X}ULL;\n'
              + _diagnostics('kIncompatibleFingerprints', different) +
              '#endif\n')
    entries = ''.join(f'            ("{name}", 0x{value:016X}UL),\n' for name, value in values.items())
    managed = ('namespace Scripting.Managed\n{\n    internal static class BindingFingerprints\n    {\n'
               f'        internal const ulong Expected = 0x{expected:016X}UL;\n'
               '        internal static readonly (string Name, ulong Value)[] Entries =\n        {\n'
               + entries + '        };\n    }\n}\n')
    (product_dir/'BindingFingerprints.h').write_bytes(native.encode('utf8'))
    (product_dir/'BindingFingerprints.Bindings.cs').write_bytes(managed.encode('utf8'))
    if 'fixture' in contract['registries']:
        (product_dir/'fixture/BindingFingerprints.h').write_bytes(native.encode('utf8'))
