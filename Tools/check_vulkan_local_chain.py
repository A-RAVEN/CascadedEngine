"""Verify a Vulkan dispatch that reads one local buffer and writes another."""

import argparse
from collections import defaultdict
from itertools import combinations
from pathlib import Path
import re
import struct

import gpu_sync as gs
from gpu_sync import Timeline, one, require, select


TEST = "TestVulkanLocalChain"
KEY = "local-chain"
WORDS = 65536
BYTES = WORDS * 4
EDGES = (("P", "A"), ("A", "B"), ("A", "WA"), ("B", "C"), ("B", "WB"), ("C", "WC"))
ALL_COMMANDS = 65536
COMPUTE = 2048
TRANSFER = 4096
UNIFORM_READ = 8
SHADER_READ = 32
SHADER_WRITE = 64
TRANSFER_WRITE = 4096
MEMORY_WRITE = 65536


def logged(data, pattern):
    return one(re.findall(r"\[gs-local-chain\] " + pattern + r"\s*$", data, re.M), pattern)


def witnesses(folder, data):
    wrappers = {"P": int(logged(data, r"input wrapper=(\d+)"))}
    for name, delta in zip("ABC", (34, 51, 68)):
        wrapper = logged(data, rf"readback output={name} wrapper=(\d+) words={WORDS} mismatches=0")
        wrappers["W" + name] = int(wrapper)
        path = folder / f"vk-local-chain-{name}.bin"
        size = path.stat().st_size
        require(size == BYTES, f"witness {name}: expected {BYTES} bytes, got {size}")
        for index, (word,) in enumerate(struct.iter_unpack("<I", path.read_bytes())):
            expected = 0x51000000 + 3 * index + delta
            require(word == expected, f"witness {name} word {index}: expected {expected}, got {word}")
    require(all(wrappers.values()) and len(set(wrappers.values())) == len(wrappers), "distinct external buffers")
    return wrappers


def recording(timeline, op):
    command = timeline.command(op)
    record = one(select(timeline.events, "record", g=op["g"], cmd=op["cmd"]), "native command recording")
    require(record["q"] == command["q"] == 1 and timeline.before(record, op), "direct queue recording")
    return record["batch"]


def descriptors(timeline, op, batch):
    events = timeline.events
    recorded = [event for event in events[:timeline.position[id(op)]]
                if event.get("cmd") == op["cmd"] and event["g"] == op["g"]]
    start = max((i + 1 for i, event in enumerate(recorded) if event["tag"] == "dispatch"), default=0)
    tables = [event["table"] for event in select(recorded[start:], "descriptor")]
    require(tables and all(tables) and len(tables) == len(set(tables)), "native descriptor set binding")
    storage = [event for event in select(events, "storage") if event["table"] in tables]
    uniform = one([event for event in select(events, "uniform") if event["table"] in tables], "uniform descriptor")
    require(len(storage) == 2 and all(timeline.position[id(event)] < timeline.position[id(op)]
                                      for event in [*storage, uniform]), "storage descriptor writes")
    operands, slots = [], []
    for write, access in ((0, SHADER_READ), (1, SHADER_READ | SHADER_WRITE)):
        view = one([event for event in storage if select(events, "use", res=event["res"],
                    q=1, batch=batch, kind=1, write=write, access=access)], "storage operand access")
        require(view["offset"] == 0 and view["size"] in (BYTES, (1 << 64) - 1), "storage view covers the buffer")
        operands.append(view["res"])
        slots.append((tables.index(view["table"]), view["binding"], view["element"]))
    require(operands[0] != operands[1], "source and target share a native buffer")
    require(slots[0] != slots[1], "source and target share a descriptor slot")
    require(uniform["offset"] == 0 and uniform["size"] >= 4, "increment uniform range")
    return operands, uniform, slots


def visible(timeline, source, consumer, res, before, after, src_stage, size):
    bars = select(timeline.events, "barrier", kind=1, res=res)
    require(any(bar["offset"] == 0 and bar["size"] >= size and bar["src"] & src_stage
                and bar["dst"] & (COMPUTE | ALL_COMMANDS) and bar["before"] & before and bar["after"] & after
                and timeline.before(source, bar) and timeline.before(bar, consumer) for bar in bars),
            f"buffer {res}: missing native visibility before dispatch {consumer['pass']}")


def physical(timeline, bindings, operations):
    regions = {}
    for name, binding in bindings.items():
        first, last = operations[name]
        batches = (recording(timeline, first), recording(timeline, last))
        require((binding["first"], binding["last"]) == batches, f"{name}: bound lifetime differs from native use")
        require(binding["heap"] and 0 <= binding["start"] < binding["end"], f"{name}: missing physical binding")
        regions[name] = dict(res=binding["res"], heap=binding["heap"], start=binding["start"],
                             end=binding["end"], first=batches[0], last=batches[1])
    for (a, left), (b, right) in combinations(regions.items(), 2):
        if left["heap"] != right["heap"] or max(left["start"], right["start"]) >= min(left["end"], right["end"]):
            continue
        if right["first"] < left["first"]:
            a, b, left, right = b, a, right, left
        require(left["last"] < right["first"], f"live physical overlap {a}->{b}")
        previous_write, last = operations[a]
        first = operations[b][0]
        transfer_source = previous_write["tag"] == "constant_copy"
        old_stages = COMPUTE | (TRANSFER if transfer_source else 0)
        old_access = TRANSFER_WRITE if transfer_source else SHADER_WRITE
        new_stage, new_access = ((TRANSFER, TRANSFER_WRITE) if first["tag"] == "constant_copy"
                                 else (COMPUTE, SHADER_WRITE))
        require(any((bar["src"] & ALL_COMMANDS or (bar["src"] & old_stages) == old_stages)
                    and bar["dst"] & (ALL_COMMANDS | new_stage) and bar["before"] & (MEMORY_WRITE | old_access)
                    and bar["after"] & (MEMORY_WRITE | new_access)
                    and timeline.before(last, bar) and timeline.before(bar, first)
                    for bar in select(timeline.events, "barrier", kind=0)), f"missing alias handoff {a}->{b}")
    return regions


def verify(folder, data, events):
    timeline = Timeline(events, "vulkan")
    begin = one(select(events, "begin"), "local chain graph")
    require(all(event["g"] == begin["g"] for event in events), "unexpected graph execution")
    end = one(select(events, "end", status=3, error=0), "successful graph")
    submits = select(events, "submit")
    require(submits and len(submits) == end["submits"] and all(s["ok"] == 1 and s["q"] == 1 for s in submits),
            "successful native direct-queue submissions")
    logged(data, rf"submit status=3 error=0 submissions={end['submits']} deferred={end['deferred']}")
    logged(data, r"complete status=0")
    mode = one(select(events, "place_mode"), "placement mode")
    require(mode.get("version") == 2 and mode["reserved"] == 0, "natural placement")
    require(not select(events, "alias_lifetime"), "lifetime intervention")

    wrappers = witnesses(folder, data)
    upload = one(select(events, "copy"), "native input upload")
    require(upload["src"] and upload["dstoffset"] == 0 and upload["size"] == BYTES, "whole input upload")
    upload_batch = recording(timeline, upload)
    names = {"P": upload["dst"]}
    writes = {"P": upload}
    reads = defaultdict(list)
    uniforms = {}
    uses = {(upload["dst"], upload_batch, TRANSFER_WRITE, 1)}
    dispatches = select(events, "dispatch")
    require(len(dispatches) == len(EDGES), "dispatch count")
    shader_slots = None
    for pass_id, (source, target) in enumerate(EDGES):
        op = one(select(dispatches, "dispatch", **{"pass": pass_id}), f"dispatch {pass_id}")
        require((op["x"], op["y"], op["z"]) == (WORDS // 64, 1, 1), "whole dispatch")
        batch = recording(timeline, op)
        (src, dst), uniform, slots = descriptors(timeline, op, batch)
        if shader_slots is None:
            shader_slots = slots
        require(slots == shader_slots, "shader resource slots changed between dispatches")
        require(src == names[source] and dst not in names.values(), f"native edge {source}->{target}")
        producer = writes[source]
        require(recording(timeline, producer) < batch and timeline.before(producer, op), f"dependency {source}->{target}")
        access, stage = ((TRANSFER_WRITE, TRANSFER) if source == "P" else (SHADER_WRITE, COMPUTE | ALL_COMMANDS))
        visible(timeline, producer, op, src, access, SHADER_READ, stage, BYTES)
        names[target], writes[target] = dst, op
        reads[source].append(op)
        require(uniform["res"] not in uniforms, "constant source shared between dispatches")
        uniforms[uniform["res"]] = (uniform["size"], op)
        uses.update(((src, batch, SHADER_READ, 0), (dst, batch, SHADER_READ | SHADER_WRITE, 1)))

    use_rows = select(events, "use")
    require(all(row["q"] == row["kind"] == 1 for row in use_rows) and len(use_rows) == len(uses)
            and {(row["res"], row["batch"], row["access"], row["write"]) for row in use_rows} == uses,
            "usage records differ from native transfer and dispatch operands")

    known = set(names.values()) | uniforms.keys()
    binds = select(events, "bind")
    require(len(binds) == len(known) and all(b["kind"] == 1 for b in binds), "buffer bindings")
    require(known == {b["res"] for b in binds} and 0 not in known and upload["src"] not in known,
            "binding identities")
    by_resource = {b["res"]: b for b in binds}
    for name, wrapper in wrappers.items():
        binding = by_resource[names[name]]
        require(binding["external"] == 1 and binding["wrapper"] == wrapper
                and binding["end"] - binding["begin"] >= BYTES, f"external buffer {name} identity and size")

    local, operations = {}, {}
    for name in "ABC":
        binding = by_resource[names[name]]
        require(binding["external"] == 0 and binding["end"] - binding["start"] >= BYTES, f"local buffer {name}")
        last = one([op for op in reads[name] if all(old is op or timeline.before(old, op) for old in reads[name])],
                   f"last native reader {name}")
        local[name], operations[name] = binding, (writes[name], last)

    copies = select(events, "constant_copy")
    require(len(copies) == len(uniforms), "constant uploads")
    for index, (res, (size, use)) in enumerate(uniforms.items()):
        binding = by_resource[res]
        require(binding["external"] == 0 and binding["end"] - binding["start"] >= size, "local constant binding")
        copy = one(select(copies, "constant_copy", dst=res), "native constant upload")
        visible(timeline, copy, use, res, TRANSFER_WRITE, UNIFORM_READ, TRANSFER, size)
        name = f"constant{index}"
        local[name], operations[name] = binding, (copy, use)
    require(len({binding["obj"] for binding in local.values()}) == len(local), "distinct local allocation identities")
    regions = physical(timeline, local, operations)
    for src, dst in (("A", "B"), ("B", "C")):
        require(regions[dst]["first"] <= regions[src]["last"], f"missing simultaneous local access {src}->{dst}")
    return dict(submissions=len(submits), wordsPerWitness=WORDS, bindings=regions, external=wrappers)


def suite(root, offline):
    if not offline:
        gs.manifest(root)
    config = gs.read(root / "build.json")["config"]
    require("CA_SHADER_LIFETIME_PROBES:BOOL=ON" in config and "CMAKE_BUILD_TYPE:STRING=RelWithDebInfo" in config,
            "expected RelWithDebInfo probe build")
    data, events = gs.evidence(root, KEY, "vulkan", TEST, offline)
    meta = gs.read(root / f"{KEY}.json")
    require(meta["timeout"] == 180 and meta["limit"] == gs.LIMIT, "unexpected process limits")
    result = verify(root / KEY, data, events)
    if not offline:
        gs.write(root / "summary.json", result)
    print("Vulkan local chain verified", result, flush=True)
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--offline", action="store_true")
    args = parser.parse_args()
    suite(args.results, args.offline)
