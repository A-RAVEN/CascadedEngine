"""Exercise build.py binding publication with real CodeGen and isolated inputs."""
import argparse
from contextlib import redirect_stdout
import hashlib
import io
from pathlib import Path
import shutil
import sys
import tempfile
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
import build


def contents(directory):
    return {p.relative_to(directory).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in directory.rglob('*') if p.is_file()}


def exercise(work, binaries):
    # Drive the real two-header emission path. The full-engine checker needs the
    # full production manifest, so its outcome is injected separately here.
    build.BUILD_DIR = work
    (work / 'bin').mkdir()
    for filename in ('CodeGen.exe', 'libclang.dll'):
        shutil.copyfile(binaries / filename, work / 'bin' / filename)
    (work / 'compile_commands.json').write_text('[]')
    build.CODEGEN_REGISTRIES = []
    build.CODEGEN_BINDINGS = []
    sources = work / 'headers'
    sources.mkdir()
    for name in ('First', 'Second'):
        h = sources / (name + '.h')
        h.write_text(f'#define CA_BIND(...)\nnamespace publish {{\nCA_BIND()\nclass {name} {{\n'
                     f'public:\n#include "{name}.inc"\n}};\n}}\n')
        (sources / (name + '.inc')).write_text('void One(int value) {}\n')
        build.CODEGEN_BINDINGS.append((h.as_posix(), name, ['publish__' + name]))

    directory = work / 'codegen/bindings'
    with patch.object(build, '_check_bindings', create=True, return_value=[]) as check:
        assert not build.build_bindings()
        initial = contents(directory)
        assert 'publish__First.Bindings.cs' in initial
        with redirect_stdout(io.StringIO()) as log:
            assert not build.build_bindings()
        assert contents(directory) == initial
        (sources / 'First.inc').write_text('void Two(int value) {}\n')
        (sources / 'Second.inc').write_text('void Bad( ;\n')
        failed = build.build_bindings()
        assert failed and 'Second' in str(failed), failed
        print('Expected rejection:', failed[0][:200])
        after = contents(directory)
        changed = [k for k in initial if after.get(k) != initial[k]]
        assert contents(directory) == initial, f'partial publication: {changed}'
        assert '[绑定清单]' not in log.getvalue(), 'incremental cache miss'
        (sources / 'Second.inc').write_text('void One(int value) {}\n')
        check.return_value = ['forced validation failure']
        assert build.build_bindings() == check.return_value
        assert contents(directory) == initial
        check.return_value = []
        rename = Path.rename

        def fail_switch(path, target):
            if target == directory and path.name == 'bindings':
                raise PermissionError('forced switch failure')
            return rename(path, target)

        with patch.object(Path, 'rename', fail_switch):
            try:
                build.build_bindings()
            except PermissionError as e:
                assert 'forced switch failure' in str(e)
            else:
                raise AssertionError('switch failure not propagated')
        assert contents(directory) == initial
        assert not build.build_bindings()
        new = contents(directory)
        assert new != initial and ' Two(' in (directory / 'publish__First.Bindings.cs').read_text('utf8')
        assert not build.build_bindings(force=True)
        assert contents(directory) == new
        (directory / 'publish__First.Bindings.cs').write_text('broken')
        assert not build.build_bindings()
        assert contents(directory) == new
        print('PASS: cache hit, transitive invalidation, parser/checker isolation, switch rollback, full equality, repair')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--bin', type=Path, default=ROOT/'out/build/x64-debug/bin')
    args = parser.parse_args()
    (ROOT/'tmp').mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=ROOT/'tmp', prefix='binding-publication-') as temp:
        exercise(Path(temp), args.bin)
