"""GM-06B D3D12 physical-buffer trace and content checks."""

import argparse
import re
from pathlib import Path

import gpu_sync as gs
from gpu_sync import one, require, select


DIRECT, COMPUTE = 1, 2  # EGPUQueueType
SRV, UAV, COPY = 1, 2, 32  # EResourceUsage
ACCESS_SRV, ACCESS_UAV, COPY_DEST, NO_ACCESS = 128, 16, 1024, 1 << 31
SYNC_COPY, SYNC_COMPUTE, SYNC_ALL = 512, 128, 1
PHASES = ("initial", "partial", "prepare", "readers", "overwrite", "conflict", "ordered")
READBACKS = {
    "partial_A": (11, 13, 101, 301),
    "partial_B": (201, 202, 31, 37),
    "readers_C": (301, 302, 131, 137),
    "readers_D": (1011, 1013, 1101, 1301),
    "overwrite_B": (401, 402, 403, 404),
    "rejected_A": (11, 13, 101, 301),
    "rejected_B": (401, 402, 403, 404),
    "rejected_C": (301, 302, 131, 137),
    "ordered_A": (11, 13, 101, 301),
    "ordered_C": (16, 18, 106, 306),
    "ordered_B": (1018, 1020, 1108, 1308),
}


def log_rows(data, name, fields):
    pattern = rf"^\[gs-physical\] {name}=([a-z_]+)" + "".join(rf" {f}=(\d+)" for f in fields) + "$"
    return [(m[1], dict(zip(fields, map(int, m.groups()[1:])))) for m in re.finditer(pattern, data, re.M)]


def graph_results(data, events):
    begins = select(events, "begin")
    rows = log_rows(data, "result", ("graph", "status", "error", "submissions", "deferred",
                                     "direct", "compute", "submitted", "signaled", "completed"))
    require(tuple(phase for phase, _ in rows) == PHASES and len(begins) == len(rows), "physical graph phases")
    results = {}
    for begin, (phase, result) in zip(begins, rows):
        g = begin["g"]
        end = one(select(events, "end", g=g), f"{phase} end")
        require(begin["graph"] == result["graph"] and begin["deferred"] == 1 and
                all(end[key] == result[key] for key in ("status", "error", "direct", "compute")),
                f"{phase} graph identity or result")
        lists = select(events, "list", g=g)
        require(len({e["submit"] for e in lists}) == result["submissions"], f"{phase} native submission count")
        if phase == "conflict":
            require((end["status"], end["error"]) == (2, 8) and not any(result[key] for key in
                    ("submissions", "direct", "compute", "submitted", "signaled", "completed")),
                    "conflict must reject before submission")
            require(not any(select(events, tag, g=g) for tag in
                            ("wait", "signal", "list", "publish", "dispatch", "bind", "barrier")),
                    "conflict graph leaked work or publication")
        else:
            require((end["status"], end["error"], result["deferred"]) == (3, 0, 1) and lists and
                    end["direct"] and result["submitted"] == result["signaled"], f"{phase} submission result")
        results[phase] = dict(result, g=g)
    return results


def whole(barrier):
    return barrier["offset"] == 0 and barrier["size"] in (32, (1 << 64) - 1)


def copy_ops(trace, g, ranges):
    copies = sorted(select(trace.events, "bind", g=g, kind=1, internal=0, usage=COPY, write=1),
                    key=lambda row: row["seq"])
    require([(e["obj"], e["offset"], e["size"]) for e in copies] == ranges,
            "physical copy order or byte ranges")
    require(all(e["res"] and trace.command(e)["q"] == DIRECT for e in copies), "physical copy submission")
    return copies


def shader_ops(trace, g, expected, offsets):
    prior = {}
    dispatches = select(trace.events, "dispatch", g=g)
    require(len(dispatches) == len(expected), "physical dispatch count")
    matched = {}
    for op in sorted(dispatches, key=lambda e: (e["batch"], e["pass"], e["seq"])):
        cmd = op["cmd"]
        args = [e for e in select(trace.events, "bind", g=g, cmd=cmd, kind=1, internal=0)
                if prior.get(cmd, 0) < e["seq"] < op["seq"]]
        prior[cmd] = op["seq"]
        require(len(args) == 2 and all(trace.before(arg, op) for arg in args), "physical dispatch binding count")
        read = one([e for e in args if (e["usage"], e["write"]) == (SRV, 0)], "physical read binding")
        write = one([e for e in args if (e["usage"], e["write"]) == (UAV, 1)], "physical write binding")
        key = (trace.command(op)["q"], read["obj"], write["obj"])
        require(key in expected and key not in matched and (read["res"], write["res"]) == expected[key],
                "physical dispatch effective roots or native identities")
        require(all(e["offset"] == offsets[e["obj"]] and e["size"] == 16 for e in args),
                "physical dispatch slice range")
        matched[key] = op
    return matched


def check_publication(trace, op, native, objects, write):
    q = trace.command(op)["q"]
    pub = one(select(trace.events, "publish", g=op["g"], res=native, q=q, write=write), "physical publication")
    require(pub["obj"] in objects, "publication lost the physical representative")
    trace.published(op, pub["obj"])
    return pub


def check_copies(trace, results, a, b):
    events = trace.events
    initial = copy_ops(trace, results["initial"]["g"], [(a, 0, 16), (b, 16, 16)])
    shared = initial[0]["res"]
    require(initial[1]["res"] == shared, "initial upload must target one shared resource")
    g = results["partial"]["g"]
    partial = copy_ops(trace, g, [(a, 8, 8), (b, 16, 8), (a, 12, 4)])
    cmd = trace.command(partial[0])["cmd"]
    require(all(e["res"] == shared and e["cmd"] == cmd and e["batch"] == partial[0]["batch"] for e in partial) and
            results["partial"]["submissions"] == 1, "partial copies must share one command list and one submission")
    barriers = []
    for first, second in zip(partial, partial[1:]):
        barriers.append(one([e for e in select(events, "barrier", g=g, cmd=cmd, res=shared, kind=1,
                                                before=COPY_DEST, after=COPY_DEST)
                             if whole(e) and e["src"] == e["dst"] == SYNC_COPY and
                             first["seq"] < e["seq"] < second["seq"] and
                             trace.before(first, e) and trace.before(e, second)], "inter-copy whole COPY barrier"))
    check_publication(trace, partial[-1], shared, {a, b}, 1)
    return shared, partial[-1], barriers


def check_acquire(trace, prep_direct, prep_compute, last_copy, shared):
    g = prep_direct["g"]
    acquire = one([e for e in select(trace.events, "barrier", g=g, res=shared, kind=1, after=ACCESS_SRV)
                   if whole(e) and e["dst"] & (SYNC_COMPUTE | SYNC_ALL) and
                   trace.before(e, prep_direct) and trace.before(e, prep_compute)], "common whole-resource SRV acquire")
    require(trace.before(last_copy, acquire), "common acquire before last copy")
    if acquire["before"] == NO_ACCESS:
        one([e for e in select(trace.events, "barrier", g=g, res=shared, kind=1, before=COPY_DEST, after=NO_ACCESS)
             if whole(e) and e["src"] & SYNC_COPY and trace.before(last_copy, e) and trace.before(e, acquire)],
            "copy release before common acquire")
    else:
        require(acquire["before"] == COPY_DEST and acquire["src"] & SYNC_COPY, "common acquire lost copy dependency")
    require(not trace.before(prep_direct, prep_compute) and not trace.before(prep_compute, prep_direct),
            "common acquire serialized its shader consumers")
    return acquire


def check_gated_overwrite(trace, data, results, reader_ops, shared, a, b, c, d):
    events, pos = trace.events, trace.position
    direct_read, compute_read = (reader_ops[key] for key in ((DIRECT, b, c), (COMPUTE, a, d)))
    require(not trace.before(direct_read, compute_read) and not trace.before(compute_read, direct_read),
            "compatible readers waited for another shader consumer")
    pubs = [check_publication(trace, op, shared, {a, b}, 0) for op in (direct_read, compute_read)]
    require(pubs[0]["obj"] == pubs[1]["obj"] and
            [e["value"] for e in pubs] == [results["readers"][q] for q in ("direct", "compute")],
            "physical readers were not published together at graph tails")
    g = results["overwrite"]["g"]
    overwrite = one(copy_ops(trace, g, [(b, 16, 16)]), "cross-graph overwrite")
    require(overwrite["res"] == shared, "overwrite lost the shared physical page")
    require(trace.before(direct_read, overwrite) and trace.before(compute_read, overwrite),
            "overwrite did not join both reader command lists")
    transitions = select(events, "barrier", g=g, res=shared, kind=1)
    require(transitions and all(whole(e) and trace.before(compute_read, e) and trace.before(e, overwrite)
                                for e in transitions) and any(e["after"] == COPY_DEST for e in transitions),
            "overwrite lacked ordered page barrier")
    first_consumer = min(pos[id(trace.command(e))] for e in transitions)
    compute_fence, generation = trace.timelines[COMPUTE]
    overwrite_wait = one([e for e in select(events, "wait", g=g, q=DIRECT, ok=1, timeline=1,
                                            fence=compute_fence, gen=generation)
                          if e["value"] >= pubs[1]["value"] and trace.key(compute_read) in trace.covers[id(e)] and
                          pos[id(e)] < first_consumer], "Direct overwrite GPU wait on the other slice's reader")
    check_publication(trace, overwrite, shared, {a, b}, 1)

    gate_start = one(select(events, "gate", action=0, q=COMPUTE, ok=1), "arm Compute gate")
    gate_open = one(select(events, "gate", action=1, fence=gate_start["fence"], ok=1), "open Compute gate")
    gate_close = one(select(events, "gate", action=2, fence=gate_start["fence"], ok=1), "retire Compute gate")
    require(pos[id(gate_start)] < pos[id(trace.command(compute_read))] < pos[id(overwrite_wait)] <
            pos[id(trace.command(overwrite))] < pos[id(gate_open)] < pos[id(gate_close)], "gate or measured work order")
    guarded = events[pos[id(gate_start)]:pos[id(gate_open)]]
    require(not any(e["tag"] in ("drain", "slotwait", "contextwait", "batchwait") for e in guarded),
            "CPU drain between gated reader and overwrite")
    polls = (("direct_reader", 0, results["readers"]["direct"], 0),
             ("compute_reader", 1, 0, results["readers"]["compute"]),
             ("direct_overwrite", 1, results["overwrite"]["direct"], 0))
    log_polls = log_rows(data, "poll", ("status", "direct", "compute"))
    for phase, status, direct, compute in polls:
        require(one([row for name, row in log_polls if name == phase], phase) ==
                dict(status=status, direct=direct, compute=compute), f"{phase} poll result")
        poll = one(select(guarded, "poll", status=status, direct=direct, compute=compute), phase + " native poll")
        require(pos[id(trace.command(overwrite))] < pos[id(poll)], f"{phase} must follow overwrite submission")
    return overwrite_wait


def check_dispatch_validation(trace, results, resources, a, b, c, d):
    shared, c_native, d_native = resources
    conflict = one(select(trace.events, "physical_conflict", g=results["conflict"]["g"]), "command conflict")
    require((conflict["pass"], conflict["command"]) == (0, 1) and conflict["left"] != conflict["right"] and
            {conflict["write_a"], conflict["write_b"]} == {0, 1}, "conflict failed to identify the overridden Dispatch")
    g = results["ordered"]["g"]
    ordered = shader_ops(trace, g, {(DIRECT, a, c): (shared, c_native), (DIRECT, d, b): (d_native, shared)},
                         {a: 0, b: 16, c: 0, d: 0})
    read, write = (ordered[key] for key in ((DIRECT, a, c), (DIRECT, d, b)))
    require(read["batch"] == write["batch"] and read["pass"] == write["pass"] and read["cmd"] == write["cmd"] and
            read["seq"] < write["seq"], "recovery Dispatches must stay in one pass")
    one([e for e in select(trace.events, "barrier", g=g, cmd=read["cmd"], res=shared, kind=1,
                           before=ACCESS_SRV, after=ACCESS_UAV)
         if whole(e) and e["src"] & (SYNC_COMPUTE | SYNC_ALL) and e["dst"] & (SYNC_COMPUTE | SYNC_ALL) and
         read["seq"] < e["seq"] < write["seq"] and trace.before(read, e) and trace.before(e, write)],
        "in-pass Dispatch barrier")
    check_publication(trace, write, shared, {a, b}, 1)


def check_probes(data, events):
    data = re.sub(r"\x1b\[[0-9;]*m", "", data)
    trace = gs.Timeline(events, "d3d12")
    results = graph_results(data, events)
    graphs = {phase: result["g"] for phase, result in results.items()}
    factory = one(select(events, "physical_cases", ok=1), "production predicate value cases")
    initial_begin = one(select(events, "begin", g=graphs["initial"]), "initial begin")
    require(trace.position[id(factory)] < trace.position[id(initial_begin)], "predicate case timing")
    objects = one(re.findall(r"^\[gs-physical\] objects A=(\d+) B=(\d+) C=(\d+) D=(\d+)$", data, re.M),
                  "physical logical objects")
    a, b, c, d = map(int, objects)
    require(all((a, b, c, d)) and len(set((a, b, c, d))) == 4, "distinct logical objects")
    shared, last_copy, copy_barriers = check_copies(trace, results, a, b)

    g = graphs["prepare"]
    c_native = one(select(events, "bind", g=g, obj=c, write=1, usage=UAV), "C independent UAV")["res"]
    d_native = one(select(events, "bind", g=g, obj=d, write=1, usage=UAV), "D independent UAV")["res"]
    require(all((c_native, d_native)) and len({shared, c_native, d_native}) == 3, "native output independence")
    reader_bindings = {(DIRECT, b, c): (shared, c_native), (COMPUTE, a, d): (shared, d_native)}
    offsets = {a: 0, b: 16, c: 0, d: 0}
    prepare_ops = shader_ops(trace, g, reader_bindings, offsets)
    acquire = check_acquire(trace, prepare_ops[DIRECT, b, c], prepare_ops[COMPUTE, a, d], last_copy, shared)
    reader_ops = shader_ops(trace, graphs["readers"], reader_bindings, offsets)
    overwrite_wait = check_gated_overwrite(trace, data, results, reader_ops, shared, a, b, c, d)
    check_dispatch_validation(trace, results, (shared, c_native, d_native), a, b, c, d)

    readbacks = [(name, tuple(map(int, values.split()))) for name, values in
                 re.findall(r"^\[gs-physical\] readback=([a-zA-Z_]+)((?: \d+){4})$", data, re.M)]
    require(readbacks == list(READBACKS.items()), "physical buffer full readback")
    return dict(graphs=graphs, native=shared, copy_barriers=[e["seq"] for e in copy_barriers],
                acquire=acquire["cmd"], compute_wait=overwrite_wait["value"], readbacks=len(readbacks))


def negative_controls(data, events, summary):
    partial = summary["graphs"]["partial"]
    overwrite = summary["graphs"]["overwrite"]
    conflict = summary["graphs"]["conflict"]
    barrier = one(select(events, "barrier", g=partial, res=summary["native"], seq=summary["copy_barriers"][0]),
                  "negative-control matched barrier")
    gs.reject(lambda: check_probes(data, [e for e in events if e is not barrier]), "inter-copy whole COPY barrier")
    without_wait = [e for e in events if not (e["g"] == overwrite and e["tag"] == "wait" and e.get("timeline") == 1)]
    gs.reject(lambda: check_probes(data, without_wait), "overwrite did not join both reader command lists")
    publication = one(select(events, "publish", g=overwrite, res=summary["native"]), "overwrite publication fixture")
    gs.reject(lambda: check_probes(data, events + [dict(publication, g=conflict)]),
              "conflict graph leaked work or publication")
    gs.reject(lambda: check_probes(data.replace("readback=partial_A 11", "readback=partial_A 12"), events),
              "physical buffer full readback")


def check_transfers(data, events):
    result = gs.memory.regression_evidence("TestGraphTransfers", data)
    capture = one(re.findall(r"\[upload-ranges\] PASS verifiedBytes=(\d+) pageBytes=65536 pageLimit=32 stats=checked", data),
                  "built-in upload range readback")
    require(int(capture) > 0, "built-in upload range readback empty")
    result["rangeBytes"] = int(capture)
    uploads = select(events, "bind", kind=1, usage=COPY, write=1, internal=0)
    require(any(e["offset"] and e["size"] and select(events, "list", g=e["g"], cmd=e["cmd"]) for e in uploads),
            "built-in upload ranges missing issued partial copies")
    return result


def suite(root, offline):
    if not offline:
        gs.manifest(root)
    build = gs.read(root / "build.json")["config"]
    require("CA_SHADER_LIFETIME_PROBES:BOOL=ON" in build and "CMAKE_BUILD_TYPE:STRING=RelWithDebInfo" in build,
            "RelWithDebInfo probe build required")
    data, events = gs.evidence(root, "d3d12-physical", "d3d12", "TestPhysicalBuffers", offline)
    physical = check_probes(data, events)
    ordered = physical["graphs"]["ordered"]
    attachment = one(select(events, "bind", g=ordered, kind=2, write=1), "empty batch attachment")
    require(select(events, "list", g=ordered, cmd=attachment["cmd"]) and
            not select(events, "draw", g=ordered) and
            not select(events, "bind", g=ordered, kind=1, usage=SRV, internal=1) and
            "[gs-physical] empty_batch=1 draws=0 clear_pixels=4096 rgba=255,0,255,255" in data,
            "empty draw batch must preserve clear only")
    negative_controls(data, events, physical)
    import secrets
    run = (gs.read(root/"d3d12-transfers.json")["env"]["CASCADED_GPU_MEMORY_RUN"]
           if offline else secrets.token_hex(16))
    data, events = gs.evidence(root, "d3d12-transfers", "d3d12", "TestGraphTransfers", offline,
                               CASCADED_GPU_MEMORY_REPORT="memory.json",
                               CASCADED_GPU_MEMORY_RUN=run, CASCADED_GPU_MEMORY_BACKEND="d3d12")
    result = dict(physical=physical, transfers=check_transfers(data, events), negative_controls=4)
    if not offline:
        gs.write(root / "summary.json", result)
    print("D3D12 physical-buffer and built-in transfer evidence verified")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--offline", action="store_true")
    args = parser.parse_args()
    suite(args.results, args.offline)
