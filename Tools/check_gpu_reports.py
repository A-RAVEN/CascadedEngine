"""Check the tester's JSON writer and a deliberate importer failure in a private project."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]


def writer_fixture(root):
    sys.path.insert(0, str(ROOT))
    import build
    source = root / "report_probe.cpp"
    source.write_text(r'''
#include "JsonReport.h"
int main()
{
    using namespace gpu_test;
    bool first = true;
    std::ofstream empty("empty.json");
    closeJsonArray(empty, first);
    std::ofstream multi("multi.json");
    appendJsonResult(multi, first, "ok", "pass", 5, 0, nullptr);
    appendJsonResult(multi, first, "quote\"\\", "fail\t", 99, 1, "中文🌍 C:\\bad path\\x\r\n");
    auto truncated = std::string(509, 'a') + "\xe7\xba";
    appendJsonResult(multi, first, "cut", "fail", 0, 1, truncated.c_str());
    closeJsonArray(multi, first);
    std::string controls;
    for (int i = 0; i < 32; ++i) controls += static_cast<char>(i);
    std::ofstream("c0.json") << quoteReportText(controls);
}
''', encoding="utf8")
    exe = root / "probe.exe"
    build.run_msvc(f'cl /nologo /std:c++20 /EHsc /utf-8 /W4 /WX /I"{ROOT / "Test/GPUBackendTester"}" '
                   f'/Fo"{root / "probe.obj"}" /Fe"{exe}" "{source}"')
    subprocess.run([exe], cwd=root, check=True, timeout=30)
    expected = [
        dict(name="ok", status="pass", duration_ms=5, exit_code=0),
        dict(name='quote"\\', status="fail\t", duration_ms=99, exit_code=1, error="中文🌍 C:\\bad path\\x\r\n"),
        dict(name="cut", status="fail", duration_ms=0, exit_code=1, error="a" * 509 + "\ufffd"),
    ]
    for file, value in [("empty", []), ("multi", expected), ("c0", "".join(map(chr, range(32))))]:
        actual = json.loads((root / f"{file}.json").read_text(encoding="utf8"))
        if actual != value:
            raise ValueError((file, actual))
    print("PASS empty array, multiple rows, all C0 bytes, UTF-8 and truncated error")


def failing_import(root, binary):
    private = root / "bin"
    private.mkdir()
    (root / "CLAUDE.md").touch()
    shaders = root / "CAResources/Shaders/Test"
    shaders.mkdir(parents=True)
    source = ROOT / "CAResources/Shaders/Test/TestSimpleTriangle.slang"
    shutil.copyfile(source, shaders / source.name)
    for path in binary.iterdir():
        if path.suffix.lower() in (".dll", ".json") or path.name == "GPUBackendTester.exe":
            shutil.copyfile(path, private / path.name)
    for folder in ("PresentationShaders", "PresentationShaders.shader-manifests"):
        shutil.copytree(binary / folder, private / folder)
    env = {k: v for k, v in os.environ.items() if not k.startswith("CASCADED_")}
    env["CASCADED_TMP_DIR"] = str(root / "tmp")
    for backend in ("Vulkan", "D3D12"):
        report = root / f"{backend}.json"
        proc = subprocess.run([private / "GPUBackendTester.exe", "--test", "TestCSharpImporter",
                               "--backend", backend.lower(), "--headless", "1", "--report", report],
                              cwd=root, env=env, capture_output=True, timeout=120)
        if proc.returncode != 1 or not report.exists():
            raise RuntimeError(f"{backend} unexpected status {proc.returncode}: {proc.stderr[-800:]!r}")
        row, = json.loads(report.read_text(encoding="utf8"))
        library = root / "CAAssets" / (backend + "ShaderLibrary.shLib")
        if (row["name"] != "TestCSharpImporter" or row["status"] != "fail" or row["exit_code"] != 1
                or "unexpected manifest SHA-256" not in row["error"] or str(library) not in row["error"]
                or not library.exists()):
            raise ValueError(row)
        print(f"PASS {backend} real failure, exit=1 and exact file path")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=ROOT / "out/build/x64-relWithDebugInfo/bin")
    args = parser.parse_args()
    (ROOT / "tmp").mkdir(exist_ok=True)
    with TemporaryDirectory(dir=ROOT / "tmp", prefix="gpu report ") as temp:
        root = Path(temp)
        writer_fixture(root)
        failing_import(root, args.bin.resolve(strict=True))


if __name__ == "__main__":
    main()
