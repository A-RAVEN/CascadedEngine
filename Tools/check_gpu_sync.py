"""Run GS-01 or verify a previous run without touching a GPU."""
import argparse
import re
from pathlib import Path

import check_d3d12_graph_aliases as aliases
import gpu_sync as gs
from gpu_sync import Timeline, one, reject, require, select

QUEUES = "TestDeferredGraphQueues"
RETIRE = "TestOrdinaryGraphRetirement"


def queues(data):
    phases = ("compute write", "graphics read original vertices", "compute overwrite",
              "graphics read overwritten vertices")
    signature = []
    for name in phases:
        fields = one(re.findall(r"\[graph-fence\] " + name + r" (.*)", data), name)
        r = dict(pair.split("=") for pair in fields.split())
        require(r["error"] == "0" and int(r["count"]) > 0, name)
        signature.append([int(r[k]) for k in ("status", "submitted", "count", "deferred", "batchWaits")])
    marker = "[graph-fence] query=" if signature[0][3] else "[graph-fence] synchronous fallback graphs=4"
    require(marker in data and "[graph-use]" in data, "queue phases incomplete")
    return signature


def handoffs(events, api):
    t = Timeline(events, api)
    dx = api == "d3d12"
    last = None
    res = obj = None
    for g in range(1, 5):
        writing = g % 2
        op = one(select(events, "dispatch" if writing else "draw", g=g), "shader use")
        cmd = t.command(op)
        bindings = select(events, "bind", g=g, kind=1, **({"internal": 0} if dx else {"external": 1}))
        binding = one(bindings, "shared buffer")
        if g == 1:
            res, obj = binding["res"], binding["obj"]
        require((binding["res"], binding["obj"]) == (res, obj), "buffer identity")
        if dx:
            access, stage = (16, 128) if writing else (1, 8)
            require(binding["write"] == writing and binding["cmd"] == op["cmd"]
                    and binding["size"] >= 36 and t.before(binding, op), "D3D12 binding")
        else:
            access, stage = (64, 2048) if writing else (4, 4)
            usage = one(select(events, "use", g=g, res=res), "VkBuffer usage")
            require(usage["write"] == writing and usage["access"] & access and
                    select(events, "record", g=g, cmd=op["cmd"], batch=usage["batch"]), "Vulkan binding")
        t.published(op, obj)
        bars = select(events, "barrier", g=g, res=res)
        acquire = one([e for e in bars if e["after"] & access and e["dst"] & stage],
                      "missing required barrier")
        require(acquire["offset"] == 0 and acquire["size"] >= 36 and t.before(acquire, op),
                "acquire range or order")
        if last:
            prev, prev_access, prev_stage = last
            previous = t.command(prev)
            if previous["q"] == cmd["q"]:
                require(t.before(prev, acquire) and acquire["before"] & prev_access and
                        acquire["src"] & (prev_stage if dx else prev_stage | 65536), "same queue visibility")
            elif dx or previous["family"] != cmd["family"]:
                release = one([e for e in bars if e["before"] & prev_access and
                               e["src"] & (prev_stage if dx else prev_stage | 65536)], "missing release")
                require(release["offset"] == 0 and release["size"] >= 36 and t.before(prev, release),
                        "release range or order")
                if not dx:
                    for b in (release, acquire):
                        require((b["sfamily"], b["dfamily"]) == (previous["family"], cmd["family"]),
                                "ownership transfer")
                    require(any(w["stage"] & (65536 | stage) and
                                t.key(release) in t.covers.get(id(w), ()) for w in
                                select(events, "wait", submit=cmd["submit"], ok=1)), "wait scope")
                require(t.before(release, acquire), "missing handoff wait")
            else:
                require(t.before(prev, acquire) and any(w["stage"] & (65536 | stage) and
                        t.key(prev) in t.covers.get(id(w), ()) for w in
                        select(events, "wait", submit=cmd["submit"], ok=1)), "wait scope")
        last = op, access, stage
    return t


def validate_split(events):
    t = Timeline(events, "d3d12")
    def split(mask):
        return mask & 0xffffffff == 1 << 31
    bars = select(events, "barrier", kind=1)
    start = one([b for b in bars if split(b["dst"])], "split release")
    end = one([b for b in bars if split(b["src"])], "split acquire")
    require(start["g"] == end["g"] == 1 and t.before(start, end) and
            t.command(start)["submit"] == t.command(end)["submit"] and
            all(start[k] == end[k] for k in ("before", "after", "res", "offset", "size")),
            "split mismatch")
    require(select(bars, "barrier", g=2, before=1024, after=1, src=512, dst=8), "adjacent transition")
    return end


def check_queue(e, api):
    t = handoffs(e, api)
    controls = ["trace truncated"]
    if len(t.queues) > 1:
        wait = one([w for w in select(e, "wait", g=2) if not w.get("timeline", 0)], "needed wait")
        def replace(event, **changes):
            return [dict(x, **changes) if x is event else x for x in e]
        reject(lambda: handoffs(replace(wait, gen=wait["gen"]+1), api), "mismatched signal generation")
        signal = one(select(e, "signal", g=1, q=2), "first writer signal")
        reject(lambda: handoffs(replace(signal, gen=signal["gen"]+1), api), "mismatched signal generation")
        if api == "d3d12":
            for tag in ("wait", "signal"):
                for item in select(e, tag, ok=1):
                    other = next(q for q in t.queues.values() if q != item["queue"])
                    reject(lambda: Timeline(replace(item, queue=other), api), "native queue identity")
        else:
            first = select(e, "list", ok=1)[0]
            submit = one(select(e, "submit", submit=first["submit"]), "owning submission")
            other = next(cmd for cmd in t.commands.values() if cmd["queue"] != first["queue"])
            for item in (first, submit):
                reject(lambda: Timeline(replace(item, queue=other["queue"]), api), "Vulkan list routing")
                if first["family"] != other["family"]:
                    reject(lambda: Timeline(replace(item, family=other["family"]), api), "Vulkan list routing")
        if api == "vulkan" and len({x["family"] for x in select(e, "list")}) > 1:
            release = one([b for b in select(e, "barrier", kind=1, g=2)
                           if b["before"] & 64 and b["sfamily"] != b["dfamily"]], "old family release")
            reject(lambda: handoffs(replace(release, src=0), api), "missing release")
            reject(lambda: handoffs(replace(wait, stage=8192), api), "wait scope")
            controls += ["release source scope", "consumer wait scope"]
        reject(lambda: handoffs([x for x in e if x is not wait], api),
               "missing handoff wait" if api == "d3d12" else "wait scope")
        if api == "d3d12":
            # The later local signal on the producer also covers its earlier write.
            handoffs([x for x in e if not (x["tag"] == "wait" and x["g"] == 2 and x["timeline"])], api)
        controls += ["wrong generation", "missing mandatory wait"]
    first = one(select(e, "bind", g=1, kind=1, **({"external": 1} if api == "vulkan" else {"internal": 0})),
                "buffer")
    reject(lambda: handoffs([x for x in e if not (x["g"] == 1 and x["tag"] == "barrier" and
                                                  x["res"] == first["res"])], api), "missing required barrier")
    handoffs(e, api)
    return dict(queues=len(t.queues), lists=len(t.commands), controls=controls + ["missing barrier"],
                coverage="cross-queue" if len(t.queues) > 1 else "single physical queue only")


def retirement(data, events, api):
    require("all 12 snapshots and retired texture references verified" in data, "missing retirement evidence")
    if not events:
        return "ordinary"
    count = 5 if api == "d3d12" else 3
    if "gate unavailable" in data:
        require(api == "vulkan" and not select(events, "gate"), "gate unexpectedly unavailable")
        return "compatibility only"
    for mode, reason in (("early", 3), ("watchdog", 2), ("pressure", 1)):
        prefix = f"[ordinary-gate] mode={mode} "
        require(prefix + f"releaseReason={reason} released=1 callbackDetached=1 drained=1 gateDestroyed=1" in data,
                f"{mode} cleanup")
        require(prefix + (f"completed={count} upload=113 purple=1" if mode == "pressure" else
                          "pending=1 complete=1 purple=1") in data, f"{mode} result")
    require([e["action"] for e in select(events, "gate", ok=1)] == [0, 1, 2] * 3, "gate lifecycle")
    boundaries = [i for i, e in enumerate(events) if e["tag"] == "gate"]
    for group, expected in enumerate((1, 1, count - 1)):
        arm, opened, destroyed = boundaries[group * 3:group * 3 + 3]
        require(events[arm]["fence"] == events[opened]["fence"] == events[destroyed]["fence"],
                "gate changed identity")
        # A queue can retire as soon as Signal executes, before the worker
        # appends its result. The pool-full call starts after all pending polls.
        cutoff = opened
        if group == 2:
            starts = [i for i in range(arm+1, destroyed) if events[i]["tag"] == "begin"]
            require(len(starts) == count and starts[-1] < opened, "pressure call boundary")
            cutoff = starts[-1]
            require(select(events[cutoff:destroyed], "slotwait", phase=1, status=0) if api == "d3d12"
                    else select(events[cutoff:destroyed], "contextwait", drain=0, status=0), "slot wait not completed")
        pending = events[arm+1:cutoff]
        slots = select(pending, "slot")
        require(len(slots) == expected and len({s["slot"] for s in slots}) == expected, "pending slots")
        for slot in slots:
            value = one(select(pending, "publish", g=slot["g"], q=1), "pending point")["value"]
            require(not select(pending, "retire", slot=slot["slot"], direct=value), "early collection")
            require(select(events[cutoff:destroyed], "retire", slot=slot["slot"], direct=value),
                    "missing collection after opening gate")
    return dict(pending=count-1, snapshots=12, cleanup=["early", "watchdog", "pressure"])


def suite(root, normal=False, offline=False, pre_constants=False):
    require(not pre_constants or offline, "--pre-constants requires --offline")
    if not offline:
        gs.manifest(root)
        if not normal:
            gs.runner_controls(root)
    result = {}
    build = gs.read(root / "build.json")
    expected = "OFF" if normal else "ON"
    require("CA_SHADER_LIFETIME_PROBES:BOOL=" + expected in build["config"], "wrong build mode")

    def case(key, name, trace, **extra):
        folder = root / key
        if not offline:
            return gs.run(folder, api, name, trace=trace, extra=extra)
        meta = gs.read(folder.with_suffix(".json"))
        require((meta["api"], meta["test"]) == (api, name) and
                meta["args"][1:7] == ["--backend", api, "--test", name, "--headless", "1"] and
                meta["env"]["CASCADED_GS_TRACE"] == str(int(trace)) and
                all(meta["env"].get(k) == v for k, v in extra.items()), "unexpected case metadata")
        return gs.inspect(folder, meta)
    for api in gs.APIS:
        data, _ = case(api+"-off", QUEUES, False)
        signature = queues(data)
        record = result[api] = dict(signature=signature)
        if not normal:
            data, rows = case(api+"-queues", QUEUES, True)
            require(queues(data) == signature, "instrumentation changed graph semantics")
            raw = (root / (api+"-queues") / "sync.trace").read_text()
            reject(lambda: gs.decode(raw[:raw.rindex("close ")]), "trace incomplete")
            if signature[0][3]:
                record.update(check_queue(rows, api))
            else:
                require(api == "vulkan" and all(not row[3] for row in signature) and
                        "[graph-use] synchronous fallback; pixels checked" in data, "unverified fallback")
                record["capability"] = "synchronous only"
        record["retirement"] = retirement(*case(api+"-retire", RETIRE, not normal,
                                                **({} if normal or not signature[0][3] else dict(CASCADED_GS_GATE="calibrate"))), api)
        if api == "d3d12" and not normal:
            data, rows = case("split", "TestBufferSplit", True)
            end = validate_split(rows)
            reject(lambda: validate_split([dict(e, res=0) if e is end else e for e in rows]), "split mismatch")
            require("rejected missing=1 resource=1 mask=1 intervening=1" in data, "native split checks")
            record["split"] = "gap, adjacent, mismatched endpoint"
            data, rows = case("forward", "TestGraphAlias", True, CASCADED_ALIAS_CASE="forward")
            record["alias"] = aliases.verify([s[s.index("[alias] "):] for s in data.splitlines() if "[alias] " in s],
                                             "forward", True, pre_constants=pre_constants)
            t = Timeline(rows, api)
            uploads = select(rows, "bind", internal=1, write=1)
            old = one([x for x in uploads if x["size"] == 262144], "alias producer")
            new = [b for b in uploads if b["batch"] == 2 and b["heap"] == old["heap"] and
                   max(b["begin"], old["begin"]) < min(b["end"], old["end"])]
            require(len(new) == 3 and all(t.before(old, b) for b in new), "alias handoff")
        print(api, record, flush=True)
    if not offline:
        gs.write(root / "summary.json", result)
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--normal", action="store_true")
    parser.add_argument("--offline", action="store_true")
    parser.add_argument("--pre-constants", action="store_true")
    args = parser.parse_args()
    suite(args.results, args.normal, args.offline, args.pre_constants)
