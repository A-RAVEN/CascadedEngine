"""Verify repeated Vulkan planning timings and the GS-03 conservative comparison."""

import argparse
from collections import Counter, defaultdict
from itertools import combinations, groupby
import re
from pathlib import Path
from statistics import median

import check_gpu_alias_handoffs as handoffs
import check_vulkan_placement as placement
import gpu_sync as gs
from gpu_sync import one, require, select


TIMING_FIELDS = (
    "version", "sequence", "estimateCalls", "replanCalls", "virtualCalls", "estimateNs", "queryNs",
    "replanNs", "virtualNs", "physicalNs", "bindNs", "totalNs",
)
TIMING_ENV = {"CASCADED_VK_PLACEMENT": "normal", "CASCADED_VK_TIMING": "1"}
EVIDENCE_ERRORS = (OSError, ValueError, RuntimeError, KeyError, TypeError, IndexError)
ALIAS_ACCESS = 32768 | 65536
GS_TEST = "TestSyncAlias"


def build_config(root):
    build = gs.read(root / "build.json")
    require("CA_SHADER_LIFETIME_PROBES:BOOL=ON" in build["config"] and
            "CMAKE_BUILD_TYPE:STRING=RelWithDebInfo" in build["config"], "expected RelWithDebInfo probe build")
    return build


def process_config(folder, test, trace, extra):
    config = gs.read(folder.with_suffix(".json"))
    args = config["args"]
    env = dict(CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1", CASCADED_GPU_MEMORY_STATS="1",
               CASCADED_GS_TRACE=str(int(trace)), **extra)
    require((config["version"], config["api"], config["test"], config["timeout"], config["limit"], config["env"]) ==
            (1, "vulkan", test, 180, gs.LIMIT, env) and len(args) == 9 and
            Path(args[0]).name == "GPUBackendTester.exe" and
            args[1:8] == ["--backend", "vulkan", "--test", test, "--headless", "1", "--report"] and
            Path(args[8]).parent.name == folder.name and Path(args[8]).name == "report.json", "process invocation metadata")
    return config


def timing_rows(path, version):
    raw = path.read_text(encoding="ascii").splitlines()
    require(len(raw) == 2, "expected two planning samples")
    samples = []
    legacy = int(version == 1)
    for sequence, line in enumerate(raw, start=1):
        require(re.fullmatch(r"[0-9]+(?:,[0-9]+){11}", line), f"invalid timing row {sequence}")
        row = tuple(map(int, line.split(",")))
        require(row[:5] == (version, sequence, legacy, legacy, 1), f"unexpected planning calls for graph {sequence}")
        require((legacy or row[5] == row[7] == 0) and 0 < row[-1] and sum(row[5:-1]) <= row[-1],
                f"inconsistent timing for graph {sequence}")
        samples.append(dict(zip(TIMING_FIELDS, row)))
    return samples


def timing_distribution(rows):
    result = {}
    for phase in TIMING_FIELDS[5:]:
        values = [row[phase] for row in rows]
        rank = (9 * len(values) + 9) // 10
        result[phase] = dict(raw=values, median=median(values), p90=sorted(values)[rank - 1])
    return result


def timing_suite(root, version, offline):
    if not offline:
        gs.manifest(root)
    build_config(root)
    captures, errors = {}, {}
    for key in ("warmup", *(f"run-{i:02}" for i in range(1, 7))):
        try:
            folder = root / key
            if offline:
                config = process_config(folder, placement.TEST, False, TIMING_ENV)
                data, _ = gs.inspect(folder, config)
            else:
                data, _ = gs.run(folder, "vulkan", placement.TEST, trace=False, extra=TIMING_ENV)
                process_config(folder, placement.TEST, False, TIMING_ENV)
            placement.witnesses(data, "normal")
            captures[key] = timing_rows(folder / "planning.csv", version)
            print(f"{key} verified", flush=True)
        except EVIDENCE_ERRORS as exc:
            errors[key] = str(exc)
            print(f"{key} failed: {exc}", flush=True)

    result = dict(version=version, unit="ns", source="host steady_clock during Vulkan resource planning",
                  p90_method="nearest rank", warmup="warmup", captures=captures, errors=errors)
    if not errors:
        measured = [row for key, rows in captures.items() if key != "warmup" for row in rows]
        result["distribution"] = {
            "first": timing_distribution(measured[::2]),
            "second": timing_distribution(measured[1::2]),
            "combined": timing_distribution(measured),
        }
    if not offline:
        gs.write(root / "summary.json", result)
    require(not errors, " | ".join(f"{key}: {error}" for key, error in errors.items()))
    for group, phases in result["distribution"].items():
        print(group, ", ".join(f"{phase} median={stats['median']} p90={stats['p90']}"
                              for phase, stats in phases.items()), flush=True)
    return result


def resource_names(events, timeline):
    # The shader pass and operand slot identify buffers across process-local
    # handles. A previously seen operand keeps its first semantic name.
    # Only the external witnesses survive between these three graphs.
    # A driver may recycle an internal handle after retirement.
    resources = {(g, 0): "none" for g in (1, 2, 3)}
    external = {(b["g"], b["res"]): (b["wrapper"], b["res"], b["heap"], b["begin"], b["end"])
                for b in select(events, "bind", external=1)}
    names = {}

    def register(g, handle, label):
        key = (g, handle)
        if key in external:
            label = names.setdefault(external[key], label)
        resources.setdefault(key, label)

    for dispatch in sorted(select(events, "dispatch"), key=lambda e: (e["g"], e["pass"])):
        number = dispatch["pass"]
        recording = handoffs.vulkan_record(timeline, dispatch)
        source, target = handoffs.dispatch_view(timeline, dispatch, recording["batch"])
        _, table = handoffs.descriptor_context(timeline, dispatch)
        constant = one(select(events, "uniform", g=dispatch["g"], table=table), "dispatch constant")
        for role, row in (("input", source), ("output", target), ("constant", constant)):
            register(dispatch["g"], row["res"], f"g{dispatch['g']}:pass-{number}:{role}")
    # Staging and graph 3 return buffers are identified by their copy operands.
    for i, copy in enumerate(select(events, "copy")):
        for role in ("src", "dst"):
            register(copy["g"], copy[role], f"copy-{i}:{role}")
    for key, view in external.items():
        if view in names:
            resources.setdefault(key, names[view])
    return resources


def physical_layout(events, resources):
    bindings = select(events, "bind", g=2, external=0)
    objects = {b["obj"]: resources[b["g"], b["res"]] for b in bindings}
    require(len(bindings) == len(objects) == len(set(objects.values())), "ambiguous local binding identity")
    heaps = defaultdict(list)
    for b in bindings:
        require(b["heap"] and b["start"] < b["end"], "invalid physical interval")
        heaps[b["heap"]].append(b)

    layout, overlaps = {}, []
    for group in heaps.values():
        base = min(b["start"] for b in group)
        owner = min(objects[b["obj"]] for b in group)
        for b in group:
            layout[objects[b["obj"]]] = (owner, b["start"] - base, b["end"] - base,
                                        b["first"], b["last"], b["kind"], b["alias"])
        for a, b in combinations(sorted(group, key=lambda e: e["first"]), 2):
            start, end = max(a["start"], b["start"]), min(a["end"], b["end"])
            if start < end:
                require(a["last"] < b["first"], "live physical overlap")
                overlaps.append((objects[a["obj"]], objects[b["obj"]], b["first"], start - base, end - base))

    edges = sorted((objects[e["old"]], objects[e["new"]], e["batch"]) for e in select(events, "alias_edge"))
    require(all(e["g"] == 2 for e in select(events, "alias_edge")) and
            edges == sorted(region[:3] for region in overlaps), "alias edges differ from actual physical overlaps")
    return layout, sorted(overlaps), edges


def submission_view(events):
    submissions = {row["submit"]: i for i, row in enumerate(select(events, "submit"), start=1)}
    commands = {(row["g"], row["cmd"]): (submissions[row["submit"]], row["order"]) for row in select(events, "list")}
    fences, queues = {}, []
    for event in events:
        if event["tag"] not in ("submit", "signal", "wait", "list", "end"):
            continue
        row = dict(event)
        row.pop("queue", None)  # gs.inspect verified the native handle for each queue.
        if "cmd" in row:
            row["cmd"] = commands[row["g"], row["cmd"]]
        if "submit" in row:
            row["submit"] = submissions[row["submit"]]
        if "fence" in row:
            row["fence"] = fences.setdefault(row["fence"], len(fences))
        queues.append(row)
    return commands, queues


def direct_boundaries(events):
    # Only the merged Direct submission adds this dependency. Compute
    # participation disables merging for the entire graph.
    direct = {(e["g"], e["cmd"]): e["batch"] for e in select(events, "record", q=1)}
    expected = {}
    for e in select(events, "list", q=1):
        key = e["g"], e["cmd"]
        if e["order"] > 0 and key in direct:
            require(e["order"] == direct[key], "merged Direct batch order")
            expected[key] = e["order"]
    calls = select(events, "barrier_call", scope=2)
    require(len(calls) == len(expected) and {(e["g"], e["cmd"]) for e in calls} == expected.keys(),
            "merged Direct boundary coverage")
    for g, cmd in expected:
        stream = [e for e in events if e["g"] == g and e.get("cmd") == cmd]
        require(len(stream) >= 3 and stream[0]["tag"] == "record" and stream[1]["tag"] == "barrier_call" and
                stream[1]["scope"] == 2 and stream[2]["tag"] == "barrier" and
                tuple(stream[2][f] for f in ("res", "kind", "src", "dst", "before", "after")) ==
                (0, 0, 65536, 65536, 65536, 98304), "merged Direct dependency or masks")
    return Counter(e["g"] for e in calls)


def recording_view(events, commands, resources, edges, conservative):
    relevant = {"record", "barrier_call", "barrier", "dispatch", "constant_copy", "copy", "copyimage"}
    recorded = defaultdict(list)
    for event in events:
        if event["tag"] in relevant:
            recorded[event["g"], event["cmd"]].append(event)

    edge_counts = Counter(batch for _, _, batch in edges)
    counts = dict(collectorCalls=0, boundaryCalls=0, barrierEntries=0, aliasBarrierEntries=0)
    result = {}
    for key, stream in recorded.items():
        if key not in commands:
            # Direct may record an empty batch when only Compute submits.
            # Keep it in the comparison. Never drop any unsubmitted operation.
            require(len(stream) == 1 and stream[0]["tag"] == "record" and
                    not any(e["g"] == key[0] and e.get("cmd") == key[1] and e["tag"] != "record"
                            for e in events), "unsubmitted command contains work")
            stub = ("empty", key[0], stream[0]["q"], stream[0]["batch"])
            require(stub not in result, "repeated empty recording")
            result[stub] = [stub]
            continue
        alias_entries = 0
        row_tags = select(stream, "record")
        expected_alias_entries = 0
        if key[0] == 2 and row_tags:
            batch = one(row_tags, "recording batch")["batch"]
            expected = edge_counts[batch]
            expected_alias_entries = expected if conservative else int(expected > 0)
        normalized, scope, aliases = [], None, []
        for event in stream:
            row = dict(event)
            row.pop("cmd")
            tag = row["tag"]
            if tag == "barrier_call":
                scope = row["scope"]
                require(scope in (1, 2), "unexpected barrier call scope")
                counts["collectorCalls" if scope == 1 else "boundaryCalls"] += 1
                aliases.clear()
            elif tag == "barrier":
                counts["barrierEntries"] += 1
                row["res"] = resources[row["g"], row["res"]]
                if row["kind"] == 0 and row["before"] == row["after"] == ALIAS_ACCESS:
                    require(scope == 1, "alias barrier outside a collector call")
                    alias_entries += 1
                    if row in aliases:
                        continue
                    aliases.append(row)
            else:
                scope = None
                for field in ("src", "dst"):
                    if field in row:
                        row[field] = resources[row["g"], row[field]]
            normalized.append(row)
        require(alias_entries == expected_alias_entries, f"command {commands[key]} expected {expected_alias_entries} "
                f"alias entries, got {alias_entries}")
        counts["aliasBarrierEntries"] += alias_entries
        # Collector entries share one native invocation. Their array order
        # can follow pointer-keyed containers, while the call order matters.
        ordered = []
        for is_barrier, group in groupby(normalized, key=lambda row: row["tag"] == "barrier"):
            if is_barrier and (not row_tags or ordered and ordered[-1]["tag"] == "barrier_call" and
                               ordered[-1]["scope"] == 1):
                group = sorted(group, key=lambda row: tuple(sorted(row.items())))
            ordered.extend(group)
        result[commands[key]] = ordered
    require(counts["collectorCalls"] > 0 and counts["boundaryCalls"] == 0 and not direct_boundaries(events),
            "GS-03 mixed queues must retain collectors without merged Direct boundaries")
    return result, counts


def gs_capture(root, key, shape, layout, *, conservative, offline):
    extra = dict(CASCADED_GS_SHAPE=shape, CASCADED_GS_LAYOUT=layout)
    if conservative:
        extra["CASCADED_VK_CONSERVATIVE"] = "1"
    folder = root / key
    if offline:
        config = process_config(folder, GS_TEST, True, extra)
        data, events = gs.inspect(folder, config)
    else:
        data, events = gs.run(folder, "vulkan", GS_TEST, extra=extra)
        process_config(folder, GS_TEST, True, extra)
    require([(row["g"], row["conservative"]) for row in select(events, "alias_mode")] ==
            [(graph, int(conservative)) for graph in (1, 2, 3)], "unexpected alias barrier mode")
    verified = handoffs.verify(data, events, "vulkan", shape, layout, historical=False)
    timeline = gs.Timeline(events, "vulkan")
    resources = resource_names(events, timeline)
    physical, overlaps, edges = physical_layout(events, resources)
    commands, submissions = submission_view(events)
    recordings, counts = recording_view(events, commands, resources, edges, conservative)
    uses = Counter((e["g"], resources[e["g"], e["res"]], e["q"], e["batch"], e["kind"], e["access"], e["write"])
                   for e in select(events, "use"))
    readbacks = [line.split("[gs-alias] ", 1)[1] for line in data.splitlines() if "[gs-alias] readback " in line]
    counts.update(waits=len(select(events, "wait")), submissions=len(select(events, "submit")))
    return dict(physical=physical, overlaps=overlaps, edges=edges, uses=uses, submissions=submissions,
                recordings=recordings, readbacks=readbacks, verified=verified, counts=counts)


def compare_gs(root, optimized, offline):
    require(root.resolve() != optimized.resolve(), "comparison needs two independent capture directories")
    if not offline:
        gs.manifest(root)
    before, after = build_config(root), build_config(optimized)
    require((before["binaries"], before["config"]) == (after["binaries"], after["config"]),
            "GS-03 comparison used different builds")

    _, memory_events = gs.inspect(optimized / "memory")
    gs.Timeline(memory_events, "vulkan")
    for g, length in enumerate((5, 2, 2), 1):
        submit = one(select(memory_events, "submit", g=g), "merged Direct submit")
        records = select(memory_events, "record", g=g)
        lists = select(memory_events, "list", g=g)
        require(submit["ok"] == submit["q"] == 1 and len(records) == len(lists) == length and
                all(r["q"] == e["q"] == e["ok"] == 1 and r["batch"] == e["order"] == idx and
                    r["cmd"] == e["cmd"] and e["submit"] == submit["submit"]
                    for idx, (r, e) in enumerate(zip(records, lists))), "merged Direct submit or recording")
    merged = direct_boundaries(memory_events)
    require(merged == {1: 4, 2: 1, 3: 1}, "missing Direct-only positive control")
    cases, errors = {}, {}
    for shape in handoffs.SHAPES:
        for layout in ("directed", "independent", "natural"):
            key = f"vulkan-{shape}-{layout}"
            try:
                control = gs_capture(root, key, shape, layout, conservative=True, offline=offline)
                baseline = gs_capture(optimized, key, shape, layout, conservative=False, offline=True)
                for field in ("physical", "overlaps", "edges", "uses", "submissions", "recordings", "readbacks"):
                    require(control[field] == baseline[field], f"{field} differs between barrier modes")
                old, new = control["counts"], baseline["counts"]
                removed = old["aliasBarrierEntries"] - new["aliasBarrierEntries"]
                require(removed >= 0 and removed == old["barrierEntries"] - new["barrierEntries"] and
                        (old["collectorCalls"], old["boundaryCalls"]) == (new["collectorCalls"], new["boundaryCalls"]),
                        "unexpected barrier count change")
                cases[key] = dict(conservative=old, optimized=new, removedAliasEntries=removed,
                                  relativeLayout=control["physical"], overlaps=control["overlaps"], edges=control["edges"],
                                  readbacks=control["verified"]["readbacks"])
                print(f"{key} verified, alias entries {old['aliasBarrierEntries']} -> {new['aliasBarrierEntries']}, "
                      f"{new['collectorCalls']} collector and {new['boundaryCalls']} boundary API calls, "
                      f"{new['waits']} waits", flush=True)
            except EVIDENCE_ERRORS as exc:
                errors[key] = str(exc)
                print(f"{key} failed: {exc}", flush=True)
    if not errors and not any(case["removedAliasEntries"] for case in cases.values()):
        errors["comparison"] = "no case removed duplicate alias barrier entries"
    result = dict(version=2, optimized=str(optimized.resolve()), mergedDirect=merged, cases=cases, errors=errors)
    if not offline:
        gs.write(root / "summary.json", result)
    require(not errors, " | ".join(f"{key}: {error}" for key, error in errors.items()))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", type=Path, required=True)
    parser.add_argument("--version", type=int, choices=(1, 2), required=True)
    parser.add_argument("--offline", action="store_true")
    parser.add_argument("--compare-gs", type=Path, help="optimized GS-03 capture to compare with conservative results")
    args = parser.parse_args()
    if args.compare_gs is None:
        timing_suite(args.results, args.version, args.offline)
    else:
        if args.version != 2:
            parser.error("--compare-gs requires --version 2")
        compare_gs(args.results, args.compare_gs, args.offline)
