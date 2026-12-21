"""Build an isolated probe with CoreTests' MSVC flags. Never rewrite build outputs."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
import build


def once(source, before, after):
    if source.count(before) != 1:
        raise ValueError(f"expected one probe site for {before!r}")
    return source.replace(before, after)


def instrument(bindings, work, baseline):
    # Instrument copies only. Old binaries have no counter sites.
    for name in ("IBindRow09", "IBindReverseShape"):
        prefix = "ca_bind_fixture__" + name
        file = bindings / (prefix + ".Bindings.cpp")
        source = file.read_text(encoding="utf-8")
        if name == "IBindRow09":
            source = once(source, "if (slot.self == self)", "if ((++comparisons, slot.self == self))")
        if baseline:
            entries = prefix + "_handles"
            test = f"if ({entries}[index - 1u].kind == 0u) {{ break; }}"
            source = once(source, test, "++cascaded_bindings::SlotProbe().visits; " +
                          test.replace("break;", "++cascaded_bindings::SlotProbe().pops; break;"))
            push = f"{entries}.push_back({{}});"
            source = once(source, push, f"const auto cap = {entries}.capacity(); {push} "
                          "++cascaded_bindings::SlotProbe().appends; "
                          f"if (cap != {entries}.capacity()) ++cascaded_bindings::SlotProbe().growths;")
            source = source.replace("entry.kind = 0u;", "++cascaded_bindings::SlotProbe().returns; entry.kind = 0u;")
        (work / file.name).write_text(source, encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "out/build/x64-relWithDebugInfo")
    parser.add_argument("--bindings", type=Path, help="use a saved directory of generated bindings")
    parser.add_argument("--phase", choices=("original", "slots", "final"), default="final")
    args = parser.parse_args()
    directory = args.build_dir.resolve()
    generated = directory / "codegen/bindings"
    bindings = (args.bindings or generated).resolve()
    database = json.loads((directory / "compile_commands.json").read_text(encoding="utf-8"))
    command = next(row["command"] for row in database if row["file"].endswith("BindingsHandleTest.cpp"))
    flags = command.split(" /Fo", 1)[0].replace(" -Zi ", " ")
    flags = once(flags, "-I" + str(generated), f'-I"{bindings}"')
    flags += " /DCA_BINDING_SLOT_TEST"
    if args.phase == "original":
        flags += " /DCA_SLOT_BASELINE"
    if args.phase == "final":
        flags += " /DCA_SPARSE_ERRORS"
    with tempfile.TemporaryDirectory(dir=directory) as tmp:
        work = Path(tmp)
        instrument(bindings, work, args.phase == "original")
        fixture = ROOT / "Test/Fixtures/Bindings/SlotProbe.cpp"
        exe = work / "probe.exe"
        flags = once(flags, " /TP ", f' /TP /I"{work}" ')
        build.run_msvc(f'{flags} /Fo"{work / "probe.obj"}" /Fe"{exe}" "{fixture}"', "binding-probe.log")
        for test in ("slots", "errors"):
            for n in (100, 1000, 10000):
                subprocess.run([exe, test, str(n)], cwd=work, check=True, timeout=120)


if __name__ == "__main__":
    main()
