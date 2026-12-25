"""Independent source/entry oracle and public backend membership tests."""
import argparse
from collections import Counter
import hashlib
from pathlib import Path
import re
import subprocess

from shader_target_layouts import (DEFAULT_BIN, TARGETS, artifact, check, decode_library,
                                   encode_membership, membership)

# The two sets are enumerated independently of reflection and the library.
CASES = {"Particles": (67, "particle", True), "Heat": (99, "sampleHeat", False)}


def source(module):
    count, name, block = CASES[module]
    fields = """
    Texture2D<float4> pictures[3];
    SamplerState lookup;
    StructuredBuffer<float> samples;
    RWStructuredBuffer<float> resultData;
"""
    text = ("struct Data { float gain; " + fields + "}; ParameterBlock<Data> inputs;\n" if block else
            "struct Scale {float gain;}; ConstantBuffer<Scale> inputs;\n" + fields)
    prefix = "inputs." if block else ""
    for i in range(count):
        entry = f"{name}{i}"
        if i == 31:
            text += f'[shader("vertex")] float4 {entry}():SV_Position {{return float4(inputs.gain,0,0,1);}}\n'
        elif i == 64:
            text += (f'[shader("fragment")] float4 {entry}():SV_Target {{return '
                     f'{prefix}pictures[2].SampleLevel({prefix}lookup,float2(0,0),0);}}\n')
        else:
            expr = str(i) + ".0"
            if i in (0, 32, 63, count - 1):
                expr += f" + {prefix}samples[0]"
            if i == count - 1:
                expr += " + inputs.gain"
            text += (f'[shader("compute")][numthreads(1,1,1)] void {entry}()'
                     f'{{{prefix}resultData[0] = {expr};}}\n')
    return text


def expected(module, synthetic=False):
    n, _, _ = CASES[module]
    if synthetic:
        return dict(inputs={0, 31, 32, 63, 64, n - 1}, lookup=set(), pictures=set(range(32)),
                    samples=set(range(n)), resultData=None)
    return dict(inputs={31, n - 1}, lookup={64}, pictures={64},
                samples={0, 32, 63, n - 1}, resultData=set(range(n)) - {31, 64})


def entries(module):
    n, name, _ = CASES[module]
    return [{31: "vertex", 64: "fragment"}.get(i, "compute") + ":" + name + str(i) for i in range(n)]


def describe(n, ids):
    return ("conservative:all" if ids is None else "exact:" + "".join(str(i) + "," for i in sorted(ids))) + "/" + str(n)


KINDS = {"inputs": 0, "pictures": 1, "samples": 2, "resultData": 2, "lookup": 3}
# Explicit physical paths derived from the fixture declarations. The last
# module has a loose resource and must retain the existing flat binding mode.
LAYERED = {
    "S8Boundary": {"scene": (0, 1), "scene->.value.tex": (1, 1), "scene->.value.samp": (3, 1),
                   "scene->.cb": (0, 1), "scene->.cb->.tex": (1, 1), "scene->.cb->.samp": (3, 1),
                   "scene->.nested": (0, 1), "scene->.nested->.tex": (1, 1), "scene->.nested->.samp": (3, 1)},
    "S8Samplers": {"scene->.tex": (1, 1), "scene->.samp[]": (3, 1),
                   "scene->.nested->.tex": (1, 1), "scene->.nested->.samp[]": (3, 1)},
    "Mixed": {"page": (0, 0), "page.tex": (1, 0), "page.samp": (3, 0),
              "page.section": (0, 1), "page.section.tex": (1, 1), "page.section.samp": (3, 1),
              "extra": (2, 1)},
}


def logical(path):
    return path.replace("->", "").replace("[]", "")


def run_phases(binary, root, src, mode, counts):
    import os
    logs = {}
    for phase in ("disabled", "cold", "hot"):
        dest = root / ("products" if phase == "disabled" else phase)
        env = dict(os.environ)
        env.pop("ENTRY_PROBE_CACHE", None)
        if phase != "disabled":
            env["ENTRY_PROBE_CACHE"] = str(root / "cache")
        result = subprocess.run([binary / "ShaderBuildProbe.exe", src, dest, mode], env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=240)
        (root / (phase + ".log")).write_bytes(result.stdout)
        check(result.returncode == 0, result.stdout[-1200:])
        logs[phase] = re.sub(r"\x1b\[[0-9;]*m", "", result.stdout.decode("utf8", errors="replace")).splitlines()
        expected_calls = Counter()
        for target, backend in TARGETS:
            for module, n in counts.items():
                stats = {"disabled": f"0 1 1 {n} disabled", "cold": f"0 1 1 {n} cache miss",
                         "hot": "1 0 0 0 hit"}[phase]
                expected_calls[f"CACHE {target} {module}.slang {stats}"] += 1
            for kind in (("real", "synthetic") if mode == "entries" else ("real",)):
                lib = artifact(dest / kind / "assets", backend)
                check(lib == artifact(root / "products" / kind / "assets", backend), (mode, phase, backend))
        actual = Counter(line for line in logs[phase] if line.startswith("CACHE "))
        check(actual == expected_calls, (actual, expected_calls))
    for phase in ("cold", "hot"):
        def outputs(key):
            return Counter(line for line in logs[key] if line.startswith(("REFLECT ", "PROGRAM ", "RANGE ", "RANGES ")))
        check(outputs(phase) == outputs("disabled"), "changed reflection after " + phase)
    print(mode, "disabled, cold, new-process hot: identical libraries, ordered programs and reflection")
    return logs["disabled"]


def layers(binary, root):
    base = Path(__file__).resolve().parents[1] / "Test/ShaderParameters"
    work = root / "layered"
    src = work / "src"
    src.mkdir(parents=True)
    for name in LAYERED:
        path = name + ".slang"
        (src / path).write_bytes((base / ("Entries" if name == "Mixed" else "Draw") / path).read_bytes())
    lines = run_phases(binary, work, src, "layers", {name: 2 for name in LAYERED})
    wanted = Counter()
    for target, backend in TARGETS:
        raw, _ = artifact(work / "products/real/assets", backend)
        _, records = membership(raw)
        check(sorted(len(v) for _, tag, v in records if tag == 2) == [0, 4, 9], "native extent")
        _, layouts = decode_library(raw, target)
        for module, fields in LAYERED.items():
            file = module + ".slang"
            ordered = ["vertex:shape", "fragment:shade"] if module == "Mixed" else ["vertex:vert", "fragment:frag"]
            check(layouts[file]["entries"] == ordered, file)
            for i, entry in enumerate(ordered):
                wanted[f"PROGRAM {target} {file} {i} {entry}"] += 1
            wanted[f"RANGES {target} {file} {0 if module == 'Mixed' else len(fields)}"] += 1
            for path, (kind, index) in fields.items():
                expected_use = f"{kind} {describe(2, {index})}"
                wanted[f"REFLECT {target} {file} {logical(path)} {expected_use}"] += 1
                if module != "Mixed":
                    wanted[f"RANGE {target} {file} {path} {expected_use}"] += 1
    actual = Counter()
    for line in lines:
        if line.startswith("PROGRAM "):
            check(int(line.rsplit(" ", 1)[1]) > 0, line)
            actual[line.rsplit(" ", 1)[0]] += 1
        elif line.startswith(("REFLECT ", "RANGE ", "RANGES ")):
            actual[line] += 1
    check(actual == wanted, (actual - wanted, wanted - actual))
    (work / "products/real").rename(root / "products/layers")
    print("Independent nested and mixed reflection, binding paths and entry identity verified")


def compile_entries(binary, root):
    src = root / "src"
    src.mkdir(parents=True)
    for module in CASES:
        (src / (module + ".slang")).write_text(source(module), encoding="ascii")
    lines = run_phases(binary, root, src, "entries", {m: n for m, (n, _, _) in CASES.items()})
    programs, reflection = [], []
    for target, _ in TARGETS:
        for module, (n, _, _) in CASES.items():
            programs.extend(f"PROGRAM {target} {module}.slang {i} {entry}" for i, entry in enumerate(entries(module)))
            for field, ids in expected(module).items():
                path = ("inputs." if module == "Particles" and field != "inputs" else "") + field
                reflection.append(f"REFLECT {target} {module}.slang {path} {KINDS[field]} {describe(n, ids)}")
    actual = [line for line in lines if line.startswith("PROGRAM ")]
    check(all(re.search(r" [1-9][0-9]*$", line) for line in actual), "empty programs")
    check(Counter(line.rsplit(" ", 1)[0] for line in actual) == Counter(programs), "program identity mismatch")
    observed = Counter(line for line in lines if line.startswith("REFLECT "))
    check(observed == Counter(reflection), (observed - Counter(reflection), Counter(reflection) - observed))
    print("Verified", len(actual), "programs and", len(observed), "reflection sets")


def check_records(payload, target, synthetic):
    prefix, records = membership(payload)
    check(prefix + encode_membership(records) == payload, "entry encoding")
    _, layouts = decode_library(prefix, target)
    check({s: m["entries"] for s, m in layouts.items()} ==
          {s + ".slang": entries(s) for s in CASES}, "mismatched entry order")
    expected_sets, actual = Counter(), Counter()
    for module, (n, _, block) in CASES.items():
        for ids in expected(module, synthetic).values():
            identity = n, None if ids is None else tuple(sorted(ids))
            expected_sets[1, identity] += 2  # reflection and flat binding copy
            if block:
                expected_sets[2, identity] += 1
    for _, tag, values in records:
        for _, kind, n, words in values:
            if kind:
                members = None if kind == 2 else tuple(i for i in range(n) if words[i // 32] >> (i % 32) & 1)
                actual[tag, (n, members)] += 1
    check(expected_sets == actual, (expected_sets - actual, actual - expected_sets))
    return prefix, records


def native_record(data, field, bit):
    _, records = membership(data)
    values, = [v for _, tag, v in records if tag == 2 and v]
    ids = expected("Particles")[field]
    n = CASES["Particles"][0]
    pos, = [start for start, kind, count, words in values
            if kind == 1 and count == n and {i for i in range(n) if words[i // 32] >> (i % 32) & 1} == ids]
    start = values[0][0] - 8  # vector size, without the library record's offset and tag
    end = values[-1][0] + 16 + len(values[-1][3]) * 4
    check(0 <= bit < n, bit)
    return data[start:end], pos + 16 + bit // 8 - start, 1 << (bit % 8)


def corrupt_cache(root):
    """Copy the hot cache. Change only one in-domain native member per affected module."""
    import shutil
    cache = root / "damaged"
    shutil.copytree(root / "cache", cache)
    seen = Counter()
    for path in cache.glob("*.bin"):
        raw = path.read_bytes()
        payload = bytearray(raw[72:])
        check(int.from_bytes(raw[:8], "little") == len(payload) and
              raw[8:72] == hashlib.sha256(payload).hexdigest().encode(), path)
        key_size = int.from_bytes(payload[8:16], "little")
        end = 16 + key_size
        check(payload[16:end] == path.stem.encode(), path)
        length = int.from_bytes(payload[end:end + 8], "little")
        module = payload[end + 8:end + 8 + length].decode()
        (target, backend), = [(t, b) for t, b in TARGETS if
                               len(t).to_bytes(8, "little") + t.encode() in payload]
        seen[target, module] += 1
        data, _ = artifact(root / "products/real/assets", backend)
        record, offset, mask = native_record(data, "inputs", 64)
        if module != "Particles.slang":
            check(record not in payload, (path, module))
            continue
        check(payload.count(record) == 1, (target, path))
        position = payload.index(record) + offset
        payload[position] ^= mask
        path.write_bytes(raw[:8] + hashlib.sha256(payload).hexdigest().encode() + payload)
        print("native cache mutation", target, module, path.name, "payload offset", position, "mask", mask)
    check(seen == Counter((t, m + ".slang") for t, _ in TARGETS for m in CASES), seen)
    shutil.copytree(cache, root / "damaged-input")
    return cache


def recover_cache(binary, root):
    import os
    cache = corrupt_cache(root)
    for phase in ("rebuild", "recovered"):
        dest = root / phase
        result = subprocess.run([binary / "ShaderBuildProbe.exe", root / "src", dest, "entries"],
                                env=dict(os.environ, ENTRY_PROBE_CACHE=str(cache)),
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=240)
        (root / (phase + ".log")).write_bytes(result.stdout)
        check(result.returncode == 0, result.stdout[-1200:])

        def rows(name, prefixes):
            raw = (root / (name + ".log")).read_text(encoding="utf8", errors="replace")
            lines = re.sub(r"\x1b\[[0-9;]*m", "", raw).splitlines()
            return Counter(line for line in lines if line.startswith(prefixes))

        wanted = Counter()
        for target, backend in TARGETS:
            for module, (n, _, _) in CASES.items():
                stats = (f"0 1 1 {n} Inconsistent native shader membership: inputs"
                         if module == "Particles" and phase == "rebuild" else "1 0 0 0 hit")
                wanted[f"CACHE {target} {module}.slang {stats}"] += 1
            for kind in ("real", "synthetic"):
                check(artifact(dest / kind / "assets", backend) ==
                      artifact(root / "products" / kind / "assets", backend), (phase, backend, kind))
        actual = rows(phase, "CACHE ")
        check(actual == wanted, (actual, wanted))
        prefixes = ("REFLECT ", "PROGRAM ", "RANGE ", "RANGES ")
        check(rows(phase, prefixes) == rows("disabled", prefixes), "wrong recovered reflection")
        print(phase, "validated missing/hit counts, reasons, reflection and libraries")


def fixtures(root):
    for target, backend in TARGETS:
        filename = backend + "ShaderLibrary.shLib"

        def write(kind, data, version=4):
            dest = root / kind
            path = dest / "assets" / filename
            meta = dest / "assets.shader-manifests" / (filename + ".manifest")
            path.parent.mkdir(parents=True, exist_ok=True)
            meta.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
            meta.write_text(f"shLib-v{version}\n{backend.lower()}\n{hashlib.sha256(data).hexdigest()}\n",
                            encoding="ascii")
            artifact(path.parent, backend, version)

        data, _ = artifact(root / "real/assets", backend)
        prefix, records = check_records(data, target, False)
        fake, _ = artifact(root / "synthetic/assets", backend)
        other, _ = check_records(fake, target, True)
        check(prefix == other and data != fake, "changed layout/programs or missing memberships")
        write("legacy", prefix, 3)

        def damage(name, pos, mask):
            buf = bytearray(data)
            buf[pos] ^= mask
            write(name, buf)

        first, _, _, words = next(v[0] for _, tag, v in records if tag == 1 and v[0][1] == 1)
        damage("tail", first + 16 + 4 * len(words) - 1, 128)
        damage("offset", len(prefix), 1)
        damage("count", first + 4, 1)
        damage("kind", first, 128)
        damage("copy", records[-1][2][0][0] + 16, 1)
        for name, field, bit in (("native-high", "inputs", 64), ("native-low", "samples", 0)):
            record, offset, mask = native_record(data, field, bit)
            check(data.count(record) == 1, name)
            damage(name, data.index(record) + offset, mask)
        # Change just the order of the entry declarations in the layout section.
        left, right = b"compute:particle0", b"compute:particle1"
        start = len(prefix) - 16 - int.from_bytes(prefix[-16:-8], "little")
        a, b = data.index(left, start), data.index(right, start)
        buf = bytearray(data)
        buf[a:a+len(left)], buf[b:b+len(right)] = right, left
        write("order", buf)
        print(backend, "roundtrip, real and synthetic memberships; nine rehashed negatives")


def check_stages(log, synthetic):
    found, wanted = Counter(), Counter()
    for module, path, usage, stage, sync in re.findall(
            r"Shader binding (Heat|Particles)\.slang (\S+) (\S+) stages=(\d+) sync=(\d+)", log):
        found[module, path, usage, int(stage), int(sync)] += 1
    for module, (n, _, block) in CASES.items():
        for name, ids in expected(module, synthetic).items():
            mask = 0
            for i in range(n) if ids is None else ids:
                mask |= {31: 1, 64: 16}.get(i, 32)
            path = name
            if block and name != "inputs":
                path = "inputs->." + name + ("[]" if name == "pictures" else "")
            wanted[module, path, describe(n, ids), mask, 49] += 1
    check(wanted == found, (wanted - found, found - wanted))
    hierarchy = Counter()
    for module, (n, _, block) in CASES.items():
        for field, ids in expected(module, synthetic).items():
            path = ("inputs." if block and field != "inputs" else "") + field
            mask = 0
            for i in range(n) if ids is None else ids:
                mask |= {31: 1, 64: 16}.get(i, 32)
            hierarchy[f"{module}.slang {path} kind={KINDS[field]} {describe(n, ids)} stages={mask} sync=49"] += 1
    verify_log(log, "Shader hierarchy ", hierarchy)


def verify_log(log, prefix, wanted):
    observed = Counter(line.split(prefix, 1)[1].strip() for line in log.splitlines() if prefix in line)
    check(observed == wanted, (observed - wanted, wanted - observed))


def check_layers(log):
    hierarchy, bindings = Counter(), Counter()
    for module, fields in LAYERED.items():
        for path, (kind, i) in fields.items():
            value = f"{describe(2, {i})} stages={1 if i == 0 else 16} sync=17"
            hierarchy[f"{module}.slang {logical(path)} kind={kind} {value}"] += 1
            # Mixed uses cached flat descriptors. Their association and order
            # are also checked against each hierarchy node by the v4 reader.
            key = path.split(".")[-1] if module == "Mixed" else path
            bindings[f"{module}.slang {key} {value}"] += 1
    verify_log(log, "Shader hierarchy ", hierarchy)
    verify_log(log, "Shader binding ", bindings)


def check_mount(log):
    for version in range(1, 5):
        check(f"MeshV{version} shLib-v{version} " in log, f"missing v{version} branch")
    for name in ("legacy", "offset", "count", "tail", "kind", "copy", "order", "native-high", "native-low"):
        check("Entry rejection " + name + " " in log, name)
    for step, next_step in (("real", "synthetic"), ("synthetic", "restored"), ("restored", "layers")):
        start, end = "Entry fixture " + step, "Entry fixture " + next_step
        check(log.count(start) == log.count(end) == 1, step)
        check_stages(log.split(start)[1].split(end)[0], step == "synthetic")
    check(log.count("Entry fixture finished") == 1, "missing completion marker")
    check_layers(log.split("Entry fixture layers")[1].split("Entry fixture finished")[0])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=DEFAULT_BIN)
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--layout-fixtures", type=Path,
                        help="Also run both GPU hosts with shader_target_layouts.py --prepare output")
    args = parser.parse_args()
    compile_entries(args.bin.resolve(), args.root.resolve())
    fixtures(args.root.resolve() / "products")
    recover_cache(args.bin.resolve(), args.root.resolve())
    layers(args.bin.resolve(), args.root.resolve())
    if args.layout_fixtures:
        import gpu_sync
        destination = args.root / "mounts"
        exe = args.bin.resolve() / "GPUBackendTester.exe"
        gpu_sync.manifest(destination, exe)
        env = dict(CASCADED_LAYOUT_FIXTURES=str(args.layout_fixtures.resolve()),
                   CASCADED_ENTRY_FIXTURES=str(args.root.resolve() / "products"))
        for _, backend in TARGETS:
            api = backend.lower()
            data, _ = gpu_sync.run(destination / api, api, "TestShaderLibraryMounts",
                                  trace=False, extra=env, exe=exe)
            check_mount(data)
            print(backend, "v1-v4, entry diagnostics, rejection, replacement and recovery verified")
