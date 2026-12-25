"""Offline cross-checks for the GS-02 lifetime fixture."""
from itertools import product

from gpu_sync import Timeline, one, require, select


def check(data, events, api):
    timeline = Timeline(events, api)
    vk = api == "vulkan"
    pos = lambda row: timeline.position[id(row)]
    markers = []
    for line in data.splitlines():
        line = line.removeprefix("\x1b[0m")
        if line.startswith("[sync-lifetime] "):
            markers.append(dict(field.split("=", 1) for field in line.split()[1:]))

    phases = ["upload", "prepare", "old", "partial", "new", "second-slot"]
    phases += ["return-direct"] if vk else []
    phases += ["retired"]
    entries = ("ordinary", "deferred")
    require(markers and markers[-1] == {"phase": "pass"} and
            [(m.get("entry"), m.get("phase")) for m in markers[:-1]] ==
            [(entry, phase) for entry in entries for phase in phases], "lifetime marker sequence")
    begins = select(events, "begin")
    require([b["graph"] for b in begins] ==
            [int(m["graph"]) for m in markers if "graph" in m], "lifetime graph correspondence")
    require(len({b["g"] for b in begins}) == len(begins) and
            all(b["deferred"] == 1 for b in begins), "lifetime graph execution identity")
    require(all(e["status"] == 3 and e["error"] == 0 for e in select(events, "end")),
            "lifetime submission failed")
    require(len(timeline.queues) == 2 and set(timeline.queues) == {1, 2} and
            len(set(timeline.timelines.values())) == 2, "lifetime queue topology")
    reuse = one(select(events, "lifetime_reuse"), "controlled same-storage reuse")
    require(reuse["g"] == 0 and pos(reuse) < pos(begins[0]) and reuse["old"] == reuse["next"] != 0
            and reuse["next_gen"] == reuse["old_gen"] + 1 and reuse["old_gen"] > 0
            and reuse["direct"] > 0 and reuse["compute"] > 0 and reuse["readers"] > 0
            and all(reuse[k] == 1 for k in ("dirty", "reset_access", "reset_state",
                                           "stale_rejected", "clean_generation")), "lifetime reuse evidence")
    gates = select(events, "gate")
    require(len(gates) == 6, "lifetime gate count")
    instances = iter(begins)
    result = {}
    vk_offsets = {}
    for index, entry in enumerate(entries):
        evidence = {m["phase"]: m for m in markers if m.get("entry") == entry}
        graphs = {phase: next(instances) for phase in phases if "graph" in evidence[phase]}
        old = graphs["old"]["g"]
        new = graphs["new"]["g"]
        last = graphs.get("return-direct", graphs["new"])["g"]
        arm, opened, removed = gates[index * 3:index * 3 + 3]
        require([g["action"] for g in (arm, opened, removed)] == [3 if vk else 0, 1, 2]
                and all(g["ok"] == 1 and g["fence"] == arm["fence"] != 0 for g in (arm, opened, removed))
                and arm["g"] == graphs["prepare"]["g"] and opened["g"] == new and removed["g"] == last
                and pos(arm) < pos(graphs["old"]) < pos(graphs["new"]) < pos(opened) < pos(removed),
                "lifetime gate sequence")
        if vk:
            require({s["family"] for s in select(events, "list", g=old, q=2)} == {arm["family"]}
                    and arm["family"] not in {s["family"] for s in select(events, "list", g=old, q=1)},
                    "lifetime Vulkan gate family")
        else:
            require(arm["q"] == 2 and all(g["value"] == 1 for g in (arm, opened, removed)),
                    "lifetime D3D12 gate point")

        partial, second, retired = (evidence[p] for p in ("partial", "second-slot", "retired"))
        require(partial["alive"] == second["alive"] == "1" and
                retired == dict(phase="retired", entry=entry, alive="0", oldRead="1", newRead="1"),
                "lifetime weak references or readbacks")
        direct, compute, newer = int(partial["direct"]), int(partial["compute"]), int(second["direct"])
        require(0 < direct < newer and compute > 0, "lifetime completion values")
        old_end = one(select(events, "end", g=old), "old graph end")
        new_end = one(select(events, "end", g=new), "new graph end")
        require(pos(new_end) < pos(opened), "lifetime new submission completed after opening gate")
        old_compute = {timeline.key(s) for s in select(events, "list", g=old, q=2)}
        require(all(old_compute.isdisjoint(timeline.order[timeline.key(s)])
                    for s in select(events, "list", q=1) if s["g"] in (old, new)),
                "lifetime independent Direct submission depended on gated Compute")
        require(not any(pos(arm) < pos(e) < pos(opened) and e["tag"] in ("contextwait", "slotwait", "batchwait", "drain")
                        for e in events), "lifetime CPU wait or drain before gate release")
        if vk:
            require(pos(opened) < pos(graphs["return-direct"]), "lifetime early readback helper")
        else:
            require((old_end["direct"], old_end["compute"], new_end["direct"], new_end["compute"]) ==
                    (direct, compute, newer, 0), "lifetime D3D12 graph completion sets")
            checks = [(old, direct, 0, 0), (old, 0, compute, 1), (new, newer, 0, 0),
                      (new, 0, compute, 1)]
            polls = [p for p in select(events, "poll") if pos(graphs["old"]) < pos(p) < pos(opened)]
            require([(p["g"], p["direct"], p["compute"], p["status"]) for p in polls] == checks
                    and all(p["gen"] == timeline.generation and bool(p["timeout"]) == (p["status"] == 0)
                            for p in polls)
                    and pos(old_end) < pos(polls[0]) < pos(polls[1]) < pos(graphs["new"])
                    and pos(new_end) < pos(polls[2]) < pos(polls[3]), "lifetime partial completion polls")
            completed = one(select(events, "poll", g=new, direct=direct, compute=compute, status=0,
                                   gen=timeline.generation), "lifetime full-set completion poll")
            require(pos(opened) < pos(completed) < pos(removed), "lifetime full-set poll order")

        def graph_evidence(graph, marker, compute_queue, direct_point, compute_point):
            queues = {1: direct_point}
            if compute_point:
                queues[compute_queue] = compute_point
            require({s["q"] for s in select(events, "list", g=graph)} == set(queues),
                    "lifetime submitted queues")
            signals = [s for s in select(events, "signal", g=graph)
                       if s.get("timeline", s.get("kind")) == 1]
            require(len(signals) == len(queues) and {s["q"]: s["value"] for s in signals} == queues and
                    all(s["ok"] == 1 and s["gen"] == timeline.generation for s in signals),
                    "lifetime actual timeline points")
            dispatch = one(select(events, "dispatch", g=graph), "lifetime dispatch")
            desc = one(select(events, "descriptor", g=graph, cmd=dispatch["cmd"]), "lifetime descriptor")
            require(desc["table"] > 0 and pos(desc) < pos(dispatch) and
                    timeline.command(dispatch)["q"] == compute_queue, "lifetime descriptor or dispatch queue")
            identities = {role: int(marker[role]) for role in ("input", "output", "target")}
            require(len(set(identities.values())) == 3 and min(identities.values()) > 0,
                    "lifetime object identities")
            pubs = select(events, "publish", g=graph)
            require(len(pubs) == 3, "lifetime independent publication count")
            native = {}
            for role, identity in identities.items():
                kind = 2 if role == "target" else 1
                # Match the relative layout of the public and GraphAccess identities.
                # Their common translation is specific to the build and resource kind.
                offset = 0
                if vk:
                    traced = sorted({b["obj"] for b in select(events, "bind", g=graph, kind=kind, external=1)})
                    reported = sorted(value for name, value in identities.items()
                                      if (name == "target") == (kind == 2))
                    require(len(traced) == len(reported), "lifetime Vulkan identity extent")
                    offsets = {actual - public for actual, public in zip(traced, reported)}
                    require(len(offsets) == 1, "lifetime Vulkan identity translation")
                    offset = offsets.pop()
                    require(vk_offsets.setdefault(kind, offset) == offset, "lifetime Vulkan identity layout")
                obj = identity + offset
                q = 1 if role == "target" else compute_queue
                pub = one(select(pubs, "publish", obj=obj, q=q, value=queues[q], gen=timeline.generation),
                          "lifetime object publication")
                bindings = select(events, "bind", g=graph, obj=obj, kind=2 if role == "target" else 1,
                                  **({"external": 1} if vk else {"internal": 0}))
                if vk:
                    bound = one(bindings, "lifetime Vulkan binding")
                    used = one(select(events, "use", g=graph, res=bound["res"], q=q,
                                      write=int(role != "input")), "lifetime Vulkan object use")
                    record = one(select(events, "record", g=graph, batch=used["batch"], q=q),
                                 "lifetime Vulkan use recording")
                    require(role == "target" or record["cmd"] == dispatch["cmd"],
                            "lifetime Vulkan descriptor use")
                    op = record
                else:
                    op = one([b for b in bindings if b["write"] == int(role != "input") and
                              (role == "target" or b["cmd"] == dispatch["cmd"])],
                             "lifetime D3D12 binding")
                    bound = op
                    require(pub["res"] == bound["res"] and pub["write"] == int(role != "input" or not compute_point),
                            "lifetime D3D12 publication binding")
                require(timeline.command(op)["q"] == q, "lifetime object queue")
                timeline.published(op, obj)
                native[role] = bound["res"]
            slot = one(select(events, "slot", g=graph), "lifetime slot selection")
            if not vk:
                acquired = one(select(events, "acquire", g=graph, slot=slot["slot"]), "lifetime slot acquisition")
                released = one(select(events, "release", g=graph, slot=slot["slot"]), "lifetime slot release")
                require(pos(acquired) < pos(slot) < pos(released), "lifetime D3D12 slot order")
            return slot, desc, identities, native

        old_slot, old_desc, old_ids, old_native = graph_evidence(old, partial, 2, direct, compute)
        new_slot, new_desc, new_ids, new_native = graph_evidence(new, second, 1, newer, 0)
        require(old_slot["slot"] != new_slot["slot"] and (not vk or old_slot["context"] != new_slot["context"])
                and old_desc["table"] != new_desc["table"]
                and set(old_ids.values()).isdisjoint(new_ids.values())
                and set(old_native.values()).isdisjoint(new_native.values()), "lifetime live generation isolation")
        if not vk and select(events, "pool_request"):
            # Distinguish real page isolation from a silent fallback to dedicated buffers.
            old_row, new_row = [one([e for e in select(events, "pool_buffer", obj=ids["input"],
                                                       res=native["input"], usage=34, pooled=1)
                                     if e["size"] == 16 and low < pos(e) < high], "pooled lifetime input")
                                for ids, native, low, high in
                                ((old_ids, old_native, pos(reuse) if not index else pos(gates[index * 3 - 1]), pos(arm)),
                                 (new_ids, new_native, pos(arm), pos(opened)))]
            held = select(events, "pool_buffer", page=old_row["page"], pooled=1)
            require(old_row["page"] != new_row["page"] and
                    sorted((r["offset"], r["size"]) for r in held) == [(0, 16), (16, 32768), (32784, 32752)]
                    and all(pos(e) > pos(opened) for e in select(events, "pool_free", page=old_row["page"])),
                    "lifetime old page not occupied through independent work")
        retires = [r for r in select(events, "retire") if pos(old_slot) < pos(r) < pos(removed)
                   and r["slot"] == old_slot["slot"]]
        require(retires and all(pos(opened) < pos(r) for r in retires), "lifetime premature slot retirement")
        retirement = one(select(retires, "retire", direct=direct, compute=compute), "lifetime old retirement")
        second_retirement = one([r for r in select(events, "retire", slot=new_slot["slot"], direct=newer, compute=0)
                                 if pos(new_slot) < pos(r) < pos(removed)], "lifetime new retirement")
        if vk:
            tracked = {b["res"] for b in select(events, "bind", g=old)}
            require(not any(pos(old_slot) < pos(f) < pos(opened) and f["res"] in tracked
                            for f in select(events, "free")), "lifetime premature Vulkan resource free")
        if vk:
            require(retirement["device"] == graphs["old"]["device"] and retirement["gen"] == timeline.generation,
                    "lifetime Vulkan retirement generation")
        else:
            require(pos(completed) < pos(retirement) and retirement["buffers"] >= 2 and retirement["images"] >= 1
                    and retirement["directFence"] == timeline.timelines[1][0]
                    and retirement["computeFence"] == timeline.timelines[2][0],
                    "lifetime D3D12 retirement points")

        def intervals(graph):
            rows = []
            for b in select(events, "bind", g=graph):
                if b.get("heap", 0):
                    start = b["start"] if "start" in b else b["begin"]
                    require(0 <= start < b["end"], "lifetime allocation range")
                    rows.append((b["heap"], start, b["end"]))
            require(rows, "lifetime missing allocation ranges")
            return sorted(set(rows))

        ranges = intervals(old), intervals(new)
        for (heap_a, start_a, end_a), (heap_b, start_b, end_b) in product(*ranges):
            require(heap_a != heap_b or end_a <= start_b or end_b <= start_a,
                    "lifetime in-flight physical range overlap")
        result[entry] = dict(graphs={p: g["g"] for p, g in graphs.items()}, old_points=[direct, compute],
                             new_points=[newer, 0], slots=[old_slot, new_slot], gate=[arm, opened, removed],
                             descriptors=[old_desc, new_desc], identities=[old_ids, new_ids],
                             bindings=[old_native, new_native], ranges=ranges, retirement=retirement, new_retirement=second_retirement,
                             completion_evidence="fixture assertions" if vk else "native polls and fixture assertions")
    return dict(entries=result, controlled_reuse=reuse)
