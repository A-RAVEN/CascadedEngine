"""Compare forced concurrent and sequential GPU lifetimes with identical useful work."""
import argparse
from pathlib import Path
import re

import audit_transient_scaling as capture
import gpu_sync as gs
from transient_scaling_check import (check_denominator, check_planning, check_receipt, check_success, clock_fields,
                                     memory, records, stage_times)
from transient_scaling_oracle import moments


TEST = "TestTransientLifetimes"
SHAPES = (("image", 2048, 2048, 3), ("image", 317, 193, 7), ("buffer", 63, 1, 19))


def plan():
    jobs = []
    for sweep, versions in enumerate((("old", "current"), ("current", "old"), ("old", "current"), ("probe",))):
        shapes = SHAPES if sweep % 2 == 0 else tuple(reversed(SHAPES))
        for i, (kind, width, height, count) in enumerate(shapes):
            for order in (("overlap", "chain") if sweep % 2 == 0 else ("chain", "overlap")):
                for api in (gs.APIS if (i+sweep) % 2 == 0 else tuple(reversed(gs.APIS))):
                    for version in versions:
                        key = f"{sweep}-{kind}-{width}x{height}-{count}-{order}-{api}-{version}"
                        jobs.append(dict(id=key, api=api, version=version, sweep=sweep, kind=kind, width=width,
                                         height=height, count=count, order=order, seed=97, detail=sweep >= 2,
                                         nonce=570001+len(jobs) if version == "probe" else None))
    return jobs


def options(e):
    detail = str(int(e["detail"]))
    env = dict(CASCADED_EDITOR="0", CASCADED_TEST_OFFSCREEN="1", CASCADED_GPU_MEMORY_STATS=detail,
               CASCADED_GPU_MEMORY_BACKEND=e["api"], CASCADED_GPU_MEMORY_RUN=e["id"], F_AUDIT_DETAIL=detail)
    env.update({"F_LIFE_" + k.upper(): str(e[k]) for k in ("kind", "order", "width", "height", "count", "seed")})
    if e["detail"]:
        env["CASCADED_GPU_MEMORY_REPORT"] = "memory.json"
    if e["nonce"]:
        env.update(CASCADED_GS_SEGMENTS=str(e["nonce"]), CASCADED_TRANSIENT_INTERVALS="1")
    return env


def freeze(root, old, current, probe):
    builds = capture.compare_builds(old, current)
    builds["probe"] = capture.build(probe, probes=True)
    gs.require(builds["probe"]["fixtures"] == builds["current"]["fixtures"] and
               builds["probe"]["revision"] == builds["current"]["revision"], "lifetime probe source identity")
    root.mkdir(parents=True)
    (root / "receipts").mkdir()
    gs.write(root / "plan.json", plan())
    gs.write(root / "builds.json", builds)


def collect(root):
    jobs = plan()
    gs.require(gs.read(root/"plan.json") == jobs, "lifetime plan changed")
    builds = gs.read(root/"builds.json")
    for build in builds.values():
        gs.require(capture.binaries(Path(build["exe"])) == build["binaries"], "lifetime binary drift")
    for i, entry in enumerate(jobs, 1):
        if (root/"receipts"/(entry["id"] + ".json")).exists():
            continue
        info = capture.run_one(root, entry, builds[entry["version"]]["exe"], test=TEST, options=options(entry))
        print(f"{i}/{len(jobs)} {entry['id']} exit={info['exit']}", flush=True)
    capture.seal(root)


def witness(e, rep):
    count = e["width"] * e["height"]
    seed = e["seed"] + rep * 53
    modulus = 1 << (24 if e["kind"] == "image" else 32)
    total = weighted = 0
    for i in range(e["count"]):
        done = 0
        while done < count:
            first = (seed + i + done) % modulus
            length = min(count-done, modulus-first)
            a, b = moments(i*count+done, first, length)
            total += a
            weighted += b
            done += length
    mask = (1 << 64) - 1
    return count * e["count"], total & mask, weighted & mask, seed+1


def verify_case(root, e, builds):
    folder = root / e["id"]
    receipt, log, _ = check_receipt(root, e, builds, TEST, options(e))
    raw, stages = records(log, "[F-LIFE] "), records(log, "[F-STAGE] ")
    case = gs.one(gs.select(raw, "case"), "lifetime case")
    gs.require(all(case[k] == e[k] for k in ("kind","order","width","height","count","seed","detail"))
               and case["reps"] == 3 and case["backend"] == e["api"] and case["luid"] > 0, "lifetime input/adapter")
    loaded = gs.one(re.findall(r"\[F-MODULE\] path=([^\r\n]+)", log), "actual backend module")
    dll = "VulkanRenderBackend.dll" if e["api"] == "vulkan" else "D3D12RenderBackend.dll"
    gs.require(Path(loaded) == Path(builds[e["version"]]["exe"]).with_name(dll), "wrong backend module")
    graphs, ops = gs.select(raw, "graph"), gs.select(raw, "op")
    gs.require([r["rep"] for r in graphs] == [r["rep"] for r in gs.select(raw, "begin")] == list(range(4)),
               "incomplete lifetime repetitions")
    size, n = e["width"] * e["height"], e["count"]
    phases = ["life.baseline"]
    points = {"direct":0, "compute":0, "copy":0}
    gs.require(len({(r["owner"],r["generation"]) for r in graphs if r["ok"]}) <= 1, "completion owner changed")
    gs.require(all(r["rep"] in range(4) and r["graph"] == 0 for r in stages) and
               all(r["rep"] in range(4) for r in ops), "orphan lifetime stage or operation")
    rows = []
    for rep, r in enumerate(graphs):
        clock_fields(r)
        phases.extend([f"life.{rep}.before", f"life.{rep}.submitted",
                       f"life.{rep}." + ("completed" if r["ready"] else "uncompleted")])
        gs.require(r["seed"] == e["seed"] + rep*53 and r["passes"] == 2*n and not r["present"], "input/pass count")
        is_image = e["kind"] == "image"
        gs.require((r["draws"], r["dispatches"], r["uploadBytes"]) == (
            n if is_image else 0, n if is_image else 2*n, 40 if is_image else 4), "draw/dispatch/upload workload")
        if r["ok"]:
            check_success(r)
            gs.require(r["ready"], "lifetime completion failed")
            for q in points:
                if r[q]:
                    gs.require(r[q] > points[q], f"rep {rep} stale {q} completion")
                    points[q] = r[q]
            gs.require(not r["mismatches"] and (r["checkedWords"],r["sum"],r["weighted"],r["token"]) ==
                       witness(e, rep), "full lifetime witness or final dependency token")
        else:
            gs.require(e["version"] == "old" and r["status"] in (2,5) and r["error"] and not r["submissions"]
                       and not any(r[k] for k in ("ready","checkedWords","submitted","signaled","token","direct",
                                                  "compute","copy","sum","weighted","mismatches")), "unclassified lifetime failure")
        operation = gs.select(ops, "op", rep=rep)
        if e["detail"]:
            order = [(role, i) for role in ("produce","consume") for i in range(n)]
            if e["order"] == "chain":
                order = sorted(order, key=lambda item:item[1])
            gs.require([(o["role"], o["id"]) for o in operation] == order and
                       [o["pass"] for o in operation] == list(range(2*n)) and
                       len({o["token"] for o in operation}) == len({o["result"] for o in operation}) == 1 and
                       all(o["token"] and o["result"] and o["token"] != o["result"] and o["local"] and
                           o["words"] == size and o["wordOffset"] == o["id"]*size for o in operation),
                       "logical operand schedule or range")
            ids = {o["id"]: o["local"] for o in operation}
            gs.require(len(set(ids.values())) == n and all(ids[o["id"]] == o["local"] for o in operation),
                       "logical local resource alias")
        else:
            gs.require(not operation, "unexpected detailed command log")
        current_stages = [s for s in stages if s["rep"] == rep]
        cpu = stage_times(current_stages, r)
        if e["detail"] and r["ok"]:
            check_planning(current_stages, cpu)
        gs.require(bool(cpu) == e["detail"], "lifetime CPU capture mode")
        rows.append(dict(**{k:r[k] for k in ("rep","ok","status","error","submissions","uploadBytes","draws","dispatches",
                                             "sum","weighted","checkedWords","token","buildNs","submitNs","waitNs","readNs")}, native=cpu))
    end = gs.one(gs.select(raw,"end"), "lifetime termination")
    gs.require(end["graphs"] == 4 and end["failures"] == sum(not r["ok"] for r in graphs) and
               bool(end["failures"]) == bool(receipt["exit"]), "lifetime failure denominator")
    phases.append("life.final")
    observations = memory(root, e, phases)
    native = None
    if e["nonce"]:
        from transient_lifetime_evidence import verify_native
        native = verify_native(folder, e, graphs, ops)
    return dict(**e, graphs=rows, observations=observations, physical=native, adapter=case["luid"],
                processNs=receipt["endNs"]-receipt["startNs"])


def verify(root):
    entries = plan()
    gs.require(entries == gs.read(root/"plan.json"), "lifetime run order")
    check_denominator(entries, root/"receipts")
    builds = gs.read(root/"builds.json")
    results, errors = {}, {}
    previous = 0
    for e in entries:
        try:
            rc = gs.read(root/"receipts"/(e["id"]+".json"))
            gs.require(rc["startNs"] >= previous, "lifetime process order")
            previous = rc["endNs"]
            results[e["id"]] = verify_case(root, e, builds)
        except Exception as ex:
            errors[e["id"]] = str(ex)
    capture.seal(root, verify=True)
    for k, v in errors.items():
        print(k, v)
    gs.require(not errors, f"{len(errors)} invalid lifetime runs")
    gs.require(len({r["adapter"] for r in results.values()}) == 1, "lifetime adapter changed")
    summary = dict(planned=len(entries), completed=len(results), results=results)
    if (root/"summary.json").exists():
        gs.require(gs.read(root/"summary.json") == summary, "lifetime recomputation mismatch")
    else:
        gs.write(root/"summary.json", summary)
    print(f"verified {len(entries)} lifetime processes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("plan","freeze","collect","verify"))
    parser.add_argument("--results", type=Path)
    parser.add_argument("--old", type=Path)
    parser.add_argument("--current", type=Path)
    parser.add_argument("--probe", type=Path)
    args = parser.parse_args()
    if args.action == "plan":
        import json
        print(json.dumps(plan(), indent=2))
    elif args.results is None:
        parser.error("missing --results")
    elif args.action == "freeze":
        if not all((args.old, args.current, args.probe)):
            parser.error("freeze needs --old, --current and --probe")
        freeze(args.results.resolve(), args.old, args.current, args.probe)
    elif args.action == "collect":
        collect(args.results.resolve())
    else:
        verify(args.results.resolve())
