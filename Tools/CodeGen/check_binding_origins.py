"""Exercise real ID allocation, packaging and single-fault rejection on disposable copies."""
import argparse
import json
import re
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from binding_inputs import CODEGEN_BINDINGS, CODEGEN_REGISTRIES
from binding_slots import collect

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT))
import build


def run(args, cwd, expected=0, contains=()):
    proc = subprocess.run(args, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          encoding='utf8', errors='replace', timeout=150)
    print(subprocess.list2cmdline(args), 'exit', proc.returncode, flush=True)
    if proc.returncode != expected or any(word not in proc.stdout for word in contains):
        raise AssertionError(proc.stdout)
    print(proc.stdout if not expected else '\n'.join(
        line for line in proc.stdout.splitlines() if any(w in line for w in contains)))
    return proc.stdout


def declaration(ns, name, body):
    return f'namespace {ns} {{\nCA_BIND()\nclass {name} {{\npublic:\n{body}\n}};\n}}\n'


def audit_control(tool, work):
    # Keep the process exit, type names and both declarations fixed. Change only
    # the review coverage, independently of product generation and registration.
    audit = work/'audit.py'
    output = work/'audit-products'
    output.mkdir()
    for marker in ('CA_BIND', 'CA_BIND_REVERSE'):
        probe = work/'audit.h'
        probe.write_text('#define ' + marker + '(...)\n' + ''.join(
            declaration(ns, 'Probe', 'virtual int Read() = 0;').replace('CA_BIND', marker)
            for ns in ('first', 'second')))
        args = [tool, probe, '--emit-binding', '--out-dir', output, '--audit-script', audit, '-xc++', '-std=c++20']
        data = dict(interfaces=['first::Probe'], methods=['first::Probe::Read', 'second::Probe::Read'])
        def emit(status, *requires):
            audit.write_text('print(' + repr(json.dumps(data)) + ')\n')
            run(args, work, status, requires)
        emit(0, '审计表未覆盖 second::Probe')
        data['methods'].pop(0)
        emit(1, '拒绝 first::Probe::Read', '缺少审计结论')
        del data['interfaces']
        emit(1, '缺少有效 interfaces')


def replace_control(tool, work):
    dest = work/'headers'
    dest.mkdir()
    args = [tool, HERE/'TestEmit.h', 'EmitSample', '-I'+str(ROOT/'CACore/header'),
            '-I'+str(HERE/'clang_shim'), '-xc++', '-std=c++20']
    for name, flags in [('EmitSample.codegen.h', ['--emit-all', '--out-dir', dest]),
                        ('one.h', ['--emit-reflection', '-o', dest/'one.h'])]:
        path = dest/name
        run(args + flags, work)
        content = path.read_bytes()
        path.write_bytes(b'previous')
        path.chmod(0o444)
        try:
            run(args + flags, work, 7, ('could not move',))
            if path.read_bytes() != b'previous':
                raise AssertionError('failed replacement damaged old header')
        finally:
            path.chmod(0o666)
        run(args + flags, work)
        if path.read_bytes() != content:
            raise AssertionError('unexpected header after replacement')


def exercise(tool, original, work):
    replace_control(tool, work)
    audit_control(tool, work)
    products = work/'products'
    scripts = work/'Tools/CodeGen'
    shutil.copytree(original, products)
    scripts.mkdir(parents=True)
    for entry in HERE.iterdir():
        if entry.suffix in ('.py', '.h', '.lock', '.md', '.txt'):
            shutil.copyfile(entry, scripts/entry.name)
    for header, _, _ in CODEGEN_BINDINGS:
        (work/header).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT/header, work/header)
    (work/'CACore').mkdir(exist_ok=True)
    original_audit, = ROOT.glob('openspec/changes/**/evidence/bindable-audit.md')
    copy = work/original_audit.relative_to(ROOT)
    copy.parent.mkdir(parents=True)
    shutil.copyfile(original_audit, copy)
    audited = work/'CefWebView/header/CefWebView/ICefPanel.h'
    old = audited.read_bytes()
    audited.write_bytes(b'namespace shadow { class ICefPanel { public: int Read(); };\n'
                        b'CA_BIND_SKIP(Create, "other type")\n}\n' + old)
    try:
        run([sys.executable, '-B', scripts/'check_bindable_audit.py', '--json'], work, 0,
            ('"ok": true', 'cef_webview::ICefPanel::Create'))
    finally:
        audited.write_bytes(old)
    ids = scripts/'interface-ids.lock'
    methods = scripts/'binding-methods.lock'
    before = ids.read_text('utf8').splitlines()
    origins = json.loads((products/'binding-origins.json').read_text('utf8'))
    sample = '#pragma once\n#define CA_BIND(...)\n'
    source = sample + declaration('app', 'IBindRow01',
                                  'virtual int Create(int arg) = 0;\nvirtual int Create(float arg) = 0;')
    ordinary = ('UnregisterCallback', 'ReportCallbackError', 'GetFooLen', 'Foo', 'ReleaseFoo')
    source += declaration('other', 'IBindRow01', 'virtual int CountItems() = 0;\n' +
                          'virtual int Dispose(int arg) = 0;\nvirtual int Dispose(float arg) = 0;\n' +
                          '\n'.join(f'virtual int {method}(int arg) = 0;' for method in ordinary))
    source += declaration('other', 'Device', 'virtual int GetIndex() = 0;')
    source += declaration('other', 'IWindow', 'virtual int ReadInput() = 0;')
    source += declaration('app', 'Item', 'Item() = default;\nint Create(int x) { return x; }\nint Value() { return 3; }')
    source += declaration('other', 'IBindNativeShape', 'virtual int Read() = 0;')
    header = 'additional.h'
    (work/header).write_text(source)
    clang = ['-xc++', '-std=c++20']
    allocate = [tool, header, '--update-ids', '--lock', ids, '--scope', 'host', *clang]
    run(allocate, work)
    run(allocate, work)
    after = ids.read_text('utf8').splitlines()
    if [s for s in after if s in before and not s.startswith('#')] != [s for s in before if not s.startswith('#')]:
        raise AssertionError('preexisting ID changed')
    names = []
    listing = run([tool, header, '--list-bind-origins', *clang], work)
    for line in listing.splitlines():
        owner, loc, direction, ctor, abstract = line.split('\t')
        names.append(owner.replace('::', '__'))
        origins[owner] = dict(header=header, line=int(loc), direction=direction,
                              factory=ctor == '1' and abstract == '0')
    if set(names) != {'app__IBindRow01', 'other__IBindRow01', 'other__Device', 'other__IWindow', 'app__Item', 'other__IBindNativeShape'}:
        raise AssertionError(names)
    (products/'binding-origins.json').write_text(json.dumps(origins))
    with (scripts/'binding_inputs.py').open('a', encoding='utf8') as dest:
        dest.write(f'\nCODEGEN_BINDINGS.append(({header!r}, "additional", {names!r}))\n')
        dest.write(f'next(items for _, scope, items in CODEGEN_REGISTRIES if scope == "host").append(({header!r}, "additional"))\n')
    emit = [tool, header, '--emit-binding', '--out-dir', products, '--audit-script', HERE/'check_bindable_audit.py',
            '--registry-part', 'additional', '--registry-part-dir', products, '--id-lock', ids, '--id-scope', 'host']
    run(emit + clang, work)
    slots = collect(products)
    for method in ordinary:
        rows = [s for s in slots['other::IBindRow01'] if s.name == method]
        if len(rows) != 1 or rows[0].state != 'live' or rows[0].signature != f'other::IBindRow01::{method}(int) -> int':
            raise AssertionError((method, rows))
        print('Ordinary slot:', rows[0].line().strip())
    disposal_slots = []
    for arg in ('int', 'float'):
        row, = [s for s in slots['other::IBindRow01'] if s.state == 'live'
                and s.signature == f'other::IBindRow01::Dispose({arg}) -> int']
        print('Ordinary overload:', row.line().strip())
        disposal_slots.append(row.name)
    with methods.open('a', encoding='utf8') as dest:
        for stem in names:
            for slot in slots[stem.replace('__', '::')]:
                dest.write(slot.line())
    run(emit + ['--method-lock', methods] + clang, work)
    parts = [products/(tag+'.registry.part') for _, scope, inputs in CODEGEN_REGISTRIES
             if scope == 'host' for _, tag in inputs]
    part = products/'additional.registry.part'
    registry = [tool, '--emit-registry', '--out-dir', products, '--id-lock', ids, '--id-scope', 'host']
    for path in parts + [part]:
        registry += ['--registry-part-file', path]
    run(registry, work)
    table = (products/'BindingRegistry.Bindings.cpp').read_text('utf8')
    if 'api.window_interface_id = kBindingInterfaceIdcawindow__IWindow;' not in table:
        raise AssertionError('window ID overwritten')
    # Same physical products are compiled and then inspected by the production CLI.
    files = ' '.join(f'"{products}/{n}.Bindings.cpp"' for n in names)
    build.run_msvc(f'cl /nologo /std:c++20 /EHsc /utf-8 /Zs /I"{work}" {files}')
    run(['dotnet', 'build', ROOT/'Scripting/Managed/Scripting.Managed.csproj', '--no-restore',
         '-o', work/'assemblies', f'-p:CascadedBindingDir={products}', '-v:q'], work)
    run([sys.executable, '-B', scripts/'check_binding_model.py', '--product-dir', products, '--self-test'], work)
    originals = (ids.read_bytes(), methods.read_bytes())
    check = [sys.executable, '-B', scripts/'check_bindings.py', '--product-dir', products]
    run(check, work)
    run(check + ['--only', 'stubs'], work)

    def fault(file, old, new, reason, only='stubs'):
        path = products/file
        contents = path.read_bytes()
        text = contents.decode('utf8')
        if text.count(old) != 1:
            raise AssertionError((file, old, text.count(old)))
        path.write_bytes(text.replace(old, new).encode())
        try:
            for suffix in ([], ['--only', only]):
                run(check + suffix, work, 1, reason)
        finally:
            path.write_bytes(contents)

    # These are ordinary host declarations despite names shared with generated helpers.
    stem = 'other__IBindRow01'
    cs = (products/(stem + '.Bindings.cs')).read_text('utf8')
    for method in (*ordinary, *disposal_slots):
        line, = re.findall(rf"^ +public static delegate\* unmanaged<[^\n]+> {method};$", cs, re.M)
        fault(stem + '.Bindings.cs', line, '',
              (f"{stem}（native 字段层）：C++ 多 ['{method}']",), 'alignment')
        if method in ('UnregisterCallback', 'ReportCallbackError'):
            fault(stem + '.Bindings.cpp', f'return object->{method}(arg);', 'return 0;',
                  (f'other::IBindRow01::{method}：未转发',))

    if 'public void Dispose()' not in cs or 'public int Dispose(float arg)' not in cs:
        raise AssertionError('Missing cleanup or second overload')
    for gate, reason in [('surface', 'other::IBindRow01::Dispose：重载签名不符'),
                         ('alignment', 'other__IBindRow01：声明与托管表面不符')]:
        fault(stem + '.Bindings.cs', 'public int Dispose(int arg)', 'public int Renamed(int arg)',
              (reason,), gate)

    cef = 'cef_webview__ICefPanel.Bindings.cpp'
    call = 'return object->Create(width, height, urlText) ? 1 : 0;'
    for replacement in ('return 1;', 'return 1; ' + call, 'return (object->Create(width, height, urlText), 1);', 'object->Destroy(); return 1;', '// ' + call + '\n return 1;',
                        'auto value = object->Create(width, height, urlText); return (value, 1);',
                        'auto value = object->Create(width, height, urlText) ? 1 : 1; return value;',
                        'object->Create(width, height, urlText); return 1;'):
        fault(cef, call, replacement, ('cef_webview::ICefPanel::Create', '未转发'))
    fault(cef, '&cef_webview__ICefPanel_thunk_Create,', 'nullptr,',
          ('cef_webview::ICefPanel::Create', 'API target'))
    def swapped(file, a, b, reason, only):
        text = (products/file).read_bytes().decode('utf8')
        if a not in text or b not in text:
            raise AssertionError((a, b))
        fault(file, text, text.replace(a, '@SWAP@').replace(b, a).replace('@SWAP@', b), reason, only)
    swapped(cef, '&cef_webview__ICefPanel_thunk_ViewWidth,', '&cef_webview__ICefPanel_thunk_ViewHeight,',
            ('cef_webview::ICefPanel::ViewWidth', 'API target'), 'stubs')
    swapped('resource_management__ResourceImporter.Bindings.cpp',
            'm_slots.GetSourceDirectoryLen(m_user)', 'm_slots.GetDestDirectoryLen(m_user)',
            ('resource_management::ResourceImporter::GetSourceDirectory', '反向代理槽错配'), 'reverse_stubs')
    file = 'app__IBindRow01.Bindings.cpp'
    raw = (products/file).read_bytes().decode('utf8')
    fault(file, raw, raw.replace('return object->Create(arg);', 'return object->Create(static_cast<float>(arg));', 1),
          ('app::IBindRow01::Create', '未转发'))
    fault('app__IBindRow01.Bindings.cs', 'public int Create(float arg)', 'public int Create(double arg)',
          ('app::IBindRow01::Create', '重载签名'), 'surface')
    fault('app__Item.Bindings.cs', 'public static Item Create()', 'public Item Create()',
          ('app::Item::Create', '静态身份'), 'surface')
    fault(cef, '#pragma once', '// CODEGEN-REVERSE-BINDING: cef_webview::ICefPanel\n#pragma once',
          ('cef_webview::ICefPanel', 'direction'))
    fault('other__IBindRow01.Bindings.cpp', 'return object->CountItems();', '',
          ('other::IBindRow01::CountItems', '未转发'))
    fault('app__Item.Bindings.cpp', 'new app::Item()', 'nullptr', ('app::Item::Create', '合成构造'))
    fault('graphics_backend__GPUBuffer.Bindings.cs', 'public GPUBufferDescriptor GetDescriptor()',
          'public GPUBufferDescriptor Create()', ('graphics_backend::GPUBuffer', 'GetDescriptor'), 'surface')
    fault('resource_management__IResourceFactory.Bindings.cpp', 'm_slots.Create(m_user)', 'nullptr',
          ('resource_management::IResourceFactory::Create', '反向代理'), 'reverse_stubs')
    model = 'cef_webview__ICefPanel.binding-model.json'
    text = (products/model).read_bytes().decode('utf8')
    data = json.loads(text)
    data['methods'] = [m for m in data['methods'] if m['slot'] != 'Create']
    fault(model, text, json.dumps(data), ('cef_webview::ICefPanel', 'Create', 'declared slots'))
    text = (products/'binding-origins.json').read_bytes().decode('utf8')
    origins['app::IBindRow01']['header'] = 'Tools/CodeGen/BindableShapes.h'
    fault('binding-origins.json', text, json.dumps(origins), ('app::IBindRow01', 'source'))

    raw = part.read_bytes()
    lines = raw.decode('utf8').splitlines()
    rows = [s for s in lines if s and s[0].isdigit()]
    for replacement, reason in [
        ('', ('没有写出', 'app::IBindRow01')),
        (rows[0].replace(header, 'wrong.h'), ('来源头不符', 'app::IBindRow01')),
        (rows[1].split('\t')[0] + '\t' + rows[0].split('\t', 1)[1], ('重复', 'app::IBindRow01')),
    ]:
        part.write_text('\n'.join(replacement if s == rows[0] else s for s in lines)+'\n', encoding='utf8')
        run(registry, work, 1, reason)
    part.write_bytes(raw)
    (work/header).write_text(source.replace('namespace app {', 'namespace replacement {', 1))
    run(allocate, work, 1, ('改限定名', 'app::IBindRow01'))
    (work/header).write_text(source.replace(declaration('other', 'Device', 'virtual int GetIndex() = 0;'), ''))
    run(allocate, work, 1, ('候选编号不连续', 'Device'))
    (work/header).write_text(sample + declaration('ns1', 'Device', 'virtual int Read() = 0;'))
    run(allocate, work, 1, ('ns1::Device', 'fixture'))
    if originals != (ids.read_bytes(), methods.read_bytes()):
        raise AssertionError('lock mutated')
    print('ID, slot identity, compile and rejection checks passed')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--tool', required=True, type=Path)
    parser.add_argument('--product-dir', required=True, type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as folder:
        exercise(args.tool.resolve(), args.product_dir.resolve(), Path(folder))
