"""Verify actual per-command D3D12 graph Buffer placement against equal-work isolated controls."""
import argparse
from collections import Counter, defaultdict
import math
from pathlib import Path
import re
import secrets
import struct

import gpu_sync as gs
from buffer_audit_check import segments
from check_graph_allocations import execute
from check_graph_blocks import events
from gpu_sync import one, require, select

TEST = "TestGraphBuffers"
PAGE = 65536
SRV, UAV, VB, IB, COPY = 1, 2, 8, 16, 32
D, K = 1, 2
DENSE = {80: 1000, 256: 1000, 1028: 1000, 124: 257}
TRANSFER = [prefix+str(s) for s in DENSE for prefix in ("copy", "one")] + ["odd"]
BASE = TRANSFER + ["dense", "mixed", "stagger", "dual", "queues", "draw", "badcopy", "badindex"]
PAIRED = [k for k in BASE if not k.startswith(("one", "bad"))]


def workload(name):
    """Logical count/stride and the effective non-copy accesses (usage, queue)."""
    read = [(SRV, D)]
    if name in TRANSFER:
        if name == "odd":
            return [(137, 1, [])]*73
        n = int(name.removeprefix("copy").removeprefix("one"))
        return [(n//4, 4, [])]*DENSE[n] if name.startswith("copy") else [(n*DENSE[n]//4, 4, [])]
    if name == "dense":
        return [(257, 4, read)]*65
    if name == "badcopy":
        return [(19, 4, read)]*3
    if name in ("draw", "badindex"):
        return [(4, 12, [(VB, D)])]*2 + [(8, n, [(IB, D)]) for n in (2, 4)] + [(1, 12, read)]*2
    if name == "stagger":
        return [(5, 12, read*2)] + [(5, s, read) for s in (12, 16, 16)]*2
    if name == "mixed":
        return [(5, s, read) for s in (12, 12, 16, 16)]
    if name == "dual":
        return [(29, 4, read)]*2 + [(29, 4, [(UAV, D), (SRV, D)])]*2
    if name == "queues":
        return ([(31, 4, read)]*2 + [(31, 4, [(SRV, K)])]*2 +
                [(31, 4, [(SRV, D), (SRV, K)])]*2 + [(16388, 4, read)])
    raise ValueError("unknown workload")


def hash_words(values):
    h = 14695981039346656037
    for x in values:
        h = ((h ^ x)*1099511628211) & ((1 << 64)-1)
    return h


def outputs(name, shape):
    def words(i, add=0):
        return [i*100000 + j + 16 + add for j in range(shape[i][0]*shape[i][1]//4)]
    if name == "stagger":
        return [sum((words(i) for i in range(4)), []),
                words(0, 700000) + sum((words(i) for i in range(4, 7)), [])]
    if name == "mixed":
        values = [words(i) for i in range(4)]
        values[0][1:3] = [901, 905]
        values[1][2:4] = [903, 904]
        return [sum(values, [])]
    if name == "dual":
        return [words(0, 101+17), words(1, 103+18)]
    if name == "queues":
        return [words(i, 17+k) for k, i in enumerate((0, 1, 4, 5, 6, 2, 3, 4, 5))]
    if name in ("dense", "badcopy"):
        return [words(i, 17+i) for i in range(len(shape))]
    return []


def uploads(name, shape):
    result = [(i, 0, count*stride) for i, (count, stride, uses) in enumerate(shape)
              if (UAV, D) not in uses]
    if name == "mixed":
        result += [(0, 4, 8), (1, 8, 8), (0, 8, 4)]
    if name == "stagger":
        result.insert(4, result[0])
    return result


def target_count(name, shape, exclusive):
    if exclusive:
        return len(shape)
    if name in ("dual", "stagger"):
        return 3
    if name == "queues":
        return 4  # D, K, D+K, oversized
    if name in ("mixed", "draw", "badindex"):
        return 1
    n, stride, _ = shape[0]
    return math.ceil(len(shape)/max(1, PAGE//(n*stride)))


def check_inputs(data, shape, name, failing):
    objs = select(data, "obj")
    require([e["id"] for e in objs] == list(range(len(shape))) and
            [(e["count"], e["stride"]) for e in objs] == [(n, s) for n, s, _ in shape], "logical inputs")
    by_obj = {e["obj"]: e["id"] for e in objs}
    require(len(by_obj) == len(shape) and all(by_obj), "duplicate logical identities")
    require(len({e["name"] for e in objs}) == len(shape), "logical names")
    if name == "odd":
        require([e["name"] for e in objs] == ["reverse"+str(i) for i in reversed(range(73))], "rename test")
    expected = uploads(name, shape)
    if failing and name == "badcopy":
        expected.append((0, 72, 8))
    copies = select(data, "copy")
    require([e["copy"] for e in copies] == list(range(len(expected))) and
            [(by_obj[e["obj"]], e["offset"], e["size"]) for e in copies] == expected, "logical writes")
    return by_obj


def check_results(data, shape, name):
    hashes = [[len(v), hash_words(v)] for v in outputs(name, shape)]
    out = select(data, "output")
    require([e["output"] for e in out] == list(range(len(hashes))) and
            [[e["words"], e["hash"]] for e in out] == hashes, "full output hashes")
    pixels = select(data, "pixels")
    if name in ("draw", "badindex"):
        row = one(pixels, "image")
        require([row[k] for k in ("pixels", "red", "green", "blue")] == [4096, 2048, 0, 2048],
                "indexed geometry or override")
    else:
        require(not pixels, "unexpected pixels")
    return dict(hashes=hashes, pixels=pixels)


def native_pages(rows, ids, shape, name, exclusive):
    members = select(rows, "gbuffer")
    require(Counter(b["obj"] for b in members) == Counter(ids.keys()), "logical inventory")
    by_id = {ids[b["obj"]]: b for b in members}
    groups = defaultdict(list)
    for i, (count, stride, uses) in enumerate(shape):
        b = by_id[i]
        flags = 0 if (UAV, D) in uses else COPY
        for u, _ in uses:
            flags |= u
        align = math.lcm(stride if flags & SRV else 1, 4 if flags & (VB | IB) else 1)
        require(flags == b["usage"] and (count, stride) == (b["count"], b["stride"]) and
                count*stride == b["size"] <= b["reserved"] and
                b["res"] and b["owner"] and b["heap"] and b["cycle"] and b["va"] and
                b["begin"] % PAGE == 0 and b["end"]-b["begin"] == math.ceil(b["width"]/PAGE)*PAGE and
                0 < b["first"] <= b["last"] and 0 <= b["base"] <= b["width"]-b["reserved"] and
                b["alignment"] == align and b["base"] % align == 0, f"extent, use or alignment {i}")
        groups[b["res"]].append(b)
    require(len(groups) == len({b["owner"] for b in members}) == target_count(name, shape, exclusive),
            "wrong native page count")
    require(len({b["cycle"] for b in members}) == 1, "cross-cycle placement")
    physical = []
    padding = 0
    for group in groups.values():
        head = group[0]
        shared = len(group) > 1
        require(min(b["base"] for b in group) == 0 and
                (head["owner"] not in ids if shared else head["owner"] == head["obj"]), "page owner")
        require(not shared or not exclusive and head["width"] <= PAGE, "shared control or oversized page")
        cursor = 0
        for b in sorted(group, key=lambda item: item["base"]):
            require(all(b[k] == head[k] for k in ("owner", "heap", "begin", "end", "width", "va")),
                    "inconsistent physical identity")
            require(cursor <= b["base"], "overlapping logical slices")
            cursor = b["base"] + b["reserved"]
            if b["usage"] & UAV:
                require(not shared and b["reason"] == 2, "writable target must be independent")
            elif b["size"] > PAGE:
                require(not shared and b["reason"] == 3, "oversized path")
            elif name == "stagger" and ids[b["obj"]] == 0:
                require(not shared and b["reason"] == 4, "late write path")
            elif exclusive:
                require(b["reason"] == 1, "missing exclusive control")
            else:
                require(b["reason"] == (0 if shared else 6), "unexpected exclusion")
            if shared:
                require(b["alignment"] and b["base"] % b["alignment"] == 0, "page alignment")
            else:
                require(b["base"] == 0 and b["width"] == b["size"], "independent range")
        require(cursor == head["width"], "unreported tail")
        padding += head["width"] - sum(b["size"] for b in group)
        physical.append((head["heap"], head["begin"], head["end"], min(b["first"] for b in group),
                         max(b["last"] for b in group), head["res"]))
    # Different native objects can alias only outside each other's lifetime.
    active = []
    for heap, begin, end, first, last, res in sorted(physical):
        active = [a for a in active if a[0] == heap and a[1] > begin]
        require(all(last < lo or hi < first for _, _, lo, hi in active), "live physical overlap")
        active.append((heap, end, first, last))
    if name == "queues" and not exclusive:
        require(all(by_id[i]["res"] == by_id[i+1]["res"] for i in (0, 2, 4)) and
                len({by_id[i]["res"] for i in (0, 2, 4, 6)}) == 4, "reader queue grouping")
    if name == "mixed" and not exclusive:
        require(len(groups) == 1 and len({b["stride"] for b in members}) > 1, "mixed-stride packing")
    if name == "stagger" and not exclusive:
        a, b = by_id[1], by_id[4]
        require(all(by_id[i]["res"] == by_id[start]["res"] for start in (1, 4)
                    for i in range(start, start+3)) and a["res"] != b["res"] and a["last"] < b["first"]
                and a["heap"] == b["heap"] and a["begin"] == b["begin"], "missing staggered heap alias")
    return by_id, groups, padding


def copies(t, rows, name, shape, ids, by_id, cycle):
    actual = select(rows, "gcopy")
    expected = uploads(name, shape)
    require(len(actual) == len(expected), "copy coverage")
    incoming = defaultdict(list)
    for e in actual:
        i = ids[e["obj"]]
        b = by_id[i]
        require(e["res"] == b["res"] and t.command(e)["q"] == D, "copy destination identity")
        incoming[i].append(e)
    require(Counter((ids[e["obj"]], e["offset"]-by_id[ids[e["obj"]]]["base"], e["size"]) for e in actual)
            == Counter(expected), "absolute copy addresses")
    for i, ops in incoming.items():
        ops.sort(key=lambda e: (e["batch"], e["serial"]))
        require([(op["offset"]-by_id[i]["base"], op["size"]) for op in ops] ==
                [(off, size) for j, off, size in expected if i == j], "same-object copy order")
        for prior, op in zip(ops, ops[1:]):
            require(t.before(prior, op), "unordered repeated copy")
            if prior["batch"] == op["batch"] and max(prior["offset"], op["offset"]) < min(prior["offset"]+prior["size"], op["offset"]+op["size"]):
                require(any(t.before(prior, b) and t.before(b, op) and b["src"] & 512 and b["dst"] & 512
                            for b in select(rows, "barrier", res=op["res"], kind=1, before=1024, after=1024)),
                        "missing overlapping copy barrier")
    stages = select(rows, "cstage")
    constants = select(rows, "cbcopy")
    required = Counter((op["src"], op["srcOffset"], op["size"]) for op in actual)
    required.update((op["src"], op["offset"], op["size"]) for op in constants)
    require(Counter((s["res"], s["offset"], s["size"]) for s in stages) == required and
            len(stages) == cycle["requests"] and sum(e["size"] for e in stages) == cycle["payload"],
            "actual source allocations")
    tails = defaultdict(int)
    for s in stages:
        require(s["res"] and tails[s["res"]] == s["offset"] and
                0 < s["size"] <= s["capacity"]-s["offset"], "source slice")
        tails[s["res"]] += s["size"]
    temporary = [s for s in stages if s["temporary"]]
    retained = [s for s in stages if not s["temporary"]]
    require(len(temporary) == cycle["temporaryRequests"] and
            sum(s["size"] for s in temporary) == cycle["temporaryRequested"] and
            sum(s["bytes"] for s in temporary if s["created"]) == cycle["temporaryBytes"] and
            len({s["res"] for s in retained}) == cycle["pagesUsed"] and
            sum(s["created"] for s in retained) == cycle["createdPages"], "staging ledger")
    return incoming


def views(rows, shape, by_id):
    expected = {(b["obj"], int(u == SRV)) for b in by_id.values()
                for u in (SRV, UAV) if b["usage"] & u}
    seen = set()
    srcs, dests = {}, set()
    for view in select(rows, "gbview"):
        obj, srv, src, dst = (view[k] for k in ("obj", "srv", "source", "dest"))
        b = one([m for m in by_id.values() if m["obj"] == obj], "logical view")
        require(view["res"] == b["res"] and src and dst and dst not in dests and
                srcs.setdefault(src, (obj, srv)) == (obj, srv), "descriptor ownership")
        dests.add(dst)
        seen.add((obj, srv))
        if srv:
            real = one(select(rows, "pool_srv", handle=src, res=b["res"]), "actual SRV")
            require(real["first"]*b["stride"] == b["base"] and real["count"] == b["count"] and
                    real["stride"] == b["stride"] and real["serial"] < view["serial"], "incorrect SRV slice")
    require(seen == expected, "missing or unexpected views")
    for tag, usage in (("gvbv", VB), ("gibv", IB)):
        actual = select(rows, tag)
        expected_views = {by_id[i]["obj"] for i, (_, _, uses) in enumerate(shape) if (usage, D) in uses}
        require(Counter(v["obj"] for v in actual) == Counter(expected_views), "input-assembler view coverage")
        for v in actual:
            b = one([m for m in by_id.values() if m["obj"] == v["obj"]], "logical IA input")
            shift = b["stride"] if usage == IB else 0
            require(v["res"] == b["res"] and v["stride"] == b["stride"] and
                    v["addr"] == b["va"] + b["base"] + shift and v["size"] == b["size"] - shift,
                    "incorrect IA address")
            if usage == IB:
                require((v["start"], v["count"]) == (1, 6) and
                        (v["start"] + v["count"])*v["stride"] <= v["size"], "index bounds")
            else:
                require(v["slot"] == 0, "vertex slot")


def usage(t, rows, shape, name, ids, by_id, incoming):
    all_binds = select(rows, "bind", kind=1, internal=1)
    constants = {e["res"] for e in select(rows, "cbcopy")}
    require(not constants.intersection(b["res"] for b in by_id.values()), "shared constant native")
    binds = [b for b in all_binds if b["res"] not in constants]
    require(Counter((b["obj"], b["usage"], t.command(b)["q"]) for b in binds if b["usage"] != COPY) ==
            Counter((by_id[i]["obj"], u, q) for i, (_, _, uses) in enumerate(shape) for u, q in uses),
            "effective command bindings")
    keys = ("obj", "res", "cmd", "batch", "offset", "size")
    require(Counter(tuple(b[k] for k in keys) for b in binds if b["usage"] == COPY) ==
            Counter(tuple(c[k] for k in keys) for c in select(rows, "gcopy")), "copy bind mismatch")
    batches = defaultdict(set)
    per_cmd = defaultdict(list)
    for e in binds:
        i = ids[e["obj"]]
        b = by_id[i]
        batches[i].add(e["batch"])
        require(all(e[k] == b[k] for k in ("res", "begin", "end", "cycle", "heap")) and
                e["write"] == int(e["usage"] in (COPY, UAV)), "physical binding mismatch")
        if e["usage"] != COPY:
            shift = b["stride"] if e["usage"] == IB else 0
            require((e["offset"], e["size"]) == (b["base"] + shift, b["size"] - shift),
                    "logical view extent")
            require(all(t.before(c, e) if c["batch"] < e["batch"] else t.before(e, c)
                        for c in incoming[i]), "missing upload dependency")
            per_cmd[e["cmd"]].append(e)
    for i, b in by_id.items():
        require((min(batches[i]), max(batches[i])) == (b["first"], b["last"]), "logical lifetime")
    ops = [e for e in rows if e["tag"] in ("dispatch", "draw")]
    ops.sort(key=lambda e: (e["batch"], e["pass"], e["seq"]))
    expected_count = len(shape) if name in ("badcopy", "dense") else {
        "mixed": 1, "stagger": 2, "queues": 9, "dual": 3, "draw": 2, "badindex": 2}.get(name, 0)
    require(len(ops) == expected_count and len(select(rows, "draw")) ==
            (2 if name in ("draw", "badindex") else 0), "effective command count")
    groups = []
    for op in ops:
        t.command(op)
        args = [b for b in per_cmd[op["cmd"]] if t.before(b, op)]
        per_cmd[op["cmd"]] = [b for b in per_cmd[op["cmd"]] if not t.before(b, op)]
        require(args and all(b["batch"] == op["batch"] for b in args), "unbound command")
        for a in args:
            if a["write"]:
                require(all(a is b or a["res"] != b["res"] for b in args), "command write alias")
            if a["usage"] in (IB, VB):
                tag = "gibv" if a["usage"] == IB else "gvbv"
                view = one(select(rows, tag, obj=a["obj"], cmd=a["cmd"], batch=a["batch"]), "bound IA view")
                require(t.before(a, view) and t.before(view, op), "IA command order")
        groups.append(sorted((ids[b["obj"]], b["usage"]) for b in args))
    require(not any(per_cmd.values()), "unused shader bindings")
    if name == "dual":
        require(groups == [[(0, SRV), (1, SRV), (2, UAV), (3, UAV)], [(2, SRV)], [(3, SRV)]],
                "dual command overrides")
        for i in (2, 3):
            writer = one(select(binds, "bind", usage=UAV, obj=by_id[i]["obj"]), "UAV writer")
            reader = one(select(binds, "bind", usage=SRV, obj=by_id[i]["obj"]), "UAV consumer")
            require(t.before(writer, reader), "missing UAV dependency")
    elif name == "stagger":
        require(groups == [[(i, SRV) for i in phase] for phase in ((0,1,2,3), (0,4,5,6))] and
                t.before(incoming[0][0], ops[0]) and t.before(ops[0], incoming[0][1]) and
                t.before(incoming[0][1], ops[1]), "missing staggered read/write")
    elif name in ("draw", "badindex"):
        require(groups == [[(i, VB), (i+2, IB), (i+4, SRV)] for i in range(2)], "draw override")
    elif name in ("dense", "badcopy", "queues"):
        require(all(len(group) == 1 for group in groups), "dispatch override")
    return binds


def barriers(t, rows, groups, binds):
    bars = select(rows, "barrier", kind=1)
    for res, members in groups.items():
        width = members[0]["width"]
        history = [b for b in binds if b["res"] == res]
        edges = [b for b in bars if b["res"] == res]
        require(edges and all(b["offset"] == 0 and b["size"] in (width, (1 << 64)-1) for b in edges),
                "missing whole-buffer barrier")
        copies = select(history, "bind", usage=COPY)
        if not copies:
            write = one(select(history, "bind", usage=UAV), "UAV writer")
            read = one(select(history, "bind", usage=SRV), "UAV reader")
            require(any(e["after"] == 16 and t.before(e, write) for e in edges)
                    and any(e["before"] == 16 and e["after"] == 128 and t.before(write, e)
                            and t.before(e, read) for e in edges), "missing UAV access or visibility")
            continue
        entries = [b for b in edges if b["after"] == 1024 and b["before"] != 1024]
        batches = sorted({b["batch"] for b in copies})
        require(len(entries) == len(batches), "copy acquisitions")
        for batch in batches:
            require(any(e["dst"] & 512 and all(t.before(e, c) for c in copies if c["batch"] == batch)
                        and all(t.before(b, e) for b in history if b["batch"] < batch)
                        for e in entries), "late copy acquisition")
        require(len(select(edges, "barrier", before=1024, after=1024)) <= len(copies)-len(members),
                "unneeded write barriers between independent slices")
        for read in (b for b in history if not b["write"]):
            mask = {SRV: 128, VB: 1, IB: 4}[read["usage"]]
            require(any(e["after"] & mask and t.before(e, read)
                        and all(t.before(c, e) for c in copies if c["batch"] < read["batch"])
                        for e in edges), "missing page read acquisition")
    return len([b for b in bars if b["res"] in groups])


def topology(t, rows, ids):
    """Normalize the producer prefix covered by each wait, independent of native addresses."""
    labels = defaultdict(list)
    for e in rows:
        if e["tag"] in ("gcopy", "dispatch", "draw"):
            labels[e["cmd"]].append([e["tag"], e["batch"], ids[e["obj"]] if "obj" in e else e["pass"]])
        elif e["tag"] == "cbcopy":
            labels[e["cmd"]].append(["cbcopy", e["batch"], e["size"]])
    cursors = defaultdict(int)
    lists = defaultdict(int)
    positions = {}
    waits = []
    work = []
    submits = []
    last_submit = None
    for event in rows:
        if event["tag"] == "list":
            queue = event["q"]
            commands = labels[event["cmd"]]
            if event["submit"] != last_submit:
                submits.append([queue, len(work)])
                last_submit = event["submit"]
            lists[queue] += 1
            positions[event["cmd"]] = [len(submits), event["order"], lists[queue]]
            cursors[queue] += len(commands)
            work.extend([[queue, *op] for op in commands])
        if event["tag"] == "wait":
            queue = event["q"]
            require(event["ok"] and not event["timeline"], "unexpected queue wait")
            covered = [t.commands[key] for key in t.covers[id(event)] if key[0] == event["g"]]
            producers = [c for c in covered if c["q"] != queue]
            require(producers and len({c["q"] for c in producers}) == 1, "missing queue producer")
            waits.append([queue, len(submits), lists[queue], cursors[queue], producers[0]["q"],
                          max(positions[c["cmd"]] for c in producers),
                          sum(len(labels[c["cmd"]]) for c in producers)])
    return dict(waits=waits, work=work, submits=submits)


def verify_trace(t, g, ids, shape, name, exclusive, cycle, outcome):
    rows = [e for e in t.events if e["g"] == g]
    by_id, groups, padding = native_pages(rows, ids, shape, name, exclusive)
    incoming = copies(t, rows, name, shape, ids, by_id, cycle)
    views(rows, shape, by_id)
    binds = usage(t, rows, shape, name, ids, by_id, incoming)
    nbarriers = barriers(t, rows, groups, binds)
    require(len({e["submit"] for e in select(rows, "list")}) == outcome["submits"], "submission count")
    require(not any(e.get("res") in groups for e in select(rows, "publish")), "temporary history published")
    pages = [group[0] for group in groups.values()]
    target = sum(b["end"] - b["begin"] for b in pages)
    requested = sum(b["width"] for b in pages)
    constants = {b["res"]: b["width"] for b in select(rows, "cbcopy")}
    require(requested == sum(n*s for n, s, _ in shape) + padding and
            requested + sum(constants.values()) == cycle["aliasRequested"] and
            len(groups) + len(constants) == cycle["aliasBindings"], "physical storage conservation")
    # D1 uses one ordinary-alignment buffer block. Include constant pages
    # and holes, and reject a hidden allocation retry in either control.
    block = one(select(rows, "gphysical"), "physical attempts")
    spans = {}
    for e in select(rows, "bind", kind=1, internal=1):
        span = e["begin"], e["end"]
        size = constants.get(e["res"]) or groups[e["res"]][0]["width"]
        require(e["heap"] == block["heap"] and e["cycle"] == block["cycle"] and
                span == spans.setdefault(e["res"], span) and span[0] >= block["base"] and
                span[0] % PAGE == 0 and span[1]-span[0] == math.ceil(size/PAGE)*PAGE, "block member")
    require(set(spans) == set(constants) | set(groups) and block["align"] == PAGE and
            min(s[0] for s in spans.values()) == block["base"] and
            max(s[1] for s in spans.values())-block["base"] == block["peak"] ==
            block["bytes"] == cycle["aliasBytes"], "physical target bytes")
    occupied = {(b["heap"], offset) for b in pages for offset in range(b["begin"], b["end"], PAGE)}
    live = Counter()
    for group in groups.values():
        size = group[0]["end"] - group[0]["begin"]
        live[min(b["first"] for b in group)] += size
        live[max(b["last"] for b in group)+1] -= size
    peak = current = 0
    for batch in sorted(live):
        current += live[batch]
        peak = max(peak, current)
    require(peak <= len(occupied)*PAGE <= cycle["aliasBytes"], "unaccounted target")
    if name == "stagger" and not exclusive:
        prior, _ = select(rows, "dispatch")
        nxt = one(select(rows, "barrier", kind=1, res=by_id[4]["res"], after=1024), "alias entry")
        require(t.before(prior, nxt) and (t.command(prior)["submit"] != t.command(nxt)["submit"] or
                any(t.before(prior, b) and t.before(b, nxt) and b["src"] & 1 and b["dst"] & 1
                    for b in select(rows, "barrier", kind=0))), "missing alias handoff")
    return dict(objects=len(shape), pages=len(groups), padding=padding, alignedBytes=target,
                occupied=requested, alignedPeak=peak, tail=target-requested, touchedBytes=len(occupied)*PAGE,
                barriers=nbarriers, totalBarriers=len(select(rows, "barrier")),
                copies=len(select(rows, "gcopy")), **topology(t, rows, ids))


def source_bytes(name, shape):
    if name in ("draw", "badindex"):
        return (struct.pack("<24f", -1,-1,.5, 0,-1,.5, -1,1,.5, 0,1,.5, 0,-1,.5, 1,-1,.5, 0,1,.5, 1,1,.5)
                + struct.pack("<8H8I6f", 2,1,0,1,2,2,1,3, 1,3,0,1,3,0,3,2, 1,0,0,0,0,1))
    if name == "odd":
        return bytes((i*31+j+7) & 255 for i in range(73) for j in range(137))
    if name.startswith("one"):
        return source_bytes("copy"+name[3:], workload("copy"+name[3:]))
    result = bytearray()
    for k, (i, offset, size) in enumerate(uploads(name, shape)):
        if offset:
            result.extend([struct.pack("<2I", 901, 902), struct.pack("<2I", 903, 904),
                           struct.pack("<I", 905)][k-4])
        else:
            index = 7 if name == "stagger" and k == 4 else i
            start = index*100000+16
            result.extend(struct.pack("<"+str(size//4)+"I", *range(start, start+size//4)))
    return result


def controls(t, g, ids, shape, name, cycle, outcome):
    rejected = []

    def reject(event, expected_failure, **change):
        modified = list(t.events)
        index = t.position[id(event)]
        if change:
            modified[index] = dict(event, **change)
        else:
            modified.pop(index)
        gs.reject(lambda: verify_trace(gs.Timeline(modified, "d3d12"), g, ids, shape, name, False,
                                       cycle, outcome), expected_failure)
        rejected.append(expected_failure)

    if name == "mixed":
        member = next(b for b in select(t.events, "gbuffer", g=g) if b["base"])
        reject(member, "logical inventory")
        reject(member, "unexpected exclusion", reason=3)
        # Move one complete slice over its predecessor without changing its native address.
        reject(member, "overlapping logical slices", base=0)
        op = next(b for b in select(t.events, "gcopy", g=g) if b["offset"])
        reject(op, "absolute copy addresses", offset=0)
        view = next(v for v in select(t.events, "pool_srv", g=g) if v["first"] and v["res"] == member["res"])
        reject(view, "incorrect SRV slice", first=0)
    if name == "dual":
        reject(select(t.events, "bind", g=g, usage=UAV, internal=1)[0], "effective command bindings")
        gs.reject(lambda: verify_trace(t, g, ids, shape, name, False,
                                       dict(cycle, aliasBytes=cycle["aliasBytes"]-PAGE), outcome),
                  "physical target bytes")
        rejected.append("physical target bytes")
        reject(one(select(t.events, "gphysical", g=g), "block"), "physical target bytes",
               bytes=cycle["aliasBytes"]+PAGE)
    if name == "draw":
        reject(select(t.events, "gibv", g=g)[0], "incorrect IA address", addr=0)
        reject(select(t.events, "gvbv", g=g)[0], "incorrect IA address", addr=0)
    return rejected


def capture(root, name, exclusive, fault, probes, offline):
    folder = root / (name + ("-exclusive" if exclusive else "-packed") + ("-"+fault if fault else ""))
    options = dict(CA_GRAPH_BUFFER_CASE=name, CA_GRAPH_BUFFER_EXCLUSIVE=str(int(exclusive)),
                   CA_GRAPH_BUFFER_FAULT=fault, CA_CONSTANT_EXCLUSIVE="0", CA_CONSTANT_FAULT="")
    if not offline:
        if probes:
            options.update(CASCADED_GS_SEGMENTS=str(1 + secrets.randbelow(1 << 60)))
        execute(folder, TEST, "d3d12", **options)
    config = gs.read(folder/"config.json")
    if probes:
        run_id = int(config["env"]["CASCADED_GS_SEGMENTS"])
        require(0 < run_id <= 1 << 60, "trace run identity")
        options.setdefault("CASCADED_GS_SEGMENTS", str(run_id))
    require(config["args"][1:] == ["--backend", "d3d12", "--test", TEST, "--headless", "1",
                                   "--report", "report.json"] and
            config["sha256"] == gs.read(root/"build.json")["binaries"] and
            config["env"] == dict(options, CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1",
                                  CASCADED_GPU_MEMORY_STATS="1", CASCADED_GPU_MEMORY_BACKEND="d3d12",
                                  CASCADED_GPU_MEMORY_RUN=folder.name), "capture identity")
    gs.regression.check_report(folder/"report.json", [TEST])
    log = folder/f"test_output/{TEST}.log"
    for path in [folder/"stdout.log", folder/"stderr.log", folder/"validation.log", log]:
        content = path.read_text(encoding="utf8", errors="replace")
        require(not re.search(r"D3D12 (?:ERROR|CORRUPTION)|DEVICE_(?:HUNG|REMOVED|LOST)|"
                              r"AccessViolationException|Validation Error|VUID-", content, re.I), f"failure in {path}")
    timeline = None
    if probes:
        header = (folder/"sync.0001.trace").read_text(encoding="ascii").splitlines()[0]
        pool, generation = map(int, re.search(r"pool=(\d+) gen=(\d+)", header).groups())
        timeline = gs.Timeline(segments(folder, run_id, pool, generation), "d3d12")
    else:
        require(not list(folder.glob("sync.*")), "probe in ordinary run")
    return events(log.read_text(encoding="utf8", errors="replace"), "[buf-test] "), timeline


def rejected_range(rows, ids, shape, name):
    members, groups, _ = native_pages(rows, ids, shape, name, False)
    copies = select(rows, "gcopy")
    if name == "badcopy":
        b = members[0]
        bad = one(select(rows, "gbounds"), "copy rejection")
        require((bad["res"], bad["base"], bad["offset"], bad["size"]) ==
                (b["res"], b["base"], 72, 8), "bad copy input")
        end = b["base"] + bad["offset"] + bad["size"]
        require([(ids[c["obj"]], c["res"], c["offset"], c["size"]) for c in copies] ==
                [(i, m["res"], m["base"], m["size"]) for i, m in sorted(members.items())] and
                copies[-1]["serial"] < bad["serial"], "recorded copy prefix")
    else:
        b = members[3]
        bad = one(select(rows, "gindexbounds"), "index rejection")
        require(not copies and not select(rows, "draw") and
                (bad["obj"], bad["offset"], bad["stride"], bad["start"], bad["count"]) ==
                (b["obj"], 4, 4, 2, 6), "bad index input")
        end = b["base"] + bad["offset"] + bad["stride"] * (bad["start"] + bad["count"])
    require(b["base"] + b["size"] < end <= b["width"] and
            any(m["base"] <= end-4 and end <= m["base"] + m["size"] and m != b
                for m in groups[b["res"]]), "missing logical overrun into neighbor")


def run(root, name, probes, offline, exclusive=False, fault=""):
    print(name, "exclusive" if exclusive else "packed", fault, flush=True)
    data, t = capture(root, name, exclusive, fault, probes, offline)
    retry = bool(fault) or name.startswith("bad")
    adapter = one(select(data, "case"), "adapter")
    require(adapter["case"] == name and adapter["vendor"] and adapter["luid"], "wrong case or adapter")
    summary = dict(device=[adapter[key] for key in ("vendor", "device", "luid")])
    start = [i for i, e in enumerate(data) if e["tag"] == "begin"]
    require(len(start) == 1+retry and start[0] == 1 and data[0] == adapter, "graph inventory")
    if probes:
        graphs = [e["g"] for e in select(t.events, "begin")]
        require(len(graphs) == len(start) == len(set(graphs)), "trace executions")
        require([(e["g"], e["kind"]) for e in select(t.events, "gbfault")] ==
                ([(graphs[0], {"overlap": 1, "aliaswrite": 2}[fault])] if fault else []), "fault evidence")
    shape = workload(name)
    raw = source_bytes(name, shape)
    start.append(len(data))
    for k, (begin, end) in enumerate(zip(start, start[1:])):
        failed = retry and not k
        section = data[begin:end]
        require(section[0] == dict(tag="begin", begin=k, fault=int(failed)) and
                section[-1] == dict(tag="end", end=k, fault=int(failed)) and
                len(select(section, "end")) == 1, "iteration")
        ids = check_inputs(section, shape, name, failed)
        src = raw + struct.pack("<2I", 91, 92) if failed and name == "badcopy" else raw
        require(one(select(section, "uploadBytes"), "upload fingerprint") ==
                dict(tag="uploadBytes", uploadBytes=len(src), uploadHash=hash_words(src)), "input payload")
        outcome = one(select(section, "status"), "status")
        if probes:
            g = graphs[k]
            rows = [e for e in t.events if e["g"] == g]
            result = one(select(rows, "end"), "trace outcome")
            require(all(result[key] == outcome[key] for key in ("status", "error")), "trace outcome mismatch")
        if failed:
            status, error = (2, 8) if fault else (5, 10)
            require(outcome == dict(tag="status", status=status, error=error, submits=0, mask=0, signaled=0,
                                    completed=0, points=0, present=0) and
                    not any(e["tag"] in ("output", "pixels", "complete") for e in section), "bad rejection")
            if probes:
                require(not any(e["tag"] in ("list", "wait", "signal", "publish") for e in rows)
                        and not result["direct"] and not result["compute"], "submitted failed graph")
                if not fault:
                    rejected_range(rows, ids, shape, name)
            summary.update(failure=outcome, failureCosts=select(section, "slot"))
            continue
        mask = (D | K) if name == "queues" else D
        require(outcome["status"] == 3 and outcome["error"] == outcome["present"] == 0 and
                outcome["mask"] == outcome["signaled"] == mask and outcome["points"] == 1 and outcome["submits"] and
                one(select(section, "complete"), "completion")["complete"] == 1, "submission")
        c = one(select(section, "slot"), "memory")
        pages = target_count(name, shape, exclusive)
        require(c["slot"] and c["sequence"] and c["allocated"] == c["capacity"] + c["temporaryBytes"]
                and 0 < c["aliasBytes"] <= c["aliasVirtualBytes"] and c["aliasAllocations"] == 1
                and c["pagesUsed"] == c["createdPages"] + c["reusedPages"] <= c["pages"] and
                c["capacity"] == PAGE*c["pages"], "memory conservation")
        num_constants = dict(dense=65, badcopy=3, dual=2, queues=9).get(name, 0)
        require(c["requests"] == len(uploads(name, shape)) + num_constants and
                c["payload"] == len(raw) + num_constants*4 and
                c["payload"] == c["occupied"] + c["temporaryRequested"], "upload accounting")
        if not num_constants:
            require(c["aliasBindings"] == pages, "actual page count")
        if name in TRANSFER:
            require(c["aliasRequested"] == len(raw) and
                    c["aliasBytes"] == max(pages, math.ceil(len(raw)/PAGE))*PAGE, "transfer target bytes")
        summary.update(outcome=outcome, memory=c, uploadHash=hash_words(raw), uploadBytes=len(raw),
                       **check_results(section, shape, name))
        if probes:
            require(result["direct"] and bool(result["compute"]) == bool(mask & K), "queue points")
            summary["trace"] = verify_trace(t, g, ids, shape, name, exclusive, c, outcome)
            if not exclusive and not fault:
                summary["rejected"] = controls(t, g, ids, shape, name, c, outcome)
        print("    ", c["aliasBindings"], "bindings,", c["aliasBytes"], "target,", c["allocated"], "staging",
              flush=True)
    return summary


def compare(current, old):
    require(all(current[k] == old[k] for k in ("device", "hashes", "pixels", "uploadHash", "uploadBytes")),
            "different workload")
    a, b = current["trace"], old["trace"]
    require(current["outcome"]["submits"] == old["outcome"]["submits"] and
            all(a[k] == b[k] for k in ("work", "waits", "submits", "objects", "copies")),
            "different submission topology")
    require(a["pages"] < b["pages"] and a["alignedPeak"] < b["alignedPeak"] and
            a["barriers"] <= b["barriers"], "missing packing or extra page barriers")
    x, y = current["memory"], old["memory"]
    require(x["aliasBytes"] < y["aliasBytes"] and
            all(x[k] == y[k] for k in ("allocated", "allocations", "requests", "payload", "temporaryBytes",
                                      "temporaryRequests", "temporaryRequested")), "allocation cost")


def suite(root, probes, offline):
    if not offline:
        gs.manifest(root)
    require(("CA_SHADER_LIFETIME_PROBES:BOOL=" + ("ON" if probes else "OFF")) in
            gs.read(root/"build.json")["config"], "wrong configuration")
    result = {}
    for name in BASE:
        current = result[name] = run(root, name, probes, offline)
        if probes and name in PAIRED:
            old = result[name+"-exclusive"] = run(root, name, probes, offline, exclusive=True)
            compare(current, old)
        if name.startswith("one"):
            split = result["copy"+name[3:]]
            require(all(current[k] == split[k] for k in ("device", "uploadBytes", "uploadHash")),
                    "single-object reference payload")
        if not offline:
            gs.write(root/"summary.json", result)
    if probes:
        for fault in ("overlap", "aliaswrite"):
            result[fault] = run(root, "dual", True, offline, fault=fault)
    require(len({tuple(v["device"]) for v in result.values()}) == 1, "device changed")
    if offline:
        require(gs.read(root/"summary.json") == result, "summary differs")
    else:
        gs.write(root/"summary.json", result)
    print("verified", len(result), "isolated D3D12 graph buffer workloads")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--probes", action="store_true")
    parser.add_argument("--offline", action="store_true")
    args = parser.parse_args()
    suite(args.results.resolve(), args.probes, args.offline)
