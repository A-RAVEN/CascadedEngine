"""Join declarations, registration inputs and the ABI locks before inspecting products."""
from collections import Counter
from dataclasses import dataclass
import json
from pathlib import Path
import re

from binding_inputs import CODEGEN_BINDINGS, CODEGEN_REGISTRIES, UNNUMBERED_FIXTURES
from binding_slots import Slot, read_lock, validate

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


@dataclass
class Identity:
    owner: str
    header: Path
    line: int
    scope: str
    direction: str
    factory: bool
    slots: dict[str, Slot]

    def source(self):
        return '\n'.join(self.header.read_text('utf8').splitlines()[self.line - 1:])

    def methods(self):
        return {s.signature: method_name(s) for s in self.slots.values()
                if not s.signature.startswith('@') and s.state == 'live'}


def method_name(slot):
    return slot.signature.removeprefix(slot.owner + '::').split('(', 1)[0].split('<', 1)[0]


def lines(path):
    for line in path.read_text('utf-8-sig').splitlines():
        if line and not line.startswith('#'):
            yield line.split('\t')


def index_package(products, inputs=CODEGEN_BINDINGS, registries=CODEGEN_REGISTRIES,
                  fixtures=UNNUMBERED_FIXTURES, ids=HERE/'interface-ids.lock',
                  methods=HERE/'binding-methods.lock', root=ROOT):
    roles = {h: 'fixture' for h in fixtures}
    parts = {}
    for subdir, scope, inputs_by_tag in registries:
        for header, tag in inputs_by_tag:
            if header in roles:
                raise ValueError(f'{header}: conflicting binding sources')
            roles[header] = scope
            parts[header] = products/subdir/(tag + '.registry.part')
    if Counter(h for h, _, _ in inputs) != Counter(roles.keys()):
        raise ValueError('binding inputs must each have one declared source')
    locked = {}
    seen = set()
    scope = None
    for line in ids.read_text('utf-8-sig').splitlines():
        if line.startswith('# scope '):
            scope = line.split()[-1]
        if not line or line.startswith('#'):
            continue
        number, short, owner, header = line.split('\t')
        if (owner in locked or (scope, int(number)) in seen or short != owner.split('::')[-1]
                or header not in parts or roles[header] != scope):
            raise ValueError(f'{owner}: conflicting ID or source {scope} {number} {header}')
        seen.add((scope, int(number)))
        locked[owner] = header, line
    for header, part in parts.items():
        expected = {line for h, line in locked.values() if h == header}
        actual = {'\t'.join(row) for row in lines(part)}
        if not expected or expected != actual:
            raise ValueError(f'{header}: registry differs {sorted(expected ^ actual)}')

    rows = read_lock(methods)
    validate(rows)
    origins = json.loads((products/'binding-origins.json').read_text('utf8'))
    if not origins or origins.keys() != rows.keys() or locked.keys() - origins.keys():
        raise ValueError(f'declaration/lock mismatch {sorted((origins.keys() ^ rows.keys()) | (locked.keys() - origins.keys()))}')
    index = {}
    for owner, origin in origins.items():
        header = origin['header']
        if header not in roles or (locked[owner][0] != header if owner in locked else header not in fixtures):
            raise ValueError(f'{owner}: declaration source differs {header}')
        stem = owner.replace('::', '__')
        if stem in index:
            raise ValueError(f'{owner}: product name conflicts with {index[stem].owner}')
        slots = {(s.name if s.state == 'live' else f'Reserved_{n}'): s
                 for n, s in enumerate(rows[owner])}
        factory = any(s.signature == '@Create' and s.state == 'live' for s in rows[owner])
        ident = Identity(owner, root/header, origin['line'], roles[header], origin['direction'], factory, slots)
        if (set(origin) != {'header', 'line', 'factory', 'direction'} or factory != origin['factory']
                or any(s.direction != ident.direction for s in rows[owner])):
            raise ValueError(f'{owner}: invalid source, direction or factory metadata')
        declaration = ident.source().splitlines()[0]
        if ident.line < 1 or not re.search(r'\b(?:class|struct)\b.*\b' + re.escape(owner.split('::')[-1])
                                           + r'\b', declaration):
            raise ValueError(f'{owner}: missing declaration at {header}:{ident.line}')
        index[stem] = ident
    for suffix in ('.Bindings.cpp', '.binding-model.json'):
        found = {p.name.removesuffix(suffix) for p in products.glob('*' + suffix)
                 if p.name != 'BindingRegistry.Bindings.cpp'}
        if found != index.keys():
            raise ValueError(f'{suffix}: interface mismatch {sorted(found ^ index.keys())}')
    return index


def check_product(products, stem, ident):
    model = json.loads((products/(stem + '.binding-model.json')).read_text('utf8'))
    owner = ident.owner
    if model['interface'] != owner or model['direction'] != ident.direction:
        raise ValueError(f'{owner}: model owner/direction mismatch')
    cpp = (products/(stem + '.Bindings.cpp')).read_text('utf8')
    if f'#include "{ident.header.name}"' not in cpp:
        raise ValueError(f'{owner}: wrong include')
    reverse = ident.direction == 'reverse'
    for lang in ('cpp', 'cs'):
        text = (products/(stem + '.Bindings.' + lang)).read_text('utf8')
        markers = re.findall(r'CODEGEN-REVERSE-BINDING:\s*(\S+)', text)
        if markers != ([owner] if reverse else []):
            raise ValueError(f'{owner}: {lang} direction/marker mismatch')
    pattern = r'struct Slots\s*\{([^}]*)}' if reverse else rf'typedef struct {stem}Api_v2 \{{([^}}]*)}}'
    table = re.search(pattern, cpp)
    names = re.findall(r'\(\*(\w+)\)', table[1]) if table else []
    if names != list(ident.slots):
        raise ValueError(f'{owner}: physical slot mismatch {names} vs {list(ident.slots)}')
    if not reverse:
        code = re.sub(r'//[^\n]*|/\*.*?\*/', '', cpp, flags=re.S)
        initializer = re.search(rf'\b{stem}_api\s*=\s*\{{([^}}]*)}};', code)
        targets = [v.strip() for v in initializer[1].split(',') if v.strip()][2:] if initializer else []
        if len(targets) != len(names):
            raise ValueError(f'{owner}: incomplete API initializer')
        for (name, row), target in zip(ident.slots.items(), targets):
            if row.state == 'retired':
                expected_target = 'nullptr'
            elif row.signature in ('@LastErrorCode', '@LastErrorText'):
                expected_target = f'&{stem}_readError' + name.removeprefix('LastError')
            elif re.search(rf'\b{stem}_thunk_{name}\s*\(', code):
                expected_target = f'&{stem}_thunk_{name}'
            else:
                expected_target = f'&{stem}__{name}'
            if target != expected_target:
                raise ValueError(f'{owner}::{name}: API target {target}, expected {expected_target}')
    expected = Counter((s.name, s.signature) for s in ident.slots.values()
                       if s.state == 'live' and not s.signature.startswith('@'))
    actual = Counter((s['name'], m['signature']) for m in model['methods'] for s in m['slots'])
    if expected != actual:
        raise ValueError(f'{owner}: declared slots differ {expected - actual} / {actual - expected}')


def valid_factory(owner, cpp):
    """A factory allocates this exact type and returns the registered strong handle."""
    stem = owner.replace('::', '__')
    code = re.sub(r'\s+', '', re.sub(r'//[^\n]*|/\*.*?\*/', '', cpp, flags=re.S))
    head = f'staticuint64_t{stem}_thunk_Create(void*self)'
    body = (f'{{{stem}_clearError(self);std::shared_ptr<{owner}>object(new{owner}());'
            f'return{stem}_registerStrongHandle(self,std::static_pointer_cast<void>(object),"{owner}");}}')
    return code.count(head) == 1 and head + body in code and f'&{stem}_thunk_Create,' in code
