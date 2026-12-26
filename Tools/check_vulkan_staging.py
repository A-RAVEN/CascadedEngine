"""Verify Vulkan graph staging from the original workload, slot inventory and submitted copy regions."""
import argparse
from collections import Counter
from pathlib import Path
import re
import secrets
import struct

import gpu_sync as gs
from buffer_audit_check import segments
from check_graph_allocations import execute
from check_graph_blocks import events
from gpu_sync import require, one, select

KIB, MIB = 1 << 10, 1 << 20
FIRST, MAX_PAGE, BUDGET = 64*KIB, MIB, 2*MIB
TEST = "TestVulkanStaging"
CASES = ("trajectory", "shrink", "copy80", "copy256", "copy1028", "copyMix", "edge", "spill",
         "below", "exact", "above", "mixed", "zero")


def workload(name, uniform_bytes=4):
    if name == "trajectory":
        return [[20*MIB]*4 if i in (4, 5, 12, 13) else [80] for i in range(14)]
    if name == "shrink":
        return [[512*KIB] if i < 4 or i >= 12 else [80] for i in range(14)]
    if name == "copyMix":
        return [[80, 256, 1028, 124]*250]
    if name.startswith("copy"):
        return [[int(name[4:])]*1000]
    return [dict(edge=[FIRST-4, 4, 4], spill=[MIB]*4+[1024]*40,
                 below=[64*MIB-4], exact=[64*MIB], above=[64*MIB+4],
                 mixed=[80, 42, 280, uniform_bytes], zero=[])[name]]


def fnv(data):
    value = 14695981039346656037
    for b in data:
        value = ((value ^ b)*1099511628211) & ((1 << 64)-1)
    return value


def source_hash(step, sizes, name):
    if name == "mixed":
        return fnv(struct.pack("<20I", *(1000+29*i for i in range(20)))
                   + bytes((3+11*i) % 256 for i in range(42)) + bytes((5+37*i) % 256 for i in range(280))
                   + struct.pack("<I", 73))
    # The fixture compares every readback byte, including the largest images and buffers.
    # Independently reconstruct small payloads. Large paired bursts also compare the complete input hash.
    if sum(sizes) > 2*MIB:
        return None
    data = bytearray()
    for i, size in enumerate(sizes):
        pattern = (0x9e3779b9*(i+1) + 0x85ebca6b*(step+1)) & 0xffffffff
        for _ in range(size):
            pattern = (1664525*pattern + 1013904223) & 0xffffffff
            data.append(pattern >> 24)
    return fnv(data)


def capture(root, name, probes, offline):
    folder = root/name
    options = dict(CA_VSTAGE_CASE=name)
    if not offline:
        if probes:
            options["CASCADED_GS_SEGMENTS"] = str(1 + secrets.randbelow(1 << 60))
        execute(folder, TEST, "vulkan", **options)
    return read_capture(folder, name, probes, root)


def read_capture(folder, name, probes, root=None):
    config = gs.read(folder/"config.json")
    gs.regression.check_report(folder/"report.json", [TEST])
    env = dict(CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1", CASCADED_GPU_MEMORY_STATS="1",
               CASCADED_GPU_MEMORY_BACKEND="vulkan", CASCADED_GPU_MEMORY_RUN=folder.name, CA_VSTAGE_CASE=name)
    records = None
    if probes:
        run = int(config["env"]["CASCADED_GS_SEGMENTS"])
        require(0 < run <= 1 << 60, "trace run")
        env["CASCADED_GS_SEGMENTS"] = str(run)
        header = (folder/"sync.0001.trace").read_text(encoding="ascii").splitlines()[0]
        pool, gen = map(int, re.search(r"pool=(\d+) gen=(\d+)", header).groups())
        records = segments(folder, run, pool, gen)
    else:
        require(not list(folder.glob("sync.*")), "unexpected instrumentation")
    require(config["args"][1:] == ["--backend", "vulkan", "--test", TEST, "--headless", "1",
                                   "--report", "report.json"] and config["env"] == env, "capture identity")
    if root:
        require(config["sha256"] == gs.read(root/"build.json")["binaries"], "capture binaries")
    log = folder/f"test_output/{TEST}.log"
    for p in [log, folder/"stdout.log", folder/"stderr.log", folder/"validation.log"]:
        require(not re.search(r"VUID-|Validation Error|DEVICE_LOST|AccessViolationException", p.read_text(
            encoding="utf8", errors="replace"), re.I), f"diagnostic in {p}")
    return events(log.read_text(encoding="utf8", errors="replace"), "[vtest] "), records


def inventory(data, step, stage):
    counts = one(select(data, "inventory", step=step, inventory=stage), f"inventory {stage}")
    slots = select(data, "slot", step=step, stage=stage)
    require(counts["slots"] == len(slots) == len({s["slot"] for s in slots}) and slots and
            counts["created"]-counts["released"] == counts["allocations"] and
            counts["allocated"] >= counts["requested"] >= 0, "inventory conservation")
    return counts, slots


def verify_test(data, name, legacy, *, pre_retirement=False):
    meta = one(select(data, "case"), "workload identity")
    require(meta["case"] == name and meta["luid"] and meta["vendor"], "adapter")
    cold, slots = inventory(data, 0, "cold")
    early = not legacy and not pre_retirement
    require(all(("storageRetired" in s) == early for s in select(data, "slot")), "wrong storage retirement format")
    require(not any(cold[k] for k in ("created", "released", "allocated", "requested", "allocations")) and
            not any(s["pages"] or s["temporaryBytes"] for s in slots), "expected cold slots")
    # Input contains one uint. The SPIR-V parameter block's physical extent
    # comes from its reflected binding and includes any layout padding.
    uniform_bytes = 4
    constant_layout = select(data, "constants")
    if name == "mixed":
        meta_block = one(constant_layout, "reflected constant range")
        require(meta_block["constants"] == 1 and meta_block["logical"] == 4 and
                meta_block["binding"] == meta_block["root"] >= 4, "reflected Vulkan parameter extent")
        uniform_bytes = align(meta_block["binding"], 4)
    else:
        require(not constant_layout, "unexpected constant range")
    loads = workload(name, uniform_bytes)
    ids = list(range(len(loads)))
    require([e["begin"] for e in select(data, "begin")] == ids == [e["end"] for e in select(data, "end")]
            and len(select(data, "inventory")) == 1+2*len(loads), "iteration count")
    observed = []
    prior = {}
    for i, sizes in enumerate(loads):
        start = one(select(data, "begin", begin=i), "iteration begin")
        end = one(select(data, "end", end=i), "iteration end")
        verified = {"zero": 64, "mixed": 482}.get(name, sum(sizes))
        expected_hash = source_hash(i, sizes, name)
        require(start["payload"] == sum(workload(name)[i]) and start["writes"] == len(sizes) and start["hash"] and
                (expected_hash is None or start["hash"] == expected_hash) and
                end["verified"] == verified and end["submits"] and end["signaled"] == end["mask"] and
                end["mask"] and end["submitNs"] >= 0 and end["waitNs"] >= 0, "workload or readback")
        inv, contexts = inventory(data, i, "submitted")
        finished, after = inventory(data, i, "completed")
        require(all(finished[k] == inv[k] for k in ("allocations", "allocated", "created", "released")) and
                len(contexts) == len(after) == len(slots), "early release")
        ctx = one([s for s in contexts if s["sequence"] and s["sequence"] > prior.get(s["slot"], 0)], "new cycle")
        prior[ctx["slot"]] = ctx["sequence"]
        require(ctx["requests"] == len(sizes) and ctx["payload"] == sum(sizes) and
                ctx["pagesUsed"] == ctx["reusedPages"]+ctx["createdPages"] <= ctx["pages"] and
                ctx["occupied"] <= ctx["capacity"] and ctx["temporaryBytes"] == ctx["cycleTemporaryBytes"] and
                ctx["occupied"] + ctx["temporaryRequested"] >= sum(sizes), "cycle accounting")
        for s in contexts:
            after_s = one([other for other in after if other["slot"] == s["slot"]], "completed slot")
            require(all(s[k] == after_s[k] for k in s if k not in ("stage", "state")) and
                    (s != ctx or after_s["state"] == "completed"), "changed completed allocation")
            if early:
                # Each previous graph has had its own complete points waited. Either its
                # readback or the next submit has run the real executor retirement path.
                retired = s != ctx and bool(s["sequence"])
                require(s["storageRetired"] == int(retired) and
                        s["temporaryBytes"] == (0 if retired else s["cycleTemporaryBytes"]),
                        "off-slot live temporary inventory")
        if legacy:
            require(ctx["pages"] == (2 if len(sizes) == 4 else 1) and ctx["capacity"] == ctx["pages"]*64*MIB
                    and ctx["occupied"] == sum(sizes) and not ctx["temporaryRequests"], "old fixed pages")
        else:
            require(ctx["capacity"] <= BUDGET, "resident slot budget")
        observed.append(dict(slot=ctx, inventory=inv, begin=start, end=end))
    return dict(device=[meta[k] for k in ("vendor", "device", "luid")], steps=observed, uniformBytes=uniform_bytes if name == "mixed" else 0)


def align(end, multiple):
    return end + (-end) % multiple


def model(steps, name, uniform_bytes, early):
    """Replay only logical inputs and which slot received them. No backend offsets or page counts are inputs."""
    slots = {}
    creates = releases = 0
    for i, (sizes, observed) in enumerate(zip(workload(name, uniform_bytes), steps)):
        if early:
            for cache in slots.values():
                releases += sum(p["tmp"] for p in cache)
                cache[:] = [p for p in cache if not p["tmp"]]
        slot_id = observed["slot"]["slot"]
        pages = slots.setdefault(slot_id, [])
        old_count = len(pages)
        used = sum(p["end"] for p in pages if not p["tmp"])
        for p in pages:
            low = not p["end"] or p["cap"] > FIRST and used <= p["cap"] // 4
            p.update(cold=p["cold"]+1 if low else 0, end=0, touched=False)
        pages[:] = [p for p in pages if not p["tmp"] and p["cold"] < 2]
        releases += old_count-len(pages)
        new_regular = used_regular = temporary_count = temporary_payload = 0
        layout = []
        for size, multiple in zip(sizes, [1, 2, 8, 1] if name == "mixed" else [1]*len(sizes)):
            regular = [p for p in pages if not p["tmp"]]
            capacity = sum(p["cap"] for p in regular)
            def fits(p):
                return align(p["end"], multiple)+size <= p["cap"]
            selected = min((p for p in regular if fits(p)), key=lambda p: p["cap"], default=None)
            created = False
            if selected is None:
                tmp = size > MAX_PAGE or size > BUDGET-capacity
                if tmp:
                    selected = min((p for p in pages if p["tmp"] and fits(p)),
                                   key=lambda p: p["cap"]-p["end"], default=None)
                if selected is None:
                    next_cap = min(MAX_PAGE, max([FIRST]+[2*p["cap"] for p in regular]))
                    cap = max(MAX_PAGE, size) if tmp else min(BUDGET-capacity, max(size, next_cap))
                    selected = dict(cap=cap, tmp=tmp, end=0, cold=0, touched=False)
                    pages.append(selected)
                    creates += 1
                    created = True
            if selected["tmp"]:
                temporary_count += 1
                temporary_payload += size
            else:
                new_regular += created
                used_regular += not selected["touched"]
            offset = align(selected["end"], multiple)
            selected.update(end=offset+size, touched=True)
            index = next(j for j, p in enumerate(pages) if p is selected)
            layout.append((index, selected["cap"], int(selected["tmp"]), int(created), offset, multiple, size))
        regular = [p for p in pages if not p["tmp"]]
        ctx = observed["slot"]
        expected = dict(capacity=sum(p["cap"] for p in regular), pages=len(regular),
                        occupied=sum(p["end"] for p in regular), pagesUsed=used_regular, createdPages=new_regular,
                        reusedPages=used_regular-new_regular, temporaryRequests=temporary_count,
                        temporaryRequested=temporary_payload)
        require(all(ctx[k] == v for k, v in expected.items()), f"page model step {i}: expected {expected}")
        temp = [p for p in pages if p["tmp"]]
        require(ctx["temporaryBytes"] >= sum(p["cap"] for p in temp) and
                bool(ctx["temporaryBytes"]) == bool(temp), "temporary allocation bytes")
        inv = observed["inventory"]
        require((inv["created"], inv["released"], inv["allocations"], inv["requested"]) ==
                (creates, releases, creates-releases, sum(p["cap"] for s in slots.values() for p in s)),
                "page inventory versus inputs")
        yield layout


def check_shrink(steps):
    by_slot = {}
    for i, row in enumerate(steps):
        by_slot.setdefault(row["slot"]["slot"], []).append((i, row["slot"]))
    require(len(by_slot) >= 2, "shrink did not exercise both slots")
    for history in by_slot.values():
        initial = [s for i, s in history if i < 4]
        tiny = [s for i, s in history if 4 <= i < 12]
        regrown = [s for i, s in history if i >= 12]
        require(initial and tiny and regrown and initial[0]["createdPages"] == 1 and
                initial[-1]["capacity"] >= 512*KIB and
                any(s["capacity"] == FIRST and s["createdPages"] == 1 for s in tiny) and
                tiny[-1]["capacity"] == FIRST and regrown[0]["capacity"] >= 512*KIB and
                regrown[0]["createdPages"] == 1, "missing per-slot shrink or regrowth")


def compare(new, old):
    require(new["device"] == old["device"], "baseline adapter")
    for current, reference in zip(new["steps"], old["steps"]):
        require(current["begin"] == reference["begin"] and current["slot"]["slot"] == reference["slot"]["slot"] and
                all(current["end"][k] == reference["end"][k] for k in ("end", "mask", "submits", "signaled", "verified")),
                "different baseline workload")
        require(current["inventory"]["allocated"] < reference["inventory"]["allocated"], "retained allocation saving")


def retirement_proofs(rows, steps):
    """Bind each safe storage return to the timeline values and the physical frame of its issuing graph."""
    graphs = select(rows, "begin")
    returns = select(rows, "vretirestorage")
    require(len(returns) == len(graphs), "storage return count")
    proofs = {}
    cycles = Counter()
    for begin, step in zip(graphs, steps, strict=True):
        g = begin["g"]
        slot = step["slot"]["slot"]
        cycles[slot] += 1
        cycle = cycles[slot]
        storage = one(select(returns, "vretirestorage", slot=slot, cycle=cycle), "storage return identity")
        signaled = select(rows, "signal", g=g, ok=1, kind=1)
        point = {q: max((r["value"] for r in signaled if r["q"] == q), default=0) for q in (1, 2)}
        frame = one(select(rows, "slot", g=g), "submitted frame")
        retired = one(select(rows, "retire", slot=frame["slot"], device=begin["device"], gen=begin["gen"],
                             direct=point[1], compute=point[2]), "frame retirement proof")
        end = one(select(rows, "end", g=g), "issuing graph outcome")
        require(any(point.values()) and all(r["gen"] == begin["gen"] for r in signaled)
                and storage["context"] and storage["frame"] == frame["context"]
                and storage["owner"] == begin["device"] and storage["gen"] == begin["gen"]
                and storage["sequence"] == step["slot"]["sequence"]
                and (storage["direct"], storage["compute"]) == (point[1], point[2])
                and end["serial"] < storage["serial"] < retired["serial"], "storage completion identity")
        proofs[slot, cycle] = (end["serial"], storage)
    return proofs


def return_temporary(live, row, proofs):
    page = live.pop(row["res"], None)
    require(page and page["temporary"] and
            all(row[k] == page[k] for k in ("slot", "cycle", "alloc", "bytes", "heap", "context", "temporary")),
            "retired temporary allocation")
    end, storage = proofs[page["slot"], page["cycle"]]
    require(end < row["serial"] < storage["serial"] and row["context"] == storage["context"],
            "temporary return outside completed cycle")


def verify_trace(rows, observed, layouts, name, early):
    timeline = gs.Timeline(rows, "vulkan")
    adapter = one(select(rows, "adapter"), "device capabilities")
    require([adapter["vendor"], adapter["chip"]] == observed["device"][:2], "trace adapter")
    graphs = [e["g"] for e in select(rows, "begin")]
    require(len(graphs) == len(layouts), "graph count")
    live, cycles = {}, Counter()
    proofs = retirement_proofs(rows, observed["steps"]) if early else {}
    records = []
    for g, step, layout in zip(graphs, observed["steps"], layouts):
        graph = [r for r in rows if r["g"] == g]
        slot = step["slot"]["slot"]
        cycles[slot] += 1
        cycle = cycles[slot]
        outcome = one(select(graph, "end"), "graph outcome")
        require(outcome["status"] == 3 and outcome["error"] == 0 and outcome["submits"] == step["end"]["submits"] ==
                len({e["submit"] for e in select(graph, "list")}),
                "trace outcome")
        selected = {}
        slices = []
        flushes = []
        for r in graph:
            if r["tag"] == "vfree" and r["reason"] != 3:
                if early and r["reason"] == 4:
                    if r["serial"] < outcome["serial"]:
                        return_temporary(live, r, proofs)
                    continue
                p = live.pop(r["res"], None)
                require(p and r["slot"] == slot == p["slot"] and r["reason"] == 1 and
                        r["cycle"] == cycle-1 and all(r[k] == p[k] for k in ("alloc", "bytes", "temporary")),
                        "premature release")
            if r["tag"] == "vpage":
                require(r["slot"] == slot and r["cycle"] == cycle and r["res"] and r["alloc"] and r["mapped"] and
                        r["res"] not in live and all(p["alloc"] != r["alloc"] for p in live.values()) and
                        r["capacity"] <= r["bytes"] and r["graphics"] != 0xffffffff and
                        r["concurrent"] == bool(r["graphics"] != r["compute"] and r["compute"] != 0xffffffff),
                        "invalid mapped allocation")
                live[r["res"]] = r
            if r["tag"] == "vslice":
                require(len(slices) < len(layout), "extra slice")
                idx, cap, tmp, created, off, multiple, size = layout[len(slices)]
                p = live.get(r["res"])
                require(p and r["slot"] == p["slot"] == slot and r["cycle"] == cycle and
                        r["size"] == size and r["offset"] == off and r["alignment"] == multiple and
                        r["ptr"] == p["mapped"] + off and r["offset"] + size <= cap == p["capacity"] and
                        r["created"] == created and r["temporary"] == p["temporary"] == tmp and
                        selected.setdefault(idx, r["res"]) == r["res"] and len(set(selected.values())) == len(selected),
                        "mapped slice range")
                slices.append(r)
            if r["tag"] == "vflush":
                n = len(flushes)
                require(n < len(slices) and r["ok"] and r["coherent"] == live[slices[n]["res"]]["coherent"] and
                        all(r[k] == slices[n][k] for k in ("slot", "cycle", "res", "offset", "size")),
                        "write visibility range")
                flushes.append(r)
        require(len(slices) == len(flushes) == len(layout), "reservation coverage")
        inv = step["inventory"]
        require(sum(p["bytes"] for p in live.values()) == inv["allocated"] and len(live) == inv["allocations"] and
                sum(p["bytes"] for p in live.values() if p["temporary"] and p["slot"] == slot) ==
                step["slot"]["temporaryBytes"], "live physical allocation")
        issued = [r for r in graph if r["tag"] in ("copy", "copyimage", "constant_copy")]
        require(len(issued) == len(slices), "recorded work count")
        # Reservation order is fixed. GPU command order may differ between lists.
        by_source = {(r["src"], r["srcoffset"]): r for r in issued}
        require(len(by_source) == len(issued), "overwriting source range")
        target_offset = 0
        destinations = []
        for j, s in enumerate(slices):
            op = by_source.get((s["res"], s["offset"]))
            require(op and op["size"] == s["size"] and op["dst"] and op["serial"] > flushes[j]["serial"] and
                    timeline.command(op)["q"] == 1 and timeline.command(op)["family"] == live[s["res"]]["graphics"],
                    "actual copy source")
            tag = ["copy", "copyimage", "copyimage", "constant_copy"][j] if name == "mixed" else "copy"
            require(op["tag"] == tag, "copy kind")
            if tag == "copy":
                require(op["dstoffset"] == target_offset, "contiguous target regions")
                target_offset += op["size"]
            if tag == "copyimage":
                shape = (7, 3, 2) if j == 1 else (5, 7, 7)
                require((op["width"], op["height"], op["format"]) == shape, "image copy geometry")
            destinations.append(op["dst"])
        require(len(set(destinations)) == (len(issued) if name == "mixed" else int(bool(issued))), "copy targets")
        records.append(dict(physicalBytes=inv["allocated"], slices=len(slices), flushes=len(flushes),
                            copied=sum(r["size"] for r in issued), families=[list(f) for f in sorted({(p["graphics"],
                            p["compute"], p["concurrent"]) for p in live.values()})], coherent=sorted({p["coherent"] for p in live.values()})))
        if early:
            # Submitted/point-completed snapshots precede immediate readback, which may itself
            # retire a completed executor while the original graph's trace identity still applies.
            for r in select(graph, "vfree", reason=4):
                if r["serial"] > outcome["serial"]:
                    return_temporary(live, r, proofs)
    for r in select(rows, "vfree", reason=3):
        p = live.pop(r["res"], None)
        require(p and all(r[k] == p[k] for k in ("slot", "alloc", "bytes", "temporary")), "exit release")
    require(not live, "unreleased staging")
    return records


def suite(root, probes, offline, baseline, pre_retirement=False):
    if not offline:
        gs.manifest(root)
    build = gs.read(root/"build.json")
    require("CA_SHADER_LIFETIME_PROBES:BOOL="+("ON" if probes else "OFF") in build["config"], "build configuration")
    reference = None
    if baseline:
        old, _ = read_capture(baseline, "trajectory", False)
        reference = verify_test(old, "trajectory", True)
    summary = dict(baseline=reference, workloads={})
    devices = set()
    for name in CASES:
        print(name, flush=True)
        data, rows = capture(root, name, probes, offline)
        result = verify_test(data, name, False, pre_retirement=pre_retirement)
        if name == "mixed":
            reflected = one(select(data, "constants"), "reflected block")
            gs.reject(lambda: verify_test([dict(r, root=r["root"]+4, binding=r["binding"]+4)
                                           if r is reflected else r for r in data], name, False,
                                          pre_retirement=pre_retirement), "cycle accounting")
        early = not pre_retirement
        shapes = list(model(result["steps"], name, result["uniformBytes"], early))
        if name == "shrink":
            check_shrink(result["steps"])
        devices.add(tuple(result["device"]))
        if rows is not None:
            result["trace"] = verify_trace(rows, result, shapes, name, early)
            if name == "spill":
                first_temp = next(r for r in rows if r["tag"] == "vpage" and r["temporary"])
                gs.reject(lambda: verify_trace([r for r in rows if r is not first_temp], result, shapes, name, early),
                          "mapped slice range")
                if early:
                    retirement = one(select(rows, "vretirestorage"), "storage retirement")
                    gs.reject(lambda: verify_trace([dict(r, gen=r["gen"]+1) if r is retirement else r for r in rows],
                                                   result, shapes, name, True), "storage completion identity")
                    returned = select(rows, "vfree", reason=4)[0]
                    gs.reject(lambda: verify_trace([dict(r, context=0) if r is returned else r for r in rows],
                                                   result, shapes, name, True), "retired temporary allocation")
            if name == "mixed":
                copy = next(r for r in rows if r["tag"] == "copyimage")
                gs.reject(lambda: verify_trace([dict(r, srcoffset=copy["srcoffset"]+4) if r is copy else r
                                                for r in rows], result, shapes, name, early), "actual copy source")
        if name == "trajectory" and reference:
            compare(result, reference)
        summary["workloads"][name] = result
        print("  ", [s["inventory"]["allocated"] for s in result["steps"]], flush=True)
    require(len(devices) == 1, "device changed")
    if offline:
        require(gs.read(root/"summary.json") == summary, "summary integrity")
    else:
        gs.write(root/"summary.json", summary)
    print("verified", len(CASES), "isolated Vulkan workloads")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--probes", action="store_true")
    parser.add_argument("--offline", action="store_true")
    parser.add_argument("--baseline", type=Path)
    parser.add_argument("--pre-retirement", action="store_true", help="read archived GM-04 evidence only")
    args = parser.parse_args()
    if args.pre_retirement and not args.offline:
        parser.error("--pre-retirement requires --offline")
    suite(args.results.resolve(), args.probes, args.offline, args.baseline.resolve() if args.baseline else None, args.pre_retirement)
