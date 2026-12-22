"""Offline evidence for the same-queue graph sequence."""

import re

from gpu_sync import Timeline, one, require, select


PHASES = (
    "seed upload",
    "sequence initial UAV write",
    "sequence next graph UAV update",
    "sequence same graph read then update",
    "sequence partial upload",
)
READBACKS = {
    "sequence before overwrite": (1113, 1115, 1117, 1121),
    "sequence after upload": (123, 0x91A2B3C4, 127, 131),
}


def log_record(data, message, fields):
    pattern = r"^\[gs-queue\] " + re.escape(message)
    pattern += "".join(r" " + field + r"=(\d+)" for field in fields) + "$"
    match = one(list(re.finditer(pattern, data, re.M)), message)
    return match.start(), dict(zip(fields, map(int, match.groups())))


def check_waits(trace, results, points):
    events = trace.events
    require(not any(e["tag"] in ("wait", "slotwait", "batchwait") for e in events),
            "unexpected sequence wait")
    require(all(r["batchWait"] == 0 for r in results), "sequence batch wait")
    waits = select(events, "contextwait")
    patch_end = one(select(events, "end", g=5), "patch end")
    position = trace.position
    require(all(position[id(e)] > position[id(patch_end)] for e in select(events, "drain")),
            "sequence drain before patch completion")
    require(len(waits) == sum(r["contextWait"] for r in results), "unexpected context wait")
    reuse = []
    for g, result in enumerate(results, 1):
        local = select(waits, "contextwait", g=g)
        require(len(local) == result["contextWait"] <= int(trace.api == "vulkan" and g in (4, 5)),
                "unexpected sequence context wait")
        if not local:
            continue
        wait = local[0]
        point = points[g-3]
        require(wait == dict(tag="contextwait", drain=0, status=0, direct=point, compute=0, g=g),
                "context wait must successfully target oldest slot")
        a, b, c = [one(select(events, "slot", g=i), "selected Vulkan slot") for i in range(g-2, g+1)]
        require({a["slot"], b["slot"]} == {0, 1} and c["slot"] == a["slot"]
                and c["context"] == a["context"] != b["context"], "Vulkan slot identity")
        for acquisition in (a, b):
            retires = select(events, "retire", slot=acquisition["slot"])
            end = one(select(events, "end", g=acquisition["g"]), "occupied slot graph end")
            require(position[id(acquisition)] < position[id(end)] < position[id(wait)]
                    and not any(position[id(acquisition)] < position[id(e)] < position[id(wait)] for e in retires),
                    "slot must still be occupied at wait")
        retire = one(select(events, "retire", slot=a["slot"], g=g, direct=point, compute=0, gen=trace.generation),
                     "oldest slot retirement")
        require(position[id(wait)] < position[id(retire)] < position[id(c)], "slot wait/retire/reuse order")
        reuse.append(dict(slot=a["slot"], direct=point))
    return reuse


def check_operations(trace):
    events = trace.events
    api = trace.api

    def shader(g, batch, access):
        if api == "d3d12":
            dispatch = one(select(events, "dispatch", g=g, batch=batch + 1), "dispatch")
            args = select(events, "bind", g=g, cmd=dispatch["cmd"], internal=0)
            for arg in args:
                require(arg["offset"] == 0 and arg["size"] == 16 and arg["stages"] == 32
                        and arg["usage"] == (2 if arg["write"] else 1) and trace.before(arg, dispatch),
                        "D3D12 shader binding")
        else:
            record = one(select(events, "record", g=g, batch=batch, q=1), "record")
            dispatch = one(select(events, "dispatch", g=g, cmd=record["cmd"], x=4, y=1, z=1), "dispatch")
            args = select(events, "use", g=g, batch=batch, q=1, kind=1)
            require(all(arg["access"] == (96 if arg["write"] else 32) for arg in args),
                    "Vulkan shader access")
        require(len(args) == 2, "shader binding count")
        arg = one([a for a in args if a["write"] == access], "read/write binding")
        return dispatch, identity(arg)

    def identity(arg):
        bind = arg
        if api == "vulkan":
            bind = one(select(events, "bind", g=arg["g"], res=arg["res"], external=1, kind=1),
                       "persistent Vulkan binding")
            require(bind["end"] - bind["begin"] >= 16, "Vulkan binding extent")
        require(bind["res"] and bind["obj"], "missing resource identity")
        return bind["res"], bind["obj"]

    def upload(g, offset, size):
        if api == "d3d12":
            op = one(select(events, "bind", g=g, internal=0), "D3D12 upload binding")
            require((op["usage"], op["write"], op["offset"], op["size"]) == (32, 1, offset, size),
                    "D3D12 upload range")
            return op, identity(op)
        op = one(select(events, "copy", g=g), "Vulkan upload copy")
        require((op["srcoffset"], op["dstoffset"], op["size"]) == (0, offset, size), "Vulkan copy range")
        use = one(select(events, "use", g=g, res=op["dst"], access=4096, write=1, q=1), "Vulkan upload access")
        return op, identity(use)

    seed_upload, seed = upload(1, 0, 16)
    first, x = shader(2, 0, 1)
    second, second_x = shader(3, 0, 1)
    read, read_x = shader(4, 0, 0)
    y_write, y = shader(4, 0, 1)
    update, update_x = shader(4, 1, 1)
    patch, patch_x = upload(5, 4, 4)
    require(x == second_x == read_x == update_x == patch_x and read is y_write
            and len({r[0] for r in (seed, x, y)}) == len({r[1] for r in (seed, x, y)}) == 3,
            "sequence resource identity")
    require(all(shader(g, b, 0)[1] == seed for g, b in ((2, 0), (3, 0), (4, 1))),
            "sequence seed binding")
    for op, resource in ((seed_upload, seed), (first, x), (second, x), (read, y), (update, x), (patch, x)):
        trace.published(op, resource[1])
    require(trace.before(seed_upload, first), "seed upload order")

    # API-specific state/access pairs for UAV WAW, UAV -> SRV, SRV -> UAV and UAV -> copy destination.
    transitions = ((16, 16), (16, 128), (128, 16), (16, 1024)) if api == "d3d12" else (
        (96, 96), (96, 32), (32, 96), (96, 4096))
    for a, b, (before, after) in zip((first, second, read, update), (second, read, update, patch), transitions):
        barriers = select(events, "barrier", g=b["g"], res=x[0], kind=1, before=before, after=after)
        compute, copy = (128 | 1, 512 | 1) if api == "d3d12" else (2048 | 65536, 4096 | 65536)
        require(any(e["offset"] == 0 and e["size"] >= 16 and e["src"] & compute
                    and e["dst"] & (copy if b is patch else compute) and trace.before(a, e) and trace.before(e, b)
                    for e in barriers), f"missing ordered X barrier {before} -> {after}")
    return dict(x=x[0], y=y[0], patch_offset=4, patch_size=4)


def check(data, events, api):
    """Validate the trace chain and every readback word in the sequence."""
    require(api in ("d3d12", "vulkan"), "unknown sequence backend")
    trace = Timeline(events, api)
    require([e["g"] for e in select(events, "begin")] == list(range(1, 6)), "sequence graph count")
    data = re.sub(r"\x1b\[[0-9;]*m", "", data)
    log_results = [log_record(data, f"result={phase}",
                              ("index", "status", "error", "submissions", "deferred", "direct", "compute",
                               "contextWait", "batchWait"))
                   for phase in PHASES]
    result_positions, results = zip(*log_results)
    points = [r["direct"] for r in results]
    require(all(a < b for a, b in zip([0] + points, points)), "sequence point order")
    require(set(trace.queues) == {1}, "sequence commands must use one native Direct queue")
    for g, result in enumerate(results, 1):
        require(result["index"] == g and result["deferred"] == 1 and result["status"] == 3
                and result["error"] == result["compute"] == 0, "sequence graph result")
        end = one(select(events, "end", g=g, status=3, error=0), "successful graph end")
        count = sum(lists[0]["g"] == g for lists in trace.submits.values())
        require(count == result["submissions"] > 0 and end.get("submits", count) == count,
                "sequence submission count")
        signal = one([e for e in select(events, "signal", g=g, q=1, ok=1, value=result["direct"])
                      if e.get("timeline", e.get("kind")) == 1], "sequence successful Direct point")
        require(trace.position[id(signal)] < trace.position[id(end)]
                and end.get("direct", result["direct"]) == result["direct"], "sequence result point")
    for i, label in ((0, "seed upload"), (4, "sequence upload")):
        query_position, query = log_record(data, f"query={label}", ("status", "direct", "compute"))
        require(query == dict(status=0, direct=points[i], compute=0), "sequence explicit completion")
        require(query_position > result_positions[i]
                and (i == 4 or query_position < result_positions[1]), "sequence completion timing")
    require(tuple(sorted(result_positions)) == result_positions
            and len(re.findall(r"^\[gs-queue\] query=", data, re.M)) == 2,
            "unexpected sequence query or result order")
    for label, expected in READBACKS.items():
        pattern = r"^\[gs-queue\] readback=" + re.escape(label) + r" ([0-9 ]+)$"
        match = one(list(re.finditer(pattern, data, re.M)), label)
        require(match.start() > query_position, "sequence readback before patch completion")
        actual = tuple(map(int, match.group(1).split()))
        require(actual == expected, f"{label}: unexpected words {actual}")

    return dict(points=points, readbacks=READBACKS, slot_reuse=check_waits(trace, results, points),
                **check_operations(trace))
