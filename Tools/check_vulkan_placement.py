"""Capture or independently reconcile the Vulkan placement matrix for GM-02D."""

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
METRIC_FIELDS = ("version", "estimate", "replan", "virtual")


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


def plan_metrics(rows, pos, mode, version, end):
    metrics = select(rows, "plan_metrics")
    if version is None:
        require(not metrics, "planning metrics in historical evidence")
        return None
    metric = one(metrics, "planning metrics")
    memory.integers(metric, " ".join(METRIC_FIELDS))
    expected = (version, int(version == 1), int(version == 1 or mode in (1, 2)), int(mode not in (1, 3)))
    require(key(metric, *METRIC_FIELDS) == expected, "unexpected planning calls")
    first = one(select(rows, "place_begin"), "placement start")
    require(pos(first) < pos(metric) < pos(end), "planning metrics outside graph placement")
    return {field: metric[field] for field in METRIC_FIELDS}


def routes(rows, pos, mode, plans, acquired, released, placements, version):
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
    prefix = [a for a in acquired if pos(released[id(a)]) < pos(route)]
    require(len(prefix) == int(mode == 2), "physical commit prefix")
    if retreat:
        require(all(fault_pos < pos(r) < pos(route) for r in destroyed), "fallback began before block cleanup")
        if version == 2 and mode == 3:
            require(sorted(a["kind"] for a in final) == [1, 2, 2, 2, 2], "standalone path must have zero physical pools")
            require(all(pos(route) < pos(a) for a in final), "standalone allocation order")
        else:
            require(final and final[0]["kind"] == 0 and sorted(a["kind"] for a in final) ==
                    ([0, 1, 2, 2, 2, 2] if mode == 3 else [0, 2, 2, 2, 2]), "fallback physical allocation count")
            require(fault_pos < pos(final[0]) < pos(route) and all(pos(route) < pos(a) for a in final[1:]),
                    "fallback allocation order")
            if version == 2:
                require(all(pos(r) < pos(final[0]) for r in destroyed), "fallback pool preceded block cleanup")
            if version is not None:
                expected_bytes = 50176 if version == 1 else 64
                require(final[0]["capacity"] == expected_bytes, "fallback pool capacity differs from the frozen matrix")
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


def bindings(rows, t, mode, candidates, requests, plans, owners, final, released, version):
    pos = lambda event: t.position[id(event)]
    g = rows[0]["g"]
    extent = (5, 5, 5, 5, 0, 1)[mode]
    internal = select(rows, "bind", external=0)
    by_object = index(internal, "formal binding object", "obj")
    index(internal, "bound native identity", "res")
    place = index(select(rows, "placement"), "placement", "obj")
    effective = index(select(rows, "effective"), "effective result", "obj")
    formal = index(select(rows, "temp_create", phase=2), "formal creation", "obj")
    discards = index(select(rows, "discard"), "discard", "obj")
    frees = index(select(t.events, "free", ownerg=g), "resource release", "obj")
    require(len(internal) == extent and by_object.keys() == place.keys() == formal.keys() == frees.keys() and
            place.keys() <= candidates.keys(), "formal binding or release coverage")
    require(effective.keys() == place.keys() if version == 2 else not effective, "effective result coverage")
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
        actual_req = r2
        if ident in standalone:
            d, actual_req = discards[ident], requests[obj, 3]
            require(raw["res"] == d["res"] and b["res"] == actual_req["res"] and
                    pos(r2) < pos(d) < pos(alloc) and
                    (pos(alloc) < pos(actual_req) < pos(p) < pos(b) if version == 2 else
                     pos(alloc) < pos(p) < pos(actual_req) < pos(b)) and
                    req_values(r2) == req_values(actual_req) and pos(dealloc) < pos(free),
                    f"{label}: raw discard and standalone reconstruction")
        else:
            require(raw["res"] == b["res"] and pos(free) < pos(dealloc), f"{label}: pool binding lifetime")
        expected = 3 if mode == 3 or mode in (1, 2) and kind == 2 else 2 if mode in (1, 2) else 1
        require(key(p, "path", "reason") == (expected, int(expected == 3)), f"{label}: placement path or reason")
        verify_binding(b, p, actual_req, alloc, label)
        if expected == 1:
            plan = plans[ident]
            require(pos(plan) < pos(alloc) and p["offset"] == plan["offset"] and actual_req["size"] == plan["size"],
                    f"{label}: physical binding differs from virtual plan")
            block = plan["block"]
            require(pools.setdefault(block, id(alloc)) == id(alloc), f"{label}: changed pool allocation")
            require(version != 2 or alloc is final[block], f"{label}: physical block allocation identity")
        if expected == 2:
            require(alloc is final[0], f"{label}: missing single pool identity")
            if version == 2:
                require(p["offset"] == 0 and actual_req["size"] == alloc["capacity"], f"{label}: single pool used range")
        if mode == 5:
            require(pos(b) < pos(fault[0]) < pos(free), f"{label}: binding fault prefix order")

        result = dict(obj=obj, res=b["res"], alloc=alloc["alloc"], heap=b["heap"], base=alloc["base"], offset=p["offset"],
                      size=actual_req["size"], path=expected, first=b["first"], last=b["last"])
        if version == 2:
            observed = effective[ident]
            memory.integers(observed, " ".join(result))
            require(pos(observed) == pos(p) + 1 and max(pos(alloc), pos(r2)) < pos(observed) < pos(b),
                    f"{label}: effective result order")
            require(all(observed[field] == value for field, value in result.items()),
                    f"{label}: effective result differs from native binding")
            result = {field: observed[field] for field in result}
        start = result["base"] + result["offset"]
        regions.append(dict(result, kind=kind, start=start, end=start + result["size"], flags=actual_req["flags"]))

    if version == 2 and mode in (0, 5):
        for ident, plan in plans.items():
            req = requests[ident[0], 1]
            require(final[plan["block"]]["base"] % req["align"] == 0, "main pool base alignment")
    require(len(set(pools.values())) == len(pools) and (mode != 0 or set(pools) == {0, 1}), "distinct main pools")
    for a in final:
        count = sum(owners[id(p)] is a for p in place.values())
        if a["kind"]:
            require(count == 1, "standalone allocation reused or unbound")
        elif version == 2 and mode != 5:
            require(count > 0, "unbound physical pool")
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


def snapshots(samples, graph, slot, failed, regions, final, rollback, g, historical):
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
    # The attempts above remain visible in receipt events and in allocation
    # lifetimes. Only a successful graph owns an effective cycle after rollback.
    attempted = (len(pooled), len(pools), sum(a["capacity"] for a in pools), recycled, 0,
                 expected_groups["vulkan-alias-binding"][3], expected_groups["vulkan-alias-binding"][4])
    if failed and not historical:
        require(not any(v for k, v in cycle.items() if k.startswith("alias")), "failed graph retained alias statistics")
    else:
        require(key(cycle, "aliasBindings", "aliasAllocations", "aliasBytes", "aliasReusedBindings",
                    "aliasUnreferenced", "aliasRequested", "aliasUnknown") == attempted,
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


def verify(data, events, samples, case, baseline, version, historical=False):
    results = witnesses(data, case)
    timeline = Timeline(events, "vulkan")
    begins = select(events, "begin")
    require([e["g"] for e in begins] == [1, 2] and all(e["device"] and e["graph"] and e["gen"] for e in begins) and
            all(e["g"] in (1, 2) for e in events), "two executions on the same device generation")
    require(all(r["ownerg"] == r["g"] for r in events if r["tag"] in ("free", "dealloc")),
            "release graph identity or prior graph still live at recovery")
    pos = lambda event: timeline.position[id(event)]
    if version == 2:
        require(all(pos(e) < pos(begins[1]) for e in events if e["g"] == 1 and
                    e["tag"] in ("end", "retire", "free", "dealloc")), "prior graph still live at recovery")
    acquired, released, owners = allocation_lifetimes(events)
    summary = []
    for g, expected in results:
        try:
            rows = [e for e in events if e["g"] == g]
            begin, end = (one(select(rows, tag), f"graph {tag}") for tag in ("begin", "end"))
            require(rows[0] is begin and key(end, "status", "error", "submits") == expected[:3], "native graph outcome")
            mode = CASES.index(case) if g == 1 else 0
            failed = expected == RECORDING_FAILURE
            metrics = plan_metrics(rows, pos, mode, version, end)
            candidates, requests = verify_requirements(rows, pos)
            plans = index(select(rows, "planned"), "virtual plan object", "obj")
            require(plans.keys() <= candidates.keys(), "unknown plan object")
            gran, final, rollback = routes(rows, pos, mode, plans, [e for e in acquired if e["g"] == g],
                                           released, select(rows, "placement"), version)
            require(all((pos(released[id(a)]) < pos(end)) == failed for a in final), "allocation lifetime at graph outcome")
            regions = bindings(rows, timeline, mode, candidates, requests, plans, owners, final, released, version)
            if failed:
                forbidden = {"submit", "list", "signal", "wait", "publish", "record", "use", "retire", "attachment"}
                require(not any(e["tag"] in forbidden or e["tag"] == "bind" and e["external"] for e in rows),
                        "failed graph issued GPU work or published state")
                operations = None
            else:
                operations = native_operations(rows, timeline, begin, regions, end)
            edges, missing_flags = handoffs(rows, timeline, mode, regions, gran, operations, baseline)
            slot = one(select(rows, "slot"), "placement slot")["slot"]
            stats = snapshots(samples[(g-1)*3:g*3], begin, slot, failed, regions, final, rollback, g, historical)
            summary.append(dict(graph=g, status=expected[0], submissions=expected[2], pixels=expected[3],
                                regions=regions, edges=edges, missingImageAliasFlags=missing_flags,
                                planning=metrics, allocations=final, rollbackAllocations=rollback,
                                rollbackBytes=sum(a["capacity"] for a in rollback), memory=stats))
        except (ValueError, KeyError, TypeError, IndexError) as exc:
            raise ValueError(f"g={g}: {exc}") from exc
    return summary


def negative_controls(data, events, samples, case, baseline, version, historical=False):
    def check(label, reason, change=lambda rows: rows, *, report=samples):
        reject(lambda: verify(data, change(events), report, case, baseline, version, historical), reason)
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
    controls = [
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
    if case in ("virtual", "bind") and not historical:
        import copy
        changed = copy.deepcopy(samples)
        failed_slot = one(select(events, "slot", g=1), "negative-control failed slot")["slot"] + 1
        for sample in changed[1:3]:
            slot = one([c for c in sample["contexts"] if c["slot"] == failed_slot], "failed context")
            slot["current"]["aliasBindings"] = 1
        controls.append(check("failed-cycle", "failed graph retained alias statistics", report=changed))
    if version is not None:
        metric = one(select(events, "plan_metrics", g=1), "negative-control planning metrics")
        for field in METRIC_FIELDS[1:]:
            change = replace(metric, **{field: 1 - metric[field]})
            controls.append(check(f"planning-{field}", "unexpected planning calls", change))
    if version == 2:
        current = one(select(events, "effective", g=2, obj=binding["obj"]), "negative-control effective result")
        previous = select(events, "effective", g=1, obj=binding["obj"])
        if previous and key(previous[0], "res", "alloc") != key(current, "res", "alloc"):
            stale = previous[0]
        else:
            stale = next(e for e in select(events, "effective", g=2) if e is not current)
        controls.extend([
            check("missing-binding", "formal binding or release coverage", lambda rows: [e for e in rows if e is not binding]),
            check("missing-effective", "effective result coverage", lambda rows: [e for e in rows if e is not current]),
            check("stale-effective", "effective result differs", replace(current, res=stale["res"], alloc=stale["alloc"])),
        ])

        if case in ("create", "commit", "standalone"):
            third = select(events, "req", phase=3, g=1)[0]
            result = one(select(events, "effective", obj=third["obj"], g=1), "negative-control publication")

            def publish_early(rows):
                copy = [e for e in rows if e is not third]
                copy.insert(copy.index(result) + 1, third)
                return copy

            controls.append(check("premature-publication", "raw discard and standalone reconstruction", publish_early))

            controls.append(check("missing-phase3", "formal requirement coverage",
                                  lambda rows: [e for e in rows if e is not third]))

        controls.append(check("premature-effective", "effective result order",
                              lambda rows: [place if e is current else current if e is place else e for e in rows]))
        graph = 1 if case == "standalone" else 2
        route = one(select(events, "route", g=graph), "negative-control pool route")
        graph_end = one(select(events, "end", g=graph), "negative-control pool outcome")
        pool_alloc = 1 + max(a["alloc"] for a in select(events, "allocation"))
        pool_heap = 1 + max(a["heap"] for a in select(events, "allocation"))
        stray = dict(allocation, g=graph, alloc=pool_alloc, heap=pool_heap, base=0)
        drop = dict(tag="dealloc", g=graph, ownerg=graph, alloc=pool_alloc)

        def empty_pool(rows):
            copy = list(rows)
            copy.insert(copy.index(graph_end) + 1, drop)
            copy.insert(copy.index(route), stray)
            return copy

        reason = "standalone path must have zero physical pools" if graph == 1 else "main route physical pools"
        controls.append(check("empty-pool", reason, empty_pool))

        middle = samples[4]
        group = next(r for r in middle["groups"] if r["source"] == "vma-alias-pool" and r["purpose"] == "graph")
        charged_twice = [dict(r, allocated=r["allocated"] * 2) if r is group else r for r in middle["groups"]]
        damaged = [*samples[:4], dict(middle, groups=charged_twice), *samples[5:]]
        controls.append(check("duplicate-charge", "vma-alias-pool: graph inventory allocated", report=damaged))
    return controls


def pool_options(events, case, current):
    requests = select(events, "pool_request")
    props = select(events, "pool_property")
    if not current or case not in ("create", "commit"):
        require(not requests and not props, "unexpected mapped pool request")
        return []
    request = one(requests, "mapped pool request")
    positions = {id(e): i for i, e in enumerate(events)}
    pos = lambda e: positions[id(e)]
    route = one(select(events, "route", g=1), "mapped route")
    pool = select(events, "allocation", g=1, kind=0)[-1]
    members = select(events, "placement", g=1, path=2)
    require(request["g"] == 1 and 0 < request["count"] <= 32 and members and
            [r["index"] for r in props] == list(range(request["count"])) and
            all(r["g"] == 1 and pos(r) < pos(request) for r in props) and
            max(pos(e) for e in select(events, "block", g=1, action=0)) < pos(request) <
            pos(pool) < pos(route), "pool request order or property table")
    host = sum(1 << r["index"] for r in props if r["props"] & 2)
    allowed = host
    alignment = 1
    for member in members:
        req = one(select(events, "req", phase=1, g=1, obj=member["obj"]), "mapped pool member")
        allowed &= req["types"]
        alignment = max(alignment, req["align"])
    chosen = 1 << pool["type"]
    require(chosen & allowed and props[pool["type"]]["props"] == pool["props"] and
            key(request, "size", "align", "required", "preferred", "filter", "mapped") ==
            (pool["capacity"], alignment, 2, 1, 0, 1), "mapped pool allocation configuration")

    def check(event):
        require(event["types"] == allowed, "mapped pool lost or added memory types")

    check(request)
    controls = []
    if allowed != chosen:
        reject(lambda: check(dict(request, types=chosen)), "mapped pool lost or added memory types")
        controls.append("lost-retry-type")
    if host != (1 << len(props)) - 1:
        reject(lambda: check(dict(request, types=(1 << len(props)) - 1)), "mapped pool lost or added memory types")
        controls.append("non-visible-type")
    if case == "commit":
        prefix = select(events, "allocation", g=1, kind=0)[0]
        early = [e for e in events if e is not request]
        early.insert(next(i for i, e in enumerate(early) if e is prefix), request)
        reject(lambda: pool_options(early, case, current), "pool request order or property table")
        controls.append("prefix-pool-request")
    return controls


def suite(root, offline, baseline, version=2, pre_retry=False, historical=False):
    if baseline:
        version = None
    require(version in (1, 2) or version is None and (offline or baseline), "legacy evidence is offline only")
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
            graph_results = verify(data, events, raw, case, baseline, version, historical)
            controls = negative_controls(data, events, raw, case, baseline, version, historical)
            controls.extend(pool_options(events, case, version == 2 and not pre_retry))
            value_result = {}
            if not baseline:
                import check_vulkan_placement_values as values

                require(not select(events, "placement_value", g=2), "pure-value probe ran in recovery graph")
                value_result = dict(cases=values.verify(events), rejected=values.negative_controls(events))
                if version == 2:
                    import check_vulkan_pool_values as pools
                    value_result["poolCases"] = pools.verify(events)
            result[case] = dict(run=run, graphs=graph_results, rejected=controls, values=value_result)
            print(f"{case} {'baseline observed' if baseline else 'verified'}", flush=True)
        except (OSError, ValueError, KeyError, TypeError, IndexError) as exc:
            errors[case] = str(exc)
            print(f"{case} failed: {exc}", flush=True)
    if not offline:
        gs.write(root / "summary.json", dict(baseline=baseline, version=version, cases=result, errors=errors))
    require(not errors, "; ".join(f"{case}: {error}" for case, error in errors.items()))
    return result


def guard_suite(root, offline, probes):
    """Controlled placement must fail closed when injection is unavailable."""
    if not offline:
        gs.manifest(root)
    build = gs.read(root / "build.json")
    require(f"CA_SHADER_LIFETIME_PROBES:BOOL={probes}" in build["config"] and
            "CMAKE_BUILD_TYPE:STRING=RelWithDebInfo" in build["config"], "wrong fixture build")
    for case in CASES:
        folder = root / case
        normal = case == "normal"
        trace = probes == "OFF" and not normal
        extra = dict(CASCADED_VK_PLACEMENT=case)
        if not offline:
            try:
                gs.run(folder, "vulkan", TEST, trace=trace, extra=extra)
            except RuntimeError as exc:
                if normal or not str(exc).startswith("process exit 1;"):
                    raise
        cfg = gs.read(folder.with_suffix(".json"))
        args = cfg["args"]
        require(cfg["env"] == dict(CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1", CASCADED_GPU_MEMORY_STATS="1",
                                   CASCADED_GS_TRACE=str(int(trace)), **extra) and
                (cfg["api"], cfg["test"], cfg["timeout"], cfg["limit"]) == ("vulkan", TEST, 180, gs.LIMIT) and
                Path(args[0]).name == "GPUBackendTester.exe" and len(args) == 9 and
                args[1:8] == ["--backend", "vulkan", "--test", TEST, "--headless", "1", "--report"] and
                Path(args[8]).parent.name == case and Path(args[8]).name == "report.json", "guard invocation")
        if normal:
            data, _ = gs.inspect(folder, cfg)
            witnesses(data, case)
            print("normal witnesses verified")
            continue
        report = one(gs.regression.read_report(folder / "report.json"), "guard rejection report")
        require(cfg["exit"] == 1 and cfg["error"].startswith("process exit 1;") and
                key(report, "name", "status", "exit_code", "error") ==
                (TEST, "fail", 1, "TestVulkanPlacement: controlled mode requires lifetime probes and CASCADED_GS_TRACE=1"),
                f"{case}: missing controlled rejection")
        require((folder / "test_output" / (TEST + ".log")).is_file() and not (folder / "sync.trace").exists(),
                f"{case}: missing output or unexpected trace")
        for log in folder.rglob("*.log"):
            text = log.read_text(encoding="utf8", errors="replace")
            require(not re.search(r"CompileAndExecute entry|Execute entry|\[placement(?:-pixels)?\]|Validation Error:|"
                                  r"VUID-[A-Za-z0-9_-]+|DEVICE_(?:LOST|HUNG|REMOVED)|AccessViolationException", text, re.I),
                    f"{case}: unexpected graph execution or validation error in {log}")
        print(f"{case} rejected before execution")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--offline", action="store_true")
    versions = parser.add_mutually_exclusive_group()
    versions.add_argument("--version", type=int, choices=(1, 2), default=2,
                          help="1: instrumented GM-02C; 2: GM-02D (default)")
    versions.add_argument("--legacy", action="store_true", help="reconcile historical GM-02C evidence before planning metrics")
    versions.add_argument("--baseline", action="store_true", help="observe the instrumented pre-fix matrix")
    parser.add_argument("--pre-growth", action="store_true", help="offline only: pre GM-10B failed cycle accounting")
    versions.add_argument("--pre-retry", action="store_true", help="offline interim GM-02D results before type retry")
    versions.add_argument("--guard", choices=("ON", "OFF"), help="verify direct fixture rejection for this build")
    args = parser.parse_args()
    if args.guard:
        guard_suite(args.results, args.offline, args.guard)
        raise SystemExit(0)
    if args.pre_retry and not args.offline:
        parser.error("--pre-retry requires --offline")
    if args.legacy and not args.offline:
        parser.error("--legacy requires --offline")
    if args.pre_growth and not args.offline:
        parser.error("--pre-growth requires --offline")
    suite(args.results, args.offline, args.baseline, None if args.legacy else args.version, args.pre_retry,
          args.offline and (args.pre_growth or args.legacy or args.pre_retry or args.version == 1))
