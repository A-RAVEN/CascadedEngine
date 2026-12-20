"""Check dependency races and mount hot shader libraries after deleting their build cache."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from unittest.mock import patch

import build_project_shaders as project_build
from shader_target_layouts import ROOT, DEFAULT_BIN, TARGETS, artifact, check


def snapshot(folder):
    return {p.relative_to(folder): p.read_bytes() for p in folder.rglob("*") if p.is_file()}


def run(binary, base, alternate):
    base.mkdir(parents=True, exist_ok=True)
    check(not any(base.iterdir()), "Use an empty results directory")
    cache, project = base / "cache", base / "project"
    content = project / "CAResources"
    source = content / "Shaders/Test/Probe.slang"
    source.parent.mkdir(parents=True)
    shutil.copyfile(ROOT / "Test/ShaderParameters/Typed/Shaders/Test/Probe.slang", source)

    def execute(name, args, env=None, success=True):
        log = base / f"{name}.log"
        with log.open("wb") as output:
            result = subprocess.run(args, cwd=binary, stdout=output, stderr=subprocess.STDOUT,
                                    env=env, timeout=120)
        check((result.returncode == 0) == success, f"See {log}: {result.returncode}")
        return log.read_text("utf8", errors="replace")

    def build(name, expected_hits, env=None, persist=True):
        work = base / name
        command = [sys.executable, "-B", ROOT / "Tools/build_project_shaders.py", project,
                   "--bin", binary, "--backend", "vulkan", "--backend", "d3d12", "--candidate", work]
        execute(name, command + (["--cache", cache] if persist else ["--no-cache"]), env)
        events = {}
        for target, backend in TARGETS:
            folder = work / ".build" / target
            event, = json.loads((folder / "dependencies.json").read_bytes())
            check(event["target"] == target and event["hit"] == (target in expected_hits), event)
            check(event["links"] == int(not event["hit"]), event)
            events[target] = event
            artifact(work / "CAAssets", backend)
        return events

    def compare(a, b):
        for _, backend in TARGETS:
            check(artifact(base / a / "CAAssets", backend) == artifact(base / b / "CAAssets", backend), backend)

    cold = build("cold", set())
    build("hot", {"spirv", "dxil"})
    compare("hot", "cold")
    if alternate:
        env = dict(os.environ, PATH=str(alternate.parent) + os.pathsep + os.environ["PATH"])
        changed = build("changed", {"spirv"}, env)
        for event in (cold["dxil"], changed["dxil"]):
            print(event["toolchain"], flush=True)
        signature = alternate.as_posix() + "#" + hashlib.sha256(alternate.read_bytes()).hexdigest()
        check(signature.lower() in changed["dxil"]["toolchain"].lower()
              and signature.lower() not in cold["dxil"]["toolchain"].lower(), "Expected a different loaded DXC")
        build("clean", set(), env, False)
        compare("changed", "clean")
        print("PASS changed DXC compiled only DXIL and matched clean libraries")

    # The stale-request proxy edits precisely after the compiler returned its program bytes.
    stale = base / "stale"
    stale_root = stale / "CAResources"
    stale_root.mkdir(parents=True)
    path = stale_root / "Probe.slang"
    shutil.copyfile(source, path)
    seed = [sys.executable, "-B", ROOT / "Tools/build_project_shaders.py", stale,
            "--bin", binary, "--backend", "vulkan", "--cache", cache]
    execute("seed", seed)
    original = path.read_bytes()
    before = snapshot(cache)
    saved = artifact(stale / "CAAssets", "Vulkan")
    path.write_bytes(original + b"\n// new request\n")
    line = execute("during", [binary / "ShaderSpirvProbe.exe", "--stale", stale_root, cache])
    check("stale rejected compiles=1 links=1" in line and snapshot(cache) == before, line)
    path.write_text("broken shader {", encoding="utf8")
    error = execute("broken", seed, success=False)
    check("failed" in error and snapshot(cache) == before and artifact(stale / "CAAssets", "Vulkan") == saved, error)
    path.write_bytes(original)
    check("ShaderBuild hit spirv Probe.slang" in execute("retry", seed), "lost valid entry")
    print("PASS stale compile and syntax error preserved previous index and published library")

    header = base / "headers/Color.hslang"
    header.parent.mkdir()
    header.write_text("#define COLOR_ALPHA 0.9\n", encoding="utf8")
    path.write_bytes(b'#include "Color.hslang"\n' + original.replace(b"v.pair.weight,", b"COLOR_ALPHA,"))
    real = project_build.invoke

    def edit_header(*args):
        receipt = real(*args)
        header.write_text("#define COLOR_ALPHA 0.8\n", encoding="utf8")
        return receipt

    with patch.object(project_build, "invoke", edit_header):
        try:
            project_build.build(stale, binary, backends=["vulkan"], includes=[header.parent], cache=cache)
        except ValueError as error:
            check("input changed" in str(error) and str(header) in str(error).replace("/", os.sep), error)
        else:
            raise AssertionError("Published an out-of-date external header")
    check(artifact(stale / "CAAssets", "Vulkan") == saved, "external edit changed active output")
    print("PASS changed external header rejected before installation")

    products = base / "hot/CAAssets"
    original = {b: artifact(products, b) for _, b in TARGETS}
    check(cache.parent == base and not cache.is_symlink() and any(cache.glob("*.bin")), cache)
    shutil.rmtree(cache)
    check(not cache.exists(), cache)
    test = "TestCachedShaderLibraries"
    report = base / "mount.json"
    env = dict(os.environ, CASCADED_CACHED_SHADER_ASSETS=str(products), CASCADED_TEST_OFFSCREEN="1")
    execute("mount", [binary / "GPUBackendTester.exe", "--test", test, "--backend", "vulkan", "--headless",
                      "10", "--report", report], env)
    record, = json.loads(report.read_bytes())
    check(record["name"] == test and record["status"] == "pass" and record["exit_code"] == 0, record)
    detail = base / "mount.detail.log"
    shutil.copyfile(binary / "test_output" / f"{test}.log", detail)
    text = detail.read_text("utf8", errors="replace")
    for backend, stride in (("Vulkan", 160), ("D3D12", 140)):
        check(artifact(products, backend) == original[backend], "unexpected rebuild")
        digest = hashlib.sha256(original[backend][0]).hexdigest()
        check(any(f"cached RenderBackend_{backend}" in line and f"digest={digest} stride={stride}" in line
                  for line in text.splitlines()), backend)
    check(text.count("[dual] x=") == 8 and not cache.exists(), detail)
    print("PASS cache removed, both existing libraries mounted without compiler, eight pixels verified")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=DEFAULT_BIN)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--alternate-dxc", type=Path)
    options = parser.parse_args()
    run(options.bin.resolve(), options.results.resolve(), options.alternate_dxc)
