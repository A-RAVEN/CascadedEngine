"""Evidence checks for version-1 GS-04 programs, independent of random generation."""
from collections import defaultdict
import re

from gpu_sync import Timeline, select, one, require
from check_gpu_alias_handoffs import dispatch_view


def lines(data, tag):
    data = re.sub(r"\x1b\[[0-9;]*m", "", data)
    for fields in re.findall(r"^\[gs-" + tag + r"\] (.*)$", data, re.M):
        yield {k: (int(v) if v.isdecimal() else v) for k, v in
               (s.split("=", 1) for s in fields.split())}


def readings(program, data):
    result = {}
    for row in lines(data, "read"):
        op = one([o for o in program["ops"] if o["op"] == "read" and o["id"] == row["id"]], "read id")
        require((row["r"], row["gen"]) == (op["r"], op["gen"]) and str(op["id"]) not in result, "read generation")
        result[str(op["id"])] = list(map(int, row["words"].split(",")))
    return result


def difference(program, expected, actual):
    require(expected.keys() == actual.keys(), "missing readback")
    for key, words in expected.items():
        require(len(words) == len(actual[key]), "short readback")
        for index, (wanted, got) in enumerate(zip(words, actual[key])):
            if got != wanted:
                signature = ["data", key, index]
                if program["kind"] == "words":
                    op = one([o for o in program["ops"] if str(o["id"]) == key], "read identity")
                    signature.extend((op["r"], op["gen"]))
                return dict(signature=signature, expected=wanted, actual=got)
    return None


def upload(t, op, g, wrapper):
    dx = t.api == "d3d12"
    b = one(select(t.events, "bind", g=g, kind=1, **({"obj": wrapper, "internal": 0, "usage": 32}
            if dx else {"wrapper": wrapper, "external": 1})), "upload binding")
    offset, size = op["offset"]*4, len(op["values"])*4
    native = b if dx else one(select(t.events, "copy", dst=b["res"], g=g), "upload copy")
    require(native["offset" if dx else "dstoffset"] == offset and native["size"] == size and
            t.command(native)["q"] == 1, "upload range")
    return native, b


def verified_order(t, old, new):
    if t.before(old, new):
        return True
    src = t.command(old)
    slot = one(select(t.events, "slot", g=old["g"]), "producer slot")
    field = "direct" if src["q"] == 1 else "compute"
    values = {s["value"] for s in select(t.events, "signal", g=old["g"], q=src["q"], ok=1)
              if s.get("timeline", s.get("kind")) == 1 and t.position[id(s)] > t.position[id(src)]}
    return any(r[field] in values and
               (r.get(field+"Fence") == t.timelines[src["q"]][0] if t.api == "d3d12"
                else r.get("gen") == t.generation) and t.position[id(src)] < t.position[id(r)] < t.position[id(new)]
               for r in select(t.events, "retire", slot=slot["slot"]))


def words(program, data, events, api):
    dx = api == "d3d12"
    t = Timeline(events, api)
    program_ops = program["ops"]
    maps = list(lines(data, "map"))
    require([m["id"] for m in maps] == [op["id"] for op in program_ops], "operation mapping")
    graphs = list(dict.fromkeys(o["g"] for o in program_ops if "g" in o))
    submits = list(lines(data, "submit"))
    require(len(graphs) == len(submits) == len(select(events, "end", status=3, error=0))
            and [m["g"] for m in submits] == graphs and list(lines(data, "wait")) ==
            [dict(g=g, status=0) for g in graphs], "incomplete graph execution")
    for g, submitted in enumerate(submits, 1):
        require(submitted["status"] == 3 and submitted["error"] == 0 and submitted["deferred"] == 1
                and submitted["submissions"] == len({c["submit"] for c in select(events, "list", g=g)}),
                "submission result")
        for q, field in ((1, "direct"), (2, "compute")):
            signals = [s["value"] for s in select(events, "signal", ok=1, g=g, q=q)
                       if s.get("timeline", s.get("kind")) == 1]
            require(submitted[field] == max(signals, default=0), "unconfirmed point")
    nbytes = program["words"]*4
    wrappers, identities, live, last_write = {}, {}, {}, {}
    readers = defaultdict(list)
    accesses = defaultdict(list)
    mappings, edges, partial, fans, faults = [], [], [], [], []
    for op, m in zip(program_ops, maps):
        key = op["r"], op["gen"]
        require(all(m[k] == op[k] for k in ("op", "r", "gen")) and m["g"] == op.get("g", 0), "operation identity")
        if op["op"] == "new":
            require(m["resource"] and m["resource"] not in live.values(), "live identity collision")
            live[key] = wrappers[key] = m["resource"]
        require(live[key] == m["resource"], "wrapper changed")
        if op["op"] == "free":
            del live[key]
        if "g" not in op:
            continue
        g = graphs.index(op["g"])+1
        if op["op"] == "put":
            native, binding = upload(t, op, g, m["resource"])
            operands = [(key, binding, "put")]
            if len(op["values"])*4 < nbytes:
                partial.append(op["id"])
        else:
            native = one(select(events, "dispatch", g=g, **{"pass": m["pass"]}), "dispatch mapping")
            require(t.command(native)["q"] == op["q"], "unexpected queue routing")
            a, b = dispatch_view(t, native, 0)
            source = op["src"], op["sg"]
            require(m["source"] == live[source] and (m["src"], m["sg"]) == source, "source identity")
            require((dx and a["size"] == b["size"] == nbytes) or
                    (not dx and native["x"] == program["words"] and native["y"] == native["z"] == 1),
                    "shader extent")
            operands = [(source, a, "read"), (key, b, "write")]
        queue = t.command(native)["q"]
        for obj, b, access in operands:
            res = b["res"]
            require(b.get("wrapper", b["obj"]) == wrappers[obj] and res and
                    identities.setdefault(obj, (res, b["obj"])) == (res, b["obj"]), "native binding identity")
            try:
                t.published(native, b["obj"])
            except ValueError as exc:
                faults.append(["publication", op["id"], *obj, str(exc)])
            mappings.append(dict(id=op["id"], object=list(obj), access=access, g=g, q=queue, res=res,
                                 heap=b["heap"], begin=b["begin"], end=b["end"]))
            prior = ([last_write[obj]] if obj in last_write else [])
            if access != "read":
                if len({q for _, _, q in readers[obj]}) == 2:
                    fans.append([op["id"], *[oid for oid, _, _ in readers[obj]]])
                prior += readers[obj]
                readers[obj] = []
                last_write[obj] = op["id"], native, queue
            else:
                readers[obj].append((op["id"], native, queue))
            for old_id, old, _ in prior:
                if not verified_order(t, old, native):
                    faults.append(["order", old_id, op["id"], *obj])
                edges.append([old_id, op["id"], *obj])
            if accesses[obj]:
                previous, previous_access, previous_id = accesses[obj][-1]
                try:
                    visibility(t, res, previous, previous_access, native, access, nbytes)
                except ValueError as exc:
                    faults.append(["visibility", previous_id, op["id"], *obj, str(exc)])
            accesses[obj].append((native, access, op["id"]))
    return dict(faults=faults, mappings=mappings, edges=edges, fan_in=fans, partial=partial,
                generations=sorted([list(k) for k in identities if k[1] > 1]))

def visibility(t, res, old, before, new, after, nbytes):
    label = before + " to " + after
    dx = t.api == "d3d12"
    masks = dict(put=1024, write=16, read=128) if dx else dict(put=4096, write=96, read=32)
    stages = dict(put=513, write=129, read=129) if dx else dict(put=69632, write=67584, read=67584)
    src, dst = t.command(old), t.command(new)
    crossing = src["q"] != dst["q"]
    if before == after == "read" and (dx or not crossing):
        return
    bars = select(t.events, "barrier", kind=1, g=new["g"], res=res)
    def valid(row):
        return (row["offset"] == 0 and row["size"] >= nbytes and t.before(row, new))
    dest = [b for b in bars if b["after"] == masks[after] and b["dst"] & stages[after] and valid(b)]
    if dx and crossing and not any(b["before"] == masks[before] for b in dest):
        # Cross-queue copy and UAV producers can transition via NO_ACCESS.
        acquire = one([b for b in dest if b["before"] == 1 << 31], label+" acquire")
        release = one([b for b in bars if b["before"] == masks[before] and b["after"] == 1 << 31
                       and b["src"] & stages[before]], label+" release")
        require(t.before(old, release) and t.before(release, acquire) and
                (release["offset"], release["size"]) == (acquire["offset"], acquire["size"]), label)
        return
    if not dx and crossing:
        families = (src["family"], dst["family"])
        def transfer(row):
            return (row["sfamily"], row["dfamily"]) == families
        acquire = one([b for b in dest if not b["before"] and transfer(b)], label+" acquire")
        release = one([b for b in bars if transfer(b) and b["before"] == masks[before]
                       and not b["after"] and b["src"] & stages[before]], label+" release")
        require(t.before(old, release) and t.before(release, acquire)
                and (release["offset"], release["size"]) == (acquire["offset"], acquire["size"]) and
                any(w["stage"] & stages[after] and t.key(release) in t.covers.get(id(w), ())
                    for w in select(t.events, "wait", ok=1, submit=t.command(acquire)["submit"])), label)
        return
    require(any(b["before"] == masks[before] and b["src"] & stages[before] and verified_order(t, old, b)
                for b in dest), label)
