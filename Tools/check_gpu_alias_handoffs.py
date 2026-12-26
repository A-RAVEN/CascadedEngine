"""GS-03 physical overlap and submitted handoff verification."""
import argparse
from dataclasses import dataclass, replace
from pathlib import Path
import secrets

import gpu_sync as gs
import check_gpu_sync as base
import check_gpu_memory as memory
import check_d3d12_graph_aliases as aliases
from gpu_sync import Timeline, select, one, require, reject

UNIT = 65536
VK_ALL_COMMANDS = 65536
VK_COMPUTE_SHADER = 2048
VK_TRANSFER = 4096
VK_MEMORY_WRITE = 65536
VK_SHADER_WRITE = 64
VK_TRANSFER_WRITE = 4096
VK_UNIFORM_READ = 8
# Per generation: byte count in units, actual accessed depth, queue.
SHAPES = {
    "join": [(2, 0, 1), (2, 0, 2), (2, 2, 1)],
    "mirror": [(2, 0, 1), (2, 0, 2), (2, 2, 2)],
    "chain": [(2, 2*i, 1 + i % 2) for i in range(5)],
    "split": [(4, 0, 1), (2, 2, 1), (2, 2, 2), (2, 4, 2), (4, 6, 1)],
}


@dataclass(frozen=True)
class Region:
    name: str
    heap: int
    start: int
    end: int
    first: int
    last: int


def overlap(a, b):
    return a.heap == b.heap and max(a.start, b.start) < min(a.end, b.end)


def history(regions, cuts=()):
    """Independent endpoint partition, including partial tails and repeated owners."""
    segments = []
    for heap in {p.heap for p in regions}:
        local = [p for p in regions if p.heap == heap]
        bounds = sorted({v for p in local for v in (p.start, p.end)} | set(cuts))
        for x, y in zip(bounds, bounds[1:]):
            owners = sorted((p for p in local if p.start <= x and y <= p.end), key=lambda p: p.first)
            for a, b in zip(owners, owners[1:]):
                require(a.last < b.first, f"live overlap {a.name}->{b.name} [{x},{y})")
                segments.append((a.name, b.name, x, y))
    return segments


def topology(shape, layout, regions):
    segments = history(regions)
    if layout == "independent":
        require(not segments, "independent storage reused")
    if layout != "directed":
        return segments
    require(len({p.heap for p in regions}) == 1, "missing physical arena")
    start = min(p.start for p in regions)
    offsets = [(p.start-start, p.end-start) for p in regions]
    sides = [(0, 2*UNIT), (2*UNIT, 4*UNIT)]
    middle, full = (UNIT, 3*UNIT), (0, 4*UNIT)
    if shape in ("join", "mirror"):
        require(sorted(offsets[:2]) == sides and offsets[2] == middle, "two-sided placement")
        require({a for a, b, _, _ in segments if b == "C"} == {"A", "B"}, "two-sided overlap")
    elif shape == "chain":
        require(offsets == [sides[0]]*5 and len(segments) == 4, "five generations")
    else:
        require(offsets[0] == full and sorted(offsets[1:3]) == sides and offsets[3:] == [middle, full],
                "split placement")
        require({a for a, b, _, _ in segments if b == "E"} == {"B", "C", "D"}, "lost tails")
    return segments


def obligations(expected, observed):
    for src, dst, lo, hi in expected:
        require((src, dst, lo, hi) in observed, f"missing {src}->{dst} [{lo},{hi})")
    require(set(observed) == set(expected), "spurious overlap")


def controls(shape, regions, segments):
    # Negative copies of the physical history only. A residual segment is
    # mandatory in the reference even if the GPU order is transitive.
    checks = []
    for a, b, lo, hi in segments:
        if (shape in ("join", "mirror") and b == "C") or (shape == "split" and b == "E"):
            missing = f"missing {a}->{b} [{lo},{hi})"
            # Corrupt the recorded old owner's extent and rebuild the
            # history. Other owners and the output samples are unchanged.
            def truncate(p):
                if p.name != a:
                    return p
                if p.start == lo:
                    return replace(p, start=hi)
                return replace(p, end=lo)
            bad = history([truncate(p) for p in regions], (lo, hi))
            target = [e for e in segments if e[1] == b]
            reject(lambda: obligations(target, [e for e in bad if e[1] == b]), missing)
            checks.append(missing)
    sample = regions[0]
    twin = replace(sample, heap=sample.heap+1, name="other")
    require(not history([sample, twin]), "equal offset on distinct heaps")
    reject(lambda: history([sample, replace(twin, heap=sample.heap)]), "live overlap")
    return checks


def original_dx(root, offline, pre_constants):
    def check(mode, stats):
        path = root / (mode if stats else mode+"-off")
        if not offline:
            aliases.run(gs.EXE.resolve(), path, mode, stats)
        config = gs.read(path / "config.json")
        require(config["exit"] == 0 and config["env"]["CASCADED_ALIAS_CASE"] == mode and
                config["env"]["CASCADED_GPU_MEMORY_STATS"] == str(int(stats)), "alias case metadata")
        gs.regression.check_report(path / "report.json", ["TestGraphAlias"])
        raw = (path / "test_output/TestGraphAlias.log").read_text(encoding="utf8", errors="replace")
        lines = [line[line.index("[alias] "):] for line in raw.splitlines() if "[alias] " in line]
        require(lines == (path / "events.txt").read_text(encoding="utf8").splitlines() and
                lines[-1] == f"[alias] PASS mode={mode}", "alias evidence")
        return aliases.verify(lines, mode, stats, pre_constants=pre_constants)
    result = {}
    if not offline:
        root.mkdir()
    for mode in aliases.CASES:
        print("original", mode, flush=True)
        result[mode] = check(mode, True)
        if mode in ("forward", "reverse", "texture", "same"):
            require(result[mode] == check(mode, False), "diagnostics changed alias behavior")
    return result

def descriptor_context(t, op):
    previous = [e for e in t.events[:t.position[id(op)]] if t.key(op) == (e["g"], e.get("cmd"))]
    boundary = max((i+1 for i, e in enumerate(previous) if e["tag"] == "dispatch"), default=0)
    current = previous[boundary:]
    table = one(select(current, "descriptor"), "descriptor set")["table"]
    require(table, "empty descriptor set")
    return current, table


def vulkan_record(t, op):
    recording = one(select(t.events, "record", cmd=op["cmd"], g=op["g"]), "recording")
    require(recording["q"] == t.command(op)["q"] and t.before(recording, op), "Vulkan command recording")
    return recording


def dispatch_view(t, op, batch):
    """Associate a dispatch with its two shader descriptors and matching uses."""
    cmd = t.command(op)
    events = t.events
    g = op["g"]
    current, table = descriptor_context(t, op)
    if t.api == "d3d12":
        require(op["batch"] == batch+1, "D3D batch depth")
        bindings = select(current, "bind", kind=1)
        require(len(bindings) == 2, "SRV and UAV")
        return tuple(one(select(bindings, "bind", write=w, usage=1+w), "shader access") for w in (0, 1))
    require(vulkan_record(t, op)["batch"] == batch, "Vulkan batch depth")
    descriptors = select(events, "storage", g=g, table=table)
    require(len(descriptors) == 2, "Vulkan storage descriptors")
    result = {}
    for desc in descriptors:
        require(desc["offset"] == 0 and desc["size"] == (1 << 64)-1, "storage view")
        res = desc["res"]
        access = one(select(events, "use", g=g, batch=batch, res=res, q=cmd["q"], kind=1), "storage access")
        require(access["write"] in (0, 1) and access["access"] == (96 if access["write"] else 32),
                "shader storage access mask")
        result[access["write"]] = one(select(events, "bind", g=g, res=res), "Vulkan resource")
    require(set(result) == {0, 1}, "Vulkan SRV and UAV")
    return result[0], result[1]


def physical(b):
    return b["heap"], b.get("start", b.get("begin")), b["end"]


def versioned_vulkan(t, reference, historical):
    # GS-04 also imports this verifier to replay its saved v1 evidence.
    newer_trace = any(e["tag"] in ("place_mode", "uniform", "constant_copy") for e in t.events if e["g"] == 2)
    return t.api == "vulkan" and (historical is False or historical is None and (reference is None or newer_trace))


def exact_lifetime(t, bind, operations):
    name = bind["obj"]
    batches = [vulkan_record(t, op)["batch"] for op in operations]
    first, last = min(batches), max(batches)
    require((bind["first"], bind["last"]) == (first, last), f"recorded lifetime {name}")
    one(select(t.events, "candidate", g=2, kind=1, obj=name, first=first), f"candidate g=2 obj={name}")
    return first, last


def shader_lifetime(t, bind, write, read, layout):
    res = bind["res"]
    # The input uploads in this fixture target persistent buffers in graph 1.
    # Every main-graph access to a Shader temporary is either a descriptor
    # dispatch or its buffer barrier. Cross-check that complete access set.
    uses = select(t.events, "use", g=2, kind=1, res=res)
    require(len(uses) == 2 and not any(e.get("src") == res or e.get("dst") == res for e in t.events
                                      if e["g"] == 2 and e["tag"] in ("copy", "copyimage", "constant_copy")),
            "unexpected Shader buffer access")
    bars = select(t.events, "barrier", g=2, kind=1, res=res)
    require(len(bars) == 2 and all(t.command(b)["q"] == t.command(write)["q"] for b in bars),
            "unexpected Shader buffer barrier")
    first, last = exact_lifetime(t, bind, [write, read, *bars])
    require({(u["batch"], u["q"], u["access"], u["write"]) for u in uses} ==
            {(first, t.command(write)["q"], 96, 1), (last, t.command(read)["q"], 32, 0)},
            f"dispatch use mismatch g=2 obj={bind['obj']}")
    changes = select(t.events, "alias_lifetime", g=2, obj=bind["obj"])
    if layout != "natural":
        chosen = one(changes, "controlled lifetime evidence")
        require((chosen["original_first"], chosen["original_last"], chosen["first"], chosen["last"]) ==
                (first, last, first, last), "controlled lifetime changed")
    return first, last


def observed(t, data, shape, layout, reference=None, *, historical=None):
    dx = t.api == "d3d12"
    versioned = versioned_vulkan(t, reference, historical)
    if versioned:
        placement = one(select(t.events, "place_mode", g=2), "versioned placement evidence")
        require(placement.get("version") == 2, "versioned placement evidence")
        controlled = select(t.events, "alias_lifetime", g=2)
        reserved = 0 if layout == "natural" else len(SHAPES[shape])
        require(placement["reserved"] == reserved and len(controlled) == reserved,
                "unexpected placement or lifetime intervention")
    require(len(select(t.events, "end", status=3, error=0)) == 3 and
            all(f"completion={phase} status=0" in data for phase in ("upload", "main", "return-direct")),
            "actual graph completion")
    dispatches = select(t.events, "dispatch", g=2)
    regions, uses, values = [], {}, []
    generation_ids = set()
    cursor = 0
    for i, (units, depth, q) in enumerate(SHAPES[shape]):
        name = chr(ord("A")+i)
        words = units*UNIT//4
        if reference is None:
            base_value = (i+1) << 24
            shift = sum(base_value//256+cursor+j+1 for j in range(depth+2))
            first, last = (0xA5000000 ^ base_value)+shift, (0x5A000000 ^ (base_value+words-1))+shift
            total = first + last + (base_value+shift)*(words-2)+(words-1)*(words-2)//2
            for source in (["witness", "return-direct"] if q == 2 else ["witness"]):
                require(data.count(f"readback generation={name} source={source} words={words} first={first} "
                                   f"last={last} sum={total} mismatches=0") == 1, f"readback {name}")
        else:
            witness = reference[f"{name}:witness"]
            first, last, total = witness[0], witness[-1], sum(witness)
        values.append([words, first, last, total])
        chain = []
        prior = None
        for level in range(depth+2):
            op = one(select(dispatches, "dispatch", **{"pass": cursor}), f"pass {cursor}")
            require(t.command(op)["q"] == q, "actual dispatch queue")
            a, b = dispatch_view(t, op, level)
            require(a["res"] != b["res"] and (prior is None or prior == a["res"]), "broken private input chain")
            if prior is None:
                require(a["res"] not in generation_ids, "shared input")
                generation_ids.add(a["res"])
            require(b["res"] not in generation_ids, "shared output")
            generation_ids.add(b["res"])
            prior = b["res"]
            require(bool(b.get("internal", not b.get("external"))) == (level == depth), "temporary target")
            for operand in (a, b):
                _, lo, hi = physical(operand)
                require(hi-lo >= words*4 and (not dx or operand["size"] == words*4), "short buffer")
            if a["heap"] and a["heap"] == b["heap"]:
                require(max(physical(a)[1], physical(b)[1]) >= min(a["end"], b["end"]), "concurrent overlap")
            if not dx:
                require(op["x"]*64 == words and op["y"] == op["z"] == 1, "partial dispatch")
            if chain:
                require(t.before(chain[-1][0], op), "input chain order")
            chain.append((op, a, b))
            cursor += 1
        (write, _, local), (read, consumed, _) = chain[-2:]
        require(physical(local) == physical(consumed) and local["res"] == consumed["res"], "temporary identity")
        heap, lo, hi = physical(local)
        require(heap and hi-lo == units*UNIT, "final placement")
        first, last = depth, depth+1
        if versioned:
            first, last = shader_lifetime(t, local, write, read, layout)
        elif not dx:
            require(local["last"] == depth+1 and local["first"] == (0 if layout == "natural" else depth),
                    "temporary lifetime")
            if layout != "natural":
                one(select(t.events, "alias_lifetime", g=2, obj=local["obj"], original_first=0,
                           first=depth, last=depth+1), "controlled lifetime")
        regions.append(Region(name, heap, lo, hi, first, last))
        uses[name] = write, read, local["res"]
    local_bindings = select(t.events, "bind", g=2, kind=1, **({"internal": 1} if dx else {"external": 0}))
    if layout != "natural":
        targets = {res for _, _, res in uses.values()}
        for b in local_bindings:
            if b["res"] not in targets:
                constant = Region("constant", *physical(b), 0, 0)
                require(not any(overlap(p, constant) for p in regions), "constant in reserved area")
    require(cursor == len(dispatches) and f"main shape={shape} layout={layout} passes={cursor}" in data,
            "unexpected main recording")
    return regions, uses, values

def vk_original(root, offline, *, historical=False):
    key = "memory"
    folder = root / key
    run_id = gs.read(root / "memory.json")["env"]["CASCADED_GPU_MEMORY_RUN"] if offline else secrets.token_hex(16)
    data, events = gs.evidence(root, key, "vulkan", memory.STATS, offline, CASCADED_GPU_MEMORY_RUN=run_id,
                               CASCADED_GPU_MEMORY_BACKEND="vulkan", CASCADED_GPU_MEMORY_REPORT="memory.json")
    p = memory.check_samples(dict(test=memory.STATS, backend="vulkan", run=run_id, enabled=True),
                             memory.read(folder / "memory.json"))
    metrics = memory.resources(p, historical=historical)["alias"]
    if not historical or select(events, "candidate", g=1):
        from gpu_vulkan_candidates import verify_original
        verify_original(events, metrics, historical)
    require("alias outputs=4 all pixels verified" in data, "four memory witnesses")
    return metrics

def initial_access(t, uses, regions):
    result = {}
    dx = t.api == "d3d12"
    stage = 129 if dx else 2048 | 65536
    write, read = (16, 128) if dx else (96, 32)
    for p in regions:
        produce, witness, res = uses[p.name]
        bars = select(t.events, "barrier", g=2, res=res, kind=1)
        entry = one(select(bars, "barrier", after=write), "initial UAV access")
        visible = one(select(bars, "barrier", before=write, after=read), "UAV to SRV")
        require(t.before(entry, produce) and t.before(produce, visible) and t.before(visible, witness)
                and all(b["dst"] & stage and b["offset"] == 0 and b["size"] >= p.end-p.start
                        for b in (entry, visible)) and visible["src"] & stage, "generation visibility")
        if not dx:
            require(all(b["sfamily"] == b["dfamily"] == 0xffffffff for b in bars),
                    "spurious internal queue family transfer")
        result[p.name] = entry
    return result


def vk_access_scope(op):
    if op["tag"] == "constant_copy":
        return VK_TRANSFER, VK_TRANSFER_WRITE
    return VK_COMPUTE_SHADER, VK_SHADER_WRITE


def proof(t, old, entry, label, *, previous_write=None):
    require(t.before(old, entry), label + " not ordered before first use")
    src, dst = t.command(old), t.command(entry)
    dst_stage, dst_access = vk_access_scope(entry)
    if src["q"] != dst["q"]:
        for w in select(t.events, "wait", g=2, q=dst["q"], ok=1):
            if t.key(old) not in t.covers.get(id(w), ()):
                continue
            if t.api == "d3d12":
                if t.position[id(w)] < t.position[id(dst)]:
                    return "queue wait"
            elif w["stage"] & (VK_ALL_COMMANDS | dst_stage) and w["submit"] <= dst["submit"]:
                return "semaphore"
        raise ValueError(label + " missing scoped wait")
    if t.api == "d3d12" and src["submit"] != dst["submit"]:
        return "separate ExecuteCommandLists"
    for b in select(t.events, "barrier", kind=0, g=2):
        if t.key(b) not in t.commands or t.command(b)["q"] != src["q"]:
            continue
        if t.api == "d3d12":
            visible = b["src"] & 1 and b["dst"] & 1
        elif previous_write is None:
            # The predecessor ends with a read. Require execution coverage
            # of that read and global write visibility across distinct objects.
            visible = b["src"] & (65536 | 2048) and b["dst"] & (65536 | 2048) and \
                      b["before"] & (65536 | 64) and b["after"] & (65536 | 64)
        else:
            src_stage, src_access = vk_access_scope(previous_write)
            visible = (b["src"] & (VK_ALL_COMMANDS | VK_COMPUTE_SHADER) and
                       b["src"] & (VK_ALL_COMMANDS | src_stage) and b["dst"] & (VK_ALL_COMMANDS | dst_stage) and
                       b["before"] & (VK_MEMORY_WRITE | src_access) and b["after"] & (VK_MEMORY_WRITE | dst_access) and
                       t.before(previous_write, b))
        if visible and t.before(old, b) and t.before(b, entry):
            return "global barrier"
    raise ValueError(label + " no same-queue visibility")


def constant_history(t, regions, uses, entry):
    from d3d12_constant_trace import verify_dispatch_constants
    pages = verify_dispatch_constants(t, 2)
    extras = []
    for i, (bind, begin, last) in enumerate(pages):
        name = f"cb{i}"
        region = Region(name, *physical(bind), begin["batch"]-1, last["batch"]-1)
        if any(overlap(r, region) for r in regions):
            extras.append(region)
            entry[name] = begin
            uses[name] = bind, last, bind["res"]
    return extras


def old_constant_history(t, regions, uses, entry):
    require(not select(t.events, "cbcopy"), "new trace in historical mode")
    """D3D can place per-dispatch constants between two natural temporary occupants."""
    extras = []
    for i, bind in enumerate(select(t.events, "bind", g=2, internal=1, usage=32)):
        batch = bind["batch"]
        name = f"cb{i}"
        region = Region(name, *physical(bind), batch-1, batch-1)
        if not any(overlap(r, region) for r in regions):
            continue
        extras.append(region)
        cmd = t.command(bind)
        bars = select(t.events, "barrier", g=2, kind=1, res=bind["res"])
        begin = one(select(bars, "barrier", after=1024), "constant copy entry")
        end = one(select(bars, "barrier", before=1024, after=2), "constant copy exit")
        require(begin["dst"] & 512 and end["src"] & 512 and end["dst"] & 129 and
                t.before(begin, bind) and t.before(bind, end) and
                all(b["offset"] == 0 and b["size"] >= bind["size"] for b in (begin, end)),
                "constant copy visibility")
        # In these graphs each dispatch has a unique parameter block, no
        # reuses. Bound its last read by ALL dispatches on its batch/queue.
        consumers = [d for d in select(t.events, "dispatch", g=2, batch=batch)
                     if t.command(d)["q"] == cmd["q"]]
        require(consumers and all(t.before(end, d) for d in consumers), "constant not ready")
        last = one([d for d in consumers if all(d is e or t.before(e, d) for e in consumers)],
                   "last constant consumer")
        entry[name] = begin
        uses[name] = bind, last, bind["res"]
    return extras


def vulkan_constant_history(t, uses, entry):
    local = select(t.events, "bind", g=2, kind=1, external=0)
    targets = {res for _, _, res in uses.values()}
    constants = {b["res"]: b for b in local if b["res"] not in targets}
    require(len(local) == len(targets) + len(constants) == len({b["obj"] for b in local}),
            "duplicate local buffer binding")
    copies = select(t.events, "constant_copy", g=2)
    dispatches = sorted(select(t.events, "dispatch", g=2), key=lambda op: op["pass"])
    require(len(copies) == len(constants) == len(dispatches) and {e["dst"] for e in copies} == set(constants),
            "constant copy coverage")
    extras = []
    seen = set()
    for consumer in dispatches:
        _, table = descriptor_context(t, consumer)
        view = one(select(t.events, "uniform", g=2, table=table), "constant descriptor")
        res = view["res"]
        require(res in constants and res not in seen, "constant source identity")
        seen.add(res)
        bind = constants[res]
        heap, lo, hi = physical(bind)
        require(heap and view["offset"] == 0 and 0 < view["size"] <= hi-lo, "constant binding range")
        upload = one(select(copies, "constant_copy", dst=res), "constant upload")
        ready = one(select(t.events, "barrier", g=2, res=res, kind=1), "constant copy visibility")
        require(t.key(upload) == t.key(ready) == t.key(consumer) and
                t.before(upload, ready) and t.before(ready, consumer) and
                ready["src"] & (VK_ALL_COMMANDS | VK_TRANSFER) and ready["dst"] & (VK_ALL_COMMANDS | VK_COMPUTE_SHADER) and
                ready["before"] & VK_TRANSFER_WRITE and ready["after"] & VK_UNIFORM_READ and
                ready["sfamily"] == ready["dfamily"] == 0xffffffff and
                ready["offset"] == 0 and ready["size"] >= view["size"], "constant copy visibility")
        first, last = exact_lifetime(t, bind, [upload, ready, consumer])
        name = f"cb{consumer['pass']}"
        extras.append(Region(name, heap, lo, hi, first, last))
        entry[name] = upload
        uses[name] = upload, consumer, res
    return extras


class MissingHandoff(ValueError):
    def __init__(self, a, b, x, y, reason):
        super().__init__(f"{a}->{b} [{x},{y}) {reason}")
        self.edge = a, b, x, y, reason


def segment_paths(t, segments, uses, entry, *, versioned=False):
    # Each generation's internal write -> read visibility was checked by
    # initial_access. Compose only individually proven producer/consumer hops.
    paths = {}
    edges = {(a, b) for a, b, _, _ in segments}
    for a, b, x, y in segments:
        label = f"{a}->{b} [{x},{y})"
        via = next((m for m in entry if (a, m) in edges and (m, b) in edges and
                    t.before(uses[a][1], entry[m]) and t.before(uses[m][1], entry[b])), None)
        if via is None:
            try:
                paths[label] = proof(t, uses[a][1], entry[b], label,
                                     previous_write=uses[a][0] if versioned else None)
            except ValueError as exc:
                if not str(exc).startswith(label + " "):
                    raise
                raise MissingHandoff(a, b, x, y, str(exc)[len(label)+1:]) from exc
        else:
            # Both component edges are themselves checked in this loop.
            # Strict temporal order prevents cycles in the decomposition.
            if not t.before(uses[a][1], entry[b]):
                raise MissingHandoff(a, b, x, y, "missing transitive coverage")
            paths[label] = "via " + via
    return paths


def vulkan_controls(t, data, shape, layout, shaders, regions, uses, entry, segments, paths):
    events = t.events
    sample = shaders[0]
    _, read, res = uses[sample.name]
    binding = one(select(events, "bind", g=2, res=res), "Shader binding")
    last_use = one(select(events, "use", g=2, res=res, batch=vulkan_record(t, read)["batch"]), "Shader last use")

    def check(changed):
        return observed(Timeline(changed, "vulkan"), data, shape, layout, historical=False)

    checks = []
    for field, invalid, label in (("first", sample.first+1, "late Shader first use"),
                                  ("last", sample.last-1, "premature Shader last use")):
        changed = [dict(e, **{field: invalid}) if e is binding else e for e in events]
        reject(lambda: check(changed), "recorded lifetime")
        checks.append(label)
    reject(lambda: check([e for e in events if e is not last_use]), "storage access")
    checks.append("missing Shader last read")
    if layout == "natural":
        placement = one(select(events, "place_mode", g=2), "placement")
        changed = [dict(e, reserved=1) if e is placement else e for e in events]
        reject(lambda: check(changed), "unexpected placement or lifetime intervention")
        checks.append("forced natural placement")
    else:
        lifetime = one(select(events, "alias_lifetime", g=2, obj=binding["obj"]), "controlled lifetime")
        changed = [dict(e, original_first=sample.first+1) if e is lifetime else e for e in events]
        reject(lambda: check(changed), "controlled lifetime changed")
        checks.append("controlled lifetime changed")

    constant = next(r for r in regions if sample.first <= r.first <= sample.last and r.name.startswith("cb"))
    changed = replace(constant, heap=sample.heap, start=sample.start, end=sample.start+1)
    reject(lambda: history([changed if r is constant else r for r in regions]), "live overlap")
    checks.append("live Shader and constant overlap")

    for a, b, lo, hi in segments:
        label = f"{a}->{b} [{lo},{hi})"
        path = paths[label]
        if path.startswith("via "):
            continue
        old, start = uses[a][1], entry[b]
        if path == "semaphore":
            target = t.command(start)
            cut = [w for w in select(events, "wait", g=2, q=target["q"])
                   if t.key(old) in t.covers.get(id(w), ()) and w["submit"] <= target["submit"]]
            reason = "not ordered"
        else:
            cut = [e for e in select(events, "barrier", g=2, kind=0)
                   if t.command(e)["q"] == t.command(old)["q"] and t.before(old, e) and t.before(e, start)]
            reason = "no same-queue visibility"
        require(cut, "missing handoff control input")
        damaged = Timeline([e for e in events if e not in cut], "vulkan")
        reject(lambda: proof(damaged, old, start, label, previous_write=uses[a][0]), f"{label} {reason}")
        checks.append(f"missing {path} {label}")
        break
    return checks


def verify(data, events, api, shape, layout, *, reference=None, historical=None, pre_constants=False):
    t = Timeline(events, api)
    versioned = versioned_vulkan(t, reference, historical)
    if historical:
        require(not select(events, "place_mode", g=2, version=2), "historical mode requires old evidence")
    shaders, uses, values = observed(t, data, shape, layout, reference, historical=historical)
    shader_segments = topology(shape, layout, shaders)
    entry = initial_access(t, uses, shaders)
    constants = []
    if versioned:
        constants = vulkan_constant_history(t, uses, entry)
    elif api == "d3d12":
        if pre_constants or historical:
            if layout == "natural":
                constants = old_constant_history(t, shaders, uses, entry)
        else:
            actual = constant_history(t, shaders, uses, entry)
            if layout == "natural":
                constants = actual
    regions = shaders + constants
    segments = history(regions) if constants else shader_segments
    paths = segment_paths(t, segments, uses, entry, versioned=versioned)
    checks = []
    if layout == "directed":
        if shape != "chain":
            a, b = ("B", "C") if shape == "split" else ("A", "B")
            require(not t.before(uses[a][1], uses[b][1]) and not t.before(uses[b][1], uses[a][1]),
                    "predecessor witnesses serialized")
        checks = controls(shape, shaders, shader_segments)
        if shape == "split":
            # D's read happens after B/C's reads and before E's first use.
            # Neither residual owner needs an additional direct wait.
            for name in "BC":
                require(t.before(uses[name][1], entry["D"]) and t.before(uses["D"][1], entry["E"]),
                        "split transitive path")
            require(all(v == "via D" for k, v in paths.items() if k.startswith(("B->E", "C->E"))),
                    "tails do not use validated handoffs")
            if api == "vulkan":
                # Remove Direct global barriers between B's last read and E.
                # The two semaphore handoffs through Compute still cover B.
                old, target = uses["B"][1], entry["E"]
                removed = [b for b in select(events, "barrier", g=2, kind=0)
                           if b["after"] & 65536 and t.command(b)["q"] == 1
                           and t.before(old, b) and t.before(b, target)]
                alternate = Timeline([e for e in events if e not in removed], api)
                alt_entry = {**entry, **initial_access(alternate, uses, shaders)}
                alt_paths = segment_paths(alternate, shader_segments, uses, alt_entry, versioned=versioned)
                require(all(paths[k] == v for k, v in alt_paths.items()),
                        "valid transitive coverage rejected")
            checks.append("B/C via D")
    if shape in ("join", "mirror") and layout != "natural":
        a = "B" if shape == "join" else "A"
        old, start = uses[a][1], entry["C"]
        require(t.before(old, start) == (layout == "directed"), "independent storage stalled")
        if layout == "directed":
            # Cut the consumer-side waits covering the producer, including
            # equivalent paths. The command lists and outputs stay identical.
            target = t.command(start)
            cut = [w for w in select(events, "wait", g=2, q=target["q"])
                   if t.key(old) in t.covers.get(id(w), ()) and
                   (t.position[id(w)] < t.position[id(target)] if api == "d3d12"
                    else w["submit"] <= target["submit"])]
            damaged = Timeline([e for e in events if e not in cut], api)
            require(cut and not damaged.before(old, start), "negative control has another ordering path")
            key = one([k for k in paths if k.startswith(a+"->C")], "conflict interval")
            reject(lambda: proof(damaged, old, start, key), key+" not ordered")
            checks.append("missing wait "+key)
    result = dict(physical=[vars(r) for r in regions], paths=paths, controls=checks,
                  waits=len(select(events, "wait", g=2)), readbacks=values,
                  submissions=len({c["submit"] for c in t.commands.values() if c["g"] == 2}))
    if versioned:
        if reference is None:
            checks.extend(vulkan_controls(t, data, shape, layout, shaders, regions, uses, entry, segments, paths))
        result.update(lifetime_version=2, shader_overlaps=[list(segment) for segment in shader_segments])
    return result


def attachments(events, metrics, negative=True):
    t = Timeline(events, "vulkan")
    bindings = select(events, "bind", g=1, external=0)
    used = {u["res"] for u in select(events, "use", g=1)}
    live = [b for b in bindings if b["res"] in used]
    require(len(bindings) == metrics["aliasBindings"] and len(live) == 5 and
            len(bindings)-len(live) == metrics["aliasUnreferenced"], "physical memory statistics")
    regions, ops = [], {}
    for b in select(live, "bind", kind=2):
        res = b["res"]
        write = one(select(events, "use", g=1, res=res, write=1), "attachment use")
        read = one(select(events, "use", g=1, res=res, write=0), "sampled use")
        init = one(select(events, "barrier", g=1, res=res, oldlayout=0, newlayout=2), "layout initialization")
        first = one(select(events, "record", cmd=init["cmd"], g=1, q=1), "attachment command")
        last = one(select(events, "record", batch=read["batch"], g=1, q=1), "last read command")
        draws = select(events, "draw", g=1, cmd=last["cmd"])
        require(first["batch"] == write["batch"] < read["batch"] and init["dst"] & 1024 and
                init["after"] & 256 and draws and all(t.before(init, d) for d in draws), "attachment stages")
        sample = one(select(events, "barrier", g=1, res=res, oldlayout=2, newlayout=5), "sampling transition")
        require(sample["cmd"] == last["cmd"] and sample["src"] & (1024 | 65536)
                and sample["dst"] & (128 | 65536) and sample["before"] & 256 and sample["after"] & 32
                and all(x["aspect"] == 1 and x["mip"] == x["layer"] == 0 and x["mips"] and x["layers"]
                        and x["sfamily"] == x["dfamily"] == 0xffffffff for x in (init, sample))
                and t.before(init, sample) and all(t.before(sample, d) for d in draws)
                and all(t.before(init, d) and t.before(d, sample)
                        for d in select(events, "draw", g=1, cmd=first["cmd"])), "sampling visibility")
        regions.append(Region(str(res), *physical(b), write["batch"], read["batch"]))
        ops[str(res)] = init, draws[-1]
    pairs = history(regions)
    require(len(regions) == 4 and pairs, "missing live attachment alias")
    for a, b, lo, hi in pairs:
        old, start = ops[a][1], ops[b][0]
        barriers = [e for e in select(events, "barrier", g=1, kind=0)
                    if e["src"] & 65536 and e["dst"] & 65536 and e["before"] & 65536 and
                    e["after"] & 65536 and t.before(old, e) and t.before(e, start)]
        label = f"late attachment handoff [{lo},{hi})"
        require(barriers, label)
        if negative:
            # Move every covering global barrier behind the initial layout
            # transition, while preserving the exact draw and readback records.
            changed = [e for e in events if e not in barriers]
            i = changed.index(start)+1
            changed[i:i] = [dict(e, cmd=start["cmd"]) for e in barriers]
            reject(lambda: attachments(changed, metrics, False), label)
    return dict(metrics=metrics, effective=[vars(r) for r in regions], overlaps=pairs)

def suite(root, offline, refresh=False, *, historical=False, pre_constants=False):
    require(not pre_constants or offline, "--pre-constants requires --offline")
    require(not historical or offline, "--historical requires --offline")
    if not offline:
        gs.manifest(root)
    require("CA_SHADER_LIFETIME_PROBES:BOOL=ON" in gs.read(root/"build.json")["config"], "probe build")
    result = {}
    for api in gs.APIS:
        for shape in SHAPES:
            control = None
            for layout in ("directed", "independent", "natural"):
                key = f"{api}-{shape}-{layout}"
                data, events = gs.evidence(root, key, api, "TestSyncAlias", offline,
                                           CASCADED_GS_SHAPE=shape, CASCADED_GS_LAYOUT=layout)
                run = result[key] = verify(data, events, api, shape, layout, historical=historical, pre_constants=pre_constants)
                if control is None:
                    control = run["readbacks"]
                require(control == run["readbacks"], "layout changed output")
                print(key, len(run["paths"]), "segments", run["waits"], "waits", flush=True)
    if not historical:
        require(any(result[f"vulkan-{shape}-natural"]["shader_overlaps"] for shape in SHAPES),
                "no natural Vulkan Shader temporary reuse")
    metrics = vk_original(root, offline, historical=historical)
    result["memory"] = attachments(gs.inspect(root/"memory")[1], metrics)
    data, events = gs.evidence(root, "split", "d3d12", "TestBufferSplit", offline)
    base.validate_split(events)
    require("rejected missing=1 resource=1 mask=1 intervening=1" in data, "split boundary controls")
    result["original"] = original_dx(root/"legacy", offline, pre_constants or historical)
    if not offline or refresh:
        gs.write(root/"summary.json", result)
    print("24 layout graphs, two boundary regressions, 16+4 D3D12 alias cases verified")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--offline", action="store_true")
    parser.add_argument("--pre-constants", action="store_true", help="recheck pre-GM-10C D3D12 traces only")
    parser.add_argument("--historical", action="store_true", help="recheck old traces with the original predicates")
    parser.add_argument("--refresh-summary", action="store_true", help="write a new summary after rechecking saved traces")
    args = parser.parse_args()
    suite(args.results, args.offline, args.refresh_summary, historical=args.historical, pre_constants=args.pre_constants)
