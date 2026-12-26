"""Capture and replay the GM-09 matrix. All evidence paths are relative inside the archive."""
import argparse
import json
import secrets
import time
from pathlib import Path

import gpu_sync as gs
import buffer_workloads as w
from gpu_sync import require


def save(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, separators=(",", ":")), encoding="utf8")


def fingerprints(root):
    return {p.relative_to(root).as_posix(): gs.sha(p) for p in sorted(root.rglob("*"))
            if p.is_file() and p != root/"seal.json"}


def working_set(t):
    # v1 peakBound describes caller ownership only. Between explicit drains
    # retain every reservation, including already dropped objects in flight.
    live, sizes = {}, {}
    held = high = pending = bound = readback = 0
    for index,(op,i,n,stride,usage) in enumerate(t["steps"]):
        if op == "new":
            size = n * stride
            require(i not in sizes and n>0 and 0<stride<=2048 and stride%4==0 and size<=1<<20,
                    f"invalid layout at {index}")
            sizes[i] = size
            live[i] = ((size+65535)//65536)*65536
            held += max(65536,size)
            high = max(high,held)
            pending += live[i]
            bound = max(bound,pending)
        elif op == "verify":
            require(i in live, f"readback after drop {index}")
            readback += sizes[i]
        elif op == "drop":
            require(i in live, f"duplicate drop {index}")
            del live[i]
            held -= max(65536,sizes[i])
        elif op == "idle":
            pending = sum(live.values())
    require(not live and high == t["peakBound"] and len(sizes)<=w.BUDGET["maxRequests"] and
            readback<=4*w.BUDGET["maxWords"] and bound<=w.BUDGET["maxBytes"], "reservation/readback budget")
    return bound


def plan(matrix, ordinary):
    require(matrix["version"] == 1 and matrix["budget"] == w.BUDGET, "input format / budget")
    expected = []
    for name, t in matrix["traces"].items():
        require(Path(name).name == name and name.isascii() and name.replace("-", "").isalnum(), "trace name")
        require(t["version"] == 1 and t["peakBound"] <= w.BUDGET["maxBytes"] and
                len(t["steps"]) <= w.BUDGET["maxEvents"], "trace header")
        working_set(t)
        routes = ["exclusive", "current"] + w.ROUTES[t["kind"][0]]
        expected.extend([[name, "detail", 0, r] for r in routes + (["uniform"] if not t["pressure"] else [])])
        if t["pressure"] and not t["controlled"]:
            for k in range(len(routes)):
                expected.extend([[name, "time", k+1, r] for r in routes[k:]+routes[:k]])
    require(matrix["jobs"] == expected, "matrix coverage or rotation")
    return [j for j in expected if j[1:] == ["time", 1, "current"]] if ordinary else expected


def capture(root, matrix, ordinary):
    jobs = plan(matrix, ordinary)
    gs.manifest(root)
    build = gs.read(root/"build.json")
    require("CA_SHADER_LIFETIME_PROBES:BOOL=" + ("OFF" if ordinary else "ON") in build["config"], "wrong build")
    files = [*gs.ROOT.glob("Tools/buffer_*.py"), Path(__file__).resolve(), gs.ROOT/"Test/RenderProbes/GpuSyncTrace.h",
             *gs.ROOT.glob("D3D12RenderBackend/private/ResourceManagment/*Buffer*"),
             gs.ROOT/"D3D12RenderBackend/private/GPUGraph/GPUGraphExecutor.cpp",
             gs.ROOT/"D3D12RenderBackend/private/RenderBackend_D3D12.cpp",
             *(gs.ROOT/"Test/GPUBackendTester"/n for n in ("Main.cpp", "BufferReplay.inc",
               "DeferredGraphsTest.inc", "PooledBuffersTest.inc"))]
    gs.write(root/"source.json", {p.relative_to(gs.ROOT).as_posix(): gs.sha(p) for p in files if p.is_file()})
    save(root/"matrix.json", matrix)
    gs.write(root/"plan.json", dict(ordinary=ordinary, jobs=jobs))
    for name, t in matrix["traces"].items():
        (root/(name+".txt")).write_bytes(w.stream(t).encode())
    for index, (name, mode, cycle, route) in enumerate(jobs):
        folder = root/f"r{index:03}"
        print(folder.name, name, mode, cycle, route, flush=True)
        key = str(secrets.randbits(62)+1)
        detail = ordinary or mode == "detail"
        env = dict(CASCADED_POOL_CASE="replay", CASCADED_REPLAY_INPUT=str((root/(name+".txt")).resolve()),
                   CASCADED_D3D12_BUFFER_POOL=str(int(route != "exclusive")), CASCADED_REPLAY_DETAIL=str(int(detail)),
                   CASCADED_GPU_MEMORY_RUN=key, CASCADED_GPU_MEMORY_BACKEND="d3d12")
        if detail:
            env["CASCADED_GPU_MEMORY_REPORT"] = "memory.json"
        if not ordinary:
            env["CASCADED_BUFFER_RECEIPTS"] = key
            if detail:
                env["CASCADED_GS_SEGMENTS"] = key
        grouping = 0
        if route not in ("exclusive", "current"):
            start = time.perf_counter_ns()
            data = w.constraints(matrix["traces"][name], route)
            grouping = time.perf_counter_ns() - start
            path = folder.with_suffix(".groups")
            path.write_bytes(data.encode())
            env["CASCADED_BUFFER_GROUPS"] = str(path.resolve())
        start = time.perf_counter_ns()
        try:
            log, _ = gs.run(folder, "d3d12", "TestDeferredGraphQueues", trace=False, extra=env,
                            timeout=w.BUDGET["timeout"])
            require("[replay] complete " + w.digest(matrix["traces"][name]) in log, "wrong entry")
            require(sum(p.stat().st_size for p in folder.rglob("*") if p.is_file()) <= w.BUDGET["outputBytes"],
                    "process output budget")
        finally:
            gs.write(folder.with_suffix(".clock"), dict(start=start, end=time.perf_counter_ns(), classify=grouping))
    for name, fingerprint in build["binaries"].items():
        require(gs.sha(gs.EXE.with_name(name)) == fingerprint, "binary changed during capture")
    save(root/"seal.json", fingerprints(root))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    group = p.add_mutually_exclusive_group(required=True)
    group.add_argument("--generate", type=Path)
    group.add_argument("--input", type=Path)
    group.add_argument("--offline", type=Path)
    p.add_argument("--seed", type=int, default=84371)
    p.add_argument("--results", type=Path)
    p.add_argument("--ordinary", action="store_true")
    p.add_argument("--summary", type=Path)
    p.add_argument("--negative", action="store_true")
    args = p.parse_args()
    if args.generate:
        require(not args.generate.exists(), "existing input")
        save(args.generate, w.suite(args.seed))
        return
    if args.input:
        require(args.results and not args.results.exists(), "new result path required")
        capture(args.results, gs.read(args.input), args.ordinary)
        return
    from buffer_audit_check import replay
    root = args.offline
    require(gs.read(root/"seal.json") == fingerprints(root), "archive integrity")
    matrix, inventory = gs.read(root/"matrix.json"), gs.read(root/"plan.json")
    require(plan(matrix, inventory["ordinary"]) == inventory["jobs"], "inventory")
    result = replay(root, matrix, inventory, args.negative)
    if args.summary:
        save(args.summary, result)


if __name__ == "__main__":
    main()
