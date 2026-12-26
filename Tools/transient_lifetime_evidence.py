"""Verify graph-local lifetimes against submitted GPU work and physical bindings."""
from itertools import combinations

from check_gpu_alias_handoffs import vulkan_record
from gpu_sync import Timeline, one, require, select
from transient_interval_replay import intervals
from transient_intervals import read_trace
from transient_mirror_evidence import copies, no_virtual_requests
from transient_render_evidence import (check_dx_image, check_vk_table, check_vk_view, dx_buffer, dx_descriptor,
                                       previous, raster, vk_operand, vk_storage)
from transient_scaling_check import records


def submitted_batches(t, graph, ops, rows, entry):
    image = entry["kind"] == "image"
    contexts, calls = {}, {"draw": [], "dispatch": []}
    for r in rows:
        if "cmd" not in r:
            continue
        events = contexts.setdefault(r["cmd"], [])
        if r["tag"] in calls:
            calls[r["tag"]].append((r, events.copy()))
            events.clear()
        else:
            events.append(r)
    producers = [o for o in ops if o["role"] == "produce"]
    missing = set()
    draw_rows = raster(t, rows, [dict(op="clearDraw", source=o["vertex"], destination=o["local"])
                                 for o in producers] if image else [], missing)
    require(not missing, f"graph {graph}: missing native attachment records: {missing}")
    draw_ids = {d["drawEvent"]: d["passId"] for d in draw_rows}
    logical_draws = producers if image else []
    logical_computes = [o for o in ops if not image or o["role"] == "consume"]
    samples = {}
    for kind, logical in (("draw", logical_draws), ("dispatch", logical_computes)):
        seen = set()
        for native, context in calls[kind]:
            idx = draw_ids[native["serial"]] if kind == "draw" else native["pass"]
            require(0 <= idx < len(logical) and idx not in seen, f"graph {graph}: {kind} pass ordinal {idx}")
            seen.add(idx)
            op = logical[idx]
            samples[op["pass"]] = native, context
            if kind == "dispatch":
                x = (entry["width"] + (7 if image else 63)) // (8 if image else 64)
                y = (entry["height"] + 7) // 8 if image else 1
                require((native["x"], native["y"], native["z"]) == (x, y, 1), "native dispatch extent")
            else:
                require((native["indexed"], native["count"], native["instances"]) == (0, 3, 1),
                        "native full-screen draw extent")
        require(len(seen) == len(logical), f"graph {graph}: missing {kind} command")
    return samples


def shader_buffer(t, rows, event, context, table, slot, wrapper, width, internal, write):
    if t.api == "vulkan":
        binding = vk_operand(rows, wrapper, 1, not internal)
        vk_storage(t, rows, event, table, slot, binding, width, int(write))
    else:
        binding = one(select(context, "bind", obj=wrapper, kind=1, internal=int(internal),
                             usage=2 if write else 1, write=int(write)), "buffer bound for native shader")
        require(binding["batch"] == event["batch"] and binding["seq"] < event["seq"], "shader binding batch/order")
        stride = dx_buffer(t, rows, binding, wrapper, width, internal)
        require(stride == 4, "shader uint buffer stride")
        missing = set()
        dx_descriptor(t, rows, table, binding, stride, slot, missing)
        require(not missing, f"missing native buffer table copy in event {event['serial']}")
    return binding["res"]


def sampled_image(t, rows, event, context, table, handle):
    if t.api == "d3d12":
        read = one(select(context, "bind", obj=handle, kind=2, usage=1, write=0, stages=32), "sampled image")
        check_dx_image(rows, read, handle)
        copy = one(select(rows, "table_image_copy", table=table, slot=1), "image table slot")
        desc = previous(rows, "srv_2d", copy, view=copy["source"])
        require(copy["uav"] == 0 and copy["serial"] < event["serial"] and
                read["batch"] == event["batch"] and read["seq"] < event["seq"] and
                (desc["res"], desc["mip"], desc["mips"], desc["plane"], desc["format"]) ==
                (read["res"], 0, 1, 0, 2), "native D3D12 image SRV, subresources or dispatch order")
    else:
        read = vk_operand(rows, handle, 2, False)
        desc = one(select(rows, "sampled_view", table=table, binding=1, element=0), "sampled image slot")
        require(desc["layout"] == 5 and desc["serial"] < event["serial"], "sampled descriptor layout/time")
        check_vk_view(rows, desc, read["res"], desc["view"])
        use = one(select(rows, "use", res=read["res"], kind=2, batch=vulkan_record(t, event)["batch"],
                         q=t.command(event)["q"]), "sampled image submitted access")
        require((use["write"], use["access"]) == (0, 32), "native sampled access")
    return read["res"]


def native_access(t, rows, event, context, op, count, image):
    produce = op["role"] == "produce"
    draw = event["tag"] == "draw"
    bind = one(select(context, "graphics_descriptor" if draw else "descriptor"), "active shader table")
    table = bind["table"]
    require(table and t.command(event)["q"] == 1, "expected submitted Direct graph pass")
    fields = [("token", 1, 4, False, False)] if produce else [
        ("token", 2, 4, False, True), ("result", 3, count * op["words"] * 4, False, True)]
    if not image:
        fields.append(("local", 2 if produce else 1, op["words"] * 4, True, produce))
    bound = {field: shader_buffer(t, rows, event, context, table, slot, op[field], width, internal, write)
             for field, slot, width, internal, write in fields}
    if image and not draw:
        bound["local"] = sampled_image(t, rows, event, context, table, op["local"])
    if draw:
        tag = "bind" if t.api == "d3d12" else "attachment"
        fields_match = {"kind": 2, "usage": 4} if t.api == "d3d12" else {"slot": 0}
        bound["local"] = one(select(context, tag, **fields_match), "draw color attachment")["res"]
    if t.api == "d3d12":
        cb = one(select(context, "cbread", table=table, index=0), "bound lifetime shader constants")
        view = previous(rows, "cbview", cb, table=table, slot=0, snap=cb["snap"])
        copied = one(select(rows, "cbcopy", snap=cb["snap"], res=view["res"]), "submitted constant data")
        require(view["addr"] == copied["base"] + copied["dst"] and 0 < copied["size"] <= view["size"] and
                t.before(copied, event) and cb["batch"] == event["batch"], "shader constants in submitted command")
        inventory = [(r["slot"], r["uav"]) for r in rows if r["tag"] in ("table_buffer_copy", "table_image_copy")
                     and r["table"] == table]
        expected = [(slot, int(write)) for _, slot, _, _, write in fields]
        if image and not draw:
            expected.append((1, 0))
        require(sorted(inventory) == sorted(expected), "D3D12 shader table inventory")
    else:
        actual = check_vk_table(t, rows, bind, table)
        expected_slots = {(0, 0), *((slot, 0) for _, slot, _, _, _ in fields)}
        if image and not draw:
            expected_slots.add((1, 0))
        require(set(actual) == expected_slots and actual[0, 0]["type"] == 6, "Vulkan argument/constant slot inventory")
        require(sorted(r["binding"] for r in select(rows, "storage", table=table)) ==
                sorted(slot for _, slot, _, _, _ in fields), "Vulkan storage table inventory")
        require(len(select(rows, "sampled_view", table=table)) == int(image and not draw), "image table inventory")
    return bound, table


def object_placement(t, rows, handle, native, first, last, size, image, requests):
    allocations = select(rows, "iv_bind", res=native)
    if t.api == "vulkan":
        binding = vk_operand(rows, handle, 2 if image else 1, False)
        plan = one(select(rows, "effective", res=native, obj=binding["obj"]), "effective local binding")
        require(binding["res"] == native and (plan["first"], plan["last"]) == (first, last) ==
                (binding["first"], binding["last"]), "native Vulkan accesses vs planned lifetime")
        raw = one(select(rows, "requirements", obj=binding["obj"]), "native resource requirements")
        begin = plan["base"] + plan["offset"]
        heap, native_size = plan["heap"], plan["size"]
        require(raw["size"] == native_size and begin % raw["align"] == 0, "Vulkan memory requirements")
        alignment, start, end = raw["align"], begin, begin + native_size
        require(len(allocations) == int(plan["path"] == 1) and plan["path"] in (1, 2, 3),
                "Vulkan allocation route or virtual interval evidence")
    else:
        native_binding = one(allocations, "D3D12 placed resource")
        heap, begin, native_size = (native_binding[k] for k in ("heap", "start", "size"))
        alignment = None
        start, end = begin, begin + native_size
        if not image:
            slice_ = one(select(rows, "gbuffer", obj=handle), "D3D12 logical slice")
            require((slice_["res"], slice_["heap"], slice_["begin"], slice_["end"], slice_["first"], slice_["last"],
                     slice_["size"]) == (native, heap, begin, begin + native_size, first, last, size),
                    "slice physical owner or closed logical lifetime mismatch")
            start, end = begin + slice_["base"], begin + slice_["base"] + slice_["reserved"]
            require(0 <= slice_["base"] and size <= slice_["reserved"] and end <= begin + native_size,
                    "logical slice out of bounds")
    request = None
    if allocations:
        a = one(allocations, "native reservation")
        r = one([r for r in requests if (r["epoch"], r["block"], r["slot"]) ==
                 (a["epoch"], a["block"], a["slot"])], "reservation at native binding")
        require((heap, begin, native_size) == (a["heap"], a["start"], a["size"]) and native_size == r["size"],
                "native backing does not match the submitted local operand")
        if t.api == "d3d12" and not image:
            slices = select(rows, "gbuffer", res=native)
            span = min(s["first"] for s in slices), max(s["last"] for s in slices)
        else:
            span = first, last
        require((r["first"], r["last"]) == span and (alignment is None or alignment == r["align"]),
                "physical reservation first/last/alignment mismatch")
        alignment = r["align"]
        request = {k: r[k] for k in ("event", "epoch", "block", "slot", "first", "last", "availability")}
    require(heap and alignment and end - start >= size, "local native allocation extent")
    return dict(native=native, heap=heap, start=start, end=end, first=first, last=last, payload=size,
                allocationStart=begin, allocationBytes=native_size, alignment=alignment, request=request)


def overlap_summary(objects, events, t, order):
    live_pairs, reuses = [], []
    peak_count = peak_payload = peak_ranges = peak_native = 0
    for o in objects:
        live = [v for v in objects if v["first"] <= o["first"] <= v["last"]]
        peak_count = max(peak_count, len(live))
        peak_payload = max(peak_payload, sum(v["payload"] for v in live))
        peak_ranges = max(peak_ranges, sum(v["end"]-v["start"] for v in live))
        native_ranges = {(v["heap"], v["allocationStart"], v["allocationBytes"]) for v in live}
        peak_native = max(peak_native, sum(size for _, _, size in native_ranges))
    for a, b in combinations(objects, 2):
        together = max(a["first"], b["first"]) <= min(a["last"], b["last"])
        left, right = max(a["start"], b["start"]), min(a["end"], b["end"])
        if together:
            live_pairs.append([a["id"], b["id"]])
        if a["heap"] == b["heap"] and left < right:
            require(not together, f"live storage collision for objects {a['id']}, {b['id']}")
            old, new = (a, b) if a["last"] < b["first"] else (b, a)
            require(t.before(events[old["consume"]["event"]], events[new["produce"]["event"]]),
                    "native reuse without an ordered last consumption/first production")
            reuses.append(dict(old=old["id"], new=new["id"], heap=a["heap"], start=left, end=right))
    require(peak_count == (1 if order == "chain" else len(objects)),
            f"{order}: actual closed batch lifetimes have peak {peak_count} over {len(objects)}")
    if order == "chain":
        require(all(a["last"] < b["first"] and t.before(events[a["consume"]["event"]], events[b["produce"]["event"]])
                    for a, b in zip(objects, objects[1:])), "next producer started before previous final consumption")
    else:
        require(all(t.before(events[a["produce"]["event"]], events[b["consume"]["event"]])
                    for a in objects for b in objects), "overlap graph consumed before all producers ran")
    return dict(peakLiveObjects=peak_count, peakLivePayloadBytes=peak_payload, peakLiveRangeBytes=peak_ranges,
                peakLiveNativeAllocationBytes=peak_native,
                concurrentPairs=live_pairs, reusedPairCount=len(reuses), reusedPairs=reuses,
                distinctReusedIntervals=len({(p["heap"], p["start"], p["end"]) for p in reuses}))


def virtual_backing_bytes(blocks):
    total = 0
    for b in blocks:
        if b["committedBytes"] is None:
            require(b["peakOffset"] == b["placementRequests"] == b["nativeBindings"] == 0
                    and b["heap"] is None and b["base"] is None,
                    f"graph {b['graph']} epoch {b['epoch']} block {b['block']}: missing native backing")
        else:
            total += b["committedBytes"]
    return total


def verify_native(folder, entry, graph_rows, op_rows):
    events = read_trace(folder, entry["nonce"])
    t = Timeline(events, entry["api"])
    image = entry["kind"] == "image"
    count, words = entry["count"], entry["width"] * entry["height"]
    require(entry["kind"] in ("image", "buffer") and entry["order"] in ("overlap", "chain") and count > 0 and words > 0,
            "invalid lifetime input")
    begins = select(events, "begin")
    require(len(begins) == len(graph_rows) == 4 and [r["rep"] for r in graph_rows] == list(range(4))
            and len(op_rows) == 8 * count, "lifetime invocation graph/op inventory")
    space = intervals(events, verify_empty=lambda g: no_virtual_requests(t, g))
    result = []
    case = one(select(records((folder / "test_output/TestTransientLifetimes.log").read_text(
        encoding="utf8", errors="replace"), "[F-LIFE] "), "case"), "caller device")
    adapter = one(select(events, "adapter"), "selected native device")
    native_luid = adapter["luid"] if t.api == "vulkan" else ((adapter["high"] << 32) | adapter["low"])
    require(native_luid == case["luid"] and case["backend"] == t.api, "native adapter identity")
    for begin, receipt in zip(begins, graph_rows):
        g, rep = begin["g"], receipt["rep"]
        rows = [r for r in events if r["g"] == g]
        ops = [o for o in op_rows if o["rep"] == rep]
        order = [(i, role) for i in range(count) for role in ("produce", "consume")]
        if entry["order"] == "overlap":
            order = [(i, role) for role in ("produce", "consume") for i in range(count)]
        require([(o["id"], o["role"]) for o in ops] == order and [o["pass"] for o in ops] == list(range(len(order)))
                and all(o["words"] == words and o["wordOffset"] == words * o["id"] for o in ops),
                f"graph {g}: caller pass ordering, object size or offsets")
        require(len({o["local"] for o in ops}) == count and all(len({o[key] for o in ops}) == 1
                for key in ("token", "result")) and ops[0]["token"] != ops[0]["result"], "logical operand identities")
        submits = [r for r in rows if r["tag"] == "list"]
        end = one(select(rows, "end"), "graph termination")
        require(begin["deferred"] and begin["gen"] == receipt["generation"] and receipt["owner"] > 0 and
                (end["status"], end["error"]) == (receipt["status"], receipt["error"]) == (3, 0) and
                receipt["ready"] and receipt["ok"] and not receipt["present"] and
                receipt["submissions"] == len({r["submit"] for r in submits}) and
                receipt["seed"] == entry["seed"] + 53 * rep, f"graph {g}: native completion and submissions")
        signals = [r for r in select(rows, "signal", ok=1) if r.get("timeline", r.get("kind")) == 1]
        mask = 0
        covered = set()
        for q, name in ((1, "direct"), (2, "compute"), (4, "copy")):
            qs = [s for s in signals if s["q"] == q]
            require(max((s["value"] for s in qs), default=0) == receipt[name], f"graph {g}: {name} signal")
            if qs:
                mask |= q
                signal = max(qs, key=lambda s: s["value"])
                covered.update(next(prefix for value, prefix, _ in t.signals[signal["fence"], signal["gen"]]
                                    if value == signal["value"]))
        require(receipt["submitted"] == receipt["signaled"] == mask and
                {(g, r["cmd"]) for r in submits} <= covered, "queue mask or uncovered submitted command")
        commands = submitted_batches(t, g, ops, rows, entry)
        objects, receipts, bindings = [], {}, {}
        for op in ops:
            native, context = commands[op["pass"]]
            bound, table = native_access(t, rows, native, context, op, count, image)
            submit = t.command(native)
            batch = native["batch"] if t.api == "d3d12" else vulkan_record(t, native)["batch"]
            receipts[op["id"], op["role"]] = dict(event=native["serial"], passIndex=op["pass"], batch=batch,
                cmd=native["cmd"], submit=submit["submit"], queue=submit["q"], nativeQueue=submit["queue"],
                table=table, operands=bound)
            for key, res in bound.items():
                require(bindings.setdefault((key, op[key]), res) == res, "native operand changed within graph")
        upload = [dict(destination=ops[0]["token"], offset=0, bytes=4)]
        if image:
            vertices = {o["vertex"] for o in ops if o["role"] == "produce"}
            require(len(vertices) == 1, "vertex identity changed within graph")
            upload.append(dict(destination=next(iter(vertices)), offset=0, bytes=36))
        copies(t, g, upload)
        require(sum(u["bytes"] for u in upload) == receipt["uploadBytes"], "upload byte count")
        requests = [r for r in space["requests"] if r["graph"] == g]
        by_serial = {e["serial"]: e for e in rows}
        for i in range(count):
            both = [o for o in ops if o["id"] == i]
            handle = both[0]["local"]
            require(both[1]["local"] == handle, "caller local identity differs between producer and consumer")
            p, c = receipts[i, "produce"], receipts[i, "consume"]
            require(t.before(by_serial[p["event"]], by_serial[c["event"]]), "consumer precedes its producer")
            obj = object_placement(t, rows, handle, bindings["local", handle], p["batch"], c["batch"],
                                   words * (16 if image else 4), image, requests)
            objects.append(dict(id=i, handle=handle, produce=p, consume=c, **obj))
        blocks = [b for b in space["blocks"] if b["graph"] == g]
        other = [r for r in select(rows, "effective") if r["path"] in (2, 3)]
        virtual_bytes = virtual_backing_bytes(blocks)
        all_demands = requests + other
        peak_demand = max(sum(d["size"] for d in all_demands if d["first"] <= start <= d["last"])
                          for start in {d["first"] for d in all_demands})
        result.append(dict(rep=rep, graph=g, objects=objects, logicalPayloadBytes=sum(o["payload"] for o in objects),
                           virtualBlocks=blocks, graphVirtualBackingBytes=virtual_bytes,
                           graphNativeBackingBytes=None if other else virtual_bytes,
                           graphNonvirtualResourceRequirements=sum(r["size"] for r in other),
                           graphPeakLiveRequirementBytes=peak_demand,
                           graphSumRequestBytes=sum(r["size"] for r in all_demands), requests=requests,
                           signals=signals, **overlap_summary(objects, by_serial, t, entry["order"])))
    return dict(repetitions=result)
