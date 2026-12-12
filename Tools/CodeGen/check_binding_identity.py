"""Run the real generator on isolated, dependency-free self-reference examples."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CASES = {
    'Self': ('Probe& Self() { return *this; }', True),
    'Other': ('Probe& Other() { static Probe other; return other; }', False),
    'Mixed': ('Probe& Mixed(bool yes) { if (yes) return *this; static Probe p; return p; }', False),
    'Foreign': ('foreign::Probe& Foreign();', False),
    'Missing': ('Probe& Missing();', False),
    'Promise': ('CA_BIND_SELF Probe& Promise();', True),
    'Liar': ('CA_BIND_SELF Probe& Liar() { static Probe other; return other; }', True),
    'WrongType': ('CA_BIND_SELF int WrongType();', False),
    'WrongCopy': ('void WrongCopy(CA_BIND_REQUIRE_COPY bool copy);', False),
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tool', type=Path, default=ROOT/'out/build/x64-debug/bin/CodeGen.exe')
    args = parser.parse_args()
    failures = 0
    for name, (definition, accepted) in CASES.items():
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            header = folder/'probe.h'
            header.write_text('''#define CA_BIND(...)
#define CA_BIND_SELF __attribute__((annotate("ca.bind.self")))
#define CA_BIND_REQUIRE_COPY __attribute__((annotate("ca.bind.require_copy")))
namespace foreign { class Probe {}; }
namespace example {
CA_BIND()
class Probe {
public:
''' + definition + '\n};\n}\n', encoding='utf8')
            result = subprocess.run([args.tool.resolve(), header, '--emit-binding', '--out-dir', folder,
                                     '--audit-script', ROOT/'Tools/CodeGen/check_bindable_audit.py',
                                     '-xc++', '-std=c++20'], capture_output=True, encoding='utf8', errors='replace')
            cpp = folder/'example__Probe.Bindings.cpp'
            diagnostic = result.stderr
            if accepted:
                good = (result.returncode == 0 and cpp.exists()
                        and 'std::addressof(object->' + name + '(' in cpp.read_text(encoding='utf8')
                        and 'return this;' in cpp.with_suffix('.cs').read_text(encoding='utf8'))
            else:
                good = (result.returncode != 0 and 'example::Probe::' + name in diagnostic
                        and not cpp.exists())
            print(name, 'PASS' if good else 'FAIL', 'exit', result.returncode)
            if not good:
                failures += 1
                print(diagnostic)
    return int(bool(failures))


if __name__ == '__main__':
    raise SystemExit(main())
