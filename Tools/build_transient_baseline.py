"""Build the ordinary, pre-GM-10 runtime in a separate local worktree."""
import argparse
import hashlib
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
from datetime import datetime
from pathlib import Path


def git(root, *args):
    return subprocess.check_output(["git", "-C", str(root), *args], encoding="utf8").strip()


def copy_local(source, target):
    if not source.is_dir():
        raise FileNotFoundError(source)
    # Robocopy's exit codes 0 through 7 describe successful copies or skips.
    result = subprocess.run(["robocopy", source, target, "/E", "/MT:8", "/XJ", "/R:1",
                             "/W:1", "/NFL", "/NDL", "/NJH", "/NJS", "/NP"])
    if result.returncode >= 8:
        raise RuntimeError(f"copy failed ({result.returncode}): {source} -> {target}")


def cache_flags(cache):
    flags = {}
    for line in cache.read_text(encoding="utf8").splitlines():
        entry = re.fullmatch(r"([^:/#]+):([^=]+)=(.*)", line)
        if entry:
            name, _, value = entry.groups()
            flags[name] = value
    return flags


def digest(path):
    value = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(block)
    return value.hexdigest()


def stage_fixtures(root, checkout, evidence):
    """Move just the shared public graph fixtures and their registration."""
    previous = evidence / "fixture-overlay.json"
    known = json.loads(previous.read_text(encoding="utf8"))["files"] if previous.exists() else {}
    tester = Path("Test/GPUBackendTester")
    shaders = Path("Test/Fixtures/GraphKernels")
    files = [tester / name for name in ("TransientScalingTest.inc", "TransientScalingStages.h",
                                        "TransientHistoricalTest.inc", "TransientLifetimesTest.inc")]
    files.extend(p.relative_to(root) for p in sorted((root / shaders).glob("TestTransient*.slang")))
    if not all((root / p).is_file() for p in files) or len(files) == 4:
        raise ValueError("incomplete shared fixture source set")
    originals = [shaders / "TestGraphSync.slang", Path("CAResources/Shaders/Test/TestNaiveTriangle.slang"),
                 Path("CAResources/Shaders/Test/TestBlitToScreenPass.slang")]
    for rel in originals:
        old = (checkout / rel).read_bytes().replace(b"\r\n", b"\n")
        if old != (root / rel).read_bytes().replace(b"\r\n", b"\n"):
            raise ValueError(f"original workload shader changed beyond line endings: {rel}")
    includes = ["TransientScalingTest.inc", "TransientHistoricalTest.inc", "TransientLifetimesTest.inc"]
    names = ["TestTransientScaling", "TestTransientHistory", "TestTransientLifetimes"]
    main = tester / "Main.cpp"
    suites = tester / "TestSuites.inc"
    main_text = (root / main).read_text(encoding="utf8")
    suite_text = (root / suites).read_text(encoding="utf8")
    setup_anchor = "    std::filesystem::path shaderSource(ctx.resourcePath);\n"
    setup_end = '    if (testName == "TestGeneratedGraph"'
    setup = main_text.split(setup_anchor)[1].split(setup_end)[0]
    if not all(name in setup for name in names):
        raise ValueError("shader preparation has not registered both fixtures")
    include_lines = [s for s in main_text.splitlines(True) if any(s.strip() == f'#include "{i}"' for i in includes)]
    case_lines = [s for s in suite_text.splitlines(True) if any(s.startswith(f"CASE({name},") for name in names)]
    if len(include_lines) != len(names) or len(case_lines) != len(names):
        raise ValueError("shared fixture registration is incomplete")
    edits = {main: [('#include "PersistentBuffersTest.inc"\n', "".join(include_lines)), (setup_anchor, setup)],
             suites: [("CASE(TestPersistentBuffers, false, false, false)\n", "".join(case_lines))]}
    produced = {}
    for rel, additions in edits.items():
        stock = git(checkout, "show", f"HEAD:{rel.as_posix()}")
        target = checkout / rel
        if target.read_text(encoding="utf8").strip() != stock and digest(target) != known.get(rel.as_posix()):
            raise ValueError(f"unexpected changes in baseline fixture registration: {rel}")
        for anchor, added in additions:
            if stock.count(anchor) != 1:
                raise ValueError(f"baseline registration anchor mismatch: {anchor}")
            stock = stock.replace(anchor, anchor + added)
        produced[rel] = stock + "\n"
    for rel in files:
        existing = checkout / rel
        if existing.exists() and digest(existing) not in {known.get(rel.as_posix()), digest(root / rel)}:
            raise ValueError(f"unexpected fixture in baseline worktree: {rel}")
    for rel in [*files, *originals]:
        target = checkout / rel
        if not target.exists() or digest(target) != digest(root / rel):
            shutil.copy2(root / rel, target)
    for rel, body in produced.items():
        target = checkout / rel
        if target.read_text(encoding="utf8") != body:
            target.write_text(body, encoding="utf8")
    hashes = {p.as_posix(): digest(checkout / p) for p in [*files, *originals, *edits]}
    previous.write_text(json.dumps({"files": hashes, "setup": setup, "source": str(root)}, indent=2), encoding="utf8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("worktree", type=Path)
    parser.add_argument("--jobs", type=int, default=8)
    parser.add_argument("--stage-fixtures", action="store_true")
    parser.add_argument("--stage-only", action="store_true")
    parser.add_argument("--evidence", type=Path)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    checkout = args.worktree.resolve()
    expected = git(root, "rev-parse", "b488d716^{commit}")
    if checkout == root or git(checkout, "rev-parse", "HEAD") != expected:
        raise ValueError("use a separate worktree at b488d716")
    if args.jobs < 1:
        raise ValueError("parallelism must be positive")
    evidence = args.evidence.resolve() if args.evidence else root / "out/gm10/f/baseline-build"
    evidence.mkdir(parents=True, exist_ok=True)
    if args.stage_fixtures or args.stage_only:
        stage_fixtures(root, checkout, evidence)
    if args.stage_only:
        return
    # Binding emission reads this tracked source of API metadata even in a
    # sparse worktree. Restore the revision's original input when needed.
    for line in git(checkout, "ls-tree", "-r", "--name-only", "HEAD", "--", "openspec/changes").splitlines():
        if line.endswith("/evidence/bindable-audit.md") and not (checkout / line).is_file():
            git(checkout, "sparse-checkout", "add", Path(line).parent.as_posix())
    stamp = datetime.now().strftime("%Y%m%dT%H%M%S")
    build_rel = Path("out/build/x64-relWithDebugInfo")
    source_build = root / build_rel
    dest = checkout / build_rel
    dest.mkdir(parents=True, exist_ok=True)
    sources = sorted((source_build / "_deps").glob("*-src"))
    flags = cache_flags(source_build / "CMakeCache.txt")
    names = ["BUILD_SHARED_LIBS", "CA_WITH_TRACY"]
    for name in ("C_FLAGS", "CXX_FLAGS", "EXE_LINKER_FLAGS", "MODULE_LINKER_FLAGS", "SHARED_LINKER_FLAGS"):
        names.extend([f"CMAKE_{name}", f"CMAKE_{name}_RELWITHDEBINFO"])
    manifest = {"source": expected, "worktree": str(checkout), "referenceBuild": str(source_build),
                "flags": {name: flags[name] for name in names}, "dependencies": {}}
    print(f"Copying local inputs into {dest}", flush=True)
    copy_local(root / "out/cef/cef158", checkout / "out/cef/cef158")
    for source in sources:
        name = source.name[:-4]
        copy_local(source, dest / "_deps" / source.name)
        manifest["dependencies"][name] = (git(source, "rev-parse", "HEAD") if
                                          (source / ".git").exists() else "local SDK distribution")
    spec = importlib.util.spec_from_file_location("baseline_build", checkout / "build.py")
    driver = importlib.util.module_from_spec(spec)
    sys.path.insert(0, str(checkout))
    spec.loader.exec_module(driver)
    driver.config = "RelWithDebInfo"
    driver.BUILD_DIR = dest
    driver.NINJA_FILE = dest / "build.ninja"
    # The checkout's own driver sets up its pinned MSVC toolchain. Keep commands
    # free of shell-interpreted paths by passing cache values through a CMake file.
    cache = dest / "baseline-initial.cmake"
    settings = {name: (flags[name], "BOOL" if name in names[:2] else "STRING") for name in names}
    settings.update({"CA_SHADER_LIFETIME_PROBES": ("OFF", "BOOL"),
                     "FETCHCONTENT_FULLY_DISCONNECTED": ("ON", "BOOL"),
                     "FETCHCONTENT_UPDATES_DISCONNECTED": ("ON", "BOOL")})
    for source in sources:
        settings["FETCHCONTENT_SOURCE_DIR_" + source.name[:-4].upper()] = (
            (dest / "_deps" / source.name).as_posix(), "PATH")
    # CPM performs DOWNLOAD_ONLY population outside FetchContent on this
    # revision. Its own case-sensitive source overrides are required too.
    for name in flags["CPM_PACKAGES"].split(";"):
        directory = Path(flags[f"CPM_PACKAGE_{name}_SOURCE_DIR"]).name
        settings[f"CPM_{name}_SOURCE"] = ((dest / "_deps" / directory).as_posix(), "PATH")
    cache.write_text("".join(f"set({name} [==[{value}]==] CACHE {kind} \"\")\n"
                             for name, (value, kind) in settings.items()), encoding="utf8")
    manifest["testSourceChanges"] = git(checkout, "status", "--short", "--", "Test")
    manifest["configuration"] = cache.read_text(encoding="utf8")
    manifest_path = evidence / f"build-{stamp}.json"
    manifest_path.write_text(json.dumps(manifest, indent=2), encoding="utf8")
    os.chdir(checkout)
    os.environ["GIT_ALLOW_PROTOCOL"] = "file"
    os.environ["GIT_TERMINAL_PROMPT"] = "0"
    configure = f'cmake --preset x64-relWithDebugInfo -C "{cache}"'
    driver.run_msvc(configure)
    driver.patch_ninja()
    failures = driver.codegen()
    if not failures:
        failures.extend(driver.build_bindings())
    if failures:
        raise RuntimeError("\n".join(failures))
    overlay = evidence / "fixture-overlay.json"
    if overlay.exists():
        hashes = json.loads(overlay.read_text(encoding="utf8"))["files"]
        for name, expected_hash in hashes.items():
            if digest(checkout / name) != expected_hash:
                raise ValueError(f"baseline fixture changed before compilation: {name}")
            if Path(name).name not in {"Main.cpp", "TestSuites.inc"} and digest(root / name) != expected_hash:
                raise ValueError(f"comparison fixture changed before compilation: {name}")
        manifest["compiledFixtureSources"] = hashes
    targets = ("GPUBackendTester D3D12RenderBackend VulkanRenderBackend ThreadManager ShaderCompilerSlang "
               "WindowSystem IOManager_FS CAGeneralReourceSystem IMGUIContext CSharpHost CefWebView")
    compile_command = f'cmake --build "{dest}" --parallel {args.jobs} --target {targets}'
    driver.run_msvc(compile_command)
    os.environ["NuGetAudit"] = "false"
    os.environ["RestoreSources"] = os.environ.get("NUGET_PACKAGES", str(Path.home() / ".nuget/packages"))
    driver.build_managed()
    manifest["commands"] = [configure, compile_command]
    manifest["builtFlags"] = {k: v for k, v in cache_flags(dest / "CMakeCache.txt").items()
                              if k in settings or k == "CMAKE_BUILD_TYPE"}
    manifest["artifacts"] = {path.name: digest(path) for path in sorted((dest / "bin").iterdir())
                             if path.suffix.lower() in {".dll", ".exe"}}
    manifest_path.write_text(json.dumps(manifest, indent=2), encoding="utf8")
    print(f"Ordinary baseline: {dest / 'bin/GPUBackendTester.exe'}; manifest {manifest_path}", flush=True)


if __name__ == "__main__":
    main()
