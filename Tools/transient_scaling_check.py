"""Recompute workload identity, complete witnesses, queue proofs and host timing from archived runs."""
from collections import defaultdict
from functools import lru_cache
import math
from pathlib import Path
import re

import audit_transient_scaling as capture
import gpu_sync as gs
from gpu_sync import one, require
from transient_scaling_oracle import QUEUE, check_ops, graph_count, workload
from transient_scaling_plan import plan, environment


def records(log, prefix):
    result = []
    for line in log.splitlines():
        if prefix not in line:
            continue
        row = {}
        for field in line.split(prefix, 1)[1].split():
            key, value = field.split("=", 1)
            require(key not in row, f"duplicate {key}")
            row[key] = int(value) if re.fullmatch(r"-?\d+", value) else value
        row["tag"] = row.pop("event") if "event" in row else next(iter(row))
        result.append(row)
    return result


def check_receipt(root, e, builds, test, options):
    folder = root / e["id"]
    cfg = gs.read(root / "receipts" / (e["id"] + ".json"))
    require(cfg["id"] == e["id"] and cfg["args"] == capture.command(builds[e["version"]]["exe"], e["api"], test)
            and cfg["env"] == options and cfg["endNs"] > cfg["startNs"] > 0, "receipt identity/timing")
    report = one(gs.regression.read_report(folder / "report.json"), "tester report")
    require(report["name"] == test and isinstance(report["duration_ms"], int) and report["duration_ms"] >= 0 and
            ((cfg["exit"] == 0 and cfg["failure"] is None and report["status"] == "pass" and not report["exit_code"])
             or (isinstance(cfg["exit"], int) and cfg["exit"] > 0 and cfg["failure"] and report["status"] == "fail"
                 and report["exit_code"] == cfg["exit"] and cfg["failure"].startswith(f"process exit {cfg['exit']};"))), "process, report and failure outcome disagree")
    log = (folder / f"test_output/{test}.log").read_text(encoding="utf8", errors="replace")
    logs = "\n".join([log, *((folder / name).read_text(encoding="utf8", errors="replace")
                            for name in ("stdout.log", "stderr.log", "validation.log"))])
    if cfg["exit"] == 0:
        require(not re.search(r"Validation Error|VUID-|DEVICE_REMOVED|DEVICE_HUNG|AccessViolationException|"
                              r"D3D12 (?:ERROR|CORRUPTION)", logs, re.I), "driver failure in successful process")
    return cfg, log, report


def clock_fields(r):
    prev = 0
    for name in ("build", "submit", "wait", "read"):
        a, b = (r[name + suffix] for suffix in ("Start", "End"))
        require(b >= a >= prev and a > 0 and r[name + "Ns"] == b-a, f"{name} time boundaries/difference")
        prev = b


def stage_times(raw, graph):
    spans = defaultdict(list)
    for r in raw:
        require(graph["submitStart"] <= r["begin"] <= r["end"] <= graph["submitEnd"],
                f"{r['name']} outside graph submit")
        spans[r["name"]].append((r["begin"], r["end"]))
    totals = {}
    for name, intervals in spans.items():
        merged = []
        for a, b in sorted(intervals):
            if merged and merged[-1][1] >= a:
                merged[-1][1] = max(merged[-1][1], b)
            else:
                merged.append([a, b])
        totals[name] = sum(b-a for a, b in merged)
    return totals


def memory(root, e, ordered):
    path = root / e["id"] / "memory.json"
    require(path.is_file() == e["detail"], "memory capture mode")
    if not e["detail"]:
        return {}
    samples = gs.read(path)
    gs.memory.check_samples(dict(test=capture.TEST, backend=e["api"], run=e["id"], enabled=True),
                            samples, phases=ordered)
    result = {}
    last_sequence = 0
    for s in samples:
        sums = defaultdict(int)
        for group in s["groups"]:
            if group["purpose"] in ("graph", "upload"):
                sums[group["purpose"] + "Allocated"] += group["allocated"]
                sums[group["purpose"] + "Objects"] += group["objects"]
        # NextCycle is global within a sampled backend. After a queue verification
        # suffix more than one slot may have advanced since the previous sample.
        latest = max((c["current"] for c in s["contexts"]), key=lambda c: c["sequence"], default=None)
        sequence = latest["sequence"] if latest else 0
        submitted = s["phase"].endswith(".submitted") and sequence > last_sequence
        last_sequence = sequence
        slots = s["contexts"]
        active = sum(c["current"]["aliasBytes"] for c in slots if not c["storageRetired"]) if all(
            "storageRetired" in c for c in slots) else None
        result[s["phase"]] = dict(**sums, submittedCycleAliasBytes=latest["aliasBytes"] if submitted else None,
                                  cycleSequence=sequence if submitted else None, activeSlotAliasBytes=active,
                                  stagingCapacity=sum(c["capacity"] + c["temporaryBytes"] for c in s["contexts"]),
                                  measuredNs=s["sampleNs"], budgets=s["budgets"])
    return result


@lru_cache(maxsize=512)
def expected(case_items, graph):
    return workload(dict(case_items), graph)


def check_planning(stage_rows, stages):
    required = {"validate", "slot", "setup", "executor", "compile", "resources", "record", "retire", "release"}
    require(required <= stages.keys(), f"missing native CPU stages {sorted(required - stages.keys())}")
    parent = one([s for s in stage_rows if s["name"] == "executor"], "executor CPU span")
    # Both frozen executors contain a single phase moving twice between
    # graph compilation and native resource planning before recording.
    planner = [s for s in stage_rows if s["name"] in ("compile", "resources")]
    require([s["name"] for s in planner] == ["compile", "resources"] * 2 and
            all(a["end"] == b["begin"] for a, b in zip(planner, planner[1:])) and
            parent["begin"] <= planner[0]["begin"] <= planner[-1]["end"] <= parent["end"],
            "incomplete planning phase sequence")


def check_success(row):
    require(row["status"] == 3 and not row["error"] and row["submissions"] > 0 and not row["present"] and
            row["submitted"] == row["signaled"] == sum(bit for bit, key in ((1,"direct"), (2,"compute"), (4,"copy"))
                                                       if row[key] > 0) > 0 and row["owner"] and row["generation"],
            "successful graph lacks completion proof")


def check_graph(row, commands, stage_rows, model, resources, detail):
    ops, fields, contents = model
    for key, value in fields.items():
        require(row[key] == value, f"workload {key} expected {value}, observed {row[key]}")
    if detail:
        check_ops(commands, ops, resources)
    else:
        require(not commands and not stage_rows, "unexpected detailed observation in timing run")
    clock_fields(row)
    require(row["present"] == 0, "unexpected presentation")
    stages = stage_times(stage_rows, row)
    if row["ok"]:
        check_success(row)
        require(row["wait"] == "complete", "completion wait failed")
        require(all(row[k] == val for k, val in contents.items()), f"GPU output {contents}")
        if detail:
            check_planning(stage_rows, stages)
    else:
        require(row["status"] in (2, 5) and row["error"] and row["wait"] == "none" and
                not any(row[k] for k in ("submissions", "submitted", "signaled", "completed", "words", "mismatch",
                                         "direct", "compute", "copy", "verified", "sum", "weighted")), "unclassified failure")
    return stages


def process(root, e, builds):
    case = e["case"]
    receipt, log, report = check_receipt(root, e, builds, capture.TEST, environment(e))
    raw = records(log, "[F-AUDIT] ")
    stage_log = records(log, "[F-STAGE] ")
    header = one(gs.select(raw, "case"), "case")
    require(all(header[k] == case[k] for k in ("kind", "size", "height", "count", "seed", "rename"))
            and header["backend"] == e["api"] and header["detail"] == int(e["detail"])
            and header["reps"] == 3 and header["luid"] and header["vendor"] and header["device"] and
            (header["slots"] > 0 if e["detail"] else header["slots"] == -1), "case/adapter identity")
    module = one(re.findall(r"\[F-MODULE\] path=([^\r\n]+)", log), "actual backend module")
    dll = "D3D12RenderBackend.dll" if e["api"] == "d3d12" else "VulkanRenderBackend.dll"
    require(Path(module) == Path(builds[e["version"]]["exe"]).with_name(dll), "actual loaded backend DLL")
    per = graph_count(case["kind"])
    keys = [(rep, g) for rep in range(4) for g in range(per)]
    key = lambda r: (r["rep"], r["graph"])
    begins, graphs = (gs.select(raw, tag) for tag in ("begin", "graph"))
    require([key(r) for r in begins] == keys and [key(r) for r in graphs] == keys, "graph attempt denominator")
    operations, stages = defaultdict(list), defaultdict(list)
    for r in gs.select(raw, "op"):
        operations[key(r)].append(r)
    for r in stage_log:
        stages[key(r)].append(r)
    require(set(operations) <= set(keys) and set(stages) <= set(keys), "orphan commands/stages")
    end = one(gs.select(raw, "end"), "termination")
    require(end["graphs"] == len(keys) and end["failures"] == sum(not r["ok"] for r in graphs) and
            bool(end["failures"]) == bool(receipt["exit"]), "failed or missing attempts")
    require(e["version"] == "old" or not end["failures"], "current build failed")
    timeline, samples = [], ["scaling.baseline"]
    is_queue = case["kind"] in QUEUE
    stage_used = {}
    identities = []
    previous_points = defaultdict(int)
    owners = {(r["owner"], r["generation"]) for r in graphs if r["ok"]}
    require(len(owners) <= 1, "completion owner/generation changed")
    def advance(row, which):
        for q in which:
            if row[q]:
                require(row[q] > previous_points[q], f"stale {q} timeline point at repetition {row['rep']}")
                previous_points[q] = row[q]
    for rep in range(4):
        shared = {}
        current = graphs[rep*per:(rep+1)*per]
        for g, row in enumerate(current):
            frame = f"scaling.{rep}.{g}."
            k = rep, g
            resources = shared if is_queue else {}
            advance(row, ("direct", "compute", "copy"))
            stage_used[k] = check_graph(row, operations[k], stages[k], expected(tuple(case.items()), g),
                                        resources, e["detail"])
            if (g, rep) == (0, 0):
                identities = [resources[k] for k in sorted(resources) if k.startswith(("input", "image"))]
            samples.append(frame + "submitted")
            if not is_queue:
                samples.append(frame + ("completed" if row["ok"] else "uncompleted"))
            timeline.append(dict(rep=rep, graph=g, ok=row["ok"], status=row["status"], error=row["error"],
                                 queue=row["submitted"], submissions=row["submissions"], native=stage_used[k],
                                 **{k: row[k] for k in ("buildNs", "submitNs", "waitNs", "readNs", "uploadBytes", "words",
                                                        "sum", "weighted", "streamHash", "draws", "dispatches", "stages")}))
        if is_queue:
            require(max(r["submitEnd"] for r in current) <= min(r["waitStart"] for r in current),
                    "wait occurred before all queue graphs were submitted")
            samples.extend(f"scaling.{rep}.{g}." + ("completed" if row["ok"] else "uncompleted")
                           for g, row in enumerate(current))
            good = [r for r in current if r["ok"]]
            binds = gs.select(raw, "mirrorBind", rep=rep)
            require([r["graph"] for r in binds] == [r["graph"] for r in good] and
                    len({r["target"] for r in binds}) == len(binds), "verification suffix bindings")
            for b in binds:
                require(b["source"] and b["target"] != b["source"] and b["words"] == case["count"]*case["size"]//4
                        and (not e["detail"] or b["source"] == shared[f"out{b['graph']}"]), "verification suffix input")
            mirrors = gs.select(raw, "mirror", rep=rep)
            if good:
                mir = one(mirrors, "verification graph")
                advance(mir, ("direct", "compute"))
                require(mir["direct"] and max(r["waitEnd"] for r in current) <= mir["start"] <= mir["submitted"]
                        <= mir["end"] <= min(r["readStart"] for r in current), "verification suffix timeline")
                for r in timeline[-per:]:
                    r["witnessNs"] = mir["end"] - mir["start"] if r["graph"] == per-1 else 0
            else:
                require(not mirrors, "unearned verification graph")
    samples.append("scaling.final")
    stats = memory(root, e, samples)
    return dict(id=e["id"], case=case["name"], api=e["api"], version=e["version"], sweep=e["sweep"],
                adapter=[header[k] for k in ("vendor", "device", "luid")], failures=end["failures"],
                processNs=receipt["endNs"]-receipt["startNs"], graphs=timeline, observations=stats, identities=identities)


def check_denominator(entries, receipts):
    ids = {e["id"] for e in entries}
    actual = {p.stem for p in receipts.glob("*.json")}
    require(actual == ids, f"run denominator: missing={sorted(ids-actual)}, extra={sorted(actual-ids)}")
    return ids


def verify(root):
    entries = plan()
    expected_plan = dict(format=1, test=capture.TEST, attempts=entries, timeout=capture.TIMEOUT, limit=capture.LIMIT)
    require(gs.read(root / "plan.json") == expected_plan, "frozen run plan differs")
    builds = gs.read(root / "builds.json")
    require(builds["old"]["revision"].startswith("b488d716") and builds["current"]["revision"].startswith("103e9c39")
            and builds["old"]["fixtures"] == builds["current"]["fixtures"], "builds or public fixtures differ")
    ids = check_denominator(entries, root / "receipts")
    require({p.name for p in root.iterdir() if p.is_dir()} == ids | {"receipts"}, "raw process directory inventory")
    previous_end = 0
    for e in entries:
        receipt = gs.read(root / "receipts" / (e["id"] + ".json"))
        require(receipt["startNs"] >= previous_end, f"{e['id']}: capture order differs from AB/BA plan")
        previous_end = receipt["endNs"]
    results, failures = {}, {}
    for e in entries:
        try:
            results[e["id"]] = process(root, e, builds)
        except Exception as exc:
            failures[e["id"]] = str(exc)
    if failures:
        for key, value in list(failures.items())[:12]:
            print(key, value)
        raise ValueError(f"{len(failures)} failed offline checks; first: {next(iter(failures.items()))}")
    require(len({tuple(r["adapter"]) for r in results.values()}) == 1, "adapter changed across paired runs")
    capture.seal(root, verify=True)
    for api in gs.APIS:
        for version in builds:
            for base, renamed in (("consume-124x17", "consume-renamed"), ("sampled-odd", "sampled-renamed")):
                a, b = [results[f"2-{api}-{name}-{version}"]["identities"] for name in (base, renamed)]
                require(len(a) == len(b) > 0 and set(a).isdisjoint(b), f"{api}/{version}: rename had no effect")
    summary = dict(format=1, processes=len(entries), failedProcesses=sum(bool(r["failures"]) for r in results.values()),
                   results=results)
    if (root / "summary.json").exists():
        require(gs.read(root / "summary.json") == summary, "offline result differs from sealed summary")
    else:
        gs.write(root / "summary.json", summary)
    print(f"verified {len(results)} processes, including {summary['failedProcesses']} rejected processes")
    return summary
