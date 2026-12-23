"""GS-02 cross-graph dependencies, lifetime and failed-prefix checks."""
import argparse
from pathlib import Path
import re

import check_gpu_sync as base
import gpu_sync as gs
from gpu_sync import Timeline, one, require, select


def binding(t, op, write, batch=0):
    g = op["g"]
    if t.api == "d3d12":
        b = one(select(t.events, "bind", g=g, cmd=op["cmd"], internal=0,
                       kind=1, write=write), "external descriptor")
        require(t.before(b, op) and b["size"] == 16 and b["usage"] == 1 + write, "buffer view")
    else:
        u = one(select(t.events, "use", g=g, batch=batch, kind=1, write=write), "shader buffer")
        b = one(select(t.events, "bind", g=g, res=u["res"], external=1), "native binding")
        require(u["q"] == t.command(op)["q"] and u["access"] == (96 if write else 32)
                and b["end"] - b["begin"] >= 16, "Vulkan access")
    return b


def handoff(t, source, dest, res, before, after):
    barriers = select(t.events, "barrier", kind=1, g=dest["g"], res=res)
    src, dst = t.command(source), t.command(dest)
    release = one([r for r in barriers if r["before"] & before and not r["after"]], "release")
    acquire = one([r for r in barriers if not r["before"] and r["after"] & after], "acquire")
    require(src["family"] != dst["family"] and
            all((t.command(r)["q"], t.command(r)["family"]) == (cmd["q"], cmd["family"])
                for r, cmd in ((release, src), (acquire, dst))) and
            all((r["sfamily"], r["dfamily"]) == (src["family"], dst["family"]) and
                r["offset"] == 0 and r["size"] >= 16 for r in (release, acquire))
            and release["size"] == acquire["size"] and release["src"] & (2048 | 65536)
            and acquire["dst"] & (2048 | 65536) and t.before(source, release)
            and t.before(release, acquire) and t.before(acquire, dest), "ownership handoff")
    waits = [w for w in select(t.events, "wait", submit=t.command(acquire)["submit"], ok=1)
             if w["stage"] & (65536 | 2048) and t.key(release) in t.covers.get(id(w), ())]
    require(waits, "wait stage")
    return release, acquire, waits


def overwrite(t, x, b, c, d):
    change = one(select(t.events, "barrier", g=d["g"], res=x["res"], before=128, after=16), "SRV to UAV")
    require(change["src"] & 129 and change["dst"] & 129 and change["offset"] == 0 and change["size"] >= 16
            and t.before(b, change) and t.before(c, change) and t.before(change, d), "overwrite barrier")
    return change


def write_to_read(t, buf, old, new):
    """Find every effective same-queue path, including a post-dispatch Vulkan memory barrier."""
    dx = t.api == "d3d12"
    compute = 129 if dx else 65536 | 2048
    q = t.command(old)["q"]
    require(q == t.command(new)["q"], "unexpected reader queue")
    paths = []
    for row in select(t.events, "barrier"):
        if row["kind"] == 1:
            if row["res"] != buf["res"] or row["offset"] or row["size"] < 16:
                continue
            if not dx and (row["sfamily"] != 0xffffffff or row["dfamily"] != 0xffffffff):
                continue
        elif dx or row["kind"] != 0:
            continue
        if dx:
            valid = row["before"] == 16 and row["after"] == 128
        else:
            valid = row["before"] & (64 | 65536) and row["after"] & (32 | 32768)
        if (valid and row["src"] & compute and row["dst"] & compute
                and t.command(row)["q"] == q and t.before(old, row) and t.before(row, new)):
            paths.append(row)
    require(paths, "read visibility")
    return paths


def check_read_paths(t, buf, old, new):
    paths = write_to_read(t, buf, old, new)

    def check(keep=None, **changes):
        rows = [dict(r, **changes) if r is keep else r for r in t.events
                if r is keep or not any(r is p for p in paths)]
        write_to_read(Timeline(rows, t.api), buf, old, new)

    gs.reject(check, "read visibility")
    for row in paths:
        check(row)  # Either path alone is sufficient.
        changes = [dict(src=0), dict(dst=0), dict(before=0), dict(after=0)]
        if row["kind"] == 1:
            changes.extend((dict(size=12), dict(offset=4)))
        for delta in changes:
            gs.reject(lambda: check(row, **delta), "read visibility")


def reader_visibility(t, x, a, prepare, b, c, d, e):
    """The SRV preparation really reads X, so it can carry the ownership transfer."""
    barriers, waits = [], []
    require(t.command(prepare)["q"] == t.command(b)["q"] and t.before(prepare, b), "prepare before B")
    if t.api == "d3d12":
        require(t.before(prepare, c), "prepare before C")
        barriers.append(overwrite(t, x, b, c, d))
    else:
        for old, new, before, after in ((a, c, 64, 32), (c, prepare, 32, 32), (b, d, 32, 64)):
            release, acquire, covered = handoff(t, old, new, x["res"], before, after)
            barriers.extend((release, acquire))
            waits.append(covered)
    return barriers, waits


def reader_controls(t, x, a, prepare, b, c, d, e):
    if t.api == "d3d12":
        check_read_paths(t, x, a, prepare)
    check_read_paths(t, x, d, e)
    args = x, a, prepare, b, c, d, e
    barriers, waits = reader_visibility(t, *args)

    def reject(rows, reason):
        gs.reject(lambda: reader_visibility(Timeline(rows, t.api), *args), reason)

    for row in barriers:
        if t.api == "vulkan":
            release = bool(row["before"])
            missing = "release" if release else "acquire"
            invalid = "ownership handoff"
            changes = [dict(sfamily=row["dfamily"]), {"src" if release else "dst": 8192}]
        else:
            missing = "SRV to UAV"
            invalid = "overwrite barrier"
            changes = [dict(src=0), dict(dst=0)]
        reject([r for r in t.events if r is not row], missing)
        for delta in (dict(size=12), dict(offset=4), *changes):
            reject([dict(r, **delta) if r is row else r for r in t.events], invalid)
    for group in waits:
        reject([dict(r, stage=8192) if r in group else r for r in t.events], "wait stage")


def queue_case(data, events, api, mode, ordinary, collapsed=False):
    t = Timeline(events, api)
    dx = api == "d3d12"
    phases = re.findall(r"\[gs-queue\] begin=(.*?) index=(\d+) case=(\w+) ordinary=(\d+)", data)
    require(len(phases) == len(select(events, "begin")) and
            all((int(i), case, entry) == (n, mode, ordinary)
                for n, (_, i, case, entry) in enumerate(phases, 1)), "phase mapping")
    if mode == "sequence":
        import gpu_sync_sequence
        result = gpu_sync_sequence.check(data, events, api)
        topology = select(events, "samefamily")
        require(bool(topology) == collapsed, "unexpected family override")
        if collapsed:
            require([(r["g"], r["passes"], r["requested"]) for r in topology] ==
                    [(1, 0, 0), (2, 1, 0), (3, 1, 1), (4, 2, 2), (5, 0, 0)]
                    and all(r["effective"] == -1 and r["timeline"] == 1 and
                            r["graphics"] != r["original"] for r in topology), "same-family branch")
            require(all(e["q"] == 1 for e in events if e["tag"] in ("signal", "publish", "submit", "list"))
                    and all(e["family"] == topology[0]["graphics"] for e in select(events, "submit"))
                    and all(b.get("sfamily") == b.get("dfamily") for b in select(events, "barrier")),
                    "queue alias leakage")
            result["controlled"] = topology
        return result

    def graph(label):
        return int(one([i for phase, i, _, _ in phases if phase.startswith(label)], label))

    def dispatch(label):
        return one(select(events, "dispatch", g=graph(label)), label)

    require(all(e["status"] == 3 and not e["error"] for e in select(events, "end")), "graph failure")
    gates = select(events, "gate")
    require([e["action"] for e in gates] in ([0, 1, 2], [3, 1, 2]) and
            len({e["fence"] for e in gates if e["ok"]}) == 1 and all(e["ok"] for e in gates)
            and "gate released=1 deadline=0" in data and "gate destroyed=1" in data, "gate cleanup")
    arm, opened, _ = (t.position[id(e)] for e in gates)
    require(not select(events[arm:opened], "contextwait") and not select(events[arm:opened], "slotwait"),
            "CPU wait inside competition")
    if mode.startswith("reader"):
        a, b, c, d, e = map(dispatch, ("A ", "B ", "C ", "D ", "E "))
        q = 1 if mode == "readerDirect" else 2
        require([t.command(op)["q"] for op in (a, b, c, d, e)] == [q, q, 3-q, 3-q, 3-q],
                "reader rotation")
        require(arm < t.position[id(b)] < t.position[id(d)] < opened < t.position[id(e)]
                and "query=B gated status=1" in data and "query=D actual overwrite queue status=1" in data,
                "missing pending competition")
        x = binding(t, a, 1)
        prepare = dispatch("prepare B SRV")
        for op, write in ((a, 1), (prepare, 0), (b, 0), (c, 0), (d, 1), (e, 0)):
            buf = binding(t, op, write)
            require((buf["obj"], buf["res"]) == (x["obj"], x["res"]), "changed X")
            t.published(op, buf["obj"])
        require(all(t.before(left, right) for left, right in ((a, b), (a, c), (b, d), (c, d), (d, e))),
                "reader fan-in")
        if dx:
            require(not t.before(b, c) and not t.before(c, b) and "query=C independent status=0" in data,
                    "compatible readers serialized")
            # The pending reader and the independent reader have separate constant buffers in one heap.
            pair = [one(select(events, "bind", g=op["g"], internal=1, write=1), "parameter upload")
                    for op in (b, c)]
        else:
            require(t.before(c, b), "exclusive queue transfer")
            pair = [binding(t, op, 1) for op in (b, c)]
        reader_controls(t, x, a, prepare, b, c, d, e)
        u, v = pair
        require(u["heap"] and u["heap"] == v["heap"] and u["begin"] < u["end"] and v["begin"] < v["end"]
                and max(u["begin"], v["begin"]) >= min(u["end"], v["end"]), "same heap disjoint ranges")
        require(len({binding(t, op, 1)["res"] for op in (b, c, e)}) == 3, "overlapping witnesses")
        for name, values in (("B old", "113 115 117 121"), ("C old", "213 215 217 221"),
                             ("E new", "323 325 327 331")):
            require(f"readback={name} witness {values}" in data, name)
        if not dx:
            copies = [one(select(events, "dispatch", g=int(i)), "readback helper")
                      for phase, i, _, _ in phases if phase == "return-direct"]
            sources = [b] if q == 2 else [c, e]
            require(len(copies) == len(sources) == data.count("readback=return-direct "), "mirror count")
            for src, copy in zip(sources, copies):
                require(copy["g"] > e["g"] and t.before(src, copy) and t.command(copy)["q"] == 1
                        and binding(t, src, 1)["res"] == binding(t, copy, 0)["res"]
                        != binding(t, copy, 1)["res"], "mirror identity")
        return dict(blocked=q, readers="independent" if dx else "exclusive family transfer",
                    same_heap="constants" if dx else "outputs", witnesses=3)

    producer = dispatch("gated ")
    consumer = graph("independent prefix")
    ops = select(events, "dispatch", g=consumer)
    require(len(ops) == (3 if dx else 2) and all(t.command(o)["q"] == 1 for o in ops)
            and t.command(producer)["q"] == 2 and arm < t.position[id(producer)] < t.position[id(ops[-1])] < opened,
            "consumer structure")
    x = binding(t, producer, int(not dx))
    z = binding(t, ops[1], 1, 1)
    require(binding(t, ops[0], 0)["res"] != x["res"] == binding(t, ops[1], 0, 1)["res"]
            and z["res"] != x["res"], "prefix identity")
    separate = t.command(ops[0])["submit"] != t.command(ops[1])["submit"]
    require(t.before(producer, ops[-1]) and t.before(ops[0], ops[1]), "missing required wait")
    if dx:
        overwrite(t, x, producer, ops[1], ops[-1])
        require(binding(t, ops[-1], 1)["res"] == x["res"] and t.before(ops[1], ops[-1])
                and not t.before(producer, ops[1]) and not t.before(producer, ops[0]), "early wait for reader")
    else:
        handoff(t, producer, ops[1], x["res"], 64, 32)
        require(separate == (mode == "splitPrefix") and separate != t.before(producer, ops[0]),
                "merged/split wait boundary")
        if separate:
            require(z["heap"] and z["heap"] == x["heap"] and
                    max(z["begin"], x["begin"]) >= min(z["end"], x["end"]), "independent Z placement")
            require("query=independent prefix status=0" in data, "prefix did not advance")
    after = dispatch("completed production")
    # Direct pass 1 is the final write to Z. D3D12 pass 2 overwrites X instead.
    y = binding(t, after, 1)
    require(t.command(after)["q"] == 1 and y["res"] != z["res"] and y["obj"] != z["obj"]
            and all((r["res"], r["obj"]) == (z["res"], z["obj"])
                    for r in (binding(t, ops[0], 1), binding(t, after, 0))), "completed Z identity")
    t.published(ops[1], z["obj"])
    t.published(after, z["obj"])
    t.published(after, y["obj"])
    check_read_paths(t, z, ops[1], after)
    require(0 <= data.find("query=prefix consumer status=0") < data.find("begin=completed production point")
            < data.find("query=completed production point status=0")
            < data.find("readback=prefix X consumer 2013 2015 2017 2021")
            < data.find("readback=completed production witness 2023 2025 2027 2031"), "completed readback")
    if dx:
        require("readback=gated compatible old witness 513 515 517 521" in data
                and "readback=prefix overwrite 3403 3405 3407 3411" in data, "prefix witnesses")
    require(t.before(ops[-1], after) and not select(events, "contextwait", g=after["g"], drain=0)
            and not select(events, "slotwait", g=after["g"]), "completed production wait")
    return dict(separate=separate, wait_at_conflict=True, independent_point="query=independent prefix status=0" in data)

def fault(data, events, api, stage, ordinary, *, historical=False):
    t = Timeline(events, api)
    dx = api == "d3d12"
    g = 1 if dx else 2
    error = dict(submit=1, signal=2, wait=3)[stage]
    expected = 2 if stage == "signal" else 1
    marker = (f"[gs-fault] stage={stage} hit=1 ordinary={ordinary} submissions={expected} "
              f"submitted={3 if expected == 2 else 2} signaled=2 retry=isolated")
    require(data.count(marker) == 1 and len(select(events, "end")) == g+1, "fault injection and retry")
    failure = one(select(events, "end", g=g, status=4, error=error), "failed partial submission")
    retry = one(select(events, "end", g=g+1, status=2, error=error), "retry isolation")
    require(not [e for e in events if e["g"] >= g and (e["tag"] == "publish" or
                (e["g"] > g and e["tag"] in ("list", "wait", "signal")))], "failed publication or retry")
    issued = [c for c in t.commands.values() if c["g"] == g]
    require(len({e["submit"] for e in issued}) == expected and {e["q"] for e in issued} ==
            ({1, 2} if expected == 2 else {2}), "issued prefix")
    prefix = one([e for e in select(events, "signal", g=g, ok=1, q=2)
                  if e.get("timeline", e.get("kind")) == 1], "compute prefix signal")
    require(all(t.position[id(e)] < t.position[id(prefix)] for e in issued if e["q"] == 2), "early signal")
    if dx:
        require(failure["direct"] == 0 and failure["compute"] == prefix["value"], "unprotected prefix")
        poll = one(select(events, "poll", direct=0, compute=prefix["value"], status=0), "prefix completion")
        slot = one(select(events, "slot", g=g), "fault slot")
        retired = one(select(events, "retire", slot=slot["slot"]), "prefix retirement")
        pos = lambda e: t.position[id(e)]
        require(pos(failure) < pos(poll) < pos(retry) < pos(retired) and retired["buffers"] and retired["images"]
                and retired["computeFence"] == prefix["fence"] and retired["compute"] == prefix["value"],
                "prefix retention")
        if stage == "signal":
            require(any(pos(retry) < pos(r) < pos(retired) and r["direct"] and r["compute"]
                        for r in select(events, "drain")), "unconfirmed work retired before drain")
        if stage == "submit":
            one(select(events, "fault", stage="submit", prefix=1, q=1), "submit rejection")
        else:
            bad = one(select(events, stage, q=1, ok=0), "failed queue operation")
            if stage == "signal":
                require(all(t.position[id(e)] < t.position[id(bad)] for e in issued) and
                        not select(events, "wait", fence=bad["fence"], value=bad["value"]), "unissued fence")
    else:
        allocations = select(events, "bind", g=g, external=0)
        require(allocations and all(t.position[id(retry)] < t.position[id(one(
            select(events, "free", res=r["res"], kind=r["kind"]), "quarantined storage"))]
                                    for r in allocations), "failed prefix released early")
        rejected = one(select(events, "fault", stage="submit", g=g), "combined failure")
        group = [one(select(events, k, submit=rejected["submit"], ok=0, q=1), k)
                 for k in ("submit", "list", "wait", "signal")]
        require((group[2]["fence"], group[2]["value"]) == (prefix["fence"], prefix["value"])
                and not select(events, "wait", fence=group[3]["fence"], value=group[3]["value"], ok=1),
                "rejected wait or leaked signal")
        if historical:
            require(not select(events, "place_mode", g=g), "historical queue evidence expected")
        else:
            mode = one(select(events, "place_mode", g=g), "Vulkan failure placement mode")
            require(mode.get("version") == 2 and mode["reserved"] == 0, "Vulkan failure placement version")
            # Only the ownership release on Compute was accepted. The recorded
            # Direct batch (including the independent local operations) was rejected.
            cmd = group[1]["cmd"]
            require(not select(events, "list", ok=1, cmd=cmd, g=g), "rejected command was submitted")
            one(select(events, "record", g=g, cmd=cmd, batch=0, q=1), "rejected recording")
            vb = one(select(events, "bind", g=g, external=1, kind=1), "original external vertex")
            rt = one(select(events, "bind", g=g, external=1, kind=2), "original external target")
            one(select(events, "vertex", g=g, cmd=cmd, res=vb["res"]), "external vertex operand")
            one(select(events, "draw", g=g, cmd=cmd, count=3, instances=1), "original draw")
            one(select(events, "attachment", g=g, cmd=cmd, res=rt["res"], view=rt["view"],
                       owner=rt["obj"], clear=1), "external target operand")
            release = one(select(events, "barrier", g=g, res=vb["res"], cmd=one(issued, "Compute prefix")["cmd"]),
                          "accepted external release")
            acquire = one(select(events, "barrier", g=g, res=vb["res"], cmd=cmd), "rejected external acquire")
            require(release["sfamily"] != release["dfamily"] and
                    (release["sfamily"], release["dfamily"]) == (issued[0]["family"], group[1]["family"]) ==
                    (acquire["sfamily"], acquire["dfamily"]) and
                    release["before"] & 64 and acquire["after"] & 4, "external family transfer")
            image = one(select(allocations, "bind", kind=2), "quarantined image")
            buf = one(select(allocations, "bind", kind=1), "quarantined upload")
            one(select(events, "attachment", g=g, cmd=cmd, res=image["res"], owner=0, clear=1), "local clear")
            one(select(events, "copy", g=g, cmd=cmd, dst=buf["res"], dstoffset=0, size=16), "local copy")
            for b in allocations:
                place = one(select(events, "placement", g=g, obj=b["obj"], res=b["res"]), "local allocation")
                freed = one(select(events, "free", ownerg=g, res=b["res"], kind=b["kind"], obj=b["obj"]),
                            "failed executor resource")
                returned = one(select(events, "dealloc", ownerg=g, alloc=place["alloc"]), "failed executor pool")
                require(t.position[id(retry)] < t.position[id(freed)] < t.position[id(returned)],
                        "early failed executor release")
    return dict(submitted=expected, confirmed="compute", retry="isolated")


def suite(root, offline, *, historical=False):
    require(not historical or offline, "historical mode requires --offline")
    if not offline:
        gs.manifest(root)
    require("CA_SHADER_LIFETIME_PROBES:BOOL=ON" in gs.read(root / "build.json")["config"], "probe build")
    result = {}
    for api in gs.APIS:
        dx = api == "d3d12"

        def case(key, name, **extra):
            print(api, key, flush=True)
            return gs.evidence(root, api + "-" + key, api, name, offline, **extra)

        for ordinary in ("0", "1"):
            for mode in ["readerDirect", "readerCompute", "prefix", "sequence"] + ([] if dx else ["splitPrefix"]):
                key = mode + ordinary
                data, rows = case(key, "TestSyncQueues", CASCADED_GS_ORDINARY=ordinary, CASCADED_GS_CASE=mode)
                result[api + key] = queue_case(data, rows, api, mode, ordinary)
            if not dx:
                key = "collapsed" + ordinary
                data, rows = case(key, "TestSyncQueues", CASCADED_GS_ORDINARY=ordinary,
                                  CASCADED_GS_CASE="sequence", CASCADED_GS_SAME_FAMILY="1")
                result[api + key] = queue_case(data, rows, api, "sequence", ordinary, True)
            for stage in (["submit", "signal", "wait"] if dx else ["submit"]):
                key = stage + ordinary
                data, rows = case(key, base.QUEUES, CASCADED_GS_FAULT=stage, CASCADED_TEST_ORDINARY_HANDOFF=ordinary)
                result[api + key] = fault(data, rows, api, stage, ordinary, historical=historical)
                if not dx and not historical:
                    mode = one(select(rows, "place_mode", g=2), "Vulkan failure placement mode")
                    for replacement, reason in (([], "placement mode"), ([dict(mode, version=1)], "placement version")):
                        broken = [e for e in rows if e is not mode] + replacement
                        gs.reject(lambda: fault(data, broken, api, stage, ordinary), reason)
        data, rows = case("life", "TestSyncLifetime")
        import gpu_sync_lifetime
        result[api + "life"] = gpu_sync_lifetime.check(data, rows, api)
        data, rows = case("queues", base.QUEUES)
        require(all(x[3] for x in base.queues(data)), "asynchronous queues required for this matrix")
        result[api + "queues"] = base.check_queue(rows, api)
        data, rows = case("retire", base.RETIRE, CASCADED_GS_GATE="calibrate")
        result[api + "retire"] = base.retirement(data, rows, api)
        rejected = one(select(rows, "end", status=5, error=10), "recording rejection")["g"]
        require(all(not select(rows, tag, g=rejected) for tag in ("publish", "list", "signal", "wait"))
                and select(rows, "end", g=rejected+1, status=3), "recording failure leaked work or broke retry")
        data, rows = case("transfers", "TestDeferredGraphTransfers")
        require(select(rows, "end", status=3) and select(rows, "list"), "empty transfer regression")
        result[api + "transfers"] = len(select(rows, "end", status=3))
    if not offline:
        gs.write(root / "summary.json", result)
    print(len(result), "cases verified")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--offline", action="store_true")
    parser.add_argument("--historical", action="store_true", help="pre-GM-02B captures only")
    args = parser.parse_args()
    suite(args.results, args.offline, historical=args.historical)
