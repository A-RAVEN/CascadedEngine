"""Cross-check generated method descriptions against emitted tables and a prior release."""
import argparse
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
import re
import subprocess
import tempfile

from binding_identity import valid_factory

ROOT = Path(__file__).resolve().parents[2]
HELPERS = {'LastErrorCode', 'LastErrorText', 'ResolveHandle', 'ReleaseHandle',
           'UnregisterCallback', 'ReportCallbackError', 'ResolveTargetHandle', 'ReleaseTargetHandle'}


def verify(model, cpp, cs):
    name = model['interface']
    reverse = model['direction'] == 'reverse'
    pattern = r'struct Slots\s*\{([^}]*)}' if reverse else r'typedef struct \w+Api_v2 \{([^}]*)}'
    body = re.search(pattern, cpp)
    if not body:
        raise ValueError(f'{name}: no native table')
    members = re.findall(r'^\s*(.*?\(\*(\w+)\)\(.*?\))(?: = nullptr)?;', body[1], re.M)
    actual = {key: decl for decl, key in members}
    delegates = {field: sig for sig, field in re.findall(
        r'public static delegate\* unmanaged<(.+)> (\w+);', cs)}
    seen, keys = set(), set()
    for m in model['methods']:
        key = m['signature']
        if key in keys or not m['location'] or not m['reason']:
            raise ValueError(f'{key}: duplicate or incomplete method')
        keys.add(key)
        if bool(m['slots']) != (m['kind'] in ('direct', 'reverse')):
            raise ValueError(f'{key}: unexpected projection {m["kind"]}')
        for slot in m['slots']:
            field = slot['name']
            if field in seen or actual.get(field) != slot['native']:
                raise ValueError(f'{key}: native slot {field} differs')
            seen.add(field)
            if reverse:
                if slot['managed'] not in cs or 'On' + field not in cs:
                    raise ValueError(f'{key}: reverse delegate {field} missing')
            elif delegates.get(field) != slot['managed']:
                raise ValueError(f'{key}: managed slot {field} differs')
    missing = actual.keys() - seen - ({'TakeLastError'} if reverse else HELPERS)
    missing = {key for key in missing if not re.fullmatch(r'Reserved_\d+', key)}
    if not reverse and 'Create' in missing and valid_factory(name, cpp):
        missing.remove('Create')
    if missing:
        raise ValueError(f'{name}: unaccounted slots {sorted(missing)}')


def fixture(tool):
    source = """#define CA_BIND(...)
#define CA_BIND_SKIP(...)
namespace foreign { class Probe { public: int No(); }; }
#if 0
CA_BIND(9)
class Disabled {};
#endif
namespace sample {
using Count = int;
enum class Flags { A=1, B=(1 << 3), C=9 };
CA_BIND()
class Probe {
public:
    Count Eval(Count n=1 << 3);
    Flags Eval(Flags f) const;
    void Ignore();
    CA_BIND_SKIP(Ignore, "native only")
#if 0
    int Disabled();
#endif
};
}
namespace second {
CA_BIND()
class Probe {
public:
    float Other(float v);
};
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        header = directory/'probe.h'
        header.write_text(source, encoding='utf8')
        cmd = [tool.resolve(), header, '--emit-binding', '--out-dir', directory,
               '--audit-script', ROOT/'Tools/CodeGen/check_bindable_audit.py', '-xc++', '-std=c++20']
        subprocess.run(cmd, check=True)
        files = sorted(directory.glob('*.binding-model.json'))
        models = [json.loads(f.read_text(encoding='utf8')) for f in files]
        if [m['interface'] for m in models] != ['sample::Probe', 'second::Probe']:
            raise AssertionError(models)
        a, b, c = models[0]['methods']
        if a['signature'] != 'sample::Probe::Eval(int) -> int':
            raise AssertionError(a)
        if a['parameters'][0]['default'] != '1 << 3':
            raise AssertionError(a)
        if not ('sample::Flags' in b['signature'] and ' const' in b['signature']):
            raise AssertionError(b)
        if not (c['kind'] == 'excluded' and 'native only' in c['reason']):
            raise AssertionError(c)
        if not re.search(r'\bB\s*=\s*8\b', (directory/'sample__Flags.Bindings.cs').read_text(encoding='utf8')):
            raise AssertionError('emitted Flags.B must equal 8')
        print('alias, enum expression, overload, default argument, exclusion, namespaces, inactive branch OK')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--product-dir', type=Path)
    parser.add_argument('--baseline', type=Path)
    parser.add_argument('--fixture', type=Path, metavar='CODEGEN')
    parser.add_argument('--self-test', action='store_true')
    args = parser.parse_args()
    if args.fixture:
        fixture(args.fixture)
    root = args.product_dir
    if not root:
        if args.fixture:
            return
        parser.error('provide --product-dir or --fixture')
    counts = Counter()
    subjects = set()
    mutated = False
    for path in sorted(root.glob('*.binding-model.json')):
        stem = path.name.removesuffix('.binding-model.json')
        subjects.add(stem)
        model = json.loads(path.read_text(encoding='utf8'))
        cpp, cs = [(root/(stem+'.Bindings.'+suffix)).read_text(encoding='utf8') for suffix in ('cpp', 'cs')]
        verify(model, cpp, cs)
        counts.update(m['kind'] for m in model['methods'])
        if args.self_test and model['interface'] == 'ca_bind_fixture::IBindNativeShape':
            methods = model['methods']
            methods.remove(next(m for m in methods if m['slot'] == 'Overloaded_2'))
            try:
                verify(model, cpp, cs)
            except ValueError as err:
                if 'Overloaded_2' not in str(err):
                    raise
                print('Expected rejection:', err)
                mutated = True
    expected = {p.name.removesuffix('.Bindings.cpp') for p in root.glob('*.Bindings.cpp')
                if p.name != 'BindingRegistry.Bindings.cpp'}
    if not subjects or subjects != expected:
        raise ValueError(f'interface manifest mismatch: {sorted(expected ^ subjects)}')
    if args.self_test and not mutated:
        raise ValueError('mutation fixture missing')
    print(len(subjects), 'interfaces', dict(counts))
    if args.baseline:
        lines = args.baseline.read_text(encoding='utf8').splitlines()
        changed = [p for digest, p in (line.split('  ', 1) for line in lines)
                   if not (root/p).is_file() or sha256((root/p).read_bytes()).hexdigest() != digest]
        if changed:
            raise ValueError(f'changed products: {changed}')
        print(len(lines), 'prior products byte-identical')


if __name__ == '__main__':
    main()
