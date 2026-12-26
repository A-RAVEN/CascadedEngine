"""GS-04. Run fixed programs, explore bounded seeds, or verify/replay/shrink a saved case."""
import argparse
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import platform
import struct
import sys
import time

import gpu_sync as gs
import check_gpu_alias_handoffs as handoffs
from gpu_sync import require, select, one
import gpu_sync_program as small
import gpu_sync_alias_program as alias
import gpu_sync_replay_evidence as evidence

SEEDS = [17, 73, 20261222, 4294967295]
SHAPES = ["join", "mirror", "chain", "split"]
LIMITS = dict(operations=96, creations=64, input=256 << 10, logical=16 << 20,
              processes=64, seconds=1200, child=180, retries=0, log=32 << 20,
              candidates=32, shrink_processes=12, shrink_seconds=300)
SHADER = gs.ROOT / "Test/Fixtures/GraphKernels/TestGraphSync.slang"


class Budget:
    def __init__(self, root, mode):
        self.root = root
        self.started = time.monotonic()
        self.count = 0
        gs.manifest(root)
        self.info = dict(schema=2, fixture=1, mode=mode, limits=LIMITS, host=platform.platform(),
                         shader=gs.sha(SHADER), build=gs.read(root/"build.json"))
        gs.write(root/"config.json", self.info)
        require("CA_SHADER_LIFETIME_PROBES:BOOL=ON" in self.info["build"]["config"], "probe build required")

    def take(self, until=None):
        deadline = self.started+LIMITS["seconds"]
        if until is not None:
            deadline = min(deadline, until)
        left = int(deadline-time.monotonic())
        if left < 1 or self.count >= LIMITS["processes"]:
            gs.write(self.root/"stop.json", dict(reason="budget", started=self.count))
            raise RuntimeError("process or time budget exhausted")
        self.count += 1
        gs.write(self.root/"budget.json", dict(started=self.count, remaining_seconds=left))
        return min(left, LIMITS["child"])


def reference(program):
    require(len(json.dumps(program).encode()) <= LIMITS["input"] and program.get("version") == 1, "input budget/version")
    if program["kind"] == "words":
        return small.validate(program)
    require(program["kind"] == "alias", "unsupported program")
    result = alias.validate(program)
    created = used = steps = 0
    for item in program["generations"]:
        count = 1 + len(item["passes"]) + int(item["queue"] == "compute")
        created += count
        used += count * item["units"] * 65536
        steps += count + len(item["witnesses"])
    require(created <= LIMITS["creations"] and used <= LIMITS["logical"] and steps <= LIMITS["operations"],
            "alias budget")
    return result


def wire(p):
    return (small if p["kind"] == "words" else alias).encode(p)


def spec(program, path):
    env = dict(CASCADED_GS_INPUT=str(path))
    if program["kind"] == "words":
        return "TestSyncReplay", env
    return "TestSyncAlias", dict(env, CASCADED_GS_LAYOUT=program["layout"], CASCADED_GS_SHAPE=program["shape"])


def digest(values):
    return {k: dict(words=len(v), sha256=hashlib.sha256(struct.pack(f"<{len(v)}I", *v)).hexdigest())
            for k, v in values.items()}


def routes(p, data, timeline):
    """Capture actual dispatch queues before checking the intended placement."""
    if p["kind"] == "alias":
        planned = [(2, step["id"]-1, 1 if item["queue"] == "direct" else 2)
                   for item in p["generations"] for step in item["passes"]]
    else:
        graphs = list(dict.fromkeys(op["g"] for op in p["ops"] if "g" in op))
        mappings = list(evidence.lines(data, "map"))
        require([m["id"] for m in mappings] == [o["id"] for o in p["ops"]], "operation mapping")
        planned = [(graphs.index(op["g"])+1, m["pass"], op["q"])
                   for op, m in zip(p["ops"], mappings) if op["op"] == "add"]
    actual = []
    for graph, index, _ in planned:
        event = one(select(timeline.events, "dispatch", g=graph, **{"pass": index}), "dispatch mapping")
        cmd = timeline.command(event)
        actual.append([graph, index, cmd["q"], cmd.get("family", -1)])
    return actual, any(want != route[2] for (_, _, want), route in zip(planned, actual))


def condition(p, events, proof, routing):
    adapter = one(select(events, "adapter"), "device identity")
    queues = sorted({(c["q"], c.get("family", -1)) for c in select(events, "list")})
    result = dict(adapter=adapter, queues=[list(q) for q in queues], gate=p["gate"])
    if p["kind"] == "alias":
        placements = proof["physical"]
        start = min(r["start"] for r in placements)
        groups = {}
        result["physical"] = [[r["name"], r["start"]-start, r["end"]-start, r["first"], r["last"],
                               groups.setdefault(r["heap"], len(groups))] for r in placements]
        result["dispatches"] = routing
        result["shape"] = p["shape"]
    else:
        result["fan_in"] = proof["fan_in"]
        result["partial"] = proof["partial"]
        result["generations"] = proof["generations"]
        result["routing"] = [[m["id"], m["object"], m["q"]] for m in proof["mappings"]]
    return result


def classify(exc, folder):
    if "timeout" in str(exc).lower():
        return "timeout"
    if not (folder/"report.json").is_file():
        return "incomplete"
    if not (folder/"sync.trace").is_file():
        return "evidence"
    return "runner"


def inspect_case(p, api, folder, data, events, expected, inject=None, *, schema=2):
    is_small = p["kind"] == "words"
    actual = evidence.readings(p, data) if is_small else alias.actual(p, folder, data)
    result = dict(raw=digest(actual), calibration=inject)
    if inject == "word":
        # Mutate one copy of an observation. Never rewrite a native output.
        if "90" in actual:
            actual["90"][1] ^= 1
    problem = evidence.difference(p, expected, actual)
    result.update(observed=digest(actual), difference=problem)
    if is_small:
        result["words"] = actual
    try:
        timeline = gs.Timeline(events, api)
        routing, changed = routes(p, data, timeline)
        adapter = one(select(events, "adapter"), "device identity")
        if changed or adapter.get("timeline", 1) == 0:
            result["condition"] = dict(adapter=adapter, dispatches=routing, gate=p["gate"])
            raise ValueError("effective queue routing or timeline capability changed")
        if is_small:
            proof = evidence.words(p, data, events, api)
            result["condition"] = condition(p, events, proof, routing)
            if proof["faults"]:
                result["signature"] = ["dependency", *proof["faults"][0]]
        else:
            regions, uses, _ = handoffs.observed(timeline, data, p["shape"], p["layout"], expected)
            result["condition"] = condition(p, events, dict(physical=[vars(r) for r in regions]), routing)
            handoffs.topology(p["shape"], p["layout"], regions)
            result["topology"] = True
            require(schema in (1, 2), "unknown replay evidence schema")
            if api == "d3d12" and schema == 1:
                require(not any(e["tag"] in ("cbview", "cbcopy", "cbread", "cbmap", "cstage")
                                for e in events), "constant slices in old trace")
            proof = alias.verify(p, data, events, api, pre_constants=schema == 1)
        result["proof"] = proof
        if inject == "wait":
            # Remove only in a derived timeline, after proving the actual
            # input, outputs and ownership. No driver operation is modified.
            require(p.get("shape") == "join" and not problem, "requires a clean join")
            target = handoffs.initial_access(timeline, uses, regions)["C"]
            old = uses["B"][1]
            cmd = timeline.command(target)
            cut = [w for w in select(events, "wait", g=2, q=cmd["q"])
                   if timeline.key(old) in timeline.covers.get(id(w), ()) and
                   (timeline.position[id(w)] < timeline.position[id(cmd)] if api == "d3d12"
                    else w["submit"] <= cmd["submit"])]
            damaged = [e for e in events if e not in cut]
            require(cut and not gs.Timeline(damaged, api).before(old, target), "no independent edge to remove")
            result["removed"] = cut
            rejected = inspect_case(p, api, folder, data, damaged, expected, schema=schema)
            require(rejected.get("signature", [])[:4] == ["dependency", "B", "C", "join"]
                    and rejected["condition"] == result["condition"], "unexpected lost-wait rejection")
            result.update(diagnostic=rejected["diagnostic"], signature=rejected["signature"])
    except handoffs.MissingHandoff as exc:
        a, b, x, y, reason = exc.edge
        base = min(r.start for r in regions)
        result["diagnostic"] = str(exc)
        result["signature"] = ["dependency", a, b, p["shape"], x-base, y-base, reason]
    except ValueError as exc:
        result["diagnostic"] = str(exc)
        result["signature"] = (["dependency", str(exc)] if result.get("topology") else
                               ["conditions-changed"] if "condition" in result else ["evidence", str(exc)])
    if problem and result.get("signature") != ["conditions-changed"]:
        result["signature"] = problem["signature"]
    result["status"] = "failed" if "signature" in result else "passed"
    return result


def run_case(budget, path, p, api, inject=None, until=None):
    path.mkdir(parents=True)
    gs.write(path/"program.json", p)
    gs.write(path/"environment.json", dict(budget.info, api=api, calibration=inject))
    expected = reference(p)
    encoded = wire(p)
    require(len(encoded.encode()) <= LIMITS["input"], "wire budget")
    file = path/"program.txt"
    file.write_bytes(encoded.encode("ascii"))
    gs.write(path/"expected.json", expected if p["kind"] == "words" else digest(expected))
    test, env = spec(p, file.resolve())
    folder = path/"gpu"
    timeout = budget.take(until)
    try:
        data, rows = gs.run(folder, api, test, extra=env, timeout=timeout)
        result = inspect_case(p, api, folder, data, rows, expected, inject)
    except Exception as exc:
        result = dict(status="failed", signature=[classify(exc, folder)], diagnostic=str(exc), calibration=inject)
    gs.write(path/"outcome.json", result)
    print(path, result["status"], result.get("signature", ""), result.get("diagnostic", "")[:160], flush=True)
    return result


def evidence_schema(meta):
    require(type(meta.get("schema")) is int and meta["schema"] in (1, 2), "unknown replay evidence schema")
    return meta["schema"]


def offline(path):
    p = gs.read(path/"program.json")
    env = gs.read(path/"environment.json")
    evidence_schema(env)
    api = env["api"]
    expected = reference(p)
    require(gs.read(path/"expected.json") == (expected if p["kind"] == "words" else digest(expected)),
            "CPU reference mismatch")
    require((path/"program.txt").read_bytes() == wire(p).encode("ascii"), "wire format mismatch")
    meta = gs.read(path/"gpu.json")
    test, inputs = spec(p, meta["env"]["CASCADED_GS_INPUT"])
    require(Path(inputs["CASCADED_GS_INPUT"]).name == "program.txt" and 0 < meta["timeout"] <= LIMITS["child"]
            and meta["limit"] == LIMITS["log"], "unexpected invocation")
    stored = gs.read(path/"outcome.json")
    try:
        data, events = gs.evidence(path, "gpu", api, test, True, **inputs)
    except (ValueError, RuntimeError, OSError) as exc:
        require(stored["status"] == "failed" and stored["signature"] ==
                [classify(meta.get("error", str(exc)), path/"gpu")], "unexpected process failure")
        return stored
    result = inspect_case(p, api, path/"gpu", data, events, expected, env["calibration"], schema=env["schema"])
    require(result == stored, f"changed evidence in {path}")
    return result

def environment_matches(source, current):
    return all(source.get(k) == current.get(k) for k in ("fixture", "schema", "shader"))


def comparison(original, current):
    if current.get("signature") == ["conditions-changed"]:
        return "conditions-changed"
    if current.get("signature", [None])[0] in ("timeout", "runner", "incomplete", "evidence"):
        return "execution-failure"
    if original.get("signature", [""])[0] in ("incomplete", "timeout", "runner", "evidence"):
        return "not-reproduced" if current["status"] == "passed" else "inconclusive"
    if current.get("condition") != original.get("condition"):
        return "conditions-changed"
    if original["status"] == "passed":
        return "matched" if current["status"] == "passed" else "new-failure"
    if current["status"] == "passed":
        return "not-reproduced"
    return "same-failure" if original.get("signature") == current.get("signature") else "different-failure"


def replay(budget, source, path, *, repeat_control=False):
    # No call to a seed generator. All numeric operands come from the saved program.
    info = gs.read(source/"environment.json")
    p = gs.read(source/"program.json")
    if not environment_matches(info, budget.info):
        path.mkdir(parents=True)
        gs.write(path/"comparison.json", dict(result="incompatible", previous=info, current=budget.info))
        return "incompatible"
    reference(p)
    original = gs.read(source/"outcome.json") if (source/"outcome.json").exists() else None
    result = run_case(budget, path, p, info["api"], info["calibration"] if repeat_control else None)
    change = comparison(original, result) if original else "no-prior-result"
    gs.write(path/"comparison.json", dict(result=change, source=source.name,
                                          binary_change=info["build"]["binaries"] != budget.info["build"]["binaries"]))
    return change


def trial_reason(original, candidate):
    before = original.get("condition")
    after = candidate.get("condition")
    category = candidate.get("signature", [None])[0]
    if category in ("timeout", "incomplete", "runner", "evidence"):
        return category
    if not before or not after:
        return "missing evidence"
    for k in ("adapter", "queues", "gate", "physical", "shape", "fan_in", "partial", "generations"):
        if before.get(k) != after.get(k):
            return "lost "+k
    if original.get("signature") != candidate.get("signature"):
        return "changed failure"
    old = before.get("routing", [])
    if any(route not in old for route in after.get("routing", [])):
        return "changed queue"
    return "accepted"


def shrink(budget, source, root):
    info = gs.read(source/"environment.json")
    require(environment_matches(info, budget.info), "shrink environment no longer matches")
    original = offline(source)
    require(original.get("signature", [""])[0] in ("data", "dependency"), "no reducible failure")
    best = gs.read(source/"program.json")
    root.mkdir()
    log = []
    attempts = 0
    until = time.monotonic()+LIMITS["shrink_seconds"]
    stop = "atomic alias template"
    if best["kind"] == "words":
        seen = {wire(best)}
        stop = "no further simplification"
        while True:
            accepted = False
            for reason, candidate in small.candidates(best):
                if len(log) >= LIMITS["candidates"] or attempts >= LIMITS["shrink_processes"] or time.monotonic()+1 >= until:
                    stop = "budget"
                    break
                row = dict(action=reason, index=len(log))
                log.append(row)
                try:
                    reference(candidate)
                except ValueError as exc:
                    row.update(result="illegal", detail=str(exc))
                    continue
                code = wire(candidate)
                if code in seen or len(code) >= len(wire(best)):
                    row.update(result="duplicate or not smaller")
                    continue
                seen.add(code)
                attempts += 1
                path = root/f"attempt-{len(log):02}"
                current = run_case(budget, path, candidate, info["api"], info["calibration"], until)
                row.update(result=trial_reason(original, current), path=path.name, signature=current.get("signature"))
                if row["result"] == "accepted":
                    best = candidate
                    accepted = True
                    break
            if not accepted:
                break
    record = dict(original=source.name, signature=original["signature"], attempts=log, executions=attempts,
                  stop=stop, accepted=sum(row["result"] == "accepted" for row in log))
    gs.write(root/"reduction.json", record)
    gs.write(root/"smallest.json", best)
    return record


def originals(root):
    return sorted((root/"cases").iterdir())


def generated(index, seed):
    return [small.generate(seed), alias.generate(seed, SHAPES[index % len(SHAPES)])]


def matrix(budget, seeds):
    suite = []
    for i, seed in enumerate(seeds):
        inputs = generated(i, seed)
        require(inputs == generated(i, seed), "unstable logical program")
        for p in inputs:
            expected = reference(p)
            for api in gs.APIS:
                key = f"{api}-{p['kind']}-{seed}"
                path = budget.root/"cases"/key
                outcome = run_case(budget, path, p, api)
                row = dict(key=key, status=outcome["status"], expected=digest(expected))
                if outcome["status"] == "passed":
                    proof = outcome["proof"]
                    row["covered"] = (bool(proof["fan_in"] and proof["partial"] and proof["generations"])
                                      if p["kind"] == "words" else bool(proof["paths"]))
                else:
                    row["covered"] = False
                row["replay"] = replay(budget, path, budget.root/"replays"/key)
                suite.append(row)
                gs.write(budget.root/"matrix.json", suite)
    return suite

def early_exit(budget, root, program):
    """Exercise retention without invoking the GPU or crashing a driver."""
    path = root/"early-exit"
    path.mkdir()
    command = [sys.executable, "-I", "-c", "raise SystemExit(17)"]
    gs.write(path/"program.json", program)
    gs.write(path/"environment.json", dict(budget.info, api="d3d12", calibration=None))
    (path/"program.txt").write_bytes(wire(program).encode("ascii"))
    gs.write(path/"expected.json", reference(program))
    gs.write(path/"command.json", command)
    timeout = budget.take()
    try:
        gs.regression.execute(command, path/"gpu", min(10, timeout), LIMITS["log"], quiet=True)
    except RuntimeError as exc:
        require("process exit 17" in str(exc), "incorrect child failure")
        kind = classify(exc, path/"gpu")
        require(kind == "incomplete", "missing report not identified")
        gs.write(path/"outcome.json", dict(status="failed", signature=[kind], exit=17, tool_control=True))
    else:
        raise ValueError("early exit ignored")
    require(replay(budget, path, root/"early-replay") == "not-reproduced", "retained input not replayable")


def check_relocation(path, api, missing):
    """Run calibrated trace copies through the ordinary, unmodified failure classifier."""
    p = gs.read(path/"program.json")
    data, events = gs.inspect(path/"gpu")
    expected = reference(p)
    damaged = [e for e in events if e not in missing["removed"]]
    regions, uses, _ = handoffs.observed(gs.Timeline(damaged, api), data, "join", p["layout"], expected)
    heap = regions[0].heap
    shifted, separate, rerouted = (deepcopy(damaged) for _ in range(3))
    for b in select(shifted, "bind", heap=heap):
        b["start" if "start" in b else "begin"] += handoffs.UNIT
        b["end"] += handoffs.UNIT
    fresh = 1+max(e.get("heap", 0) for e in damaged)
    for b in select(separate, "bind", res=uses["B"][2]):
        b["heap"] = fresh
    for e in rerouted:
        if e.get("q") in (1, 2):
            e["q"] = 3-e["q"]

    def check(rows):
        return inspect_case(p, api, path/"gpu", data, rows, expected, schema=gs.read(path/"environment.json")["schema"])

    moved = check(shifted)
    require(moved["diagnostic"] != missing["diagnostic"] and
            moved["signature"][4:6] == [2*handoffs.UNIT, 3*handoffs.UNIT]
            and comparison(missing, moved) == "same-failure", "base-dependent failure")
    for rows in (separate, rerouted):
        changed = check(rows)
        require(changed["signature"] == ["conditions-changed"] and
                comparison(missing, changed) == "conditions-changed", "lost placement or route")
    incomplete = check([e for e in damaged if e["tag"] != "list"])
    require(comparison(missing, incomplete) == "execution-failure", "missing submission evidence")


def control_checks(root):
    """Re-evaluate observations, including the intentionally damaged copies."""
    cpu = small.calibrate()
    require(cpu["ok"] and gs.read(root/"cpu.json") == cpu, "independent hand calculations")
    data = []
    for api in gs.APIS:
        wrong = offline(root/(api+"-word"))
        missing = offline(root/(api+"-wait"))
        require(wrong["signature"] == ["data", "90", 1, 3, 1] and wrong["raw"] != wrong["observed"],
                "wrong word not identified")
        require(missing["signature"][:4] == ["dependency", "B", "C", "join"]
                and missing["signature"][6:] == ["not ordered before first use"] and not missing["difference"]
                and missing["raw"] == missing["observed"] and missing["removed"], "lost synchronization not identified")
        check_relocation(root/(api+"-wait"), api, missing)
        data.append(wrong)
        require(trial_reason(missing, dict(missing, condition=dict(missing["condition"], physical=[]))) ==
                "lost physical", "lost alias accepted")
    require(data[0]["words"] == data[1]["words"] and data[0]["difference"] == data[1]["difference"],
            "shared wrong result not calibrated")
    original = data[0]
    changed = deepcopy(original)
    changed["condition"]["queues"] = [[1, -1]]
    require(comparison(original, changed) == "conditions-changed" and trial_reason(original, changed) == "lost queues",
            "lost topology accepted")
    require(trial_reason(original, dict(original, signature=["timeout"])) == "timeout" and
            trial_reason(original, dict(original, signature=["data", "90", 1, 3, 2])) == "changed failure",
            "changed error or timeout accepted")
    require(not environment_matches({"fixture": 2}, {"fixture": 1}), "changed version accepted")
    replayed = offline(root/"same-error")
    clean = offline(root/"not-reproduced")
    require(comparison(original, replayed) == "same-failure" and comparison(original, clean) == "not-reproduced",
            "failure reproduction classification")
    early = root/"early-exit"
    require(gs.read(early/"outcome.json") == dict(status="failed", exit=17, signature=["incomplete"], tool_control=True)
            and not (early/"gpu"/"report.json").exists() and gs.read(early/"program.json") ==
            gs.read(root/"early-replay"/"program.json") and offline(root/"early-replay")["status"] == "passed",
            "early exit retention")
    record = verify_reduction(root/"reduction", root/"d3d12-word")
    require(record["accepted"] and any(t["result"] == "illegal" for t in record["attempts"]),
            "no reduction or no illegal trial")
    return dict(controls="tool only", data=original["difference"], removed="B->C",
                reduction=dict(executed=record["executions"], accepted=record["accepted"], stop=record["stop"]))


def verify_reduction(root, source):
    record = gs.read(root/"reduction.json")
    current = gs.read(source/"program.json")
    original = offline(source)
    require(record["signature"] == original["signature"] and len(record["attempts"]) <= LIMITS["candidates"]
            and record["executions"] <= LIMITS["shrink_processes"], "reduction budget")
    accepted = executed = 0
    for row in record["attempts"]:
        options = dict(small.candidates(current))
        candidate = options[row["action"]]
        try:
            reference(candidate)
        except ValueError:
            require(row["result"] == "illegal", "misclassified illegal candidate")
            continue
        if row["result"] == "duplicate or not smaller":
            continue
        path = root/row["path"]
        executed += 1
        require(gs.read(path/"program.json") == candidate, "changed shrink input")
        rerun = offline(path)
        require(row["result"] == trial_reason(original, rerun), "changed acceptance")
        if row["result"] == "accepted":
            require(len(wire(candidate)) < len(wire(current)), "non-decreasing candidate")
            current = candidate
            accepted += 1
    require(accepted == record["accepted"] and executed == record["executions"]
            and gs.read(root/"smallest.json") == current, "invalid smallest known case")
    return record


def calibrate(budget):
    root = budget.root/"controls"
    root.mkdir()
    sample = gs.read(budget.root/"cases"/"d3d12-words-17"/"program.json")
    fan = gs.read(budget.root/"cases"/"d3d12-alias-17"/"program.json")
    gs.write(root/"cpu.json", small.calibrate())
    for api in gs.APIS:
        run_case(budget, root/(api+"-word"), sample, api, "word")
        run_case(budget, root/(api+"-wait"), fan, api, "wait")
    source = root/"d3d12-word"
    require(replay(budget, source, root/"same-error", repeat_control=True) == "same-failure", "same error")
    require(replay(budget, source, root/"not-reproduced") == "not-reproduced", "clean rerun")
    early_exit(budget, root, sample)
    shrink(budget, source, root/"reduction")
    return control_checks(root)


def verify_matrix(root):
    meta = gs.read(root/"config.json")
    schema = evidence_schema(meta)
    for group in ("cases", "replays", "controls"):
        for path in (root/group).rglob("environment.json"):
            require(evidence_schema(gs.read(path)) == schema, f"mixed evidence schemas in {path}")
    seeds = gs.read(root/"inputs.json")["seeds"]
    fixed = meta["mode"] == "fixed"
    require((not fixed or seeds == SEEDS) and 0 < len(seeds) <= 8 and len(set(seeds)) == len(seeds), "seed set")
    require(meta["limits"] == LIMITS and gs.read(root/"budget.json")["started"] <= LIMITS["processes"], "run limits")
    rows = gs.read(root/"matrix.json")
    keys = [f"{api}-{kind}-{seed}" for seed in seeds for kind in ("words", "alias") for api in gs.APIS]
    require([r["key"] for r in rows] == keys, "incomplete case list")
    for row in rows:
        key = row["key"]
        source, target = root/"cases"/key, root/"replays"/key
        p = gs.read(source/"program.json")
        api, kind, seed = key.split("-")
        require(p["seed"] == int(seed) and p["kind"] == kind and gs.read(source/"environment.json")["api"] == api
                and (kind != "alias" or p["shape"] == SHAPES[seeds.index(int(seed)) % len(SHAPES)])
                and p == gs.read(target/"program.json") and row["expected"] == digest(reference(p)), "case identity")
        before, after = offline(source), offline(target)
        for result in (before, after):
            require(result["status"] == "passed" and not result["calibration"], key+" did not pass")
            proof = result["proof"]
            require(proof["paths"] if kind == "alias" else proof["fan_in"] and proof["partial"] and proof["generations"],
                    key+" missing required coverage")
        require(row["covered"] and row["status"] == "passed" and comparison(before, after) ==
                row["replay"] == gs.read(target/"comparison.json")["result"] == "matched", "unmatched replay")
    result = dict(mode=meta["mode"], cases=len(keys), replays=len(keys), processes=gs.read(root/"budget.json")["started"])
    if fixed:
        result["calibration"] = control_checks(root/"controls")
    return result

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--results", required=True, type=Path)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--offline", action="store_true", help="verify a saved suite or individual case")
    modes.add_argument("--replay", type=Path, help="case directory or standalone program JSON")
    modes.add_argument("--shrink", type=Path, help="case directory with an observed failure")
    modes.add_argument("--explore", nargs="+", type=int, help="up to eight nonzero uint32 seeds")
    parser.add_argument("--api", choices=gs.APIS, help="required when replaying a standalone manifest")
    parser.add_argument("--repeat-control", action="store_true", help="reapply the saved tool-only calibration")
    args = parser.parse_args()
    root = args.results.resolve()
    if args.offline:
        if (root/"program.json").exists():
            report = offline(root)
            print(report["status"], report.get("signature", ""))
        else:
            report = verify_matrix(root)
            require(gs.read(root/"summary.json") == report, "summary differs")
            print(report)
        return
    if args.replay:
        source = args.replay.resolve()
        budget = Budget(root, "replay")
        if source.is_file():
            require(args.api and not args.repeat_control, "specify --api for standalone replay")
            result = run_case(budget, root/"case", gs.read(source), args.api)
            require(result["status"] == "passed", "replayed failure")
        else:
            status = replay(budget, source, root/"case", repeat_control=args.repeat_control)
            print(status)
            require(status in ("matched", "not-reproduced", "no-prior-result") and
                    gs.read(root/"case"/"outcome.json")["status"] == "passed", "replay not clean")
        return
    if args.shrink:
        budget = Budget(root, "shrink")
        result = shrink(budget, args.shrink, root/"reduction")
        print(result["stop"], result["accepted"], "accepted")
        return
    require(not args.repeat_control and not args.api, "replay options without --replay")
    seeds = args.explore or SEEDS
    require(len(seeds) <= 8 and len(set(seeds)) == len(seeds) and all(1 <= n <= 0xffffffff for n in seeds),
            "invalid or duplicate seeds")
    budget = Budget(root, "explore" if args.explore else "fixed")
    gs.write(root/"inputs.json", dict(seeds=seeds, generator=small.GENERATOR, shapes=SHAPES))
    rows = matrix(budget, seeds)
    require(all(r["covered"] and r["status"] == "passed" and r["replay"] == "matched" for r in rows),
            "incomplete matrix, see matrix.json")
    if not args.explore:
        calibrate(budget)
    report = verify_matrix(root)
    gs.write(root/"summary.json", report)
    print(report)


if __name__ == "__main__":
    main()
