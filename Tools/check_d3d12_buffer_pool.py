"""Capture or verify D3D12 structured buffer pool behavior in isolated tester jobs."""

import argparse
import re
import secrets
from collections import Counter
from pathlib import Path

import gpu_sync as gs
from gpu_pool_placement import replay
from check_d3d12_physical_buffers import (ACCESS_SRV, ACCESS_UAV, COMPUTE, COPY, COPY_DEST, DIRECT, NO_ACCESS,
                                          SRV, SYNC_COMPUTE, SYNC_COPY, UAV)
from gpu_sync import one, require, select


TEST = "TestDeferredGraphQueues"
RESULT_FIELDS = "graph status error submissions deferred direct compute submitted signaled completed".split()
QUEUE_PHASES = ("initial", "partial", "bounds", "dual_read", "dual_write", "prepare",
                "readers", "overwrite", "reuse_upload", "reuse_read")
QUEUE_SAMPLES = ("baseline", "initial-held", "pending", "completed", "retired", "reused", "cleared")
SAMPLES = {
    "pooled": QUEUE_SAMPLES + ("concurrent-held", "concurrent-cleared"),
    "exclusive": QUEUE_SAMPLES,
    "growth": ("baseline", "fallback", "growth-retry", "cleared"),
    "signal": ("signal-unknown", "signal-new"),
    "readback-signal": ("before-readback", "held-readback"),
    "readback-wait": ("before-readback", "held-readback"),
    "rebuild": (),
    "mixed": ("baseline", "mixed-held", "mixed-submitted", "mixed-cleared", "fragmented", "refilled", "cleared"),
}


def log_rows(data, key, fields):
    pattern = rf"^\[gs-pool\] {key}=([\w-]+)" + "".join(rf" {f}=(\d+)" for f in fields) + "$"
    return [(m[1], dict(zip(fields, map(int, m.groups()[1:])))) for m in re.finditer(pattern, data, re.M)]


def graph_results(data, events, phases):
    rows = log_rows(data, "result", RESULT_FIELDS)
    begins = select(events, "begin")
    require(tuple(name for name, _ in rows) == phases and len(begins) == len(rows), "graph phase coverage")
    results = {}
    for (name, result), begin in zip(rows, begins):
        graph = begin["g"]
        end = one(select(events, "end", g=graph), f"{name} end")
        lists = select(events, "list", g=graph)
        require(begin["graph"] == result["graph"] and begin["deferred"] == 1 and
                all(result[key] == end[key] for key in ("status", "error", "direct", "compute")) and
                len({e["submit"] for e in lists}) == result["submissions"], f"{name} native graph result")
        if name == "bounds":
            require((result["status"], result["error"]) == (5, 10) and
                    not any(result[key] for key in ("submissions", "submitted", "signaled", "completed", "direct", "compute"))
                    and not any(select(events, tag, g=graph) for tag in ("list", "wait", "signal", "bind", "dispatch", "publish")),
                    "79+2 write recorded or submitted")
        elif name == "signal":
            require((result["status"], result["error"]) == (4, 2) and result["submissions"] >= 2 and
                    result["submitted"] == DIRECT | COMPUTE and result["signaled"] == COMPUTE and
                    not result["direct"] and result["compute"] and not result["completed"] & DIRECT,
                    "unknown work fabricated a completion point")
        else:
            require((result["status"], result["error"], result["deferred"]) == (3, 0, 1) and
                    lists and result["submitted"] == result["signaled"] and (result["direct"] or result["compute"]),
                    f"{name} did not execute successfully")
        results[name] = dict(result, g=graph, gen=begin["gen"])
    return results


def allocation_history(events, legacy=False):
    live, allocations, offsets, closed, sealed = {}, {}, {}, set(), set()
    for e in events:
        if e["tag"] == "pool_buffer":
            require(all(e[key] > 0 for key in ("obj", "res", "page", "slice", "allocated", "gen")) and
                    e["slice"] not in allocations and e["allocated"] >= e["size"] and e["pooled"] in (0, 1),
                    "duplicate or invalid allocation identity")
            allocations[e["slice"]] = e
            if e["pooled"]:
                place = (e["page"], e["offset"])
                if legacy:
                    require(e["size"] == 80 and e["offset"] % 80 == 0 and e["offset"] + 80 <= 65520,
                            "invalid historical slot")
                else:
                    require(e["size"] == e["stride"] * e["count"] and e["offset"] % e["stride"] == 0 and
                            e["offset"] + e["reserved"] <= 65536, "invalid pooled interval")
                require(e["page"] not in closed | sealed and place not in offsets and e["usage"] == 34 and
                        e["allocated"] >= 65536, "overlap, sealed page or invalid pooled interval")
                live[e["slice"]] = e
                offsets[place] = e["slice"]
            else:
                require(e["offset"] == 0, "exclusive resource has a slice offset")
        elif e["tag"] == "pool_free":
            prior = live.pop(e["slice"], None)
            require(prior and (prior["page"], prior["offset"]) == (e["page"], e["offset"]), "unknown slice release")
            del offsets[e["page"], e["offset"]]
        elif e["tag"] == "pool_page_close":
            require(e["page"] not in closed and not any(row["page"] == e["page"] for row in live.values()),
                    "page closed with live slices or twice")
            closed.add(e["page"])
        elif e["tag"] == "pool_seal":
            sealed.add(e["page"])
    require(not live and all(e["page"] in closed for e in allocations.values() if e["pooled"]),
            "allocation trace leaked persistent slices or pages")
    return list(allocations.values())


def object_table(data):
    rows = log_rows(data, "object", ("obj", "count", "stride", "usage"))
    require(len(rows) == len(dict(rows)), "repeated object role")
    return dict(rows)


def locate(objects, name, allocations):
    record = objects[name]
    return one([e for e in allocations if e["obj"] == record["obj"] and e["usage"] == record["usage"]
                and e["size"] == record["count"] * record["stride"] and
                ("count" not in e or (e["count"], e["stride"]) == (record["count"], record["stride"]))], f"creation for {name}")


def disjoint(rows):
    for i, a in enumerate(rows):
        for b in rows[i + 1:]:
            require(a["obj"] != b["obj"] and a["res"] != b["res"] and a["page"] != b["page"],
                    "exclusive physical identities overlap")
            if a["heap"] and a["heap"] == b["heap"]:
                require(a["start"] + a["allocated"] <= b["start"] or b["start"] + b["allocated"] <= a["start"],
                        "placed physical allocations overlap")


def match_snapshot(samples, allocations):
    by_id = {e["slice"]: e for e in allocations if e["pooled"]}
    for sample in samples.values():
        for page in sample["persistentPages"]:
            for item in page["slices"]:
                event = by_id.get(item["id"])
                require(event and (page["id"], page["generation"], page["allocated"], item["offset"], item["bytes"]) ==
                        (event["page"], event["gen"], event["allocated"], event["offset"], event["size"]),
                        "snapshot disagrees with native placement")


def page_rows(sample):
    return {page["id"]: page for page in sample["persistentPages"]}


def slice_row(sample, entry):
    page = page_rows(sample)[entry["page"]]
    return one([e for e in page["slices"] if e["id"] == entry["slice"]], "snapshot slice identity")


def words(base):
    return tuple(range(base, base + 20))


def add(record, bias):
    return tuple(x + bias for x in record)


def readbacks(data, expected):
    rows = [(name, tuple(map(int, values.split()))) for name, values in
            re.findall(r"^\[gs-pool\] readback=([\w-]+)((?: \d+)+)$", data, re.M)]
    require(rows == list(expected.items()), "full-word readbacks")


def queue_readbacks(data, split):
    a, b, c = list(words(100)), words(200), words(600)
    a[3] = 701
    expected = dict(
        partial_A=tuple(a), partial_B=b, partial_C=c,
        dual_read_W1=tuple(x + y for x, y in zip(a, b)) + add(a, 50),
        dual_write_W1=words(3000) + add(a, 50), dual_write_W2=words(4000),
        shader_neighbor_B=b, gated_W1=add(b, 1000) + add(c, 2000), gated_W2=add(a, 3000),
        replacement=words(1900), reuse_W2=words(1980), neighbor_B=words(900), neighbor_C=c)
    if split:
        expected.update(tail_W1=words(4900) + words(5600), tail_W2=words(7900), tail_A=words(1900),
                        tail_B=words(7100), tail_C=c)
    readbacks(data, expected)


def check_binding(binding, entry, offset=0, size=None):
    size = entry["size"] if size is None else size
    require((binding["obj"], binding["res"], binding["offset"], binding["size"]) ==
            (entry["obj"], entry["res"], entry["offset"] + offset, size),
            "GPU binding differs from created slice")
    require((binding["heap"], binding["begin"], binding["end"]) ==
            (entry["heap"], entry["start"], entry["start"] + entry["allocated"]), "GPU binding placement differs")


def copies(trace, graph, expected):
    rows = sorted(select(trace.events, "bind", g=graph, kind=1, internal=0, usage=COPY, write=1),
                  key=lambda e: (e["batch"], e["seq"]))
    require(len(rows) == len(expected), "copy count")
    for row, (entry, offset, size) in zip(rows, expected):
        check_binding(row, entry, offset, size)
        require(trace.command(row)["q"] == DIRECT, "copy not submitted on Direct")
    return rows


def shaders(trace, graph, expected):
    remaining = list(expected)
    ops = {}
    previous = {}
    for op in sorted(select(trace.events, "dispatch", g=graph), key=lambda e: (e["batch"], e["seq"])):
        cmd = op["cmd"]
        args = [e for e in select(trace.events, "bind", g=graph, cmd=cmd, kind=1, internal=0)
                if previous.get(cmd, 0) < e["seq"] < op["seq"]]
        previous[cmd] = op["seq"]
        argument_ids = Counter((e["obj"], e["usage"], e["write"]) for e in args)
        q = trace.command(op)["q"]
        found = one([item for item in remaining if item[0] == q and
                     Counter((e["obj"], usage, write) for e, usage, write in item[1]) == argument_ids],
                    "dispatch binding roles and actual queue")
        for arg in args:
            entry = one([e for e, usage, write in found[1] if e["obj"] == arg["obj"] and
                         (usage, write) == (arg["usage"], arg["write"])], "binding entry")
            check_binding(arg, entry)
            require(trace.before(arg, op), "dispatch preceded its binding")
        remaining.remove(found)
        ops[found[2]] = op
    require(not remaining, "missing issued dispatch")
    return ops


def publication(trace, command, buffer, representatives, write):
    queue = trace.command(command)["q"]
    pub = one(select(trace.events, "publish", g=command["g"], q=queue, res=buffer["res"], write=write),
              "physical publication")
    require(pub["obj"] in representatives, "publication has no legal representative")
    trace.published(command, pub["obj"])
    return pub


def whole(barrier, buffer):
    length = 65536 if buffer["pooled"] else buffer["size"]
    return barrier["offset"] == 0 and barrier["size"] in (length, (1 << 64) - 1)


def gate_evidence(data, trace, results, ops, overwrite, source, target, separate, pooled):
    events, pos = trace.events, trace.position
    gates = select(events, "gate", ok=1)
    require([e["action"] for e in gates] == [0, 1, 2], "native queue gate lifecycle")
    arm, opened, destroyed = gates
    require(arm["fence"] == opened["fence"] == destroyed["fence"] and
            arm["q"] == (COMPUTE if separate else DIRECT), "native queue gate identity")
    start, end = pos[id(arm)], pos[id(opened)]
    guard = events[start:end]
    require(not any(e["tag"] in ("drain", "slotwait", "contextwait", "batchwait") for e in guard),
            "CPU drain in blocked window")
    require(all(start < pos[id(trace.command(op))] < end for op in (*ops.values(), overwrite)) and
            end < pos[id(destroyed)], "gated work order")
    require(trace.before(ops["B"], overwrite), "overwrite did not follow Direct B read")
    if separate:
        require(all(not trace.before(ops["A"], ops[name]) for name in ("B", "C")),
                "compatible reader or independent prefix waited for gated Compute")
        require(trace.before(ops["A"], overwrite) == pooled, "overwrite cross-queue dependency differs from placement")
    else:
        require(trace.before(ops["A"], overwrite), "single queue lost overwrite ordering")

    polls = dict(log_rows(data, "poll", ("status", "direct", "compute")))
    readers, writer = results["readers"], results["overwrite"]
    expected = {
        "direct_reader": dict(status=int(not separate), direct=readers["direct"], compute=0),
        "direct_overwrite": dict(status=int(not separate or pooled), direct=writer["direct"], compute=0),
    }
    if separate:
        expected["compute_reader"] = dict(status=1, direct=0, compute=readers["compute"])
    for label, fields in expected.items():
        require(polls.get(label) == fields, f"{label} completion status")
        native = one(select(guard, "poll", **fields), f"{label} native completion poll")
        require(pos[id(trace.command(overwrite))] < pos[id(native)], "gated poll preceded issued overwrite")

    shared_reps = {source["obj"], target["obj"]}
    representatives = shared_reps if pooled else {target["obj"]}
    read_pub = publication(trace, ops["A"], source, shared_reps if pooled else {source["obj"]}, 0)
    if separate or not pooled:
        publication(trace, ops["B"], target, representatives, 0)
    write_pub = publication(trace, overwrite, target, representatives, 1)
    require(write_pub["value"] == writer["direct"], "overwrite did not publish at the Direct tail")
    transitions = select(events, "barrier", g=overwrite["g"], res=target["res"], kind=1)
    require(transitions and all(whole(e, target) and trace.before(e, overwrite) for e in transitions) and
            any(e["after"] == COPY_DEST for e in transitions), "missing ordered whole-page overwrite barrier")
    if separate and pooled:
        fence, generation = trace.timelines[COMPUTE]
        first_transition = min(pos[id(trace.command(e))] for e in transitions)
        one([e for e in select(guard, "wait", g=overwrite["g"], q=DIRECT, ok=1, timeline=1,
                              fence=fence, gen=generation)
             if e["value"] >= read_pub["value"] and trace.key(ops["A"]) in trace.covers[id(e)] and
             pos[id(e)] < first_transition], "missing native wait on the other slice")
    return arm, opened, destroyed


def check_retirement(trace, results, samples, objects, source, target, pending_new, replacement, gate):
    for stage in ("pending", "completed"):
        require(slice_row(samples[stage], source)["pending"], f"A marked live in {stage}")
    retired = page_rows(samples["retired"])[source["page"]]
    require(retired["free"] == page_rows(samples["initial-held"])[source["page"]]["free"] + 80 and all(e["id"] != source["slice"] for e in retired["slices"]) and
            not slice_row(samples["retired"], target)["pending"], "slot retirement failed to free A alone")
    require(not slice_row(samples["reused"], replacement)["pending"] and
            (source["page"], source["offset"], source["gen"]) ==
            (replacement["page"], replacement["offset"], replacement["gen"]) and
            source["slice"] != replacement["slice"], "replacement did not reuse the range with a new slice generation")
    require(pending_new["page"] not in page_rows(samples["initial-held"]), "allocation reused a blocked range")

    events, pos = trace.events, trace.position
    arm, opened, destroyed = gate
    release = one(select(events, "pool_free", page=source["page"], slice=source["slice"], offset=source["offset"]),
                  "retired slice release")
    readers = results["readers"]
    slot = one(select(events, "slot", g=readers["g"]), "reader slot")["slot"]
    retire = one(select(events, "retire", slot=slot, direct=readers["direct"], compute=readers["compute"]),
                 "reader retirement")
    require(pos[id(arm)] < pos[id(pending_new)] < pos[id(opened)] < pos[id(retire)] < pos[id(release)] <
            pos[id(destroyed)] < pos[id(replacement)], "retirement or replacement escaped lifecycle window")

    concurrent = [name for name in objects if re.fullmatch(r"T[0-3]_[0-9]+", name)]
    require(set(concurrent) == {f"T{i}_{j}" for i in range(4) for j in range(32)}, "parallel fixture coverage")
    held = {e["id"] for page in samples["concurrent-held"]["persistentPages"] for e in page["slices"]}
    creations = [e for e in select(events, "pool_buffer") if e["slice"] in held]
    require(len(held) == 128 and len({locate(objects, name, creations)["slice"] for name in concurrent}) == len(held),
            "parallel allocations differed from the held inventory")
    require(not samples["concurrent-cleared"]["persistentPages"], "parallel release exceeded the empty-page budget")


def read_args(source, output):
    return ((source, SRV, 0), (output, UAV, 1))


def check_constant_isolation(trace, ops):
    # Constant uploads and the dispatches using them are recorded on
    # different lists. Resolve both through their actual queue submissions.
    uploads = select(trace.events, "bind", g=ops["A"]["g"], kind=1, internal=1, usage=COPY, write=1)
    require(len(uploads) == 2 and all(e["size"] == 8 and trace.command(e)["q"] == DIRECT for e in uploads),
            "transient constants are not isolated to Direct")
    require(sorted(e["batch"] for e in uploads) == sorted(ops[key]["batch"] for key in "BC"),
            "missing Direct constant upload")


def split_readers(trace, ops, separate, output):
    a, b, c = (ops[key] for key in "ABC")
    require(c["batch"] < b["batch"] and trace.before(c, b), "missing W1 write ordering")
    # There is also an incoming UAV barrier before C. Only the one
    # executed between these two dispatches orders their writes.
    edge = one([e for e in select(trace.events, "barrier", g=c["g"], res=output["res"], kind=1,
                                  before=ACCESS_UAV, after=ACCESS_UAV, src=SYNC_COMPUTE, dst=SYNC_COMPUTE)
                if whole(e, output) and trace.before(c, e) and trace.before(e, b)], "missing W1 UAV barrier")
    if separate:
        require(a["batch"] < b["batch"], "readers did not split across batches")
        require(not trace.before(a, b) and not trace.before(b, a), "independent readers serialized")
    return edge


def joined_release(trace, ops, buffer, acquire):
    release = one(select(trace.events, "barrier", g=acquire["g"], res=buffer["res"], kind=1,
                         before=ACCESS_SRV, after=NO_ACCESS, src=SYNC_COMPUTE, dst=0), "shared SRV release")
    require(whole(release, buffer) and trace.before(release, acquire) and
            acquire["before"] == NO_ACCESS and acquire["src"] == 0 and acquire["dst"] == SYNC_COPY,
            "broken release/acquire pair")
    require(all(trace.before(ops[key], release) for key in "AB"), "early shared SRV release")
    return release


def check_queues(data, events, allocations, samples, pooled, split, isolated, legacy=False):
    trace = gs.Timeline(events, "d3d12")
    graphs = graph_results(data, events, QUEUE_PHASES + (("tail",) if split else ()))
    objects = object_table(data)
    initial = [e for e in allocations if e["g"] < graphs["initial"]["g"]]
    a, b, c, w1, w2, extra, larger = (locate(objects, name, initial) for name in
                                      ("A", "B", "C", "W1", "W2", "extra-usage", "larger"))
    after = [e for e in allocations if e["g"] == graphs["overwrite"]["g"]]
    opened = one(select(events, "gate", action=1, ok=1), "gate release")
    pivot = trace.position[id(opened)]
    pending_new = locate(objects, "pending_new", [e for e in after if trace.position[id(e)] < pivot])
    replacement = locate(objects, "replacement", [e for e in after if trace.position[id(e)] > pivot])
    require(all(e["usage"] == 34 and e["size"] == 80 and bool(e["pooled"]) == pooled
                for e in (a, b, c, pending_new, replacement)), "eligibility or policy did not match real objects")
    require(all(not e["pooled"] for e in (w1, w2, extra)) and bool(larger["pooled"]) == (pooled and not legacy) and
            all(e["usage"] & 64 for e in (w1, w2)), "writable or unsupported allocation was pooled")
    if pooled:
        for key in ("gen", "page", "res", "heap", "start", "allocated"):
            require(a[key] == b[key], "A/B do not share the physical allocation")
        require(0 < a["offset"] and a["offset"] + 80 <= b["offset"], "A and B overlap or A has no suballocation base")
        held = page_rows(samples["initial-held"])
        require(set(held) == {a["page"], c["page"]}, "initial physical pages")
        if legacy:
            disjoint((a, c, w1, w2, extra, larger, pending_new))
            require(all(not p["free"] for p in held.values()), "historical queue pages not full")
        else:
            disjoint((a, c, w1, w2, extra, pending_new))
            require(c["page"] == larger["page"] and larger["size"] == 160, "larger input not sharing C")
            require(all(p["free"] == 15 and p["tail"] == 1 and p["largest"] < 80 for p in held.values()),
                    "controlled pages were not full before the retirement check")
    else:
        disjoint((a, b, c, w1, w2, extra, larger, pending_new))
    require(not samples["cleared"]["persistentPages"] and not samples["baseline"]["persistentPages"],
            "baseline or final pool exceeded the empty-page budget")
    for marker in ("uav_rejected", "pending_alive", "completed_alive", "retired_expired"):
        require(f"[gs-pool] {marker}=1\n" in data, f"missing runtime assertion {marker}")

    separate = bool(graphs["prepare"]["compute"])
    require(f"[gs-pool] separate_compute={int(separate)}\n" in data, "actual compute mapping")
    async_queue = COMPUTE if separate else DIRECT
    copies(trace, graphs["initial"]["g"], [(a, 0, 80), (b, 0, 80), (c, 0, 80)])
    copies(trace, graphs["partial"]["g"], [(a, 12, 4)])
    shaders(trace, graphs["dual_read"]["g"], [
        (DIRECT, ((a, SRV, 0), (b, SRV, 0), (w1, UAV, 1)), "two inputs"),
        (DIRECT, read_args(a, w1), "read and write"),
    ])
    shaders(trace, graphs["dual_write"]["g"], [(DIRECT, ((w1, UAV, 1), (w2, UAV, 1)), "two outputs")])
    expected = [(DIRECT, read_args(b, w1), "B"), (DIRECT, read_args(c, w1), "C"), (async_queue, read_args(a, w2), "A")]
    shaders(trace, graphs["prepare"]["g"], expected)
    readers = shaders(trace, graphs["readers"]["g"], expected)
    overwrite, = copies(trace, graphs["overwrite"]["g"], [(b, 0, 80)])
    gate = gate_evidence(data, trace, graphs, readers, overwrite, a, b, separate, pooled)
    if pooled:
        check_retirement(trace, graphs, samples, objects, a, b, pending_new, replacement, gate)
    reuse_copy, = copies(trace, graphs["reuse_upload"]["g"], [(replacement, 0, 80)])
    reuse = shaders(trace, graphs["reuse_read"]["g"], [(async_queue, read_args(replacement, w2), "new A")])["new A"]
    if pooled:
        one([e for e in select(events, "barrier", g=reuse_copy["g"], res=b["res"], kind=1,
                               before=COPY_DEST, after=COPY_DEST)
             if whole(e, b) and trace.before(overwrite, e) and trace.before(e, reuse_copy)],
            "slice reuse lost the previously published whole-page copy state")
    require(any(whole(e, replacement) and trace.before(reuse_copy, e) and trace.before(e, reuse)
                for e in select(events, "barrier", g=reuse["g"], res=replacement["res"], kind=1, after=ACCESS_SRV)),
            "replacement did not acquire the published copy")
    if isolated:
        check_constant_isolation(trace, readers)
    if split:
        edge = split_readers(trace, readers, separate, w1)
        without_edge = gs.Timeline([e for e in events if e is not edge], "d3d12")
        gs.reject(lambda: split_readers(without_edge, readers, separate, w1), "missing W1 UAV barrier")
        tail = graphs["tail"]
        ops = shaders(trace, tail["g"], [(DIRECT, read_args(b, w1), "B"), (DIRECT, read_args(c, w1), "C"),
                                         (async_queue, read_args(replacement, w2), "A")])
        if isolated:
            check_constant_isolation(trace, ops)
        split_readers(trace, ops, separate, w1)
        copy, = copies(trace, tail["g"], [(b, 0, 80)])
        acquire = one(select(events, "barrier", g=tail["g"], res=b["res"], kind=1, after=COPY_DEST),
                      "tail copy transition")
        require(whole(acquire, b) and trace.before(acquire, copy) and
                all(trace.before(ops[key], acquire) for key in "AB"), "missing reader before whole-page acquire")
        if separate:
            release = joined_release(trace, ops, b, acquire)
            # Remove only the join. The wait before the acquire still
            # covers A, so a check of the acquire alone would accept it.
            wait = one(select(events, "wait", g=tail["g"], q=DIRECT, timeline=0, ok=1,
                              submit=trace.command(release)["submit"]), "release wait control")
            without_join = gs.Timeline([e for e in events if e is not wait], "d3d12")
            require(all(without_join.before(ops[key], acquire) for key in "AB"), "control lost acquire ordering")
            gs.reject(lambda: joined_release(without_join, ops, b, acquire), "early shared SRV release")
        pub = publication(trace, copy, b, {replacement["obj"], b["obj"]}, 1)
        require(pub["value"] == tail["direct"], "missing tail copy publication")
    queue_readbacks(data, split)
    result = dict(coverage="cross-queue" if separate else "single-queue order",
                  pageA=a["page"], pageB=b["page"], pageC=c["page"], offsetA=a["offset"], offsetB=b["offset"],
                  barriers=len(select(events, "barrier", kind=1)), queueWaits=len(select(events, "wait", ok=1)))
    if split:
        result["negativeControls"] = 1 + int(separate)
    if isolated:
        result["isolatedConstants"] = True
    return result


def check_growth(data, events, allocations, samples):
    trace = gs.Timeline(events, "d3d12")
    graphs = graph_results(data, events, ("growth",))
    objects = object_table(data)
    fallback, recovered = (locate(objects, name, allocations) for name in ("fallback", "growth_retry"))
    fail = one(select(events, "pool_fallback", reason="growth"), "injected growth fallback")
    rollback = one([e for e in select(events, "pool_page_close") if trace.position[id(e)] < trace.position[id(fail)]],
                   "failed growth page rollback")
    require(not fallback["pooled"] and recovered["pooled"] and
            trace.position[id(fail)] < trace.position[id(fallback)] < trace.position[id(recovered)] and
            rollback["page"] != recovered["page"] and recovered["offset"] == 0, "growth retry or independent fallback")
    disjoint((fallback, recovered))
    for stage in ("baseline", "fallback", "cleared"):
        require(not samples[stage]["persistentPages"], f"{stage} retained a growth page")
    require(set(page_rows(samples["growth-retry"])) == {recovered["page"]} and
            not slice_row(samples["growth-retry"], recovered)["pending"], "retry did not publish exactly one new slice")
    copies(trace, graphs["growth"]["g"], [(fallback, 0, 80), (recovered, 0, 80)])
    readbacks(data, dict(fallback=words(1100), growth_retry=words(2100)))
    return dict(rolledBackPage=rollback["page"], replacementPage=recovered["page"])


def check_signal(data, events, allocations, samples):
    trace = gs.Timeline(events, "d3d12")
    graphs = graph_results(data, events, ("fault_init", "signal"))
    objects = object_table(data)
    a, neighbor, output, fresh = (locate(objects, name, allocations) for name in
                                  ("fault_A", "fault_neighbor", "fault_out", "after_signal"))
    require(a["pooled"] and neighbor["pooled"] and a["page"] == neighbor["page"] and a["res"] == neighbor["res"] and
            not fresh["pooled"] and fresh["res"] != a["res"] and fresh["gen"] == a["gen"],
            "unknown signal failed to isolate the next allocation")
    disjoint((a, output, fresh))
    g = graphs["signal"]["g"]
    shaders(trace, g, [(COMPUTE, read_args(a, output), "reader")])
    copies(trace, g, [(neighbor, 0, 80)])
    failed = one(select(events, "signal", g=g, q=DIRECT, ok=0, timeline=1), "failed native signal")
    seal = one(select(events, "pool_seal", g=g, page=a["page"]), "failed page seal")
    slot = one(select(events, "slot", g=g), "faulted execution slot")["slot"]
    retire = one(select(events, "retire", g=g, slot=slot), "faulted execution retirement")
    shutdown = one(select(events, "pool_page_close", g=g, page=a["page"]), "faulted page close")
    release = one(select(events, "pool_free", g=g, page=a["page"], slice=a["slice"]), "faulted source slice release")
    prefix = one(select(events, "poll", g=g, status=0, compute=graphs["signal"]["compute"], direct=0),
                 "successfully signaled prefix")
    pos = trace.position
    require(pos[id(failed)] < pos[id(seal)] < pos[id(prefix)] < pos[id(fresh)] <
            pos[id(retire)] < pos[id(release)] < pos[id(shutdown)] and
            not select(events, "publish", g=g, q=DIRECT), "failed work escaped quarantine or published state")
    for sample in samples.values():
        pages = page_rows(sample)
        require(set(pages) == {a["page"]} and pages[a["page"]]["sealed"] and pages[a["page"]]["pending"] == 160 and
                all(slice_row(sample, obj)["pending"] for obj in (a, neighbor)) and
                any(ctx["state"] == "unknown" and a["slice"] in ctx["retainedSlices"] for ctx in sample["contexts"]),
                "unknown slot or slice retention")
    require("[gs-pool] signal_shutdown=1\n" in data, "quarantined wrapper did not expire on shutdown")
    return dict(sealedPage=a["page"], fallbackPage=fresh["page"])


def check_readback(mode, data, events, allocations, samples):
    trace = gs.Timeline(events, "d3d12")
    graphs = graph_results(data, events, ("readback_init",))
    objects = object_table(data)
    src, neighbor, fresh = (locate(objects, name, allocations)
                            for name in ("readback_A", "readback_B", "readback_new"))
    require(src["pooled"] and neighbor["pooled"] and src["offset"] > 0 and src["page"] == neighbor["page"]
            and not fresh["pooled"] and fresh["res"] != src["res"], "readback did not isolate a shared page")
    disjoint((src, fresh))
    copies(trace, graphs["readback_init"]["g"], [(src, 0, 80)])
    pos = trace.position
    execute = one(select(events, "readback_execute", obj=src["obj"], offset=src["offset"], size=80, closed=1),
                  "submitted buffer readback")
    retire = one(select(events, "retire", g=graphs["readback_init"]["g"]), "completed upload slot")
    hold = one(select(events, "readback_hold", obj=src["obj"], wait=int(mode == "readback-wait")),
               "expected readback failure point")
    require(all(hold[field] for field in ("staging", "allocator", "commands", "fence")), "missing readback owners")
    signals = select(events, "readback_signal")
    require(len(signals) == int(mode == "readback-wait") and all(
        e["obj"] == src["obj"] and e["value"] and pos[id(execute)] < pos[id(e)] < pos[id(hold)]
        for e in signals), "failed signal entered wait or wait failed before signal")
    seal = one(select(events, "pool_seal", page=src["page"]), "readback seal")
    drain = one([e for e in select(events, "drain") if pos[id(e)] > pos[id(fresh)]], "readback shutdown drain")
    release = one(select(events, "readback_release", obj=src["obj"]), "release of readback owners")
    free = one(select(events, "pool_free", slice=src["slice"]), "release of readback slice")
    order = [pos[id(e)] for e in (retire, execute, hold, seal, fresh, drain, release, free)]
    require(order == sorted(order), "readback quarantine order")
    for label, sample in samples.items():
        page = page_rows(sample)[src["page"]]
        require(page["sealed"] == (label == "held-readback") and page["live"] == 160
                and not page["pending"] and not slice_row(sample, src)["pending"], "incorrect readback retention")
    require("[gs-pool] readback_null=1 unchanged_bytes=80 held=1\n" in data
            and "[gs-pool] readback_shutdown=1\n" in data, "missing sentinel or shutdown evidence")
    return dict(submitted=True, signaled=bool(signals), sealedPage=src["page"], fallbackPage=fresh["page"])


def check_rebuild(data, events, allocations):
    trace = gs.Timeline(events, "d3d12")
    graphs = graph_results(data, events, ("fresh",))
    objects = object_table(data)
    old = locate(objects, "old", [e for e in allocations if e["gen"] != graphs["fresh"]["gen"]])
    fresh = locate(objects, "fresh", [e for e in allocations if e["gen"] == graphs["fresh"]["gen"]])
    old_end = one(select(events, "pool_page_close", page=old["page"], gen=old["gen"]), "old generation close")
    old_drain = [e for e in select(events, "drain", g=0) if trace.position[id(e)] < trace.position[id(old_end)]]
    require(old["pooled"] and fresh["pooled"] and old["page"] != fresh["page"] and old["slice"] != fresh["slice"] and
            old_drain and trace.position[id(old_end)] < trace.position[id(fresh)], "shutdown/rebuild retained old page generation")
    for key in ("old_alive", "old_foreign", "old_expired"):
        require(f"[gs-pool] {key}=1\n" in data, f"missing rebuild evidence {key}")
    copies(trace, graphs["fresh"]["g"], [(fresh, 0, 80)])
    readbacks(data, dict(fresh=words(3100)))
    return dict(oldGeneration=old["gen"], freshGeneration=fresh["gen"])


def check_views(path, token, expected):
    rows = path.read_text(encoding="ascii").splitlines()
    require(rows and rows[0] == f"run {token}", "descriptor capture identity")
    live, acquired, freed = {}, {}, {}
    pending = None
    tickets = set()
    for index, row in enumerate(rows[1:]):
        op, generation, page, slot, ticket, kind, name = row.split()
        loc, key = (generation, page, slot), (name, kind)
        value = (ticket, key)
        require(key in expected and int(ticket) > 0 and 0 <= int(slot) < 1024, "unknown shader descriptor")
        if pending is not None:
            require(op == "copy" and pending == (loc, value), "descriptor bind omitted view copy")
            pending = None
        elif op == "acquire":
            require(loc not in live and ticket not in tickets and key not in acquired, "descriptor allocated twice")
            live[loc] = value
            acquired[key] = index
            tickets.add(ticket)
            pending = (loc, value)
        elif op == "hit":
            require(live.get(loc) == value, "stale shader descriptor")
            pending = (loc, value)
        elif op == "free":
            require(live.pop(loc, None) == value, "stale descriptor release")
            freed[key] = index
        else:
            raise ValueError(f"unexpected descriptor operation {op}")
    require(set(acquired) == set(freed) == expected and not live and pending is None, "descriptor lifecycle is incomplete")
    if ("replacement", "SRV") in acquired:
        require(freed["A", "SRV"] < acquired["replacement", "SRV"] < freed["B", "SRV"],
                "replacement reused the retired A interval before its view was released")
    return len(tickets)


def check_mixed(data, events, samples, allocations):
    trace = gs.Timeline(events, "d3d12")
    graphs = graph_results(data, events, ("upload", "patch", "bounds", "consume"))
    intents = log_rows(data, "intent", ("count", "stride", "usage"))
    requests = select(events, "pool_request")
    objects = object_table(data)
    require(len(intents) == len(requests) == len(allocations) + 3 and len(objects) == len(allocations),
            "missing caller intents")
    expected = dict(neighbor5=(1, 40), neighbor3=(2, 24), neighbor1=(1, 64), raw80=(2, 80),
                    equal=(4, 40), a40=(3, 40), a80=(2, 80), a48=(3, 48), a64=(1, 64), b64=(3, 64),
                    result=(10, 4))
    odd = objects["vary1"]["stride"] // 8
    require(7 <= odd <= 53 and odd % 2, "generated odd factor")
    expected.update(vary1=(3 + odd % 5, 8 * odd), vary2=(4 + odd % 3, 4 * odd), vary3=(2, 16 * odd))
    uploads = [name for name in expected if name != "result"]
    expected.update({f"quarter{i}": (4096, 4) for i in range(4)})
    expected.update(second=(2048, 4), fit=(6144, 4), exact=(8192, 4), above=(8193, 4),
                    zero=(0, 4), overflow=(2**64 - 1, 12), invalidStride=(1, 2052))
    require(list(expected) == [k for k, _ in intents], "mixed workload changed")
    buffers = {}
    for (label, intent), request in zip(intents, requests):
        require((intent["count"], intent["stride"]) == expected[label] and intent["usage"] == (114 if label == "result" else 34)
                and all(request[k] == v for k, v in intent.items()), f"caller request mismatch {label}")
        if label in objects:
            buffers[label] = locate(objects, label, [e for e in allocations if e["request"] == request["request"]])
    def page(key):
        return buffers[key]["page"]
    require(page("quarter0") == page("quarter3") == page("exact") != page("second") == page("fit")
            and not buffers["above"]["pooled"], "cross-page fragmented allocation or two-copy boundary")
    require(page("a40") == page("a80") == page("equal") != page("a48")
            and page("vary1") == page("vary2") == page("vary3"), "compatible occupancy")
    for output, active in (("result", uploads), ("above", ("quarter3", "second", "fit", "exact"))):
        for name in active:
            disjoint((buffers[output], buffers[name]))
    copies(trace, graphs["upload"]["g"], [(buffers[n], 0, buffers[n]["size"]) for n in uploads])
    copies(trace, graphs["patch"]["g"], [(buffers["a80"], 156, 4)])
    bound = ["a40", "a80", "a48", "a64", "b64"]
    args = [(buffers[k], SRV, 0) for k in bound] + [(buffers["result"], UAV, 1)]
    shaders(trace, graphs["consume"]["g"], [(DIRECT, args, "mixed")])
    for name in bound:
        e = buffers[name]
        require(e["offset"] and select(events, "pool_srv", g=graphs["consume"]["g"], res=e["res"], first=e["offset"] // e["stride"],
                                        count=e["count"], stride=e["stride"]), f"native SRV {name}")
    values = {k: tuple(range(i * 10000, i * 10000 + buffers[k]["size"] // 4)) for i, k in enumerate(uploads, 1)}
    values["a80"] = (*values["a80"][:-1], 912345)
    values["result"] = tuple(v for name in bound for v in (values[name][0], values[name][-1]))
    readbacks(data, values)
    for label in ("baseline", "mixed-cleared", "cleared"):
        require(not samples[label]["persistentPages"], f"{label} leftover page")
    stages = {phase: [{**{key: page[key] for key in ("id", "unit", "live", "pending", "free", "largest",
                                                      "padding", "tail", "frozen", "capacity", "allocated")},
                       "utilization": (page["live"] + page["pending"]) / page["capacity"]}
                      for page in snapshot["persistentPages"]] for phase, snapshot in samples.items()}
    return dict(generatedUnit=odd, actualPages={k: page(k) for k in buffers}, stages=stages,
                barriers=len(select(events, "barrier", kind=1)), queueWaits=len(select(events, "wait", ok=1)))


def mixed_controls(data, events, samples, config):
    import copy
    def changed(tag, **fields):
        target = select(events, tag)[0]
        return [dict(e, **fields) if e is target else e for e in events]
    def verify(rows):
        verify_case("mixed", data, rows, samples)
    last = select(events, "pool_buffer")[-1]
    verify_damaged = [
        (changed("pool_buffer", count=2, stride=20), "wrong request outcome"),
        (changed("pool_buffer", pooled=0), "unjustified placement"),
        ([e for e in events if e is not last], "incomplete requests"),
        (changed("pool_buffer", reserved=41), "wrong request outcome"),
        ([dict(e, count=1, stride=1) if e["tag"] == "pool_srv" else e for e in events], "native SRV"),
    ]
    same = select(events, "pool_buffer")[3]
    verify_damaged.append(([dict(e, page=9999999, res=9999999, heap=0, reason="new_class") if e is same else e
                            for e in events], "unnecessary page"))
    # The fifth allocation would start inside the preceding two-element range.
    overlap = select(events, "pool_buffer")[4]
    verify_damaged.append(([dict(e, offset=same["offset"] + 40) if e is overlap else e for e in events],
                           "overlapping reservations"))
    for rows, reason in verify_damaged:
        gs.reject(lambda: verify(rows), reason)
    def wrong_bucket(s):
        group = next(g for g in s["groups"] if g["source"] == gs.memory.SLICE_SOURCE and g["bucket"] == "256")
        group["bucket"] = "128"
    def wrong_unit(s):
        page = next(p for p in s["persistentPages"] if p["unit"] == 5)
        page["slices"][0]["stride"] = page["unit"]
    changes = [(lambda s: s.pop("poolFormat"), "persistent pool format"),
               (wrong_bucket, "bucket"), (wrong_unit, "persistent slice"),
               (lambda s: s["persistentPages"][0].update(padding=1), "persistent page padding")]
    for operation, text in changes:
        altered = copy.deepcopy(samples)
        operation(altered["mixed-held"])
        gs.reject(lambda: gs.memory.check_samples(config, list(altered.values()), phases=list(samples)), text)
    rows = select(events, "pool_buffer")
    output = one([e for e in rows if e["usage"] == 114], "mixed output")
    above = one([e for e in rows if e["reason"] == "capacity"], "dedicated boundary")
    fit = one([e for e in rows if e["size"] == 24576], "active second page")
    require(fit["heap"], "expected placed structured page")
    for target, fields, reason in (
            (output, dict(page=rows[0]["page"]), "exclusive physical identities overlap"),
            (above, dict(res=fit["res"]), "exclusive physical identities overlap"),
            (above, dict(heap=fit["heap"], start=fit["start"]), "placed physical allocations overlap")):
        gs.reject(lambda: verify([dict(e, **fields) if e is target else e for e in events]), reason)
    altered = copy.deepcopy(samples)
    altered["mixed-held"]["persistentPages"][0]["allocated"] += 65536
    gs.reject(lambda: verify_case("mixed", data, events, altered), "snapshot disagrees with native placement")
    print("mixed: rejected page, resource, heap interval and physical charge corruption")
    return len(verify_damaged) + len(changes) + 4


def check_native_errors(data, events, samples, allocations):
    baseline = samples["baseline"]

    def totals(s):
        local = one([d for d in s["domains"] if d["domain"] == "local" and d["allocator"] == "main"],
                    "main/local domain")
        return (local["allocated"], *(sum(g[field] for g in s["groups"] if g["purpose"] == "buffer")
                                      for field in ("objects", "allocations", "requested")))

    expected = [("shared", dict(count=3, stride=24, usage=34))] * 2 + [
        ("dedicated", dict(count=8193, stride=4, usage=34))] * 2
    require(log_rows(data, "intent", ("count", "stride", "usage")) == expected and
            re.findall(r"^\[gs-pool\] caught=(\w+)$", data, re.M) == ["shared", "dedicated"], "native caller evidence")
    require(not select(events, "pool_fallback") and len(allocations) == 2, "unexpected native fallback")
    ordered = [e for e in events if e["tag"] in ("pool_request", "pool_inject", "pool_error", "pool_buffer")]
    require([e["tag"] for e in ordered] ==
            ["pool_request", "pool_inject", "pool_error", "pool_request", "pool_buffer"] * 2,
            "native error sequence")
    objects = object_table(data)
    for index, (label, decision, stage) in enumerate((("shared", "new_class", "page_allocation"),
                                                      ("dedicated", "capacity", "dedicated_allocation"))):
        request, fault, error, retry, result = ordered[index * 5:index * 5 + 5]
        require(all(req[k] == v for req in (request, retry) for k, v in expected[index * 2][1].items())
                and all(e[k] == request[k] for k in ("pool", "gen") for e in (fault, error, retry, result))
                and fault["request"] == request["request"] == error["request"] == index * 2 + 1
                and fault["shared"] == result["pooled"] == int(not index), "native injection identity")
        require((error["decision"], error["stage"], error["reason"], error["hr"]) ==
                (decision, stage, "hresult", 0x80004005), "incorrect native error attribution")
        require(locate(objects, label, allocations) is result and result["reason"] == decision, "native retry identity")
        for phase in ("failed", "released"):
            snapshot = samples[label + "-" + phase]
            require(not snapshot["persistentPages"] and totals(snapshot) == totals(baseline),
                    "native failure or release leaked storage")
        held = samples[label + "-held"]
        delta = tuple(a - b for a, b in zip(totals(held), totals(baseline)))
        require(delta == (result["allocated"], 1, 1, result["size"]), "native retry allocation delta")
    return dict(errors=2, retries=2)


def verify_case(mode, data, events, samples, isolated=False, legacy=False):
    data = re.sub(r"\x1b\[[0-9;]*m", "", data)
    require(f"[gs-pool] case={mode}\n" in data and f"[gs-pool] pass={mode}\n" in data and
            f"[gs-pool] enabled={int(mode != 'exclusive')} tight_alignment=0\n" in data, "actual allocator policy")
    if legacy:
        require(not any(e["tag"] in ("pool_request", "pool_error", "pool_snapshot", "pool_srv") for e in events)
                and all(not {"request", "pool", "stride", "count", "reserved", "reason", "ns"}.intersection(e)
                        for e in select(events, "pool_buffer")), "mixed pool trace formats")
    cost = {} if legacy else replay(mode, events, samples)
    allocations = allocation_history(events, legacy)
    match_snapshot(samples, allocations)
    if mode == "native":
        return check_native_errors(data, events, samples, allocations)
    if mode == "mixed":
        return dict(**check_mixed(data, events, samples, allocations), **cost)
    if mode in ("pooled", "exclusive", "split"):
        return check_queues(data, events, allocations, samples, mode != "exclusive", mode == "split", isolated, legacy)
    if mode == "growth":
        return check_growth(data, events, allocations, samples)
    if mode == "signal":
        return check_signal(data, events, allocations, samples)
    if mode.startswith("readback-"):
        return check_readback(mode, data, events, allocations, samples)
    return check_rebuild(data, events, allocations)


def negative_controls(data, events, samples, coverage, legacy=False):
    data = re.sub(r"\x1b\[[0-9;]*m", "", data)
    trace = gs.Timeline(events, "d3d12")
    results = graph_results(data, events, QUEUE_PHASES)
    overwrite = results["overwrite"]["g"]
    bind = one(select(events, "bind", g=overwrite, kind=1, usage=COPY, write=1, internal=0), "overwrite control")

    def check(modified_data, modified_events):
        verify_case("pooled", modified_data, modified_events, samples, legacy=legacy)

    gs.reject(lambda: check(data, [dict(e, offset=e["offset"] + 80) if e is bind else e for e in events]),
              "GPU binding differs from created slice")
    gs.reject(lambda: check(data.replace("readback=partial_A 100", "readback=partial_A 99"), events), "full-word readbacks")
    count = 2
    if coverage == "cross-queue":
        fence, _ = trace.timelines[COMPUTE]
        gs.reject(lambda: check(data, [e for e in events if not (
            e["tag"] == "wait" and e["g"] == overwrite and e["fence"] == fence)]),
            "overwrite cross-queue dependency differs from placement")
        count += 1
    return count


def suite(root, offline, split_readers_enabled, isolated, legacy=False, native=False):
    require(not legacy or offline, "legacy-format requires --offline")
    if not offline:
        gs.manifest(root)
    build = gs.read(root / "build.json")["config"]
    require("CA_SHADER_LIFETIME_PROBES:BOOL=ON" in build and "CMAKE_BUILD_TYPE:STRING=RelWithDebInfo" in build,
            "RelWithDebInfo probe build required")
    result = {}
    cases = dict(SAMPLES)
    if legacy:
        del cases["mixed"]
    if split_readers_enabled:
        cases["split"] = SAMPLES["pooled"]
    if native:
        require(not legacy, "native and legacy-format are mutually exclusive")
        cases = {"native": ("baseline", "shared-failed", "shared-held", "shared-released", "dedicated-failed",
                            "dedicated-held", "dedicated-released")}
    if offline:
        expected = gs.read(root / "summary.json")
        require(set(expected) == set(cases) and all((root / k).is_dir() == (k in cases)
                and (root / f"{k}.json").is_file() == (k in cases) for k in (*SAMPLES, "split", "native")),
                "case inventory or format mismatch (pre-RA-02 archives require --offline --legacy-format)")
    for mode, phases in cases.items():
        folder = root / mode
        env = gs.read(folder.with_suffix(".json"))["env"] if offline else {}
        run = env["CASCADED_GPU_MEMORY_RUN"] if offline else secrets.token_hex(16)
        view = env["CASCADED_VIEW_RUN"] if offline else secrets.token_hex(16)
        require(re.fullmatch(r"[a-f0-9]{32}", run) and re.fullmatch(r"[a-f0-9]{32}", view), "invalid capture identity")
        extra = dict(CASCADED_POOL_CASE=mode, CASCADED_D3D12_BUFFER_POOL="0" if mode == "exclusive" else "1",
                     CASCADED_POOL_FAIL="native" if native else str(int(mode == "growth")), CASCADED_GPU_MEMORY_REPORT="memory.json",
                     CASCADED_GPU_MEMORY_RUN=run, CASCADED_GPU_MEMORY_BACKEND="d3d12",
                     CASCADED_VIEW_CASE="rebuild" if mode == "rebuild" else "pool", CASCADED_VIEW_RUN=view)
        data, events = gs.evidence(root, mode, "d3d12", TEST, offline, **extra)
        config = dict(test=TEST, backend="d3d12", enabled=True, schema=2, poolFormat=2, run=run, environment=extra)
        raw = gs.memory.read(folder / "memory.json") if phases else []
        if legacy:
            del config["poolFormat"]
            require(all("poolFormat" not in s for s in raw), "mixed pool snapshot formats")
        samples = gs.memory.check_samples(config, raw, phases=list(phases)) if phases else {}
        result[mode] = verify_case(mode, data, events, samples, isolated, legacy)
        if mode == "native":
            first, second = select(events, "pool_error")
            for field in ("decision", "stage", "reason", "hr"):
                invalid = [dict(e, **{field: second[field] if field in ("decision", "stage") else 0})
                           if e is first else e for e in events]
                gs.reject(lambda: verify_case(mode, data, invalid, samples), "incorrect native error attribution")
            result[mode]["negativeControls"] = 4
        if mode == "mixed":
            result[mode]["negativeControls"] = mixed_controls(re.sub(r"\x1b\[[0-9;]*m", "", data), events, samples, config)
        if mode in ("pooled", "exclusive", "split"):
            roles = {(name, "SRV") for name in ("A", "B", "C", "replacement")} | {("W1", "UAV"), ("W2", "UAV")}
            result[mode]["viewTickets"] = check_views(folder / "views.log", view, roles)
        if mode == "signal":
            result[mode]["viewTickets"] = check_views(folder / "views.log", view, {("fault_A", "SRV"), ("fault_out", "UAV")})
        if mode == "pooled":
            result[mode]["negativeControls"] = negative_controls(data, events, samples, result[mode]["coverage"], legacy)
        print(f"{mode}: {result[mode]}", flush=True)
    if legacy:
        require(result == expected, "historical summary mismatch")
    if not offline:
        gs.write(root / "summary.json", result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--offline", action="store_true")
    parser.add_argument("--split-readers", action="store_true", help="require the cross-batch reader regression")
    parser.add_argument("--isolated-constants", action="store_true",
                        help="also require independent constants when replaying captures from the new fixture")
    parser.add_argument("--legacy-format", action="store_true", help="read historical GM-06C fixed-slot evidence only")
    parser.add_argument("--native-errors", action="store_true", help="run the separate allocation boundary fault case")
    args = parser.parse_args()
    if args.legacy_format and not args.offline:
        parser.error("--legacy-format requires --offline")
    summary = gs.read(args.results / "summary.json") if args.legacy_format else {}
    suite(args.results, args.offline, args.split_readers or not args.legacy_format or (args.results / "split").is_dir(),
          args.isolated_constants or not args.legacy_format or summary.get("pooled", {}).get("isolatedConstants", False),
          args.legacy_format, args.native_errors)
