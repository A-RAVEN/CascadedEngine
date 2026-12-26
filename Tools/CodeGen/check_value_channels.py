"""Exercise declaration-driven value channels using the configured production generator."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import build

# Independent protocol expectations, including the absence of a factory for the local default.
EXPECTED = {
    'graphics_backend__ImageHandle': [('Object', 1, 'graphics_backend::GPUTexture'),
                                      ('Object', 2, 'graphics_backend::WindowHandle'),
                                      ('Name', 0, 'cacore::NameHash'), ('Invalid', 3, '')],
    'graphics_backend__BufferHandle': [('Object', 1, 'graphics_backend::GPUBuffer'),
                                       ('Name', 0, 'cacore::NameHash'), ('Invalid', 2, '')],
    'ca_bind_fixture__NativeResourceRef': [('Object', 1, 'ca_bind_fixture::IBindNativeShape'),
                                           ('Name', 2, 'cacore::NameHash')],
}

EXTRA = """
namespace shapes {
    enum class Shadow { Remote = 29 };
    class BindNativeObject;
    CA_BIND_VALUE(Transit)
    struct Transit {
        enum class Noise { Named, Object };
        enum class Route { Remote = 29, Address = 97, Mesh = 0, Empty = 15 };
        CA_BIND_CHANNEL(Object, Route::Remote, 29)
        Transit(castl::shared_ptr<ca_bind_fixture::IBindNativeShape> const& a)
            : route(Route::Remote) {}
        CA_BIND_CHANNEL(Name, Route::Address, 97)
        Transit(cacore::NameHash const& b, bool local = false) : route(Route::Address) {}
        CA_BIND_CHANNEL(Invalid, Route::Empty, 15)
        Transit() : route(Route::Empty) {}
        CA_BIND_CHANNEL(Object, Route::Mesh, 0)
        Transit(castl::shared_ptr<ca_bind_fixture::BindNativeObject> const& c)
            : route(Route::Mesh) {}
        Route route;
    };
}
"""


def inspect(directory, stem, expected):
    model = json.loads((directory / (stem + '.channels.json')).read_text('utf8'))
    actual = [(c['role'], c['id'], c['target']) for c in model['channels']]
    if sorted(actual) != sorted(expected):
        raise ValueError((stem, actual))
    print(stem, actual)


def check(root):
    products = root / 'codegen/bindings'
    for stem, control in EXPECTED.items():
        inspect(products, stem, control)
    header = 'Tools/CodeGen/BindableShapes.NativeShapes.h'
    fixture = Path(header).read_text('utf8')
    entries = json.loads((root / 'compile_commands.json').read_text('utf8'))
    with tempfile.TemporaryDirectory() as tmp:
        output = Path(tmp)
        source = output / 'Channels.h'
        cmd = [root / 'bin/CodeGen.exe', source, '--emit-binding', '--out-dir', output,
               '--audit-script', 'Tools/CodeGen/check_bindable_audit.py',
               *build._binding_includes(entries, header), '-xc++']

        def emit(extra, reason=None):
            source.write_text(fixture + extra, 'utf8')
            process = subprocess.run(cmd, capture_output=True, encoding='utf8', errors='replace', timeout=90)
            log = process.stdout + process.stderr
            if reason is None:
                if process.returncode:
                    raise RuntimeError(log)
            elif process.returncode == 0 or not any(
                    'Transit' in line and 'CA_BIND_CHANNEL' in line and reason in line for line in log.splitlines()):
                raise AssertionError((reason, log))
            else:
                print(next(line for line in log.splitlines() if reason in line and 'Transit' in line))

        emit(EXTRA)
        inspect(output, 'shapes__Transit', [('Name', 97, 'cacore::NameHash'), ('Invalid', 15, ''),
                                             ('Object', 29, 'ca_bind_fixture::IBindNativeShape'),
                                             ('Object', 0, 'ca_bind_fixture::BindNativeObject')])
        cs = (output / 'shapes__Transit.Bindings.cs').read_text('utf8')
        for factory, kind in [('FromBindNativeShape', 29), ('FromBindNativeObject', 0), ('FromName', 97)]:
            if f'new Transit({kind}u,' not in cs.split(factory + '(', 1)[1].split('}', 1)[0]:
                raise AssertionError(factory)
        for old, new, reason in [
                ('CA_BIND_CHANNEL(Object, Route::Mesh, 0)', '', 'missing or duplicate'),
                ('Route::Remote, 29', 'Route::Remote, 30', 'wire id mismatch'),
                ('Route::Remote, 29', 'Shadow::Remote, 29', 'wire id mismatch'),
                ('Route::Remote, 29', 'Route::Missing, 29', 'wire id mismatch'),
                ('Mesh = 0', 'Mesh = 29', 'duplicate or out of range'),
                ('Route::Mesh, 0', 'Route::Remote, 29', 'duplicate channel'),
                ('route(Route::Mesh)', 'route(Route::Remote)', 'initializer'),
                ('Object, Route::Mesh', 'Name, Route::Mesh', 'payload does not match'),
                ('bool local = false', 'bool local', 'optional bool'),
                ('ca_bind_fixture::BindNativeObject', 'shapes::BindNativeObject', 'unbound target'),
                ('enum class Route { Remote = 29', 'enum class Route : uint64_t { Remote = 4294967296',
                 'out of range'),
                ('CA_BIND_CHANNEL(Name, Route::Address, 97)',
                 'CA_BIND_CHANNEL(Name, Route::Address, 97) CA_BIND_CHANNEL(Name, Route::Address, 97)',
                 'duplicate declaration'),
                ('ca_bind_fixture::BindNativeObject', 'ca_bind_fixture::NativeCount', 'unbound target')]:
            emit(EXTRA.replace(old, new), reason)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build-dir', type=Path, required=True)
    check(parser.parse_args().build_dir)
