"""Capture or independently reconcile the GM-02C Vulkan placement matrix."""

import argparse
from itertools import combinations
from pathlib import Path
import re
import secrets

import check_gpu_memory as memory
import gpu_sync as gs
from gpu_sync import Timeline, one, reject, require, select


TEST = "TestVulkanPlacement"
CASES = ("normal", "create", "commit", "standalone", "virtual", "bind")
SUCCESS = (3, 0, 1, 4)
RECORDING_FAILURE = (5, 10, 0, 0)
HOST_VISIBLE = 2
IMAGE_ALIAS = 0x400
ALL_COMMANDS = 65536
MEMORY_READ_WRITE = 32768 | 65536
REQUIREMENT_FIELDS = ("size", "align", "types", "dedicated", "preferred", "flags", "usage")


def power_of_two(value):
    return value > 0 and value & (value - 1) == 0


def key(row, *fields):
    return tuple(row[f] for f in fields)


def index(rows, label, *fields):
    entries = {key(row, *fields): row for row in rows}
    require(len(entries) == len(rows), f"duplicate {label}")
    return entries


def req_values(row):
    values = key(row, *REQUIREMENT_FIELDS)
    for name, value in zip(REQUIREMENT_FIELDS, values):
        memory.number(value, name)
    size, align, types, required, preferred, flags, usage = values
    require(size > 0 and power_of_two(align) and 0 < types < 1 << 32
            and required in (0, 1) and preferred in (0, 1) and flags < 1 << 32
            and 0 < usage < 1 << 32, f"invalid native requirement obj={row['obj']}")
    return values


def verify_requirements(rows, pos):
    candidates = index(select(rows, "candidate"), "candidate", "obj")
    require(len(candidates) == 5 and all(obj > 0 for obj, in candidates) and
            sorted(c["kind"] for c in candidates.values()) == [1, 2, 2, 2, 2], "candidate identities")
    temporary = index(select(rows, "temp_create", phase=1), "requirement probe", "obj")
    destroyed = index(select(rows, "temp_destroy"), "requirement probe destruction", "obj")
    original = index(select(rows, "requirements"), "planning requirement", "obj")
    trace = index(select(rows, "req"), "native requirement", "obj", "phase")
    phase1 = {(obj,): row for (obj, phase), row in trace.items() if phase == 1}
    require(candidates.keys() == temporary.keys() == destroyed.keys() == original.keys() == phase1.keys(),
            "requirement probe coverage")
    for ident, candidate in candidates.items():
        create, query, destroy, planned_req = (r[ident] for r in (temporary, phase1, destroyed, original))
        require(create["res"] == query["res"] == destroy["res"] > 0 and
                create["kind"] == destroy["kind"] == candidate["kind"], f"requirement probe identity obj={ident[0]}")
        require(pos(candidate) < pos(create) < pos(query) < pos(destroy) < pos(planned_req),
                f"requirement probe order obj={ident[0]}")
        require(req_values(query)[:3] == key(planned_req, "size", "align", "types"),
                f"requirements differ from planning obj={ident[0]}")
    return candidates, trace


def allocation_lifetimes(events):
    active, acquired, released, owners_at_bind = {}, [], {}, {}
    for row in events:
        tag = row["tag"]
        if tag == "allocation":
            memory.integers(row, "alloc heap base capacity type props mapped kind")
            alloc = row["alloc"]
            require(alloc and row["heap"] and row["capacity"] and row["kind"] in (0, 1, 2) and row["type"] < 32,
                    "allocation identity or properties")
            require(row["base"] + row["capacity"] <= memory.MAX, "absolute allocation base/range")
            require(not row["mapped"] or row["props"] & HOST_VISIBLE, "mapped allocation lacks host visibility")
            require(alloc not in active, "duplicate live allocation")
            require(all(other["heap"] != row["heap"] or
                        max(other["base"], row["base"]) >=
                        min(other["base"] + other["capacity"], row["base"] + row["capacity"])
                        for other in active.values()), "distinct live allocations overlap")
            active[alloc] = row
            acquired.append(row)
        elif tag == "dealloc":
            receipt = active.pop(row["alloc"], None)
            require(receipt is not None, "duplicate or unknown allocation release")
            require(row["ownerg"] == receipt["g"], "allocation release graph identity")
            released[id(receipt)] = row
        elif tag == "placement":
            receipt = active.get(row["alloc"])
            require(receipt and receipt["g"] == row["g"], "placement allocation graph identity")
            owners_at_bind[id(row)] = receipt
    require(not active, "unreleased allocation")
    return acquired, released, owners_at_bind


def routes(rows, pos, mode, plans, acquired, released, placements):
    start = one(select(rows, "place_begin"), "placement start")
    require(start["mode"] == mode and power_of_two(start["gran"]), "placement mode or granularity")
    one(select(rows, "place_mode", version=2, reserved=0), "natural lifetimes")
    require(not select(rows, "alias_lifetime"), "controlled lifetime in native fixture")
    faults = select(rows, "fault")
    require([f["stage"] for f in faults] == ([mode] if mode else []), "fault stage differs from requested path")
    fault_pos = pos(faults[0]) if faults else memory.MAX
    built = select(rows, "block", action=1)
    destroyed = select(rows, "block", action=0)
    required_blocks = [0] if mode in (1, 3) else [0, 1]
    require([r["index"] for r in built] == required_blocks and
            sorted(r["index"] for r in destroyed) == required_blocks and
            len(built) + len(destroyed) == len(select(rows, "block")), "virtual block creation and cleanup")
    for created in built:
        dead = one(select(destroyed, "block", index=created["index"]), "virtual block destruction")
        require(pos(start) < pos(created) < fault_pos and pos(created) < pos(dead), "virtual block lifetime")
    require(len(plans) == (5, 0, 5, 0, 1, 5)[mode], "virtual plan prefix")
    for row in plans.values():
        created = one(select(built, "block", index=row["block"]), "plan block identity")
        require(pos(created) < pos(row) < fault_pos, "virtual plan order")

    retreat = mode in (1, 2, 3)
    if mode == 4:
        require(not select(rows, "route") and not acquired and not placements, "virtual failure landed in physical route")
        require(all(fault_pos < pos(r) for r in destroyed), "virtual failure cleanup order")
        return start["gran"], [], []

    route = one(select(rows, "route"), "effective route")
    require(key(route, "path", "persistent") == ((2, 0) if retreat else (1, 5)), "effective route or stale plan")
    require(all(pos(route) < pos(p) for p in placements), "binding preceded effective route")
    final = [a for a in acquired if pos(released[id(a)]) > pos(route)]
    prefix = [a for a in acquired if a not in final]
    require(len(prefix) == int(mode == 2), "physical commit prefix")
    if retreat:
        require(all(fault_pos < pos(r) < pos(route) for r in destroyed), "fallback began before block cleanup")
        require(final and final[0]["kind"] == 0 and sorted(a["kind"] for a in final) ==
                ([0, 1, 2, 2, 2, 2] if mode == 3 else [0, 2, 2, 2, 2]), "fallback physical allocation count")
        require(fault_pos < pos(final[0]) < pos(route) and all(pos(route) < pos(a) for a in final[1:]),
                "fallback allocation order")
    else:
        require(len(final) == 2 and all(a["kind"] == 0 and pos(a) < pos(route) for a in final),
                "main route physical pools")
    if mode == 2:
        actual = prefix[0]
        require(actual["kind"] == 0 and max(map(pos, plans.values())) < pos(actual) < fault_pos <
                pos(released[id(actual)]) < pos(final[0]), "partial commit was not released before fallback")
        require(actual["capacity"] == pool_peak(plans, 0), "partial commit pool capacity differs from planned peak")
    if not retreat:
        require([a["capacity"] for a in final] == [pool_peak(plans, i) for i in (0, 1)],
                "main pool capacity differs from planned peak")
    if mode == 5:
        require(len(placements) == 1 and pos(placements[0]) < fault_pos and
                all(fault_pos < pos(r) for r in destroyed), "incomplete bind failure prefix")
    return start["gran"], final, prefix


def pool_peak(plans, block):
    return max(p["offset"] + p["size"] for p in plans.values() if p["block"] == block)


def verify_binding(bind, place, req, alloc, label):
    offset, size, align = place["offset"], req["size"], req["align"]
    base, capacity, memtype = key(alloc, "base", "capacity", "type")
    memory.integers(place, "offset ptr")
    memory.integers(bind, "start end")
    require(req["types"] & (1 << memtype), f"{label}: incompatible memory type")
    require(offset % align == 0 and (base + offset) % align == 0, f"{label}: relative or absolute alignment")
    require(size <= capacity and offset <= capacity - size and bind["heap"] == alloc["heap"] and
            (bind["start"], bind["end"]) == (base + offset, base + offset + size),
            f"{label}: physical base/range identity")
    require(not req["dedicated"], f"{label}: required dedicated allocation has no native receipt")
    standalone = place["path"] == 3
    require(bind["alias"] == int(not standalone) and alloc["kind"] == (bind["kind"] if standalone else 0),
            f"{label}: binding allocation kind")
    require(not standalone or offset == 0, f"{label}: standalone offset")
    mapped = alloc["mapped"] + offset if alloc["mapped"] else 0
    if bind["kind"] == 1:
        require(mapped > 0 and place["ptr"] == mapped and alloc["props"] & HOST_VISIBLE,
                f"{label}: relative mapped pointer")
    else:
        require(place["ptr"] == (0 if standalone else mapped), f"{label}: relative mapped pointer")


def bindings(rows, t, mode, candidates, requests, plans, owners, final, released):
    pos = lambda event: t.position[id(event)]
    g = rows[0]["g"]
    extent = (5, 5, 5, 5, 0, 1)[mode]
    internal = select(rows, "bind", external=0)
    by_object = index(internal, "formal binding object", "obj")
    index(internal, "bound native identity", "res")
    place = index(select(rows, "placement"), "placement", "obj")
    formal = index(select(rows, "temp_create", phase=2), "formal creation", "obj")
    discards = index(select(rows, "discard"), "discard", "obj")
    frees = index(select(t.events, "free", ownerg=g), "resource release", "obj")
    require(len(internal) == extent and by_object.keys() == place.keys() == formal.keys() == frees.keys() and
            place.keys() <= candidates.keys(), "formal binding or release coverage")
    standalone = {k for k, p in place.items() if p["path"] == 3}
    require(standalone == discards.keys(), "discarded raw resource coverage")
    require(set(requests) == {(obj, 1) for obj, in candidates} | {(obj, 2) for obj, in by_object} |
            {(obj, 3) for obj, in standalone}, "formal requirement coverage")
    for ident, plan in plans.items():
        req = requests[(ident[0], 1)]
        require(plan["size"] == req["size"] and plan["block"] == candidates[ident]["kind"] - 1 and
                plan["offset"] >= 0 and plan["offset"] % req["align"] == 0,
                f"virtual plan identity/alignment obj={ident[0]}")

    end = one(select(rows, "end"), "graph end")
    fault = select(rows, "fault")
    final_ids = {id(a) for a in final}
    pools = {}
    regions = []
    for ident, b in by_object.items():
        obj, = ident
        label = f"g={g} obj={obj}"
        p, raw, free = (source[ident] for source in (place, formal, frees))
        kind = candidates[ident]["kind"]
        alloc = owners[id(p)]
        r1, r2 = requests[obj, 1], requests[obj, 2]
        require(key(b, "kind", "first") == (kind, candidates[ident]["first"]) and
                b["first"] <= b["last"] and b["res"] == p["res"] == free["res"] > 0 and free["kind"] == kind,
                f"{label}: resource or release identity")
        require(id(alloc) in final_ids and pos(raw) < pos(r2) < pos(p) < pos(b) < pos(free) and
                raw["kind"] == kind and raw["res"] == r2["res"] > 0 and req_values(r1) == req_values(r2),
                f"{label}: formal requirement or creation order")
        require(pos(b) < pos(end) and (pos(free) < pos(end) if mode == 5 else pos(end) < pos(free)),
                f"{label}: release relative to graph outcome")
        dealloc = released[id(alloc)]
        require(pos(b) < pos(dealloc), f"{label}: allocation already released")
        effective = r2
        if ident in standalone:
            d, effective = discards[ident], requests[obj, 3]
            require(raw["res"] == d["res"] and b["res"] == effective["res"] and
                    pos(r2) < pos(d) < pos(alloc) < pos(p) < pos(effective) < pos(b) and
                    req_values(r2) == req_values(effective) and pos(dealloc) < pos(free),
                    f"{label}: raw discard and standalone reconstruction")
        else:
            require(raw["res"] == b["res"] and pos(free) < pos(dealloc), f"{label}: pool binding lifetime")
        expected = 3 if mode == 3 or mode in (1, 2) and kind == 2 else 2 if mode in (1, 2) else 1
        require(key(p, "path", "reason") == (expected, int(expected == 3)), f"{label}: placement path or reason")
        verify_binding(b, p, effective, alloc, label)
        if expected == 1:
            plan = plans[ident]
            require(pos(plan) < pos(alloc) and p["offset"] == plan["offset"] and effective["size"] == plan["size"],
                    f"{label}: physical binding differs from virtual plan")
            block = plan["block"]
            require(pools.setdefault(block, id(alloc)) == id(alloc), f"{label}: changed pool allocation")
        if expected == 2:
            require(alloc is final[0], f"{label}: missing single pool identity")
        if mode == 5:
            require(pos(b) < pos(fault[0]) < pos(free), f"{label}: binding fault prefix order")
        regions.append(dict(obj=obj, kind=kind, res=b["res"], heap=b["heap"], start=b["start"], end=b["end"],
                            first=b["first"], last=b["last"], alloc=alloc["alloc"], path=expected,
                            flags=effective["flags"]))

    require(len(set(pools.values())) == len(pools) and (mode != 0 or set(pools) == {0, 1}), "distinct main pools")
    for a in final:
        count = sum(owners[id(p)] is a for p in place.values())
        if a["kind"]:
            require(count == 1, "standalone allocation reused or unbound")
    return regions


def native_operations(rows, t, begin, regions, end):
    g = begin["g"]
    pos = lambda event: t.position[id(event)]
    submit = one(select(rows, "submit", q=1, ok=1), "native direct submission")
    require(len(select(rows, "submit")) == 1 and end["deferred"] == begin["deferred"] == 1 and
            pos(begin) < pos(submit) < pos(end), "native submission outcome")
    require(not select(rows, "wait"), "offscreen direct graph issued an unexpected queue wait")
    signal = one(select(rows, "signal", q=1, kind=1, ok=1), "completion signal")
    require(signal["value"] > 0 and signal["gen"] == begin["gen"] and signal["submit"] == submit["submit"],
            "completion point identity")
    slot = one(select(rows, "slot"), "acquired graph slot")["slot"]
    retire = one(select(rows, "retire", device=begin["device"], gen=begin["gen"], slot=slot,
                        direct=signal["value"], compute=0), "graph retirement")
    require(pos(end) < pos(retire) and all(pos(e) < pos(retire) for e in rows if e["tag"] in ("free", "dealloc")),
            "completion/retirement order")

    records = select(rows, "record")
    batches = {row["cmd"]: row["batch"] for row in records}
    lists = select(rows, "list", ok=1, q=1, submit=submit["submit"])
    require(len(batches) == len(records) == len(lists) == 5 and
            all(row["q"] == 1 and pos(row) < pos(submit) for row in records) and
            [batches.get(row["cmd"]) for row in lists] == list(range(5)), "native command lists and batches")
    local = {r["res"]: r for r in regions}
    external = select(rows, "bind", external=1)
    attachments = select(rows, "attachment")
    require(len(external) == len({e["obj"] for e in external}) == 4 and all(e["kind"] == 2 for e in external),
            "external output owners")
    ext = {row["res"]: row for row in external}
    images = {r["res"] for r in regions if r["kind"] == 2} | ext.keys()
    require(len(images) == len(attachments) == len({e["view"] for e in attachments}) == 8 and
            {e["res"] for e in attachments} == images and len(select(rows, "publish")) == 4,
            "attachment view identities or external publication count")

    uses = select(rows, "use")
    require({u["res"] for u in uses} == local.keys() | ext.keys() and
            all(u["q"] == 1 and u["access"] for u in uses), "native access coverage")
    for image in attachments:
        res, batch = image["res"], batches[image["cmd"]]
        use = one(select(uses, "use", kind=2, res=res, batch=batch, write=1, access=384), "image attachment write")
        require(image["slot"] == 0 and image["view"] > 0 and pos(use) < pos(image), "actual render target")
        require(t.command(image)["q"] == 1, "submitted image attachment")
        if res in ext:
            b = ext[res]
            require(key(image, "owner", "view") == (b["obj"], b["view"]) and b["obj"] > 0 and
                    1 <= batch <= 4 and len(select(uses, "use", res=res)) == 1, "external view/owner")
            t.published(image, b["obj"])
        else:
            b = local[res]
            one(select(uses, "use", kind=2, res=res, batch=batch+1, write=0, access=32), "sampled image read")
            require(not image["owner"] and (b["first"], b["last"]) == (batch, batch+1) and
                    len(select(uses, "use", res=res)) == 2, "internal image lifetime")
    require(sorted(batches[a["cmd"]] for a in attachments if a["res"] in ext) == [1, 2, 3, 4],
            "output render batches")

    vertex = one([r for r in regions if r["kind"] == 1], "internal vertex buffer")
    upload = one(select(rows, "copy", dst=vertex["res"], dstoffset=0, size=60), "native vertex upload")
    require(upload["src"] > 0 and batches[upload["cmd"]] == 0 and key(vertex, "first", "last") == (0, 4) and
            sorted(key(u, "batch", "write", "kind", "access") for u in select(uses, "use", res=vertex["res"])) ==
            [(0, 1, 1, 4096), *((i, 0, 1, 4) for i in range(1, 5))], "vertex copy and access lifetime")
    draws = [e for e in rows if e["tag"] in ("vertex", "draw")]
    require(len(draws) == 14 and sorted(batches[e["cmd"]] for e in draws[::2]) == [1, 1, 2, 2, 3, 3, 4],
            "native draw batches")
    for use, draw in zip(draws[::2], draws[1::2]):
        require(use["tag"] == "vertex" and use["res"] == vertex["res"] and draw["tag"] == "draw" and
                key(draw, "cmd", "indexed", "count", "instances") == (use["cmd"], 0, 3, 1) and
                t.before(upload, draw), "submitted vertex use")
    return batches, attachments, draws[1::2]


def handoffs(rows, t, mode, regions, granularity, operations, baseline):
    expected = set()
    missing_flags = set()
    for a, b in combinations(regions, 2):
        if a["heap"] != b["heap"]:
            continue
        if b["start"] < a["start"]:
            a, b = b, a
        if a["kind"] != b["kind"]:
            require((a["end"] - 1) // granularity < b["start"] // granularity, "mixed buffer/image granularity page")
        if a["end"] <= b["start"]:
            continue
        if b["first"] < a["first"]:
            a, b = b, a
        require(a["path"] == b["path"] == 1 and a["alloc"] == b["alloc"], "fallback physical overlap")
        require(a["last"] < b["first"], f"live physical overlap {a['obj']}->{b['obj']}")
        expected.add((a["obj"], b["obj"], b["first"]))
        missing_flags.update(r["obj"] for r in (a, b) if r["kind"] == 2 and not r["flags"] & IMAGE_ALIAS)
        require(operations is not None, "unsubmitted overlap witness")
        batches, attachments, draws = operations
        target = one(select(attachments, "attachment", res=b["res"]), "new alias attachment")
        entry = one([e for e in select(rows, "barrier", kind=2, res=b["res"], oldlayout=0, newlayout=2)
                     if batches[e["cmd"]] == b["first"]], "new alias initial layout")
        last_draws = [d for d in draws if batches[d["cmd"]] == a["last"]]
        require(last_draws and t.before(entry, target), "alias lifetime endpoints")
        require(any(e["cmd"] == entry["cmd"] and e["src"] & ALL_COMMANDS and e["dst"] & ALL_COMMANDS and
                    e["before"] & MEMORY_READ_WRITE == MEMORY_READ_WRITE and
                    e["after"] & MEMORY_READ_WRITE == MEMORY_READ_WRITE and
                    all(t.before(d, e) for d in last_draws) and t.before(e, entry)
                    for e in select(rows, "barrier", kind=0)), "missing physical handoff visibility")
    edges = select(rows, "alias_edge")
    actual = {key(e, "old", "new", "batch") for e in edges}
    require(len(edges) == len(actual) and actual == expected, "physical handoff differs from alias dependency")
    require(mode != 0 or expected, "normal fixture did not exercise overlap")
    require(baseline or not missing_flags, f"overlapping images missing Vulkan alias flag: {sorted(missing_flags)}")
    return sorted(expected), sorted(missing_flags)


def snapshots(samples, graph, slot, failed, regions, final, rollback, g):
    base, middle, drained = samples
    require(base["generation"] == graph["gen"], "snapshot and graph generation differ")
    pooled = [r for r in regions if r["path"] != 3]
    pools = [a for a in final if a["kind"] == 0]
    owned = [a for a in final if a["kind"] != 0]
    group_fields = ("objects", "allocations", "allocated", "requested", "unknownRequests")
    expected_groups = {
        "vma-alias-pool": (0, len(pools), sum(a["capacity"] for a in pools), 0, 0),
        "vma-allocation": (len(owned), len(owned), sum(a["capacity"] for a in owned),
                           60 * sum(a["kind"] == 1 for a in owned), sum(a["kind"] == 2 for a in owned)),
        "vulkan-alias-binding": (len(pooled), 0, 0, 60 * sum(r["kind"] == 1 for r in pooled),
                                 sum(r["kind"] == 2 for r in pooled)),
    }
    receipts = {"vma-alias-pool": len(pools), "vma-allocation": len(owned), "vulkan-alias-binding": len(pooled)}
    stages = (base, middle, drained)
    require(all(e["source"] in receipts and not e["direct"] for s in stages
                for field in ("groups", "events") for e in s[field] if e["purpose"] == "graph"),
            "unexpected graph receipt source")
    for source, expected in expected_groups.items():
        for field, value in zip(group_fields, expected):
            require(tuple(memory.Sum(s["groups"], field, purpose="graph", source=source) for s in stages) ==
                    (0, 0 if failed else value, 0), f"{source}: graph inventory {field}")
        partial_count = len(rollback) if source == "vma-alias-pool" else 0
        for field in ("created", "released"):
            totals = [memory.Sum(s["events"], field, purpose="graph", source=source) for s in stages]
            count = receipts[source] + partial_count
            visible = count if field == "created" or failed else partial_count
            require((totals[1] - totals[0], totals[2] - totals[0]) == (visible, count),
                    f"{source}: graph receipt {field}")

    def context(sample):
        return one([c for c in sample["contexts"] if c["slot"] == slot + 1], "graph memory slot")

    ctx, done = context(middle), context(drained)
    cycle = ctx["current"]
    require(cycle["sequence"] == g and done["current"] == cycle and done["state"] == "completed" and
            ctx["state"] in (("completed",) if failed else ("submitted", "completed")), "graph cycle completion")
    recycled = sum(any(r["alloc"] == old["alloc"] and max(r["start"], old["start"]) < min(r["end"], old["end"])
                       for old in pooled[:i]) for i, r in enumerate(pooled))
    require(key(cycle, "aliasBindings", "aliasAllocations", "aliasBytes", "aliasReusedBindings", "aliasUnreferenced",
                "aliasRequested", "aliasUnknown") == (len(pooled), len(pools), sum(a["capacity"] for a in pools),
                recycled, 0, expected_groups["vulkan-alias-binding"][3], expected_groups["vulkan-alias-binding"][4]),
            "graph cycle disagrees with native allocation receipts")
    require(all(memory.Sum(s["groups"], "objects", purpose="texture") == 4 for s in stages), "external output inventory")
    return {k: v for k, v in cycle.items() if k.startswith("alias")}


def witnesses(data, case):
    results = [tuple(map(int, m)) for m in re.findall(
        r"\[placement\] graph=(\d+) status=(\d+) error=(\d+) submits=(\d+) pixels=(\d+)\s*$", data, re.M)]
    first = RECORDING_FAILURE if case in ("virtual", "bind") else SUCCESS
    require(results == [(1, *first), (2, *SUCCESS)], "placement fixture outcomes")
    pixels = [tuple(map(int, m)) for m in re.findall(
        r"\[placement-pixels\] graph=(\d+) output=(\d+) pixels=(\d+)\s*$", data, re.M)]
    graph_results = [(row[0], row[1:]) for row in results]
    require(pixels == [(g, output, 4096) for g, outcome in graph_results if outcome == SUCCESS
                       for output in range(4)], "pixel readback coverage")
    return graph_results


def verify(data, events, samples, case, baseline):
    results = witnesses(data, case)
    timeline = Timeline(events, "vulkan")
    begins = select(events, "begin")
    require([e["g"] for e in begins] == [1, 2] and all(e["device"] and e["graph"] and e["gen"] for e in begins) and
            all(e["g"] in (1, 2) for e in events), "two executions on the same device generation")
    require(all(r["ownerg"] == r["g"] for r in events if r["tag"] in ("free", "dealloc")),
            "release graph identity or prior graph still live at recovery")
    acquired, released, owners = allocation_lifetimes(events)
    summary = []
    for g, expected in results:
        try:
            rows = [e for e in events if e["g"] == g]
            begin, end = (one(select(rows, tag), f"graph {tag}") for tag in ("begin", "end"))
            require(rows[0] is begin and key(end, "status", "error", "submits") == expected[:3], "native graph outcome")
            pos = lambda event: timeline.position[id(event)]
            mode = CASES.index(case) if g == 1 else 0
            failed = expected == RECORDING_FAILURE
            candidates, requests = verify_requirements(rows, pos)
            plans = index(select(rows, "planned"), "virtual plan object", "obj")
            require(plans.keys() <= candidates.keys(), "unknown plan object")
            gran, final, rollback = routes(rows, pos, mode, plans, [e for e in acquired if e["g"] == g],
                                           released, select(rows, "placement"))
            require(all((pos(released[id(a)]) < pos(end)) == failed for a in final), "allocation lifetime at graph outcome")
            regions = bindings(rows, timeline, mode, candidates, requests, plans, owners, final, released)
            if failed:
                forbidden = {"submit", "list", "signal", "wait", "publish", "record", "use", "retire", "attachment"}
                require(not any(e["tag"] in forbidden or e["tag"] == "bind" and e["external"] for e in rows),
                        "failed graph issued GPU work or published state")
                operations = None
            else:
                operations = native_operations(rows, timeline, begin, regions, end)
            edges, missing_flags = handoffs(rows, timeline, mode, regions, gran, operations, baseline)
            slot = one(select(rows, "slot"), "placement slot")["slot"]
            stats = snapshots(samples[(g-1)*3:g*3], begin, slot, failed, regions, final, rollback, g)
            summary.append(dict(graph=g, status=expected[0], submissions=expected[2], pixels=expected[3],
                                regions=regions, edges=edges, missingImageAliasFlags=missing_flags,
                                rollbackBytes=sum(a["capacity"] for a in rollback), memory=stats))
        except (ValueError, KeyError, TypeError, IndexError) as exc:
            raise ValueError(f"g={g}: {exc}") from exc
    return summary


def negative_controls(data, events, samples, case, baseline):
    def check(label, reason, change):
        reject(lambda: verify(data, change(events), samples, case, baseline), reason)
        return label

    def replace(row, **fields):
        return lambda rows: [dict(e, **fields) if e is row else e for e in rows]

    binding = one(select(events, "bind", g=2, kind=1, external=0), "negative-control binding")
    place = one(select(events, "placement", g=2, obj=binding["obj"]), "negative-control placement")
    allocation = one(select(events, "allocation", g=2, alloc=place["alloc"]), "negative-control allocation")
    reqs = [e for e in events if e["g"] == 2 and e.get("obj") == binding["obj"] and
            e["tag"] in ("req", "requirements")]
    other_type = 1 << ((allocation["type"] + 1) % 32)
    release = one(select(events, "free", ownerg=2, obj=binding["obj"]), "negative-control resource release")
    retire = one(select(events, "retire", g=2), "negative-control retirement")
    edge = select(events, "alias_edge", g=2)[0]
    mode = one(select(events, "place_begin", g=1), "negative-control mode")
    return [
        check("type", "incompatible memory type", lambda rows: [dict(e, types=other_type)
              if any(e is r for r in reqs) else e for e in rows]),
        check("base", "physical base/range identity", replace(allocation, base=allocation["base"] + reqs[0]["align"])),
        check("alignment", "absolute alignment", replace(allocation, base=allocation["base"] + 1)),
        check("range", "physical base/range identity", replace(binding, end=binding["end"] + 1)),
        check("mapping", "relative mapped pointer", replace(place, ptr=place["ptr"] + 1)),
        check("path", "placement mode or granularity", replace(mode, mode=(mode["mode"] + 1) % len(CASES))),
        check("generation", "device generation", replace(select(events, "begin", g=2)[0], gen=39)),
        check("stale-owner", "release graph identity", replace(release, ownerg=1)),
        check("duplicate-release", "duplicate resource release", lambda rows: [*rows, release]),
        check("missing-handoff", "physical handoff differs", lambda rows: [e for e in rows if e is not edge]),
        check("missing-retirement", "graph retirement", lambda rows: [e for e in rows if e is not retire]),
    ]


def suite(root, offline, baseline):
    if not offline:
        gs.manifest(root)
    build = memory.read(root / "build.json")
    require("CA_SHADER_LIFETIME_PROBES:BOOL=ON" in build["config"] and
            "CMAKE_BUILD_TYPE:STRING=RelWithDebInfo" in build["config"], "expected RelWithDebInfo probe build")
    require(not baseline or build["baseline"].startswith("66248e8d"), "baseline revision differs from the frozen control")
    result, errors, runs = {}, {}, set()
    for case in CASES:
        try:
            folder = root / case
            meta_path = folder.with_suffix(".json")
            run = memory.read(meta_path)["env"]["CASCADED_GPU_MEMORY_RUN"] if offline else secrets.token_hex(16)
            require(re.fullmatch(r"[a-f0-9]{32}", run) and run not in runs, "invalid or reused process run identity")
            runs.add(run)
            data, events = gs.evidence(root, case, "vulkan", TEST, offline, CASCADED_VK_PLACEMENT=case,
                                       CASCADED_GPU_MEMORY_RUN=run, CASCADED_GPU_MEMORY_BACKEND="vulkan",
                                       CASCADED_GPU_MEMORY_REPORT="memory.json")
            meta = memory.read(meta_path)
            args = meta["args"]
            require(meta["timeout"] == 180 and meta["limit"] == gs.LIMIT and meta["version"] == 1 and
                    Path(args[0]).name == "GPUBackendTester.exe" and len(args) == 9 and args[7] == "--report" and
                    Path(args[8]).parent.name == case and Path(args[8]).name == "report.json", "process invocation metadata")
            raw = memory.read(folder / "memory.json")
            phases = [f"placement.{g}.{stage}" for g in (1, 2) for stage in
                      ("baseline", "failed" if g == 1 and case in ("virtual", "bind") else "submitted", "drained")]
            memory.check_samples(dict(test=TEST, backend="vulkan", enabled=True, run=run), raw, phases=phases)
            graph_results = verify(data, events, raw, case, baseline)
            controls = negative_controls(data, events, raw, case, baseline)
            value_result = {}
            if not baseline:
                import check_vulkan_placement_values as values

                require(not select(events, "placement_value", g=2), "pure-value probe ran in recovery graph")
                value_result = dict(cases=values.verify(events), rejected=values.negative_controls(events))
            result[case] = dict(run=run, graphs=graph_results, rejected=controls, values=value_result)
            print(f"{case} {'baseline observed' if baseline else 'verified'}", flush=True)
        except (OSError, ValueError, KeyError, TypeError, IndexError) as exc:
            errors[case] = str(exc)
            print(f"{case} failed: {exc}", flush=True)
    if not offline:
        gs.write(root / "summary.json", dict(baseline=baseline, cases=result, errors=errors))
    require(not errors, "; ".join(f"{case}: {error}" for case, error in errors.items()))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--offline", action="store_true")
    parser.add_argument("--baseline", action="store_true", help="observe the instrumented pre-fix matrix")
    args = parser.parse_args()
    suite(args.results, args.offline, args.baseline)
