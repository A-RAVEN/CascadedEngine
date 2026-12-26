"""Check interface encapsulation: no test probes in public headers, no backend->Tools/Test or
cross-backend private includes, and strict allowlisted exports in ordinary
(CA_SHADER_LIFETIME_PROBES=OFF) backend DLLs.

Usage:
    python -B -O Tools/check_interface_encapsulation.py
    python -B -O Tools/check_interface_encapsulation.py --build-dir out/build/x64-relWithDebugInfo
    python -B -O Tools/check_interface_encapsulation.py --probe-build-dir out/build/x64-relWithDebugInfo
    python -B -O Tools/check_interface_encapsulation.py --self-test
"""
import argparse
import os
from pathlib import Path
import re
import struct
import sys
import tempfile

for _stream in (sys.stdout, sys.stderr):
    _stream.reconfigure(encoding="utf-8", errors="replace")

REPO = Path(__file__).resolve().parents[1]

PUBLIC_HEADER_ROOTS = (
    "Interface",
    "CACore/header",
)

BACKEND_AND_CORE_ROOTS = (
    "Interface",
    "CACore",
    "D3D12RenderBackend",
    "VulkanRenderBackendNew",
)

SOURCE_SUFFIXES = (".h", ".hpp", ".hh", ".inl", ".inc", ".cpp", ".cxx", ".cc")

FORBIDDEN_PUBLIC_PATTERNS = (
    ("CA_SHADER_LIFETIME_PROBES", re.compile(r"\bCA_SHADER_LIFETIME_PROBES\b")),
    ("GRAPH_DEPENDENCY_PROBE_EXPORT", re.compile(r"\bGRAPH_DEPENDENCY_PROBE_EXPORT\b")),
    ("InstallGraphDependencyProbe", re.compile(r"\bInstallGraphDependencyProbe\b")),
    ("GpuSyncTrace", re.compile(r"\bGpuSyncTrace\b")),
    ("TransientIntervalTrace", re.compile(r"\bTransientIntervalTrace\b")),
    ("GpuSyncPlacement", re.compile(r"\bGpuSyncPlacement\b")),
    ("GraphCacheBudgetProbe", re.compile(r"\bGraphCacheBudgetProbe\b")),
    ("GS_EVENT", re.compile(r"\bGS_EVENT\b")),
    ("GS_BEGIN", re.compile(r"\bGS_BEGIN\b")),
    ("IV_EVENT", re.compile(r"\bIV_EVENT\b")),
    ("CA_GRAPH_DEPENDENCY_", re.compile(r"\bCA_GRAPH_DEPENDENCY_")),
    ("CA_CACHE_BUDGET_OBSERVE", re.compile(r"\bCA_CACHE_BUDGET_OBSERVE\b")),
    ("ForTest", re.compile(r"\b[A-Za-z0-9_]*ForTest\b")),
    ("Test/RenderProbes", re.compile(r"Test[\\/]RenderProbes")),
)

FORBIDDEN_PUBLIC_FILENAMES = {
    "GraphDependencyProbe.h",
    "GraphCacheBudgetProbe.inl",
    "GpuSyncTrace.h",
    "TransientIntervalTrace.h",
    "GpuSyncPlacement.h",
}

FORBIDDEN_INCLUDE_RE = re.compile(
    r'^\s*#\s*include\s*[<"](?:(?:\.\.[\\/])*)(Tools|Test)[\\/]',
    re.MULTILINE,
)

CROSS_BACKEND_INCLUDE_RE = {
    "D3D12RenderBackend": re.compile(r'^\s*#\s*include\s*[<"][^">]*VulkanRenderBackendNew[\\/]', re.MULTILINE),
    "VulkanRenderBackendNew": re.compile(r'^\s*#\s*include\s*[<"][^">]*D3D12RenderBackend[\\/]', re.MULTILINE),
}

# Strict closed allowlist for ordinary (CA_SHADER_LIFETIME_PROBES=OFF) builds.
# RelWithDebInfo must contain ONLY these production / runtime-profiling exports.
ALLOWED_ORDINARY_EXPORTS = {
    "D3D12RenderBackend.dll": {
        "CompileShaderLibrary",
        "GetShaderLibraryAssembler",
        "InstallGraphAnnotations",
        "InstallGraphSubmissionProbe",
        "TryInit",
    },
    "VulkanRenderBackend.dll": {
        "CompileShaderLibrary",
        "GetShaderLibraryAssembler",
        "InstallGraphAnnotations",
        "InstallGraphSubmissionProbe",
        "SetBatchSubmissionControl",
        "SetValidationLogFile",
        "TryInit",
    },
}

# Debug ordinary builds (CMAKE_BUILD_TYPE=Debug, CA_SHADER_LIFETIME_PROBES=OFF)
# additionally permit only these pre-existing #ifndef NDEBUG test hooks.
ALLOWED_DEBUG_LEGACY_EXPORTS = {
    "D3D12RenderBackend.dll": {
        "FailNextGraphHandoffForTest",
        "TestGraphQueueGate",
        "TestGraphReadBeforeOverwrite",
        "TestOrdinaryGraphResult",
    },
    "VulkanRenderBackend.dll": {
        "FailNextGraphHandoffForTest",
        "TestGraphQueueGate",
        "TestOrdinaryGraphResult",
    },
}

REQUIRED_PROBE_EXPORTS = {
    "InstallGraphDependencyProbe",
    "TestGraphCacheBudget",
}


def iter_sources(root: Path, rel_dirs: tuple[str, ...]) -> list[Path]:
    files: list[Path] = []
    for rel in rel_dirs:
        base = root / rel
        if not base.exists():
            continue
        for dirpath, _, filenames in os.walk(base):
            dp = Path(dirpath)
            for name in filenames:
                p = dp / name
                if p.suffix in SOURCE_SUFFIXES:
                    files.append(p)
    return sorted(files)


def check_public_headers(root: Path) -> list[str]:
    violations: list[str] = []
    for p in iter_sources(root, PUBLIC_HEADER_ROOTS):
        rel = p.relative_to(root).as_posix()
        parts = p.relative_to(root).parts
        if "private" in parts:
            continue
        if p.name in FORBIDDEN_PUBLIC_FILENAMES:
            violations.append(f"[public-header-file] {rel}: test probe header inside public directory")
        text = p.read_text(encoding="utf-8", errors="replace").lstrip("\ufeff")
        for label, pat in FORBIDDEN_PUBLIC_PATTERNS:
            for m in pat.finditer(text):
                line_no = text.count("\n", 0, m.start()) + 1
                violations.append(f"[public-header-symbol] {rel}:{line_no}: forbidden {label}")
    return violations


def check_backend_includes(root: Path) -> list[str]:
    violations: list[str] = []
    for p in iter_sources(root, BACKEND_AND_CORE_ROOTS):
        rel = p.relative_to(root).as_posix()
        top_dir = p.relative_to(root).parts[0]
        text = p.read_text(encoding="utf-8", errors="replace").lstrip("\ufeff")
        for m in FORBIDDEN_INCLUDE_RE.finditer(text):
            line_no = text.count("\n", 0, m.start()) + 1
            kind = m.group(1).lower()
            violations.append(f"[{kind}-include] {rel}:{line_no}: {m.group(0).strip()}")
        cross_re = CROSS_BACKEND_INCLUDE_RE.get(top_dir)
        if cross_re is not None:
            for m in cross_re.finditer(text):
                line_no = text.count("\n", 0, m.start()) + 1
                violations.append(f"[cross-backend-include] {rel}:{line_no}: {m.group(0).strip()}")
    return violations


def read_pe_exports(dll_path: Path) -> list[str]:
    data = dll_path.read_bytes()
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise ValueError(f"not a valid PE file: {dll_path}")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\x00\x00":
        raise ValueError(f"missing PE signature: {dll_path}")
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe + 20)[0]
    opt = pe + 24
    magic = struct.unpack_from("<H", data, opt)[0]
    exp_rva = struct.unpack_from("<I", data, opt + (112 if magic == 0x20B else 96))[0]
    if not exp_rva:
        return []
    secs = []
    soff = opt + opt_size
    for i in range(nsec):
        vsize, va, rsize, roff = struct.unpack_from("<IIII", data, soff + i * 40 + 8)
        secs.append((va, max(vsize, rsize), roff))

    def rva_to_off(rva: int) -> int:
        for va, sz, roff in secs:
            if va <= rva < va + sz:
                return roff + (rva - va)
        raise ValueError(f"RVA {rva:#x} outside sections in {dll_path}")

    eoff = rva_to_off(exp_rva)
    num_names = struct.unpack_from("<I", data, eoff + 24)[0]
    names_rva = struct.unpack_from("<I", data, eoff + 32)[0]
    noff = rva_to_off(names_rva)
    exports: list[str] = []
    for i in range(num_names):
        nrva = struct.unpack_from("<I", data, noff + i * 4)[0]
        o = rva_to_off(nrva)
        end = data.index(b"\x00", o)
        exports.append(data[o:end].decode("ascii", errors="replace"))
    return exports


def check_ordinary_exports(build_dir: Path) -> list[str]:
    violations: list[str] = []
    cache = build_dir / "CMakeCache.txt"
    if not cache.exists():
        return [f"[build-cache] missing {cache}"]
    cache_lines = cache.read_text(encoding="utf-8", errors="replace").splitlines()
    if "CA_SHADER_LIFETIME_PROBES:BOOL=OFF" not in cache_lines:
        return [f"[build-config] {cache} is not CA_SHADER_LIFETIME_PROBES:BOOL=OFF"]
    is_debug = "CMAKE_BUILD_TYPE:STRING=Debug" in cache_lines
    for dll_name, base_allowed in ALLOWED_ORDINARY_EXPORTS.items():
        dll = build_dir / "bin" / dll_name
        if not dll.exists():
            violations.append(f"[missing-dll] {dll}")
            continue
        allowed = set(base_allowed)
        if is_debug:
            allowed |= ALLOWED_DEBUG_LEGACY_EXPORTS[dll_name]
        exports = set(read_pe_exports(dll))
        unexpected = sorted(exports - allowed)
        for sym in unexpected:
            violations.append(f"[ordinary-dll-export] {dll_name}: unexpected export '{sym}' outside allowlist")
    return violations


def check_probe_exports(build_dir: Path) -> list[str]:
    violations: list[str] = []
    cache = build_dir / "CMakeCache.txt"
    if not cache.exists():
        return [f"[build-cache] missing {cache}"]
    cache_lines = cache.read_text(encoding="utf-8", errors="replace").splitlines()
    if "CA_SHADER_LIFETIME_PROBES:BOOL=ON" not in cache_lines:
        return [f"[build-config] {cache} is not CA_SHADER_LIFETIME_PROBES:BOOL=ON"]
    for dll_name in ("D3D12RenderBackend.dll", "VulkanRenderBackend.dll"):
        dll = build_dir / "bin" / dll_name
        if not dll.exists():
            violations.append(f"[missing-dll] {dll}")
            continue
        exports = set(read_pe_exports(dll))
        missing = sorted(REQUIRED_PROBE_EXPORTS - exports)
        for sym in missing:
            violations.append(f"[probe-dll-export] {dll_name}: missing expected probe export '{sym}'")
    return violations


def run_self_test() -> int:
    with tempfile.TemporaryDirectory(prefix="encap-selftest-") as td:
        root = Path(td)
        (root / "Interface/RenderInterface/header").mkdir(parents=True)
        (root / "D3D12RenderBackend/private").mkdir(parents=True)
        (root / "VulkanRenderBackendNew/private").mkdir(parents=True)
        # Clean synthetic repo must pass
        (root / "Interface/RenderInterface/header/Clean.h").write_text("#pragma once\nstruct Clean {};\n", encoding="utf-8")
        (root / "D3D12RenderBackend/private/Clean.cpp").write_text("#include <Clean.h>\n", encoding="utf-8")
        if check_public_headers(root) or check_backend_includes(root):
            print("SELF-TEST FAIL: clean synthetic tree reported violations")
            return 1
        # Mutation 1: CA_SHADER_LIFETIME_PROBES in public header
        bad_h = root / "Interface/RenderInterface/header/Bad.h"
        bad_h.write_text("#ifdef CA_SHADER_LIFETIME_PROBES\nvoid f();\n#endif\n", encoding="utf-8")
        if not any("CA_SHADER_LIFETIME_PROBES" in x for x in check_public_headers(root)):
            print("SELF-TEST FAIL: public header CA_SHADER_LIFETIME_PROBES mutation not caught")
            return 1
        # Mutation 2: ForTest symbol in public header
        bad_h.write_text("void FailNextStepForTest();\n", encoding="utf-8")
        if not any("ForTest" in x for x in check_public_headers(root)):
            print("SELF-TEST FAIL: public header ForTest mutation not caught")
            return 1
        bad_h.unlink()
        # Mutation 3: forbidden probe filename in public header dir
        probe_h = root / "Interface/RenderInterface/header/GraphDependencyProbe.h"
        probe_h.write_text("#pragma once\n", encoding="utf-8")
        if not any("public-header-file" in x for x in check_public_headers(root)):
            print("SELF-TEST FAIL: forbidden probe filename mutation not caught")
            return 1
        probe_h.unlink()
        # Mutation 4: backend relative include of Tools/
        bad_cpp = root / "D3D12RenderBackend/private/Bad.cpp"
        bad_cpp.write_text('#include "../../../Tools/GpuSyncTrace.h"\n', encoding="utf-8")
        if not any("tools-include" in x for x in check_backend_includes(root)):
            print("SELF-TEST FAIL: backend Tools/ include mutation not caught")
            return 1
        # Mutation 5: UTF-8 BOM on line 1 before Tools/ include
        bad_cpp.write_text('\ufeff#include "../../../Tools/GpuSyncTrace.h"\n', encoding="utf-8")
        if not any("Bad.cpp:1" in x for x in check_backend_includes(root)):
            print("SELF-TEST FAIL: UTF-8 BOM Tools/ include mutation not caught")
            return 1
        # Mutation 6: Windows backslash Tools\ include
        bad_cpp.write_text('#include "..\\..\\..\\Tools\\GpuSyncTrace.h"\n', encoding="utf-8")
        if not any("tools-include" in x for x in check_backend_includes(root)):
            print("SELF-TEST FAIL: backslash Tools\\ include mutation not caught")
            return 1
        # Mutation 7: Direct relative include bypassing CMake Test/RenderProbes gate
        bad_cpp.write_text('#include "../../../Test/RenderProbes/GpuSyncTrace.h"\n', encoding="utf-8")
        if not any("test-include" in x for x in check_backend_includes(root)):
            print("SELF-TEST FAIL: backend Test/RenderProbes/ include mutation not caught")
            return 1
        # Mutation 8: Cross-backend private include
        bad_cpp.write_text('#include "../../VulkanRenderBackendNew/private/Utils/BackendProbes.h"\n', encoding="utf-8")
        if not any("cross-backend-include" in x for x in check_backend_includes(root)):
            print("SELF-TEST FAIL: cross-backend include mutation not caught")
            return 1
    print("SELF-TEST PASS: clean + 8 negative mutations verified")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=REPO)
    parser.add_argument("--build-dir", type=Path, default=None,
                        help="Ordinary build dir (CA_SHADER_LIFETIME_PROBES=OFF) for DLL export verification")
    parser.add_argument("--probe-build-dir", type=Path, default=None,
                        help="Probe build dir (CA_SHADER_LIFETIME_PROBES=ON) for probe DLL export verification")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()

    if args.self_test:
        return run_self_test()

    violations = []
    violations.extend(check_public_headers(args.root))
    violations.extend(check_backend_includes(args.root))
    if args.build_dir is not None:
        violations.extend(check_ordinary_exports(args.build_dir))
    if args.probe_build_dir is not None:
        violations.extend(check_probe_exports(args.probe_build_dir))

    if violations:
        print(f"FAIL: {len(violations)} interface encapsulation violation(s):")
        for v in violations:
            print(" ", v)
        return 1

    scopes = ["source"]
    if args.build_dir is not None:
        scopes.append(f"ordinary DLL exports ({args.build_dir})")
    if args.probe_build_dir is not None:
        scopes.append(f"probe DLL exports ({args.probe_build_dir})")
    print(f"PASS: 0 interface encapsulation violations ({' + '.join(scopes)})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
