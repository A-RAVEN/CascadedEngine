"""Run isolated D3D12 constant paging regressions. Use --probes for the exclusive control."""
import argparse
import re
import secrets
from collections import defaultdict
from pathlib import Path

import gpu_sync as gs
from buffer_audit_check import segments
from check_graph_allocations import execute
from d3d12_constant_trace import verify_dispatch_constants
from gpu_sync import require, select, one

PAGE = 65536
CASES = dict(dense=[4]*64, mixed=[240, 256, 272]*11, overflow=[16384]*133, full=[PAGE]*2)


def fingerprint(start, count):
    h = 14695981039346656037
    for x in range(start, start+count):
        h = ((h ^ x)*1099511628211) & ((1 << 64)-1)
    return h


def stages(events, cycle, expected, inputs, exclusive):
    rows = select(events, "cstage")
    allocations = defaultdict(list)
    for e in rows:
        allocations[e["res"]].append(e)
    temporary = 0
    for native, uses in allocations.items():
        first = uses[0]
        require(native and first["temporary"] in (0, 1) and first["created"] in (0, 1) and
                first["bytes"] >= first["capacity"] > 0, "invalid staging allocation")
        temporary += first["temporary"] * first["bytes"]
        if first["temporary"]:
            require(first["created"], "temporary not freshly allocated")
        end = 0
        for i, e in enumerate(uses):
            require(all(first[k] == e[k] for k in ("temporary", "capacity", "bytes")) and
                    (i == 0 or not e["created"]) and end == e["offset"] and
                    0 < e["size"] <= e["capacity"]-end, "staging extent")
            end += e["size"]
    resident = [e for e in rows if not e["temporary"]]
    overflow = [e for e in rows if e["temporary"]]
    constants = {e["src"] for e in select(events, "cbcopy")}
    require(len(rows) == cycle["requests"] and sorted(e["size"] for e in rows) == sorted(expected+inputs) and
            sum(e["created"] for e in resident) == cycle["createdPages"] and
            len({e["res"] for e in resident}) == cycle["pagesUsed"] and
            len(overflow) == cycle["temporaryRequests"] and
            sum(e["size"] for e in overflow) == cycle["temporaryRequested"] and temporary == cycle["temporaryBytes"],
            "staging accounting")
    if exclusive:
        require(len(constants) == len(expected) and all(len(allocations[r]) == 1 for r in constants),
                "invalid exclusive control")
    elif sum(expected) > 32*PAGE:
        require(any(len(allocations[r]) > 1 and allocations[r][0]["temporary"] for r in constants),
                "no temporary constant sharing")
    return len(allocations)


def controls(events, g, sizes, cycle):
    checks = []

    def reject(name, change):
        edited = list(events)
        change(edited)
        try:
            t = gs.Timeline(edited, "d3d12")
            verify_dispatch_constants(t, g, sizes)
            stages([e for e in edited if e["g"] == g], cycle, sizes, [], False)
        except ValueError as problem:
            checks.append([name, str(problem)])
        else:
            raise ValueError("accepted " + name)

    def alter(event, **keys):
        return lambda rows: rows.__setitem__(events.index(event), dict(event, **keys))

    copies = select(events, "cbcopy", g=g)
    reject("zero target", alter(next(c for c in copies if c["dst"]), dst=0))
    reject("zero source", alter(next(c for c in copies if c["offset"]), offset=0))
    reads = select(events, "cbread", g=g)

    def swap(edited):
        for i in range(2):
            alter(reads[i], snap=reads[1-i]["snap"])(edited)

    reject("swapped bindings", swap)
    reject("missing copy", lambda rows: rows.remove(copies[0]))
    temp = select(events, "cstage", g=g, temporary=1, created=1)[0]
    reject("missing temporary allocation", alter(temp, created=0))
    return checks


def verify_inputs(rows, lengths):
    items = select(rows, "gbuffer")
    require(len(items) == len(lengths) == len({b["obj"] for b in items}) and
            len({b["res"] for b in items}) == len({b["owner"] for b in items}) == 1 and
            len(select(rows, "gcopy")) == len(items), "independent inputs on a native page")
    cursor = 0
    for b, length in zip(sorted(items, key=lambda e: e["base"]), lengths):
        require(b["reason"] == 0 and b["base"] == cursor and b["size"] == length and
                b["stride"] == 4 and b["count"] == length//4 and b["width"] == sum(lengths),
                "input allocation")
        one(select(rows, "gcopy", obj=b["obj"], res=b["res"], offset=cursor, size=length), "input copy")
        one(select(rows, "bind", obj=b["obj"], res=b["res"], offset=cursor, size=length, usage=1, write=0),
            "input read")
        cursor += length


def run(root, name, probes, offline, pre_pages, exclusive=False, fault=""):
    folder = root / (name + ("-exclusive" if exclusive else "-packed") + ("-"+fault if fault else ""))
    options = dict(CA_CONSTANT_CASE=name, CA_CONSTANT_EXCLUSIVE=str(int(exclusive)), CA_CONSTANT_FAULT=fault)
    if not pre_pages:
        options.update(CA_GRAPH_BUFFER_EXCLUSIVE="0", CA_GRAPH_BUFFER_FAULT="")
    if not offline:
        if probes:
            options.update(CASCADED_GS_SEGMENTS=str(1 + secrets.randbelow(1 << 60)))
        execute(folder, "TestGraphConstants", "d3d12", **options)
    config = gs.read(folder/"config.json")
    env = config["env"]
    if probes:
        run_id = int(env["CASCADED_GS_SEGMENTS"])
        require(0 < run_id <= 1 << 60, "trace run identity")
        options.setdefault("CASCADED_GS_SEGMENTS", str(run_id))
    require(config["args"][1:] == ["--backend", "d3d12", "--test", "TestGraphConstants",
                                  "--headless", "1", "--report", "report.json"] and
            config["sha256"] == gs.read(root/"build.json")["binaries"] and
            env == dict(options, CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1", CASCADED_GPU_MEMORY_STATS="1",
                        CASCADED_GPU_MEMORY_BACKEND="d3d12", CASCADED_GPU_MEMORY_RUN=folder.name), "capture identity")
    gs.regression.check_report(folder/"report.json", ["TestGraphConstants"])
    test_log = folder/"test_output/TestGraphConstants.log"
    data = test_log.read_text(encoding="utf8", errors="replace")
    for log in [folder/"stdout.log", folder/"stderr.log", folder/"validation.log", test_log]:
        content = log.read_text(encoding="utf8", errors="replace")
        require(not re.search(r"D3D12 (?:ERROR|CORRUPTION)|DEVICE_(?:HUNG|REMOVED|LOST)|"
                              r"AccessViolationException|Validation Error|VUID-", content, re.I), f"failure in {log}")
    if probes:
        header = (folder/"sync.0001.trace").read_text(encoding="ascii").splitlines()[0]
        pool, generation = map(int, re.search(r"pool=(\d+) gen=(\d+)", header).groups())
        events = segments(folder, run_id, pool, generation)
        timeline = gs.Timeline(events, "d3d12")
        graphs = [e["g"] for e in select(events, "begin")]
        require(select(events, "cfault") == select(events, "cfault", g=graphs[0]) and
                [e["stage"] for e in select(events, "cfault")] == ({"create": [1], "map": [2]}.get(fault, [])),
                "fault injection")
    else:
        require(not list(folder.glob("sync.*")), "probe in ordinary run")
    device = re.findall(r"\[const-test\] case=(\w+) vendor=(\d+) device=(\d+) luid=(\d+)", data)
    require(len(device) == 1 and device[0][0] == name, "adapter")
    sizes = CASES[name]
    inputs = [80]*len(sizes) if name == "dense" else []
    lengths = [(s+255)//256*256 for s in sizes]
    target_pages = len(sizes) if exclusive else (sum(lengths)+PAGE-1)//PAGE
    sections = data.split("[const-test] begin=")[1:]
    require(len(sections) >= 2+bool(fault) and (not probes or len(graphs) == len(sections)), "missing executions")
    seen = {}
    summary = dict(device=list(device[0][1:]), rounds=[], rejected=[])
    for k, section in enumerate(sections):
        failed = bool(fault) and k == 0
        r = max(0, k-bool(fault))
        require(section.startswith(f"{r} fault={int(failed)}\n") and
                section.count(f"[const-test] end={r} fault={int(failed)}") == 1, "iteration")
        result = [dict((key, int(val)) for key, val in re.findall(r"(\w+)=(\d+)", row))
                  for row in section.splitlines() if "[const-test]" in row]
        outcome = one([e for e in result if "status" in e], "status")
        c = one([e for e in result if "slot" in e], "slot")
        dispatches = [e for e in result if "dispatch" in e]
        out = [e for e in result if "output" in e]
        require(len(dispatches) == len(sizes) and len(out) == (0 if failed else len(sizes)), "output coverage")
        if probes:
            g = graphs[k]
            rows = [e for e in events if e["g"] == g]
        if failed:
            require(outcome == dict(status=5, error=10, submits=0, mask=0, signaled=0, completed=0, points=0, present=0)
                    and not select(rows, "list") and not select(rows, "cbcopy"), "failed recording submitted")
            summary["failedSlot"] = c["slot"]
            continue
        require(outcome["status"] == 3 and outcome["error"] == outcome["present"] == 0 and outcome["submits"] and
                outcome["mask"] == outcome["signaled"] == outcome["points"] == 1, "Direct submission")
        for i, size in enumerate(sizes):
            words = 20 if inputs else size//4
            base = r*20000000+i*100000+16+(r*1000+17+i if inputs else 0)
            require(dispatches[i] == dict(dispatch=i, bytes=size, input=80 if inputs else 0, words=words) and
                    out[i] == dict(output=i, words=words, hash=fingerprint(base, words)), "work or readback")
        input_pages = len(inputs) if pre_pages else (sum(inputs)+PAGE-1)//PAGE
        if probes and inputs and not pre_pages:
            verify_inputs(rows, inputs)
        require(c["aliasBindings"] == input_pages+target_pages and c["aliasRequested"] == sum(inputs)+sum(lengths)
                and c["aliasVirtualBytes"] >= c["aliasBytes"] == (input_pages+target_pages)*PAGE and c["aliasAllocations"] == 1,
                "native target accounting")
        source_pages = (sum(sizes+inputs)+PAGE-1)//PAGE if not exclusive else len(sizes)+int(bool(inputs))
        used = min(32, source_pages)
        require(c["payload"] == sum(sizes+inputs) and c["requests"] == len(sizes+inputs) and
                c["pagesUsed"] == c["pages"] == used == c["createdPages"]+c["reusedPages"] and
                c["capacity"] == PAGE*used and c["temporaryBytes"] == (source_pages-used)*PAGE and
                c["allocations"] == source_pages and c["allocated"] == source_pages*PAGE, "source pages")
        require(c["occupied"] == (PAGE*(used-int(bool(inputs)))+sum(inputs) if exclusive else
                min(32*PAGE, c["payload"])) and c["payload"] == c["temporaryRequested"] +
                (sum(inputs)+sum(sizes[:used-int(bool(inputs))]) if exclusive else c["occupied"]), "upload coverage")
        slot = c["slot"]
        if slot in seen:
            require(k == len(sections)-1 and slot == next(iter(seen)) and c["sequence"] > seen[slot] and
                    c["createdPages"] == 0, "slot reuse")
        elif not fault:
            require(c["createdPages"] == used, "cold page creation")
        seen[slot] = c["sequence"]
        if probes:
            pages = verify_dispatch_constants(timeline, g, sizes)
            require(len(pages) == target_pages, "actual target page count")
            footprint = sum(b["end"]-b["begin"] for b, _, _ in pages)
            require(footprint == target_pages*PAGE and
                    stages(rows, c, sizes, inputs, exclusive) == source_pages, "physical pages")
            c.update(targetBytes=footprint, maps=len(select(rows, "cbmap")), copies=len(select(rows, "cbcopy")),
                     transitions=2*len(pages), barriers=len(select(rows, "barrier")), waits=len(select(rows, "wait")))
            if not exclusive and not k and name == "overflow":
                summary["rejected"] = controls(events, g, sizes, c)
        summary["rounds"].append(dict(memory=c, submissions=outcome["submits"], hashes=[e["hash"] for e in out]))
    require(slot == next(iter(seen)) and len(seen)+1 == len(summary["rounds"]) and
            (not fault or summary["failedSlot"] in seen), "no actual slot reuse")
    print(folder.name, len(seen), "slots", summary["rounds"][0]["memory"], flush=True)
    return summary


def suite(root, probes, offline, pre_pages):
    require(not pre_pages or offline, "--pre-pages only for pre-GM-10D captures")
    if not offline:
        gs.manifest(root)
    require(("CA_SHADER_LIFETIME_PROBES:BOOL=" + ("ON" if probes else "OFF")) in
            gs.read(root/"build.json")["config"], "wrong configuration")
    result = {}
    for name in CASES:
        current = result[name] = run(root, name, probes, offline, pre_pages)
        if probes:
            old = result[name+"-exclusive"] = run(root, name, probes, offline, pre_pages, exclusive=True)
            require(current["device"] == old["device"] and len(current["rounds"]) == len(old["rounds"]),
                    "unmatched device or iterations")
            for new, before in zip(current["rounds"], old["rounds"]):
                a, b = new["memory"], before["memory"]
                require(new["hashes"] == before["hashes"] and new["submissions"] == before["submissions"] and
                        all(a[k] == b[k] for k in ("maps", "copies", "requests", "payload", "slot", "waits")),
                        "workload mismatch")
                for key in ("targetBytes", "aliasBytes", "allocated", "transitions"):
                    require(a[key] == b[key] if name == "full" else a[key] < b[key], key+" comparison")
        if not offline:
            gs.write(root/"summary.json", result)
    if probes:
        for fault in ("create", "map"):
            result[fault] = run(root, "mixed", True, offline, pre_pages, fault=fault)
    if offline:
        require(gs.read(root/"summary.json") == result, "summary differs")
    else:
        gs.write(root/"summary.json", result)
    print("verified", len(result), "isolated constant workloads")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--probes", action="store_true")
    parser.add_argument("--offline", action="store_true")
    parser.add_argument("--pre-pages", action="store_true")
    args = parser.parse_args()
    suite(args.results.resolve(), args.probes, args.offline, args.pre_pages)
