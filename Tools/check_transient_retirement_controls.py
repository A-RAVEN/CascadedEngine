"""Replay archived cache-retirement captures and challenge owner releases using in-memory mutations."""
import argparse
import json
from pathlib import Path

import check_graph_cache_retirement as cache
import gpu_sync as gs


def swap_events(trace, left, right):
    """Move payloads while preserving capture context, positions, serials and provenance of all other rows."""
    def payload(at, row):
        return dict(row, g=at["g"], serial=at["serial"])
    return [payload(r, right) if r is left else payload(r, left) if r is right else r for r in trace]


def challenges(trace, api, owners, audit):
    by_event = {r["serial"]: r for r in trace}
    gated = gs.one([r for r in owners.values() if r["points"]["compute"] and not r["terminal"]], "gated owner")
    early = min(owners.values(), key=lambda r: r["ownerEvent"])
    terminal = gs.one([r for r in owners.values() if r["terminal"]], "terminal owner")
    blocked, eligible, last = [by_event[r["ownerEvent"]] for r in (gated, early, terminal)]
    results = []

    def reject(name, changed, expected, *original):
        try:
            audit(changed)
        except ValueError as error:
            gs.require(expected in str(error), f"{name} failed for an unrelated reason: {error}")
            results.append(dict(control=name, events=[r["serial"] for r in original], reason=str(error)))
        else:
            raise ValueError(f"accepted retirement mutation: {name}")

    def rewrite(row, **values):
        return [dict(e, **values) if e is row else e for e in trace]

    reject("swap gated and eligible owner payloads", swap_events(trace, blocked, eligible),
           "closed queue gate", blocked, eligible)
    for cycle in owners.values():
        row = by_event[cycle["ownerEvent"]]
        reject(f"remove owner release from graph {cycle['graph']} cycle {cycle['cycle']}",
               [e for e in trace if e is not row], "unique owner release", row)
    other_slot = next(c["slot"] for c in owners.values() if c["slot"] != terminal["slot"])
    reject("substitute another executor slot at teardown", rewrite(last, slot=other_slot),
           "unique owner release", last)
    if api == "d3d12":
        reject("change owner resource kind with constant total",
               rewrite(blocked, images=blocked["images"]+1, buffers=blocked["buffers"]-1),
               "retained resource counts", blocked)
        completed = by_event[gated["proof"]["computePoll"]]
        reject("collect after gate-open but before Compute completed", swap_events(trace, blocked, completed),
               "missing completed compute poll", blocked, completed)
        reject("substitute a pending status for Compute completion", rewrite(completed, status=1),
               "missing completed compute poll", completed)
        reject("substitute another fence in owner release", rewrite(blocked, computeFence=blocked["directFence"]),
               "owner release fence", blocked)
        drain = by_event[terminal["proof"]["drainEvent"]]
        reject("collect terminal owner before WaitDrain returns", swap_events(trace, last, drain),
               "terminal owner released before completed device drain", last, drain)
        reject("different nonzero direct/compute drain values", rewrite(drain, direct=drain["direct"]+1),
               "terminal owner released before completed device drain", drain)
        if "readbackEvent" in terminal["proof"]:
            readback = by_event[terminal["proof"]["readbackEvent"]]
            reject("delay terminal collection past dependent readback", swap_events(trace, last, readback),
                   "terminal owner survived WaitIdle into readback", last, readback)
    else:
        storage = by_event[gated["storageEvent"]]
        reject("release executor before its completed storage", swap_events(trace, blocked, storage),
               "completed executor/storage pair", blocked, storage)
        reject("change the generation of the terminal executor", rewrite(last, gen=last["gen"]+1),
               "completed executor/storage pair", last)
        reject("change the terminal executor's device", rewrite(last, device=0),
               "completed executor/storage pair", last)
        if "afterReadbackEvent" in terminal["proof"]:
            after_readback = by_event[terminal["proof"]["afterReadbackEvent"]]
            reject("delay terminal executor release until after readback teardown",
                   swap_events(trace, last, after_readback),
                   "terminal owner survived readback into teardown", last, after_readback)
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--e-root", type=Path, required=True, help="original cache-retirement probe results")
    parser.add_argument("--f-root", type=Path, required=True, help="archived F details containing cache/")
    parser.add_argument("--report", type=Path, help="new JSON report (will not replace an existing file)")
    args = parser.parse_args()
    result = dict(captures={}, controls={})
    e_modes = ("natural", "pressure", "gate")
    entries = list(cache.cases(gs.APIS, e_modes))
    e_capture = gs.read(args.e_root / "capture.json")
    gs.require(sorted(e_capture["runs"]) == sorted(r[0] for r in entries) and not e_capture["failures"],
               "missing or failed original E capture")
    jobs = [j for j in gs.read(args.f_root / "plan.json") if j["test"] == cache.TEST]
    gs.require(sorted((j["api"], j["options"]["CA_CACHE_MODE"]) for j in jobs)
               == sorted((api, mode) for api in gs.APIS for mode in e_modes), "F cache capture inventory")
    roots = {"E": (args.e_root, entries), "F": (args.f_root, [
        (j["path"], j["api"], j["options"]["CA_CACHE_MODE"], bool(int(j["options"]["CA_CACHE_VARIANT"])),
         bool(int(j["options"]["CASCADED_GPU_MEMORY_STATS"]))) for j in jobs])}
    for suite, (root, rows) in roots.items():
        build = cache.check_build(root, True)
        for path, api, mode, flip, detail in rows:
            folder = root/path
            key = suite+"/"+path
            checked = cache.verify_case(folder, build, api, mode, flip, detail, True)
            log, _, trace = cache.inputs(folder, build, api, mode, flip, detail, True)
            owners = cache.verify_collected_owners(trace, api)
            result["captures"][key] = dict(
                segments={f.name: gs.sha(f) for f in sorted(folder.glob("sync.*"))},
                nonce=gs.read(folder/"config.json")["env"]["CASCADED_GS_SEGMENTS"],
                cycles=list(owners.values()))
            if mode == "gate":
                _, steps, _ = cache.check_output(log, mode, flip, detail)
                def audit(changed):
                    cache.linked_graphs(changed, api, steps, checked["slots"], mode)
                result["controls"][key] = challenges(trace, api, owners, audit)
            print("checked", key, len(owners), "owner cycles", flush=True)
    if args.report:
        with args.report.open("x", encoding="utf8") as target:
            json.dump(result, target, indent=2)
            target.write("\n")
    print("verified", len(result["captures"]), "captures and",
          sum(len(v) for v in result["controls"].values()), "retirement controls", flush=True)


if __name__ == "__main__":
    main()
