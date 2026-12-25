"""Exercise persistent shader reuse across real project processes and retain every candidate and log."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
from threading import Barrier
import time


TOOLS = Path(__file__).resolve().parent
FIXTURE = TOOLS.parent / "Test/ShaderParameters/Typed"
PROBE, TYPED = "Shaders/Test/Probe.slang", "Shaders/Test/Typed.slang"
TARGETS = {"spirv": "Vulkan", "dxil": "D3D12"}
ALL = {(t, m) for t in TARGETS for m in (PROBE, TYPED)}
PROBES = {(t, PROBE) for t in TARGETS}
DXIL = {("dxil", m) for m in (PROBE, TYPED)}
CS = "CAResources/Typed.g.cs"
REPORT = "ShaderBuild report "


def check(condition, detail):
    if not condition:
        raise AssertionError(detail)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def replace(path, old, new):
    text = path.read_text("utf8")
    check(text.count(old) == 1, (path, old))
    path.write_text(text.replace(old, new), encoding="utf8")


def products(folder, define):
    receipt = json.loads((folder / "candidate.json").read_bytes())
    files = {item["path"]: item["sha256"] for item in receipt["files"]}
    expected = {CS, "CAResources/Typed.g.h"}
    artifacts = {}
    for target, backend in TARGETS.items():
        name = backend + "ShaderLibrary.shLib"
        library = "CAAssets/" + name
        manifest = "CAAssets.shader-manifests/" + name + ".manifest"
        expected.update([library, manifest])
        work = folder / ".build" / target
        index = json.loads((work / "index.json").read_bytes())
        check(index["library"] == files[library] and len(index["modules"]) == 2, work)
        check((folder / manifest).read_text("ascii").splitlines() ==
              ["shLib-v4", backend.lower(), files[library]], manifest)
        for i, item in enumerate(index["modules"]):
            key = target, item["module"]
            check(item["macros"] == ({"CACHE_BIAS": "1"} if define and target == "dxil" else {}), item)
            check(item["target"] == target and item["assembled"] == item["artifact"] and
                  item["projection"] == digest(work / f"{i}.json"), item)
            artifacts[key] = item["artifact"], item["projection"]
    check(artifacts.keys() == ALL and len(receipt["files"]) == len(expected) and
          files == {p: digest(folder / p) for p in expected}, folder)
    return files, artifacts


def exercise(binary, base):
    base.mkdir(parents=True, exist_ok=True)
    check(not any(base.iterdir()), f"Expected an empty results directory: {base}")
    project, cache, tools = base / "project", base / "cache", base / "Tools"
    root = project / "CAResources"
    shutil.copytree(FIXTURE / "Shaders", root / "Shaders")
    config = json.loads((FIXTURE / "ShaderParameters.json").read_bytes())
    (project / "ShaderParameters.json").write_text(json.dumps(dict(config, root="CAResources")), encoding="utf8")
    (tools / "CodeGen").mkdir(parents=True)
    for source in (TOOLS / "build_project_shaders.py", TOOLS / "generate_shader_parameters.py", *TOOLS.glob("CodeGen/*.py")):
        shutil.copyfile(source, tools / source.relative_to(TOOLS))

    high, low = base / "high", base / "low"
    includes = [high, low]
    for path in includes:
        path.mkdir()
    define = False
    shared, bridge, bias = (root / "Shaders/Test" / name for name in ("Shared.hslang", "Bridge.hslang", "Bias.hslang"))
    imported, leaf = low / "CacheColor.slang", low / "Tint.hslang"
    shared.write_text("""#ifdef CACHE_BIAS
#include "Bias.hslang"
#else
#define EXTRA 0.0
#endif
#define OFFSET (0.01 + EXTRA)
""", encoding="utf8")
    bias.write_text("#define EXTRA (CACHE_BIAS * 0.02)\n", encoding="utf8")
    bridge.write_text('#include "Tint.hslang"\n', encoding="utf8")
    imported.write_text("public float cacheColor() { return 0.03; }\n", encoding="utf8")
    leaf.write_text("#define TINT 0.04\n", encoding="utf8")
    for module in (PROBE, TYPED):
        path = root / module
        prefix = 'import CacheColor;\n#include "Bridge.hslang"\n' if module == PROBE else ""
        path.write_text(prefix + '#include "Shared.hslang"\n' + path.read_text("utf8"), encoding="utf8")
    replace(root / PROBE, "v.pair.weight,", "v.pair.weight + OFFSET + TINT + cacheColor(),")
    replace(root / TYPED, "scene.light.gain,", "scene.light.gain + OFFSET,")

    def run(label, directory, barrier=None, failure=False):
        folder = base / label
        log = base / (label + ".log")
        command = [sys.executable, "-B", tools / "build_project_shaders.py", project, "--bin", binary,
                   "--manifest", "ShaderParameters.json", "--backend", "vulkan", "--backend", "d3d12",
                   "--candidate", folder, "--include", includes[0], "--include", includes[1]]
        command += ["--cache", directory] if directory else ["--no-cache"]
        if define:
            command += ["--define", "dxil:CACHE_BIAS=1"]
        with log.open("xb") as out, subprocess.Popen(command, stdout=out, stderr=subprocess.STDOUT,
                                                     env=dict(os.environ, PYTHONIOENCODING="utf8")) as proc:
            start = time.time_ns()
            if barrier:
                barrier.wait()
                check(proc.poll() is None, f"{label} ended before both processes started")
            status = proc.wait()
            timing = dict(pid=proc.pid, start_ns=start, end_ns=time.time_ns(), status=status, argv=list(map(str, command)))
            log.with_suffix(".json").write_text(json.dumps(timing, indent=2), encoding="utf8")
        check((status != 0) == failure, log)
        lines = log.read_text("utf8", errors="replace").splitlines()
        reports = {}
        for line in lines:
            if line.startswith(REPORT):
                report = json.loads(line[len(REPORT):])
                key = report["target"], report["module"]
                check(key not in reports and key in ALL, (log, key))
                reports[key] = report
        if failure:
            report = reports["spirv", PROBE]
            check(not report["hit"] and report["reason"].startswith("failed") and
                  {Path(p): h for p, h in report["files"].items()}.get(leaf) == "" and
                  any(leaf.name in line for line in lines if not line.startswith(REPORT)) and
                  not (folder / "candidate.json").exists(), log)
            return report["files"]
        check(reports.keys() == ALL and len({r["key"] for r in reports.values()}) == len(ALL), log)
        traces = [line for line in lines if line.startswith("ShaderBuild compile ")]
        expected_traces = []
        for (target, module), report in reports.items():
            hit = report["hit"]
            counts = report["links"], report["layouts"], report["entries"]
            check(type(hit) is bool and counts == ((0, 0, 0) if hit else (1, 1, 2)), (log, report))
            check(re.fullmatch("[a-f0-9]{64}", report["key"]) and report["reason"], (log, report))
            if not hit:
                macro = " CACHE_BIAS=1" if define and target == "dxil" else ""
                expected_traces.append(f"ShaderBuild compile {target} {module} links=1{macro} layouts=1 entries=2")
            if directory:
                check(report["toolchain"] and (directory / (report["key"] + ".bin")).is_file(), (log, report))
            else:
                check(not hit and report["reason"] == "disabled", (log, report))
            deps = {Path(p): h for p, h in report["files"].items()}
            required = {root / module, shared}
            if define and target == "dxil":
                required.add(bias)
            if module == PROBE:
                required.update([bridge, imported])
                for path in includes:
                    dependency = path / leaf.name
                    required.add(dependency)
                    if dependency.exists():
                        break
            check(required <= deps.keys() and (bias in deps) == (bias in required), (log, required, deps))
            for path, value in deps.items():
                check(path.is_absolute() and value == (digest(path) if path.exists() else ""), (log, path, value))
        check(sorted(traces) == sorted(expected_traces), (log, traces, expected_traces))
        return reports, products(folder, define), timing

    def compare(label, result, clean, misses):
        reports, output, _ = result
        compiled = {k for k, r in reports.items() if not r["hit"]}
        check(misses is None or compiled == misses, (label, compiled, misses))
        check(output == clean[1], (label, output, clean[1]))
        for key, report in reports.items():
            check(report["files"] == clean[0][key]["files"], (label, key, "dependency mismatch"))
        print(f"PASS {label}: compiled {sorted(compiled)}", flush=True)
        return compiled

    previous = None

    def case(label, misses, changes=None):
        nonlocal previous
        result = run(label, cache)
        clean = run(label + "-clean", None)
        compare(label, result, clean, misses)
        if previous:
            files, artifacts = result[1]
            old_files, old_artifacts = previous
            changed = {k for k in ALL if artifacts[k][0] != old_artifacts[k][0]}
            check(changed == (misses if changes is None else changes), (label, changed))
            if not changed:
                expected = {CS} if label == "template" else set()
                check({p for p in files if files[p] != old_files[p]} == expected and artifacts == old_artifacts, label)
        previous = result[1]
        return result[0], clean

    case("cold", ALL)
    hot, _ = case("hot", set())
    # A legacy version at the *current* lookup key must miss for the right
    # reason even when length and digest are both correct.
    for version in (1, 2):
        label = f"old-version-{version}"
        for report in hot.values():
            path = cache / (report["key"] + ".bin")
            raw = path.read_bytes()
            check(int.from_bytes(raw[:8], "little") == len(raw) - 72 and
                  int.from_bytes(raw[72:80], "little") == 3, path)
            legacy = version.to_bytes(8, "little") + raw[80:]
            path.write_bytes(raw[:8] + hashlib.sha256(legacy).hexdigest().encode("ascii") + legacy)
            shutil.copyfile(path, base / (label + "-" + path.name))
        rebuilt, _ = case(label, ALL, set())
        check(all("cache version mismatch" in r["reason"] for r in rebuilt.values()), rebuilt)
        case(label + "-rebuilt-hit", set())
    replace(tools / "CodeGen/typed_cs.py", '"#nullable enable"', '"// cache test", "#nullable enable"')
    case("template", set())
    replace(root / TYPED, "gain + OFFSET", "gain + 0.05 + OFFSET")
    case("entry", ALL - PROBES)
    replace(shared, "0.01", "0.06")
    case("shared", ALL)
    replace(imported, "0.03", "0.07")
    case("import", PROBES)
    before = leaf.stat()
    replace(leaf, "0.04", "0.08")
    os.utime(leaf, ns=(before.st_atime_ns, before.st_mtime_ns))
    check((before.st_size, before.st_mtime_ns) == (leaf.stat().st_size, leaf.stat().st_mtime_ns), leaf)
    case("transitive-same-time", PROBES)
    leaf = leaf.rename(low / "Renamed.hslang")
    replace(bridge, "Tint.hslang", leaf.name)
    replace(leaf, "0.08", "0.09")
    case("rename", PROBES)
    shadow = high / leaf.name
    shadow.write_text("#define TINT 0.11\n", encoding="utf8")
    case("shadow", PROBES)
    shadow.unlink()
    reports, _ = case("fallback", PROBES)
    victim = cache / (reports["spirv", PROBE]["key"] + ".bin")
    saved = digest(victim)
    leaf.unlink()
    check(run("missing", cache, failure=True) == run("missing-clean", None, failure=True), "missing dependency trace")
    check(digest(victim) == saved, "failed compilation replaced a valid record")
    leaf.write_text("#define TINT 0.12\n", encoding="utf8")
    case("restore", PROBES)
    shadow.write_text("#define TINT 0.14\n", encoding="utf8")
    case("shadow-again", PROBES)
    includes.reverse()
    # SPIR-V debug records embed the ordered -I list even in Typed, which only
    # includes local files. Its DXIL does not contain that list.
    reports, clean = case("reorder", ALL, PROBES | {("spirv", TYPED)})
    for label, first, second in (("shadow-again", high, low), ("reorder", low, high)):
        spirv = (base / label / "CAAssets/VulkanShaderLibrary.shLib").read_bytes()
        flags = f'-I "{first.as_posix()}" -I "{second.as_posix()}"'.encode()
        check(spirv.count(flags) == 4, (label, flags))
    key = "spirv", PROBE
    victim = cache / (reports[key]["key"] + ".bin")
    donor = cache / (reports["dxil", PROBE]["key"] + ".bin")
    victim.write_bytes(victim.read_bytes()[:17])
    reports, _ = case("truncated", {key}, set())
    check("length" in reports[key]["reason"], reports[key])
    compare("repaired", run("repaired", cache), clean, set())
    shutil.copyfile(donor, victim)
    reports, _ = case("wrong-target", {key}, set())
    check("identity" in reports[key]["reason"], reports[key])
    compare("recovered", run("recovered", cache), clean, set())
    define = True
    case("macro", DXIL)
    replace(bias, "0.02", "0.13")
    _, clean = case("conditional", DXIL)

    concurrent = base / "parallel-cache"
    barrier = Barrier(2, timeout=60)
    with ThreadPoolExecutor(max_workers=2) as pool:
        left, right = pool.map(lambda name: run(name, concurrent, barrier), ("left", "right"))
    a, b = left[2], right[2]
    check(a["pid"] != b["pid"] and max(a["start_ns"], b["start_ns"]) < min(a["end_ns"], b["end_ns"]), (a, b))
    check(compare("left", left, clean, None) | compare("right", right, clean, None) == ALL, "missing cold compilation")
    compare("parallel-hot", run("parallel-hot", concurrent), clean, set())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, required=True)
    parser.add_argument("--results", type=Path, required=True)
    args = parser.parse_args()
    exercise(args.bin.resolve(), args.results.resolve())
