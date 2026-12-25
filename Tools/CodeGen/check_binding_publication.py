"""Exercise build.py binding publication with real CodeGen and isolated inputs."""
import argparse
from contextlib import redirect_stdout
import hashlib
import io
import re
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
    (work / 'bin').mkdir()
    for filename in ('CodeGen.exe', 'libclang.dll'):
        shutil.copyfile(binaries / filename, work / 'bin' / filename)
    (work / 'compile_commands.json').write_text('[]')
    headers = []
    sources = work / 'headers'
    sources.mkdir()
    for name in ('First', 'Second'):
        h = sources / (name + '.h')
        h.write_text(f'#define CA_BIND(...)\nnamespace publish {{\nCA_BIND()\nclass {name} {{\n'
                     f'public:\n#include "{name}.inc"\n}};\n}}\n')
        (sources / (name + '.inc')).write_text('void One(int value) {}\n')
        headers.append((h.as_posix(), name, ['publish__' + name]))

    directory = work / 'packages/bindings'
    validation_errors = []
    validated = []

    def validate(products):
        validated.append(products)
        if not (products / 'publish__Second.Bindings.cs').is_file():
            raise AssertionError('missing generated second interface')
        return validation_errors.copy()

    def publish(force=False):
        return build.publish_binding_package(work, headers, [], validate, force=force)

    if publish():
        raise AssertionError('unexpected publication failure')
    initial = contents(directory)
    header, label, _ = headers[0]
    for inputs, registries in (
        (headers, [("../elsewhere", "host", [(header, "first")])]),
        (headers, [("", "host", [(header, "../unexpected")])]),
        ([(header, label, ["../product"])], []),
        (headers, [(str(work / "elsewhere"), "host", [(header, "first")])]),
    ):
        before = contents(work)
        try:
            build.publish_binding_package(work, inputs, registries, validate)
        except ValueError as error:
            if "Invalid binding package output" not in str(error):
                raise
        else:
            raise AssertionError("accepted a package output outside the stage")
        if contents(work) != before:
            raise AssertionError("invalid package altered the workspace")
    if 'publish__First.Bindings.cs' not in initial:
        raise AssertionError('missing first interface')
    with redirect_stdout(io.StringIO()) as log:
        if publish():
            raise AssertionError('cached publication failed')
    if contents(directory) != initial:
        raise AssertionError('cache hit changed bindings')
    if len(validated) != 2 or validated[-1] != directory or validated[0] == directory:
        raise AssertionError(f"cache hit did not recheck the published directory: {validated}")
    (sources / 'First.inc').write_text('void Two(int value) {}\n')
    (sources / 'Second.inc').write_text('void Bad( ;\n')
    failed = publish()
    if not failed or any(not re.match(r"绑定(?:清单)? Second 失败", message)
                         or not re.search(r"Second\.inc:\d+:\d+: error: expected ", message)
                         for message in failed):
        raise AssertionError(failed)
    print('Expected rejection:', failed[0][:200])
    after = contents(directory)
    changed = [k for k in initial if after.get(k) != initial[k]]
    if contents(directory) != initial:
        raise AssertionError(f'partial publication: {changed}')
    if not ('复用已发布产物并重新核对' in log.getvalue() and '[绑定清单]' not in log.getvalue()):
        raise AssertionError('incremental cache miss')
    (sources / 'Second.inc').write_text('void One(int value) {}\n')
    validation_errors = ['forced validation failure']
    if publish() != validation_errors:
        raise AssertionError('validator failure lost')
    if contents(directory) != initial:
        raise AssertionError('rejected stage changed bindings')
    validation_errors = []
    rename = Path.rename

    def fail_switch(path, target):
        if target == directory and path.name == 'bindings':
            raise PermissionError('forced switch failure')
        return rename(path, target)

    with patch.object(Path, 'rename', fail_switch):
        try:
            publish()
        except PermissionError as e:
            if 'forced switch failure' not in str(e):
                raise AssertionError('unexpected switch exception')
        else:
            raise AssertionError('switch failure not propagated')
    if contents(directory) != initial:
        raise AssertionError('switch failure changed published bindings')
    if publish():
        raise AssertionError('publication failed after rollback')
    new = contents(directory)
    if not (new != initial and ' Two(' in (directory / 'publish__First.Bindings.cs').read_text('utf8')):
        raise AssertionError('updated method not published')
    validated.clear()
    if publish(force=True):
        raise AssertionError('forced rebuild failed')
    if len(validated) != 1 or validated[0] == directory:
        raise AssertionError('force did not rebuild into a fresh stage')
    if contents(directory) != new:
        raise AssertionError('forced rebuild changed bindings')
    (directory / 'publish__First.Bindings.cs').write_text('broken')
    if publish():
        raise AssertionError('repair failed')
    if contents(directory) != new:
        raise AssertionError('repair changed bindings')
    print('PASS: cache hit, transitive invalidation, parser/checker isolation, switch rollback, full equality, repair')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--bin', type=Path, default=ROOT/'out/build/x64-debug/bin')
    args = parser.parse_args()
    (ROOT/'tmp').mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=ROOT/'tmp', prefix='binding-publication-') as temp:
        exercise(Path(temp), args.bin)
