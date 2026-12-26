"""Capture and independently reconcile completed graph storage and per-domain cache trimming."""
import argparse
from collections import Counter, defaultdict
from functools import lru_cache
from pathlib import Path
import re
import secrets

import check_gpu_memory as gm
import gpu_sync as gs
from buffer_audit_check import segments
from check_graph_allocations import execute
from check_graph_blocks import events
from gpu_sync import one, reject, require, select


TEST = "TestGraphCacheRetirement"
MIB = 1 << 20
TRAJECTORY = ((1, 70, 100), (2, 85, 100), (0, 91, 100), (0, 85, 100), (0, 80, 100),
              (1, 85, 100), (2, 98, 100), (0, 123, 100), (0, 86, 100), (0, 70, 100),
              (2, 85, 100), (1, 0, 0), (0, 152, 100), (0, 0, 0), (0, 80, 100))
GATED = ((1, 0, 0), (2, 0, 0), (0, 0, 0), (0, 0, 0))


def options(case, flip, detail):
    env = dict(CA_CACHE_MODE=case, CA_CACHE_VARIANT=str(int(flip)), CASCADED_GPU_MEMORY_STATS=str(int(detail)))
    if detail:
        env["CASCADED_GPU_MEMORY_REPORT"] = "memory.json"
    return env


def cases(apis, modes):
    for api in apis:
        for case in modes:
            for flip in (False, True):
                for detail in (False, True):
                    key = f"{api}-{case}-{int(flip)}-{'detail' if detail else 'plain'}"
                    yield key, api, case, flip, detail


def collect(root, probes, entries):
    gs.manifest(root)
    check_build(root, probes)
    failures = {}
    for key, api, case, flip, detail in entries:
        print("capturing", key, flush=True)
        env = options(case, flip, detail)
        if probes:
            env["CASCADED_GS_SEGMENTS"] = str(secrets.randbelow(1 << 60) + 1)
        try:
            execute(root / key, TEST, api, **env)
        except Exception as error:
            failures[key] = str(error)
            print(f"{key}: {error}", flush=True)
    gs.write(root / "capture.json", dict(runs=[row[0] for row in entries], failures=failures))
    require(not failures, f"failed processes: {failures}")


def check_build(root, probes):
    manifest = gs.read(root / "build.json")
    require("CA_SHADER_LIFETIME_PROBES:BOOL=" + ("ON" if probes else "OFF") in manifest["config"], "build mode")
    require(set(manifest["binaries"]) == {"GPUBackendTester.exe", "D3D12RenderBackend.dll", "VulkanRenderBackend.dll"}
            and all(re.fullmatch("[0-9a-f]{64}", h) for h in manifest["binaries"].values()), "binary hashes")
    return manifest


def inputs(folder, manifest, api, case, flip, detail, probes):
    c = gs.read(folder / "config.json")
    env = dict(CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1", CASCADED_GPU_MEMORY_RUN=folder.name,
               CASCADED_GPU_MEMORY_BACKEND=api, **options(case, flip, detail))
    trace = None
    if probes:
        run = int(c["env"]["CASCADED_GS_SEGMENTS"])
        env["CASCADED_GS_SEGMENTS"] = str(run)
        require(0 < run <= 1 << 60, "trace nonce")
        header = (folder / "sync.0001.trace").read_text(encoding="ascii").splitlines()[0]
        pool, gen = map(int, re.search(r"pool=(\d+) gen=(\d+)", header).groups())
        trace = segments(folder, run, pool, gen)
    else:
        require(not list(folder.glob("sync.*")), "unexpected trace")
    require(c["env"] == env and c["sha256"] == manifest["binaries"] and c["args"][1:] ==
            ["--backend", api, "--test", TEST, "--headless", "1", "--report", "report.json"], "capture identity")
    gs.regression.check_report(folder / "report.json", [TEST])
    for p in (folder / "stderr.log", folder / "stdout.log", folder / "validation.log", folder / f"test_output/{TEST}.log"):
        require(not re.search(r"Validation Error|VUID-|AccessViolationException|DEVICE_REMOVED|D3D12 (ERROR|CORRUPTION)",
                              p.read_text(encoding="utf8", errors="replace"), re.I), f"driver diagnostic in {p}")
    require((folder / "memory.json").exists() == detail, "statistics capture mode")
    log = (folder / f"test_output/{TEST}.log").read_text(encoding="utf8", errors="replace")
    return events(log, "[cache] "), gs.read(folder / "memory.json") if detail else [], trace


@lru_cache(maxsize=64)
def expected_digest(i, words):
    h = 14695981039346656037
    for j in range(words):
        value = (j * 65537 + (i + 7) * 313 + 17) & 0xffffffff
        h = ((h ^ value) * 1099511628211) & 0xffffffffffffffff
    return h


def check_output(records, case, flip, detail):
    gated = case == "gate"
    plan = GATED if gated else TRAJECTORY
    meta = one(select(records, "device"), "adapter")
    require(meta["vendor"] and meta["luid"] and meta["device"] and
            [meta[k] for k in ("pressure", "gate", "flip", "detail")] == [case == "pressure", gated, flip, detail],
            "workload mode")
    steps, reads = select(records, "step"), select(records, "verify")
    require([s["step"] for s in steps] == [v["verify"] for v in reads] == list(range(len(plan)))
            and records.index(steps[-1]) < records.index(reads[0]), "workload and readback ordering")
    require([r["pending"] for r in select(records, "pending")] == ([0, 1, 2] if gated else []), "pending checks")
    for i, (s, v, (kind, usage, budget)) in enumerate(zip(steps, reads, plan)):
        chunk, count = (0, 0) if not kind else ((61440, 17) if (kind == 1) != flip else (32256, 21))
        words = ((chunk * count + 2 * MIB) // 4) if kind else 0
        require([s[k] for k in ("kind", "usage", "budget", "chunk", "count", "words")] ==
                [kind, usage, budget, chunk, count, words], "input workload")
        require(s["owner"] == steps[0]["owner"] != 0 and s["gen"] == steps[0]["gen"] != 0
                and s["submits"] > 0 and s["direct"] > (steps[i-1]["direct"] if i else 0)
                and bool(s["compute"]) == (gated and not i) and s["submitNs"] > 0 and s["waitNs"] >= 0,
                "submission and completion identity")
        if kind:
            require(v["bytes"] == words * 4 and v["digest"] == expected_digest(i, words), "complete buffer contents")
        else:
            require(v["bytes"] == 128 and v["red"] == 255 * (i % 2), "complete clear contents")
    mirrors = select(records, "mirror")
    if gated:
        m = one(mirrors, "post-window Direct mirror")
        require(m["words"] == steps[0]["words"] and m["digest"] == reads[0]["digest"]
                and m["direct"] > steps[-1]["direct"] and records.index(m) > records.index(steps[-1]),
                "post-window mirror result")
    else:
        require(not mirrors, "unexpected mirror")
    return meta, steps, reads


def slot_map(sample):
    return {c["slot"]: c for c in sample["contexts"]}


def logical_inventory(sample):
    slots = sample["contexts"]
    live = [c["current"] for c in slots if not c["storageRetired"]]
    require(all(type(c["storageRetired"]) is bool and c["capacity"] <= 2 * MIB
                and c["temporaryBytes"] == (0 if c["storageRetired"] else c["current"]["temporaryBytes"])
                for c in slots), "resident cap and owned temporary bytes")
    require(sum(c["aliasBytes"] for c in live) == gm.Sum(sample["groups"], "allocated", purpose="graph")
            and sum(c["aliasAllocations"] for c in live) == gm.Sum(sample["groups"], "allocations", purpose="graph")
            and sum(c["capacity"] + c["temporaryBytes"] for c in slots) ==
            gm.Sum(sample["groups"], "allocated", purpose="upload"), "live graph and staging allocations")


def check_snapshots(samples, folder, api, case, steps):
    names = ["baseline"] + [f"{i}.{stage}" for i in range(len(steps)) for stage in ("submitted", "observed", "again")]
    require([s["phase"] for s in samples] == names, "snapshot sequence")
    previous_events = {}
    for j, s in enumerate(samples):
        require((s["version"], s["status"], s["mode"], s["backend"], s["run"], s["unit"]) ==
                (1, "ready", "detailed", api, folder.name, "bytes") and s["graphStagesDuringSample"] == 0
                and s["instance"] == samples[0]["instance"] != 0 and s["generation"] == samples[0]["generation"] != 0
                and (j == 0 or s["sequence"] > samples[j-1]["sequence"]), "snapshot identity")
        gm.validate_domains(s)
        gm.validate_groups(s)
        gm.validate_contexts(s)
        gm.verify_inventory(s)
        previous_events = gm.verify_events(s, previous_events)
        logical_inventory(s)
    prior = samples[0]
    active = []
    result = []
    for i, step in enumerate(steps):
        submitted, observed, again = samples[1+3*i:4+3*i]
        before, after = slot_map(prior), slot_map(submitted)
        require(before.keys() == after.keys(), "lost slot")
        slot = one([n for n in after if before[n]["current"]["sequence"] != after[n]["current"]["sequence"]],
                   "actual slot acquisition")
        current = after[slot]["current"]
        require(after[slot]["previous"] == before[slot]["current"] and
                current["sequence"] > max(c["current"]["sequence"] for c in before.values())
                and not after[slot]["storageRetired"], "slot acquisition history")
        active.append(slot)
        if i == 1:
            require(slot != active[0], "cross-slot retirement observation")
        require(bool(current["aliasAllocations"]) == bool(step["kind"]) == bool(current["temporaryRequests"])
                and (not step["kind"] or current["temporaryBytes"] >= 2 * MIB), "actual graph and oversize work")
        for n, ctx in after.items():
            if n == slot:
                continue
            require(ctx["current"] == before[n]["current"] and ctx["previous"] == before[n]["previous"],
                    "other slot history changed")
            protected = case == "gate" and i in (1, 2) and n == active[0]
            if ctx["current"]["sequence"]:
                require(ctx["storageRetired"] == (not protected), "retirement at maintenance")
                if protected:
                    require(ctx["temporaryBytes"] > 0, "in-flight temporary")
        for sample in (observed, again):
            require(all(submitted[k] == sample[k] for k in ("domains", "groups", "events")), "observation mutated storage")
            now = slot_map(sample)
            require(now.keys() == after.keys() and all(dict(now[n], state=ctx["state"]) == ctx for n, ctx in after.items()),
                    "observation mutated context")
        if case == "gate" and i in (1, 2):
            require(slot != active[0], "in-flight slot reused")
        result.append(dict(slot=slot, sequence=current["sequence"], graphBytes=current["aliasBytes"],
                           retained=sum(c["capacity"] for c in after.values()),
                           pageDomains=sorted({g["domain"] for g in submitted["groups"] if g["purpose"] == "upload"
                                               and g["source"] in ("vma-upload-page", "d3d12ma-slot-upload-page")}),
                           temporary=sum(c["temporaryBytes"] for c in after.values()),
                           created=gm.Sum(submitted["events"], "created", purpose="upload"),
                           released=gm.Sum(submitted["events"], "released", purpose="upload"),
                           liveGraph=gm.Sum(submitted["groups"], "allocated", purpose="graph"),
                           heapBytes=sum(d["capacity"] for d in submitted["domains"])))
        prior = again
    return result


def d3d_held_resources(trace, g):
    """The executor retains external buffer slices and external image handles used by this graph."""
    images, buffers, bound = set(), set(), set()
    commands = select(trace, "list", g=g)
    for b in select(trace, "bind", g=g, internal=0):
        key = b["obj"], b["res"]
        require(all(key) and any(c["cmd"] == b["cmd"] and c["serial"] > b["serial"] for c in commands),
                f"graph {g} external binding did not reach a native command list")
        bound.add(key)
        if b["kind"] == 1:
            creations = [e for e in select(trace, "pool_buffer", obj=b["obj"]) if e["serial"] < b["serial"]]
            require(creations and creations[-1]["res"] == b["res"] and creations[-1]["slice"] != 0,
                    f"graph {g} external buffer slice identity")
            buffers.add(creations[-1]["slice"])
        else:
            require(b["kind"] == 2, f"graph {g} unknown external binding")
            images.add(b["obj"])
    require(bound and bound == {(p["obj"], p["res"]) for p in select(trace, "publish", g=g)},
            f"graph {g} submitted external resources disagree with published resource states")
    return dict(images=sorted(images), buffers=sorted(buffers))


def verify_collected_owners(trace, api):
    """Reconcile every successful deferred submission, including the final readback/mirror cycle."""
    vk = api == "vulkan"
    slots = select(trace, "slot")
    cycles = Counter()
    records = {}
    releases, storages = set(), set()
    frame_managers = {}
    storage_tag = "vretirestorage" if vk else "dretire"
    gates = select(trace, "gate")
    if gates:
        arm, opened, _ = gates
    timeline = select(trace, "signal", ok=1, **({"kind": 1} if vk else {"timeline": 1}))
    for i, sl in enumerate(slots):
        g, slot = sl["g"], sl["slot"]
        wire = f"graph {g}, slot {slot}"
        begin = one(select(trace, "begin", g=g), wire + " admission")
        end = one(select(trace, "end", g=g), wire + " submission")
        require(begin["deferred"] and end["status"] == 3 and not end["error"]
                and begin["serial"] < sl["serial"] < end["serial"], wire + " successful deferred submission")
        frame = sl["context"] if vk else slot
        cycles[frame] += 1
        queues = select(trace, "submit", g=g, ok=1) if vk else select(trace, "list", g=g)
        signals = [s for s in timeline if s["g"] == g]
        require(signals and {s["q"] for s in signals} == {c["q"] for c in queues}
                and all(s["gen"] == begin["gen"] and s["fence"] and s["value"]
                        and sl["serial"] < s["serial"] < end["serial"]
                        and any(c["q"] == s["q"] and c["serial"] < s["serial"]
                                and (not vk or c["submit"] == s["submit"]) for c in queues) for s in signals),
                wire + " submitted queue timelines")
        points, fences = {}, {}
        for q, name in ((1, "direct"), (2, "compute")):
            on_queue = [s for s in signals if s["q"] == q]
            points[name] = max((s["value"] for s in on_queue), default=0)
            if on_queue:
                fences[name] = on_queue[-1]["fence"]
                require(all(s["fence"] == fences[name] for s in on_queue), wire + " queue fence identity")
        owner = one(select(trace, "retire", slot=slot, **points), wire + " unique owner release (retire)")
        released = owner["serial"]
        next_slot = next((s["serial"] for s in slots[i+1:] if s["slot"] == slot), float("inf"))
        require(end["serial"] < released < next_slot, wire + " release outside its slot cycle")
        if gates and arm["serial"] < end["serial"] < opened["serial"]:
            blocked = any(c["family"] == arm["family"] if vk else c["q"] == arm["q"] for c in queues)
            require(not blocked or opened["serial"] < released, wire + " owner released behind closed queue gate")
        storage_fields = {"frame" if vk else "slot": frame, "cycle": cycles[frame]}
        rows = select(trace, storage_tag, **storage_fields)
        terminal = i == len(slots)-1
        storage = one(rows, wire + " unique storage retirement") if rows or vk or not terminal else None
        if storage:
            storages.add(storage["serial"])
            require(all(storage[k] == v for k, v in points.items()), wire + " storage completion identity")
        held, proof = {}, {}
        if vk:
            require(owner["device"] == storage["owner"] == begin["device"] and
                    owner["gen"] == storage["gen"] == begin["gen"] and storage["context"] and
                    end["serial"] < storage["serial"] < released, wire + " completed executor/storage pair")
            manager = storage["context"]
            require(frame_managers.setdefault(frame, manager) == manager and
                    all(other == frame or prior != manager for other, prior in frame_managers.items()) and
                    all(p["context"] == manager and p["slot"] == storage["slot"] and p["cycle"] == cycles[frame]
                        for p in select(trace, "vpage", g=g) if sl["serial"] < p["serial"] < end["serial"]),
                    wire + " staging manager identity for acquired frame")
            proof["completedStorageEvent"] = storage["serial"]
            if terminal:
                # The checked fixture waits before reading back; PrepareImmediateAccess drains
                # completed executors before readback returns. Gate destruction and manager
                # teardown are later observable bounds, not native semaphore counter readings.
                after_readback = select(trace, "gate", action=2) + select(trace, "vfree", reason=3)
                if after_readback:
                    upper = min(r["serial"] for r in after_readback)
                    require(released < upper, wire + " terminal owner survived readback into teardown")
                    proof["afterReadbackEvent"] = upper
            # ReleaseCompleted emits vretirestorage before its caller emits retire. A different
            # slot operation between the two would splice together different calls.
            require(not any(storage["serial"] < e["serial"] < released and e["tag"] in
                            ("vretirestorage", "retire", "begin", "slot", "end", "gate") for e in trace),
                    wire + " interleaved executor/storage retirement")
        else:
            acquired = one(select(trace, "dcycle", g=g, **storage_fields), wire + " acquired owner cycle")
            require(acquired["serial"] < sl["serial"], wire + " acquired owner cycle order")
            held = d3d_held_resources(trace, g)
            require(all(owner[k] == len(objects) for k, objects in held.items()), wire + " retained resource counts")
            for k, value in points.items():
                if not value:
                    require(not owner[k+"Fence"] and (not storage or not storage[k+"Fence"]),
                            wire + " unexpected inactive queue fence")
            for k, fence in fences.items():
                require(owner[k+"Fence"] == fence and (not storage or storage[k+"Fence"] == fence),
                        wire + " owner release fence")
                # WaitGraphPoints logs the returned status. A queue signal alone is not completion.
                polls = [p for p in select(trace, "poll", gen=begin["gen"], status=0)
                         if end["serial"] < p["serial"] < released and p[k] >= points[k]
                         and any(s["q"] == (1 if k == "direct" else 2) and s["gen"] == p["gen"]
                                 and s["fence"] == fence and s["value"] == p[k] and s["serial"] < p["serial"]
                                 for s in timeline)]
                require(polls, wire + " missing completed " + k + " poll before owner release")
                proof[k+"Poll"] = polls[0]["serial"]
            if storage:
                require(storage["ledgerSlot"] == acquired["ledgerSlot"] and storage["sequence"] == acquired["sequence"]
                        and released < storage["serial"], wire + " owner must precede storage retirement")
            else:
                # WaitIdle drains on separate fences, then Collect drops strong references.
                # Release() can subsequently destroy slot storage without a reusable-cycle event.
                drains = [d for d in select(trace, "drain") if end["serial"] < d["serial"] < released
                          and d["direct"] == d["compute"] > 0]
                require(drains, wire + " terminal owner released before completed device drain")
                proof["drainEvent"] = drains[0]["serial"]
                # A dependent readback calls WaitIdle, which collects all idle slots
                # before recording the readback copy. The first such copied buffer is
                # an upper bound independent of when its GPU work actually completed.
                published = {r["obj"] for r in select(trace, "publish")}
                copies = [r for r in select(trace, "readback_execute", closed=1)
                          if r["serial"] > drains[0]["serial"] and r["obj"] in published]
                if copies:
                    upper = min(r["serial"] for r in copies)
                    require(released < upper, wire + " terminal owner survived WaitIdle into readback")
                    proof["readbackEvent"] = upper
        if not terminal:
            # Admission maintenance is between begin and slot. In the gated case the
            # blocking wait returns after gate-open and before the following admission.
            admission = one(select(trace, "begin", g=storage["g"]), wire + " release admission")
            selected = one(select(trace, "slot", g=admission["g"]), wire + " release admission slot")
            require(admission["g"] != g and admission["serial"] < min(released, storage["serial"])
                    and max(released, storage["serial"]) < selected["serial"],
                    wire + " owner outside completed maintenance interval")
            proof["admissionEvent"] = admission["serial"]
        releases.add(released)
        records[g] = dict(graph=g, slot=slot, frame=frame, cycle=cycles[frame], points=points,
                          ownerEvent=released, storageEvent=storage["serial"] if storage else None,
                          terminal=terminal, held=held, proof=proof)
    require(releases == {r["serial"] for r in select(trace, "retire")}, "unattributed owner release")
    require(storages == {r["serial"] for r in select(trace, storage_tag)}, "unattributed storage retirement")
    return records


def linked_graphs(trace, api, steps, snapshots, case):
    vk = api == "vulkan"
    begins = select(trace, "begin")
    require(len(begins) == len(steps) + int(case == "gate"), "number of measured and mirror graphs")
    graphs = []
    counts = Counter()
    for i, (b, step) in enumerate(zip(begins, steps)):
        g = b["g"]
        sl = one(select(trace, "slot", g=g), "actual native slot")
        end = one(select(trace, "end", g=g), "end of submission")
        frame = sl["context"] if vk else sl["slot"]
        counts[frame] += 1
        submits = (len(select(trace, "submit", g=g, ok=1)) if vk else
                   len({r["submit"] for r in select(trace, "list", g=g)}))
        require(b["deferred"] and b["gen"] == step["gen"] and b["device"] == begins[0]["device"] != 0
                and (not vk or b["device"] == step["owner"]) and end["error"] == 0 and end["status"] == 3
                and step["submits"] == submits, "native submission")
        points = {}
        for q, key in ((1, "direct"), (2, "compute")):
            signals = select(trace, "signal", g=g, q=q, ok=1, **({"kind": 1} if vk else {"timeline": 1}))
            value = max((r["value"] for r in signals), default=0)
            require(value == step[key] and all(r["gen"] == b["gen"] for r in signals), "native completion values")
            points[key] = value
            if signals:
                points[key + "Fence"] = signals[-1]["fence"]
        if vk:
            rows = select(trace, "vretirestorage", frame=frame, cycle=counts[frame])
            cycle = counts[frame]
        else:
            acquired = one(select(trace, "dcycle", g=g, slot=frame, cycle=counts[frame]), "D3D12 slot owner")
            cycle = acquired["cycle"]
            rows = select(trace, "dretire", slot=frame, cycle=cycle)
        ret = None
        if vk or i < len(steps)-1 or case == "gate":
            ret = one(rows, "unique physical retirement")
            require(all(ret[k] == v for k, v in points.items() if not vk or not k.endswith("Fence"))
                    and end["serial"] < ret["serial"], "retirement completion proof")
            if vk:
                require(ret["owner"] == step["owner"] and ret["gen"] == step["gen"]
                        and ret["context"] and ret["frame"] == frame, "retirement owner and generation")
            else:
                require(ret["ledgerSlot"] == acquired["ledgerSlot"] and ret["sequence"] == acquired["sequence"],
                        "retirement ledger attribution")
            ledger = (ret["slot"] if vk else ret["ledgerSlot"], ret["sequence"])
            require(ledger == ((snapshots[i]["slot"], snapshots[i]["sequence"]) if snapshots else (0, 0)),
                    "native cycle to snapshot")
        graphs.append(dict(g=g, frame=frame, cycle=cycle, begin=b, slot=sl, end=end, ret=ret))
    require(graphs[0]["frame"] != graphs[1]["frame"], "native cross-slot observation")
    for i, graph in enumerate(graphs[:-1]):
        following = graphs[3 if case == "gate" and not i else i + 1]
        require(following["begin"]["serial"] < graph["ret"]["serial"] < following["slot"]["serial"],
                "retirement outside next eligible maintenance")
    require(not any(e["tag"] in ("drain", "slotwait", "contextwait") for e in trace
                    if graphs[0]["begin"]["serial"] < e["serial"] < graphs[-1]["end"]["serial"]),
            "unexpected drain or blocked acquisition")
    if case == "gate":
        arm, opened, removed = select(trace, "gate")
        require([e["action"] for e in (arm, opened, removed)] == [3 if vk else 0, 1, 2]
                and all(e["ok"] and e["fence"] == arm["fence"] != 0 for e in (arm, opened, removed))
                and arm["serial"] < graphs[0]["begin"]["serial"] and graphs[1]["ret"]["serial"] < opened["serial"]
                < graphs[0]["ret"]["serial"] < removed["serial"], "gate coverage")
    owners = verify_collected_owners(trace, api)
    for graph in graphs:
        graph["ownerRelease"] = owners[graph["g"]]
    return graphs


def check_mirror(trace, api, steps, mirror):
    begin = select(trace, "begin")[-1]
    g = begin["g"]
    require(begin["serial"] > one(select(trace, "end", g=g-1), "measured window end")["serial"]
            and begin["gen"] == steps[0]["gen"], "mirror outside observation window")
    dispatch = one(select(trace, "dispatch", g=g), "post-window Direct dispatch")
    command = one(select(trace, "list", g=g, q=1, cmd=dispatch["cmd"]), "post-window Direct command")
    vk = api == "vulkan"
    signals = select(trace, "signal", g=g, ok=1)
    for q, key in ((1, "direct"), (2, "compute")):
        points = [s["value"] for s in signals if s["q"] == q and s["gen"] == begin["gen"]
                  and s.get("kind" if vk else "timeline") == 1]
        require(max(points, default=0) == mirror[key], "mirror completion set")
    if mirror["compute"]:
        # Vulkan uses the queue timeline. D3D12 may use a slot-local fence to
        # hand off the release command list, then signal its public timeline.
        waited = select(trace, "wait", g=g, q=1, ok=1, submit=command["submit"])
        require(any(w["gen"] == begin["gen"] and
                    any(s["q"] == 2 and s["gen"] == w["gen"] and s["fence"] == w["fence"]
                        and s["value"] == w["value"] and s["serial"] < w["serial"]
                        for s in signals) for w in waited), "post-window producer handoff")


def placement_returns(trace, api, steps, graphs):
    for step, graph in zip(steps, graphs):
        if not step["kind"]:
            continue
        g = graph["g"]
        low, high = graph["end"]["serial"], graph["ret"]["serial"]
        if api == "vulkan":
            allocated = select(trace, "allocation", g=g)
            released = select(trace, "dealloc", ownerg=g)
            require(allocated and Counter(r["alloc"] for r in allocated) == Counter(r["alloc"] for r in released)
                    and all(low < r["serial"] < high for r in released), "graph physical return")
            bindings = select(trace, "bind", g=g, external=0)
            frees = select(trace, "free", ownerg=g)
            require(bindings and Counter((r["res"], r["obj"]) for r in bindings) ==
                    Counter((r["res"], r["obj"]) for r in frees)
                    and all(low < r["serial"] < high for r in frees), "graph binding return")
        else:
            who = one(select(trace, "dcycle", g=g), "D3D12 alias allocator")
            allocated = select(trace, "dphysical", g=g)
            require(allocated and all(r["owner"] == who["aliases"] for r in allocated), "actual physical allocation")
            fields = ("cycle", "block", "alloc", "heap", "base", "bytes")
            for row in allocated:
                free = one(select(trace, "dphysicalfree", **{k: row[k] for k in fields}), "graph physical return")
                require(low < free["serial"] < high, "graph physical return")


def page_returns(trace, api, steps, graphs, case, snapshots):
    """Follow each physical allocation until its real release, allowing pointer reuse afterwards."""
    vk = api == "vulkan"
    create, free = ("vpage", "vfree") if vk else ("dupload", "duploadfree")
    owner = "context" if vk else "owner"
    by_g = {gr["g"]: (i, gr) for i, gr in enumerate(graphs)}
    owners, retire_at = {}, {}
    for i, gr in enumerate(graphs):
        if not vk:
            u = one(select(trace, "dcycle", g=gr["g"]), "cycle owner")["uploader"]
        elif gr["ret"]:
            u = gr["ret"]["context"]
        else:
            continue
        require(u and (u not in owners or owners[u] == gr["frame"]), "staging owner changed")
        owners[u] = gr["frame"]
        if gr["ret"]:
            retire_at[u, gr["cycle"]] = gr["ret"]["serial"]
    live = {}
    trimmed = defaultdict(list)
    created = Counter()
    current_cycle = {}
    eligible = {}
    for row in trace:
        tag, g = row["tag"], row["g"]
        measured = g in by_g and row["serial"] <= graphs[-1]["end"]["serial"]
        if tag == "begin" and measured:
            _, gr = by_g[g]
            # Snapshot the real resident allocation identities before any pressure or cold trim.
            candidates = [p for p in live.values() if not p["temporary"] and
                          retire_at.get((p[owner], current_cycle[owners[p[owner]]]), float("inf")) < gr["slot"]["serial"]]
            eligible[g] = Counter(p["heap"] if vk else None for p in candidates)
        if tag == "slot" and measured:
            _, gr = by_g[g]
            current_cycle[gr["frame"]] = gr["cycle"]
        if tag == create:
            require(row["alloc"] not in live and row["alloc"] and row["res"] and row["bytes"] > 0, "new native page")
            live[row["alloc"]] = row
            if measured:
                _, gr = by_g[g]
                require(owners[row[owner]] == gr["frame"] and (not vk or row["cycle"] == gr["cycle"]),
                        "native allocation owner")
                created[g, row["temporary"]] += row["bytes"]
        elif tag == free:
            old = live.pop(row["alloc"], None)
            require(old and all(row[k] == old[k] for k in ("res", owner, "temporary", "bytes"))
                    and (not vk or row["heap"] == old["heap"]), "native page return identity")
            if row["temporary"] and old["g"] in by_g:
                _, gr = by_g[old["g"]]
                require(gr["ret"] and gr["end"]["serial"] < row["serial"] < gr["ret"]["serial"]
                        and (not vk or (row["reason"] == 4 and row["cycle"] == gr["cycle"])),
                        "independent temporary return")
            elif measured and not row["temporary"] and (not vk or row["reason"] == 5):
                frame = owners[row[owner]]
                cycle = current_cycle[frame]
                require(retire_at[row[owner], cycle] < row["serial"], "trim before cycle retirement")
                if vk:
                    require(row["cycle"] == cycle, "trim cycle identity")
                    domain = row["heap"]
                else:
                    marker = one(select(trace, "dtrim", g=g, slot=frame, cycle=cycle, uploader=row[owner]),
                                 "actual trim and owner")
                    require(marker["serial"] < row["serial"], "trim release order")
                    domain = marker["domain"]
                trimmed[g, domain].append(row["bytes"])
        if measured and tag == "end" and snapshots:
            i, _ = by_g[g]
            metrics = snapshots[i]
            require(sum(p["bytes"] for p in live.values() if not p["temporary"]) == metrics["retained"]
                    and sum(p["bytes"] for p in live.values() if p["temporary"]) == metrics["temporary"],
                    "native pages against snapshot")
    require(not live, "unreleased upload allocation at exit")
    latches = defaultdict(bool)
    decisions = []
    for i, (s, gr) in enumerate(zip(steps, graphs)):
        g = gr["g"]
        decisions_now = select(trace, "cachebudget" if vk else "dbudget", g=g)
        # The final readback/teardown can produce events under the same trace graph ID.
        decisions_now = [r for r in decisions_now if gr["begin"]["serial"] < r["serial"] < gr["slot"]["serial"]]
        require(len({r["domain"] for r in decisions_now}) == len(decisions_now), "one budget read per domain")
        expected = eligible[g]
        require(len(decisions_now) == len(expected) and
                (not vk or set(expected) == {r["domain"] for r in decisions_now}), "eligible domain not observed")
        for r in decisions_now:
            d, u, b = r["domain"], r["usage"], r["budget"]
            count = expected[d if vk else None]
            if not vk and snapshots:
                require(i > 0 and snapshots[i-1]["pageDomains"] == [["local", "non-local"][d]],
                        "physical D3D12 memory segment")
            old = latches[d]
            active = bool(b) and (u * 10 >= b * 9 or (old and u * 5 > b * 4))
            drops = trimmed.pop((g, d), [])
            require(len(drops) == int(active) == r["active"] and
                    (not vk or r["trimmed"] == len(drops)), "pressure and bounded native trim")
            if case == "pressure":
                require((u, b) == (s["usage"], s["budget"]), "injected budget identity")
            decisions.append(dict(step=i, domain=d, usage=u, budget=b, active=active, old=old,
                                  eligiblePages=count, freed=sum(drops)))
            latches[d] = active
    require(not trimmed, "native trim on unobserved domain")
    if case == "pressure":
        require(any(r["old"] and r["active"] and 8 * r["budget"] < 10 * r["usage"] < 9 * r["budget"]
                    for r in decisions) and
                any(not r["old"] and not r["active"] and 8 * r["budget"] < 10 * r["usage"] < 9 * r["budget"]
                    for r in decisions) and any(r["old"] and not r["active"] and not r["budget"] for r in decisions)
                and sum(bool(r["freed"]) and not r["old"] for r in decisions) >= 2
                and any(r["freed"] and r["eligiblePages"] > 1 for r in decisions),
                "both hysteresis directions and unknown pressure")
        after_trim = next(r["step"] for r in decisions if r["freed"])
        require(any(created[gr["g"], 0] for gr in graphs[after_trim+1:]), "actual cache regrowth")
    return dict(budgets=decisions,
                createdResident=[created[gr["g"], 0] for gr in graphs],
                createdTemporary=[created[gr["g"], 1] for gr in graphs])


def verify_case(folder, manifest, api, case, flip, detail, probes):
    log, samples, trace = inputs(folder, manifest, api, case, flip, detail, probes)
    meta, steps, reads = check_output(log, case, flip, detail)
    snapshots = check_snapshots(samples, folder, api, case, steps) if detail else []
    bad_output = next(r for r in log if r["tag"] == "verify" and "digest" in r)
    reject(lambda: check_output([dict(r, digest=r["digest"] ^ 1) if r is bad_output else r for r in log],
                                case, flip, detail), "complete buffer contents")
    if detail:
        # A false retirement must also explain the still-present allocations.
        c = next(c for c in samples[1]["contexts"] if c["current"]["sequence"])
        bad = dict(samples[1], contexts=[dict(x, storageRetired=True) if x is c else x for x in samples[1]["contexts"]])
        reject(lambda: logical_inventory(bad), "resident cap and owned temporary bytes")
    result = dict(adapter=[meta["luid"], meta["vendor"], meta["device"]], case=case, variant=int(flip),
                  steps=[{k: s[k] for k in ("kind", "words", "count", "chunk", "submits", "submitNs", "waitNs")}
                         for s in steps], outputs=reads, slots=snapshots)
    if trace is not None:
        adapter = one(select(trace, "adapter"), "native adapter")
        require(([adapter["vendor"], adapter["chip"]] == [meta["vendor"], meta["device"]]) if api == "vulkan" else
                ((adapter["high"] << 32) | adapter["low"]) == meta["luid"], "native adapter identity")
        if case == "gate":
            mirror = one(select(log, "mirror"), "post-window mirror output")
            check_mirror(trace, api, steps, mirror)
            g = select(trace, "begin")[-1]["g"]
            reject(lambda: check_mirror([r for r in trace if r["g"] != g or r["tag"] != "dispatch"],
                                        api, steps, mirror), "post-window Direct dispatch")
            reject(lambda: check_mirror(trace, api, steps, dict(mirror, compute=mirror["compute"]+1)),
                   "mirror completion set")
        graphs = linked_graphs(trace, api, steps, snapshots, case)
        placement_returns(trace, api, steps, graphs)
        result["pages"] = page_returns(trace, api, steps, graphs, case, snapshots)
        original = graphs[0]["ret"]
        field = "gen" if api == "vulkan" else "directFence"
        wrong = [dict(r, **{field: r[field]+1}) if r is original else r for r in trace]
        reject(lambda: linked_graphs(wrong, api, steps, snapshots, case),
               "retirement owner and generation" if api == "vulkan" else "retirement completion proof")
        delayed = [dict(r, serial=graphs[3 if case == "gate" else 1]["slot"]["serial"]+1)
                   if r is original else r for r in trace]
        reject(lambda: linked_graphs(delayed, api, steps, snapshots, case), "retirement outside next eligible maintenance")
        tag = "dealloc" if api == "vulkan" else "dphysicalfree"
        erased = next(r for r in trace if r["tag"] == tag)
        reject(lambda: placement_returns([r for r in trace if r is not erased], api, steps, graphs),
               "graph physical return")
        if case == "pressure":
            budget = next(r for r in trace if r["tag"] == ("cachebudget" if api == "vulkan" else "dbudget")
                          and r["active"])
            reject(lambda: page_returns([r for r in trace if r is not budget], api, steps, graphs, case, snapshots),
                   "eligible domain not observed")
    return result


def semantic_result(r):
    return (r["adapter"], r["outputs"], [{k: v for k, v in s.items() if not k.endswith("Ns")} for s in r["steps"]])


def verify(root, probes, entries, reference=None):
    manifest = check_build(root, probes)
    captures = gs.read(root / "capture.json")
    keys = [row[0] for row in entries]
    require(len(set(captures["runs"])) == len(captures["runs"]) and set(keys).issubset(captures["runs"])
            and not set(keys).intersection(captures["failures"]),
            "missing or failed requested process")
    other = None
    if reference:
        check_build(reference, not probes)
        other = gs.read(reference / "summary.json")["cases"]
    results = {}
    for key, api, case, flip, detail in entries:
        print("checking", key, flush=True)
        results[key] = r = verify_case(root / key, manifest, api, case, flip, detail, probes)
        if other is not None and case == "natural":
            require(key in other and semantic_result(r) == semantic_result(other[key]),
                    "cross-build natural workload and results")
        if detail:
            plain = results[key.removesuffix("detail")+"plain"]
            require(semantic_result(r) == semantic_result(plain), "statistics equivalence")
            if probes and case == "pressure":
                require(r["pages"] == plain["pages"], "pressure and regrowth with statistics disabled")
    require(len({tuple(r["adapter"]) for r in results.values()}) == 1, "mixed adapters")
    # A restricted offline inspection reads original captures without overwriting their aggregate.
    if set(captures["runs"]) == set(keys):
        summary = dict(version=1, cases=results)
        if (root / "summary.json").exists():
            require(gs.read(root / "summary.json") == summary, "inconsistent previous summary")
        else:
            gs.write(root / "summary.json", summary)
    print("verified", len(results), "isolated processes", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--probes", action="store_true")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--offline", action="store_true")
    mode.add_argument("--collect-only", action="store_true")
    parser.add_argument("--backend", choices=gs.APIS, action="append")
    parser.add_argument("--case", choices=("natural", "pressure", "gate"), action="append")
    parser.add_argument("--reference", type=Path, help="previously verified opposite build for equal-work comparison")
    args = parser.parse_args()
    modes = args.case or (("natural", "pressure", "gate") if args.probes else ("natural",))
    if any(m != "natural" for m in modes) and not args.probes:
        parser.error("pressure and gate require the probe build")
    entries = list(cases(args.backend or gs.APIS, modes))
    root = args.results.resolve()
    if not args.offline:
        collect(root, args.probes, entries)
    if not args.collect_only:
        verify(root, args.probes, entries, args.reference)


if __name__ == "__main__":
    main()
