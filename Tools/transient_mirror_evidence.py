"""Join the detailed public workload record to native operations and queue ordering."""
from collections import Counter

import check_gpu_alias_handoffs as handoff
import gpu_sync as gs
from gpu_sync import one, require, select
from transient_interval_replay import intervals
from transient_render_evidence import operands


def caller(data):
    rows = []
    for line in data.splitlines():
        if "[F-AUDIT] " not in line:
            continue
        r = {}
        for token in line.split("[F-AUDIT] ", 1)[1].split():
            key, value = token.split("=", 1)
            require(key not in r, "duplicate caller field")
            r[key] = int(value) if value.lstrip("-").isdigit() else value
        r["tag"] = r.pop("event")
        rows.append(r)
    return rows


def reference(c, index):
    kind, size, count, seed = (c[k] for k in ("kind", "size", "count", "seed"))
    if kind in ("image", "stagger-image"):
        return []
    values = []
    if kind in ("sampled", "sampled-stagger"):
        for i in range(count):
            for j in range(256):
                x = (2*(j % 16)+1)*size//32
                values.append(0xff0000ff if x < size//3 or x >= size-size//3 else
                              0xffff0000 | (32 + (seed + 37*i) % 192))
    elif kind in ("queue", "queue-independent"):
        chained = kind == "queue"
        start = seed + (0 if chained else 65537*index)
        bias = (index+1)*(index+2)//2 if chained else index+1
        values = [start+j+bias for j in range(size*count//4)]
    else:
        for i in range(count):
            source = i % max(1, count//4) if kind == "frequency-hot" else i
            nbytes = c["height"] if kind in ("mixed", "mixed-grouped") and source % 2 else size
            bias = 17*(i+1) if kind in ("frequency", "frequency-hot") else 0
            for j in range((nbytes+3)//4):
                value = seed + 65537*source + bias + j
                if 4*(j+1) > nbytes:
                    value &= (1 << (8*(nbytes % 4))) - 1
                values.append(value + i+1)
    return values


def bound_buffers(t, dispatch):
    """Read the actual descriptor writes associated with this command and dispatch."""
    current, table = handoff.descriptor_context(t, dispatch)
    if t.api == "d3d12":
        bound = select(current, "bind", kind=1, internal=0)
        return [one([r for r in bound if r["write"] == write], "native shader argument") for write in (0, 1)]
    batch = handoff.vulkan_record(t, dispatch)["batch"]
    queue = t.command(dispatch)["q"]
    by_role = {}
    for descriptor in select(t.events, "storage", g=dispatch["g"], table=table):
        resource = descriptor["res"]
        access = one(select(t.events, "use", g=dispatch["g"], res=resource, batch=batch, q=queue, kind=1),
                     "shader access")
        binding = one(select(t.events, "bind", g=dispatch["g"], res=resource, external=1), "native shader buffer")
        require(access["write"] not in by_role and descriptor["offset"] == 0,
                "duplicate descriptor access or shifted shader view")
        by_role[access["write"]] = binding
    return by_role[0], by_role[1]


def copies(t, g, upload):
    expected = Counter((o["destination"], o["offset"], o["bytes"]) for o in upload)
    actual = Counter()
    if t.api == "d3d12":
        bases = {r["obj"]: r["base"] for r in select(t.events, "gbuffer", g=g)}
        pending = {}
        for r in t.events:
            if r["g"] != g:
                continue
            if r["tag"] == "bind" and (r["kind"], r["usage"], r["write"]) == (1, 32, 1):
                t.command(r)
                if r["internal"]:
                    require(r["cmd"] not in pending, f"graph {g}: unclassified internal transfer")
                    pending[r["cmd"]] = r
                else:
                    require(t.command(r)["q"] == 1, f"graph {g}: external upload not submitted on Direct")
                    actual[r["obj"], r["offset"], r["size"]] += 1
            elif r["tag"] in ("cbcopy", "gcopy"):
                bound = pending.pop(r["cmd"])
                require((bound["res"], bound["size"], bound["batch"], bound["offset"]) ==
                        (r["res"], r["size"], r["batch"], r["dst"] if r["tag"] == "cbcopy" else r["offset"]),
                        f"graph {g}: native copy command and descriptor differ")
                if r["tag"] == "gcopy":
                    require(r["obj"] == bound["obj"], f"graph {g}: internal upload identity")
                    require(t.command(bound)["q"] == 1, f"graph {g}: internal upload not submitted on Direct")
                    actual[r["obj"], r["offset"]-bases.get(r["obj"], 0), r["size"]] += 1
        require(not pending, f"graph {g}: missing native transfer/cbuffer receipt")
    else:
        by_id = {r["obj"]: r["handle"] for r in select(t.events, "graph_handle", g=g, kind=1)}
        handles = {}
        for r in select(t.events, "bind", g=g, kind=1):
            handle = r.get("wrapper") if r["external"] else by_id.get(r["obj"])
            if handle is not None:
                require(handles.setdefault(r["res"], handle) == handle, f"graph {g}: ambiguous buffer binding")
        for r in select(t.events, "copy", g=g):
            require(t.command(r)["q"] == 1, f"graph {g}: upload not submitted on Direct")
            actual[handles[r["dst"]], r["dstoffset"], r["size"]] += 1
    require(actual == expected, f"graph {g}: native upload object, offset or size differs")


def source_signals(t):
    history, matched = {}, {}
    for r in t.queue_events():
        if r["tag"] == "list":
            continue
        signals = history.setdefault((r["fence"], r["gen"]), [])
        if r["tag"] == "signal":
            signals.append(r)
        else:
            first = next(s for s in signals if s["value"] >= r["value"])
            matched[id(r)] = first
            if r.get("kind") == 0:
                signals.clear()
    return matched


def prior_retirement(t, old, target):
    src, dst = t.command(old), t.command(target)
    slot = one(select(t.events, "slot", g=old["g"]), "producer slot")["slot"]
    field = {1: "direct", 2: "compute"}[src["q"]]
    for s in select(t.events, "signal", g=old["g"], q=src["q"], ok=1):
        if s.get("timeline", s.get("kind")) != 1 or t.key(old) not in next(
                prefix for value, prefix, _ in t.signals[(s["fence"], s["gen"])] if value == s["value"]):
            continue
        for r in select(t.events, "retire", slot=slot, **{field: s["value"]}):
            ownership = (r[field+"Fence"] == s["fence"] if t.api == "d3d12" else
                         r["gen"] == s["gen"] and r["device"] == one(select(t.events, "begin", g=old["g"]), "producer device")["device"])
            if ownership and s["serial"] < r["serial"] < dst["serial"]:
                return r["serial"]
    return None


def scoped_wait(t, wait, old, dispatch):
    actual = t.command(dispatch)
    issued_before = (t.position[id(wait)] < t.position[id(actual)] if t.api == "d3d12"
                     else wait["submit"] <= actual["submit"])
    visible = t.api == "d3d12" or bool(wait["stage"] & (handoff.VK_ALL_COMMANDS | handoff.VK_COMPUTE_SHADER))
    return wait["q"] == actual["q"] and issued_before and visible and t.key(old) in t.covers.get(id(wait), ())


def logical_queue(t, graphs, calls, case):
    chained = case["kind"] == "queue"
    records = []
    signals = source_signals(t)
    for g, receipt in graphs:
        rep, i = receipt["rep"], receipt["graph"]
        if i == 0:
            last = {}
        cpu = calls[(rep, i)]
        upload = one(select(cpu, "op", op="upload"), "logical upload")
        op = one(select(cpu, "op", op="dispatch"), "logical dispatch")
        dispatch = one(select(t.events, "dispatch", g=g), "native dispatch")
        read, write = bound_buffers(t, dispatch)
        key = "obj" if t.api == "d3d12" else "wrapper"
        require((read[key], write[key]) == (op["source"], op["destination"]) and read["res"] != write["res"],
                f"graph {g}: shader descriptor identity")
        arg = upload["destination"]
        if t.api == "d3d12":
            copy = one(select(t.events, "bind", g=g, obj=arg, kind=1, usage=32, write=1), "native upload copy")
            dest = copy["res"]
        else:
            dest = one(select(t.events, "bind", g=g, wrapper=arg, external=1), "upload target")["res"]
            copy = one(select(t.events, "copy", g=g, dst=dest), "native buffer copy")
        nbytes = case["size"] * case["count"]
        require(copy["size"] == upload["bytes"] == op["bytes"] == nbytes and
                upload["offset"] == op["offset"] == 0, f"graph {g}: actual transfer extent")
        require(arg not in last and write[key] not in last, f"graph {g}: fresh logical resources")
        last[arg] = (copy, dest, "upload")
        pred, native, access = last[read[key]]
        require(native == read["res"] and ((pred["g"] != g) == (chained and i > 0)),
                f"graph {g}: predecessor binding/generation")
        last[write[key]] = (dispatch, write["res"], "shader-write")
        actual = t.command(dispatch)
        previous = t.command(pred)
        retired = prior_retirement(t, pred, dispatch)
        same = actual["queue"] == previous["queue"]
        covering = [w for w in select(t.events, "wait", ok=1) if scoped_wait(t, w, pred, dispatch)]
        if retired is not None:
            path = "producer-retired"
        elif same and t.before(pred, dispatch):
            path = "same-queue"
        elif covering and t.before(pred, dispatch):
            path = "scoped-queue-wait"
        else:
            raise ValueError(f"graph {g} read {read[key]}: graph {pred['g']} lacks a scoped queue or retirement proof")
        waits = []
        # Enumerate all actually submitted successful cross-queue waits on this
        # graph. A synchronization call can cover unrelated or transitive work.
        for w in select(t.events, "wait", g=g, ok=1):
            if id(w) not in t.covers:
                continue
            covers = scoped_wait(t, w, pred, dispatch)
            necessary = False
            if covers and not same and retired is None:
                other = gs.Timeline([r for r in t.events if r is not w], t.api)
                necessary = not any(scoped_wait(other, x, pred, dispatch)
                                    for x in select(other.events, "wait", ok=1))
            source = signals[id(w)]
            waits.append(dict(event=w["serial"], queue=w["q"], fence=w["fence"], value=w["value"],
                              signalEvent=source["serial"], signalQueue=source["q"], signalValue=source["value"],
                              generation=w["gen"], stage=w.get("stage"), coversProducer=covers,
                              ordersThisProducer=necessary))
        records.append(dict(rep=rep, index=i, graph=g, readWrapper=read[key], writeWrapper=write[key],
            nativeRead=native, nativeWrite=write["res"], producerGraph=pred["g"], producerAccess=access,
            producerQueue=previous["q"], consumerQueue=actual["q"], sameNativeQueue=actual["queue"] == previous["queue"],
            readInterval=handoff.physical(read), writeInterval=handoff.physical(write), path=path, waits=waits,
            retirementEvent=retired, coveredByWaitEvents=[w["serial"] for w in covering]))
    return records


def mirror_graphs(t, records, native, reps):
    require(len(native) == 5 * reps, "native main and verification graph count")
    schedule, evidence = [], []
    for rep in range(reps):
        group = native[rep*5:rep*5+5]
        schedule.extend(group[:4])
        g = group[-1]["g"]
        r = one(select(records, "mirror", rep=rep), "Direct verification receipt")
        roots = sorted(select(records, "mirrorBind", rep=rep), key=lambda e: e["graph"])
        ops = sorted(select(t.events, "dispatch", g=g), key=lambda e: e["pass"])
        require(len(roots) == len(ops) == 4 and [e["graph"] for e in roots] == list(range(4)),
                f"graph {g}: verification graph operands")
        for src, op in zip(roots, ops):
            read, write = bound_buffers(t, op)
            wrapper = "obj" if t.api == "d3d12" else "wrapper"
            main = one(select(records, "op", rep=rep, graph=src["graph"], op="output"), "main output resource")
            require(main["destination"] == src["source"] == read[wrapper] and src["target"] == write[wrapper]
                    and t.command(op)["q"] == 1 and main["bytes"] == src["words"]*4, "actual mirror descriptors")
        value = max(e["value"] for e in select(t.events, "signal", g=g, q=1, ok=1)
                    if e.get("kind", e.get("timeline")) == 1)
        require(value == r["direct"] and 0 < r["start"] <= r["submitted"] <= r["end"], "verification completion")
        evidence.append(dict(rep=rep, graph=g, direct=value, passCount=len(ops), durationNs=r["end"]-r["start"]))
    return schedule, evidence


def no_virtual_requests(t, g):
    local = [r for r in t.events if r["g"] == g]
    uses = select(local, "bind")
    uploads = (select(local, "bind", kind=1, usage=32, write=1) if t.api == "d3d12" else select(local, "copy"))
    commands = select(local, "draw") + select(local, "dispatch") + uploads
    require(uses and commands and all(t.command(op)["queue"] for op in commands),
            f"graph {g}: missing actual bound and submitted work")
    if t.api == "d3d12":
        require(all(r.get("internal") == 0 and r["res"] for r in uses) and
                not any(r["tag"] in ("dphysical", "gphysical", "gbuffer", "cbcopy", "iv_bind") for r in local),
                f"graph {g}: internal D3D12 binding or allocation without placement evidence")
        return dict(route="external native resources", bound=len(uses), submittedOperations=len(commands))
    paths = select(local, "effective")
    physical = {(r["obj"], r["res"]) for r in paths if r["path"] in (2, 3) and r["heap"] and r["size"] > 0}
    require(all(r["res"] and (r["external"] or (r["obj"], r["res"]) in physical) for r in uses)
            and len(paths) == len(physical), f"graph {g}: Vulkan virtual binding without reservations")
    return dict(route="single-pool/standalone and external" if paths else "external native resources",
                bound=len(uses), nonVirtualPaths=dict(Counter(r["path"] for r in paths)),
                submittedOperations=len(commands))


def mirror(data, events, api, opts, adapter, folder, *, historical_fields=False):
    records = caller(data)
    c = one(select(records, "case"), "caller configuration")
    for name in ("size", "height", "count", "seed", "kind", "reps", "rename", "detail"):
        require(str(c[name]) == opts["F_AUDIT_" + name.upper()], f"{name} mismatch")
    luid = adapter["luid"] if api == "vulkan" else (adapter["high"] << 32) | adapter["low"]
    require(c["luid"] == luid and c["backend"] == api, "caller/native adapter mismatch")
    queue_case = c["kind"] in ("queue", "queue-independent")
    schedule = [(rep, j) for rep in range(c["reps"]+1) for j in range(4 if queue_case else 1)]
    graphs = select(records, "graph")
    require([(r["rep"], r["graph"]) for r in graphs] == schedule and
            [(r["rep"], r["graph"]) for r in select(records, "begin")] == schedule, "caller graph sequence")
    last = one(select(records, "end"), "caller end")
    require(last["failures"] == 0 and last["graphs"] == len(schedule), "caller graph status")
    native = select(events, "begin")
    t = gs.Timeline(events, api)
    verification = []
    if queue_case:
        native, verification = mirror_graphs(t, records, native, c["reps"] + 1)
    require(len(native) == len(graphs), "native main graph count")
    by_graph = list(zip([r["g"] for r in native], graphs))
    workload, outputs, calls, native_operands = [], [], {}, []
    for g, r in by_graph:
        rep, i = r["rep"], r["graph"]
        local = calls[rep, i] = select(records, "op", rep=rep, graph=i)
        require([o["seq"] for o in local] == list(range(r["ops"])), f"graph {g}: missing logical operations")
        upload = select(local, "op", op="upload")
        native_ops = select(events, "dispatch", g=g)
        # Buffer uploads use separate constant uploads on some backends. Restrict
        # copy accounting to user data where the original logical object is known.
        copies(t, g, upload)
        require(len(upload) == r["uploads"] and sum(e["bytes"] for e in upload) == r["uploadBytes"] and
                len(native_ops) == r["dispatches"] and len(select(events, "draw", g=g)) == r["draws"],
                f"graph {g}: operation count")
        expected = reference(c, i)
        require(r["wait"] == "complete" and r["status"] == 3 and r["error"] == 0 and
                r["submitted"] == r["signaled"] != 0 and not r["present"] and r["mismatch"] == 0 and
                (r["words"], r["sum"], r["weighted"], r["verified"]) ==
                (len(expected), sum(expected), sum((j+1)*v for j, v in enumerate(expected)), bool(expected)),
                f"graph {g}: completion/readback")
        for q, name in ((1, "direct"), (2, "compute")):
            values = [e["value"] for e in select(events, "signal", g=g, q=q, ok=1)
                      if e.get("timeline", e.get("kind")) == 1]
            require(max(values, default=0) == r[name], f"graph {g}: native {name} completion signal")
        dispatches = sorted(native_ops, key=lambda e: e["pass"])
        logical = [o for o in local if o["op"] in ("dispatch", "sample")]
        require(len(logical) == len(dispatches), f"graph {g}: dispatch mapping")
        joined = operands(t, g, local, logical, dispatches, queue_case)
        native_operands.append(dict(graph=g, **joined))
        native_work = []
        for op, event in zip(logical, dispatches):
            groups = (op["bytes"]+255)//256 if op["op"] == "dispatch" else 1
            gx = min(4096, groups)
            require((event["x"], event["y"], event["z"]) == (gx, (groups+gx-1)//gx, 1),
                    f"graph {g} pass {event['pass']}: dispatch extent")
            native_work.append((t.command(event)["q"], event["x"], event["y"], event["z"]))
        workload.append(dict(rep=rep, index=i, draws=r["draws"], uploadBytes=r["uploadBytes"],
                             uploads=r["uploads"], dispatches=native_work, stages=r["stages"]))
        outputs.append(dict(words=r["words"], total=r["sum"], weighted=r["weighted"]))
    space = intervals(events, verify_empty=lambda g: no_virtual_requests(t, g))
    verification_ids = {r["graph"] for r in verification}
    for r in space["requests"] + space["blocks"]:
        r["verification"] = r["graph"] in verification_ids
    missing = sorted({field for graph in native_operands for field in graph["missingNative"]})
    require(historical_fields or not missing, f"native operand evidence missing: {missing}")
    result = dict(work=workload, outputs=outputs, intervals=space, nativeOperands=native_operands)
    if queue_case:
        result["dependencies"] = logical_queue(t, by_graph, calls, c)
        result["verification"] = verification
    return result
