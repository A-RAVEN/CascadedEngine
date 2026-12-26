"""Reconstruct GM-09 execution from caller, native submission and allocation receipts."""
import hashlib
import math
import struct
from collections import Counter, defaultdict

import gpu_sync as gs
import buffer_workloads as w
import gpu_pool_placement as pool
from gpu_sync import require, one, select
from check_d3d12_physical_buffers import DIRECT, COMPUTE, COPY, UAV, SRV


def segments(folder, run, instance, generation):
    files = sorted(folder.glob("sync.*.trace"))
    require(0 < len(files) <= w.BUDGET["traceParts"], "segment inventory")
    body = []
    for p, path in enumerate(files, 1):
        lines = path.read_text(encoding="ascii").splitlines()
        first = len(body)+1
        require(path.name == f"sync.{p:04}.trace" and len(lines) > 2 and
                lines[0] == f"segment v=2 run={run} pool={instance} gen={generation} part={p} first={first}",
                f"segment header {p}")
        size = len(lines)-2
        require(size <= w.BUDGET["partEvents"] and (p == len(files) or size == w.BUDGET["partEvents"]),
                f"segment size {p}")
        body.extend(lines[1:-1])
        require(lines[-1] == f"seal last={len(body)} count={size}", f"segment seal {p}")
    require((folder/"sync.end").read_text().splitlines() ==
            [f"end run={run} parts={len(files)} count={len(body)} lost=0"], "segment end")
    events = gs.decode("\n".join(body+[f"close v=1 count={len(body)} lost=0"]))
    for i, e in enumerate(events, 1):
        require(e["serial"] == i, f"segment serial {i}")
    return events


def caller(folder, t):
    header, *data = (folder/"replay.txt").read_text().splitlines()
    require(header == f"{w.digest(t)} {len(data)} 1000000000" and len(data) == len(t["steps"]), "replay identity")
    records = []
    for i, line in enumerate(data):
        index, op, *args = line.split()
        obj, a, b, c, start, end, handle, d, q, count, internal, elapsed = map(int, args)
        require(i == int(index) and [op, obj, a, b, c] == t["steps"][i], f"workload step {i}")
        require(end-start == elapsed and elapsed >= internal >= 0 and start > 0 and
                (not records or start >= records[-1]["end"]), f"clock step {i}")
        records.append(dict(i=i, op=op, id=obj, a=a, b=b, c=c, start=start, end=end, handle=handle,
                            d=d, q=q, count=count, internal=internal, elapsed=elapsed))
    return records


def storage(folder, run, constrained, count):
    header, *lines = (folder/"storage.txt").read_text().splitlines()
    token, instance, generation, n, lost, groups, setup, overhead = map(int, header.split())
    require(token == run and instance and generation and not lost and groups == (count if constrained else 0)
            and n == len(lines)-1 and lines.pop() == f"end {run}", "storage inventory")
    receipts = []
    for line in lines:
        tag, *values, reason = line.split()
        require(tag in ("alloc", "free", "return", "release") and len(values) == 14, "storage receipt")
        keys = "time request page slice offset size reserved allocated heap base res obj group ns".split()
        receipts.append(dict(zip(keys, map(int, values)), tag=tag, reason=reason))
    return instance, generation, setup, overhead, receipts


def gaps(page):
    end = 0
    for row in sorted(page.values(), key=lambda x: x["offset"]):
        start = row["offset"]
        require(start >= end, "overlapping reservations")
        if start > end:
            yield end, start
        end = start + row["reserved"]
    limit = pool.CAPACITY - pool.CAPACITY % next(iter(page.values()))["unit"]
    require(end <= limit, "page overflow")
    if end < limit:
        yield end, limit


def space(pages, stride):
    sizes, largest, aligned = [], 0, 0
    for page in pages:
        size = 0
        for start, end in gaps(page):
            size += end-start
            largest = max(largest, end-start)
            aligned = max(aligned, end-start-(-start % stride))
        sizes.append(size)
    return sum(sizes), max(sizes, default=0), largest, aligned//stride*stride


def growth(stats, size):
    return next((key for key, value in zip(("insufficient", "across", "holes", "alignment"), stats)
                 if value < size), "fits")


def classify(route, t, obj, n):
    heat, life = t["roles"][str(obj)]
    require(heat in (0, 1) and life in (0, 1), "invalid role")
    if route == "heat":
        return heat
    if route == "life":
        return life
    return math.ceil(math.log2(n)) if route == "size" else 0


def page_stats(pages, owned, roles):
    out = Counter(pages=len(pages))
    groups = Counter()
    for page in pages.values():
        head = next(iter(page.values()))
        groups[head["group"]] += 1
        tail = pool.CAPACITY % head["unit"]
        holes = [b-a for a,b in gaps(page)]
        alive = sum(r["size"] for r in page.values() if r["id"] in owned)
        pending = sum(r["size"] for r in page.values()) - alive
        pad = sum(r["reserved"]-r["size"] for r in page.values())
        require(alive+pending+pad+tail+sum(holes) == pool.CAPACITY, "capacity conservation")
        out.update(dict(active=alive, retained=pending, padding=pad, free=sum(holes), tail=tail,
                        longOnly=int(all(roles[str(r["id"])][1] for r in page.values()))))
        out["largest"] = max(out["largest"], max(holes, default=0))
        out["external"] += sum(holes)-max(holes, default=0)
    return dict(out, groups=dict(groups))

def placement(t, route, records, receipts, native, samples):
    creations = [r for r in records if r["op"] == "new"]
    pool_rows = select(native, "pool_buffer")
    requests = select(native, "pool_request")
    pooled_free = select(native, "pool_free")
    counts, costs, reasons = Counter(), Counter(), Counter()
    growths, states, normalized, returns = [], [], [], {}
    physical, pages, seen, allocations = {}, {}, set(), {}
    owned, active_slices, outstanding = set(), {}, set()
    earliest = {r["id"]: r["start"] for r in records if r["op"] == "drop"}
    peak = current = dedicated = dedicated_peak = 0
    cursor = free_index = sample = 0
    closed, release_rows, final_slices = [], [], {}
    physical_end = {}
    phase = ""
    epoch = -1
    for r in records:
        if r["op"] == "phase":
            phase, epoch = w.PHASES[r["id"]], r["a"]
        if r["op"] == "drop":
            owned.remove(r["id"])
        while cursor < len(receipts) and receipts[cursor]["time"] <= r["end"]:
            x = receipts[cursor]
            cursor += 1
            p, sl = x["page"], x["slice"]
            require(x["ns"] >= 0 and records[0]["start"] <= x["time"]-x["ns"],
                    f"invalid storage clock line {cursor+1}")
            if x["tag"] == "return":
                require(sl in outstanding and returns[sl][0] == p and x["time"] >= returns[sl][1],
                        f"return order {sl}")
                if final_slices.get(p) == sl:
                    require(p in physical_end and physical_end[p][0] <= x["time"],
                            f"last slice clock page {p} release line {physical_end.get(p,(0,0))[1]+1} return line {cursor+1}")
                require(x["time"]-x["ns"] <= returns[sl][1], f"return duration storage line {cursor+1}")
                outstanding.remove(sl)
                costs["return"] += x["ns"]
                continue
            if x["tag"] == "free":
                require(p in pages and sl in pages[p], f"retirement identity {sl}, storage line {cursor+1}, event {r['i']}")
                old = pages[p].pop(sl)
                require(old["id"] not in owned and earliest[old["id"]] <= x["time"], f"early retirement {sl}")
                outstanding.add(sl)
                returns[sl] = p, x["time"]
                if native:
                    f = pooled_free[free_index]
                    require((f["page"], f["slice"], f["offset"]) == (p, sl, old["offset"]), f"retirement trace {sl}")
                    free_index += 1
                if not pages[p]:
                    final_slices[p] = sl
                    del pages[p]
                continue
            if x["tag"] == "release":
                require(p in physical and p not in pages, f"storage lifetime {p}")
                old = physical.pop(p)
                current -= old["allocated"]
                if not old["shared"]:
                    require(old["id"] not in owned and earliest[old["id"]] <= x["time"], f"dedicated lifetime {p}")
                    dedicated -= old["allocated"]
                else:
                    physical_end[p] = (x["time"], cursor)
                    closed.append(p)
                    last = final_slices[p]
                    start = records[0]["start"]
                    require(returns[last][1] <= x["time"], f"physical release before last slice {cursor}")
                    release_rows.append([p, last, r["i"], epoch, phase, returns[last][1]-start, x["time"]-start])
                continue
            req = len(allocations)+1
            require(r["op"] == "new" and x["request"] == req and r["start"] <= x["time"] and
                    r["handle"] == x["obj"] and x["ns"] <= r["internal"], f"allocation receipt {req}")
            i, n, stride, usage = r["id"], r["a"], r["b"], r["c"]
            length, unit = n*stride, pool.unit(stride)
            group = classify(route, t, i, length)
            require(x["group"] == group and x["size"] == x["reserved"] == length and
                    not x["offset"] % stride and i not in allocations and sl not in active_slices and
                    x["res"] and x["obj"] and sl and p, f"placement descriptor {req}")
            why = pool.shape(n, stride, usage) or ("disabled" if route == "exclusive" else None)
            shared = why is None
            x.update(id=i, unit=unit, stride=stride, count=n, shared=shared)
            if native:
                a, b = requests[req-1], pool_rows[req-1]
                require(all((e["request"], e["count"], e["stride"], e["usage"]) == (req, n, stride, usage)
                            for e in (a,b)) and a["serial"] < b["serial"] and b["pooled"] == int(shared)
                        and b["start"] == x["base"] and all(b[k] == x[k] for k in
                        "page slice offset reserved heap obj res allocated size reason ns".split()), f"native request {req}")
            if shared:
                if p in pages:
                    ref = next(iter(pages[p].values()))
                    require(ref["unit"] == unit and ref["group"] == group and x["reason"] == "reuse" and
                            all(ref[k] == x[k] for k in ("heap", "base", "allocated", "res")), f"page group {req}")
                    require(any(a <= x["offset"] and x["offset"]+length <= b for a,b in gaps(pages[p])),
                            f"overlap or wrong offset {req}")
                else:
                    same = [page for page in pages.values() if next(iter(page.values()))["unit"] == unit]
                    subset = [page for page in same if next(iter(page.values()))["group"] == group]
                    local, full = space(subset, stride), space(same, stride)
                    reason = growth(local, length)
                    require(reason != "fits", f"allocator skipped fitting range request {req} {local} size {length}")
                    require(x["reason"] == ("no_fit" if same else "new_class"), f"growth decision {req}")
                    growths.append([req, epoch, group, length, reason, growth(full, length), local, full])
                    if phase != "warm":
                        reasons[reason] += 1
                        reasons["isolation"] += int(full[-1] >= length)
                        reasons["localEnough"] += int(local[0] >= length)
                        reasons["classEnough"] += int(full[0] >= length)
                    pages[p] = {}
                pages[p][sl] = x
                require(x["offset"]+length <= pool.CAPACITY and x["allocated"] >= pool.CAPACITY, "page capacity")
            else:
                require(x["reason"] == why and x["offset"] == 0 and p not in physical and
                        x["allocated"] >= length, f"dedicated reason {req}")
                dedicated += x["allocated"]
            if p not in physical:
                require(p not in seen and all(old["res"] != x["res"] and
                        (not x["heap"] or old["heap"] != x["heap"] or
                         old["base"]+old["allocated"] <= x["base"] or x["base"]+x["allocated"] <= old["base"])
                        for old in physical.values()), f"physical overlap {req}")
                seen.add(p)
                physical[p] = x
                current += x["allocated"]
            peak = max(peak, current)
            dedicated_peak = max(dedicated_peak, dedicated)
            owned.add(i)
            active_slices[sl] = i
            allocations[i] = x
            costs["allocator"] += x["ns"]
            counts[x["reason"]] += 1
            if phase != "warm":
                counts["workShared"] += int(shared)
                counts["workGrowth"] += int(x["reason"] in ("no_fit", "new_class"))
            normalized.append((i, physical[p]["id"], x["offset"], group, x["reason"]))
        if r["op"] == "snap":
            state = page_stats(pages, owned, t["roles"])
            state.update(dict(event=r["i"], epoch=epoch, physical=current, dedicated=dedicated))
            if samples:
                snap = samples[sample]
                sample += 1
                actual = {(a["id"], b["id"], b["offset"], b["stride"], b["count"]) for a in snap["persistentPages"]
                          for b in a["slices"]}
                expected = {(p, sl, z["offset"], z["stride"], z["count"]) for p,page in pages.items()
                            for sl,z in page.items()}
                require(actual == expected, f"snapshot occupancy at {r['i']}")
                main = [d for d in snap["domains"] if d["allocator"] == "main"]
                state.update(dict(main=sum(d["capacity"] for d in main), mainUsed=sum(d["allocated"] for d in main)))
                require(current <= state["mainUsed"], "allocator ownership")
            states.append(dict(state))
    require(not (owned or physical or outstanding or current or pages) and cursor == len(receipts) and
            len(allocations) == len(creations) == len(earliest), "retirement or allocation inventory")
    if native:
        require(len(requests) == len(pool_rows) == len(creations) and free_index == len(pooled_free) and
                closed == [e["page"] for e in select(native, "pool_page_close")], "native lifetime inventory")
    return allocations, dict(peak=peak, dedicatedPeak=dedicated_peak, placement=w.digest(normalized),
                             costs=dict(costs), counts=dict(counts), growths=growths, reasons=dict(reasons), states=states, releases=release_rows)

def semantics(t, records, raw, alloc):
    live, ptrs, graphs, operations = {}, {}, [], []
    offset = 0
    waits, polls, copies, gates, stages = [], [], [], [], []
    totals, costs, windows = Counter(), Counter(), []
    turn = 0
    for r in records:
        op, i, a, b, c, k = (r[x] for x in ("op", "id", "a", "b", "c", "i"))
        if op == "phase":
            phase, turn = w.PHASES[i], a
            stages.append(dict(phase=phase, epoch=turn, index=k, start=r["start"], ns=0))
        stage = stages[-1]
        stage["ns"] = r["end"] - stage["start"]
        stage[op+"Ns"] = stage.get(op+"Ns", 0) + r["elapsed"]
        totals[phase] += r["elapsed"]
        costs[op] += r["elapsed"]
        if op == "new":
            require(i not in ptrs and r["handle"] and (not alloc or alloc[i]["obj"] == r["handle"]), f"object {k}")
            live[i] = bytearray(a*b)
            ptrs[i] = r["handle"]
            costs["createAPI"] += r["internal"]
        elif op in ("write", "read", "verify", "drop"):
            require(i in live and ptrs[i] == r["handle"], f"resource handle {k}")
            if op == "write":
                require(b == r["count"] and b > 0 and 0 <= a < a+b <= len(live[i])//4, f"write range {k}")
                live[i][4*a:4*(a+b)] = struct.pack(f"<{b}I", *range(c,c+b))
                operations.append((i, COPY, a*4, b*4, DIRECT))
            elif op == "read":
                require(a in live and r["count"] == ptrs[a] and len(live[a]) >= 80*(b+1), f"read target {k}")
                values = struct.unpack_from("<20I", live[i])
                struct.pack_into("<20I", live[a], b*80, *(v+3000*c for v in values))
                q = COMPUTE if c else DIRECT
                operations.extend([(i, SRV, 0, len(live[i]), q), (a, UAV, 0, len(live[a]), q)])
            elif op == "verify":
                size = len(live[i])
                require(not waits and r["count"]*4 == size and raw[offset:offset+size] == live[i],
                        f"readback bytes {k}")
                copies.append(i)
                offset += size
            else:
                del live[i]
                costs["dropAPI"] += r["internal"]
        elif op == "submit":
            require(operations and r["count"] and all(r["q" if q == COMPUTE else "d"] for *_,q in operations),
                    f"submission {k}")
            waits.append(r)
            graphs.append((r, operations, phase, turn))
            operations = []
        elif op == "wait":
            require(waits and r["count"] == len(waits), f"completion count {k}")
            polls.extend((z["d"],z["q"],10000000000,0) for z in waits)
            windows.append(dict(phase=phase, epoch=turn, end=k, graph=len(graphs)-len(waits)+1,
                                span=len(waits), ns=r["end"]-waits[0]["start"]))
            waits.clear()
        elif op == "poll":
            z = waits[i]
            polls.append((z["d"],z["q"],a,{1:1, 2:0, 3:2}[r["count"]]))
            if not i:
                require(r["count"] == 1, f"unblocked gated reader {k}")
        elif op in ("arm", "open", "close"):
            gates.append(({"arm":0, "open":1, "close":2}[op], i))
    require(not (live or operations or waits) and offset == len(raw), "logical termination")
    result = dict(costs=dict(costs), phases=dict(totals), stages=stages, windows=windows,
                  endToEnd=records[-1]["end"]-records[0]["start"], readBytes=offset,
                  graphs=len(graphs), objects=len(ptrs), steps=len(records),
                  uploaded=sum(x[3] for _,ops,*_ in graphs for x in ops if x[1] == COPY),
                  content=hashlib.sha256(raw).hexdigest())
    return result, (graphs, polls, gates, copies)


def bindings(rows, trace, alloc, ops, graph):
    expected = Counter()
    for i, usage, off, size, q in ops:
        x = alloc[i]
        expected[x["obj"],x["res"],x["offset"]+off,size,usage,int(usage!=SRV),q,
                 x["heap"],x["base"],x["base"]+x["allocated"]] += 1
    observed = Counter()
    for e in select(rows, "bind", internal=0):
        observed[e["obj"],e["res"],e["offset"],e["size"],e["usage"],e["write"],trace.command(e)["q"],
                 e["heap"],e["begin"],e["end"]] += 1
    require(observed == expected, f"physical binding graph {graph}")
    require(len(select(rows, "dispatch")) == sum(x[1]==SRV for x in ops), f"dispatch count {graph}")


def synchronization(native, alloc, evidence, t):
    graphs, polls, gates, copies = evidence
    require(all(e.get("ok", 1) for e in native) and not any(e["tag"] in
            ("pool_error","pool_fallback","fault","pool_inject","pool_seal") for e in native), "native failure")
    class AuditTimeline(gs.Timeline):
        def record(self, event):
            try:
                super().record(event)
            except ValueError as exc:
                raise ValueError(f"{exc} graph {event['g']} serial {event['serial']}") from exc

    trace = AuditTimeline(native, "d3d12")
    require(len(select(native,"begin")) == len(graphs), "graph count")
    require([(x["direct"],x["compute"],x["timeout"],x["status"]) for x in select(native, "poll")] == polls,
            "completion evidence")
    require([(x["action"],x.get("q",0)) for x in select(native,"gate")] == gates, "queue gate order")
    require([(x["obj"],x["offset"],x["size"],x["closed"]) for x in select(native,"readback_execute")] ==
            [(alloc[i]["obj"],alloc[i]["offset"],alloc[i]["size"],1) for i in copies], "native readback extent")
    by_graph = defaultdict(list)
    for e in native:
        by_graph[e["g"]].append(e)
    adapter = one(select(native,"adapter"), "adapter")
    created_views = Counter((x["g"],x["res"],x["first"],x["count"],x["stride"])
                            for x in select(native,"pool_srv"))
    first_reads = set()
    windows, rollup = [], Counter()
    for g, (r, ops, phase, turn) in enumerate(graphs, 1):
        rows = by_graph[g]
        begin, end = one(select(rows,"begin"),"begin"), one(select(rows,"end"),"end")
        require(begin["graph"] == r["handle"] and begin["deferred"] and end["status"] == 3 and not end["error"]
                and (end["direct"],end["compute"]) == (r["d"],r["q"]), f"graph result {g}")
        for q, v in [(DIRECT,r["d"]), (COMPUTE,r["q"])]:
            require([x["value"] for x in select(rows,"signal",q=q,timeline=1)] == ([v] if v else []),
                    f"completion signal {g}")
        bindings(rows,trace,alloc,ops,g)
        for i,usage,_,_,q in ops:
            if usage == SRV and i not in first_reads:
                first_reads.add(i)
                a = alloc[i]
                view = g,a["res"],a["offset"]//a["stride"],a["count"],a["stride"]
                require(created_views[view]>0, f"missing SRV graph {g} request {a['request']}")
                created_views[view] -= 1
        waits = select(rows, "wait")
        rollup["waits"] += len(waits)
        rollup["timeline"] += sum(e["timeline"] for e in waits)
        rollup["barriers"] += len(select(rows,"barrier",kind=1))
        if phase not in ("different","same","forward") or graphs[g-2][2] != phase:
            continue
        prev, before, _, _ = graphs[g-2]
        forward = phase == "forward"
        x, y = alloc[before[0][0]], alloc[ops[0][0]]
        same = x["page"] == y["page"]
        src, dst = before[0][-1], ops[0][-1]
        first = one(select(by_graph[g-1],"bind",obj=x["obj"]), "prior access")
        second = one(select(rows,"bind",obj=y["obj"]), "later access")
        point = prev["q"] if src == COMPUTE else prev["d"]
        pub = one(select(by_graph[g-1],"publish",res=x["res"],q=src,value=point), "source publication")
        trace.published(first,pub["obj"])
        target = one(select(rows,"publish",res=y["res"],q=dst), "target publication")
        trace.published(second,target["obj"])
        covered = [e for e in waits if e["q"] == dst and trace.key(first) in trace.covers[id(e)]
                   and e["serial"] < trace.command(second)["serial"]]
        external = [e for e in covered if e["timeline"] and e["value"] == point and
                    (e["fence"],e["gen"]) == trace.timelines[src]]
        require(trace.before(first,second) == same and len(external) == int(same),
                f"wait dependency graph {g}")
        require((phase == "different") == (x["id"] != y["id"]), f"same object control {g}")
        require(not ({i for i,*_ in before} & {i for i,*_ in ops}) or phase != "different", "confounded access")
        # Both the source timeline wait and the local barrier handoff can cover one conflict.
        if t["controlled"] and not forward:
            checks = select(rows, "poll")
            require(len(checks) == 4 and checks[0]["status"] == 1 and
                    checks[1]["status"] == (2 if same else 0), f"gated completion {g}")
        windows.append(dict(graph=g,phase=phase,epoch=turn,shared=int(same),edges=len(covered),
                            timeline=len(external),other=len(waits)-len(covered),
                            barriers=len(select(rows,"barrier",res=y["res"]))))
    require(not +created_views, "unexpected SRV creation")
    if t["kind"] == "A":
        require(len(windows) == 3*t["rounds"], "A coverage")
    return dict(adapter=[adapter["low"], adapter["high"]], segments=(len(native)+4095)//4096,
                events=len(native), dependencies=windows, sync=dict(rollup))

def lifetime(t, records, alloc, ledger, snapshots):
    # Classify by caller boundaries and actual lease release, never infer "dropped" from pending.
    frees = {x["slice"]:x["time"] for x in ledger if x["tag"] == "free"}
    releases = {x["page"]:x["time"] for x in ledger if x["tag"] == "release"}
    live, dropped, stages = set(), [], []
    for r in records:
        if r["op"] == "new":
            live.add(r["id"])
        elif r["op"] == "drop":
            live.remove(r["id"])
            if phase == "release":
                dropped.append(r["id"])
        elif r["op"] == "phase":
            phase = w.PHASES[r["id"]]
        elif r["op"] == "snap" and phase == "release":
            stages.append((r, set(live), list(dropped)))
        if r["op"] == "phase" and phase != "release":
            dropped.clear()
    points = {s["event"]:s for s in snapshots}
    for j, (r, owned, gone) in enumerate(stages):
        s = points[r["i"]]
        b = t["kind"] == "B"
        step = (j%3 if t["controlled"] else 0) if b else 2
        remaining = [alloc[i] for i in gone if
                     (frees[alloc[i]["slice"]] if alloc[i]["shared"] else releases[alloc[i]["page"]]) > r["end"]]
        s.update(held=len(owned), dropped=len(gone), notReturned=len(remaining),
                 status=(["inFlight", "completed", "collected"][step] if t["controlled"] else "natural"))
        if t["controlled"]:
            require(len(remaining) == (len(gone) if step < 2 else 0), f"retirement boundary {r['i']}")
        if b:
            require(sum(x["size"] for x in remaining if x["shared"]) == s.get("retained",0),
                    f"retained slices {r['i']}")
    if t["kind"] == "B":
        require(len(stages) == t["rounds"]*(3 if t["controlled"] else 1), "release observations")


def native_samples(events,samples):
    # Cross-check the cumulative ledger against native events independently of receipt clocks.
    live = {}
    count = created = requested = 0
    for e in events:
        if e["tag"] == "pool_buffer" and e["pooled"]:
            live[e["slice"]] = tuple(e[k] for k in ("page","offset","size","reserved","stride","count"))
            created += 1
            requested += e["size"]
        elif e["tag"] == "pool_free":
            require(e["slice"] in live, f"unknown slice serial {e['serial']}")
            del live[e["slice"]]
        elif e["tag"] == "pool_snapshot":
            s = samples[count]
            count += 1
            pages = s["persistentPages"]
            inventory = {x["id"]:(p["id"],x["offset"],x["bytes"],x["reserved"],x["stride"],x["count"])
                         for p in pages for x in p["slices"]}
            require(inventory==live and all(not p["sealed"] for p in pages),
                    f"snapshot placement or seal serial {e['serial']}")
            totals = [x for x in s["events"] if x["source"]=="d3d12-structured-slice"]
            require(sum(x["requested"] for x in totals)==requested and sum(x["created"] for x in totals)==created,
                    f"cumulative slice history serial {e['serial']}")
    require(count==len(samples) and not live, "incomplete snapshot inventory")


def samples_for(folder, run, records, route):
    samples = gs.memory.read(folder/"memory.json")
    expected = [r["i"] for r in records if r["op"] == "snap"]
    require(len(samples) == len(expected) and len({s["instance"] for s in samples}) == 1, "sample inventory")
    for k, (s,i) in enumerate(zip(samples,expected),1):
        require((s["run"],s["backend"],s["status"],s["phase"],s["sequence"],s["graphStagesDuringSample"]) ==
                (str(run),"d3d12","ready",f"replay{i}",k,0), f"sample identity {i}")
        gs.memory.validate_domains(s)
        gs.memory.validate_groups(s)
        gs.memory.validate_contexts(s)
        gs.memory.validate_persistent_pool(s,route!="exclusive",required=True)
    require(not samples[-1]["persistentPages"], "not drained")
    return samples


def commands(folder, run, generation, native, alloc, graphs):
    header, *lines = (folder/"commands.txt").read_text().splitlines()
    key, gen, n, lost, cost = map(int,header.split())
    require((key,gen,n,lost)==(run,generation,len(lines)-1,0) and lines.pop()==f"end {run}", "command inventory")
    lists, queues, submits = {}, {}, {}
    binds, dispatch, actual = Counter(), Counter(), Counter()
    prev = 0
    for line in lines:
        g, cmd, queue, submit, usage, obj, res, offset, size, write = map(int,line.split())
        require(0 < g <= len(graphs) and cmd and g >= prev, f"command graph {g}")
        prev = g
        if queue:
            require((g,cmd) not in lists and obj in (DIRECT,COMPUTE) and submit and
                    queues.setdefault(obj,queue)==queue and submits.setdefault(submit,(g,obj))==(g,obj),
                    f"native submission {g}")
            lists[g,cmd] = queue,submit,obj
        else:
            require((g,cmd) not in lists and not submit, f"unissued command {g}")
            if usage:
                binds[g,cmd,usage,obj,res,offset,size,write] += 1
            else:
                dispatch[g,cmd] += 1
    require(len(queues)==len(set(queues.values()))==2, "native queue mapping")
    if native:
        require(lists == {(x["g"],x["cmd"]):(x["queue"],x["submit"],x["q"]) for x in select(native,"list")},
                "native lists vs trace")
    for (g,cmd,*args),count in binds.items():
        require((g,cmd) in lists, "unsubmitted binding")
        actual[(g,lists[g,cmd][2],*args)] += count
    issued = Counter()
    for (g,cmd),count in dispatch.items():
        require((g,cmd) in lists, "unsubmitted dispatch")
        issued[g,lists[g,cmd][2]] += count
    expected, reads = Counter(),Counter()
    per_graph = Counter(g for g,q in submits.values())
    for g,(r,ops,_,_) in enumerate(graphs,1):
        require(per_graph[g]==r["count"], f"native submission count {g}")
        for i,usage,off,size,q in ops:
            a = alloc[i]
            expected[g,q,usage,a["obj"],a["res"],a["offset"]+off,size,int(usage!=SRV)] += 1
            if usage == SRV:
                reads[g,q] += 1
    if actual != expected:
        graph = next(iter((actual-expected) or (expected-actual)))[0]
        raise ValueError(f"native command bindings graph {graph}")
    require(issued==reads, "native dispatches")
    return cost


def identity(folder):
    supported,vendor,device,luid = map(int,(folder/"adapter.txt").read_text().split())
    require(supported == 1 and vendor and device and 0 < luid < 2**64, "adapter identity")
    return [luid & 0xffffffff, luid >> 32, vendor, device]


def verify_run(folder, job, t, ordinary):
    try:
        return check_run(folder,job,t,ordinary)
    except (ValueError,KeyError,IndexError,StopIteration,OSError) as exc:
        raise ValueError(f"{folder.name} {job}: {exc}") from exc


def check_run(folder, job, t, ordinary):
    key, mode, cycle, route = job
    detail = ordinary or mode == "detail"
    meta = gs.read(folder.with_suffix(".json"))
    log,_ = gs.inspect(folder, meta)
    env = meta["env"]
    run = int(env["CASCADED_GPU_MEMORY_RUN"])
    require(meta["api"] == "d3d12" and meta["test"] == "TestDeferredGraphQueues" and
            meta["args"][1:7] == ["--backend","d3d12","--test","TestDeferredGraphQueues","--headless","1"] and
            meta["timeout"] == w.BUDGET["timeout"] and env["CASCADED_REPLAY_DETAIL"] == str(int(detail)) and
            env["CASCADED_D3D12_BUFFER_POOL"] == str(int(route!="exclusive")) and
            env["CASCADED_POOL_CASE"] == "replay" and env["CASCADED_GPU_MEMORY_STATS"] == "1" and
            env["CASCADED_GS_TRACE"] == "0" and env["CASCADED_REPLAY_INPUT"].endswith(key+".txt") and
            f"[replay] complete {w.digest(t)} events={len(t['steps'])}" in log, "entry and configuration")
    constrained = route not in ("current","exclusive")
    require(("CASCADED_BUFFER_GROUPS" in env) == constrained and
            ("CASCADED_GS_SEGMENTS" in env) == (detail and not ordinary) and
            ("CASCADED_BUFFER_RECEIPTS" in env) != ordinary, "probe configuration")
    if constrained:
        require(folder.with_suffix(".groups").read_bytes() == w.constraints(t,route).encode(), "group input")
    clock = gs.read(folder.with_suffix(".clock"))
    records = caller(folder,t)
    raw = (folder/"words.bin").read_bytes()
    require(len(raw) <= w.BUDGET["maxWords"]*4, "readback budget")
    samples = samples_for(folder,run,records,route) if detail else []
    native, alloc, result = [], {}, {}
    if ordinary:
        require(not (folder/"storage.txt").exists() and not list(folder.glob("sync.*")), "ordinary isolation")
        require(any(s["persistentPages"] for s in samples), "ordinary did not pool")
        result["samples"] = [[s["phase"],len(s["persistentPages"]),
                              sum(len(p["slices"]) for p in s["persistentPages"])] for s in samples]
    else:
        count = sum(r["op"]=="new" for r in records)
        instance,gen,setup,overhead,ledger = storage(folder,run,constrained,count)
        if detail:
            native = segments(folder,run,instance,gen)
            require(all(e["gen"] == gen and e["pool"] == instance for e in native if "pool" in e)
                    and all(s["bufferGeneration"] == gen for s in samples), "pool instance")
            require(not t["pressure"] or len(native) > w.BUDGET["partEvents"], "missing segment crossing")
        else:
            require(not list(folder.glob("sync.*")) and not (folder/"memory.json").exists(), "timing interference")
        alloc,result = placement(t,route,records,ledger,native,samples)
        require(result["peak"]<=w.BUDGET["maxBytes"], "persistent physical budget")
        lifetime(t,records,alloc,ledger,result["states"])
        if native:
            native_samples(native,samples)
        result["costs"].update(setup=setup,receipt=overhead)
    if samples:
        result["snapshotDigest"] = w.digest([sorted(sorted(
            (x["stride"],x["count"],x["offset"],x["reserved"],x["pending"]) for x in p["slices"])
            for p in s["persistentPages"]) for s in samples])
    work, evidence = semantics(t,records,raw,alloc)
    result.setdefault("costs",{}).update(work.pop("costs"))
    result.update(work)
    require(clock["end"]-clock["start"] >= result["endToEnd"] and bool(clock["classify"]) == constrained,
            "process clock")
    result["costs"].update(process=clock["end"]-clock["start"], classify=clock["classify"])
    if native:
        result.update(synchronization(native,alloc,evidence,t))
    device = identity(folder)
    require(not native or result["adapter"] == device[:2], "adapter cross-check")
    result["adapter"] = device
    if not ordinary:
        result["costs"]["recording"] = commands(folder,run,gen,native,alloc,evidence[0])
    result.update(run=run, job=job, folder=folder.name, input=w.digest(t))
    return result


def comparisons(rows, matrix):
    adapters = {tuple(r["adapter"]) for r in rows}
    require(len(adapters) == 1 and len({r["run"] for r in rows}) == len(rows), "device or run identity")
    baseline = {}
    for r in rows:
        name, mode, cycle, route = r["job"]
        ref = baseline.setdefault(name,r)
        require(all(r[k] == ref[k] for k in ("input","steps","graphs","uploaded","objects","readBytes","content")),
                f"unequal work {name}")
        ref = baseline.setdefault((name,route),r)
        require(ref["placement"] == r["placement"], f"timing placement {r['folder']}")
        current = baseline.get((name,"current"))
        if route == "uniform":
            require(current["placement"] == r["placement"], "uniform placement changed")
        if route == "exclusive":
            require(not r["counts"]["workShared"], "exclusive pooled")
        else:
            require(r["counts"]["workShared"] and r["counts"]["reuse"], "missing actual shared hits")
        if mode == "detail" and matrix["traces"][name]["kind"] == "A":
            diff = [x for x in r["dependencies"] if x["phase"]=="different"]
            require(all(x["shared"] == int(route in ("current","uniform")) for x in diff),
                    f"undemonstrated A separation {name}")
            require(all(x["shared"] and x["timeline"] for x in r["dependencies"] if x["phase"]!="different"),
                    "lost same-object control")
        if mode == "detail" and matrix["traces"][name]["controlled"] and matrix["traces"][name]["pressure"] and route in ("life","size","heat"):
            require(any(len(s["groups"]) > 1 for s in r["states"]), "unexercised constraint")
    for key, t in matrix["traces"].items():
        if t["kind"]=="D":
            # Require at least two common size classes across the four roles.
            buckets = defaultdict(set)
            for op,i,n,stride,usage in t["steps"]:
                if op=="new" and usage==pool.READ_UPLOAD:
                    buckets[tuple(t["roles"][str(i)])].add((n*stride-1).bit_length())
            require(len(buckets)==4 and len(set.intersection(*buckets.values()))>=2, "D role crossing")
    return list(next(iter(adapters)))

def negative_controls(root, matrix, jobs):
    """Single independent edits on copies. Reseal before invoking the semantic verifier."""
    import re
    import shutil
    import json
    import subprocess
    import sys
    import tempfile
    from pathlib import Path
    from audit_d3d12_buffer_pool import fingerprints
    job_index = next(i for i,(name,mode,_,route) in enumerate(jobs)
                     if matrix["traces"][name]["kind"] == "A" and matrix["traces"][name]["controlled"]
                     and route == "current")
    job = jobs[job_index]
    src = root/f"r{job_index:03}"
    changes = [
        ("work", "replay.txt", rb"( write \d+ \d+ \d+ )\d+", rb"\g<1>0", "workload step"),
        ("binding", "sync.0001.trace", rb"(bind [^\n]*?offset=)0 ", rb"\g<1>4 ", "physical binding"),
        ("page", "storage.txt", rb"(alloc \d+ \d+ )\d+ ", rb"\g<1>0 ", "placement descriptor"),
        ("wait", "sync.0001.trace", rb"(wait q=1 fence=\d+ gen=\d+ value=)\d+( ok=1 timeline=1)",
         rb"\g<1>999999999\g<2>", "wait has no matching"),
        ("retire", "storage.txt", rb"(free \d+ 0 \d+ )\d+ ", rb"\g<1>0 ", "retirement identity"),
        ("last-slice", "storage.txt", None, None, "last slice clock page"),
        ("clock", "replay.txt", rb" \d+\r?\n(?=1 snap)", b" 999999999999\n", "clock step"),
        ("serial", "sync.0001.trace", rb"serial=1\n", b"serial=2\n", "segment serial"),
        ("result", "words.bin", None, None, "readback bytes"),
        ("exit", "../"+src.name+".json", rb'"exit": 0', b'"exit": 17', "child failed"),
    ]
    rejected = []
    with tempfile.TemporaryDirectory() as td:
        copy = Path(td)/src.name
        shutil.copytree(src,copy)
        for suffix in (".clock",".json"):
            shutil.copyfile(src.with_suffix(suffix),copy.with_suffix(suffix))
        seal = fingerprints(Path(td))
        for label, file, pattern, replacement, reason in changes:
            path = copy/file
            orig = path.read_bytes()
            if label == "last-slice":
                lines = orig.splitlines(keepends=True)
                for idx in range(1,len(lines)-1):
                    fields = lines[idx].split()
                    following = lines[idx+1].split()
                    if fields[0]==b"release" and following[0]==b"return" and fields[3]==following[3]:
                        lines[idx] = lines[idx].replace(b"release "+fields[1]+b" ",
                                                       b"release "+str(int(following[1])+1).encode()+b" ",1)
                        break
                modified = b"".join(lines)
            elif pattern:
                modified = re.sub(pattern,replacement,orig,count=1)
            else:
                modified = bytes([orig[0]^1])+orig[1:]
            path.write_bytes(modified)
            changed = fingerprints(Path(td))
            require(sum(seal[k] != changed[k] for k in seal)==1, "negative edit "+label)
            gs.write(Path(td)/"seal.json",changed)
            require(gs.read(Path(td)/"seal.json")==fingerprints(Path(td)), "negative reseal")
            script = ("import sys,json; from pathlib import Path; from buffer_audit_check import verify_run; "
                      "p=Path(sys.argv[1]); j=json.loads(sys.argv[2]); "
                      "t=json.loads(Path(sys.argv[3]).read_text(encoding='utf8'))['traces'][j[0]]; "
                      "verify_run(p,j,t,False)")
            child = subprocess.run([sys.executable, "-B", "-c", script, str(copy), json.dumps(job),
                                    str((root/"matrix.json").resolve())], cwd=Path(__file__).parent,
                                   text=True, capture_output=True, errors="replace")
            message = child.stderr.strip().splitlines()[-1] if child.stderr else ""
            require(child.returncode == 1 and "ValueError:" in message and reason in message and copy.name in message,
                    f"{label} wrong rejection {child.returncode}: {message}")
            rejected.append([label,child.returncode,message])
            path.write_bytes(orig)
    # Also exercise the low-interference observer without the detailed GS stream.
    job_index = next(i for i,j in enumerate(jobs) if j[1]=="time" and j[3]=="current")
    job = jobs[job_index]
    src = root/f"r{job_index:03}"
    with tempfile.TemporaryDirectory() as td:
        copy = Path(td)/src.name
        shutil.copytree(src,copy)
        for suffix in (".clock",".json"):
            shutil.copyfile(src.with_suffix(suffix),copy.with_suffix(suffix))
        path = copy/"commands.txt"
        before = fingerprints(Path(td))
        lines = path.read_text().splitlines()
        for index in range(1,len(lines)-1):
            row = lines[index].split()
            if int(row[4]) == COPY:
                row[7] = str(int(row[7])+4)
                lines[index] = " ".join(row)
                break
        path.write_text("\n".join(lines)+"\n")
        changed = fingerprints(Path(td))
        require(sum(before[k]!=changed[k] for k in before)==1, "negative command edit")
        gs.write(Path(td)/"seal.json",changed)
        require(gs.read(Path(td)/"seal.json")==fingerprints(Path(td)), "negative reseal")
        child = subprocess.run([sys.executable,"-B","-c",script,str(copy),json.dumps(job),
                                str((root/"matrix.json").resolve())], cwd=Path(__file__).parent,
                               text=True,capture_output=True,errors="replace")
        message = child.stderr.strip().splitlines()[-1] if child.stderr else ""
        require(child.returncode == 1 and "native command bindings graph" in message and copy.name in message,
                f"command wrong rejection {child.returncode}: {message}")
        rejected.append(["command",child.returncode,message])
    return rejected


def replay(root, matrix, inventory, negative=False):
    ordinary = inventory["ordinary"]
    build = gs.read(root/"build.json")
    require("CA_SHADER_LIFETIME_PROBES:BOOL=" + ("OFF" if ordinary else "ON") in build["config"], "build mismatch")
    for key,t in matrix["traces"].items():
        require((root/(key+".txt")).read_bytes()==w.stream(t).encode(), "stream input "+key)
    rows = []
    for index,job in enumerate(inventory["jobs"]):
        folder = root/f"r{index:03}"
        print(folder.name,*job,flush=True)
        rows.append(verify_run(folder,job,matrix["traces"][job[0]],ordinary))
    adapter = rows[0]["adapter"] if ordinary else comparisons(rows,matrix)
    require(all(r["adapter"] == adapter for r in rows), "adapter changed")
    failures = negative_controls(root,matrix,inventory["jobs"]) if negative else []
    scope = coverage(matrix)
    print(scope, "verified",len(rows),"controls",failures)
    return dict(adapter=adapter,runs=rows,negative=failures,build=build,seed=matrix["seed"],scope=scope)


def coverage(matrix):
    """Check the registered protocol independently of a capture's claimed inventory."""
    kinds = ("A", "B", "Cf", "Cm", "D")
    levels = ((False,True), (True,True), (True,False))
    traces = {(t["kind"],t["pressure"],t["controlled"]):(name,t)
              for name,t in matrix["traces"].items()}
    if set(traces) != {(k,p,c) for k in kinds for p,c in levels}:
        return "partial"
    require(len(traces)==len(matrix["traces"]), "duplicate protocol input")
    expected = []
    for k in kinds:
        choices = ["exclusive","current"] + {"A":["heat"],"B":["life"],"C":["size"],
                                              "D":["heat","life","size"]}[k[0]]
        for p,c in levels:
            name,t = traces[k,p,c]
            turns = 20 if p else (6 if k.startswith("C") else 3)
            require(t["rounds"]==turns and t["warmups"]==1, f"rounds {name}")
            refill = {a for op,i,a,b,d in t["steps"] if op=="phase" and i==w.PHASES.index("refill")}
            require(refill == set(range(int(k.startswith("C")),turns)), f"refill coverage {name}")
            expected.extend([name,"detail",0,x] for x in choices+([] if p else ["uniform"]))
            if not c:
                for cycle in range(len(choices)):
                    expected.extend([name,"time",cycle+1,x] for x in choices[cycle:]+choices[:cycle])
        ctl, nat = (traces[k,True,c][1] for c in (True,False))
        def business(t):
            return [s for s in t["steps"] if s[0] in ("new","write","read","submit","verify","drop")]
        require(ctl["roles"]==nat["roles"] and ctl["seed"]==nat["seed"] and business(ctl)==business(nat),
                f"controlled vs natural work {k}")
    require(expected == matrix["jobs"], "protocol inventory or rotation")
    return "complete"
