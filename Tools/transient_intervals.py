"""Collect and independently recheck GM-10F detailed virtual/physical allocation and queue evidence."""
import argparse
from collections import Counter
from contextlib import contextmanager
from dataclasses import asdict
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import time

import check_gpu_alias_handoffs as handoff
import check_graph_blocks as textures
import check_graph_buffers as buffers
import check_graph_cache_retirement as retirement
import check_graph_constants as constants
import check_vulkan_staging as staging
import gpu_sync as gs
from buffer_audit_check import segments
from gpu_sync import one, require, select
from transient_interval_replay import intervals
import transient_scaling_plan as scaling
from transient_mirror_evidence import mirror


def plan():
    jobs = []

    def add(api, path, test, options):
        # The run number binds segmented traces to a specific frozen invocation.
        options["CASCADED_GS_SEGMENTS"] = str(430001 + len(jobs))
        jobs.append(dict(api=api, path=path, test=test, options=options, timeoutSeconds=180))

    for api in gs.APIS:
        for tag, cfg in [("coexist", (2048, 2048, 9, 1, 0, 0)), ("variant", (317, 193, 3, 1, 1, 0)),
                         ("retry", (2048, 2048, 9, 1, 0, 1))]:
            add(api, f"blocks/{api}-{tag}", textures.TEST,
                dict(CASCADED_BLOCK_CASE=",".join(map(str, cfg)), CASCADED_TRANSIENT_INTERVALS="1"))
        for layout in ("independent", "directed", "natural"):
            add(api, f"sync/{api}-join-{layout}", "TestSyncAlias",
                dict(CASCADED_GS_LAYOUT=layout, CASCADED_GS_SHAPE="join"))
        for mode in ("natural", "gate", "pressure"):
            add(api, f"cache/{api}-{mode}", retirement.TEST, retirement.options(mode, False, True))
    for name in ("mixed", "queues", "stagger", "odd"):
        for ex in (False, True):
            suffix = "exclusive" if ex else "packed"
            add("d3d12", f"buffers/{name}-{suffix}", buffers.TEST,
                dict(CA_GRAPH_BUFFER_CASE=name, CA_GRAPH_BUFFER_EXCLUSIVE=str(int(ex)),
                     CA_GRAPH_BUFFER_FAULT="", CA_CONSTANT_EXCLUSIVE="0", CA_CONSTANT_FAULT=""))
    for name in ("dense", "full"):
        for ex in (False, True):
            suffix = "exclusive" if ex else "packed"
            add("d3d12", f"constants/{name}-{suffix}", "TestGraphConstants",
                dict(CA_CONSTANT_CASE=name, CA_CONSTANT_EXCLUSIVE=str(int(ex)), CA_CONSTANT_FAULT="",
                     CA_GRAPH_BUFFER_EXCLUSIVE="0", CA_GRAPH_BUFFER_FAULT=""))
    for name in ("edge", "spill", "shrink", "mixed"):
        add("vulkan", f"staging/{name}", staging.TEST, dict(CA_VSTAGE_CASE=name))
    cases = {c.name: c for c in scaling.cases()}
    for api in gs.APIS:
        for name in ("image-odd", "stagger-image-odd", "sampled-odd", "sampled-stagger-odd",
                     "buffer-schedule", "lifetime-schedule", "frequency-schedule", "frequency-hot-schedule",
                     "mixed", "mixed-grouped", "queue", "queue-independent"):
            entry = dict(api=api, id=name, detail=True, case=asdict(cases[name]))
            opts = scaling.environment(entry)
            opts["CASCADED_TRANSIENT_INTERVALS"] = "1"
            add(api, f"mirror/{api}-{name}", "TestTransientScaling", opts)
    return jobs


def operand_plan():
    """Only same-fixture mirrors whose original diagnostic format lacks native fields."""
    return [j for j in plan() if j["test"] == "TestTransientScaling"
            and j["options"]["F_AUDIT_KIND"] not in ("queue", "queue-independent")]


def make_env(folder, job):
    env = dict(CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1", CASCADED_GPU_MEMORY_STATS="1",
               CASCADED_GPU_MEMORY_BACKEND=job["api"], CASCADED_GPU_MEMORY_RUN=folder.name)
    return env | job["options"]


def fingerprint(value):
    return hashlib.sha256(json.dumps(value, separators=(",", ":"), sort_keys=True).encode("utf8")).hexdigest()


def lifetime_registration(home):
    """Retain the independent lifetime test additions; hash every byte outside them."""
    patterns = {
        "Test/GPUBackendTester/Main.cpp": (
            rb'(?m)^#include "TransientLifetimesTest.inc"\r?\n',
            rb'(?ms)^    if \(testName == "TestTransientLifetimes"\)\r?\n    \{\r?\n.*?^    \}\r?\n'),
        "Test/GPUBackendTester/TestSuites.inc": (rb'(?m)^CASE\(TestTransientLifetimes, false, false, false\)\r?\n',),
    }
    result = {}
    for path, selectors in patterns.items():
        raw = (home/path).read_bytes()
        rest, additions = raw, []
        for pattern in selectors:
            pieces = list(re.finditer(pattern, rest))
            require(len(pieces) <= 1, f"ambiguous standalone lifetime test registration in {path}")
            if pieces:
                piece = pieces[0]
                additions.append(piece[0].decode("utf8"))
                rest = rest[:piece.start()] + rest[piece.end():]
        result[path] = dict(sourceSha256=hashlib.sha256(raw).hexdigest(), sharedSha256=hashlib.sha256(rest).hexdigest(),
                            standaloneAdditions=additions)
    return result


def file_inventory(root):
    return {p.relative_to(root).as_posix(): gs.sha(p)
            for p in sorted(root.rglob("*")) if p.is_file() and p != root/"summary.json" and p != root/"seal.json"}


@contextmanager
def child_environment(env):
    inherited = {k: os.environ[k] for k in os.environ if k.startswith(("CA_", "F_AUDIT_"))}
    try:
        for k in inherited:
            del os.environ[k]
        with gs.memory.child_config(env):
            yield
    finally:
        os.environ.update(inherited)


def collect(root, exe, *, operand_only=False):
    gs.manifest(root, exe)
    build = gs.read(root/"build.json")
    require("CA_SHADER_LIFETIME_PROBES:BOOL=ON" in build["config"], "probe build required")
    cache = (exe.parents[1]/"CMakeCache.txt").read_text(encoding="utf8").splitlines()
    home = Path(next(s.split("=", 1)[1] for s in cache if s.startswith("CMAKE_HOME_DIRECTORY:")))
    source_paths = [
        "Test/RenderProbes/TransientIntervalTrace.h", "Test/RenderProbes/GpuSyncTrace.h", "Test/GPUBackendTester/Main.cpp",
        "Test/GPUBackendTester/TestSuites.inc", "Test/GPUBackendTester/GraphAllocationTest.inc",
        "Test/GPUBackendTester/GraphBlocksTest.inc", "Test/GPUBackendTester/SyncAlias.inc",
        "Test/GPUBackendTester/GraphCacheRetirementTest.inc", "Test/GPUBackendTester/GraphBuffersTest.inc",
        "Test/GPUBackendTester/GraphConstantsTest.inc", "Test/GPUBackendTester/VulkanStagingTest.inc",
        "Test/GPUBackendTester/TransientScalingTest.inc", "Test/GPUBackendTester/TransientScalingStages.h",
        "Test/Fixtures/GraphKernels/TestTransientScalingBuffer.slang", "Test/Fixtures/GraphKernels/TestTransientScalingImage.slang",
        "D3D12RenderBackend/private/RenderBackend_D3D12.cpp", "D3D12RenderBackend/private/GPUGraph/GPUGraphExecutor.cpp",
        "D3D12RenderBackend/private/ResourceManagment/MemoryManager.cpp", "VulkanRenderBackendNew/private/RenderBackend_Vulkan.cpp",
        "VulkanRenderBackendNew/private/ResourceManagement/VulkanResourceAliasing.cpp",
        "VulkanRenderBackendNew/private/GPUGraph/VulkanGraphLocalResourceManager.cpp",
        "VulkanRenderBackendNew/private/GPUGraph/VulkanGraphExecutor.cpp",
        "VulkanRenderBackendNew/private/GPUGraph/VulkanResourceBindingInstance.cpp",
        "D3D12RenderBackend/private/ResourceManagment/GPUResourceStates.cpp",
        "D3D12RenderBackend/private/ResourceManagment/D3DBufferObject.cpp",
        "D3D12RenderBackend/private/GPUGraph/GPUResourceBindingInstance.cpp"]
    gs.write(root/"sources.json", dict(source=str(home), revision=subprocess.check_output(
        ["git", "rev-parse", "HEAD"], cwd=home, text=True).strip(),
        sources={p: gs.sha(home/p) for p in source_paths}, executable=str(exe),
        registration=lifetime_registration(home),
        toolSources={p.name: gs.sha(p) for p in [Path(__file__), Path(__file__).with_name("transient_interval_replay.py"),
            Path(__file__).with_name("transient_mirror_evidence.py"), Path(__file__).with_name("transient_render_evidence.py"),
            Path(scaling.__file__)]}))
    jobs = operand_plan() if operand_only else plan()
    gs.write(root/"plan.json", jobs)
    for group in {Path(j["path"]).parent for j in jobs}:
        (root/group).mkdir()
        gs.write(root/group/"build.json", build)
    attempts = []
    for job in jobs:
        folder = root/job["path"]
        args = [str(exe), "--backend", job["api"], "--test", job["test"], "--headless", "1", "--report", "report.json"]
        env = make_env(folder, job)
        cfg = dict(args=args, env=env, sha256=build["binaries"])
        result = dict(path=job["path"], startedNs=time.time_ns(), exit=None)
        attempts.append(result)
        gs.write(root/"attempts.json", attempts)
        print(job["path"], flush=True)
        try:
            with child_environment(env):
                gs.regression.execute(args, folder, job["timeoutSeconds"], gs.LIMIT, quiet=True)
            result["exit"] = 0
        except Exception as exc:
            result["error"] = str(exc)
            match = re.search(r"process exit (-?\d+)", str(exc))
            if match:
                result["exit"] = int(match[1])
        finally:
            result["finishedNs"] = time.time_ns()
            if folder.exists():
                gs.write(folder/"config.json", cfg)
            gs.write(root/"attempts.json", attempts)
    gs.write(root/"seal.json", file_inventory(root))


def read_trace(folder, run):
    first = (folder/"sync.0001.trace").open(encoding="ascii")
    with first:
        header = re.fullmatch(r"segment v=2 run=(\d+) pool=(\d+) gen=(\d+) part=1 first=1", first.readline().strip())
    require(header and int(header[1]) == run, f"{folder.name} trace header/run")
    return segments(folder, run, int(header[2]), int(header[3]))


def waits_and_barriers(t, graph):
    rows = []
    for w in select(t.events, "wait", g=graph, ok=1):
        if id(w) not in t.covers:
            continue
        # Binary semaphores can be reused. Consume the exact queue event history
        # in submission order, instead of matching by CPU record arrival.
        rows.append(dict(queue=w["q"], fence=w["fence"], generation=w["gen"], value=w["value"],
                         submit=w.get("submit"), stage=w.get("stage"), coveredCommands=sorted(t.covers[id(w)])))
    return dict(gpuWaits=rows, barriers=dict(Counter(str(r["kind"]) for r in select(t.events, "barrier", g=graph))),
                queueRoutes=t.queues, gpuWaitDurationNs=None)


def verify_alias(data, events, api, opts):
    layout = opts["CASCADED_GS_LAYOUT"]
    shape = opts["CASCADED_GS_SHAPE"]
    proof = handoff.verify(data, events, api, shape, layout)
    timeline = gs.Timeline(events, api)
    regions, _, _ = handoff.observed(timeline, data, shape, layout)
    physical = handoff.history(regions)
    cmds = sorted((r["pass"], timeline.command(r)["q"], r["x"], r["y"], r["z"])
                  for r in select(events, "dispatch", g=2))
    return dict(output=proof["readbacks"], work=cmds, shaderOverlap=physical,
                handoffPaths=proof["paths"], sync=waits_and_barriers(timeline, 2), controls=proof["controls"])


def verify_blocks(log, folder, job, events):
    cfg = list(map(int, job["options"]["CASCADED_BLOCK_CASE"].split(",")))
    text = log + "\n" + (folder/"stdout.log").read_text(encoding="utf8", errors="replace")
    original = textures.validate(text, job["api"], tuple(cfg), True)
    replay = intervals(events)
    native = textures.events(text, "[block] ")
    writes = select(native, "bind")
    bound = select(events, "iv_bind")
    # The other stream is recorded at successful native resource creation.
    def signature(e):
        return e["epoch"], e["block"], e["res"], e["heap"], e["start"], e["size"]

    expected = Counter((r["epoch"], r["block"], r["obj"], r["memory"], r["base"]+r["offset"], r["size"])
                       for r in writes)
    require(Counter(signature(e) for e in bound) == expected, "native binding inventory vs interval replay")
    grows = select(native, "grow")
    opens = select(events, "iv_open")
    require(Counter((r["group"], r["block"], r["capacity"]) for r in opens) ==
            Counter((r["group"], r["block"], r["capacity"]) for r in grows), "allocator growth inventory")
    # Compare successful growth under a pending request with the allocator's
    # pre-growth free-space probe. Vulkan also seeds an empty group before requests.
    for r in replay["requests"]:
        if r["outcome"] != "new-block":
            continue
        candidates = [e for e in opens if (e["epoch"], e["block"]) == (r["epoch"], r["block"])]
        opened = one(candidates, "block growth for allocation")
        index = opens.index(opened)
        g = grows[index]
        require((g["group"], g["block"], g["capacity"], g["need"]) ==
                (r["group"], r["block"], opened["capacity"], r["size"]) and
                sum(s["free"] for s in r["before"]) == g["free"] and
                max((s["largestAligned"] for s in r["before"]), default=0) == g["largest"],
                f"request {r['event']} pre-growth free intervals")
    mutated = next(iter(bound))
    bad = [dict(r, start=r["start"]+1) if r is mutated else r for r in events]
    try:
        intervals(bad)
    except ValueError as exc:
        require(f"event {mutated['serial']} " in str(exc), "binding damage not localized")
    else:
        raise ValueError("accepted changed native binding")
    return dict(native=original, intervals=replay, controls=["changed native binding address"])


def verify_case(root, job, build, *, historical_fields=False):
    folder = root/job["path"]
    api, opts, test = job["api"], job["options"], job["test"]
    cfg = gs.read(folder/"config.json")
    require(cfg["sha256"] == build["binaries"] and cfg["env"] == make_env(folder, job) and
            cfg["args"][1:] == ["--backend", api, "--test", test, "--headless", "1", "--report", "report.json"],
            "command/build/inputs differ")
    gs.regression.check_report(folder/"report.json", [test])
    data = (folder/"test_output"/(test+".log")).read_text(encoding="utf8", errors="replace")
    for path in (folder/"stderr.log", folder/"validation.log", folder/"stdout.log"):
        diagnostics = path.read_text(encoding="utf8", errors="replace")
        require(not re.search(r"D3D12 (?:ERROR|CORRUPTION)|DEVICE_(?:REMOVED|LOST|HUNG)|Validation Error|VUID-|"
                              r"AccessViolationException", diagnostics, re.I), f"driver diagnostic {path.name}")
    require(not re.search(r"D3D12 (?:ERROR|CORRUPTION)|DEVICE_(?:REMOVED|LOST|HUNG)|Validation Error|VUID-|"
                          r"AccessViolationException", data, re.I), f"test diagnostic {test}")
    events = read_trace(folder, int(opts["CASCADED_GS_SEGMENTS"]))
    adapter = one(select(events, "adapter"), "native adapter")
    if test == textures.TEST:
        result = verify_blocks(data, folder, job, events)
    elif test == "TestSyncAlias":
        result = verify_alias(data, events, api, opts)
    elif test == "TestTransientScaling":
        result = mirror(data, events, api, opts, adapter, folder, historical_fields=historical_fields)
    elif test == retirement.TEST:
        mode = opts["CA_CACHE_MODE"]
        result = retirement.verify_case(folder, build, api, mode, False, True, True)
        log, samples, _ = retirement.inputs(folder, build, api, mode, False, True, True)
        _, steps, _ = retirement.check_output(log, mode, False, True)
        graphs = retirement.linked_graphs(events, api, steps, result["slots"], mode)
        result["retirements"] = [dict(graph=g["g"], slot=g["frame"], cycle=g["cycle"],
            submitEvent=g["end"]["serial"], retirementEvent=g["ret"]["serial"] if g["ret"] else None,
            direct=s["direct"], compute=s["compute"]) for g, s in zip(graphs, steps)]
        if mode == "gate":
            # Snapshot the protected slot during the second/third graph, prior to gate release.
            slot = result["slots"][0]["slot"]
            result["protectedWhilePending"] = []
            for i in (1, 2):
                c = retirement.slot_map(samples[1 + 3*i])[slot]
                result["protectedWhilePending"].append(dict(step=i, slot=slot, sequence=c["current"]["sequence"],
                    temporaryBytes=c["temporaryBytes"], graphBytes=c["current"]["aliasBytes"],
                    direct=steps[0]["direct"], compute=steps[0]["compute"]))
    elif test == buffers.TEST:
        result = buffers.run(folder.parent, opts["CA_GRAPH_BUFFER_CASE"], True, True,
                             bool(int(opts["CA_GRAPH_BUFFER_EXCLUSIVE"])))
    elif test == "TestGraphConstants":
        result = constants.run(folder.parent, opts["CA_CONSTANT_CASE"], True, True, False,
                               bool(int(opts["CA_CONSTANT_EXCLUSIVE"])))
    else:
        name = opts["CA_VSTAGE_CASE"]
        records = textures.events(data, "[vtest] ")
        result = staging.verify_test(records, name, False)
        layouts = list(staging.model(result["steps"], name, result["uniformBytes"], True))
        result["trace"] = staging.verify_trace(events, result, layouts, name, True)
    return dict(adapter=adapter, evidence=result)


def compared_work(rows):
    return [(r["rep"], r["index"], r["draws"], r["uploads"], r["uploadBytes"], sorted(r["dispatches"]))
            for r in rows]


def mirror_pairs(results, api):
    pairs = {}
    for left, right, same_output in (
            ("image-odd", "stagger-image-odd", True), ("sampled-odd", "sampled-stagger-odd", True),
            ("buffer-schedule", "lifetime-schedule", True), ("frequency-schedule", "frequency-hot-schedule", False),
            ("mixed", "mixed-grouped", True), ("queue", "queue-independent", False)):
        a = results.get(f"mirror/{api}-{left}")
        b = results.get(f"mirror/{api}-{right}")
        if a is None or b is None:
            continue
        require(compared_work(a["work"]) == compared_work(b["work"]), f"{api} {left}/{right}: unequal native work")
        if same_output:
            require(a["outputs"] == b["outputs"], f"{api} {left}/{right}: readbacks differ")
        metrics = {}
        for name, case in ((left, a), (right, b)):
            blocks = [r for r in case["intervals"]["blocks"] if not r["verification"]]
            requests = [r for r in case["intervals"]["requests"] if not r["verification"]]
            by_graph = {}
            for blk in blocks:
                require(blk["committedBytes"] is not None or blk["placementRequests"] == 0,
                        f"{api} {name}: unobserved committed block")
                value = by_graph.setdefault(blk["graph"], dict(committedBytes=0, virtualBytes=0, blocks=0))
                value["committedBytes"] += blk["committedBytes"] or 0
                value["virtualBytes"] += blk["virtualBytes"]
                value["blocks"] += 1
            metrics[name] = dict(graphBlocks=by_graph, availability=dict(Counter(r["availability"] for r in requests)),
                maxInteriorHoleBytes=max((s["holes"] for r in requests for s in r["before"]), default=0))
            if "dependencies" in case:
                obs = case["dependencies"]
                metrics[name]["mainQueueWaits"] = sum(len(r["waits"]) for r in obs)
                metrics[name]["crossGraphLogicalEdges"] = sum(r["producerGraph"] != r["graph"] for r in obs)
                metrics[name]["waitsOrderingRead"] = sum(w["ordersThisProducer"] for r in obs for w in r["waits"])
                metrics[name]["unresolvedOrders"] = sum(r["path"] == "unobserved-order" for r in obs)
        pairs[f"{api}-{left}-vs-{right}"] = metrics
    return pairs


def verify(root, *, operand_only=False, historical_fields=False):
    jobs = operand_plan() if operand_only else plan()
    require(gs.read(root/"plan.json") == jobs, "frozen detailed plan changed")
    attempts = gs.read(root/"attempts.json")
    paths = [r["path"] for r in attempts]
    expected = [j["path"] for j in jobs]
    if paths != expected:
        i = next((i for i, (a,b) in enumerate(zip(paths, expected)) if a != b), min(len(paths), len(expected)))
        raise ValueError(f"process {i}: expected {expected[i:i+1]}, observed {paths[i:i+1]}")
    original, observed = gs.read(root/"seal.json"), file_inventory(root)
    for p in sorted(set(original) | set(observed)):
        require(original.get(p) == observed.get(p), f"missing or changed evidence {p}")
    build = gs.read(root/"build.json")
    require("CA_SHADER_LIFETIME_PROBES:BOOL=ON" in build["config"], "probe build configuration")
    results, errors, adapters = {}, {}, {}
    for job, att in zip(jobs, attempts):
        path, api = job["path"], job["api"]
        try:
            require(att["exit"] == 0 and "error" not in att and att["finishedNs"] >= att["startedNs"], "process failure")
            result = verify_case(root, job, build, historical_fields=historical_fields)
            ad = result["adapter"]
            identity = ({k: ad[k] for k in ("high", "low")} if api == "d3d12" else
                        {k: ad[k] for k in ("vendor", "chip", "luid")})
            require(adapters.setdefault(api, identity) == identity, "adapter changed")
            results[path] = result["evidence"]
        except Exception as exc:
            errors[path] = str(exc)
    if len(adapters) == len(gs.APIS):
        dx = adapters["d3d12"]
        if ((dx["high"] << 32) | dx["low"]) != adapters["vulkan"]["luid"] or not adapters["vulkan"]["luid"]:
            errors["comparison/adapter"] = "backend adapter LUID mismatch"
    pairs = {}
    for api in gs.APIS:
        try:
            pairs.update(mirror_pairs(results, api))
        except ValueError as exc:
            errors[f"comparison/{api}-mirrors"] = str(exc)
        baseline = results.get(f"sync/{api}-join-independent")
        for mode in ("natural", "directed"):
            row = results.get(f"sync/{api}-join-{mode}")
            if row and baseline:
                if row["output"] != baseline["output"] or row["work"] != baseline["work"]:
                    errors[f"comparison/{api}-join-{mode}"] = "layout control changed work or output"
                    continue
                pairs[f"{api}-{mode}"] = dict(shaderOverlap=row["shaderOverlap"],
                    handoffPaths=row["handoffPaths"], waitCountDifference=
                    len(row["sync"]["gpuWaits"])-len(baseline["sync"]["gpuWaits"]), gpuWaitDurationNs=None)
    return dict(planned=len(jobs), attempted=len(attempts), errors=errors, adapters=adapters, cases=results, paired=pairs)


def supplemented(root, extra):
    original = verify(root, historical_fields=True)
    supplement = verify(extra, operand_only=True)
    require(not original["errors"] and not supplement["errors"], f"verification errors: {original['errors']}, {supplement['errors']}")
    require(original["adapters"] == supplement["adapters"], "supplement adapter mismatch")
    old_src, new_src = (gs.read(location/"sources.json") for location in (root, extra))
    for path, digest in old_src["sources"].items():
        if path.startswith("Test/"):
            full = new_src["sources"][path]
            if full != digest:
                require(path in ("Test/GPUBackendTester/Main.cpp", "Test/GPUBackendTester/TestSuites.inc"),
                        f"shared public fixture/shader changed: {path}")
                projection = new_src["registration"].get(path)
                require(projection and projection["sourceSha256"] == full and projection["sharedSha256"] == digest and
                        projection["standaloneAdditions"], f"public fixture/shader or shared registration changed: {path}")
    missing = {p for p, case in original["cases"].items() if any(g["missingNative"] for g in case.get("nativeOperands", []))}
    require(missing == set(supplement["cases"]), "supplement coverage differs from native evidence gaps")
    for p, checked in supplement["cases"].items():
        case = original["cases"][p]
        require(compared_work(case["work"]) == compared_work(checked["work"]) and case["outputs"] == checked["outputs"],
                f"{p}: supplement workload/output differ")
        case["supplementalNativeOperands"] = checked["nativeOperands"]
    original["operandSupplement"] = dict(processes=supplement["attempted"],
        sealSha256=gs.sha(extra/"seal.json"), baseSealSha256=gs.sha(root/"seal.json"),
        registration={p: dict(original=old_src["sources"][p], **entry) for p, entry in new_src["registration"].items()})
    return original


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("action", choices=("plan", "collect", "verify"))
    p.add_argument("--results", type=Path)
    p.add_argument("--exe", type=Path, default=gs.EXE)
    p.add_argument("--report", type=Path, help="use an external report path when rechecking a sealed run")
    p.add_argument("--operands-only", action="store_true", help="collect/check the supplemental native operand cases")
    p.add_argument("--supplement", type=Path, help="revalidate both seals and join operand evidence from this separate capture")
    args = p.parse_args()
    if args.action == "plan":
        jobs = operand_plan() if args.operands_only else plan()
        print(json.dumps(dict(planDigest=fingerprint(jobs), jobs=jobs), ensure_ascii=False, indent=2))
        return
    require(args.results is not None, "--results required")
    root = args.results.resolve()
    require(not args.supplement or (args.action == "verify" and args.report and not args.operands_only),
            "use --supplement with verify and an external --report")
    if args.supplement:
        require(not args.report.resolve().is_relative_to(root) and
                not args.report.resolve().is_relative_to(args.supplement.resolve()), "combined report must be outside both captures")
    if args.action == "collect":
        collect(root, args.exe.resolve(), operand_only=args.operands_only)
    summary = supplemented(root, args.supplement.resolve()) if args.supplement else verify(root, operand_only=args.operands_only)
    saved = args.report.resolve() if args.report else root/"summary.json"
    require(saved == root/"summary.json" or not saved.is_relative_to(root), "alternate report must be outside raw evidence")
    if saved.exists():
        require(gs.read(saved) == json.loads(json.dumps(summary)), "offline recomputation changed")
    else:
        gs.write(saved, summary)
    for case, error in summary["errors"].items():
        print(f"{case}: {error}")
    require(not summary["errors"], "one or more detailed audits failed")
    print(f"{summary['attempted']} verified detailed processes at {root}")


if __name__ == "__main__":
    main()
