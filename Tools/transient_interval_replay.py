"""Replay native virtual-block reservations, then join the committed memory and bindings."""

from collections import Counter, defaultdict
from dataclasses import dataclass, field

from gpu_sync import require, select


def gaps(base, capacity, occupied, alignment):
    """Return pre-request space in a single block. All addresses are in bytes."""
    cursor = base
    intervals = []
    for offset, size in sorted(occupied):
        begin, end = base + offset, base + offset + size
        require(size > 0 and cursor <= begin < end <= base + capacity, "overlapping or out-of-bounds live reservation")
        if cursor < begin:
            intervals.append((cursor, begin))
        cursor = end
    if cursor < base + capacity:
        intervals.append((cursor, base + capacity))
    usable = [max(0, end - (start + (-start % alignment))) for start, end in intervals]
    free = sum(b - a for a, b in intervals)
    tail = base + capacity - cursor
    return dict(free=free, largest=max((b-a for a, b in intervals), default=0),
                largestAligned=max(usable, default=0), alignmentLoss=free-sum(usable),
                holes=free-tail, tail=tail)


@dataclass
class Block:
    opening: dict
    backing: dict | None
    live: dict = field(default_factory=dict)
    placed: dict = field(default_factory=dict)
    bound: dict = field(default_factory=dict)
    peak: int = 0

    def accept(self, event, request):
        slot, offset, size, alignment = (event[k] for k in ("slot", "offset", "size", "align"))
        base = self.backing["base"] if self.backing else 0
        require((size, alignment) == (request["size"], request["align"]) and slot not in self.placed,
                "allocation does not match request or slot reused")
        require(offset >= 0 and (base + offset) % alignment == 0 and
                offset + size <= self.opening["capacity"], "reservation bounds or alignment")
        require(all(offset >= start + length or start >= offset + size for start, length in self.live.values()),
                "new interval overwrote a live reservation")
        self.live[slot] = (offset, size)
        self.placed[slot] = event
        self.peak = max(self.peak, offset + size)


def classify(spaces, size):
    if not spaces:
        return "first-block"
    if any(s["largestAligned"] >= size for s in spaces):
        return "compatible-fit"
    if any(s["largest"] >= size for s in spaces):
        return "alignment"
    if any(s["free"] >= size for s in spaces):
        return "within-block-fragmentation"
    if sum(s["free"] for s in spaces) >= size:
        return "free-across-blocks"
    return "insufficient-free"


def verify_physical_lifetimes(blocks, requests):
    """Check native byte intervals against closed graph-local batch lifetimes.

    Virtual frees describe host-side planning. They do not establish that a GPU
    user finished. Two different graphs have independent batch coordinates.
    """
    extents = defaultdict(list)
    occupants = defaultdict(list)
    for (epoch, index), block in blocks.items():
        mem = block.backing
        if mem:
            key = (mem["g"], epoch, mem["heap"])
            extents[key].append((mem["base"], mem["base"] + mem["bytes"], index))
    for key, spans in extents.items():
        ordered = sorted(spans)
        for earlier, later in zip(ordered, ordered[1:]):
            require(earlier[1] <= later[0], f"{key}: overlapping native block extents {earlier} and {later}")
    for r in requests:
        if "slot" not in r:
            continue
        block = blocks[r["epoch"], r["block"]]
        b = block.bound.get(r["slot"])
        if b:
            key = (r["graph"], r["epoch"], b["heap"])
            start, end = b["start"], b["start"] + b["size"]
            for a, z, previous in occupants[key]:
                require(end <= a or z <= start or r["first"] > previous["last"] or previous["first"] > r["last"],
                        f"{key}: native byte ranges overlap during closed batch lifetimes of requests "
                        f"{previous['event']} [{previous['first']},{previous['last']}] and "
                        f"{r['event']} [{r['first']},{r['last']}] at [{max(a,start)},{min(z,end)})")
            occupants[key].append((start, end, r))


def intervals(events, *, verify_empty=None):
    """Reconstruct decisions made by the normal virtual allocator. Use segmented GS events.

    Its virtual limit is often much larger than the native memory eventually committed.
    For failed epochs lacking a backing the planner origin is zero, marked explicitly.
    """
    backing = {}
    for r in select(events, "iv_backing"):
        key = (r["epoch"], r["block"])
        require(key not in backing and r["heap"] and r["bytes"] > 0 and r["base"] >= 0,
                f"duplicate or invalid native backing at event {r['serial']}")
        backing[key] = r
    blocks, pending, requests, bind_ids = {}, {}, [], set()
    end_by_graph = {r["g"]: r for r in select(events, "end")}
    for e in events:
        tag = e["tag"]
        if not tag.startswith("iv_"):
            continue
        epoch, graph, serial = (e[k] for k in ("epoch", "g", "serial"))
        key = (epoch, e.get("block"))
        label = f"graph {graph} epoch {epoch} event {serial} ({tag})"
        try:
            if tag == "iv_open":
                require(e["capacity"] > 0 and key not in blocks, "invalid block opening")
                blocks[key] = Block(e, backing.get(key))
            elif tag == "iv_request":
                require(epoch not in pending and e["size"] > 0 and e["align"] > 0 and
                        e["first"] <= e["last"], "invalid or unpaired request")
                options = []
                for (ep, index), blk in blocks.items():
                    if ep != epoch or blk.opening["group"] != e["group"]:
                        continue
                    base = blk.backing["base"] if blk.backing else 0
                    # The virtual planner searches relative to zero, before the driver
                    # supplies the physical base. Show both address spaces independently.
                    space = gaps(0, blk.opening["capacity"], blk.live.values(), e["align"])
                    physical = (gaps(base, blk.backing["bytes"], blk.live.values(), e["align"])
                                if blk.backing else None)
                    options.append(dict(block=index, capacity=blk.opening["capacity"], **space, eventualBacking=physical))
                requests.append(dict(event=serial, graph=graph, epoch=epoch, group=e["group"], size=e["size"],
                                     align=e["align"], first=e["first"], last=e["last"], before=options,
                                     outcome="unplaced", availability=classify(options, e["size"]),
                                     incompatibleBlocks=sum(ep == epoch and b.opening["group"] != e["group"]
                                                            for (ep, _), b in blocks.items()),
                                     exceedsEveryExistingBlock=bool(options) and
                                     e["size"] > max(s["capacity"] for s in options)))
                pending[epoch] = requests[-1]
            elif tag == "iv_reserve":
                blk = blocks[key]
                r = pending.pop(epoch)
                require((r["group"], r["graph"]) == (blk.opening["group"], graph), "allocation group or graph mismatch")
                prior = next((s for s in r["before"] if s["block"] == e["block"]), None)
                require(not prior or prior["largestAligned"] >= r["size"], "selected block could not fit request")
                blk.accept(e, r)
                r.update(outcome="existing-block" if prior else "new-block", block=e["block"],
                         slot=e["slot"], offset=e["offset"])
            elif tag == "iv_free":
                require(blocks[key].opening["g"] == graph, "free belongs to a different graph")
                blocks[key].live.pop(e["slot"])
            elif tag == "iv_backing":
                blk = blocks[key]
                require(e["bytes"] >= blk.peak and e["g"] == blk.opening["g"], "physical backing smaller than reservations")
            elif tag == "iv_bind":
                blk = blocks[key]
                p = blk.placed[e["slot"]]
                mem = blk.backing
                require(mem and graph == mem["g"] == blk.opening["g"] and mem["serial"] < serial and e["slot"] not in blk.bound and
                        e["heap"] == mem["heap"] and e["size"] == p["size"] and
                        e["start"] == mem["base"] + p["offset"] and e["start"] % p["align"] == 0 and
                        e["start"] + e["size"] <= mem["base"] + mem["bytes"], "native binding disagrees with plan/backing")
                require(e["res"] and (epoch, e["res"]) not in bind_ids, "duplicate native object")
                blk.bound[e["slot"]] = e
                bind_ids.add((epoch, e["res"]))
            else:
                raise ValueError("unknown interval record")
        except (KeyError, ValueError) as exc:
            raise ValueError(f"{label}: {exc}") from exc
    if verify_empty is None:
        require(blocks and requests, "no virtual block/request observations")
    no_requests = {}
    if verify_empty is not None:
        observed = {r["graph"] for r in requests}
        for g, end in end_by_graph.items():
            scope = select(events, "interval_scope", g=g, version=1)
            require(len(scope) == 1, f"graph {g}: interval observation scope missing")
            if g not in observed and end["status"] == 3:
                no_requests[g] = verify_empty(g)
    summaries = []
    for (epoch, index), blk in blocks.items():
        g = blk.opening["g"]
        require(g in end_by_graph, f"graph {g} incomplete")
        if end_by_graph[g]["status"] == 3:
            require(epoch not in pending and len(blk.placed) == len(blk.bound) and
                    (not blk.placed or blk.backing), f"graph {g} block {index} missing successful binding")
        mem = blk.backing
        summaries.append(dict(graph=g, epoch=epoch, block=index, group=blk.opening["group"],
                              virtualBytes=blk.opening["capacity"], peakOffset=blk.peak,
                              heap=mem["heap"] if mem else None, base=mem["base"] if mem else None,
                              committedBytes=mem["bytes"] if mem else None, nativeBindings=len(blk.bound),
                              placementRequests=len(blk.placed)))
    verify_physical_lifetimes(blocks, requests)
    return dict(requests=requests, blocks=summaries, withoutVirtualRequests=no_requests,
                graphOutcomes={g: dict(status=r["status"], error=r.get("error")) for g, r in end_by_graph.items()},
                decisions=dict(Counter(r["availability"] for r in requests)))
