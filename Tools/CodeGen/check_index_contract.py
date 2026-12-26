"""Check indexed binding declarations against compiled calls, including same-spelling controls."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
import build

HEADER = """
#pragma once
#include <BindingContracts.h>
#include <CodeGenMeta.h>
#include <CASTL/CAFunctional.h>
#include <CASTL/CAString.h>
namespace board {
struct Reading { int sample; };
struct Note { castl::string label; };
CA_BIND()
class Panel {
public:
    virtual Reading GetMonitor(int key) const = 0;
};
CA_BIND()
class Dashboard {
public:
    virtual Reading GetMonitor(int sensor) const = 0;
    virtual int GetMonitorCount() const = 0;
};
CA_BIND()
class Track {
public:
    virtual Reading ReadAt(int bindingCount, CA_BIND_INDEX(Length, INVALID_MONITOR) int rangeError) const = 0;
    virtual Note const* Fetch(CA_BIND_INDEX(Length, INVALID_MONITOR) int slot) const = 0;
    virtual void Watch(castl::function<void(int)> consumer) = 0;
    virtual int Length() const = 0;
};
}
"""

PROBE = """
#include "board__Panel.Bindings.cpp"
#include "board__Dashboard.Bindings.cpp"
#include "board__Track.Bindings.cpp"

struct Sensor final : board::Panel, board::Dashboard, board::Track {
    int GetMonitorCount() const override { return 1; }
    board::Reading GetMonitor(int key) const override { return {key + 72}; }
    mutable int calls = 0, counts = 0;
    int limit = 2;
    board::Note note{"sensor data"};
    castl::function<void(int)> watch;
    void Watch(castl::function<void(int)> fn) override { watch = fn; }
    board::Note const* Fetch(int slot) const override { ++calls; return &note; }
    int Length() const override { ++counts; return limit; }
    board::Reading ReadAt(int bias, int offset) const override { ++calls; return {bias - offset}; }
};
int main() {
    Sensor sensor;
    if (board__Panel__GetMonitor(static_cast<board::Panel*>(&sensor), -18).sample != 54 ||
        board__Dashboard__GetMonitor(static_cast<board::Dashboard*>(&sensor), 99).sample != 171) return 1;
    auto ptr = static_cast<board::Track*>(&sensor);
    if (board__Track__ReadAt(ptr, -4, 1).sample != -5 || sensor.calls != 1) return 2;
    board__Track__ReadAt(ptr, 2, 2);
    if (board__Track__LastErrorCode(ptr) != 1006 || sensor.calls != 1) return 3;
    sensor.limit = 6;
    if (board__Track__ReadAt(ptr, 3, 2).sample != 1 || board__Track__LastErrorCode(ptr) ||
        sensor.calls != 2 || sensor.counts != 3) return 4;
    auto token = board__Track__Watch(ptr, [](void* user, int) {
        board__Track__ReportCallbackError(user, 1003, "pending", 7);
    }, ptr);
    if (!token) return 5;
    std::vector<uint8_t> buffer(128, 0x55);
    const auto initial = buffer;
    for (int step = 0; step != 2; ++step) {
        sensor.watch(17);
        if (!step) { if (board__Track__FetchLen(ptr, -1)) return 6; }
        else board__Track__CopyFetch(ptr, -1, buffer.data(), buffer.size());
        if (board__Track__LastErrorCode(ptr) != 1003 || sensor.calls != 2 ||
            sensor.counts != 3 || buffer != initial) return 7;
    }
    if (board__Track__FetchLen(ptr, -1) || board__Track__LastErrorCode(ptr) != 1006) return 8;
    board__Track__CopyFetch(ptr, sensor.limit, buffer.data(), buffer.size());
    if (board__Track__LastErrorCode(ptr) != 1006 || sensor.calls != 2 ||
        sensor.counts != 5 || buffer != initial) return 9;
    const auto size = board__Track__FetchLen(ptr, 1);
    if (size == 0 || size > buffer.size() || board__Track__LastErrorCode(ptr)) return 10;
    board__Track__CopyFetch(ptr, sensor.limit - 1, buffer.data(), size);
    board::Note decoded;
    if (board__Track__LastErrorCode(ptr) || sensor.calls != 4 || sensor.counts != 7 ||
        cacore::codegen::CodeGenBindingCodec<board::Note>::Deserialize(decoded, buffer.data(), size) ||
        decoded.label != sensor.note.label) return 11;
    board__Track__UnregisterCallback(ptr, token);
}
"""


def check(tool, d):
    entries = json.loads((tool.parent.parent / 'compile_commands.json').read_text('utf8'))
    includes = build.binding_includes(entries, 'Tools/CodeGen/BindableShapes.NativeShapes.h')
    clang = ['-xc++', '-std=c++20', *includes]
    msvc = ' '.join(f'/I"{item[2:]}"' for item in includes if item.startswith('-I'))
    path = d/'Index.h'
    cmd = [tool, path, '--emit-binding', '--out-dir', d, '--audit-script',
           ROOT/'Tools/CodeGen/check_bindable_audit.py', *clang]
    path.write_text(HEADER, encoding='utf8')
    subprocess.run(cmd, cwd=d, check=True)
    for name in ['Panel', 'Dashboard', 'Track']:
        cs = (d/f'board__{name}.Bindings.cs').read_text('utf8')
        signature = 'ReadAt(int bindingCount, int rangeError)' if name == 'Track' else 'GetMonitor(int '
        if 'public Reading ' + signature not in cs:
            raise AssertionError(name)
    (d/'probe.cpp').write_text(PROBE, encoding='utf8')
    # Do not reuse the production build's shared _build_run.bat.
    vcvars = build.find_vs_path() / 'VC/Auxiliary/Build/vcvars64.bat'
    script = d/'compile.cmd'
    script.write_text(f'@call "{vcvars}" || exit /b 1\n'
                      f'@cl /nologo /EHsc /std:c++20 /utf-8 {msvc} probe.cpp\n', encoding='utf8')
    subprocess.run(['cmd.exe', '/d', '/c', script], cwd=d, check=True)
    subprocess.run([d/'probe.exe'], cwd=d, check=True, timeout=10)
    print('same-name, local collisions, dynamic boundaries, split error priority and payload decode passed')
    for old, new in [
            ('Length, INVALID', 'GetMonitorCount, INVALID'),
            ('Length, INVALID', 'Missing, INVALID'),
            ('Length, INVALID', 'Length, UNDECLARED'),
            ('int rangeError', 'float rangeError'),
            ('int Length()', 'float Length()'),
            ('Length() const', 'Length(int other) const'),
            ('Length() const', 'Length()'),
            ('int rangeError', 'CA_BIND_INDEX(Length, INVALID_MONITOR) int rangeError')]:
        path.write_text(HEADER.replace(old, new, 1), encoding='utf8')
        proc = subprocess.run(cmd, cwd=d, capture_output=True, encoding='utf8', errors='replace')
        if not proc.returncode or 'board::Track::ReadAt CA_BIND_INDEX' not in proc.stderr:
            raise AssertionError((old, new, proc.stderr))
        print('expected rejection', new, next(line for line in proc.stderr.splitlines()
                                              if 'board::Track::ReadAt CA_BIND_INDEX' in line))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tool', type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        check(args.tool.resolve(), Path(tmp))
