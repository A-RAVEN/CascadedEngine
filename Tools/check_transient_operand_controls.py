"""Exercise GM-10F observer failure modes in memory against immutable captures."""
import argparse
from pathlib import Path

from gpu_sync import one, require, select
from transient_intervals import plan, read_trace
from transient_interval_replay import intervals
from transient_mirror_evidence import mirror


def rejected(check, reason):
    try:
        check()
    except ValueError as exc:
        require(reason in str(exc), f"wrong rejection {exc!s}, expected {reason}")
        return str(exc)
    raise ValueError(f"accepted a mutation: {reason}")


def load(root, api, name):
    path = f"mirror/{api}-{name}"
    job = one([j for j in plan() if j["path"] == path], "mirror job")
    folder = root / path
    events = read_trace(folder, int(job["options"]["CASCADED_GS_SEGMENTS"]))
    log = (folder/"test_output/TestTransientScaling.log").read_text(encoding="utf8")

    def replay(in_memory):
        return mirror(log, in_memory, api, job["options"], one(select(in_memory, "adapter"), "adapter"),
                      folder, historical_fields=True)
    return events, replay


def changed(events, event, replacements):
    return [r | replacements if r is event else r for r in events]


def lifetime(root, api):
    events, _ = load(root, api, "lifetime-schedule")
    good = intervals(events)
    requests = good["requests"]
    binding = {(r["epoch"], r["block"], r["slot"]): r for r in select(events, "iv_bind")}
    def address(r):
        b = binding[r["epoch"], r["block"], r["slot"]]
        return b["heap"], b["start"]
    first, next_use = next((a, b) for a in requests if a["graph"] == 1 for b in requests
                           if b["graph"] == a["graph"] and a["last"] + 1 == b["first"] and address(a) == address(b))
    target = one(select(events, "iv_request", serial=first["event"]), "prior reservation")
    bad = changed(events, target, dict(last=next_use["first"]))
    print(api, "closed lifetimes", rejected(lambda: intervals(bad), "closed batch lifetimes"))


def backing_bounds(root):
    events, _ = load(root, "vulkan", "sampled-odd")
    blocks = select(events, "iv_backing", g=1)
    a, b = blocks[:2]
    # Move every matching native bind with its block. Individually each remains
    # aligned and in bounds, so only a cross-block physical check can reject it.
    def moved(base):
        result = []
        for e in events:
            if e is b:
                e = e | dict(base=base, heap=a["heap"])
            elif e["tag"] == "iv_bind" and (e["g"], e["epoch"], e["block"]) == (b["g"], b["epoch"], b["block"]):
                e = e | dict(start=base + e["start"] - b["base"], heap=a["heap"])
            result.append(e)
        return result
    intervals(moved(a["base"] + ((a["bytes"]+65535)//65536)*65536))
    print("Vulkan cross-block overlap", rejected(lambda: intervals(moved(a["base"])), "overlapping native block extents"))
    r = one(select(events, "iv_bind", g=1, block=b["block"], start=b["base"]), "first native binding")
    bad = changed(events, r, dict(start=b["base"] + b["bytes"]))
    print("Vulkan binding outside backing", rejected(lambda: intervals(bad), "native binding disagrees"))


def attachment(root, api):
    events, replay = load(root, api, "image-odd")
    replay(events)
    if api == "d3d12":
        rows = select(events, "bind", g=1, kind=2, usage=4, write=1)
        fields = ("obj", "res", "begin", "end", "heap", "cycle")
        reason = "wrong logical image"
    else:
        rows = select(events, "attachment", g=1, clear=1)
        fields = ("res", "view")
        reason = "duplicate/unexpected raster pass"
    first, other = rows[:2]
    bad = changed(events, first, {k: other[k] for k in fields})
    print(api, "foreign target", rejected(lambda: replay(bad), reason))


def buffer(root, api):
    events, replay = load(root, api, "mixed")
    replay(events)
    if api == "d3d12":
        rows = select(events, "bind", g=1, kind=1, usage=1, write=0, stages=32)
        fields = ("res", "obj", "offset", "size", "heap", "begin", "end")
        reason = "wrong native buffer"
    else:
        rows = select(events, "storage", g=1, binding=1)
        fields = ("res",)
        reason = "Vulkan storage descriptor object/type/range"
    first, other = rows[:2]
    bad = changed(events, first, {k: other[k] for k in fields})
    print(api, "foreign shader source", rejected(lambda: replay(bad), reason))
    bad = changed(events, first, {"size": first["size"] - 4})
    print(api, "truncated shader descriptor", rejected(lambda: replay(bad), reason))


def native_controls(extra, api):
    events, replay = load(extra, api, "sampled-odd")
    baseline = replay(events)
    require(all(not r["missingNative"] for r in baseline["nativeOperands"]), "supplement incomplete")
    first = select(events, "rt_begin", g=1)[0]
    mode = 0 if api == "d3d12" else 2  # discard / DONT_CARE
    bad = changed(events, first, dict(load=mode))
    print(api, "discard substituted for clear", rejected(lambda: replay(bad), "clear/load/store"))
    if api == "vulkan":
        other = next(r for r in select(events, "rt_begin", g=1) if r["load"] != first["load"])
        bad = changed(events, first, {"rp": other["rp"]})
        print(api, "cache returned a different live render pass", rejected(lambda: replay(bad), "actual render pass"))
        source = one(select(events, "rp_attachment", rp=first["rp"], slot=0), "created render pass")
        bad = changed(events, source, dict(load=mode))
        print(api, "different native creation parameters with unchanged cache key", rejected(lambda: replay(bad), "actual render pass"))
        updates = select(events, "descriptor_update", g=1, type=2)
        write = updates[0]
        other_view = next(w["view"] for w in updates if w["view"] != write["view"])
        bad = changed(events, write, dict(view=other_view))
        print(api, "actual descriptor update with correct prepared image",
              rejected(lambda: replay(bad), "update differs from prepared sampled_view"))
    tag, key = ("table_image_copy", "source") if api == "d3d12" else ("sampled_view", "view")
    first, other = select(events, tag, g=1)[:2]
    bad = changed(events, first, {key: other[key]})
    # Descriptor materialization order can precede creation of the alternate view.
    try:
        replay(bad)
    except ValueError as exc:
        require(any(s in str(exc) for s in ("native image view", "sampled image descriptor", "prior srv_2d")),
                f"wrong sampled-view rejection: {exc}")
        print(api, "foreign sampled view", exc)
    else:
        raise ValueError("foreign sampled view accepted")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--supplement", type=Path)
    args = parser.parse_args()
    backing_bounds(args.results)
    for api in ("d3d12", "vulkan"):
        lifetime(args.results, api)
        attachment(args.results, api)
        buffer(args.results, api)
        if args.supplement:
            native_controls(args.supplement, api)


if __name__ == "__main__":
    main()
