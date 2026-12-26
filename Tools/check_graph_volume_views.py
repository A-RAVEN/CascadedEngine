"""Run and replay the D3D12 & Vulkan graph volume-view and full-buffer readback regression."""
import argparse
from pathlib import Path
import re
import struct

import gpu_sync as gs
from check_graph_allocations import execute
from check_gpu_alias_handoffs import descriptor_context
from transient_intervals import read_trace
from transient_render_evidence import dx_buffer, dx_descriptor

TEST = "TestGraphVolumeViews"
ALL = (1 << 32) - 1
NONCE = 913207
CUBE = (8, 8, 8, 4, 1, 1, 2)
ODD = (9, 5, 11, 4, 1, 2, 2)
DEEP = (3, 2, 35, 6, 3, 2, ALL)
CASES = (
    ("invalid-first", CUBE, 53), ("cube", CUBE, 59),
    ("invalid-count", ODD, 71), ("odd", ODD, 73),
    ("invalid-mip", DEEP, 79), ("deep", DEEP, 83),
    ("invalid-srv", CUBE, 89), ("cube-retry", CUBE, 97),
    ("external", ODD, 101),
)


def records(log):
    rows = []
    for line in log.splitlines():
        # Diagnostics may leave a color reset at the start of the next caller record.
        line = re.sub(r"^(?:\x1b\[[0-9;]*m)+", "", line)
        if line.startswith("[volume] "):
            fields = dict(re.findall(r"(\w+)=([^\s]+)", line))
            rows.append({k: int(v) if v.isdecimal() else v for k, v in fields.items()})
    return rows


def extent(shape, level):
    return tuple(max(1, d >> level) for d in shape[:3])


def payload(shape, seed):
    _, _, _, _, mip, first, count = shape
    data = bytearray()
    for level in (0, mip, mip):
        width, height, depth = extent(shape, level)
        for z in range(depth):
            for y in range(height):
                for x in range(width):
                    patch = first <= z < min(first + count, depth)
                    value = seed + x + 257 * y + 65537 * z
                    if level:
                        value += 9001 if patch else 3001
                    data.extend(struct.pack("<I", value))
    return bytes(data)


def operations(shape):
    _, _, depth, levels, mip, first, count = shape
    small = extent(shape, mip)[2]
    patch = min(small - first, count)
    # Logical caller range, native view range, and useful dispatch extent.
    return (
        ("uav", (0, 1, 0, ALL), (0, 0, depth), extent(shape, 0)),
        ("uav", (mip, 1, 0, 0), (mip, 0, small), extent(shape, mip)),
        ("uav", (mip, 1, first, count), (mip, first, patch), (*extent(shape, mip)[:2], patch)),
        ("srv", (0, ALL, 0, ALL), (0, levels), extent(shape, 0)),
        ("srv", (0, ALL, 0, ALL), (0, levels), extent(shape, mip)),
        ("srv", (mip, 1, 0, 0), (mip, 1), extent(shape, mip)),
    )


def native(t, g, case, r, shape, output_bytes):
    rows = [x for x in t.events if x["g"] == g]
    end = gs.one(gs.select(rows, "end"), "graph exit")
    gs.require(all(end[k] == r[k] for k in ("status", "error", "direct", "compute")), "native submission receipt")
    cmds = gs.select(rows, "dispatch")
    lists = gs.select(rows, "list")
    signals = gs.select(rows, "signal", timeline=1, ok=1)
    if r["status"] == 2:
        gs.require(not (lists or cmds or signals or gs.select(rows, "slot")), "invalid input passed graph validation")
        begin = gs.one(gs.select(rows, "begin"), "invalid graph entry")
        before_return = [e for e in rows if begin["serial"] < e["serial"] < end["serial"]]
        gs.require(not any(e["tag"] in {"acquire", "volume_srv", "volume_uav", "table_image_copy"}
                           for e in before_return), "rejected view reached native resource preparation")
        return
    gs.require(len({x["submit"] for x in lists}) == r["submissions"] and len(cmds) == 6,
               "native dispatch/submission inventory")
    covered = set()
    for bit, name in ((1,"direct"), (2,"compute"), (4,"copy")):
        points = [s for s in signals if s["q"] == bit]
        gs.require(max((s["value"] for s in points), default=0) == r[name], "queue completion point")
        if points:
            s = max(points, key=lambda a: a["value"])
            gs.require(s["gen"] == r["generation"], "stale queue generation")
            covered.update(next(keys for value, keys, _ in t.signals[s["fence"], s["gen"]] if value == r[name]))
    gs.require({(g,l["cmd"]) for l in lists} <= covered, "graph commands outside completion proof")
    by_pass = sorted(cmds, key=lambda c: c["pass"])
    gs.require(len({c["pass"] for c in cmds}) == 6 and all(t.before(a,b) for a,b in zip(by_pass,by_pass[1:])),
               "actual pass order")
    identities = set()
    for dispatch, (kind, logical, expected, dims) in zip(by_pass, operations(shape)):
        context, table = descriptor_context(t, dispatch)
        t.command(dispatch)
        gs.require(tuple(dispatch[k] for k in ("x", "y", "z")) ==
                   tuple((n + b - 1) // b for n,b in zip(dims,(4,4,2))), "native dispatch dimensions")
        image = gs.one(gs.select(context, "bind", kind=2), "dispatch image operand")
        write = int(kind == "uav")
        gs.require((image["obj"], image["internal"], image["write"], image["aspect"]) ==
                   (case["image"], 1-case["external"], write, 0) and
                   tuple(image[k] for k in ("mip","mips","layer","layers")) == logical, "logical image subrange")
        copied = gs.one(gs.select(rows, "table_image_copy", table=table), "shader-visible image descriptor")
        gs.require(copied["slot"] == 1 and copied["uav"] == write and copied["serial"] < dispatch["serial"],
                   "actual bound descriptor slot/type")
        candidates = [e for e in t.events if e["tag"] in ("volume_srv","volume_uav") and
                      e["view"] == copied["source"] and e["serial"] < copied["serial"]]
        gs.require(candidates, "native descriptor missing")
        view = candidates[-1]
        fields = ("mip","first","slices") if write else ("mip","mips")
        gs.require(view["tag"] == "volume_" + kind and (view["res"],view["format"],view["depth"]) ==
                   (image["res"],41,shape[2]) and tuple(view[k] for k in fields) == expected,
                   "native volume view object/format/mip/W interval")
        identities.add(view["res"])
        targets = gs.select(context, "bind", kind=1)
        if write:
            gs.require(not targets, "unexpected volume producer buffer")
        else:
            target = gs.one(targets, "volume readback shader output")
            stride = dx_buffer(t, rows, target, case["output"], output_bytes, False)
            gs.require(target["write"] and stride == 4, "external result view type")
            missing = set()
            dx_descriptor(t, rows, table, target, stride, 2, missing)
            gs.require(not missing, "native result descriptor copy missing")
    gs.require(len(identities) == 1, "native volume identity changed")


def verify(root, probes, backend="d3d12"):
    folder = root / "capture"
    gs.regression.check_report(folder / "report.json", [TEST])
    cfg = gs.read(folder / "config.json")
    build = gs.read(root / "build.json")
    binaries = ("GPUBackendTester.exe", "D3D12RenderBackend.dll", "VulkanRenderBackend.dll")
    gs.require(set(build["binaries"]) == set(binaries) and all(
        re.fullmatch(r"[0-9a-f]{64}", build["binaries"][key]) and
        cfg["sha256"].get(key) == build["binaries"][key] for key in binaries),
        "ordinary/probe build identity missing or different")
    gs.require(("CA_SHADER_LIFETIME_PROBES:BOOL=" + ("ON" if probes else "OFF")) in build["config"] and
               "CMAKE_BUILD_TYPE:STRING=RelWithDebInfo" in build["config"], "wrong build configuration")
    args = cfg["args"]
    gs.require(args and Path(args[0]).name == binaries[0] and args[1:] ==
               ["--backend", backend, "--test", TEST, "--headless", "1", "--report", "report.json"],
               "unexpected volume tester invocation")
    expected_env = dict(CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1", CASCADED_GPU_MEMORY_STATS="1",
                        CASCADED_GPU_MEMORY_BACKEND=backend, CASCADED_GPU_MEMORY_RUN=folder.name,
                        CASCADED_GS_TRACE=str(int(probes)), CASCADED_GS_SEGMENTS=str(NONCE) if probes else "",
                        CASCADED_TRANSIENT_INTERVALS=str(int(probes)))
    gs.require(cfg["env"] == expected_env, "wrong volume capture parameters")
    log = (folder / "test_output" / (TEST + ".log")).read_text(encoding="utf8", errors="replace")
    rows = records(log)
    cases = [r for r in rows if "case" in r]
    results = [r for r in rows if "result" in r]
    reads = {r["read"]:r for r in rows if "read" in r}
    gs.require([r["case"] for r in cases] == [r["result"] for r in results] == [p[0] for p in CASES],
               "volume inventory")
    gs.require([r.get("immediate") for r in rows if "immediate" in r] == ["invalid-first"] and
               re.search(r"\[volume\] immediate=invalid-first reason=.+invalid volume view range",log),
               "missing external immediate range rejection")
    events = read_trace(folder, NONCE) if probes else []
    gs.require(bool(events) == probes and (folder/"sync.end").exists() == probes, "volume trace mode")
    timeline = gs.Timeline(events, backend) if probes else None
    starts = gs.select(events, "begin")
    if probes:
        gs.require(len(starts) == len(CASES), "extra or missing GPU graphs")
    expected_files = set()
    previous_direct = 0
    for i, ((name, shape, seed), case, r) in enumerate(zip(CASES,cases,results)):
        gs.require(tuple(case[k] for k in ("width","height","depth","mips","mip","first","count")) == shape and
                   (case["seed"],case["external"]) == (seed,int(name == "external")) and case["image"] and case["output"],
                   f"{name}: input differs")
        data = b""
        if name.startswith("invalid-"):
            gs.require((r["status"],r["error"]) == (2,8) and
                       not any(r[k] for k in ("submissions","mask","signaled","direct","compute","copy","present")),
                       f"{name}: validation refusal")
            section = log.split("[volume] case=" + name + " ",1)[1].split("[volume] result=" + name + " ",1)[0]
            reason = "view base out of range" if name == "invalid-mip" else "invalid volume view range"
            gs.require("Shader binding: " in section and reason in section, f"{name}: rejection reason")
        else:
            gs.require((r["status"],r["error"],r["mask"],r["signaled"]) == (3,0,1,1) and r["submissions"] > 0 and
                       r["direct"] > previous_direct and r["generation"] and not (r["compute"] or r["copy"] or r["present"]),
                       f"{name}: successful completion point")
            previous_direct = r["direct"]
            data = payload(shape, seed)
            p = folder / (name + ".u32")
            gs.require(p.read_bytes() == data and reads[name]["ready"] and reads[name]["words"]*4 == len(data),
                       f"{name}: GPU bytes or readback completion")
            expected_files.add(p.name)
        if probes and backend == "d3d12":
            native(timeline, starts[i]["g"], case, r, shape, len(data))
    gs.require(expected_files == {p.name for p in folder.glob("*.u32")} and len(reads) == len(expected_files),
               "raw readback inventory")
    print(f"verified [{backend}] {len(cases)} graph calls, {len(expected_files)} full readbacks, one immediate external rejection")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", required=True, type=Path)
    parser.add_argument("--backend", choices=("d3d12", "vulkan"), default="d3d12")
    parser.add_argument("--probes", action="store_true")
    parser.add_argument("--offline", action="store_true")
    args = parser.parse_args()
    if not args.offline:
        gs.manifest(args.results)
        execute(args.results/"capture", TEST, args.backend, CASCADED_GS_TRACE=str(int(args.probes)),
                CASCADED_GS_SEGMENTS=str(NONCE) if args.probes else "", CASCADED_TRANSIENT_INTERVALS=str(int(args.probes)))
    verify(args.results, args.probes, args.backend)
